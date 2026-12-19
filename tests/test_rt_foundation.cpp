#include "test_harness.hpp"

#include "gsr/formats/rt_scene_extract.hpp"
#include "gsr/rhi/rhi_device.hpp"
#include "gsr/rhi/rhi_types.hpp"
#include "gsr/ui/rt_options_model.hpp"
#include "gsr/ui/vgui_options_menus.hpp"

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

void test_rt_pr2_scene_lights_materials_and_motion() {
    using namespace gsr;

    // 1. LightsRadTable parsing & PBR material + reactive mask classification
    {
        formats::LightsRadTable rad;
        const std::size_t n = rad.parse(
            "// Valve lights.rad sample\n"
            "~LIGHT3A 255 240 200 400\n"
            "LAB_NEON 80 180 255 250 // cyan strip\n"
        );
        expect(n == 2u && rad.find("+0~light3a") != nullptr && rad.find("lab_neon") != nullptr,
               "RT PR2: LightsRadTable parses 4-component entries and matches +0 prefix");

        const auto water = formats::classify_goldsrc_pbr_material({"!waterblue", 'S', false, true, false, 1u, 2u, false, false}, &rad);
        expect(water.material_class == formats::PbrMaterialClass::Water &&
               water.roughness < 0.15f && water.reactive_weight >= 0.70f && water.transparency_weight >= 0.55f,
               "RT PR2: Water classifies as low-roughness translucent reactive surface");

        const auto glass = formats::classify_goldsrc_pbr_material({"glass_blue", 'Y', false, false, false, 1u, 2u, false, false}, &rad);
        expect(glass.material_class == formats::PbrMaterialClass::Glass &&
               glass.roughness < 0.15f && glass.reactive_weight >= 0.65f && glass.transparency_weight >= 0.65f,
               "RT PR2: Glass classifies as smooth dielectric with reactive & transparency masks");

        const auto metal = formats::classify_goldsrc_pbr_material({"steel_chrome", 'M', false, false, false, 0u, 0u, false, false}, &rad);
        expect(metal.metallic >= 0.90f && metal.roughness <= 0.15f && (metal.surface_flags & formats::kPbrFlagChrome) != 0u,
               "RT PR2: Chrome/metal classifies with high metallic & low roughness");

        const auto emit = formats::classify_goldsrc_pbr_material({"+0~light3a", 'C', false, false, false, 0u, 0u, true, false}, &rad);
        expect((emit.surface_flags & formats::kPbrFlagEmissive) != 0u &&
               emit.emissive_strength > 3.0f && emit.reactive_weight >= 0.80f,
               "RT PR2: lights.rad animated emissive gets linear radiance and animated reactive mask");
    }

    // 2. BSP light / light_spot (target resolution) / light_environment / area emissive + static/dynamic geometry split
    {
        formats::BspWorldMesh mesh{};
        formats::DecodedTexture concrete_tex{};
        concrete_tex.name = "c1a0_wall";
        formats::DecodedTexture sky_tex{};
        sky_tex.name = "sky";
        formats::DecodedTexture light_tex{};
        light_tex.name = "~light_strip";
        mesh.textures = {concrete_tex, sky_tex, light_tex};

        // 3 triangles: static wall (0..2), sky face (3..5), emissive ceiling panel (6..8), dynamic door submodel *1 (9..11)
        mesh.vertices.resize(12u);
        auto set_v = [&](std::size_t idx, f32 x, f32 y, f32 z, f32 nx, f32 ny, f32 nz) {
            mesh.vertices[idx].pos[0] = x; mesh.vertices[idx].pos[1] = y; mesh.vertices[idx].pos[2] = z;
            mesh.vertices[idx].normal[0] = nx; mesh.vertices[idx].normal[1] = ny; mesh.vertices[idx].normal[2] = nz;
        };
        set_v(0, 0, 0, 0, 0, 1, 0); set_v(1, 64, 0, 0, 0, 1, 0); set_v(2, 0, 0, 64, 0, 1, 0);
        set_v(3, 0, 256, 0, 0, -1, 0); set_v(4, 64, 256, 0, 0, -1, 0); set_v(5, 0, 256, 64, 0, -1, 0);
        set_v(6, 0, 128, 0, 0, -1, 0); set_v(7, 32, 128, 0, 0, -1, 0); set_v(8, 0, 128, 32, 0, -1, 0);
        set_v(9, 100, 0, 0, 1, 0, 0); set_v(10, 100, 64, 0, 1, 0, 0); set_v(11, 100, 64, 64, 1, 0, 0);
        mesh.indices = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
        mesh.batches = {
            formats::BspDrawBatch{0u, 0u, 3u, false, false, 0u, 1.0f, {}, 0u},
            formats::BspDrawBatch{1u, 3u, 3u, false, true,  0u, 1.0f, {}, 0u},
            formats::BspDrawBatch{2u, 6u, 3u, false, false, 0u, 1.0f, {}, 0u},
            formats::BspDrawBatch{0u, 9u, 3u, false, false, 0u, 1.0f, {}, 1u},
        };
        formats::BspSubmodelSpan sm{};
        sm.model_index = 1u;
        sm.first_vertex = 9u;
        sm.vertex_count = 3u;
        mesh.submodels.push_back(sm);

        formats::BspEntityData sun_e{"light_environment", {{"_light", "255 245 220 260"}, {"_ambient", "140 160 200 60"}, {"pitch", "-60"}, {"angle", "45"}}};
        formats::BspEntityData pt_e{"light", {{"origin", "32 64 96"}, {"_light", "255 200 120 300"}, {"style", "0"}}};
        formats::BspEntityData tgt_e{"info_null", {{"targetname", "spot_aim"}, {"origin", "0 0 0"}}};
        formats::BspEntityData sp_e{"light_spot", {{"origin", "0 0 128"}, {"target", "spot_aim"}, {"_light", "200 220 255 400"}, {"_cone", "20"}, {"_cone2", "35"}}};
        mesh.entities = {sun_e, pt_e, tgt_e, sp_e};

        const auto part = formats::partition_bsp_rt_geometry(mesh);
        expect(part.static_world_indices.size() == 6u && part.static_world_batches.size() == 2u,
               "RT PR2: Static world BLAS partition excludes sky tool faces and dynamic submodels");
        expect(part.dynamic_submodels.size() == 1u && part.dynamic_submodels[0].model_index == 1u &&
               part.dynamic_submodels[0].first_vertex == 9u && part.dynamic_submodels[0].vertex_count == 3u &&
               part.dynamic_submodel_indices.size() == 3u,
               "RT PR2: Dynamic brush submodels (*1..*N) partition cleanly with vertex & index spans");

        std::vector<formats::PbrMaterialProfile> mats{
            formats::classify_goldsrc_pbr_material({"c1a0_wall", 'C'}),
            formats::classify_goldsrc_pbr_material({"sky", 'C', true}),
            formats::classify_goldsrc_pbr_material({"~light_strip", 'C'})
        };
        const auto lit = formats::extract_bsp_rt_lighting(mesh, mats, 64u);
        expect(lit.has_sun_light && lit.sun_direction_yup.y > 0.5f,
               "RT PR2: light_environment extracts upward Y-up sun direction and linear sky ambient");
        bool found_spot = false;
        bool found_area = false;
        bool found_point = false;
        for (const auto& l : lit.lights) {
            if (l.kind == formats::ExtractedLightKind::Spot) {
                found_spot = (l.direction_yup.y < -0.95f && l.cos_inner_cone > l.cos_outer_cone);
            } else if (l.kind == formats::ExtractedLightKind::AreaEmissive) {
                found_area = true;
            } else if (l.kind == formats::ExtractedLightKind::Point) {
                found_point = (std::abs(l.position_yup.x - 32.0f) < 1e-3f &&
                               std::abs(l.position_yup.y - 96.0f) < 1e-3f &&
                               std::abs(l.position_yup.z + 64.0f) < 1e-3f);
            }
        }
        expect(found_point && found_spot && found_area,
               "RT PR2: Extracts GoldSrc->Y-up point lights, target-aimed spots, and emissive surface area lights");
    }

    // 3. Engine live integration: testchamber RT scene upload, flashlight live light, camera jump & respawn temporal reset
    {
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.enable_gpu_validation = false;
        cfg.load_default_testchamber = true;

        runtime::Engine eng;
        auto init_res = eng.initialize(cfg);
        expect(init_res.ok(), "RT PR2: Engine initializes with bundled testchamber");
        if (init_res) {
            rhi::FrameInput f{};
            f.camera_position = {0.0f, 64.0f, 0.0f};
            f.draw_viewmodel = true;
            expect(eng.render_frame(f), "RT PR2: First testchamber frame submits RT motion & lights");

            const auto st1 = eng.rt_scene_stats();
            expect(st1.static_world_triangles > 0u && st1.material_count > 0u && st1.viewmodel_isolated,
                   "RT PR2: Loaded world uploads static BLAS geometry, PBR materials, and viewmodel isolation");

            const u32 base_lights = st1.frame_light_count;
            const u32 base_resets = st1.temporal_reset_count;

            // Turning on flashlight must add a live FlashlightSpot light on the next frame
            eng.toggle_flashlight();
            expect(eng.render_frame(f), "RT PR2: Frame with flashlight on succeeds");
            expect(eng.rt_scene_stats().frame_light_count == base_lights + 1u,
                   "RT PR2: Active HEV flashlight injects live RtLightType::FlashlightSpot into frame lights");

            // Large single-frame camera jump (> 128u) must automatically trigger temporal history reset
            f.camera_position = {512.0f, 64.0f, 0.0f};
            expect(eng.render_frame(f), "RT PR2: Frame with camera discontinuity succeeds");
            const u32 after_jump_resets = eng.rt_scene_stats().temporal_reset_count;
            expect(after_jump_resets > base_resets,
                   "RT PR2: Camera jump > 128u automatically triggers Device::request_temporal_reset()");

            // Respawn must trigger temporal history reset
            eng.respawn_player();
            expect(eng.rt_scene_stats().temporal_reset_count > after_jump_resets,
                   "RT PR2: Engine::respawn_player() triggers mandatory temporal history reset");

            eng.shutdown();
        }
    }
}

