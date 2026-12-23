#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include "gsr/rhi/rhi_device.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "vulkan/vk_device.hpp"
#include "dx12/dx12_device.hpp"
#include "metal/metal_device.hpp"

#if defined(GSR_HAS_SHADERS) && GSR_HAS_SHADERS
#include "rt_gbuffer_alphatest_frag_spv.hpp"
#include "rt_gbuffer_finalize_frag_spv.hpp"
#include "rt_gbuffer_finalize_vert_spv.hpp"
#include "rt_gbuffer_skybox_frag_spv.hpp"
#include "rt_gbuffer_trans_frag_spv.hpp"
#include "rt_gbuffer_world_frag_spv.hpp"
#endif
#if defined(GSR_HAS_VK_RT_SHADERS) && GSR_HAS_VK_RT_SHADERS
#include "rt_canary_comp_spv.hpp"
#include "rt_composite_debug_comp_spv.hpp"
#include "rt_lighting_comp_spv.hpp"
#include "rt_svgf_temporal_comp_spv.hpp"
#endif
#if defined(GSR_HAS_DXIL_SHADERS) && GSR_HAS_DXIL_SHADERS
#include "rt_canary_dxil.hpp"
#endif

namespace gsr::rhi {

namespace {

[[nodiscard]] std::string normalize_enum_token(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    if (text.size() >= 2u && text.front() == '"' && text.back() == '"') {
        text.remove_prefix(1);
        text.remove_suffix(1);
    }
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

} // namespace

bool is_vulkan_compiled_in() noexcept {
#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
    return true;
#else
    return false;
#endif
}

bool is_dx12_compiled_in() noexcept {
#if defined(GSR_HAS_DX12) && GSR_HAS_DX12
    return true;
#else
    return false;
#endif
}

bool is_metal_compiled_in() noexcept {
#if defined(GSR_HAS_METAL) && GSR_HAS_METAL
    return true;
#else
    return false;
#endif
}

bool is_vk_rt_shaders_compiled_in() noexcept {
#if defined(GSR_HAS_VK_RT_SHADERS) && GSR_HAS_VK_RT_SHADERS
    return true;
#else
    return false;
#endif
}

bool is_dxil_rt_shaders_compiled_in() noexcept {
#if defined(GSR_HAS_DXIL_SHADERS) && GSR_HAS_DXIL_SHADERS
    return true;
#else
    return false;
#endif
}

bool validate_embedded_rt_canary_shaders() noexcept {
    bool ok = true;
#if defined(GSR_HAS_SHADERS) && GSR_HAS_SHADERS
    auto check_spv10 = [](const auto& spv) noexcept {
        return spv.size() >= 5u && spv[0] == 0x07230203u && spv[1] >= 0x00010000u;
    };
    if (!check_spv10(shaders::kRtGbufferWorldFragSpv) ||
        !check_spv10(shaders::kRtGbufferAlphaTestFragSpv) ||
        !check_spv10(shaders::kRtGbufferTransFragSpv) ||
        !check_spv10(shaders::kRtGbufferSkyboxFragSpv) ||
        !check_spv10(shaders::kRtGbufferFinalizeVertSpv) ||
        !check_spv10(shaders::kRtGbufferFinalizeFragSpv)) {
        ok = false;
    }
#endif
#if defined(GSR_HAS_VK_RT_SHADERS) && GSR_HAS_VK_RT_SHADERS
    auto check_spv14 = [](const auto& spv) noexcept {
        return spv.size() >= 5u && spv[0] == 0x07230203u && spv[1] >= 0x00010400u;
    };
    if (!check_spv14(shaders::kRtCanaryCompSpv) ||
        !check_spv14(shaders::kRtLightingCompSpv) ||
        !check_spv14(shaders::kRtSvgfTemporalCompSpv) ||
        !check_spv14(shaders::kRtCompositeDebugCompSpv)) {
        ok = false;
    }
#endif
#if defined(GSR_HAS_DXIL_SHADERS) && GSR_HAS_DXIL_SHADERS
    // DXBC container header magic ('DXBC')
    if (shaders::kRtCanaryDxil.size() < 32u ||
        shaders::kRtCanaryDxil[0] != static_cast<u8>('D') ||
        shaders::kRtCanaryDxil[1] != static_cast<u8>('X') ||
        shaders::kRtCanaryDxil[2] != static_cast<u8>('B') ||
        shaders::kRtCanaryDxil[3] != static_cast<u8>('C')) {
        ok = false;
    }
#endif
    return ok;
}

RtDenoiserBackend parse_rt_denoiser_backend(std::string_view text) noexcept {
    const std::string t = normalize_enum_token(text);
    if (t == "0" || t == "off" || t == "none" || t == "disabled") return RtDenoiserBackend::Off;
    if (t == "svgf" || t == "builtin") return RtDenoiserBackend::Svgf;
    if (t == "dlss_rr" || t == "dlss-rr" || t == "dlss_d" || t == "rr") {
        return RtDenoiserBackend::DlssRayReconstruction;
    }
    if (t == "fsr_rr" || t == "fsr-rr" || t == "ray_regen" || t == "fsr_ray_regen") {
        return RtDenoiserBackend::FsrRayRegeneration;
    }
    return RtDenoiserBackend::Auto;
}

UpscalerBackend parse_upscaler_backend(std::string_view text) noexcept {
    const std::string t = normalize_enum_token(text);
    if (t == "auto") return UpscalerBackend::Auto;
    if (t == "dlss" || t == "dlss_sr" || t == "dlss-sr") return UpscalerBackend::DlssSr;
    if (t == "fsr" || t == "fsr4" || t == "fsr3") return UpscalerBackend::Fsr;
    if (t == "dlss5" || t == "dlss_nr" || t == "dlss-nr") return UpscalerBackend::DlssNeuralRender;
    return UpscalerBackend::Off;
}

UpscalerQuality parse_upscaler_quality(std::string_view text) noexcept {
    const std::string t = normalize_enum_token(text);
    if (t == "0" || t == "native" || t == "dlaa" || t == "native_aa") return UpscalerQuality::NativeAA;
    if (t == "2" || t == "balanced") return UpscalerQuality::Balanced;
    if (t == "3" || t == "performance" || t == "perf") return UpscalerQuality::Performance;
    if (t == "4" || t == "ultra_performance" || t == "ultra" || t == "ultraperf") {
        return UpscalerQuality::UltraPerformance;
    }
    return UpscalerQuality::Quality;
}

FrameGenMode parse_frame_gen_mode(std::string_view text) noexcept {
    const std::string t = normalize_enum_token(text);
    if (t == "auto") return FrameGenMode::Auto;
    if (t == "dlss_g" || t == "dlss-g" || t == "dlssg") return FrameGenMode::DlssG;
    if (t == "fsr_fg" || t == "fsr-fg" || t == "fsrfg") return FrameGenMode::FsrFg;
    return FrameGenMode::Off;
}

LowLatencyMode parse_low_latency_mode(std::string_view text) noexcept {
    const std::string t = normalize_enum_token(text);
    if (t == "1" || t == "on" || t == "enabled") return LowLatencyMode::On;
    if (t == "2" || t == "boost" || t == "on_boost" || t == "on+boost") return LowLatencyMode::OnBoost;
    return LowLatencyMode::Off;
}

RtDenoiserBackend resolve_effective_rt_denoiser(
    const RayTracingConfig& cfg,
    const RayTracingCaps& caps
) noexcept {
    if (cfg.mode == RayTracingMode::Off || cfg.denoiser == RtDenoiserBackend::Off) {
        return RtDenoiserBackend::Off;
    }
    // Strict mutual exclusion: NEVER stack built-in SVGF with DLSS-RR or FSR Ray Regeneration.
    switch (cfg.denoiser) {
        case RtDenoiserBackend::DlssRayReconstruction:
            return caps.dlss_rr_available ? RtDenoiserBackend::DlssRayReconstruction : RtDenoiserBackend::Svgf;
        case RtDenoiserBackend::FsrRayRegeneration:
            return caps.fsr_ray_regen_available ? RtDenoiserBackend::FsrRayRegeneration : RtDenoiserBackend::Svgf;
        case RtDenoiserBackend::Svgf:
            return RtDenoiserBackend::Svgf;
        case RtDenoiserBackend::Auto:
            if (caps.dlss_rr_available) return RtDenoiserBackend::DlssRayReconstruction;
            if (caps.fsr_ray_regen_available) return RtDenoiserBackend::FsrRayRegeneration;
            return RtDenoiserBackend::Svgf;
        case RtDenoiserBackend::Off:
            return RtDenoiserBackend::Off;
    }
    return RtDenoiserBackend::Svgf;
}

UpscalerBackend resolve_effective_upscaler(
    const RayTracingConfig& cfg,
    const RayTracingCaps& caps
) noexcept {
    switch (cfg.upscaler) {
        case UpscalerBackend::Off:
            return UpscalerBackend::Off;
        case UpscalerBackend::DlssSr:
            return caps.dlss_sr_available ? UpscalerBackend::DlssSr : UpscalerBackend::Off;
        case UpscalerBackend::Fsr:
            return caps.fsr_upscaler_available ? UpscalerBackend::Fsr : UpscalerBackend::Off;
        case UpscalerBackend::DlssNeuralRender:
            return caps.dlss_nr_available ? UpscalerBackend::DlssNeuralRender : UpscalerBackend::Off;
        case UpscalerBackend::Auto:
            if (caps.dlss_sr_available) return UpscalerBackend::DlssSr;
            if (caps.fsr_upscaler_available) return UpscalerBackend::Fsr;
            return UpscalerBackend::Off;
    }
    return UpscalerBackend::Off;
}

FrameGenMode resolve_effective_frame_gen(
    const RayTracingConfig& cfg,
    const RayTracingCaps& caps
) noexcept {
    switch (cfg.frame_gen) {
        case FrameGenMode::Off:
            return FrameGenMode::Off;
        case FrameGenMode::DlssG:
            return caps.dlss_g_available ? FrameGenMode::DlssG : FrameGenMode::Off;
        case FrameGenMode::FsrFg:
            return caps.fsr_fg_available ? FrameGenMode::FsrFg : FrameGenMode::Off;
        case FrameGenMode::Auto:
            if (caps.dlss_g_available) return FrameGenMode::DlssG;
            if (caps.fsr_fg_available) return FrameGenMode::FsrFg;
            return FrameGenMode::Off;
    }
    return FrameGenMode::Off;
}

Extent2D compute_upscaler_render_extent(
    Extent2D display_extent,
    UpscalerBackend active_upscaler,
    UpscalerQuality quality
) noexcept {
    const u32 dw = std::max<u32>(display_extent.width, 1u);
    const u32 dh = std::max<u32>(display_extent.height, 1u);
    if (active_upscaler == UpscalerBackend::Off || quality == UpscalerQuality::NativeAA) {
        return {dw, dh};
    }
    f32 divisor = 1.0f;
    switch (quality) {
        case UpscalerQuality::NativeAA:         divisor = 1.0f; break;
        case UpscalerQuality::Quality:          divisor = 1.5f; break;
        case UpscalerQuality::Balanced:         divisor = 1.7f; break;
        case UpscalerQuality::Performance:      divisor = 2.0f; break;
        case UpscalerQuality::UltraPerformance: divisor = 3.0f; break;
    }
    const u32 rw = std::max<u32>(1u, static_cast<u32>(std::round(static_cast<f32>(dw) / divisor)));
    const u32 rh = std::max<u32>(1u, static_cast<u32>(std::round(static_cast<f32>(dh) / divisor)));
    return {std::min(rw, dw), std::min(rh, dh)};
}

f32 compute_upscaler_mip_bias(u32 render_width, u32 display_width) noexcept {
    if (render_width == 0u || display_width == 0u || render_width >= display_width) {
        return 0.0f;
    }
    const f32 ratio = static_cast<f32>(display_width) / static_cast<f32>(render_width);
    return std::clamp(-std::log2(ratio), -3.0f, 0.0f);
}

u32 compute_jitter_phase_count(u32 render_width, u32 display_width) noexcept {
    if (render_width == 0u || display_width == 0u || render_width >= display_width) {
        return 16u;
    }
    const f32 ratio = static_cast<f32>(display_width) / static_cast<f32>(render_width);
    const u32 scaled = static_cast<u32>(std::ceil(8.0f * ratio * ratio));
    return std::clamp(scaled, 8u, 32u);
}

f32 halton_sequence(u32 index, u32 base) noexcept {
    if (base < 2u || index == 0u) {
        return 0.0f;
    }
    f32 f = 1.0f;
    f32 r = 0.0f;
    const f32 inv_base = 1.0f / static_cast<f32>(base);
    u32 i = index;
    while (i > 0u) {
        f *= inv_base;
        r += f * static_cast<f32>(i % base);
        i /= base;
    }
    return r;
}

Vec2 halton_jitter_pixels(u32 frame_index, u32 phase_count) noexcept {
    const u32 phases = std::clamp(phase_count, 1u, 64u);
    const u32 sample_idx = (frame_index % phases) + 1u;
    return {
        halton_sequence(sample_idx, 2u) - 0.5f,
        halton_sequence(sample_idx, 3u) - 0.5f
    };
}

RayTracingStatus build_ray_tracing_status(
    const RayTracingConfig& cfg,
    const RayTracingCaps& caps,
    Extent2D display_extent,
    bool pipeline_ready,
    std::string_view unavailable_reason
) {
    RayTracingStatus st{};
    st.hardware_supported = caps.hardware_supported;
    st.inline_ray_query_supported = caps.inline_ray_query_supported;
    st.display_extent = {
        std::max<u32>(display_extent.width, 1u),
        std::max<u32>(display_extent.height, 1u)
    };

    const bool rt_requested = (cfg.mode != RayTracingMode::Off);
    st.active = rt_requested && caps.inline_ray_query_supported && pipeline_ready;
    st.active_mode = st.active ? cfg.mode : RayTracingMode::Off;
    st.active_denoiser = st.active ? resolve_effective_rt_denoiser(cfg, caps) : RtDenoiserBackend::Off;
    st.svgf_bypassed_for_ai_denoiser =
        (st.active_denoiser == RtDenoiserBackend::DlssRayReconstruction ||
         st.active_denoiser == RtDenoiserBackend::FsrRayRegeneration);
    st.active_upscaler = resolve_effective_upscaler(cfg, caps);
    st.active_frame_gen = resolve_effective_frame_gen(cfg, caps);
    st.render_extent = compute_upscaler_render_extent(st.display_extent, st.active_upscaler, cfg.upscaler_quality);
    st.mip_lod_bias = compute_upscaler_mip_bias(st.render_extent.width, st.display_extent.width);

    if (!rt_requested) {
        st.status_label = "OFF";
    } else if (!caps.inline_ray_query_supported) {
        st.status_label = unavailable_reason.empty() ? "NO INLINE RAYQUERY HW" : std::string(unavailable_reason);
    } else if (!pipeline_ready) {
        st.status_label = unavailable_reason.empty() ? "HW READY (RT PIPELINE PENDING)" : std::string(unavailable_reason);
    } else {
        st.status_label = std::string(to_string(st.active_mode)) + " (" +
            std::string(to_string(st.active_denoiser)) + ")";
    }
    return st;
}

Result<std::unique_ptr<Device>> create_device(const DeviceCreateDesc& desc) {
    if (desc.backend == BackendType::Null) {
        return create_null_device(desc);
    }
    if (desc.backend == BackendType::Vulkan) {
        return create_vulkan_device(desc);
    }
    if (desc.backend == BackendType::DirectX12) {
        return create_dx12_device(desc);
    }
    if (desc.backend == BackendType::Metal) {
        return create_metal_device(desc);
    }

#if defined(_WIN32)
    // BackendType::Auto -> On Windows, prefer DirectX 12 first, then Vulkan, then Null
    if (is_dx12_compiled_in()) {
        auto dx_res = create_dx12_device(desc);
        if (dx_res) {
            return dx_res;
        }
        core::log_warn("RHI", "DirectX 12 initialization failed (" + dx_res.error().message + "); trying fallback RHI.");
    }
    if (is_vulkan_compiled_in()) {
        auto vk_res = create_vulkan_device(desc);
        if (vk_res) {
            return vk_res;
        }
        core::log_warn("RHI", "Vulkan initialization failed (" + vk_res.error().message + "); falling back to Null RHI.");
    }
#else
    // BackendType::Auto -> Prefer native platform GPU backend (Metal on macOS, Vulkan on Linux/Android)
    if (is_metal_compiled_in()) {
        auto mtl_res = create_metal_device(desc);
        if (mtl_res) {
            return mtl_res;
        }
        core::log_warn("RHI", "Metal initialization failed (" + mtl_res.error().message + "); trying fallback RHI.");
    }
    if (is_vulkan_compiled_in()) {
        auto vk_res = create_vulkan_device(desc);
        if (vk_res) {
            return vk_res;
        }
        core::log_warn("RHI", "Vulkan initialization failed (" + vk_res.error().message + "); trying fallback RHI.");
    }
    if (is_dx12_compiled_in()) {
        auto dx_res = create_dx12_device(desc);
        if (dx_res) {
            return dx_res;
        }
        core::log_warn("RHI", "DirectX 12 initialization failed (" + dx_res.error().message + "); falling back to Null RHI.");
    }
#endif

    return create_null_device(desc);
}

TranslucentDrawOrder sort_translucent_back_to_front(
    Vec3 camera_yup,
    std::span<const WorldBatchData> batches,
    u8 view_mask_filter
) {
    TranslucentDrawOrder out{};
    struct AlphaEntry {
        std::size_t idx = 0;
        f32 dist_sq = 0.0f;
    };
    thread_local std::vector<AlphaEntry> alphas;
    alphas.clear();
    for (std::size_t i = 0; i < batches.size(); ++i) {
        const auto& b = batches[i];
        if ((b.view_mask & view_mask_filter) == 0u) {
            continue;
        }
        if (b.blend_mode == 1u) {
            const f32 dx = b.center_yup.x - camera_yup.x;
            const f32 dy = b.center_yup.y - camera_yup.y;
            const f32 dz = b.center_yup.z - camera_yup.z;
            alphas.push_back({i, dx * dx + dy * dy + dz * dz});
        } else if (b.blend_mode == 2u) {
            out.additive_indices.push_back(i);
        }
    }
    std::sort(alphas.begin(), alphas.end(), [](const AlphaEntry& a, const AlphaEntry& b) {
        return a.dist_sq > b.dist_sq;
    });
    out.alpha_indices.reserve(alphas.size());
    for (const auto& a : alphas) {
        out.alpha_indices.push_back(a.idx);
    }
    return out;
}

SceneFxUniforms build_scene_fx_uniforms(const FrameInput& input, bool is_viewmodel) noexcept {
    SceneFxUniforms fx{};
    const u32 count = std::min(input.dynamic_light_count, kMaxDynamicPointLights);
    for (u32 i = 0u; i < count; ++i) {
        const auto& dl = input.dynamic_lights[i];
        fx.dlight_pos_radius[i][0] = dl.position_yup.x;
        fx.dlight_pos_radius[i][1] = dl.position_yup.y;
        fx.dlight_pos_radius[i][2] = dl.position_yup.z;
        fx.dlight_pos_radius[i][3] = std::max(dl.radius, 0.0f);
        fx.dlight_color_min[i][0] = std::max(dl.color.x, 0.0f);
        fx.dlight_color_min[i][1] = std::max(dl.color.y, 0.0f);
        fx.dlight_color_min[i][2] = std::max(dl.color.z, 0.0f);
        fx.dlight_color_min[i][3] = std::clamp(dl.min_light, 0.0f, 1.0f);
    }

    if (is_viewmodel) {
        fx.fog_color_density[0] = std::clamp(input.viewmodel_ambient_rgb.x, 0.05f, 2.0f);
        fx.fog_color_density[1] = std::clamp(input.viewmodel_ambient_rgb.y, 0.05f, 2.0f);
        fx.fog_color_density[2] = std::clamp(input.viewmodel_ambient_rgb.z, 0.05f, 2.0f);
        fx.fog_color_density[3] = 0.0f;
    } else {
        fx.fog_color_density[0] = std::clamp(input.fog.color.x, 0.0f, 1.0f);
        fx.fog_color_density[1] = std::clamp(input.fog.color.y, 0.0f, 1.0f);
        fx.fog_color_density[2] = std::clamp(input.fog.color.z, 0.0f, 1.0f);
        fx.fog_color_density[3] = !input.fog.enabled
            ? 0.0f
            : ((input.fog.density > 1e-6f) ? input.fog.density : -1.0f);
    }

    const f32 fog_start = std::max(input.fog.start_dist, 0.0f);
    const f32 fog_end = std::max(input.fog.end_dist, fog_start + 1.0f);
    fx.fog_range_gamma[0] = fog_start;
    fx.fog_range_gamma[1] = fog_end;
    fx.fog_range_gamma[2] = 2.5f / std::clamp(input.gamma, 1.8f, 3.2f);
    fx.fog_range_gamma[3] = std::clamp(input.brightness, 0.0f, 2.0f) * 0.12f;

    fx.camera_nvg[0] = input.camera_position.x;
    fx.camera_nvg[1] = input.camera_position.y;
    fx.camera_nvg[2] = input.camera_position.z;
    fx.camera_nvg[3] = input.nightvision_on ? 1.0f : 0.0f;

    fx.fx_params[0] = static_cast<f32>(count);
    fx.fx_params[1] = is_viewmodel ? 1.0f : 0.0f;
    fx.fx_params[2] = input.underwater_warp ? 1.0f : 0.0f;
    fx.fx_params[3] = input.time_seconds;
    return fx;
}

Vec2 pack_studio_ambient_rgb(Vec3 rgb) noexcept {
    const f32 rq = std::floor(std::clamp(rgb.x * 0.5f, 0.0f, 1.0f) * 254.0f + 0.5f);
    const f32 gq = std::floor(std::clamp(rgb.y * 0.5f, 0.0f, 1.0f) * 254.0f + 0.5f);
    const f32 bq = std::floor(std::clamp(rgb.z * 0.5f, 0.0f, 1.0f) * 254.0f + 0.5f);
    return Vec2{1.0f + rq * 256.0f + gq, bq};
}

Vec3 unpack_studio_ambient_rgb(Vec2 lm_uv) noexcept {
    if (lm_uv.x < 0.5f) {
        return Vec3{1.0f, 1.0f, 1.0f};
    }
    const f32 packed_rg = std::floor(lm_uv.x - 1.0f + 0.5f);
    const f32 rq = std::floor(packed_rg / 256.0f);
    const f32 gq = packed_rg - rq * 256.0f;
    const f32 bq = std::floor(lm_uv.y + 0.5f);
    constexpr f32 kScale = 2.0f / 254.0f;
    return Vec3{rq * kScale, gq * kScale, bq * kScale};
}

f32 evaluate_goldsrc_renderfx_alpha(
    u8 render_fx,
    f32 base_alpha,
    f32 time_seconds,
    Vec3 pos_yup,
    Vec3 camera_yup
) noexcept {
    const f32 base = std::clamp(base_alpha, 0.0f, 1.0f);
    const f32 t = time_seconds;
    switch (render_fx) {
        case 0u: // kRenderFxNone
        case 14u: // kRenderFxNoDissipation
        case 17u: // kRenderFxDeadPlayer
            return base;
        case 1u: // kRenderFxPulseSlow
            return std::clamp(base + (16.0f / 255.0f) * std::sin(t * 2.0f), 0.0f, 1.0f);
        case 2u: // kRenderFxPulseFast
            return std::clamp(base + (16.0f / 255.0f) * std::sin(t * 8.0f), 0.0f, 1.0f);
        case 3u: // kRenderFxPulseSlowWide
            return std::clamp(base + (64.0f / 255.0f) * std::sin(t * 2.0f), 0.0f, 1.0f);
        case 4u: // kRenderFxPulseFastWide
            return std::clamp(base + (64.0f / 255.0f) * std::sin(t * 8.0f), 0.0f, 1.0f);
        case 5u: // kRenderFxFadeSlow
            return std::clamp(base - 0.15f * std::fmod(std::max(t, 0.0f), 6.0f), 0.0f, 1.0f);
        case 6u: // kRenderFxFadeFast
            return std::clamp(base - 0.60f * std::fmod(std::max(t, 0.0f), 2.0f), 0.0f, 1.0f);
        case 7u: // kRenderFxSolidSlow
            return std::clamp(base + 0.15f * std::fmod(std::max(t, 0.0f), 6.0f), 0.0f, 1.0f);
        case 8u: // kRenderFxSolidFast
            return std::clamp(base + 0.60f * std::fmod(std::max(t, 0.0f), 2.0f), 0.0f, 1.0f);
        case 9u: // kRenderFxStrobeSlow
            return (std::sin(t * 4.0f) >= 0.0f) ? base : 0.0f;
        case 10u: // kRenderFxStrobeFast
            return (std::sin(t * 16.0f) >= 0.0f) ? base : 0.0f;
        case 11u: // kRenderFxStrobeFaster
            return (std::sin(t * 36.0f) >= 0.0f) ? base : 0.0f;
        case 12u: // kRenderFxFlickerSlow
            return std::clamp(base * (0.78f + 0.22f * 0.5f * (std::sin(t * 17.0f) + std::sin(t * 4.3f))), 0.0f, 1.0f);
        case 13u: // kRenderFxFlickerFast
            return std::clamp(base * (0.72f + 0.28f * 0.5f * (std::sin(t * 31.0f) + std::sin(t * 11.7f))), 0.0f, 1.0f);
        case 15u: // kRenderFxDistort
        case 16u: { // kRenderFxHologram
            const f32 dx = pos_yup.x - camera_yup.x;
            const f32 dy = pos_yup.y - camera_yup.y;
            const f32 dz = pos_yup.z - camera_yup.z;
            const f32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            const f32 dist_fade = (render_fx == 16u)
                ? std::clamp(1.0f - (dist - 360.0f) / 900.0f, 0.15f, 1.0f)
                : 1.0f;
            const f32 scan = 0.44f + 0.42f * std::abs(std::sin(t * 11.0f + pos_yup.y * 0.14f));
            return std::clamp(std::max(base, 0.55f) * dist_fade * scan, 0.05f, 1.0f);
        }
        case 18u: // kRenderFxExplode
            return std::clamp(base * (0.75f + 0.25f * std::sin(t * 28.0f)), 0.0f, 1.0f);
        case 19u: // kRenderFxGlowShell
            return std::clamp(std::max(base, 0.35f) * (0.80f + 0.20f * std::sin(t * 6.0f)), 0.05f, 1.0f);
        default:
            return base;
    }
}

Vec3 compute_camera_up_with_roll(
    Vec3 forward,
    f32 roll_radians,
    bool underwater_warp,
    f32 time_seconds
) noexcept {
    const f32 total_roll = roll_radians + (underwater_warp ? (0.015f * std::sin(time_seconds * 1.7f)) : 0.0f);
    if (std::abs(total_roll) < 1e-5f) {
        return Vec3{0.0f, 1.0f, 0.0f};
    }
    const Vec3 fwd = math::normalize(forward);
    Vec3 right = math::cross(fwd, Vec3{0.0f, 1.0f, 0.0f});
    if (math::length(right) < 1e-4f) {
        return Vec3{0.0f, 1.0f, 0.0f};
    }
    right = math::normalize(right);
    const Vec3 base_up = math::normalize(math::cross(right, fwd));
    const f32 c = std::cos(total_roll);
    const f32 s = std::sin(total_roll);
    return math::normalize(Vec3{
        base_up.x * c + right.x * s,
        base_up.y * c + right.y * s,
        base_up.z * c + right.z * s
    });
}

std::vector<u8> build_procedural_decal_atlas_rgba8(u32& out_width, u32& out_height) {
    constexpr u32 kTile = 32u;
    constexpr u32 kW = 128u;
    constexpr u32 kH = 128u;
    out_width = kW;
    out_height = kH;
    std::vector<u8> rgba(kW * kH * 4u, 0u);

    for (u32 qy = 0u; qy < 3u; ++qy) {
        for (u32 qx = 0u; qx < 4u; ++qx) {
            const u32 quad = qy * 4u + qx;
            for (u32 ly = 0u; ly < kTile; ++ly) {
                for (u32 lx = 0u; lx < kTile; ++lx) {
                    const f32 nx = (static_cast<f32>(lx) + 0.5f) / static_cast<f32>(kTile) * 2.0f - 1.0f;
                    const f32 ny = (static_cast<f32>(ly) + 0.5f) / static_cast<f32>(kTile) * 2.0f - 1.0f;
                    const f32 r = std::sqrt(nx * nx + ny * ny);
                    const f32 ang = std::atan2(ny, nx);
                    const u32 gx = qx * kTile + lx;
                    const u32 gy = qy * kTile + ly;
                    const std::size_t o = (static_cast<std::size_t>(gy) * kW + gx) * 4u;

                    if (quad == 0u) {
                        // Q0 (Concrete/Stone): dark crater core + dusty chipped spall ring
                        const f32 chip = 0.08f * std::sin(ang * 7.0f) + 0.05f * std::cos(ang * 11.0f);
                        const f32 re = r + chip;
                        if (re < 0.34f) {
                            rgba[o + 0] = 20u; rgba[o + 1] = 19u; rgba[o + 2] = 18u; rgba[o + 3] = 242u;
                        } else if (re < 0.86f) {
                            const f32 t = (re - 0.34f) / 0.52f;
                            const f32 shade = 64.0f + 58.0f * t;
                            const f32 a = (1.0f - t) * (1.0f - t) * 215.0f;
                            rgba[o + 0] = static_cast<u8>(shade);
                            rgba[o + 1] = static_cast<u8>(shade * 0.97f);
                            rgba[o + 2] = static_cast<u8>(shade * 0.93f);
                            rgba[o + 3] = static_cast<u8>(std::clamp(a, 0.0f, 255.0f));
                        }
                    } else if (quad == 1u) {
                        // Q1 (Metal/Grate): sharp punch hole + bright metallic rim highlight
                        if (r < 0.28f) {
                            rgba[o + 0] = 10u; rgba[o + 1] = 12u; rgba[o + 2] = 16u; rgba[o + 3] = 248u;
                        } else if (r < 0.48f) {
                            const f32 rim = 165.0f + 55.0f * std::cos(ang - 0.8f);
                            rgba[o + 0] = static_cast<u8>(std::clamp(rim * 0.92f, 0.0f, 255.0f));
                            rgba[o + 1] = static_cast<u8>(std::clamp(rim * 0.96f, 0.0f, 255.0f));
                            rgba[o + 2] = static_cast<u8>(std::clamp(rim, 0.0f, 255.0f));
                            rgba[o + 3] = 225u;
                        } else if (r < 0.78f) {
                            const f32 t = (r - 0.48f) / 0.30f;
                            rgba[o + 0] = 52u; rgba[o + 1] = 58u; rgba[o + 2] = 66u;
                            rgba[o + 3] = static_cast<u8>(std::clamp((1.0f - t) * 140.0f, 0.0f, 255.0f));
                        }
                    } else if (quad == 4u) {
                        // Q4 (Wood/Tile): elongated splinter streaks + warm dark bark core
                        const f32 streak = 0.14f * std::abs(std::cos(ang * 2.0f));
                        const f32 rw = r - streak;
                        if (rw < 0.30f) {
                            rgba[o + 0] = 30u; rgba[o + 1] = 18u; rgba[o + 2] = 10u; rgba[o + 3] = 238u;
                        } else if (rw < 0.82f) {
                            const f32 t = (rw - 0.30f) / 0.52f;
                            rgba[o + 0] = static_cast<u8>(88.0f + 44.0f * t);
                            rgba[o + 1] = static_cast<u8>(58.0f + 30.0f * t);
                            rgba[o + 2] = static_cast<u8>(32.0f + 16.0f * t);
                            rgba[o + 3] = static_cast<u8>(std::clamp((1.0f - t) * (1.0f - t) * 210.0f, 0.0f, 255.0f));
                        }
                    } else if (quad == 5u) {
                        // Q5 (Explosion Scorch): radial soot starburst crater
                        const f32 rays = 0.12f * std::sin(ang * 9.0f) + 0.07f * std::cos(ang * 15.0f);
                        const f32 rs = r + rays;
                        if (rs < 0.92f) {
                            const f32 t = std::clamp(rs / 0.92f, 0.0f, 1.0f);
                            const f32 soot = 10.0f + 28.0f * t;
                            const f32 a = std::pow(1.0f - t, 1.45f) * 245.0f;
                            rgba[o + 0] = static_cast<u8>(soot * 1.08f);
                            rgba[o + 1] = static_cast<u8>(soot * 0.95f);
                            rgba[o + 2] = static_cast<u8>(soot * 0.84f);
                            rgba[o + 3] = static_cast<u8>(std::clamp(a, 0.0f, 255.0f));
                        }
                    } else {
                        // Q2/Q3/Q6/Q7 (Blood Splatter & Arterial Headshot Spray — GoldSrc {blood1..6 style):
                        const f32 phase = static_cast<f32>(quad) * 1.37f;
                        const f32 lobes = 0.16f * std::sin(ang * 5.0f + phase)
                                        + 0.11f * std::cos(ang * 9.0f - phase * 0.7f)
                                        + 0.06f * std::sin(ang * 14.0f + phase * 1.9f);
                        const f32 rb = r + lobes;
                        const bool is_heavy = (quad == 3u || quad == 7u);
                        const f32 max_r = is_heavy ? 0.90f : 0.78f;
                        // Satellite droplets around main crimson pool
                        const f32 drop_ang = std::fmod(ang + 3.14159265f + phase, 1.0471975f) - 0.5235987f;
                        const f32 drop_d = std::hypot(r - (max_r * 0.92f), drop_ang * 0.55f);
                        if (rb < max_r || drop_d < 0.11f) {
                            const f32 t = (rb < max_r) ? std::clamp(rb / max_r, 0.0f, 1.0f) : 0.65f;
                            const f32 red = (is_heavy ? 148.0f : 132.0f) - 52.0f * t;
                            const f32 grn = 8.0f + 8.0f * (1.0f - t);
                            const f32 blu = 8.0f + 6.0f * (1.0f - t);
                            const f32 alpha = (rb < max_r * 0.62f)
                                ? 238.0f
                                : std::clamp((1.0f - (t - 0.62f) / 0.38f) * 228.0f, 45.0f, 238.0f);
                            rgba[o + 0] = static_cast<u8>(std::clamp(red, 45.0f, 175.0f));
                            rgba[o + 1] = static_cast<u8>(grn);
                            rgba[o + 2] = static_cast<u8>(blu);
                            rgba[o + 3] = static_cast<u8>(alpha);
                        }
                    }
                    if (qy == 2u) {
                        // Row 2 (Q8..Q11): Classic GoldSrc impulse 201 spraypaint stencil emblems (cl_logo 0..3)
                        rgba[o + 0] = 0u; rgba[o + 1] = 0u; rgba[o + 2] = 0u; rgba[o + 3] = 0u;
                        auto seg_dist = [](f32 px, f32 py, f32 ax, f32 ay, f32 bx, f32 by) noexcept {
                            const f32 vx = bx - ax, vy = by - ay;
                            const f32 wx = px - ax, wy = py - ay;
                            const f32 len2 = vx * vx + vy * vy;
                            const f32 t = (len2 > 1e-6f) ? std::clamp((wx * vx + wy * vy) / len2, 0.0f, 1.0f) : 0.0f;
                            return std::hypot(px - (ax + vx * t), py - (ay + vy * t));
                        };
                        bool paint = false;
                        u8 pr = 251u, pg = 126u, pb = 20u;
                        if (qx == 0u) {
                            // cl_logo 0: Amber Half-Life Lambda Circle
                            const bool ring = (r >= 0.72f && r <= 0.88f);
                            const f32 d1 = seg_dist(nx, ny, -0.26f, -0.46f,  0.04f,  0.46f);
                            const f32 d2 = seg_dist(nx, ny, -0.04f,  0.12f,  0.32f, -0.46f);
                            const f32 d3 = seg_dist(nx, ny, -0.20f,  0.46f,  0.04f,  0.46f);
                            paint = ring || (std::min({d1, d2, d3}) < 0.105f);
                            pr = 251u; pg = 126u; pb = 20u;
                        } else if (qx == 1u) {
                            // cl_logo 1: CT Tactical Crest & Reticle
                            const bool ring = (r >= 0.68f && r <= 0.84f);
                            const bool cross = (std::abs(nx) < 0.085f && std::abs(ny) < 0.62f) ||
                                               (std::abs(ny) < 0.085f && std::abs(nx) < 0.62f);
                            const bool core_gap = (r < 0.18f);
                            paint = ring || (cross && !core_gap);
                            pr = 56u; pg = 152u; pb = 244u;
                        } else if (qx == 2u) {
                            // cl_logo 2: Crimson 5-Point Star Stencil
                            const f32 star_r = 0.44f + 0.36f * std::cos(ang * 5.0f - 1.5707963f);
                            paint = (r < star_r) || (r >= 0.80f && r <= 0.90f);
                            pr = 232u; pg = 48u; pb = 40u;
                        } else {
                            // cl_logo 3: Classic 90s GoldSrc Acid-Yellow Smiley Stencil
                            const bool face = (r < 0.82f);
                            const bool eye_l = (std::hypot(nx + 0.28f, ny + 0.22f) < 0.13f);
                            const bool eye_r = (std::hypot(nx - 0.28f, ny + 0.22f) < 0.13f);
                            const bool smile = (ny > 0.05f && r >= 0.40f && r <= 0.56f && std::abs(nx) < 0.48f);
                            paint = face && !eye_l && !eye_r && !smile;
                            pr = 245u; pg = 212u; pb = 32u;
                        }
                        if (paint) {
                            const f32 grain = 0.92f + 0.08f * std::sin(nx * 19.0f + ny * 23.0f);
                            rgba[o + 0] = static_cast<u8>(std::clamp(static_cast<f32>(pr) * grain, 0.0f, 255.0f));
                            rgba[o + 1] = static_cast<u8>(std::clamp(static_cast<f32>(pg) * grain, 0.0f, 255.0f));
                            rgba[o + 2] = static_cast<u8>(std::clamp(static_cast<f32>(pb) * grain, 0.0f, 255.0f));
                            rgba[o + 3] = 232u;
                        }
                    }
                }
            }
        }
    }
    return rgba;
}

std::vector<u8> load_pipeline_cache_bytes(const std::string& path) {
    if (path.empty()) return {};
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) return {};
    const std::streamoff sz = in.tellg();
    if (sz <= 0 || sz > 32 * 1024 * 1024) return {};
    in.seekg(0, std::ios::beg);
    std::vector<u8> bytes(static_cast<std::size_t>(sz));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), sz)) {
        return {};
    }
    return bytes;
}

bool save_pipeline_cache_bytes(const std::string& path, std::span<const u8> data) {
    if (path.empty() || data.empty()) return false;
    const std::filesystem::path target_path(path);
    const std::filesystem::path tmp_path(path + ".tmp");
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            std::error_code rm_ec;
            std::filesystem::remove(tmp_path, rm_ec);
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp_path, target_path, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp_path, rm_ec);
        return false;
    }
    return true;
}

} // namespace gsr::rhi
