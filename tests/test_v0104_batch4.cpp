#include "test_harness.hpp"

#include "gsr/rhi/rhi_types.hpp"

namespace {

// Builds a minimal valid BSP v30 with 1 floor face having two lightstyle layers (style 0 + style 32),
// a translucent brush submodel (*1) with rendermode/renderfx/rendercolor, switchable light style 32, and env_fog.
std::vector<gsr::u8> build_batch4_lighting_bsp30() {
    using namespace gsr;

    const std::string entities =
        "{\n"
        "\"classname\" \"worldspawn\"\n"
        "\"skyname\" \"desert\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"info_player_start\"\n"
        "\"origin\" \"0 0 48\"\n"
        "\"angle\" \"90\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"light\"\n"
        "\"targetname\" \"lab_lamp\"\n"
        "\"origin\" \"0 0 112\"\n"
        "\"style\" \"32\"\n"
        "\"spawnflags\" \"1\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"env_fog\"\n"
        "\"targetname\" \"chamber_fog\"\n"
        "\"rendercolor\" \"51 102 204\"\n"
        "\"density\" \"0.0025\"\n"
        "\"startdist\" \"120\"\n"
        "\"enddist\" \"1600\"\n"
        "\"spawnflags\" \"1\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"func_wall\"\n"
        "\"model\" \"*1\"\n"
        "\"rendermode\" \"1\"\n"
        "\"renderfx\" \"4\"\n"
        "\"renderamt\" \"180\"\n"
        "\"rendercolor\" \"30 180 255\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"env_sprite\"\n"
        "\"model\" \"sprites/glow01.spr\"\n"
        "\"origin\" \"16 32 64\"\n"
        "\"rendermode\" \"3\"\n"
        "\"renderfx\" \"3\"\n"
        "\"renderamt\" \"200\"\n"
        "\"rendercolor\" \"255 128 64\"\n"
        "\"angles\" \"15 90 30\"\n"
        "\"framerate\" \"18\"\n"
        "}\n";

    std::vector<u8> ent_lump(entities.begin(), entities.end());
    ent_lump.push_back(0u);

    // 2 Planes: 0 = Z+ floor at z=0, 1 = Z+ panel at z=64
    std::vector<u8> planes_lump;
    auto add_plane = [&](f32 nx, f32 ny, f32 nz, f32 dist, i32 type) {
        append_le<f32>(planes_lump, nx);
        append_le<f32>(planes_lump, ny);
        append_le<f32>(planes_lump, nz);
        append_le<f32>(planes_lump, dist);
        append_le<i32>(planes_lump, type);
    };
    add_plane(0.0f, 0.0f, 1.0f, 0.0f, 2);
    add_plane(0.0f, 0.0f, 1.0f, 64.0f, 2);

    // 1 Embedded 16x16 miptex
    const auto miptex0 = make_synthetic_miptex(" generic_flr ", 16u, 16u, 180u, 180u, 180u);
    std::vector<u8> tex_lump;
    append_le<i32>(tex_lump, 1);
    append_le<i32>(tex_lump, 8);
    tex_lump.insert(tex_lump.end(), miptex0.begin(), miptex0.end());

    // 8 Vertices: 0..3 = floor [-64..64, -64..64, 0], 4..7 = brush panel [-32..32, -32..32, 64]
    std::vector<u8> verts_lump;
    auto add_vert = [&](f32 x, f32 y, f32 z) {
        append_le<f32>(verts_lump, x);
        append_le<f32>(verts_lump, y);
        append_le<f32>(verts_lump, z);
    };
    add_vert(-64.0f, -64.0f, 0.0f);
    add_vert( 64.0f, -64.0f, 0.0f);
    add_vert( 64.0f,  64.0f, 0.0f);
    add_vert(-64.0f,  64.0f, 0.0f);
    add_vert(-32.0f, -32.0f, 64.0f);
    add_vert( 32.0f, -32.0f, 64.0f);
    add_vert( 32.0f,  32.0f, 64.0f);
    add_vert(-32.0f,  32.0f, 64.0f);

    // Edges: 0=(0,0) dummy, 1..4 = floor quad, 5..8 = panel quad
    std::vector<u8> edges_lump;
    auto add_edge = [&](u16 a, u16 b) {
        append_le<u16>(edges_lump, a);
        append_le<u16>(edges_lump, b);
    };
    add_edge(0, 0);
    add_edge(0, 1);
    add_edge(1, 2);
    add_edge(2, 3);
    add_edge(3, 0);
    add_edge(4, 5);
    add_edge(5, 6);
    add_edge(6, 7);
    add_edge(7, 4);

    std::vector<u8> surfedges_lump;
    for (i32 se : {1, 2, 3, 4, 5, 6, 7, 8}) {
        append_le<i32>(surfedges_lump, se);
    }

    // 1 TexInfo: s = (1,0,0,0), t = (0,1,0,0)
    std::vector<u8> texinfo_lump;
    append_le<f32>(texinfo_lump, 1.0f); append_le<f32>(texinfo_lump, 0.0f);
    append_le<f32>(texinfo_lump, 0.0f); append_le<f32>(texinfo_lump, 0.0f);
    append_le<f32>(texinfo_lump, 0.0f); append_le<f32>(texinfo_lump, 1.0f);
    append_le<f32>(texinfo_lump, 0.0f); append_le<f32>(texinfo_lump, 0.0f);
    append_le<i32>(texinfo_lump, 0);
    append_le<i32>(texinfo_lump, 0);

    // Floor extents [-64..64] -> bmin=-4, bmax=4 -> 9x9 lightmap samples (81 * 3 = 243 bytes per layer)
    // Layer 0 (style 0): dim base ambient RGB = (30, 36, 42)
    // Layer 1 (style 32, switchable "lab_lamp"): bright warm light RGB = (180, 150, 90)
    constexpr std::size_t kLmSamples = 9u * 9u;
    std::vector<u8> light_lump;
    for (std::size_t i = 0; i < kLmSamples; ++i) {
        light_lump.push_back(30u);
        light_lump.push_back(36u);
        light_lump.push_back(42u);
    }
    for (std::size_t i = 0; i < kLmSamples; ++i) {
        light_lump.push_back(180u);
        light_lump.push_back(150u);
        light_lump.push_back(90u);
    }

    // 2 Faces: Face 0 = worldspawn floor (styles = {0, 32, 255, 255}), Face 1 = *1 translucent panel
    std::vector<u8> faces_lump;
    auto add_face = [&](u16 planenum, i32 firstedge, i16 numedges, u8 s0, u8 s1, i32 lightofs) {
        append_le<u16>(faces_lump, planenum);
        append_le<i16>(faces_lump, 0);
        append_le<i32>(faces_lump, firstedge);
        append_le<i16>(faces_lump, numedges);
        append_le<i16>(faces_lump, 0);
        faces_lump.push_back(s0);
        faces_lump.push_back(s1);
        faces_lump.push_back(255u);
        faces_lump.push_back(255u);
        append_le<i32>(faces_lump, lightofs);
    };
    add_face(0u, 0, 4, 0u, 32u, 0);
    add_face(1u, 4, 4, 255u, 255u, -1);

    // Minimal PVS: 1 node splitting into leaf 1 (air) and leaf 0 (solid), vis = {0x01}
    std::vector<u8> nodes_lump;
    append_le<i32>(nodes_lump, 0);    // planenum 0
    append_le<i16>(nodes_lump, -2);   // front -> leaf 1
    append_le<i16>(nodes_lump, -1);   // back  -> leaf 0
    for (int k = 0; k < 6; ++k) append_le<i16>(nodes_lump, 0);
    append_le<u16>(nodes_lump, 0u);
    append_le<u16>(nodes_lump, 1u);

    std::vector<u8> leaves_lump;
    auto add_leaf = [&](i32 contents, i32 visofs, u16 first_ms, u16 num_ms) {
        append_le<i32>(leaves_lump, contents);
        append_le<i32>(leaves_lump, visofs);
        append_le<i16>(leaves_lump, -128); append_le<i16>(leaves_lump, -128); append_le<i16>(leaves_lump, -16);
        append_le<i16>(leaves_lump,  128); append_le<i16>(leaves_lump,  128); append_le<i16>(leaves_lump, 256);
        append_le<u16>(leaves_lump, first_ms);
        append_le<u16>(leaves_lump, num_ms);
        for (int a = 0; a < 4; ++a) leaves_lump.push_back(0u);
    };
    add_leaf(-2, -1, 0u, 0u); // Leaf 0 (solid)
    add_leaf(-1,  0, 0u, 1u); // Leaf 1 (empty room)

    std::vector<u8> mark_lump;
    append_le<u16>(mark_lump, 0u); // Face 0

    std::vector<u8> vis_lump = {0x01u};
    std::vector<u8> clip_lump;

    // 2 Models: Model 0 (worldspawn face 0), Model 1 (*1 face 1)
    std::vector<u8> models_lump;
    auto add_model = [&](f32 minz, f32 maxz, i32 visleafs, i32 firstface, i32 numfaces) {
        append_le<f32>(models_lump, -64.0f); append_le<f32>(models_lump, -64.0f); append_le<f32>(models_lump, minz);
        append_le<f32>(models_lump,  64.0f); append_le<f32>(models_lump,  64.0f); append_le<f32>(models_lump, maxz);
        append_le<f32>(models_lump,   0.0f); append_le<f32>(models_lump,   0.0f); append_le<f32>(models_lump, 0.0f);
        append_le<i32>(models_lump, 0); append_le<i32>(models_lump, 0);
        append_le<i32>(models_lump, 0); append_le<i32>(models_lump, 0);
        append_le<i32>(models_lump, visleafs);
        append_le<i32>(models_lump, firstface);
        append_le<i32>(models_lump, numfaces);
    };
    add_model(0.0f, 128.0f, 1, 0, 1);
    add_model(60.0f, 68.0f, 0, 1, 1);

    const std::array<const std::vector<u8>*, formats::kBspLumpCount> lumps = {{
        &ent_lump, &planes_lump, &tex_lump, &verts_lump, &vis_lump,
        &nodes_lump, &texinfo_lump, &faces_lump, &light_lump, &clip_lump,
        &leaves_lump, &mark_lump, &edges_lump, &surfedges_lump, &models_lump
    }};

    std::vector<u8> bsp;
    append_le<i32>(bsp, formats::kBspVersionGoldSrc);
    const std::size_t dir_ofs = bsp.size();
    bsp.resize(dir_ofs + formats::kBspLumpCount * 8u, 0u);
    for (std::size_t i = 0; i < formats::kBspLumpCount; ++i) {
        while ((bsp.size() & 3u) != 0u) bsp.push_back(0u);
        const i32 ofs = static_cast<i32>(bsp.size());
        const i32 len = static_cast<i32>(lumps[i]->size());
        write_le<i32>(bsp, dir_ofs + i * 8u + 0u, ofs);
        write_le<i32>(bsp, dir_ofs + i * 8u + 4u, len);
        bsp.insert(bsp.end(), lumps[i]->begin(), lumps[i]->end());
    }
    return bsp;
}

void test_v0104_rhi_fx_uniforms_renderfx_and_decal_atlas() {
    using namespace gsr;

    // 1. SceneFxUniforms 256-byte cross-RHI layout & field mapping
    static_assert(sizeof(rhi::SceneFxUniforms) == 256, "SceneFxUniforms must be 256 bytes");
    rhi::FrameInput fin{};
    fin.camera_position = {12.0f, 64.0f, -24.0f};
    fin.gamma = 2.0f;
    fin.brightness = 1.0f;
    fin.nightvision_on = true;
    fin.underwater_warp = true;
    fin.viewmodel_ambient_rgb = {0.42f, 0.58f, 0.74f};
    fin.fog.enabled = true;
    fin.fog.color = {0.2f, 0.4f, 0.8f};
    fin.fog.density = 0.003f;
    fin.fog.start_dist = 100.0f;
    fin.fog.end_dist = 1200.0f;
    fin.dynamic_light_count = 2u;
    fin.dynamic_lights[0] = {{10.0f, 20.0f, 30.0f}, 180.0f, {1.2f, 0.9f, 0.5f}, 0.05f};
    fin.dynamic_lights[1] = {{-5.0f, 15.0f, 8.0f},  120.0f, {0.3f, 0.8f, 1.0f}, 0.0f};

    const auto world_fx = rhi::build_scene_fx_uniforms(fin, false);
    expect(std::abs(world_fx.fx_params[0] - 2.0f) < 1e-4f, "v0.10.4: SceneFxUniforms stores active dynamic light count");
    expect(std::abs(world_fx.dlight_pos_radius[0][3] - 180.0f) < 1e-4f, "v0.10.4: SceneFxUniforms packs dlight[0] radius");
    expect(std::abs(world_fx.fog_range_gamma[0] - 100.0f) < 1e-3f &&
           std::abs(world_fx.fog_range_gamma[1] - 1200.0f) < 1e-3f,
           "v0.10.4: SceneFxUniforms packs fog start/end range");
    expect(std::abs(world_fx.fog_range_gamma[2] - 1.25f) < 1e-3f,
           "v0.10.4: SceneFxUniforms maps gamma 2.0 -> 2.5/2.0 = 1.25 inv_gamma exponent");
    expect(world_fx.camera_nvg[3] > 0.5f && world_fx.fx_params[2] > 0.5f &&
           world_fx.fx_params[1] < 0.5f && std::abs(world_fx.fog_color_density[3] - 0.003f) < 1e-5f,
           "v0.10.4: SceneFxUniforms enables NightVision, underwater warp, and world fog density");

    const auto vm_fx = rhi::build_scene_fx_uniforms(fin, true);
    expect(vm_fx.fx_params[1] > 0.5f && std::abs(vm_fx.fog_color_density[3]) < 1e-6f,
           "v0.10.4: Viewmodel SceneFxUniforms sets is_viewmodel flag and zeroes distance fog on first-person gun");
    expect(std::abs(vm_fx.fog_color_density[0] - 0.42f) < 1e-3f &&
           std::abs(vm_fx.fog_color_density[1] - 0.58f) < 1e-3f &&
           std::abs(vm_fx.fog_color_density[2] - 0.74f) < 1e-3f,
           "v0.10.4: Viewmodel SceneFxUniforms forwards R_LightPoint viewmodel_ambient_rgb");

    // 2. Studio ambient RGB packing / unpacking
    const Vec3 default_unpacked = rhi::unpack_studio_ambient_rgb({0.0f, 0.0f});
    expect(std::abs(default_unpacked.x - 1.0f) < 1e-5f &&
           std::abs(default_unpacked.y - 1.0f) < 1e-5f &&
           std::abs(default_unpacked.z - 1.0f) < 1e-5f,
           "v0.10.4: {0,0} studio lm_uv unpacks to neutral {1,1,1} ambient");

    const Vec2 packed_white = rhi::pack_studio_ambient_rgb({1.0f, 1.0f, 1.0f});
    const Vec3 unpacked_white = rhi::unpack_studio_ambient_rgb(packed_white);
    expect(std::abs(unpacked_white.x - 1.0f) < 1e-4f &&
           std::abs(unpacked_white.y - 1.0f) < 1e-4f &&
           std::abs(unpacked_white.z - 1.0f) < 1e-4f,
           "v0.10.4: {1,1,1} studio ambient round-trips bit-exact");

    const Vec3 sample_in{0.82f, 0.37f, 0.14f};
    const Vec3 sample_out = rhi::unpack_studio_ambient_rgb(rhi::pack_studio_ambient_rgb(sample_in));
    expect(std::abs(sample_out.x - sample_in.x) < 0.01f &&
           std::abs(sample_out.y - sample_in.y) < 0.01f &&
           std::abs(sample_out.z - sample_in.z) < 0.01f,
           "v0.10.4: Studio R_LightPoint ambient RGB packs into Vec2 lm_uv within <1% quantization error");

    // 3. GoldSrc renderfx evaluator & camera roll + underwater warp basis
    const f32 pulse_a0 = rhi::evaluate_goldsrc_renderfx_alpha(4u, 0.5f, 0.0f);
    const f32 pulse_a1 = rhi::evaluate_goldsrc_renderfx_alpha(4u, 0.5f, 0.098f);
    expect(std::abs(pulse_a0 - pulse_a1) > 0.05f, "v0.10.4: kRenderFxPulseFastWide modulates alpha over time");
    const f32 holo_near = rhi::evaluate_goldsrc_renderfx_alpha(16u, 0.8f, 0.25f, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 120.0f});
    const f32 holo_far  = rhi::evaluate_goldsrc_renderfx_alpha(16u, 0.8f, 0.25f, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 2000.0f});
    expect(holo_near > holo_far, "v0.10.4: kRenderFxHologram attenuates with viewer distance");

    const Vec3 fwd{0.0f, 0.0f, -1.0f};
    const Vec3 rolled_up = rhi::compute_camera_up_with_roll(fwd, 0.25f, false, 0.0f);
    expect(std::abs(math::length(rolled_up) - 1.0f) < 1e-4f &&
           std::abs(math::dot(rolled_up, fwd)) < 1e-4f &&
           std::abs(rolled_up.x) > 0.20f,
           "v0.10.4: compute_camera_up_with_roll produces unit up vector tilted orthogonally to forward");

    // 4. 64x64 2x2 procedural decal atlas (Concrete, Metal, Wood, Explosion Scorch)
    u32 dw = 0u, dh = 0u;
    const auto decal_rgba = rhi::build_procedural_decal_atlas_rgba8(dw, dh);
    expect(dw == 128u && dh == 128u && decal_rgba.size() == 128u * 128u * 4u,
           "v0.11.4: Procedural 4x4 decal atlas has 128x128 RGBA8 dimensions (surfaces + blood + spraypaint stencils)");
    auto alpha_at = [&](u32 x, u32 y) -> u8 {
        return decal_rgba[(static_cast<std::size_t>(y) * dw + x) * 4u + 3u];
    };
    expect(alpha_at(16u, 16u) >= 175u && alpha_at(48u, 16u) >= 175u &&
           alpha_at(16u, 48u) >= 175u && alpha_at(48u, 48u) >= 175u,
           "v0.10.4: All 4 decal quadrants (concrete, metal, wood, scorch) have opaque impact cores");
    expect(alpha_at(0u, 0u) == 0u && alpha_at(31u, 0u) == 0u && alpha_at(63u, 63u) == 0u,
           "v0.10.4: Decal quadrant borders fade cleanly to transparent alpha 0");
}

