#pragma once

#include "fidelityfx_adapter.hpp"
#include "streamline_adapter.hpp"
#include "upscaler_adapter.hpp"

#include <string>

namespace gsr::rhi::upscalers {

// Resolved per-frame adapter routing derived strictly from
// resolve_effective_rt_denoiser / resolve_effective_upscaler / resolve_effective_frame_gen.
// Invariant: use_builtin_svgf and svgf_bypassed_for_ai_denoiser are NEVER both true.
struct ActiveUpscalerSelection {
    RtDenoiserBackend effective_denoiser = RtDenoiserBackend::Off;
    UpscalerBackend effective_upscaler = UpscalerBackend::Off;
    FrameGenMode effective_frame_gen = FrameGenMode::Off;
    bool use_builtin_svgf = false;
    bool svgf_bypassed_for_ai_denoiser = false;
    AdapterKind denoiser_adapter = AdapterKind::BuiltInSvgf;
    AdapterKind upscaler_adapter = AdapterKind::BuiltInSvgf;
    AdapterKind frame_gen_adapter = AdapterKind::BuiltInSvgf;
};

struct UpscalerEvaluateResult {
    ActiveUpscalerSelection selection{};
    bool ai_denoiser_executed = false;
    bool upscaler_executed = false;
    bool dlss_nr_executed = false;
    bool frame_gen_prepared = false;
    bool should_run_builtin_svgf = false; // Guaranteed false whenever ai_denoiser_executed is true
    bool any_vendor_pass_executed = false;
};

// Coordinates runtime probing, capability merging, strict SVGF mutual exclusion,
// and per-frame dispatch across NVIDIA Streamline and AMD FidelityFX SDK 2.4 adapters.
class UpscalerRegistry {
public:
    UpscalerRegistry() = default;
    ~UpscalerRegistry();

    UpscalerRegistry(const UpscalerRegistry&) = delete;
    UpscalerRegistry& operator=(const UpscalerRegistry&) = delete;

    // Safely probes available vendor adapters for DirectX 12 (or single-phase Vulkan)
    // without crashing if DLLs are absent, then merges detected capabilities into io_caps.
    void initialize(
        BackendType backend,
        void* native_device,
        void* native_adapter,
        RayTracingCaps& io_caps
    );

    // Two-phase Vulkan manual-hooking lifecycle (keeps volk dispatch tables untouched):
    //   1. Call preload_vulkan(reqs) BEFORE creating the Vulkan instance and logical device.
    //   2. Call attach_vulkan(...) AFTER device creation to bind both Streamline and FidelityFX.
    [[nodiscard]] bool preload_vulkan(StreamlineVulkanRequirements& out_reqs);
    void attach_vulkan(
        const StreamlineVulkanBindings& sl_bindings,
        const FidelityFxVulkanBindings& ffx_bindings,
        const void* adapter_luid_8bytes,
        RayTracingCaps& io_caps
    );

    // Merges currently probed adapter capabilities into io_caps (preserves HW RT fields).
    void merge_capabilities(RayTracingCaps& io_caps) const noexcept;

    // Pure helper for deterministic capability merging & unit testing.
    static void merge_adapter_capabilities(
        const AdapterCapabilities& streamline_caps,
        const AdapterCapabilities& fidelityfx_caps,
        RayTracingCaps& io_caps
    ) noexcept;

    // Resolves effective denoiser, upscaler, and frame-gen routing with strict SVGF exclusion.
    [[nodiscard]] static ActiveUpscalerSelection resolve_selection(
        const RayTracingConfig& cfg,
        const RayTracingCaps& caps
    ) noexcept;

    // Dispatches active vendor adapter(s) for the current frame.
    // Guarantees built-in SVGF never stacks with DLSS-RR or FSR Ray Regeneration.
    [[nodiscard]] UpscalerEvaluateResult evaluate(
        const RayTracingConfig& cfg,
        const RayTracingCaps& caps,
        const AdapterFrameInputs& inputs
    );

    // Upgrades DXGI swapchain for Streamline Frame Gen / DLSS-NR Present hooks when available.
    [[nodiscard]] bool upgrade_swapchain(void** swapchain_iface);
    // Tags finalized display-res HudlessColor after tonemap for Frame Gen Present hooks.
    void tag_hudless_for_present(
        void* native_cmd_list,
        void* hudless_color,
        Extent2D display_extent,
        u32 frame_index
    );
    // Applies Reflex sleep / low-latency options at start-of-frame before recording GPU commands.
    void begin_frame_low_latency(const RayTracingConfig& cfg, const RayTracingCaps& caps, u32 frame_index);
    // Emits official Streamline PCL/Reflex lifecycle marker (0=SimStart..5=PresentEnd).
    void set_reflex_marker(u32 marker, u32 frame_index);

    void set_neural_render_config(const NeuralRenderConfig& cfg) noexcept;
    [[nodiscard]] NeuralRenderStatus neural_render_status(bool active_this_frame) const;

    void free_viewport_resources();
    void shutdown();

    [[nodiscard]] StreamlineAdapter& streamline() noexcept { return streamline_; }
    [[nodiscard]] const StreamlineAdapter& streamline() const noexcept { return streamline_; }
    [[nodiscard]] FidelityFxAdapter& fidelityfx() noexcept { return fidelityfx_; }
    [[nodiscard]] const FidelityFxAdapter& fidelityfx() const noexcept { return fidelityfx_; }
    [[nodiscard]] UpscalerAdapter* adapter(AdapterKind kind) noexcept;
    [[nodiscard]] const UpscalerAdapter* adapter(AdapterKind kind) const noexcept;
    [[nodiscard]] std::string diagnostic_summary() const;

private:
    void release_stale_viewport_resources(const ActiveUpscalerSelection& next_sel);

    StreamlineAdapter streamline_{};
    FidelityFxAdapter fidelityfx_{};
    BackendType backend_ = BackendType::Null;
    ActiveUpscalerSelection last_selection_{};
    bool has_last_selection_ = false;
};

} // namespace gsr::rhi::upscalers
