#include "test_harness.hpp"

#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/test_map_gen.hpp"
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

std::vector<gsr::u8> build_minimal_tga_24(gsr::u16 w, gsr::u16 h, gsr::u8 r, gsr::u8 g, gsr::u8 b) {
    std::vector<gsr::u8> out;
    out.resize(18u + static_cast<std::size_t>(w) * h * 3u, 0u);
    out[2] = 2u; // Uncompressed TrueColor
    out[12] = static_cast<gsr::u8>(w & 0xFFu);
    out[13] = static_cast<gsr::u8>((w >> 8u) & 0xFFu);
    out[14] = static_cast<gsr::u8>(h & 0xFFu);
    out[15] = static_cast<gsr::u8>((h >> 8u) & 0xFFu);
    out[16] = 24u;
    out[17] = 0x20u; // top-left origin
    for (std::size_t i = 0u; i < static_cast<std::size_t>(w) * h; ++i) {
        out[18u + i * 3u + 0u] = b;
        out[18u + i * 3u + 1u] = g;
        out[18u + i * 3u + 2u] = r;
    }
    return out;
}

std::vector<gsr::u8> build_synthetic_zip(
    const std::vector<std::pair<std::string, std::pair<gsr::u16, std::vector<gsr::u8>>>>& entries,
    const std::vector<gsr::u32>& uncomp_sizes
) {
    using namespace gsr;
    std::vector<u8> zip;
    struct CdRec { std::string name; u16 method; u32 comp_sz; u32 uncomp_sz; u32 lfh_ofs; };
    std::vector<CdRec> cds;
    for (std::size_t i = 0u; i < entries.size(); ++i) {
        const auto& name = entries[i].first;
        const u16 method = entries[i].second.first;
        const auto& payload = entries[i].second.second;
        const u32 uncomp_sz = uncomp_sizes[i];
        const u32 lfh_ofs = static_cast<u32>(zip.size());
        append_le<u32>(zip, 0x04034B50u);
        append_le<u16>(zip, 20u);
        append_le<u16>(zip, 0u);
        append_le<u16>(zip, method);
        append_le<u16>(zip, 0u);
        append_le<u16>(zip, 0u);
        append_le<u32>(zip, 0u);
        append_le<u32>(zip, static_cast<u32>(payload.size()));
        append_le<u32>(zip, uncomp_sz);
        append_le<u16>(zip, static_cast<u16>(name.size()));
        append_le<u16>(zip, 0u);
        zip.insert(zip.end(), name.begin(), name.end());
        zip.insert(zip.end(), payload.begin(), payload.end());
        cds.push_back({name, method, static_cast<u32>(payload.size()), uncomp_sz, lfh_ofs});
    }
    const u32 cd_ofs = static_cast<u32>(zip.size());
    for (const auto& c : cds) {
        append_le<u32>(zip, 0x02014B50u);
        append_le<u16>(zip, 20u);
        append_le<u16>(zip, 20u);
        append_le<u16>(zip, 0u);
        append_le<u16>(zip, c.method);
        append_le<u16>(zip, 0u);
        append_le<u16>(zip, 0u);
        append_le<u32>(zip, 0u);
        append_le<u32>(zip, c.comp_sz);
        append_le<u32>(zip, c.uncomp_sz);
        append_le<u16>(zip, static_cast<u16>(c.name.size()));
        append_le<u16>(zip, 0u);
        append_le<u16>(zip, 0u);
        append_le<u16>(zip, 0u);
        append_le<u16>(zip, 0u);
        append_le<u32>(zip, 0u);
        append_le<u32>(zip, c.lfh_ofs);
        zip.insert(zip.end(), c.name.begin(), c.name.end());
    }
    const u32 cd_sz = static_cast<u32>(zip.size()) - cd_ofs;
    append_le<u32>(zip, 0x06054B50u);
    append_le<u16>(zip, 0u);
    append_le<u16>(zip, 0u);
    append_le<u16>(zip, static_cast<u16>(cds.size()));
    append_le<u16>(zip, static_cast<u16>(cds.size()));
    append_le<u32>(zip, cd_sz);
    append_le<u32>(zip, cd_ofs);
    append_le<u16>(zip, 0u);
    return zip;
}