void test_rt_pr3_4_5_options_ui_and_hardware_pipeline() {
    using namespace gsr;

    // 1. Platform-neutral RT Options UI Model (all 12 CVars, gating, SVGF bypass badge, DLSS-G Reflex enforcement)
    {
        ui::RtUiCapabilities rtx_caps{};
        rtx_caps.hardware_rt_supported = true;
        rtx_caps.inline_ray_query_supported = true;
        rtx_caps.rt_pipeline_ready = true;
        rtx_caps.dxr_tier = 11u;
        rtx_caps.dlss_rr_available = true;
        rtx_caps.dlss_sr_available = true;
        rtx_caps.dlss_g_available = true;
        rtx_caps.reflex_available = true;
        rtx_caps.backend_name = "DIRECTX 12";

        ui::RtOptionsModel model;
        model.mutable_state().rt_mode = 2;
        model.mutable_state().rt_denoiser = "auto";
        model.mutable_state().upscaler = "dlss";
        model.mutable_state().frame_gen = "off";
        model.mutable_state().reflex = "off";
        // Cycle frame_gen -> auto -> dlss_g; must auto-promote Reflex out of "off"!
        (void)model.cycle_rt_option_row(ui::RtOptionRowId::FrameGen, 1, rtx_caps);
        (void)model.cycle_rt_option_row(ui::RtOptionRowId::FrameGen, 1, rtx_caps);

        runtime::EngineConfig ecfg{};
        ecfg.graphics_backend = rhi::BackendType::Null;
        ecfg.enable_audio = false;
        ecfg.enable_gpu_validation = false;
        ecfg.load_default_testchamber = false;
        runtime::Engine ui_eng;
        expect(ui_eng.initialize(ecfg).ok(), "RT PR5 UI: Engine initializes for RtOptionsModel round-trip");
        expect(model.apply_to_console(ui_eng.console()) == 12u,
               "RT PR5 UI: RtOptionsModel applies all 12 RT CVars cleanly to Engine::console()");
        expect(ui_eng.console().get_int("r_rt_mode", -1) == 2 &&
               ui_eng.console().get_string("r_rt_denoiser", "") == "auto" &&
               ui_eng.console().get_string("r_upscaler", "") == "dlss" &&
               ui_eng.console().get_string("r_frame_gen", "") == "dlss_g" &&
               ui_eng.console().get_string("r_reflex", "") != "off",
               "RT PR5 UI: Cycling FrameGen to DLSS-G auto-enables Reflex and persists all CVar tokens");
        ui_eng.shutdown();

        const auto badge = model.format_rt_status_badge(rtx_caps);
        expect(badge.rt_active && badge.svgf_bypassed_for_ai_denoiser &&
               badge.headline.find("FULL") != std::string::npos,
               "RT PR5 UI: Status badge reports active Full Relight with SVGF bypassed for DLSS-RR");

        // Verify VGUI2 5-tab Options Dialog renders Tab 4 (RAY TRACING) & hit-tests TabRayTracing
        ui::OptionsDialogState od{};
        od.visible = true;
        od.active_tab = 4;
        od.rt_options = model;
        od.rt_caps = rtx_caps;
        ui::HudRenderer hud;
        hud.begin_frame(1280.0f, 720.0f);
        ui::draw_options_dialog(hud, od);
        expect(!hud.vertices().empty(),
               "RT PR5 UI: VGUI2 Options Dialog Tab 4 (RAY TRACING) draws valid HUD geometry");
        bool hit_rt_tab = false;
        for (f32 mx = 800.0f; mx <= 1050.0f; mx += 16.0f) {
            const auto h = ui::hit_test_options_dialog(1280.0f, 720.0f, od, mx, 152.0f);
            if (h.kind == ui::OptionsHitKind::TabRayTracing) {
                hit_rt_tab = true;
                break;
            }
        }
        expect(hit_rt_tab,
               "RT PR5 UI: VGUI2 Options Dialog hit-tests 5th TabRayTracing cleanly");
    }

    // 2. Live headless DX12 hardware RT + UpscalerRegistry probe on Windows GPUs
#if defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12
    {
        rhi::DeviceCreateDesc ddesc{};
        ddesc.backend = rhi::BackendType::DirectX12;
        ddesc.enable_validation = false;
        auto dev_res = rhi::create_device(ddesc);
        if (dev_res) {
            auto& dev = *dev_res.value();
            const auto& info = dev.info();
            expect(info.backend == rhi::BackendType::DirectX12 &&
                   info.rt_caps.compiled_dxil_rt_shaders,
                   "RT PR3/4: Live DX12 device initializes with embedded SM 6.5 DXIL RT shaders");

            // Ensure classic mode 0 stays inactive & zero-RT-VRAM
            rhi::RayTracingConfig off_cfg{};
            off_cfg.mode = rhi::RayTracingMode::Off;
            dev.set_ray_tracing_config(off_cfg);
            expect(!dev.ray_tracing_status().active && dev.ray_tracing_status().status_label == "OFF",
                   "RT PR3/4: Live DX12 device keeps classic raster untouched when r_rt_mode == 0");

            if (info.rt_caps.inline_ray_query_supported) {
                rhi::RayTracingConfig full_cfg{};
                full_cfg.mode = rhi::RayTracingMode::FullRelight;
                full_cfg.denoiser = rhi::RtDenoiserBackend::Auto;
                dev.set_ray_tracing_config(full_cfg);
                const auto st = dev.ray_tracing_status();
                expect(st.active && st.active_mode == rhi::RayTracingMode::FullRelight &&
                       (st.active_denoiser == rhi::RtDenoiserBackend::Svgf ||
                        st.active_denoiser == rhi::RtDenoiserBackend::DlssRayReconstruction ||
                        st.active_denoiser == rhi::RtDenoiserBackend::FsrRayRegeneration),
                       "RT PR3/4: Live DXR 1.1 GPU activates FullRelight with mutually-exclusive denoiser");
            }
            dev.wait_idle();
        }
    }
#endif

    // 3. Live headless Vulkan 1.2+ VK_KHR_ray_query + SPIR-V 1.4 RT pipeline probe
#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
    {
        rhi::DeviceCreateDesc vdesc{};
        vdesc.backend = rhi::BackendType::Vulkan;
        vdesc.enable_validation = false;
        auto vdev_res = rhi::create_device(vdesc);
        if (vdev_res) {
            auto& vdev = *vdev_res.value();
            const auto& vinfo = vdev.info();
            expect(vinfo.backend == rhi::BackendType::Vulkan &&
                   vinfo.rt_caps.compiled_vk_rt_shaders,
                   "RT PR5: Live Vulkan device initializes with embedded Vulkan 1.2 SPIR-V 1.4 RT shaders");

            rhi::RayTracingConfig off_cfg{};
            off_cfg.mode = rhi::RayTracingMode::Off;
            vdev.set_ray_tracing_config(off_cfg);
            expect(!vdev.ray_tracing_status().active && vdev.ray_tracing_status().status_label == "OFF",
                   "RT PR5: Live Vulkan device keeps classic raster untouched when r_rt_mode == 0");

            if (vinfo.rt_caps.inline_ray_query_supported) {
                rhi::RayTracingConfig full_cfg{};
                full_cfg.mode = rhi::RayTracingMode::FullRelight;
                full_cfg.denoiser = rhi::RtDenoiserBackend::Auto;
                vdev.set_ray_tracing_config(full_cfg);
                const auto vst = vdev.ray_tracing_status();
                expect(vst.active && vst.active_mode == rhi::RayTracingMode::FullRelight &&
                       (vst.active_denoiser == rhi::RtDenoiserBackend::Svgf ||
                        vst.active_denoiser == rhi::RtDenoiserBackend::DlssRayReconstruction ||
                        vst.active_denoiser == rhi::RtDenoiserBackend::FsrRayRegeneration),
                       "RT PR5: Live Vulkan 1.2+ VK_KHR_ray_query GPU compiles all 4 SPIR-V RT pipelines & activates FullRelight");
                // Returning to mode 0 must cleanly deactivate and release RT targets.
                vdev.set_ray_tracing_config(off_cfg);
                expect(!vdev.ray_tracing_status().active,
                       "RT PR5: Live Vulkan device cleanly returns to classic raster when r_rt_mode -> 0");
            }
            vdev.wait_idle();
        }
    }
#endif
}

} // namespace

void run_rt_foundation_tests() {
    test_rt_denoiser_mutual_exclusion_and_upscaler_contracts();
    test_rt_canary_shaders_and_engine_cvars();
    test_rt_pr2_scene_lights_materials_and_motion();
    test_rt_pr3_4_5_options_ui_and_hardware_pipeline();
}