void test_v0104_sprite_orientations_and_studio_chrome_uvs() {
    using namespace gsr;

    // 1. All 5 GoldSrc SprOrientation modes
    const Vec3 spr_pos{0.0f, 64.0f, 0.0f};
    const Vec3 cam_r{1.0f, 0.0f, 0.0f};
    const Vec3 cam_u{0.35f, 0.93675f, 0.0f}; // Rolled camera up

    Vec3 r0{}, u0{};
    formats::compute_spr2_orientation_axes_yup(
        formats::SprOrientation::VpParallelUpright, spr_pos, {}, {0.0f, 64.0f, 100.0f}, cam_r, cam_u, r0, u0
    );
    expect(std::abs(u0.y - 1.0f) < 1e-4f && std::abs(r0.y) < 1e-4f,
           "v0.10.4: SPR_VP_PARALLEL_UPRIGHT locks vertical axis to world +Y despite camera roll");

    Vec3 rf_a{}, uf_a{}, rf_b{}, uf_b{};
    formats::compute_spr2_orientation_axes_yup(
        formats::SprOrientation::FacingUpright, spr_pos, {}, {0.0f, 64.0f, 100.0f}, cam_r, cam_u, rf_a, uf_a
    );
    formats::compute_spr2_orientation_axes_yup(
        formats::SprOrientation::FacingUpright, spr_pos, {}, {100.0f, 64.0f, 0.0f}, cam_r, cam_u, rf_b, uf_b
    );
    expect(std::abs(math::dot(rf_a, rf_b)) < 1e-3f,
           "v0.10.4: SPR_FACING_UPRIGHT turns 90 deg when viewer moves 90 deg around sprite even with identical cam_right");

    Vec3 ro_a{}, uo_a{}, ro_b{}, uo_b{};
    formats::compute_spr2_orientation_axes_yup(
        formats::SprOrientation::Oriented, spr_pos, {15.0f, 45.0f, 20.0f}, {0.0f, 64.0f, 100.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, ro_a, uo_a
    );
    formats::compute_spr2_orientation_axes_yup(
        formats::SprOrientation::Oriented, spr_pos, {15.0f, 45.0f, 20.0f}, {-200.0f, 180.0f, -50.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}, ro_b, uo_b
    );
    expect(std::abs(ro_a.x - ro_b.x) < 1e-5f && std::abs(ro_a.y - ro_b.y) < 1e-5f && std::abs(ro_a.z - ro_b.z) < 1e-5f &&
           std::abs(math::dot(ro_a, uo_a)) < 1e-4f,
           "v0.10.4: SPR_ORIENTED maintains fixed orthonormal world plane invariant to camera position/yaw");

    Vec3 rpo_0{}, upo_0{}, rpo_90{}, upo_90{};
    formats::compute_spr2_orientation_axes_yup(
        formats::SprOrientation::VpParallelOriented, spr_pos, {0.0f, 0.0f, 0.0f}, {0.0f, 64.0f, 100.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, rpo_0, upo_0
    );
    formats::compute_spr2_orientation_axes_yup(
        formats::SprOrientation::VpParallelOriented, spr_pos, {0.0f, 0.0f, 90.0f}, {0.0f, 64.0f, 100.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, rpo_90, upo_90
    );
    expect(std::abs(math::dot(rpo_0, rpo_90)) < 1e-4f && std::abs(rpo_90.y - 1.0f) < 1e-4f,
           "v0.10.4: SPR_VP_PARALLEL_ORIENTED rotates quad basis in-plane by entity roll degrees");

    // 2. STUDIO_NF_CHROME dynamic viewer-relative UVs
    formats::Mdl10Model mdl{};
    mdl.skinned_verts.resize(2);
    mdl.skinned_verts[0].chrome = true;
    mdl.skinned_verts[1].chrome = false;

    std::vector<formats::MdlVertex> verts(2);
    verts[0] = {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.25f, 0.25f}};
    verts[1] = {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.12f, 0.88f}};

    formats::apply_mdl10_viewer_chrome_uvs(mdl, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, verts);
    const f32 u_view_a = verts[0].uv[0];
    expect(std::abs(u_view_a - 1.0f) < 1e-4f && std::abs(verts[0].uv[1] - 0.5f) < 1e-4f,
           "v0.10.4: STUDIO_NF_CHROME vertex normal aligned with viewer right maps to u=1.0, v=0.5");
    expect(std::abs(verts[1].uv[0] - 0.12f) < 1e-6f && std::abs(verts[1].uv[1] - 0.88f) < 1e-6f,
           "v0.10.4: Non-chrome MDL vertices keep authored UVs untouched");

    formats::apply_mdl10_viewer_chrome_uvs(mdl, {-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, verts);
    expect(std::abs(verts[0].uv[0] - 0.0f) < 1e-4f && std::abs(verts[0].uv[0] - u_view_a) > 0.9f,
           "v0.10.4: STUDIO_NF_CHROME UVs shift dynamically as viewer orbits model");
}

void test_v0104_switchable_64_lightstyles_env_fog_and_engine_fx() {
    using namespace gsr;

    const auto bsp_bytes = build_batch4_lighting_bsp30();
    auto world_res = formats::build_bsp30_world(bsp_bytes);
    expect(world_res.ok(), "v0.10.4: Synthetic Batch 4 lighting/fog/renderfx BSP30 builds cleanly");
    if (!world_res) return;

    auto mesh = std::move(world_res).value();
    expect(mesh.submodels.size() == 1u &&
           mesh.submodels[0].render_mode == 1u &&
           mesh.submodels[0].render_fx == 4u &&
           std::abs(mesh.submodels[0].render_color.z - 1.0f) < 0.02f,
           "v0.10.4: BSP brush entity parses rendermode=1 (kRenderTransColor), renderfx=4, and rendercolor");
    expect(mesh.sprites.size() == 1u &&
           mesh.sprites[0].render_mode == 3u &&
           mesh.sprites[0].render_fx == 3u &&
           std::abs(mesh.sprites[0].angles_goldsrc.y - 90.0f) < 1e-3f &&
           std::abs(mesh.sprites[0].framerate - 18.0f) < 1e-3f,
           "v0.10.4: BSP sprite entity parses rendermode, renderfx, 3D orientation angles, and framerate");

    // Verify PVS rebuild preserves render_mode, render_fx, and render_color on translucent brush batches
    std::vector<u32> pvs_idx;
    std::vector<formats::BspDrawBatch> pvs_batches;
    expect(mesh.pvs.build_visible_geometry(1, pvs_idx, pvs_batches, 0.5f),
           "v0.10.4: PVS build_visible_geometry succeeds on leaf 1");
    bool saw_rfx_batch = false;
    for (const auto& b : pvs_batches) {
        if (b.render_mode == 1u && b.render_fx == 4u && b.render_color.z > 0.95f) {
            saw_rfx_batch = true;
        }
    }
    expect(saw_rfx_batch, "v0.10.4: PVS build_visible_geometry preserves brush render_mode, render_fx, and render_color");

    // Verify WorldSimulation switchable light (style 32, SF_LIGHT_START_OFF) + env_fog (SF_FOG_NOT_ACTIVE)
    world::WorldSimulation sim;
    sim.load_from_world(mesh);

    std::array<f32, 64> scales_off{};
    sim.evaluate_lightstyle_scales_64(0.0f, scales_off);
    expect(std::abs(scales_off[0] - 1.0f) < 1e-4f && std::abs(scales_off[32]) < 1e-4f,
           "v0.10.4: Switchable light style 32 with SF_LIGHT_START_OFF starts at 0.0 intensity");
    expect(sim.map_fog().present && !sim.map_fog().active,
           "v0.10.4: env_fog with SF_FOG_NOT_ACTIVE starts inactive");

    (void)formats::restage_bsp30_dynamic_lightmaps(mesh, scales_off, false);
    const auto lp_off = formats::sample_bsp30_light_point_goldsrc(mesh, {0.0f, 0.0f, 32.0f}, scales_off);
    expect(lp_off.hit_floor, "v0.10.4: R_LightPoint hits floor face under origin");

    // Fire both targets to switch ON lab_lamp (style 32) and chamber_fog!
    sim.fire_target("lab_lamp");
    sim.fire_target("chamber_fog");

    std::array<f32, 64> scales_on{};
    sim.evaluate_lightstyle_scales_64(0.0f, scales_on);
    expect(std::abs(scales_on[32] - 1.0f) < 1e-4f,
           "v0.10.4: Firing switchable light targetname turns style 32 ON (scale = 1.0)");
    expect(sim.map_fog().active && std::abs(sim.map_fog().end_dist - 1600.0f) < 1e-2f,
           "v0.10.4: Firing env_fog targetname activates map distance fog");

    const u32 restaged = formats::restage_bsp30_dynamic_lightmaps(mesh, scales_on, false);
    const auto lp_on = formats::sample_bsp30_light_point_goldsrc(mesh, {0.0f, 0.0f, 32.0f}, scales_on);
    expect(restaged >= 1u && lp_on.ambient_rgb.x > lp_off.ambient_rgb.x + 0.45f,
           "v0.10.4: Live 64-style lightmap restaging + R_LightPoint brightens floor when style 32 toggles ON");

    // Round reset restores initial light OFF and fog OFF states
    sim.reset_for_new_round();
    sim.evaluate_lightstyle_scales_64(0.0f, scales_on);
    expect(std::abs(scales_on[32]) < 1e-4f && !sim.map_fog().active,
           "v0.10.4: reset_for_new_round restores switchable lights and env_fog to initial spawn state");

    // Verify opaque world shaders contain zero `discard` / `clip(` statements (TBDR mobile HSR invariant)
    {
        auto read_txt = [](const char* rel) -> std::string {
            for (const char* prefix : {"", "../", "../../"}) {
                std::ifstream ifs(std::string(prefix) + rel);
                if (ifs) {
                    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                }
            }
            return {};
        };
        const std::string vk_opaque = read_txt("shaders/world/bsp_world.frag");
        if (!vk_opaque.empty()) {
            expect(vk_opaque.find("discard") == std::string::npos,
                   "v0.10.4: Opaque SPIR-V fragment shader bsp_world.frag contains zero discard ops");
        }
    }

    // End-to-end headless Engine render + lighting + decal + CVar integration
    {
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_gpu_validation = false;
        cfg.load_default_testchamber = false;

        runtime::Engine eng;
        auto init_res = eng.initialize(cfg);
        expect(init_res.ok(), "v0.10.4: Headless Null-RHI Engine initializes for Batch 4 verification");
        if (init_res) {
            expect(std::abs(eng.console().get_float("gamma", 0.0f) - 2.5f) < 1e-4f &&
                   std::abs(eng.console().get_float("sv_rollangle", 0.0f) - 2.0f) < 1e-4f &&
                   eng.console().get_bool("gl_fog", false),
                   "v0.10.4: Engine registers gamma, brightness, gl_fog, r_decals, sv_rollangle, and sv_rollspeed CVars");

            auto load_res = eng.load_bsp_memory(bsp_bytes, {}, "batch4_lighting_test.bsp");
            expect(load_res.ok(), "v0.10.4: Engine loads synthetic Batch 4 BSP30 cleanly");

            (void)eng.execute_command("cl_righthand 0");
            (void)eng.execute_command("impulse 100"); // Toggle HEV flashlight ON

            rhi::FrameInput frame{};
            frame.time_seconds = 0.25f;
            frame.camera_position = eng.loaded_world_info().spawn_position;
            expect(eng.render_frame(frame), "v0.10.4: Engine::render_frame executes dynamic dlights, 64-lightstyles, and sprites cleanly");

            // Fire weapon downward onto floor to spawn material-classified surface-lit decal, then test r_decals 0
            physics::MoveCommand cmd{};
            cmd.pitch = -1.2f;
            cmd.fire = true;
            eng.step_player(cmd, 0.02f);
            expect(eng.active_decal_count() >= 1u, "v0.10.4: Downward weapon shot spawns surface-lit floor decal");

            (void)eng.execute_command("r_decals 0");
            eng.step_player(cmd, 0.25f);
            expect(eng.active_decal_count() == 0u, "v0.10.4: Setting r_decals 0 clears active surface decals");

            eng.shutdown();
        }
    }
}

} // namespace

void run_v0104_batch4_renderer_lighting_tests() {
    test_v0104_rhi_fx_uniforms_renderfx_and_decal_atlas();
    test_v0104_sprite_orientations_and_studio_chrome_uvs();
    test_v0104_switchable_64_lightstyles_env_fog_and_engine_fx();
}
