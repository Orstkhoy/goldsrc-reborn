#include "test_harness.hpp"

#include "gsr/rhi/rhi_device.hpp"
#include "gsr/rhi/rhi_types.hpp"

#include <cmath>

namespace {

void test_rt_denoiser_mutual_exclusion_and_upscaler_contracts() {
    using namespace gsr;

    // 1. Default config keeps classic raster untouched (r_rt_mode == Off)
    {
        rhi::RayTracingConfig cfg{};
        rhi::RayTracingCaps caps{};
        caps.hardware_supported = true;
        caps.inline_ray_query_supported = true;
        caps.dlss_rr_available = true;
        expect(cfg.mode == rhi::RayTracingMode::Off,
               "RT PR1: Default RayTracingConfig::mode is Off (untouched classic raster)");
        expect(rhi::resolve_effective_rt_denoiser(cfg, caps) == rhi::RtDenoiserBackend::Off,
               "RT PR1: Denoiser stays Off when r_rt_mode is Off");
        const auto st = rhi::build_ray_tracing_status(cfg, caps, {1920u, 1080u}, true);
        expect(!st.active && st.active_mode == rhi::RayTracingMode::Off &&
               st.render_extent.width == 1920u && st.render_extent.height == 1080u &&
               std::abs(st.mip_lod_bias) < 1e-6f && st.status_label == "OFF",
               "RT PR1: build_ray_tracing_status leaves classic raster inactive and native-res");
    }

    // 2. Strict denoiser mutual exclusion: SVGF NEVER stacks with DLSS-RR or FSR Ray Regeneration
    {
        rhi::RayTracingConfig cfg{};
        cfg.mode = rhi::RayTracingMode::FullRelight;
        cfg.denoiser = rhi::RtDenoiserBackend::Auto;

        rhi::RayTracingCaps nv_caps{};
        nv_caps.hardware_supported = true;
        nv_caps.inline_ray_query_supported = true;
        nv_caps.dlss_rr_available = true;
        nv_caps.dlss_sr_available = true;
        nv_caps.dlss_g_available = true;

        const auto nv_auto = rhi::build_ray_tracing_status(cfg, nv_caps, {2560u, 1440u}, true);
        expect(nv_auto.active &&
               nv_auto.active_denoiser == rhi::RtDenoiserBackend::DlssRayReconstruction &&
               nv_auto.svgf_bypassed_for_ai_denoiser,
               "RT PR1: Auto denoiser selects DLSS-RR and bypasses SVGF when sl.dlss_d is available");

        rhi::RayTracingCaps amd_caps{};
        amd_caps.hardware_supported = true;
        amd_caps.inline_ray_query_supported = true;
        amd_caps.fsr_ray_regen_available = true;
        amd_caps.fsr_upscaler_available = true;
        amd_caps.fsr_fg_available = true;

        const auto amd_auto = rhi::build_ray_tracing_status(cfg, amd_caps, {2560u, 1440u}, true);
        expect(amd_auto.active &&
               amd_auto.active_denoiser == rhi::RtDenoiserBackend::FsrRayRegeneration &&
               amd_auto.svgf_bypassed_for_ai_denoiser,
               "RT PR1: Auto denoiser selects FSR Ray Regeneration and bypasses SVGF when available");

        // Graceful SVGF fallback when no vendor AI denoiser DLL is present
        rhi::RayTracingCaps base_caps{};
        base_caps.hardware_supported = true;
        base_caps.inline_ray_query_supported = true;
        cfg.denoiser = rhi::RtDenoiserBackend::DlssRayReconstruction;
        const auto fallback_dlss = rhi::build_ray_tracing_status(cfg, base_caps, {1920u, 1080u}, true);
        expect(fallback_dlss.active_denoiser == rhi::RtDenoiserBackend::Svgf &&
               !fallback_dlss.svgf_bypassed_for_ai_denoiser,
               "RT PR1: Unavailable DLSS-RR falls back cleanly to built-in SVGF");

        cfg.denoiser = rhi::RtDenoiserBackend::FsrRayRegeneration;
        const auto fallback_fsr = rhi::build_ray_tracing_status(cfg, base_caps, {1920u, 1080u}, true);
        expect(fallback_fsr.active_denoiser == rhi::RtDenoiserBackend::Svgf &&
               !fallback_fsr.svgf_bypassed_for_ai_denoiser,
               "RT PR1: Unavailable FSR Ray Regeneration falls back cleanly to built-in SVGF");

        // Explicit SVGF override works even when DLSS-RR is available
        cfg.denoiser = rhi::RtDenoiserBackend::Svgf;
        const auto forced_svgf = rhi::build_ray_tracing_status(cfg, nv_caps, {1920u, 1080u}, true);
        expect(forced_svgf.active_denoiser == rhi::RtDenoiserBackend::Svgf &&
               !forced_svgf.svgf_bypassed_for_ai_denoiser,
               "RT PR1: Explicit SVGF selection overrides AI denoiser cleanly");

        // Explicit Off disables denoising (raw noisy RT)
        cfg.denoiser = rhi::RtDenoiserBackend::Off;
        expect(rhi::resolve_effective_rt_denoiser(cfg, nv_caps) == rhi::RtDenoiserBackend::Off,
               "RT PR1: Explicit Off disables all RT denoisers");
    }

    // 3. Render extent scaling, mip-LOD bias, and Halton (2, 3) sub-pixel jitter
    {
        const rhi::Extent2D disp{1920u, 1080u};
        const auto native_ext = rhi::compute_upscaler_render_extent(disp, rhi::UpscalerBackend::DlssSr, rhi::UpscalerQuality::NativeAA);
        expect(native_ext.width == 1920u && native_ext.height == 1080u,
               "RT PR1: NativeAA preserves full display resolution");
        expect(std::abs(rhi::compute_upscaler_mip_bias(native_ext.width, disp.width)) < 1e-6f,
               "RT PR1: Native resolution mip-LOD bias is 0.0");

        const auto qual_ext = rhi::compute_upscaler_render_extent(disp, rhi::UpscalerBackend::DlssSr, rhi::UpscalerQuality::Quality);
        expect(qual_ext.width == 1280u && qual_ext.height == 720u,
               "RT PR1: Quality preset (1.5x) computes 1280x720 from 1920x1080");
        const f32 qual_bias = rhi::compute_upscaler_mip_bias(qual_ext.width, disp.width);
        expect(qual_bias < -0.58f && qual_bias > -0.59f,
               "RT PR1: Quality preset mip-LOD bias equals -log2(1.5)");

        const auto perf_ext = rhi::compute_upscaler_render_extent(disp, rhi::UpscalerBackend::Fsr, rhi::UpscalerQuality::Performance);
        expect(perf_ext.width == 960u && perf_ext.height == 540u,
               "RT PR1: Performance preset (2.0x) computes 960x540 from 1920x1080");
        expect(std::abs(rhi::compute_upscaler_mip_bias(perf_ext.width, disp.width) + 1.0f) < 1e-4f,
               "RT PR1: Performance preset (2.0x) mip-LOD bias equals -1.0");
        expect(rhi::compute_jitter_phase_count(native_ext.width, disp.width) == 16u &&
               rhi::compute_jitter_phase_count(perf_ext.width, disp.width) == 32u,
               "RT PR1: Jitter phase count scales from 16 (native) to 32 (2x upscale)");

        const Vec2 j0 = rhi::halton_jitter_pixels(0u, 16u);
        const Vec2 j1 = rhi::halton_jitter_pixels(1u, 16u);
        const Vec2 j16 = rhi::halton_jitter_pixels(16u, 16u);
        expect(j0.x >= -0.5f && j0.x <= 0.5f && j0.y >= -0.5f && j0.y <= 0.5f,
               "RT PR1: Halton (2, 3) jitter stays within [-0.5, +0.5] render pixels");
        expect(std::abs(j0.x - j1.x) > 0.1f && std::abs(j0.x - j16.x) < 1e-6f && std::abs(j0.y - j16.y) < 1e-6f,
               "RT PR1: Halton jitter sequence advances per frame and wraps deterministically by phase_count");
    }

    // 4. CVar enum parsing
    {
        expect(rhi::parse_rt_denoiser_backend("dlss_rr") == rhi::RtDenoiserBackend::DlssRayReconstruction &&
               rhi::parse_rt_denoiser_backend("fsr_rr") == rhi::RtDenoiserBackend::FsrRayRegeneration &&
               rhi::parse_rt_denoiser_backend("svgf") == rhi::RtDenoiserBackend::Svgf &&
               rhi::parse_rt_denoiser_backend("off") == rhi::RtDenoiserBackend::Off &&
               rhi::parse_rt_denoiser_backend("auto") == rhi::RtDenoiserBackend::Auto,
               "RT PR1: parse_rt_denoiser_backend handles all denoiser tokens");
        expect(rhi::parse_upscaler_backend("dlss") == rhi::UpscalerBackend::DlssSr &&
               rhi::parse_upscaler_backend("fsr") == rhi::UpscalerBackend::Fsr &&
               rhi::parse_upscaler_backend("dlss5") == rhi::UpscalerBackend::DlssNeuralRender &&
               rhi::parse_upscaler_backend("auto") == rhi::UpscalerBackend::Auto &&
               rhi::parse_upscaler_backend("off") == rhi::UpscalerBackend::Off,
               "RT PR1: parse_upscaler_backend handles all upscaler tokens");
        expect(rhi::parse_upscaler_quality("native") == rhi::UpscalerQuality::NativeAA &&
               rhi::parse_upscaler_quality("balanced") == rhi::UpscalerQuality::Balanced &&
               rhi::parse_upscaler_quality("performance") == rhi::UpscalerQuality::Performance &&
               rhi::parse_upscaler_quality("ultra_performance") == rhi::UpscalerQuality::UltraPerformance,
               "RT PR1: parse_upscaler_quality handles all quality presets");
        expect(rhi::parse_frame_gen_mode("dlss_g") == rhi::FrameGenMode::DlssG &&
               rhi::parse_frame_gen_mode("fsr_fg") == rhi::FrameGenMode::FsrFg &&
               rhi::parse_frame_gen_mode("auto") == rhi::FrameGenMode::Auto,
               "RT PR1: parse_frame_gen_mode handles all frame-gen tokens");
        expect(rhi::parse_low_latency_mode("on") == rhi::LowLatencyMode::On &&
               rhi::parse_low_latency_mode("boost") == rhi::LowLatencyMode::OnBoost &&
               rhi::parse_low_latency_mode("off") == rhi::LowLatencyMode::Off,
               "RT PR1: parse_low_latency_mode handles Reflex modes");
    }
}

void test_rt_canary_shaders_and_engine_cvars() {
    using namespace gsr;

    // 1. Embedded canary shader binary validation (SPIR-V 1.4 Vulkan 1.2 + DXIL SM 6.5)
    expect(rhi::validate_embedded_rt_canary_shaders(),
           "RT PR1: Embedded Vulkan 1.2 SPIR-V and DX12 SM 6.5 DXIL canary shaders have valid headers");
#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
    expect(rhi::is_vk_rt_shaders_compiled_in(),
           "RT PR1: Vulkan builds compile and embed GL_EXT_ray_query SPIR-V 1.4 canary shader");
#endif
#if defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12
    expect(rhi::is_dxil_rt_shaders_compiled_in(),
           "RT PR1: Windows DX12 builds compile and embed DXC SM 6.5 RayQuery DXIL canary shader");
#endif

    // 2. End-to-end Engine CVar registration, bounds clamping & Null RHI status forwarding
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.enable_gpu_validation = false;
    cfg.load_default_testchamber = false;

    runtime::Engine eng;
    auto init_res = eng.initialize(cfg);
    expect(init_res.ok(), "RT PR1: Headless Null-RHI Engine initializes cleanly with RT CVars");
    if (!init_res) {
        return;
    }

    expect(eng.console().get_int("r_rt_mode", -1) == 0 &&
           eng.console().get_int("r_rt_debug", -1) == 0 &&
           eng.console().get_bool("r_rt_shadows", false) &&
           eng.console().get_bool("r_rt_reflections", false) &&
           eng.console().get_bool("r_rt_ao", false) &&
           eng.console().get_bool("r_rt_gi", false) &&
           eng.console().get_bool("r_rt_emissive", false) &&
           eng.console().get_string("r_rt_denoiser", "") == "auto" &&
           eng.console().get_string("r_upscaler", "") == "off" &&
           eng.console().get_string("r_upscaler_quality", "") == "quality" &&
           eng.console().get_string("r_frame_gen", "") == "off" &&
           eng.console().get_string("r_reflex", "") == "off",
           "RT PR1: Engine registers all 12 Ray Tracing / Denoiser / Upscaler / FrameGen CVars with safe defaults");

    // Bounds clamping on r_rt_mode [0..2] and r_rt_debug [0..10]
    (void)eng.execute_command("r_rt_mode 99");
    (void)eng.execute_command("r_rt_debug 42");
    expect(eng.console().get_int("r_rt_mode", -1) == 2 &&
           eng.console().get_int("r_rt_debug", -1) == 10,
           "RT PR1: r_rt_mode and r_rt_debug clamp cleanly to valid enum bounds");

    rhi::FrameInput frame{};
    expect(eng.render_frame(frame), "RT PR1: Engine::render_frame forwards RayTracingConfig cleanly");
    const auto st = eng.ray_tracing_status();
    expect(!st.hardware_supported && !st.active && st.status_label == "NULL RHI (NO HW RT)",
           "RT PR1: Null RHI reports non-RT hardware cleanly when r_rt_mode > 0");

    (void)eng.execute_command("r_rt_mode 0");
    expect(eng.render_frame(frame) && eng.ray_tracing_status().status_label == "OFF",
           "RT PR1: Restoring r_rt_mode 0 returns status cleanly to OFF");

    eng.shutdown();
}

} // namespace

void run_rt_foundation_tests() {
    test_rt_denoiser_mutual_exclusion_and_upscaler_contracts();
    test_rt_canary_shaders_and_engine_cvars();
}