void test_zip_vfs_and_hd_texture_pack_overrides() {
    using namespace gsr;

    const auto tmp_root = std::filesystem::temp_directory_path() / "gsr_zip_hd_pack_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp_root, ec);
    std::filesystem::create_directories(tmp_root / "valve_hd", ec);

    // 1. Raw RFC 1951 Stored block (BFINAL=1, BTYPE=00)
    const std::string stored_msg = "HELLO_GSR_ZIP_STORE";
    std::vector<u8> deflate_stored;
    deflate_stored.push_back(0x01u); // BFINAL=1, BTYPE=00
    append_le<u16>(deflate_stored, static_cast<u16>(stored_msg.size()));
    append_le<u16>(deflate_stored, static_cast<u16>(stored_msg.size() ^ 0xFFFFu));
    deflate_stored.insert(deflate_stored.end(), stored_msg.begin(), stored_msg.end());

    // 2. Real zlib-generated RFC 1951 Fixed Huffman (BTYPE=01) raw Deflate stream
    const std::string fixed_msg = "GoldSrc Reborn 4x AI HD Texture Pack Fixed Huffman Test!";
    const std::vector<u8> deflate_fixed{
        0x73u,0xcfu,0xcfu,0x49u,0x09u,0x2eu,0x4au,0x56u,0x08u,0x4au,0x4du,0xcau,0x2fu,0xcau,0x53u,0x30u,
        0xa9u,0x50u,0x70u,0xf4u,0x54u,0xf0u,0x70u,0x51u,0x08u,0x49u,0xadu,0x28u,0x29u,0x2du,0x4au,0x55u,
        0x08u,0x48u,0x4cu,0xceu,0x56u,0x70u,0xcbu,0xacu,0x48u,0x4du,0x51u,0xf0u,0x28u,0x4du,0x4bu,0xcbu,
        0x4du,0xccu,0x03u,0x4au,0x15u,0x97u,0x28u,0x02u,0x00u
    };

    // 3. Real zlib-generated RFC 1951 Dynamic Huffman (BTYPE=10) raw Deflate stream with LZ77 backrefs
    std::string dynamic_msg;
    for (int i = 0; i < 8; ++i) {
        dynamic_msg += "BLACK_MESA_SECTOR_C_ANOMALOUS_MATERIALS_0123456789_";
    }
    for (int i = 0; i < 6; ++i) {
        dynamic_msg += "FREEMAN_HEV_SUIT_MARK_IV_";
    }
    const std::vector<u8> deflate_dynamic{
        0xedu,0xcbu,0x4bu,0x0eu,0x80u,0x20u,0x0cu,0x45u,0xd1u,0x2du,0xf9u,0xffu,0x0cu,0x0bu,0xa9u,0x91u,
        0x40u,0x21u,0x69u,0xc1u,0xe9u,0xdbu,0xffu,0x2eu,0x74u,0x13u,0xc6u,0x89u,0xe3u,0x7bu,0x8fu,0x4bu,
        0xe4u,0x23u,0x84u,0x8du,0x60u,0xecu,0x6bu,0x51u,0x78u,0x50u,0x2eu,0x42u,0xa9u,0x34u,0x83u,0x50u,
        0x65u,0x0du,0x94u,0x0cu,0x5du,0x3fu,0x8cu,0xd3u,0xbcu,0xacu,0xdbu,0x0eu,0xf7u,0x93u,0xf7u,0xc9u,
        0xa1u,0xccu,0x42u,0x19u,0x27u,0x5fu,0xb0u,0x16u,0xeau,0x73u,0x69u,0x44u,0xb8u,0xbeu,0x0du,0x37u
    };

    const auto hd_tga = build_minimal_tga_24(256u, 256u, 12u, 240u, 88u);
    const std::vector<u8> evil_bytes{'B', 'A', 'D'};

    const auto zip_bytes = build_synthetic_zip(
        {
            {"textures/test_wall.tga", {u16{0u}, hd_tga}},
            {"notes/stored_blk.txt",   {u16{8u}, deflate_stored}},
            {"notes/fixed_huff.txt",   {u16{8u}, deflate_fixed}},
            {"notes/dynamic_huff.txt", {u16{8u}, deflate_dynamic}},
            {"../zipslip_evil.txt",    {u16{0u}, evil_bytes}},
        },
        {
            static_cast<u32>(hd_tga.size()),
            static_cast<u32>(stored_msg.size()),
            static_cast<u32>(fixed_msg.size()),
            static_cast<u32>(dynamic_msg.size()),
            static_cast<u32>(evil_bytes.size()),
        }
    );

    const auto zip_path = tmp_root / "valve_hd" / "test_hd_4x.zip";
    {
        std::ofstream out(zip_path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(zip_bytes.data()), static_cast<std::streamsize>(zip_bytes.size()));
    }

    // 1. Vfs auto-discovers *.zip inside mounted directory & rejects Zip-Slip paths
    {
        core::Vfs vfs;
        vfs.mount_directory(tmp_root / "valve_hd", 109);
        expect(vfs.pak_archive_count() == 1u, "HD ZIP: Vfs auto-indexes *.zip inside mounted directory");
        expect(vfs.exists("textures/test_wall.tga"), "HD ZIP: Vfs finds TrueColor TGA inside .zip");
        expect(!vfs.exists("../zipslip_evil.txt") && !vfs.exists("zipslip_evil.txt"),
               "HD ZIP: Vfs strictly rejects Zip-Slip traversal entries");

        auto stored_res = vfs.read_file("notes/stored_blk.txt");
        expect(stored_res.ok() && std::string(stored_res.value().begin(), stored_res.value().end()) == stored_msg,
               "HD ZIP: Clean-room RFC 1951 Inflate decodes Stored block (BTYPE=00) accurately");

        auto fixed_res = vfs.read_file("notes/fixed_huff.txt");
        expect(fixed_res.ok() && std::string(fixed_res.value().begin(), fixed_res.value().end()) == fixed_msg,
               "HD ZIP: Clean-room RFC 1951 Inflate decodes Fixed Huffman (BTYPE=01) accurately");

        auto dyn_res = vfs.read_file("notes/dynamic_huff.txt");
        expect(dyn_res.ok() && std::string(dyn_res.value().begin(), dyn_res.value().end()) == dynamic_msg,
               "HD ZIP: Clean-room RFC 1951 Inflate decodes Dynamic Huffman + LZ77 (BTYPE=10) accurately");

        auto tga_res = vfs.read_file("textures/test_wall.tga");
        expect(tga_res.ok(), "HD ZIP: Vfs reads stored TGA entry from .zip");
        if (tga_res) {
            auto img = formats::decode_tga(tga_res.value());
            expect(img.ok() && img.value().width == 256u && img.value().height == 256u &&
                   img.value().rgba8[0] == 12u && img.value().rgba8[1] == 240u && img.value().rgba8[2] == 88u,
                   "HD ZIP: Decoded 256x256 TrueColor TGA matches exact RGB pixels");
        }
    }

    // 2. BSP30 original-header UV normalization: 4x HD texture override MUST preserve exact face UVs
    {
        auto bsp_bytes = formats::generate_testchamber_bsp30();
        const auto base_world = formats::build_bsp30_world(bsp_bytes);
        expect(base_world.ok() && !base_world.value().textures.empty(),
               "HD ZIP: Procedural testchamber BSP builds cleanly for UV baseline");
        if (base_world.ok() && !base_world.value().textures.empty()) {
            const auto& base_tex = base_world.value().textures[0];
            std::string key = base_tex.name;
            for (char& ch : key) {
                if (ch >= 'A' && ch <= 'Z') {
                    ch = static_cast<char>(ch - 'A' + 'a');
                }
            }

            // Convert miptex[0] into a WAD-referenced external texture (offsets[0..3] = 0, just like HL1/CS1.6 BSPs)
            auto wad_ref_bsp = bsp_bytes;
            const auto hdr = formats::parse_bsp30_header(wad_ref_bsp);
            if (hdr.ok()) {
                const auto tex_lump_ofs = static_cast<std::size_t>(hdr.value().lumps[2].offset);
                const i32 mip0_rel =
                    static_cast<i32>(wad_ref_bsp[tex_lump_ofs + 4u]) |
                    (static_cast<i32>(wad_ref_bsp[tex_lump_ofs + 5u]) << 8) |
                    (static_cast<i32>(wad_ref_bsp[tex_lump_ofs + 6u]) << 16) |
                    (static_cast<i32>(wad_ref_bsp[tex_lump_ofs + 7u]) << 24);
                if (mip0_rel >= 0) {
                    const std::size_t mip0_ofs = tex_lump_ofs + static_cast<std::size_t>(mip0_rel);
                    for (std::size_t b = 0u; b < 16u; ++b) {
                        wad_ref_bsp[mip0_ofs + 24u + b] = 0u;
                    }
                }
            }

            formats::DecodedTexture hd_tex{};
            hd_tex.name = base_tex.name;
            hd_tex.width = base_tex.width * 4u;
            hd_tex.height = base_tex.height * 4u;
            hd_tex.rgba8.assign(static_cast<std::size_t>(hd_tex.width) * hd_tex.height * 4u, 200u);
            std::unordered_map<std::string, formats::DecodedTexture> overrides;
            overrides.emplace(key, hd_tex);

            const auto hd_world = formats::build_bsp30_world(wad_ref_bsp, overrides);
            expect(hd_world.ok() && hd_world.value().vertices.size() == base_world.value().vertices.size(),
                   "HD ZIP: BSP30 builds cleanly with 4x HD external texture override");
            if (hd_world.ok()) {
                expect(hd_world.value().textures[0].width == base_tex.width * 4u &&
                       hd_world.value().textures[0].height == base_tex.height * 4u,
                       "HD ZIP: 4x HD external texture resolution is preserved in BspWorldMesh");
                bool uvs_match = true;
                for (std::size_t vi = 0u; vi < base_world.value().vertices.size(); ++vi) {
                    const auto& a = base_world.value().vertices[vi];
                    const auto& b = hd_world.value().vertices[vi];
                    if (std::abs(a.uv[0] - b.uv[0]) > 1e-5f || std::abs(a.uv[1] - b.uv[1]) > 1e-5f) {
                        uvs_match = false;
                        break;
                    }
                }
                expect(uvs_match,
                       "HD ZIP: 4x HD BSP30 override normalizes UVs by original BSP header dimensions (zero stretch)");
            }
        }
    }

    // 3. Engine::mount_hd_pack + r_hd_textures CVar integration
    {
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.enable_gpu_validation = false;
        cfg.load_default_testchamber = false;

        runtime::Engine eng;
        auto init_res = eng.initialize(cfg);
        expect(init_res.ok(), "HD ZIP: Engine initializes for HD pack test");
        if (init_res) {
            expect(eng.console().get_bool("r_hd_textures", false),
                   "HD ZIP: r_hd_textures defaults to 1");
            expect(eng.mount_hd_pack(zip_path), "HD ZIP: Engine::mount_hd_pack mounts .zip cleanly");
            expect(eng.vfs().exists("textures/test_wall.tga"),
                   "HD ZIP: Mounted HD pack entry is immediately accessible via Engine::vfs()");
            eng.shutdown();
        }
    }

    std::filesystem::remove_all(tmp_root, ec);
}

} // namespace

void run_rt_foundation_tests() {
    test_rt_denoiser_mutual_exclusion_and_upscaler_contracts();
    test_rt_canary_shaders_and_engine_cvars();
    test_zip_vfs_and_hd_texture_pack_overrides();
}
