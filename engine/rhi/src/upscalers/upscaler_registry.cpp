#include "upscaler_registry.hpp"

#include "gsr/core/log.hpp"

#include <string>

namespace gsr::rhi::upscalers {
namespace {

[[nodiscard]] AdapterKind adapter_for_denoiser(RtDenoiserBackend denoiser) noexcept {
    switch (denoiser) {
        case RtDenoiserBackend::DlssRayReconstruction: return AdapterKind::NvidiaStreamline;
        case RtDenoiserBackend::FsrRayRegeneration:    return AdapterKind::AmdFidelityFx;
        case RtDenoiserBackend::Svgf:
        case RtDenoiserBackend::Auto:
        case RtDenoiserBackend::Off:
            return AdapterKind::BuiltInSvgf;
    }
    return AdapterKind::BuiltInSvgf;
}

[[nodiscard]] AdapterKind adapter_for_upscaler(UpscalerBackend upscaler) noexcept {
    switch (upscaler) {
        case UpscalerBackend::DlssSr:
        case UpscalerBackend::DlssNeuralRender:
            return AdapterKind::NvidiaStreamline;
        case UpscalerBackend::Fsr:
            return AdapterKind::AmdFidelityFx;
        case UpscalerBackend::Off:
        case UpscalerBackend::Auto:
            return AdapterKind::BuiltInSvgf;
    }
    return AdapterKind::BuiltInSvgf;
}

[[nodiscard]] AdapterKind adapter_for_frame_gen(FrameGenMode fg) noexcept {
    switch (fg) {
        case FrameGenMode::DlssG: return AdapterKind::NvidiaStreamline;
        case FrameGenMode::FsrFg: return AdapterKind::AmdFidelityFx;
        case FrameGenMode::Off:
        case FrameGenMode::Auto:
            return AdapterKind::BuiltInSvgf;
    }
    return AdapterKind::BuiltInSvgf;
}

[[nodiscard]] bool selection_uses_adapter(const ActiveUpscalerSelection& sel, AdapterKind kind) noexcept {
    return sel.denoiser_adapter == kind ||
           sel.upscaler_adapter == kind ||
           sel.frame_gen_adapter == kind;
}

} // namespace

UpscalerRegistry::~UpscalerRegistry() {
    shutdown();
}

void UpscalerRegistry::initialize(
    BackendType backend,
    void* native_device,
    void* native_adapter,
    RayTracingCaps& io_caps
) {
    shutdown();
    backend_ = backend;

    if (backend == BackendType::DirectX12 && native_device != nullptr) {
        (void)streamline_.initialize(backend, native_device, native_adapter);
        (void)fidelityfx_.initialize(backend, native_device, native_adapter);
    }

    merge_capabilities(io_caps);
    core::log_info("RHI/Upscalers", "Probed vendor upscalers: " + diagnostic_summary());
}

bool UpscalerRegistry::preload_vulkan(StreamlineVulkanRequirements& out_reqs) {
    backend_ = BackendType::Vulkan;
    return streamline_.preload_for_vulkan(out_reqs);
}

void UpscalerRegistry::attach_vulkan(
    const StreamlineVulkanBindings& sl_bindings,
    const FidelityFxVulkanBindings& ffx_bindings,
    const void* adapter_luid_8bytes,
    RayTracingCaps& io_caps
) {
    backend_ = BackendType::Vulkan;

    if (sl_bindings.device != nullptr && sl_bindings.instance != nullptr && sl_bindings.physical_device != nullptr) {
        if (streamline_.is_initialized()) {
            (void)streamline_.attach_vulkan_device(sl_bindings, adapter_luid_8bytes);
        } else {
            // Allow single-shot Vulkan init if caller skipped preload_vulkan.
            auto mutable_sl = sl_bindings;
            (void)streamline_.initialize(
                BackendType::Vulkan,
                static_cast<void*>(&mutable_sl),
                const_cast<void*>(adapter_luid_8bytes)
            );
        }
    }

    if (ffx_bindings.device != nullptr && ffx_bindings.physical_device != nullptr) {
        auto mutable_ffx = ffx_bindings;
        (void)fidelityfx_.initialize(
            BackendType::Vulkan,
            static_cast<void*>(&mutable_ffx),
            nullptr
        );
    }

    merge_capabilities(io_caps);
    core::log_info("RHI/Upscalers", "Probed Vulkan vendor upscalers: " + diagnostic_summary());
}

void UpscalerRegistry::merge_capabilities(RayTracingCaps& io_caps) const noexcept {
    merge_adapter_capabilities(streamline_.capabilities(), fidelityfx_.capabilities(), io_caps);
}

void UpscalerRegistry::merge_adapter_capabilities(
    const AdapterCapabilities& streamline_caps,
    const AdapterCapabilities& fidelityfx_caps,
    RayTracingCaps& io_caps
) noexcept {
    io_caps.dlss_rr_available = streamline_caps.loaded && streamline_caps.ray_reconstruction;
    io_caps.dlss_sr_available = streamline_caps.loaded && streamline_caps.super_resolution;
    io_caps.dlss_g_available  = streamline_caps.loaded && streamline_caps.frame_generation;
    io_caps.dlss_nr_available = streamline_caps.loaded && streamline_caps.neural_rendering;

    io_caps.fsr_upscaler_available  = fidelityfx_caps.loaded && fidelityfx_caps.super_resolution;
    io_caps.fsr_fg_available        = fidelityfx_caps.loaded && fidelityfx_caps.frame_generation;
    io_caps.fsr_ray_regen_available = fidelityfx_caps.loaded && fidelityfx_caps.ray_reconstruction;
}

ActiveUpscalerSelection UpscalerRegistry::resolve_selection(
    const RayTracingConfig& cfg,
    const RayTracingCaps& caps
) noexcept {
    ActiveUpscalerSelection sel{};
    sel.effective_denoiser  = resolve_effective_rt_denoiser(cfg, caps);
    sel.effective_upscaler  = resolve_effective_upscaler(cfg, caps);
    sel.effective_frame_gen = resolve_effective_frame_gen(cfg, caps);

    // Strict mutual exclusion invariant:
    // Built-in SVGF MUST NEVER stack with NVIDIA DLSS-RR or AMD FSR Ray Regeneration.
    sel.svgf_bypassed_for_ai_denoiser =
        (sel.effective_denoiser == RtDenoiserBackend::DlssRayReconstruction ||
         sel.effective_denoiser == RtDenoiserBackend::FsrRayRegeneration);
    sel.use_builtin_svgf =
        (sel.effective_denoiser == RtDenoiserBackend::Svgf) &&
        !sel.svgf_bypassed_for_ai_denoiser;

    sel.denoiser_adapter  = adapter_for_denoiser(sel.effective_denoiser);
    sel.upscaler_adapter  = adapter_for_upscaler(sel.effective_upscaler);
    sel.frame_gen_adapter = adapter_for_frame_gen(sel.effective_frame_gen);
    return sel;
}

void UpscalerRegistry::release_stale_viewport_resources(const ActiveUpscalerSelection& next_sel) {
    if (!has_last_selection_) {
        last_selection_ = next_sel;
        has_last_selection_ = true;
        return;
    }

    const bool denoiser_changed = (last_selection_.effective_denoiser != next_sel.effective_denoiser);
    const bool upscaler_changed = (last_selection_.effective_upscaler != next_sel.effective_upscaler);
    const bool fg_changed       = (last_selection_.effective_frame_gen != next_sel.effective_frame_gen);
    if (!denoiser_changed && !upscaler_changed && !fg_changed) {
        return;
    }

    if (selection_uses_adapter(last_selection_, AdapterKind::NvidiaStreamline) &&
        !selection_uses_adapter(next_sel, AdapterKind::NvidiaStreamline)) {
        streamline_.free_viewport_resources();
    }
    if (selection_uses_adapter(last_selection_, AdapterKind::AmdFidelityFx) &&
        !selection_uses_adapter(next_sel, AdapterKind::AmdFidelityFx)) {
        fidelityfx_.free_viewport_resources();
    }

    last_selection_ = next_sel;
}

UpscalerEvaluateResult UpscalerRegistry::evaluate(
    const RayTracingConfig& cfg,
    const RayTracingCaps& caps,
    const AdapterFrameInputs& inputs
) {
    UpscalerEvaluateResult out{};
    out.selection = resolve_selection(cfg, caps);
    out.should_run_builtin_svgf = out.selection.use_builtin_svgf;

    release_stale_viewport_resources(out.selection);

    const bool sl_handles_denoiser = (out.selection.denoiser_adapter == AdapterKind::NvidiaStreamline);
    const bool sl_handles_upscaler = (out.selection.upscaler_adapter == AdapterKind::NvidiaStreamline);
    const bool sl_handles_fg       = (out.selection.frame_gen_adapter == AdapterKind::NvidiaStreamline);
    const bool sl_handles_nr       = streamline_.capabilities().neural_rendering &&
        (out.selection.effective_upscaler == UpscalerBackend::DlssNeuralRender || streamline_.is_dlss_nr_requested());

    if (sl_handles_denoiser || sl_handles_upscaler || sl_handles_fg || sl_handles_nr) {
        RayTracingConfig sl_cfg = cfg;
        sl_cfg.denoiser  = sl_handles_denoiser ? out.selection.effective_denoiser : RtDenoiserBackend::Off;
        sl_cfg.upscaler  = sl_handles_upscaler ? out.selection.effective_upscaler : UpscalerBackend::Off;
        sl_cfg.frame_gen = sl_handles_fg       ? out.selection.effective_frame_gen : FrameGenMode::Off;

        if (streamline_.evaluate(sl_cfg, inputs)) {
            out.any_vendor_pass_executed = true;
            out.ai_denoiser_executed = streamline_.last_dlss_rr_executed();
            out.dlss_nr_executed = streamline_.last_dlss_nr_executed();
            out.upscaler_executed =
                streamline_.last_dlss_rr_executed() ||
                streamline_.last_dlss_sr_executed() ||
                streamline_.last_dlss_nr_executed();
            if (out.ai_denoiser_executed) {
                out.should_run_builtin_svgf = false;
            }
            if (streamline_.last_dlss_g_executed() && inputs.hudless_color != nullptr) {
                out.frame_gen_prepared = true;
            }
        }
    }

    const bool ffx_handles_denoiser = (out.selection.denoiser_adapter == AdapterKind::AmdFidelityFx);
    const bool ffx_handles_upscaler = (out.selection.upscaler_adapter == AdapterKind::AmdFidelityFx);
    const bool ffx_handles_fg       = (out.selection.frame_gen_adapter == AdapterKind::AmdFidelityFx);

    if (ffx_handles_denoiser || ffx_handles_upscaler || ffx_handles_fg) {
        RayTracingConfig ffx_cfg = cfg;
        ffx_cfg.denoiser  = ffx_handles_denoiser ? out.selection.effective_denoiser : RtDenoiserBackend::Off;
        ffx_cfg.upscaler  = ffx_handles_upscaler ? out.selection.effective_upscaler : UpscalerBackend::Off;
        ffx_cfg.frame_gen = ffx_handles_fg       ? out.selection.effective_frame_gen : FrameGenMode::Off;

        if (fidelityfx_.evaluate(ffx_cfg, inputs)) {
            out.any_vendor_pass_executed = true;
            if (ffx_handles_denoiser) {
                out.ai_denoiser_executed = true;
                out.should_run_builtin_svgf = false;
            }
            if (ffx_handles_upscaler) {
                out.upscaler_executed = true;
            }
            if (ffx_handles_fg && inputs.hudless_color != nullptr) {
                out.frame_gen_prepared = true;
            }
        }
    }

    // Per-frame safety fallback: if an AI denoiser was chosen but failed to execute this frame,
    // fall back to built-in SVGF for this frame while preserving mutual exclusion.
    if (out.selection.svgf_bypassed_for_ai_denoiser && !out.ai_denoiser_executed) {
        out.should_run_builtin_svgf = (cfg.mode != RayTracingMode::Off && cfg.denoiser != RtDenoiserBackend::Off);
    }

    return out;
}

bool UpscalerRegistry::upgrade_swapchain(void** swapchain_iface) {
    if (backend_ != BackendType::DirectX12 || !streamline_.is_initialized()) {
        return false;
    }
    return streamline_.upgrade_swapchain(swapchain_iface);
}

void UpscalerRegistry::tag_hudless_for_present(
    void* native_cmd_list,
    void* hudless_color,
    Extent2D display_extent,
    u32 frame_index
) {
    if (backend_ != BackendType::DirectX12 || !streamline_.is_initialized()) {
        return;
    }
    streamline_.tag_hudless_for_present(native_cmd_list, hudless_color, display_extent, frame_index);
}

void UpscalerRegistry::begin_frame_low_latency(
    const RayTracingConfig& cfg,
    const RayTracingCaps& caps,
    u32 frame_index
) {
    if (!streamline_.capabilities().low_latency) {
        return;
    }
    const auto sel = resolve_selection(cfg, caps);
    const LowLatencyMode effective_reflex =
        (sel.effective_frame_gen == FrameGenMode::DlssG && cfg.low_latency == LowLatencyMode::Off)
            ? LowLatencyMode::On
            : cfg.low_latency;
    (void)streamline_.apply_low_latency(effective_reflex, frame_index);
}

void UpscalerRegistry::set_reflex_marker(u32 marker, u32 frame_index) {
    if (!streamline_.is_initialized()) {
        return;
    }
    streamline_.set_pcl_marker(marker, frame_index);
}

void UpscalerRegistry::set_neural_render_config(const NeuralRenderConfig& cfg) noexcept {
    streamline_.set_neural_render_config(cfg);
}

NeuralRenderStatus UpscalerRegistry::neural_render_status(bool active_this_frame) const {
    NeuralRenderStatus st{};
    const auto& sl_caps = streamline_.capabilities();
    st.streamline_loaded = sl_caps.loaded;
    st.dlss_nr_supported = sl_caps.loaded && sl_caps.neural_rendering;
    st.dlss_nr_active = st.dlss_nr_supported && active_this_frame;
    st.status_label = sl_caps.status_label;
    return st;
}

void UpscalerRegistry::free_viewport_resources() {
    streamline_.free_viewport_resources();
    fidelityfx_.free_viewport_resources();
    has_last_selection_ = false;
    last_selection_ = {};
}

void UpscalerRegistry::shutdown() {
    free_viewport_resources();
    streamline_.shutdown();
    fidelityfx_.shutdown();
    backend_ = BackendType::Null;
}

UpscalerAdapter* UpscalerRegistry::adapter(AdapterKind kind) noexcept {
    switch (kind) {
        case AdapterKind::NvidiaStreamline: return &streamline_;
        case AdapterKind::AmdFidelityFx:    return &fidelityfx_;
        case AdapterKind::BuiltInSvgf:      return nullptr;
    }
    return nullptr;
}

const UpscalerAdapter* UpscalerRegistry::adapter(AdapterKind kind) const noexcept {
    switch (kind) {
        case AdapterKind::NvidiaStreamline: return &streamline_;
        case AdapterKind::AmdFidelityFx:    return &fidelityfx_;
        case AdapterKind::BuiltInSvgf:      return nullptr;
    }
    return nullptr;
}

std::string UpscalerRegistry::diagnostic_summary() const {
    return "Streamline=[" + streamline_.capabilities().status_label +
           "], FidelityFX=[" + fidelityfx_.capabilities().status_label + "]";
}

} // namespace gsr::rhi::upscalers
