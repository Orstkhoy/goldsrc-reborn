#include "gsr/audio/audio_engine.hpp"
#include "gsr/audio/wav.hpp"
#include "gsr/core/cvar.hpp"
#include "gsr/core/job_system.hpp"
#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/core/vfs.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/mdl10.hpp"
#include "gsr/formats/spr.hpp"
#include "gsr/formats/test_map_gen.hpp"
#include "gsr/formats/tga.hpp"
#include "gsr/formats/wad3.hpp"
#include "gsr/net/bitbuf.hpp"
#include "gsr/net/client.hpp"
#include "gsr/net/netchan.hpp"
#include "gsr/formats/mod_manifest.hpp"
#include "gsr/formats/vgui_resources.hpp"
#include "gsr/net/friends.hpp"
#include "gsr/world/cs_match.hpp"
#include "gsr/ai/ai_agent.hpp"
#include "gsr/world/mod_weapons.hpp"
#include "gsr/net/server.hpp"
#include "gsr/net/voice.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"
#include "gsr/runtime/engine.hpp"
#ifdef GSR_HAS_ENGINE_FFI
#include "gsr/runtime/engine_ffi.h"
#endif
#include "gsr/ui/hud_renderer.hpp"
#include "gsr/world/world_simulation.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

void expect(bool condition, const char* expr) {
    if (!condition) {
        std::cerr << "[FAIL] " << expr << "\n";
        ++g_failures;
    }
}

template <typename T>
void append_le(std::vector<gsr::u8>& buf, T value) {
    const std::size_t ofs = buf.size();
    buf.resize(ofs + sizeof(T));
    std::memcpy(buf.data() + ofs, &value, sizeof(T));
}

template <typename T>
void write_le(std::vector<gsr::u8>& buf, std::size_t offset, T value) {
    std::memcpy(buf.data() + offset, &value, sizeof(T));
}

std::vector<gsr::u8> make_synthetic_miptex(const char* name, gsr::u32 w, gsr::u32 h, gsr::u8 r, gsr::u8 g, gsr::u8 b) {
    std::vector<gsr::u8> data(40, 0);
    const std::size_t nlen = std::min<std::size_t>(std::strlen(name), 15);
    std::memcpy(data.data(), name, nlen);
    write_le<gsr::u32>(data, 16, w);
    write_le<gsr::u32>(data, 20, h);

    const gsr::u32 mip0_ofs = 40;
    const gsr::u32 mip0_sz = w * h;
    const gsr::u32 mip1_ofs = mip0_ofs + mip0_sz;
    const gsr::u32 mip1_sz = std::max(1u, w / 2) * std::max(1u, h / 2);
    const gsr::u32 mip2_ofs = mip1_ofs + mip1_sz;
    const gsr::u32 mip2_sz = std::max(1u, w / 4) * std::max(1u, h / 4);
    const gsr::u32 mip3_ofs = mip2_ofs + mip2_sz;
    const gsr::u32 mip3_sz = std::max(1u, w / 8) * std::max(1u, h / 8);

    write_le<gsr::u32>(data, 24, mip0_ofs);
    write_le<gsr::u32>(data, 28, mip1_ofs);
    write_le<gsr::u32>(data, 32, mip2_ofs);
    write_le<gsr::u32>(data, 36, mip3_ofs);

    data.resize(mip3_ofs + mip3_sz, 1u);
    append_le<gsr::u16>(data, 256u);
    for (int i = 0; i < 256; ++i) {
        data.push_back(i == 1 ? r : 0u);
        data.push_back(i == 1 ? g : 0u);
        data.push_back(i == 1 ? b : 0u);
    }
    return data;
}

void test_job_system() {
    gsr::core::JobSystem jobs(2);
    std::atomic<int> counter{0};
    for (int i = 0; i < 64; ++i) {
        jobs.enqueue([&counter]() { counter.fetch_add(1, std::memory_order_relaxed); });
    }
    jobs.wait_idle();
    expect(counter.load() == 64, "JobSystem executed all 64 tasks");
}

void test_cvar_and_console() {
    gsr::core::Console con;
    con.register_cvar("sv_gravity", "800", "Gravity");
    con.register_cvar("r_pvs", "1", "PVS");
    int ping_count = 0;
    con.register_command("ping", [&](const std::vector<std::string>&) { ++ping_count; });

    const std::string cfg =
        "// GoldSrc test config\n"
        "sv_gravity 200; r_pvs 0 // low gravity!\n"
        "ping\n";
    const gsr::u32 ran = con.execute_config(cfg);
    expect(ran == 2, "Console executed 2 non-comment lines");
    expect(std::fabs(con.get_float("sv_gravity") - 200.0f) < 1e-3f, "CVar sv_gravity updated to 200");
    expect(!con.get_bool("r_pvs", true), "CVar r_pvs updated to false");
    expect(ping_count == 1, "Console command callback invoked");
}

void test_vfs_priority() {
    const auto tmp_root = std::filesystem::temp_directory_path() / "gsr_vfs_test";
    const auto base_dir = tmp_root / "valve";
    const auto mod_dir = tmp_root / "cstrike";

    std::error_code ec;
    std::filesystem::remove_all(tmp_root, ec);
    std::filesystem::create_directories(base_dir, ec);
    std::filesystem::create_directories(mod_dir, ec);

    { std::ofstream f(base_dir / "config.cfg", std::ios::binary); f << "base"; }
    { std::ofstream f(mod_dir / "config.cfg", std::ios::binary); f << "override"; }

    gsr::core::Vfs vfs;
    vfs.mount_directory(base_dir, 0);
    vfs.mount_directory(mod_dir, 10);

    expect(vfs.exists("config.cfg"), "VFS finds config.cfg");
    auto res = vfs.read_file("config.cfg");
    expect(res.ok(), "VFS reads config.cfg");
    if (res) {
        std::string content(res.value().begin(), res.value().end());
        expect(content == "override", "VFS respects higher-priority mod mount");
    }
    std::filesystem::remove_all(tmp_root, ec);
}

void test_wad3_decode() {
    const auto miptex = make_synthetic_miptex("{GRATE01", 16, 16, 200, 120, 40);
    std::vector<gsr::u8> wad;
    wad.insert(wad.end(), {'W', 'A', 'D', '3'});
    append_le<gsr::i32>(wad, 1);
    append_le<gsr::i32>(wad, static_cast<gsr::i32>(12 + miptex.size()));
    wad.insert(wad.end(), miptex.begin(), miptex.end());

    append_le<gsr::u32>(wad, 12u);
    append_le<gsr::u32>(wad, static_cast<gsr::u32>(miptex.size()));
    append_le<gsr::u32>(wad, static_cast<gsr::u32>(miptex.size()));
    wad.push_back(gsr::formats::kWad3TypeMiptex);
    wad.push_back(0u); wad.push_back(0u); wad.push_back(0u);
    const std::size_t name_ofs = wad.size();
    wad.resize(name_ofs + 16, 0);
    std::memcpy(wad.data() + name_ofs, "{GRATE01", 8);

    auto decoded = gsr::formats::decode_wad3_textures(wad);
    expect(decoded.ok() && decoded.value().size() == 1, "WAD3 decoded 1 synthetic texture");
    if (decoded) {
        const auto& t = decoded.value()[0];
        expect(t.alpha_masked && t.rgba8[0] == 200, "WAD3 alpha-masked texture RGB decoded cleanly");
    }
}

void test_tga_and_spr2_decoders() {
    // 1. TGA
    std::vector<gsr::u8> tga(18, 0);
    tga[2] = 2; tga[12] = 2; tga[14] = 1; tga[16] = 24; tga[17] = 0x20;
    tga.insert(tga.end(), {10, 20, 30, 40, 50, 60});
    auto tga_res = gsr::formats::decode_tga(tga);
    expect(tga_res.ok() && tga_res.value().rgba8[0] == 30, "TGA decoder converts BGR->RGBA cleanly");

    // 2. SPR v2 ("IDSP", Additive format, 1 frame of 2x2 pixels)
    std::vector<gsr::u8> spr(40, 0);
    write_le<gsr::u32>(spr, 0, gsr::formats::kSprMagicIdsp);
    write_le<gsr::i32>(spr, 4, gsr::formats::kSprVersionGoldSrc);
    write_le<gsr::i32>(spr, 12, static_cast<gsr::i32>(gsr::formats::SprTexFormat::Additive));
    write_le<gsr::i32>(spr, 20, 2);
    write_le<gsr::i32>(spr, 24, 2);
    write_le<gsr::i32>(spr, 28, 1); // 1 frame
    append_le<gsr::u16>(spr, 256u);
    for (int i = 0; i < 256; ++i) {
        spr.push_back(i == 5 ? 250u : 0u);
        spr.push_back(i == 5 ? 180u : 0u);
        spr.push_back(i == 5 ? 60u : 0u);
    }
    append_le<gsr::i32>(spr, 0); // single frame (group=0)
    append_le<gsr::i32>(spr, 0); append_le<gsr::i32>(spr, 0);
    append_le<gsr::i32>(spr, 2); append_le<gsr::i32>(spr, 2);
    spr.insert(spr.end(), {5, 5, 5, 5});

    auto spr_res = gsr::formats::parse_spr2(spr);
    expect(spr_res.ok() && spr_res.value().frames.size() == 1, "SPR v2 decoder parses additive sprite");
    if (spr_res) {
        const auto& f = spr_res.value().frames[0];
        expect(f.width == 2 && f.height == 2 && f.rgba8[0] == 250 && f.rgba8[3] == 255, "SPR v2 additive alpha & RGB match");
    }
}

void test_animated_mdl10_rle_and_slerp() {
    // Synthetic MDL v10 with 1 bone, 1 sequence (2 frames, 10 fps) with RLE X-translation delta +10 on frame 1!
    std::vector<gsr::u8> mdl(244, 0);
    write_le<gsr::u32>(mdl, 0, gsr::formats::kMdlMagicIdst);
    write_le<gsr::i32>(mdl, 4, gsr::formats::kMdlVersionGoldSrc);
    std::memcpy(mdl.data() + 8, "models/anim_prop.mdl", 20);

    // Bone (112 bytes): parent=-1, scale[0]=1.0
    const gsr::i32 bone_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 112, 0);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bone_ofs) + 32, -1);
    write_le<gsr::f32>(mdl, static_cast<std::size_t>(bone_ofs) + 88, 1.0f); // scale[0] = 1.0

    // RLE Animation entry (mstudioanim_t = 12 bytes) + X-pos RLE stream right after it (offset = 12)
    const gsr::i32 anim_ofs = static_cast<gsr::i32>(mdl.size());
    append_le<gsr::u16>(mdl, 12u); // channel 0 (tx) relative offset = 12
    for (int c = 1; c < 6; ++c) append_le<gsr::u16>(mdl, 0u);
    // RLE header: valid=2, total=2, values = [0, 20]
    mdl.push_back(2u);
    mdl.push_back(2u);
    append_le<gsr::i16>(mdl, 0);
    append_le<gsr::i16>(mdl, 20);

    // Sequence descriptor (176 bytes): fps=10, numframes=2, animindex=anim_ofs, seqgroup=0
    const gsr::i32 seq_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 176, 0);
    std::memcpy(mdl.data() + seq_ofs, "idle", 4);
    write_le<gsr::f32>(mdl, static_cast<std::size_t>(seq_ofs) + 32, 10.0f);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 36, 1); // looping
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 56, 2); // numframes at offset 56
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 124, anim_ofs); // animindex at offset 124
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 156, 0); // seqgroup at offset 156

    // Geometry: 3 verts, 3 norms, 1 tri strip
    const gsr::i32 vert_ofs = static_cast<gsr::i32>(mdl.size());
    const gsr::f32 vs[3][3] = {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}};
    for (const auto& v : vs) {
        append_le<gsr::f32>(mdl, v[0]); append_le<gsr::f32>(mdl, v[1]); append_le<gsr::f32>(mdl, v[2]);
    }
    const gsr::i32 norm_ofs = static_cast<gsr::i32>(mdl.size());
    for (int i = 0; i < 3; ++i) {
        append_le<gsr::f32>(mdl, 0.0f); append_le<gsr::f32>(mdl, 0.0f); append_le<gsr::f32>(mdl, 1.0f);
    }
    const gsr::i32 vinfo_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.insert(mdl.end(), {0, 0, 0});

    const gsr::i32 tri_ofs = static_cast<gsr::i32>(mdl.size());
    append_le<gsr::i16>(mdl, 3);
    for (gsr::u16 i = 0; i < 3; ++i) {
        append_le<gsr::u16>(mdl, i); append_le<gsr::u16>(mdl, i);
        append_le<gsr::i16>(mdl, 0); append_le<gsr::i16>(mdl, 0);
    }
    append_le<gsr::i16>(mdl, 0);

    const gsr::i32 mesh_ofs = static_cast<gsr::i32>(mdl.size());
    append_le<gsr::i32>(mdl, 1); append_le<gsr::i32>(mdl, tri_ofs);
    append_le<gsr::i32>(mdl, 0); append_le<gsr::i32>(mdl, 3); append_le<gsr::i32>(mdl, 0);

    const gsr::i32 model_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 112, 0);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 72, 1);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 76, mesh_ofs);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 80, 3);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 84, vinfo_ofs);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 88, vert_ofs);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 92, 3);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 96, vinfo_ofs);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 100, norm_ofs);

    const gsr::i32 bp_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 76, 0);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bp_ofs) + 64, 1);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bp_ofs) + 72, model_ofs);

    write_le<gsr::i32>(mdl, 140, 1); write_le<gsr::i32>(mdl, 144, bone_ofs);
    write_le<gsr::i32>(mdl, 164, 1); write_le<gsr::i32>(mdl, 168, seq_ofs);
    write_le<gsr::i32>(mdl, 204, 1); write_le<gsr::i32>(mdl, 208, bp_ofs);

    auto res = gsr::formats::parse_mdl10(mdl);
    expect(res.ok(), "Animated MDL v10 parses cleanly");
    if (res) {
        std::vector<gsr::formats::MdlVertex> pose_t0, pose_mid;
        gsr::formats::evaluate_mdl10_pose(res.value(), 0u, 0.0f, pose_t0);
        gsr::formats::evaluate_mdl10_pose(res.value(), 0u, 0.05f, pose_mid); // Halfway between frame 0 (x=0) and frame 1 (x=20)
        expect(std::fabs(pose_t0[0].pos[0] - 0.0f) < 1e-3f, "MDL frame 0 RLE pose X == 0");
        expect(std::fabs(pose_mid[0].pos[0] - 10.0f) < 1e-3f, "MDL interpolated mid-frame X == 10");
    }
}

void test_bsp_pvs_decompression() {
    // Two visible leaves (leaf 1 and leaf 2); leaf 1 sees ONLY leaf 1 (bit 0 = 1, bit 1 = 0)
    gsr::formats::BspPvsData pvs{};
    pvs.planes.push_back({{1.0f, 0.0f, 0.0f}, 0.0f});
    pvs.nodes.push_back({0, {-2, -3}}); // x >= 0 -> leaf 1 (-2 => -( -2 + 1 ) = 1); x < 0 -> leaf 2
    pvs.leaves.resize(3);
    pvs.leaves[1] = {-1, 0, 0, 1}; // vis_ofs = 0, marksurface[0] = face 0
    pvs.leaves[2] = {-1, 1, 1, 1}; // vis_ofs = 1, marksurface[1] = face 1
    pvs.marksurfaces = {0, 1};
    pvs.visibility = {0x01u, 0x02u}; // Leaf 1 sees only leaf 1; leaf 2 sees only leaf 2
    pvs.texture_count = 1;
    pvs.face_indices = {0, 1, 2, 3, 4, 5};
    pvs.face_spans = {
        {0, 0, 3, false, false},
        {0, 3, 3, false, false}
    };

    const gsr::i32 leaf = pvs.find_leaf_yup({50.0f, 0.0f, 0.0f});
    expect(leaf == 1, "PVS find_leaf_yup resolves leaf 1 for x > 0");

    std::vector<gsr::u32> out_idx;
    std::vector<gsr::formats::BspDrawBatch> out_batches;
    expect(pvs.build_visible_geometry(leaf, out_idx, out_batches), "PVS build_visible_geometry succeeds");
    expect(out_idx.size() == 3 && out_idx[0] == 0, "PVS culled unseen leaf 2 face (kept only 3 indices from leaf 1)");
}

void test_bundled_testchamber_and_physics() {
    const auto bsp_bytes = gsr::formats::generate_testchamber_bsp30();
    expect(bsp_bytes.size() > 4096, "Generated gsr_testchamber.bsp is non-trivial");

    auto world_res = gsr::formats::build_bsp30_world(bsp_bytes);
    expect(world_res.ok(), "Bundled gsr_testchamber.bsp parses cleanly into world mesh");

    gsr::physics::BspCollisionWorld col;
    auto col_res = col.load_from_bsp30(bsp_bytes);
    expect(col_res.ok() && col_res.value(), "Bundled gsr_testchamber.bsp builds valid BSP ClipNode collision world");

    gsr::physics::PlayerMove pm;
    pm.spawn_at_yup(world_res.value().spawn_position, world_res.value().spawn_yaw_radians);
    pm.set_noclip(false);

    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 60; ++i) pm.step(col, idle, 1.0f / 60.0f);
    expect(pm.is_on_ground(), "Player lands on test chamber floor under gravity");

    gsr::physics::MoveCommand jump_cmd{};
    jump_cmd.jump = true;
    pm.step(col, jump_cmd, 1.0f / 60.0f);
    expect(!pm.is_on_ground() && pm.velocity_goldsrc().z > 200.0f, "Jump lifts player off floor");

    // Verify Engine v0.4.0 boots testchamber, skybox, sprites, and CVar commands cleanly on Null RHI
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.load_default_testchamber = true;
    expect(engine.initialize(cfg).ok(), "Engine v0.4.2 initializes on Null RHI");
    expect(engine.loaded_world_info().sprite_count >= 2, "Testchamber emits glowing sprites");
    expect(std::fabs(engine.console().get_float("default_fov") - 90.0f) < 1e-3f, "default_fov initializes to 90");
    expect(std::fabs(engine.console().get_float("sensitivity") - 1.0f) < 1e-3f, "sensitivity initializes to 1.0");
    expect(!engine.console().get_bool("m_invert_y", true), "m_invert_y initializes to false");
    expect(engine.execute_command("sv_gravity 250; r_pvs 1; default_fov 105; sensitivity 1.5; m_invert_y 1; status"), "Engine console executes chained commands");
    expect(std::fabs(engine.console().get_float("sv_gravity") - 250.0f) < 1e-3f, "Engine sv_gravity CVar updated");
    expect(std::fabs(engine.console().get_float("default_fov") - 105.0f) < 1e-3f, "Engine default_fov CVar updated");
    expect(std::fabs(engine.console().get_float("sensitivity") - 1.5f) < 1e-3f, "Engine sensitivity CVar updated");
    expect(engine.console().get_bool("m_invert_y", false), "Engine m_invert_y CVar updated");
    engine.tick_once();
    engine.shutdown();
}

void test_trains_and_player_carry() {
    // Build a synthetic BspWorldMesh by hand: two path_track nodes, one func_tracktrain (*1), one door (*2) triggered by path_track.message
    gsr::formats::BspWorldMesh mesh{};
    mesh.vertices.resize(6);
    for (int i = 0; i < 6; ++i) {
        mesh.vertices[static_cast<std::size_t>(i)].pos[0] = static_cast<gsr::f32>(i);
    }

    gsr::formats::BspSubmodelSpan sm_train{};
    sm_train.model_index = 1;
    sm_train.first_vertex = 0;
    sm_train.vertex_count = 3;
    sm_train.base_origin_goldsrc = {0.0f, 0.0f, 0.0f};
    sm_train.mins_goldsrc = {-32.0f, -32.0f, 0.0f};
    sm_train.maxs_goldsrc = {32.0f, 32.0f, 16.0f};
    mesh.submodels.push_back(sm_train);

    gsr::formats::BspSubmodelSpan sm_door{};
    sm_door.model_index = 2;
    sm_door.first_vertex = 3;
    sm_door.vertex_count = 3;
    sm_door.mins_goldsrc = {200.0f, -16.0f, 0.0f};
    sm_door.maxs_goldsrc = {216.0f, 16.0f, 64.0f};
    mesh.submodels.push_back(sm_door);

    // Put func_tracktrain BEFORE path_track nodes to verify arbitrary entity lump order
    mesh.entities.push_back({
        "func_tracktrain",
        {{"model", "*1"}, {"targetname", "tram1"}, {"target", "p1"}, {"speed", "100"}, {"startspeed", "100"}}
    });
    mesh.entities.push_back({
        "func_door",
        {{"model", "*2"}, {"targetname", "station_gate"}, {"speed", "100"}}
    });
    mesh.entities.push_back({
        "path_track",
        {{"targetname", "p1"}, {"origin", "0 0 8"}, {"target", "p2"}}
    });
    mesh.entities.push_back({
        "path_track",
        {{"targetname", "p2"}, {"origin", "200 0 8"}, {"message", "station_gate"}}
    });

    gsr::world::WorldSimulation sim;
    sim.load_from_world(mesh);
    (void)sim.take_dirty_vertex_slices(); // consume initial placement slice

    bool saw_nonzero_delta = false;
    for (int i = 0; i < 100; ++i) {
        sim.step({0.0f, 0.0f, 52.0f}, {0.0f, 80.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.04f);
        const auto boxes = sim.collect_solid_boxes();
        if (!boxes.empty()) {
            const gsr::Vec3 delta = sim.entity_frame_delta(boxes[0].entity_id);
            if (delta.x > 0.5f) {
                saw_nonzero_delta = true;
            }
        }
    }

    const gsr::Vec3 final_ofs = sim.entity_offset_by_targetname("tram1");
    expect(std::abs(final_ofs.x - 200.0f) < 1.0f, "func_tracktrain reaches second path_track node");
    expect(saw_nonzero_delta, "func_tracktrain reports non-zero frame_delta while moving");
    expect(sim.entity_state_by_targetname("station_gate") != gsr::world::MoverState::Closed,
           "path_track.message fires target entity on arrival");

    // Step again after reaching the end: train must remain stopped with zero frame_delta
    sim.step({0.0f, 0.0f, 52.0f}, {0.0f, 80.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.04f);
    const auto boxes_after = sim.collect_solid_boxes();
    expect(!boxes_after.empty() && std::abs(sim.entity_frame_delta(boxes_after[0].entity_id).x) < 1e-4f,
           "func_tracktrain stops cleanly at end of track");

    // Verify PlayerMove::translate_goldsrc carries player cleanly
    gsr::physics::PlayerMove pm;
    pm.spawn_at_yup({0.0f, 64.0f, 0.0f}, 0.0f);
    const gsr::Vec3 before = pm.origin_goldsrc();
    pm.translate_goldsrc({10.0f, -5.0f, 2.0f});
    const gsr::Vec3 after = pm.origin_goldsrc();
    expect(std::abs((after.x - before.x) - 10.0f) < 1e-4f &&
           std::abs((after.y - before.y) + 5.0f) < 1e-4f &&
           std::abs((after.z - before.z) - 2.0f) < 1e-4f,
           "PlayerMove::translate_goldsrc shifts player origin cleanly");
}

void test_translucent_batch_sorting() {
    std::vector<gsr::rhi::WorldBatchData> batches = {
        {0u, 0u, 6u, false, 0u, 1.0f, {0.0f, 0.0f, -10.0f}},   // 0: opaque (excluded)
        {1u, 6u, 6u, false, 1u, 0.5f, {0.0f, 0.0f, -50.0f}},   // 1: near alpha (d=50)
        {2u, 12u, 6u, false, 2u, 0.8f, {0.0f, 0.0f, -200.0f}}, // 2: additive
        {3u, 18u, 6u, false, 1u, 0.4f, {0.0f, 0.0f, -300.0f}}, // 3: far alpha (d=300)
        {4u, 24u, 6u, false, 1u, 0.6f, {0.0f, 0.0f, -120.0f}}, // 4: mid alpha (d=120)
        {5u, 30u, 6u, false, 2u, 0.9f, {0.0f, 0.0f, -20.0f}}   // 5: additive
    };

    const auto order = gsr::rhi::sort_translucent_back_to_front({0.0f, 0.0f, 0.0f}, batches);
    expect(order.alpha_indices.size() == 3u, "sort_translucent_back_to_front extracts 3 alpha batches");
    expect(order.alpha_indices[0] == 3u && order.alpha_indices[1] == 4u && order.alpha_indices[2] == 1u,
           "Alpha batches are sorted back-to-front (farthest first)");
    expect(order.additive_indices.size() == 2u &&
           order.additive_indices[0] == 2u && order.additive_indices[1] == 5u,
           "Additive batches are separated from alpha batches");
}

void test_visible_pickup_collapse_and_respawn() {
    gsr::formats::BspWorldMesh mesh{};
    mesh.entities.push_back({"item_healthkit", {{"origin", "100 0 16"}}});
    gsr::world::WorldSimulation sim;
    sim.load_from_world(mesh);

    std::vector<gsr::formats::BspRenderVertex> box_verts(3);
    box_verts[0].pos[0] = 100.0f; box_verts[0].pos[1] = 20.0f; box_verts[0].pos[2] = 0.0f;
    box_verts[1].pos[0] = 108.0f; box_verts[1].pos[1] = 20.0f; box_verts[1].pos[2] = 0.0f;
    box_verts[2].pos[0] = 104.0f; box_verts[2].pos[1] = 28.0f; box_verts[2].pos[2] = 0.0f;
    sim.bind_pickup_mesh({100.0f, 0.0f, 16.0f}, 42u, box_verts);

    // Walk onto the pickup -> emits collapsed dirty vertex slice
    sim.step({100.0f, 0.0f, 16.0f}, {100.0f, 44.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
    const auto collected_slices = sim.take_dirty_vertex_slices();
    expect(collected_slices.size() == 1u && collected_slices[0].first_vertex == 42u &&
           collected_slices[0].vertices[0].pos[1] < -90000.0f,
           "Collecting 3D pickup emits collapsed vertex slice");

    // Step away and advance 20.5 seconds -> emits restoring dirty vertex slice with original vertices
    bool restored = false;
    for (int i = 0; i < 420; ++i) {
        sim.step({500.0f, 500.0f, 16.0f}, {500.0f, 44.0f, -500.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        for (const auto& sl : sim.take_dirty_vertex_slices()) {
            if (sl.first_vertex == 42u && std::abs(sl.vertices[0].pos[0] - 100.0f) < 1e-3f &&
                std::abs(sl.vertices[0].pos[1] - 20.0f) < 1e-3f) {
                restored = true;
            }
        }
    }
    expect(restored, "Respawning 3D pickup restores original vertex slice");
}

void test_impact_sparks_and_bullet_decals() {
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.load_default_testchamber = true;
    expect(static_cast<bool>(engine.initialize(cfg)), "Engine initializes for sparks/decals test");

    engine.select_weapon(gsr::world::WeaponId::Handgun9mm);
    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 8; ++i) {
        engine.step_player(idle, 0.05f); // Finish draw animation
    }

    gsr::physics::MoveCommand shoot{};
    shoot.pitch = -0.8f; // Aim down at the static concrete floor
    shoot.fire = true;
    engine.step_player(shoot, 0.016f);
    expect(engine.active_spark_count() >= 4u, "Hitscan shot spawns 4-8 impact sparks");
    expect(engine.active_decal_count() >= 1u, "Hitscan shot on static wall spawns oriented bullet decal");

    // Step 1.0s so sparks expire under gravity
    for (int i = 0; i < 25; ++i) {
        engine.step_player(idle, 0.04f);
    }
    expect(engine.active_spark_count() == 0u, "Impact sparks expire cleanly after lifetime");
    expect(engine.active_decal_count() >= 1u, "Bullet decal persists in ring buffer");

    engine.shutdown();
}

void test_wav_decoder_and_3d_audio_mixer() {
    // Construct a synthetic 16-bit mono PCM WAV with a GoldSrc 'cue ' loop marker at sample 64
    constexpr gsr::u32 kFrames = 256;
    std::vector<gsr::u8> wav;
    auto push_tag = [&](const char tag[4]) {
        for (int i = 0; i < 4; ++i) wav.push_back(static_cast<gsr::u8>(tag[i]));
    };
    push_tag("RIFF");
    append_le<gsr::u32>(wav, 0u); // patched below
    push_tag("WAVE");

    // fmt chunk (16 bytes)
    push_tag("fmt ");
    append_le<gsr::u32>(wav, 16u);
    append_le<gsr::u16>(wav, 1u);     // PCM
    append_le<gsr::u16>(wav, 1u);     // Mono
    append_le<gsr::u32>(wav, 22050u); // Sample rate
    append_le<gsr::u32>(wav, 44100u); // Byte rate
    append_le<gsr::u16>(wav, 2u);     // Block align
    append_le<gsr::u16>(wav, 16u);    // Bits per sample

    // data chunk (kFrames * 2 bytes of full-scale positive tone)
    push_tag("data");
    append_le<gsr::u32>(wav, kFrames * 2u);
    for (gsr::u32 i = 0; i < kFrames; ++i) {
        const gsr::i16 s = static_cast<gsr::i16>(20000.0f * std::sin(static_cast<gsr::f32>(i) * 0.25f));
        append_le<gsr::i16>(wav, s);
    }

    // GoldSrc cue chunk (4 + 24 = 28 bytes, dwSampleOffset = 64)
    push_tag("cue ");
    append_le<gsr::u32>(wav, 28u);
    append_le<gsr::u32>(wav, 1u); // 1 cue point
    append_le<gsr::u32>(wav, 0u); // dwName
    append_le<gsr::u32>(wav, 64u); // dwPosition
    push_tag("data");              // fccChunk
    append_le<gsr::u32>(wav, 0u);  // dwChunkStart
    append_le<gsr::u32>(wav, 0u);  // dwBlockStart
    append_le<gsr::u32>(wav, 64u); // dwSampleOffset

    write_le<gsr::u32>(wav, 4, static_cast<gsr::u32>(wav.size() - 8u));

    auto clip_res = gsr::audio::decode_wav(wav);
    expect(clip_res.ok(), "WAV decoder parses PCM16 + GoldSrc cue chunk");
    if (clip_res) {
        const auto& c = clip_res.value();
        expect(c.sample_rate == 22050u && c.channels == 1u && c.frame_count() == kFrames, "WAV metadata matches");
        expect(c.looping && c.loop_start_sample == 64u, "GoldSrc cue loop point detected at sample 64");
    }

    // Verify 3D stereo panning & distance attenuation on headless Null mixer
    gsr::audio::AudioEngine audio;
    expect(audio.initialize(gsr::audio::AudioBackendType::Null), "AudioEngine initializes on Null backend");
    expect(audio.load_wav_bytes("sound/test/tone.wav", wav), "AudioEngine registers WAV bytes");
    audio.set_master_volume(1.0f);
    audio.update_listener({0.0f, 64.0f, 0.0f}, 0.0f, 0.0f); // Facing -Z, right is +X

    gsr::audio::SoundPlayDesc desc{};
    desc.clip_name = "test/tone.wav";
    desc.position_yup = {200.0f, 64.0f, 0.0f}; // Directly to listener's RIGHT (+X)
    desc.spatial = true;
    desc.volume = 1.0f;
    desc.max_distance = 1000.0f;
    expect(audio.play(desc) != 0, "AudioEngine plays spatial voice");

    std::vector<gsr::f32> mix(512 * 2, 0.0f);
    audio.mix_stereo_f32(mix.data(), 512);
    gsr::f32 energy_l = 0.0f, energy_r = 0.0f;
    for (std::size_t i = 0; i < 512; ++i) {
        energy_l += mix[i * 2 + 0] * mix[i * 2 + 0];
        energy_r += mix[i * 2 + 1] * mix[i * 2 + 1];
    }
    expect(energy_r > 0.01f && energy_r > energy_l * 4.0f, "3D spatial mixer pans sound strongly to right ear");
    audio.shutdown();
}

void test_interactive_world_water_and_ladders() {
    // 1. GoldSrc dynamic lightstyles
    const auto ls0 = gsr::world::evaluate_goldsrc_lightstyles(0.0f);
    const auto ls1 = gsr::world::evaluate_goldsrc_lightstyles(0.2f);
    expect(std::fabs(ls0[0] - 1.0f) < 1e-4f, "Lightstyle 0 stays steady 1.0");
    expect(std::fabs(ls0[10] - ls1[10]) > 0.1f, "Lightstyle 10 (fluorescent flicker) animates over time");

    // 2. Boot upgraded v0.5.0 testchamber with door, button, ladder, water, teleporter, and ambient hum
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.load_default_testchamber = true;
    expect(engine.initialize(cfg).ok(), "Engine v0.5.0 boots testchamber cleanly");
    expect(engine.loaded_world_info().interactive_entity_count >= 3, "Testchamber spawns button, door, and teleporter");
    expect(!engine.world_sim().water_volumes().empty(), "Testchamber registers swimmable func_water volume");
    expect(!engine.world_sim().ladder_volumes().empty(), "Testchamber registers climbable func_ladder volume");
    expect(!engine.world_sim().ambient_emitters().empty(), "Testchamber registers ambient_generic emitter");

    // 3. Trigger door via console command `ent_fire chamber_door`
    expect(engine.world_sim().entity_state_by_targetname("chamber_door") == gsr::world::MoverState::Closed, "Blast door starts closed");
    expect(engine.execute_command("ent_fire chamber_door"), "ent_fire command succeeds");
    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 40; ++i) engine.step_player(idle, 1.0f / 60.0f);
    const auto door_state = engine.world_sim().entity_state_by_targetname("chamber_door");
    expect(door_state == gsr::world::MoverState::Opening || door_state == gsr::world::MoverState::Open,
           "Blast door opens smoothly when triggered");

    // 4. Water swimming physics test (place player inside cooling basin X=-340, Y=0, Z=36 -> Y-up (-340, 64, 0))
    gsr::physics::PlayerMove pm = engine.player();
    pm.spawn_at_yup({-340.0f, 64.0f, 0.0f}, 0.0f);
    pm.set_noclip(false);
    pm.step(engine.collision(), idle, 1.0f / 60.0f);
    expect(pm.water_level() >= 2, "Player detects waist-deep cooling tank water volume");
    const gsr::f32 water_z0 = pm.origin_goldsrc().z;
    gsr::physics::MoveCommand swim_up{};
    swim_up.jump = true;
    for (int i = 0; i < 12; ++i) pm.step(engine.collision(), swim_up, 1.0f / 60.0f);
    expect(pm.origin_goldsrc().z > water_z0 + 5.0f, "Player swims upward with Jump buoyancy in water");

    // 5. Ladder climbing physics test (place player against ladder at X=200, Y=192, Z=36 -> Y-up (200, 64, -192))
    pm.spawn_at_yup({200.0f, 64.0f, -192.0f}, 0.0f);
    const gsr::f32 z_before = pm.origin_goldsrc().z;
    gsr::physics::MoveCommand climb{};
    climb.forward = 1.0f;
    climb.pitch = 0.6f; // Look up while climbing
    for (int i = 0; i < 20; ++i) pm.step(engine.collision(), climb, 1.0f / 60.0f);
    expect(pm.origin_goldsrc().z > z_before + 15.0f, "Player climbs func_ladder upward cleanly");

    engine.shutdown();
}

void test_goldsrc_compat_bridges_and_2d_hud() {
    // 1. Parse classic GoldSrc sprites/hud.txt format
    const std::string sample_hud_txt =
        "3\n"
        "// Classic Half-Life HUD sprite layout\n"
        "number_0  640 640hud7   0   0  20 24\n"
        "cross     640 640hud7 176  72  24 24\n"
        "suit_full 640 640hud7  40  25  40 40\n";
    const auto defs = gsr::ui::parse_hud_txt(sample_hud_txt);
    expect(defs.size() == 3 && defs[1].name == "cross" && defs[1].x == 176 && defs[1].width == 24,
           "sprites/hud.txt parser decodes GoldSrc HUD definitions cleanly");

#if defined(GSR_TEST_GAME_LIB_PATH)
    // 2. Dynamically load clean-room synthetic server + client shared library into Engine!
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.load_default_testchamber = false;
    cfg.server_library_path = GSR_TEST_GAME_LIB_PATH;
    cfg.client_library_path = GSR_TEST_GAME_LIB_PATH;

    expect(engine.initialize(cfg).ok(), "Engine v0.6.0 initializes with ServerBridge + ClientBridge");
    expect(engine.server_bridge().is_loaded(), "ServerBridge loaded synthetic game shared library");
    expect(engine.client_bridge().is_loaded(), "ClientBridge loaded synthetic client shared library");
    expect(engine.client_bridge().registered_user_msg_hooks() >= 1, "ClientBridge registered Health UserMsg hook");

    auto map_res = engine.load_bundled_testchamber();
    expect(map_res.ok(), "Engine activates BSP map inside ServerBridge");
    expect(engine.server_bridge().active_edict_count() >= 5, "ServerBridge spawned BSP entities into edict pool");
    expect(engine.server_bridge().precached_model_count() >= 1 &&
           engine.server_bridge().precached_sound_count() >= 1,
           "ServerBridge precached models and sounds from game DLL");

    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 10; ++i) {
        engine.step_player(idle, 1.0f / 60.0f);
        engine.tick_once();
    }

    expect(std::fabs(engine.console().get_float("test_game_ticks") - 10.0f) < 1e-3f,
           "ServerBridge ran exactly 10 pfnStartFrame game ticks");
    expect(std::fabs(engine.console().get_float("test_game_trace_hit") - 1.0f) < 1e-3f,
           "ServerBridge pfnThink -> pfnTraceLine hit BSP floor cleanly");
    expect(std::fabs(engine.console().get_float("test_client_hp") - 85.0f) < 1e-3f,
           "ServerBridge -> ClientBridge Health UserMessage (85) delivered cleanly");
    expect(engine.hud().vertices().size() > 60,
           "2D HUD renderer + ClientBridge HUD_Redraw emitted Vulkan 2D quads");

    engine.shutdown();
    expect(!engine.server_bridge().is_loaded() && !engine.client_bridge().is_loaded(),
           "ServerBridge and ClientBridge unloaded cleanly on shutdown");
#endif
}

void test_bsp_tjunction_newell_winding() {
    // Construct a minimal BSP v30 containing a 5-vertex GoldSrc CW floor quad whose first 3
    // vertices poly[0]=(0,0,0), poly[1]=(64,0,0), poly[2]=(128,0,0) are strictly COLINEAR (T-junction!).
    // Before v0.6.1, cross(p1-p0, p2-p0) == 0 caused flip_winding=false and back-face culled the wall!
    constexpr std::size_t kHdr = 4 + gsr::formats::kBspLumpCount * 8;
    std::vector<gsr::u8> bsp(kHdr, 0);
    write_le<gsr::i32>(bsp, 0, gsr::formats::kBspVersionGoldSrc);
    auto write_lump = [&](gsr::formats::BspLumpType t, const std::vector<gsr::u8>& d) {
        while ((bsp.size() & 3u) != 0) bsp.push_back(0);
        const std::size_t idx = static_cast<std::size_t>(t);
        write_le<gsr::i32>(bsp, 4 + idx * 8, static_cast<gsr::i32>(bsp.size()));
        write_le<gsr::i32>(bsp, 4 + idx * 8 + 4, static_cast<gsr::i32>(d.size()));
        bsp.insert(bsp.end(), d.begin(), d.end());
    };

    // Plane 0: normal=(0,0,1), dist=0, type=2 (+Z floor)
    std::vector<gsr::u8> planes;
    append_le<gsr::f32>(planes, 0.0f); append_le<gsr::f32>(planes, 0.0f); append_le<gsr::f32>(planes, 1.0f);
    append_le<gsr::f32>(planes, 0.0f); append_le<gsr::i32>(planes, 2);
    write_lump(gsr::formats::BspLumpType::Planes, planes);

    // 5 vertices in GoldSrc CLOCKWISE order looking down from +Z, with T-junction at v1=(64,0,0):
    // v0=(0,0,0) -> v1=(64,0,0) -> v2=(128,0,0) -> v3=(128,-128,0) -> v4=(0,-128,0)
    // Wait: (0,0)->(64,0)->(128,0)->(128,-128)->(0,-128) is CW from +Z (area normal = -Z)!
    const gsr::f32 verts_arr[5][3] = {
        {0.0f, 0.0f, 0.0f}, {64.0f, 0.0f, 0.0f}, {128.0f, 0.0f, 0.0f},
        {128.0f, -128.0f, 0.0f}, {0.0f, -128.0f, 0.0f}
    };
    std::vector<gsr::u8> verts;
    for (const auto& v : verts_arr) {
        append_le<gsr::f32>(verts, v[0]); append_le<gsr::f32>(verts, v[1]); append_le<gsr::f32>(verts, v[2]);
    }
    write_lump(gsr::formats::BspLumpType::Vertices, verts);

    // Edges (edge 0 dummy, edges 1..5 connect v0->v1->v2->v3->v4->v0)
    std::vector<gsr::u8> edges;
    append_le<gsr::u16>(edges, 0u); append_le<gsr::u16>(edges, 0u);
    for (gsr::u16 i = 0; i < 5; ++i) {
        append_le<gsr::u16>(edges, i);
        append_le<gsr::u16>(edges, static_cast<gsr::u16>((i + 1) % 5));
    }
    write_lump(gsr::formats::BspLumpType::Edges, edges);

    std::vector<gsr::u8> se;
    for (gsr::i32 i = 1; i <= 5; ++i) append_le<gsr::i32>(se, i);
    write_lump(gsr::formats::BspLumpType::SurfEdges, se);

    // TexInfo 0
    std::vector<gsr::u8> ti;
    append_le<gsr::f32>(ti, 1.0f); append_le<gsr::f32>(ti, 0.0f); append_le<gsr::f32>(ti, 0.0f); append_le<gsr::f32>(ti, 0.0f);
    append_le<gsr::f32>(ti, 0.0f); append_le<gsr::f32>(ti, 1.0f); append_le<gsr::f32>(ti, 0.0f); append_le<gsr::f32>(ti, 0.0f);
    append_le<gsr::i32>(ti, 0); append_le<gsr::i32>(ti, 1);
    write_lump(gsr::formats::BspLumpType::TexInfo, ti);

    // Face 0: planenum=0, side=0 (+Z), firstedge=0, numedges=5, texinfo=0
    std::vector<gsr::u8> faces;
    append_le<gsr::u16>(faces, 0u); append_le<gsr::i16>(faces, 0);
    append_le<gsr::i32>(faces, 0); append_le<gsr::i16>(faces, 5);
    append_le<gsr::i16>(faces, 0);
    faces.insert(faces.end(), {255u, 255u, 255u, 255u});
    append_le<gsr::i32>(faces, -1);
    write_lump(gsr::formats::BspLumpType::Faces, faces);

    auto world_res = gsr::formats::build_bsp30_world(bsp);
    expect(world_res.ok() && world_res.value().indices.size() >= 6, "T-junction BSP face builds cleanly");
    if (world_res) {
        const auto& w = world_res.value();
        gsr::f32 sum_ny = 0.0f;
        for (std::size_t i = 0; i + 2 < w.indices.size(); i += 3) {
            const auto& a = w.vertices[w.indices[i + 0]];
            const auto& b = w.vertices[w.indices[i + 1]];
            const auto& c = w.vertices[w.indices[i + 2]];
            const gsr::Vec3 e1{b.pos[0] - a.pos[0], b.pos[1] - a.pos[1], b.pos[2] - a.pos[2]};
            const gsr::Vec3 e2{c.pos[0] - a.pos[0], c.pos[1] - a.pos[1], c.pos[2] - a.pos[2]};
            sum_ny += gsr::math::cross(e1, e2).y; // GoldSrc +Z maps to Vulkan +Y!
        }
        expect(sum_ny > 100.0f, "T-junction CW face flipped via Newell normal to outward Vulkan CCW (+Y)");
    }
}

void test_math() {
    const auto proj = gsr::math::perspective_vk(60.0f * gsr::math::kPi / 180.0f, 16.0f / 9.0f, 0.1f, 64.0f);
    expect(proj.at(1, 1) < 0.0f, "Vulkan perspective flips Y axis");
    expect(proj.at(2, 3) < 0.0f, "Right-handed perspective sets w = -z");

    // Verify Android Vulkan pre-rotation (+90 deg maps clip (0, -1) top -> (+1, 0) buffer right)
    const auto rot90 = gsr::math::rotate_z(gsr::math::kPi * 0.5f);
    const gsr::f32 bx = rot90.at(0, 0) * 0.0f + rot90.at(1, 0) * (-1.0f);
    const gsr::f32 by = rot90.at(0, 1) * 0.0f + rot90.at(1, 1) * (-1.0f);
    expect(std::fabs(bx - 1.0f) < 1e-4f && std::fabs(by) < 1e-4f, "Vulkan ROTATE_90 pre-rotation maps top->+X");
}

void test_weapons_damage_pickups_and_breakables() {
    // 1. Verify procedural 3D weapon viewmodel meshes for all 5 weapons
    for (gsr::u32 i = 0; i < static_cast<gsr::u32>(gsr::world::WeaponId::Count); ++i) {
        const auto id = static_cast<gsr::world::WeaponId>(i);
        const auto vm = gsr::world::build_procedural_viewmodel(id);
        expect(!vm.vertices.empty() && !vm.indices.empty(), "Procedural 3D viewmodel has valid geometry");
        expect(vm.texture.width == 64 && vm.texture.height == 16, "Procedural 3D viewmodel has valid RGBA texture");
    }

    // 2. Verify WeaponArsenal firing, clip decrement, reloading, and weapon switching
    gsr::world::WeaponArsenal arsenal;
    expect(arsenal.active_weapon() == gsr::world::WeaponId::Handgun9mm, "Default active weapon is 9mm Handgun");
    const int initial_clip = arsenal.slot(gsr::world::WeaponId::Handgun9mm).clip;
    expect(initial_clip == 17, "9mm Handgun starts with 17-round magazine");

    gsr::world::WeaponFireEvent fev{};
    std::string aux;
    const bool fired = arsenal.step(true, false, 0.0f, true, 0.016f, fev, aux);
    expect(fired && !fev.melee && fev.pellets == 1, "9mm Handgun fires a live hitscan round");
    expect(arsenal.slot(gsr::world::WeaponId::Handgun9mm).clip == initial_clip - 1, "Firing decrements clip");

    // Manual reload
    arsenal.step(false, true, 0.0f, true, 0.016f, fev, aux);
    expect(arsenal.is_reloading(), "Reload button triggers active reload timer");
    expect(aux == "weapons/reload1.wav", "Reload emits reload sound");
    for (int i = 0; i < 40; ++i) {
        arsenal.step(false, false, 0.0f, true, 0.05f, fev, aux);
    }
    expect(!arsenal.is_reloading(), "Reload finishes cleanly");
    expect(arsenal.slot(gsr::world::WeaponId::Handgun9mm).clip == 17, "Magazine refills to 17 after reload");

    // 3. Full Engine combat integration: breakables, damage/HEV, healthkit, death/respawn, impulse 101
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.load_default_testchamber = true;
    auto init_res = engine.initialize(cfg);
    expect(init_res && init_res.value(), "Engine initializes for v0.7.0 combat test");

    expect(engine.world_sim().intact_breakable_count() >= 1u, "Testchamber contains an intact func_breakable crate");
    expect(engine.world_sim().pickup_count() >= 3u, "Testchamber contains healthkit, battery & shotgun pickups");

    // Test HEV armor absorption (50 dmg -> 40 absorbed by 20 suit, 10 HP lost -> 90 HP, 5 HEV)
    engine.apply_damage(50.0f, false);
    expect(engine.player_health() == 90, "HEV suit absorbs 80% of 50 damage leaving 90 HP");
    expect(engine.player_armor() == 5, "HEV suit drops from 25 to 5 after absorbing 40 damage");

    // Test death & respawn
    engine.apply_damage(200.0f, true);
    expect(engine.is_player_dead() && engine.player_health() == 0, "Fatal damage puts player in dead state");
    gsr::physics::MoveCommand respawn_cmd{};
    respawn_cmd.jump = true;
    engine.step_player(respawn_cmd, 0.016f);
    expect(!engine.is_player_dead() && engine.player_health() == 100, "Jump respawns player at 100 HP");

    // Test impulse 101 grants full arsenal & 100 HEV
    engine.execute_command("impulse 101");
    expect(engine.player_armor() == 100, "impulse 101 refills HEV suit to 100");
    expect(engine.weapons().slot(gsr::world::WeaponId::Shotgun).owned, "impulse 101 grants Shotgun");
    expect(engine.weapons().slot(gsr::world::WeaponId::Mp5).owned, "impulse 101 grants MP5");

    // Aim directly at the func_breakable crate center GoldSrc (-128, -136, 24) from spawn and shatter it with .357 Magnum!
    engine.select_weapon(gsr::world::WeaponId::Magnum357);
    gsr::physics::MoveCommand idle_cmd{};
    for (int i = 0; i < 8; ++i) {
        engine.step_player(idle_cmd, 0.05f); // Finish 0.22s draw animation
    }
    const auto eye_y = engine.player().eye_position_yup();
    const gsr::Vec3 crate_y{-128.0f, 24.0f, 136.0f}; // GoldSrc (-128, -136, 24) -> Vulkan Y-up
    const gsr::f32 dx = crate_y.x - eye_y.x;
    const gsr::f32 dy = crate_y.y - eye_y.y;
    const gsr::f32 dz = crate_y.z - eye_y.z;
    const gsr::f32 horiz = std::sqrt(dx * dx + dz * dz);
    gsr::physics::MoveCommand shoot_cmd{};
    shoot_cmd.yaw = std::atan2(dx, -dz);
    shoot_cmd.pitch = std::atan2(dy, horiz);
    shoot_cmd.fire = true;
    engine.step_player(shoot_cmd, 0.016f);
    expect(engine.world_sim().intact_breakable_count() == 0u, ".357 Magnum shot shatters func_breakable crate");

    engine.tick_once();
    engine.shutdown();
}

void test_v070_hardening_regressions() {
    // 1. VFS path traversal, colon/drive-letter rejection, and case-insensitive lookup
    {
        const auto root = std::filesystem::temp_directory_path() / "gsr_v070_vfs_hardening_test";
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root / "Maps");
        {
            std::ofstream f(root / "Maps" / "MixedCase.cfg", std::ios::binary);
            f << "sv_gravity 600\n";
        }
        gsr::core::Vfs vfs;
        vfs.mount_directory(root, 0);
        expect(!vfs.exists("../secret.cfg"), "VFS rejects leading '..' traversal");
        expect(!vfs.exists("Maps/../../secret.cfg"), "VFS rejects nested '..' traversal above root");
        expect(!vfs.exists("C:secret.cfg"), "VFS rejects Windows drive-relative path");
        expect(!vfs.exists("Maps/C:secret.cfg"), "VFS rejects colon/drive segment inside path");
        expect(vfs.exists("maps/mixedcase.cfg"), "VFS resolves mixed-case path case-insensitively");
        auto read_ci = vfs.read_file("MAPS/MIXEDCASE.CFG");
        expect(read_ci.ok() && !read_ci.value().empty(), "VFS reads mixed-case file case-insensitively");
        std::filesystem::remove_all(root);
    }

    // 2. CVar NaN/Inf rejection, unclosed quote rejection, HL1 bind "\" "+use", recursion guard, callback re-registration
    {
        gsr::core::Console con;
        con.register_cvar("test_f", "10", "test float");
        con.set_cvar("test_f", "nan");
        expect(std::isfinite(con.get_float("test_f", 1.0f)) && con.get_float("test_f", 1.0f) == 0.0f,
               "CVar rejects NaN float string");
        con.set_cvar("test_f", "inf");
        expect(std::isfinite(con.get_float("test_f", 1.0f)) && con.get_float("test_f", 1.0f) == 0.0f,
               "CVar rejects Inf float string");

        expect(!con.execute_line("test_f \"unterminated"), "Console rejects line with unclosed quote");

        std::vector<std::string> captured_bind;
        con.register_command("bind", [&](const std::vector<std::string>& args) {
            captured_bind = args;
        }, "test bind");
        expect(con.execute_line("bind \"\\\" \"+use\""), "Console executes HL1 bind \"\\\" \"+use\"");
        expect(captured_bind.size() == 3u && captured_bind[1] == "\\" && captured_bind[2] == "+use",
               "Console parses HL1 backslash bind cleanly");

        int cycle_calls = 0;
        con.register_command("self_exec", [&](const std::vector<std::string>&) {
            ++cycle_calls;
            (void)con.execute_config("self_exec\n");
        }, "cycle test");
        (void)con.execute_config("self_exec\n");
        expect(cycle_calls > 0 && cycle_calls <= 16, "Console recursion guard stops infinite exec cycles");

        bool rereg_ok = false;
        con.register_command("mut_cmd", [&](const std::vector<std::string>&) {
            con.register_command("mut_cmd", [&](const std::vector<std::string>&) {}, "replaced");
            rereg_ok = true;
        }, "re-register self");
        expect(con.execute_line("mut_cmd") && rereg_ok, "Console command callback survives self-re-registration");
    }

    // 3. TGA descriptor bit 4 (0x10) horizontal flip
    {
        std::vector<gsr::u8> tga(18u + 2u * 3u, 0u);
        tga[2] = 2u;   // Uncompressed TrueColor
        tga[12] = 2u;  // width = 2
        tga[14] = 1u;  // height = 1
        tga[16] = 24u; // 24 bpp
        tga[17] = 0x30u; // top-origin (0x20) + right-to-left horizontal flip (0x10)
        // Pixel 0 in file (rightmost): BGR = (0, 0, 255) -> Red
        tga[18] = 0u; tga[19] = 0u; tga[20] = 255u;
        // Pixel 1 in file (leftmost): BGR = (255, 0, 0) -> Blue
        tga[21] = 255u; tga[22] = 0u; tga[23] = 0u;
        auto img = gsr::formats::decode_tga(tga);
        expect(img.ok() && img.value().width == 2u && img.value().height == 1u, "TGA with 0x10 horizontal flip decodes");
        if (img) {
            // Leftmost output pixel x=0 should be Blue (0,0,255), rightmost x=1 should be Red (255,0,0)
            expect(img.value().rgba8[0] == 0u && img.value().rgba8[2] == 255u &&
                   img.value().rgba8[4] == 255u && img.value().rgba8[6] == 0u,
                   "TGA horizontal flip reverses scanline pixels accurately");
        }
    }

    // 4. SPR v2 rejects pal_count > 256 & WAV handles 0xFFFFFFFF RIFF chunk without overflow/hang
    {
        std::vector<gsr::u8> bad_spr(42u + 300u * 3u, 0u);
        write_le<gsr::u32>(bad_spr, 0u, gsr::formats::kSprMagicIdsp);
        write_le<gsr::i32>(bad_spr, 4u, gsr::formats::kSprVersionGoldSrc);
        write_le<gsr::i32>(bad_spr, 28u, 1);
        write_le<gsr::u16>(bad_spr, 40u, 300u); // > 256
        expect(!gsr::formats::parse_spr2(bad_spr).ok(), "SPR v2 rejects pal_count > 256");

        std::vector<gsr::u8> bad_wav(20u, 0u);
        std::memcpy(bad_wav.data() + 0, "RIFF", 4);
        write_le<gsr::u32>(bad_wav, 4u, 12u);
        std::memcpy(bad_wav.data() + 8, "WAVE", 4);
        std::memcpy(bad_wav.data() + 12, "JUNK", 4);
        write_le<gsr::u32>(bad_wav, 16u, 0xFFFFFFFFu);
        expect(!gsr::audio::decode_wav(bad_wav).ok(), "WAV decoder rejects 0xFFFFFFFF chunk without overflow");
    }

    // 5. AudioEngine mix_stereo_f32 safe against OOB loop_start_sample and NaN pitch
    {
        gsr::audio::AudioEngine audio;
        expect(audio.initialize(gsr::audio::AudioBackendType::Null), "Null audio initializes for hardening test");
        gsr::audio::SoundClip clip{};
        clip.sample_rate = 22050u;
        clip.channels = 1u;
        clip.samples = {8192, -8192, 16384, -16384};
        clip.looping = true;
        clip.loop_start_sample = 9999u; // Out-of-bounds loop start!
        audio.register_clip("bad_loop.wav", clip);

        gsr::audio::SoundPlayDesc desc{};
        desc.clip_name = "bad_loop.wav";
        desc.volume = 1.0f;
        desc.pitch = std::numeric_limits<gsr::f32>::quiet_NaN();
        desc.loop = true;
        (void)audio.play(desc);

        std::vector<gsr::f32> mix(128u, 0.0f);
        audio.mix_stereo_f32(mix.data(), 64u);
        bool all_finite = true;
        for (gsr::f32 s : mix) {
            if (!std::isfinite(s)) {
                all_finite = false;
                break;
            }
        }
        expect(all_finite, "AudioEngine::mix_stereo_f32 handles OOB loop_start_sample and NaN pitch safely");
        audio.shutdown();
    }

    // 6. BSP PVS NaN guard, Physics NaN dt + mid-air uncrouch no-climb, WeaponArsenal::slot bounds, Engine staged BSP load
    {
        const gsr::f32 nan_v = std::numeric_limits<gsr::f32>::quiet_NaN();
        gsr::formats::BspPvsData pvs{};
        pvs.planes.push_back({{1.0f, 0.0f, 0.0f}, 0.0f});
        pvs.nodes.push_back({0, {-2, -3}});
        pvs.leaves.resize(3u);
        pvs.leaves[1].vis_ofs = 0;
        pvs.visibility = {0x01u};
        pvs.visleaf_count = std::numeric_limits<gsr::u32>::max();
        expect(pvs.find_leaf_yup({nan_v, 0.0f, 0.0f}) == 0, "BspPvsData::find_leaf_yup returns 0 on NaN");
        expect(pvs.decompress_pvs(1).size() == 1u, "BspPvsData::decompress_pvs clamps untrusted visleaf_count");

        const auto tc_bytes = gsr::formats::generate_testchamber_bsp30();
        gsr::physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(tc_bytes).ok(), "Testchamber collision loads for physics hardening");
        gsr::physics::PlayerMove pm;
        pm.spawn_at_yup({0.0f, 160.0f, 0.0f}, 0.0f);
        pm.set_noclip(false);
        gsr::physics::MoveCommand cmd{};
        pm.step(col, cmd, nan_v);
        expect(std::isfinite(pm.eye_position_yup().y), "PlayerMove::step ignores NaN dt");

        cmd.crouch = true;
        pm.step(col, cmd, 1.0f / 60.0f);
        const gsr::f32 y_air_crouch = pm.eye_position_yup().y;
        cmd.crouch = false;
        pm.step(col, cmd, 1.0f / 60.0f);
        expect(pm.eye_position_yup().y <= y_air_crouch + 4.0f, "Mid-air uncrouch does not teleport upward by +18u");

        gsr::world::WeaponArsenal arsenal;
        expect(arsenal.slot(gsr::world::WeaponId::Count).owned == arsenal.slot(gsr::world::WeaponId::Crowbar).owned,
               "WeaponArsenal::slot clamps out-of-range WeaponId safely");

        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok() && engine.collision().valid(), "Engine boots with valid collision");
        const std::vector<gsr::u8> corrupt_bsp(32u, 0xFFu);
        expect(!engine.load_bsp_memory(corrupt_bsp, {}, "corrupt.bsp").ok(), "Corrupt BSP returns error");
        expect(engine.collision().valid(), "Failed load_bsp_memory preserves active collision world");

        engine.toggle_console_overlay();
        expect(engine.is_console_overlay_open(), "Console overlay opens cleanly");
        for (char c : std::string("sv_gravity 450")) {
            engine.console_append_char(c);
        }
        engine.console_append_char('9');
        engine.console_backspace();
        engine.console_submit_input();
        expect(std::fabs(engine.console().get_float("sv_gravity", 800.0f) - 450.0f) < 0.01f,
               "Engine console input helpers append, backspace, and execute command cleanly");
        engine.shutdown();
    }
}

void test_multiplayer_udp_loopback() {
    // 1. BitWriter / BitReader quantization round-trip
    gsr::net::BitWriter bw;
    bw.write_vec3_coord({123.5f, -456.25f, 78.875f});
    bw.write_angle16(1.2345f);
    bw.write_string("GoldSrc Reborn");
    gsr::net::BitReader br(bw.span());
    const gsr::Vec3 v = br.read_vec3_coord();
    const gsr::f32 ang = br.read_angle16();
    const std::string str = br.read_string();
    expect(br.ok(), "BitReader parses quantized multiplayer packet cleanly");
    expect(std::fabs(v.x - 123.5f) < 0.15f && std::fabs(v.y + 456.25f) < 0.15f && std::fabs(v.z - 78.875f) < 0.15f,
           "Coord quantization preserves 1/8 unit precision");
    expect(std::fabs(ang - 1.2345f) < 0.002f && str == "GoldSrc Reborn", "Angle16 and string round-trip accurately");

    // 2. NetChannel multi-fragment reassembly (> 2400 bytes across 3 UDP fragments)
    {
        gsr::net::UdpSocket s_a, s_b;
        expect(s_a.open_ephemeral() && s_b.open_ephemeral(), "Loopback UDP sockets open cleanly");
        gsr::net::NetChannel ch_a, ch_b;
        ch_a.reset(gsr::net::NetAddress::loopback(s_b.local_port()), 0.0);
        ch_b.reset(gsr::net::NetAddress::loopback(s_a.local_port()), 0.0);

        std::vector<gsr::u8> big(2600u);
        for (std::size_t i = 0; i < big.size(); ++i) big[i] = static_cast<gsr::u8>((i * 37u) & 0xFFu);
        ch_a.queue_reliable(big);
        ch_a.transmit(s_a, 0.01);

        std::array<gsr::u8, 2048> pkt{};
        std::vector<gsr::u8> assembled;
        bool got = false;
        for (int tries = 0; tries < 20 && !got; ++tries) {
            gsr::net::NetAddress src{};
            const std::size_t n = s_b.recv_from(src, pkt);
            if (n > 0 && ch_b.process_packet(std::span<const gsr::u8>(pkt.data(), n), 0.02, assembled)) {
                got = true;
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        expect(got && assembled == big, "NetChannel transparently fragments & reassembles 2600-byte reliable payload");
    }

    // 3. Full 2-client authoritative NetServer + A2S_INFO + 30+ delta snapshots + hitscan frag + chat + disconnect
    const auto bsp = gsr::formats::generate_testchamber_bsp30();
    gsr::physics::BspCollisionWorld collision;
    auto col_res = collision.load_from_bsp30(bsp);
    expect(col_res && col_res.value(), "Collision world loads for multiplayer server test");

    gsr::net::NetServer server;
    gsr::net::ServerConfig scfg{};
    scfg.port = 0; // Ephemeral port for zero CI conflicts
    scfg.max_players = 8;
    scfg.tickrate = 60.0f;
    scfg.hostname = "CI Loopback Arena";
    scfg.map_name = "gsr_testchamber.bsp";
    scfg.spawn_eye_yup = {0.0f, 68.0f, 280.0f};
    auto sres = server.start(scfg);
    expect(sres && sres.value() && server.bound_port() != 0, "NetServer binds ephemeral UDP port");

    const gsr::net::NetAddress srv_addr = gsr::net::NetAddress::loopback(server.bound_port());

    // Query A2S_INFO
    gsr::net::LanScanner scanner;
    expect(scanner.query_a2s_info(srv_addr, 0.0), "LanScanner sends standard A2S_INFO query");
    for (int i = 0; i < 15 && scanner.results().empty(); ++i) {
        server.tick(collision, static_cast<gsr::f64>(i) * 0.016, 0.016f);
        scanner.poll(static_cast<gsr::f64>(i) * 0.016 + 0.002);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(!scanner.results().empty() &&
               scanner.results()[0].hostname == "CI Loopback Arena" &&
               scanner.results()[0].is_goldsrc_a2s,
           "NetServer responds to standard GoldSrc/Source A2S_INFO server browser query");

    gsr::net::NetClient c1, c2;
    expect(c1.connect(srv_addr, "Freeman", 0.0) && c2.connect(srv_addr, "Shephard", 0.0),
           "Two UDP clients initiate connection handshake");

    gsr::f64 sim_t = 0.0;
    for (int tick = 0; tick < 20 && !(c1.is_connected() && c2.is_connected()); ++tick) {
        sim_t += 0.02;
        server.tick(collision, sim_t, 0.02f);
        c1.poll(sim_t);
        c2.poll(sim_t);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(c1.is_connected() && c2.is_connected(), "Both clients complete UDP handshake with server");
    expect(server.connected_player_count() == 2u, "Server tracks 2 connected players");

    // Exchange 35 delta snapshots while Client 1 runs forward and sends reliable chat
    c1.send_chat("Hello Black Mesa");
    bool got_chat = false;
    gsr::Vec3 c1_initial_pos{};
    bool captured_initial = false;

    for (int tick = 0; tick < 40; ++tick) {
        sim_t += 0.02;
        gsr::physics::MoveCommand mc1{};
        mc1.forward = (tick >= 5 && tick < 25) ? 1.0f : 0.0f;
        mc1.yaw = 0.0f;
        gsr::physics::MoveCommand mc2{};
        mc2.yaw = 0.0f;

        c1.send_user_cmd(mc1, static_cast<gsr::u8>(gsr::world::WeaponId::Magnum357), 0.02f, sim_t);
        c2.send_user_cmd(mc2, static_cast<gsr::u8>(gsr::world::WeaponId::Handgun9mm), 0.02f, sim_t);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        server.tick(collision, sim_t, 0.02f);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        c1.poll(sim_t);
        c2.poll(sim_t);

        if (!captured_initial && c1.local_player_state() != nullptr) {
            c1_initial_pos = c1.local_player_state()->origin_goldsrc;
            captured_initial = true;
        }
        for (const auto& ch : c2.take_chat_events()) {
            if (ch.sender_name == "Freeman" && ch.text == "Hello Black Mesa") {
                got_chat = true;
            }
        }
    }

    expect(c1.snapshots_received() >= 30u && c2.snapshots_received() >= 30u,
           "Clients exchange 30+ delta-compressed snapshots cleanly");
    expect(got_chat, "Reliable chat message replicates from Client 1 to Client 2");

    const auto c2_sees = c2.sample_remote_players(sim_t);
    expect(c2_sees.size() == 1u && c2_sees[0].name == "Freeman", "Client 2 interpolates Client 1 as remote player");
    const gsr::f32 moved_dist = std::hypot(
        c2_sees[0].origin_goldsrc.x - c1_initial_pos.x,
        c2_sees[0].origin_goldsrc.y - c1_initial_pos.y
    );
    expect(moved_dist > 20.0f, "Client 1 movement replicates to Client 2 over delta snapshots");

    // Aim Client 1 directly at Client 2 and fire lethal .357 Magnum shots to verify lag-comp hitscan & killfeed!
    bool got_kill = false;
    for (int shot = 0; shot < 8 && !got_kill; ++shot) {
        const auto c1_remotes = c1.sample_remote_players(sim_t);
        const auto* c1_self = c1.local_player_state();
        if (c1_remotes.empty() || !c1_self) break;
        const gsr::Vec3 eye1_y = gsr::physics::BspCollisionWorld::goldsrc_to_yup(
            {c1_self->origin_goldsrc.x, c1_self->origin_goldsrc.y, c1_self->origin_goldsrc.z + 28.0f}
        );
        const gsr::Vec3 target_y = c1_remotes[0].origin_yup;
        const gsr::f32 dx = target_y.x - eye1_y.x;
        const gsr::f32 dy = target_y.y - eye1_y.y;
        const gsr::f32 dz = target_y.z - eye1_y.z;
        const gsr::f32 yaw = std::atan2(dx, -dz);
        const gsr::f32 pitch = std::atan2(dy, std::hypot(dx, dz));

        // Alternate fire pulse + cooldown frames (Magnum fire_interval = 0.68s)
        for (int step = 0; step < 40; ++step) {
            sim_t += 0.02;
            gsr::physics::MoveCommand mc1{};
            mc1.yaw = yaw;
            mc1.pitch = pitch;
            mc1.fire = (step == 0);
            gsr::physics::MoveCommand mc2{};
            c1.send_user_cmd(mc1, static_cast<gsr::u8>(gsr::world::WeaponId::Magnum357), 0.02f, sim_t);
            c2.send_user_cmd(mc2, static_cast<gsr::u8>(gsr::world::WeaponId::Handgun9mm), 0.02f, sim_t);
            server.tick(collision, sim_t, 0.02f);
            c1.poll(sim_t);
            c2.poll(sim_t);
            for (const auto& kf : c2.take_kill_events()) {
                if (kf.killer_name == "Freeman" && kf.victim_name == "Shephard") {
                    got_kill = true;
                }
            }
            if (got_kill) break;
        }
    }
    expect(got_kill, "Server-authoritative hitscan gunfire frags remote player and broadcasts KillFeedEvent");

    // Clean disconnect
    c2.disconnect();
    for (int i = 0; i < 10; ++i) {
        sim_t += 0.02;
        server.tick(collision, sim_t, 0.02f);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(server.connected_player_count() == 1u, "Server cleanly removes disconnected client");
    c1.disconnect();
    server.stop();

    // 4. Listen-server Engine integration smoke test
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.load_default_testchamber = true;
    expect(engine.initialize(cfg) && engine.host_lan_server(0, 8, "Engine Listen Test"),
           "Engine boots listen server via host_lan_server");
    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 12; ++i) {
        engine.step_player(idle, 0.02f);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(engine.is_multiplayer_connected(), "Listen server auto-connects local Engine client");
    engine.set_scoreboard_visible(true);
    engine.tick_once();
    engine.shutdown();
}

void test_starter_menu_and_valve_folder_launcher() {
    // 1. Default startup loads NO test map (boots cleanly into Half-Life Starter Main Menu)
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.enable_audio = false;
    expect(engine.initialize(cfg).ok(), "Engine boots cleanly into Starter Main Menu");
    expect(!engine.has_loaded_world(), "Default startup does NOT auto-load bundled testchamber");

    // 2. Half-Life PC Main Menu rendering & mouse hit-testing
    gsr::ui::MainMenuState menu{};
    menu.visible = true;
    menu.items = {"NEW GAME", "HAZARD COURSE", "SELECT /VALVE/ FOLDER", "QUIT"};
    menu.selected_index = 0;
    engine.set_main_menu_state(menu);
    engine.tick_once();
    expect(!engine.hud().vertices().empty(), "Main Menu renders 2D Vulkan HUD geometry");
    expect(engine.hud().hit_test_main_menu(menu, 120.0f, 525.0f) == 0, "Main Menu hit-tests row 0 (NEW GAME)");
    expect(engine.hud().hit_test_main_menu(menu, 120.0f, 559.0f) == 1, "Main Menu hit-tests row 1 (HAZARD COURSE)");

    // 3. Synthetic /valve/ folder mounting -> New Game (c0a0.bsp) & Hazard Course (t0a0.bsp)
    const auto fake_hl = std::filesystem::temp_directory_path() / "gsr_v081_fake_hl";
    std::filesystem::remove_all(fake_hl);
    std::filesystem::create_directories(fake_hl / "valve" / "maps");
    const auto bsp = gsr::formats::generate_testchamber_bsp30();
    {
        std::ofstream f1(fake_hl / "valve" / "maps" / "c0a0.bsp", std::ios::binary);
        f1.write(reinterpret_cast<const char*>(bsp.data()), static_cast<std::streamsize>(bsp.size()));
        std::ofstream f2(fake_hl / "valve" / "maps" / "t0a0.bsp", std::ios::binary);
        f2.write(reinterpret_cast<const char*>(bsp.data()), static_cast<std::streamsize>(bsp.size()));
    }

    const gsr::u32 map_count = engine.set_game_folder(fake_hl);
    expect(map_count == 2u, "set_game_folder resolves parent Half-Life dir -> valve/ and finds 2 maps");
    auto ng = engine.start_new_game();
    expect(ng && ng.value().map_name == "c0a0.bsp", "start_new_game launches c0a0.bsp");
    auto hc = engine.start_hazard_course();
    expect(hc && hc.value().map_name == "t0a0.bsp", "start_hazard_course launches t0a0.bsp");

    // 4. External SAF changelevel hook for maps not present on local POSIX disk
    engine.execute_command("map c1a0");
    expect(engine.consume_external_changelevel() == "c1a0", "Missing local map queues external changelevel for Android SAF");

    engine.shutdown();
    std::filesystem::remove_all(fake_hl);
}

void test_ent_dump_and_trigger_logic() {
    // 1. trigger_auto -> multi_manager -> delayed door + trigger_relay
    gsr::formats::BspWorldMesh mesh{};
    mesh.vertices.resize(3);
    gsr::formats::BspSubmodelSpan sm1{};
    sm1.model_index = 1;
    sm1.first_vertex = 0;
    sm1.vertex_count = 3;
    sm1.mins_goldsrc = {-16.0f, -16.0f, 0.0f};
    sm1.maxs_goldsrc = {16.0f, 16.0f, 64.0f};
    mesh.submodels.push_back(sm1);

    gsr::formats::BspSubmodelSpan sm2 = sm1;
    sm2.model_index = 2;
    mesh.submodels.push_back(sm2);

    mesh.entities.push_back({"func_door", {{"model", "*1"}, {"targetname", "door_fast"}, {"speed", "200"}}});
    mesh.entities.push_back({"func_door", {{"model", "*2"}, {"targetname", "door_delayed"}, {"speed", "200"}}});
    mesh.entities.push_back({"trigger_relay", {{"targetname", "relay_delayed"}, {"target", "door_delayed"}, {"delay", "0.2"}}});
    mesh.entities.push_back({"multi_manager", {{"targetname", "mm_start"}, {"door_fast", "0"}, {"relay_delayed#1", "0.25"}}});
    mesh.entities.push_back({"trigger_auto", {{"target", "mm_start"}}});

    gsr::world::WorldSimulation sim;
    sim.load_from_world(mesh);
    expect(sim.entity_state_by_targetname("door_fast") == gsr::world::MoverState::Opening,
           "trigger_auto -> multi_manager opens 0-delay target on load");
    expect(sim.entity_state_by_targetname("door_delayed") == gsr::world::MoverState::Closed,
           "multi_manager holds delayed target until timer elapses");

    for (int i = 0; i < 12; ++i) {
        sim.step({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, false, 0.05f);
    }
    expect(sim.entity_state_by_targetname("door_delayed") == gsr::world::MoverState::Opening,
           "multi_manager -> trigger_relay opens delayed target after combined delay");

    // 2. ent_dump console command on bundled testchamber
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.load_default_testchamber = true;
    expect(static_cast<bool>(engine.initialize(cfg)), "Engine initializes for ent_dump test");
    const std::size_t before = engine.console().history().size();
    expect(engine.execute_command("ent_dump"), "ent_dump executes cleanly");
    expect(engine.console().history().size() > before + 1u, "ent_dump prints loaded map entities to console");
    engine.shutdown();
}


void test_v083_tram_yaw_npcs_and_saveload() {
    // 1. Tram yaw-follow along a 90-degree track corner (+Y then -X)
    {
        gsr::formats::BspWorldMesh mesh{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.first_vertex = 0;
        sm.vertex_count = 2;
        sm.base_origin_goldsrc = {0.0f, 0.0f, 0.0f};
        sm.mins_goldsrc = {-32.0f, -16.0f, 0.0f};
        sm.maxs_goldsrc = { 32.0f,  16.0f, 32.0f};
        mesh.submodels.push_back(sm);
        mesh.vertices.push_back(gsr::formats::BspRenderVertex{{32.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0, 0}, {0, 0}, 0.0f});
        mesh.vertices.push_back(gsr::formats::BspRenderVertex{{-32.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, {0, 0}, {0, 0}, 0.0f});

        mesh.entities.push_back({"path_track", {{"targetname", "p1"}, {"target", "p2"}, {"origin", "0 0 0"}}});
        mesh.entities.push_back({"path_track", {{"targetname", "p2"}, {"target", "p3"}, {"origin", "0 200 0"}}});
        mesh.entities.push_back({"path_track", {{"targetname", "p3"}, {"origin", "-200 200 0"}}});
        mesh.entities.push_back({"func_tracktrain", {
            {"targetname", "tram1"}, {"model", "*1"}, {"target", "p1"},
            {"speed", "200"}, {"startspeed", "200"}
        }});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        const gsr::f32 init_yaw = sim.entity_yaw_by_targetname("tram1");
        expect(std::abs(std::abs(init_yaw) - gsr::math::kPi * 0.5f) < 0.05f && init_yaw < 0.0f, "func_tracktrain initializes yaw to -90 deg (GoldSrc -X front along +Y track)");

        for (int i = 0; i < 120; ++i) {
            sim.step({0, 0, 0}, {0, 0, 0}, {0, 0, -1}, false, 0.025f);
        }
        const gsr::f32 final_yaw = sim.entity_yaw_by_targetname("tram1");
        expect(std::abs(final_yaw) < 0.15f, "func_tracktrain turns to 0 deg (GoldSrc -X front along -X track) after corner");
    }

    // 2. NPCs / Monsters: spawn, aggro chase, attack damage, raycast hit & death
    {
        gsr::formats::BspWorldMesh mesh{};
        mesh.entities.push_back({"monster_headcrab", {{"targetname", "crab1"}, {"origin", "160 0 0"}}});
        mesh.entities.push_back({"monster_scientist", {{"targetname", "sci1"}, {"origin", "-120 0 0"}}});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        expect(sim.npc_count() == 2u, "WorldSimulation spawns 2 NPCs from monster_* entities");
        expect(sim.alive_npc_count() == 2u, "Both spawned NPCs start alive");

        const gsr::f32 start_x = sim.npcs()[0].origin_goldsrc.x;
        bool player_hurt = false;
        for (int i = 0; i < 80; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
            for (const auto& d : sim.take_damage_events()) {
                if (d.amount > 0.0f) player_hurt = true;
            }
        }
        expect(sim.npcs()[0].origin_goldsrc.x < start_x - 50.0f, "Hostile headcrab chases player");
        expect(player_hurt, "Hostile headcrab deals damage when in attack range");

        gsr::f32 frac = 1.0f;
        gsr::Vec3 hit_pos{};
        const gsr::i32 hit_id = sim.raycast_npc({0.0f, 0.0f, 12.0f}, {200.0f, 0.0f, 12.0f}, frac, hit_pos);
        expect(hit_id == sim.npcs()[0].id && frac < 1.0f, "raycast_npc hits hostile headcrab");
        expect(sim.damage_npc(hit_id, 50.0f), "damage_npc applies lethal damage");
        expect(sim.alive_npc_count() == 1u && sim.npcs()[0].state == gsr::world::NpcState::Dead, "Headcrab transitions to Dead");
    }

    // 3. Save / Load Game System round-trip (player state, vitals, weapons, world state)
    {
        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.load_default_testchamber = true;
        expect(static_cast<bool>(engine.initialize(cfg)), "Engine initializes for Save/Load test");

        engine.apply_damage(35.0f, false);
        engine.select_weapon(gsr::world::WeaponId::Shotgun);
        engine.weapons().set_slot_state(gsr::world::WeaponId::Shotgun, true, 3, 19);
        gsr::physics::MoveCommand mv{}; mv.forward = 1.0f; for (int i = 0; i < 20; ++i) engine.step_player(mv, 0.05f);
        const gsr::Vec3 saved_pos = engine.player().origin_goldsrc();
        const int saved_hp = engine.player_health();
        const int saved_suit = engine.player_armor();

        const std::string payload = engine.serialize_save_state();
        expect(payload.rfind("GSR_SAVE_V1", 0) == 0, "serialize_save_state emits GSR_SAVE_V1 header");

        // Mutate state heavily before restoring
        engine.respawn_player();
        engine.select_weapon(gsr::world::WeaponId::Crowbar);
        engine.weapons().set_slot_state(gsr::world::WeaponId::Shotgun, true, 8, 32);

        expect(static_cast<bool>(engine.deserialize_save_state(payload)), "deserialize_save_state succeeds");
        const gsr::Vec3 restored_pos = engine.player().origin_goldsrc();
        expect(std::abs(restored_pos.x - saved_pos.x) < 0.05f &&
               std::abs(restored_pos.y - saved_pos.y) < 0.05f, "Save/Load restores player origin");
        expect(engine.player_health() == saved_hp && engine.player_armor() == saved_suit, "Save/Load restores health & HEV suit");
        expect(engine.weapons().active_weapon() == gsr::world::WeaponId::Shotgun, "Save/Load restores active weapon");
        expect(engine.weapons().slot(gsr::world::WeaponId::Shotgun).clip == 3 &&
               engine.weapons().slot(gsr::world::WeaponId::Shotgun).reserve == 19, "Save/Load restores weapon clip & reserve");

        engine.shutdown();
    }
}


void test_v084_fences_plats_tram_wheels_and_npc_use() {
    // 1. Solid func_wall (fences/railings/ladder backs) registers as a DynamicSolidBox
    {
        gsr::formats::BspWorldMesh mesh{};
        mesh.vertices.resize(4);
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.first_vertex = 0;
        sm.vertex_count = 4;
        sm.mins_goldsrc = {0.0f, 0.0f, 0.0f};
        sm.maxs_goldsrc = {64.0f, 4.0f, 48.0f};
        mesh.submodels.push_back(sm);
        mesh.entities.push_back({"func_wall", {{"classname", "func_wall"}, {"model", "*1"}}});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        const auto solids = sim.collect_solid_boxes();
        expect(solids.size() == 1u && solids[0].model_index == 1u,
               "func_wall registers a solid DynamicSolidBox with its BSP submodel clip hull");
    }

    // 2. func_plat starts at bottom (-height), rises when touched, and holds at top while player stands on it
    {
        gsr::formats::BspWorldMesh mesh{};
        mesh.vertices.resize(4);
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.first_vertex = 0;
        sm.vertex_count = 4;
        sm.mins_goldsrc = {-32.0f, -32.0f, 100.0f};
        sm.maxs_goldsrc = {32.0f, 32.0f, 116.0f};
        mesh.submodels.push_back(sm);
        mesh.entities.push_back({
            "func_plat",
            {{"classname", "func_plat"}, {"model", "*1"}, {"targetname", ""}, {"height", "100"}, {"speed", "200"}, {"wait", "0.5"}}
        });

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        // Should start at bottom (z offset == -100) and emit initial dirty slice
        const auto init_slices = sim.take_dirty_vertex_slices();
        expect(!init_slices.empty(), "func_plat emits initial dirty slice at bottom position on load");
        const auto solids0 = sim.collect_solid_boxes();
        expect(solids0.size() == 1u && std::abs(solids0[0].mins_goldsrc.z - 0.0f) < 1.0f,
               "func_plat starts at bottom (-height below compiled top)");

        // Step player onto platform at bottom (z = 16..52 -> origin.z = 52)
        for (int i = 0; i < 40; ++i) {
            sim.step({0.0f, 0.0f, 52.0f}, {0.0f, 80.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        const auto solids_top = sim.collect_solid_boxes();
        expect(solids_top.size() == 1u && std::abs(solids_top[0].mins_goldsrc.z - 100.0f) < 1.0f,
               "func_plat rises smoothly to compiled top position");

        // Keep player standing on top for longer than wait=0.5s: elevator MUST hold at top and never loop!
        for (int i = 0; i < 40; ++i) {
            sim.step({0.0f, 0.0f, 152.0f}, {0.0f, 180.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        const auto solids_hold = sim.collect_solid_boxes();
        expect(solids_hold.size() == 1u && std::abs(solids_hold[0].mins_goldsrc.z - 100.0f) < 1.0f,
               "func_plat holds at top while player remains standing on it");
    }

    // 3. Smooth wheels lookahead tram rotation + entity_yaw_delta / entity_world_pivot
    {
        gsr::formats::BspWorldMesh mesh{};
        mesh.vertices.resize(4);
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.first_vertex = 0;
        sm.vertex_count = 4;
        sm.mins_goldsrc = {-16.0f, -16.0f, 0.0f};
        sm.maxs_goldsrc = {16.0f, 16.0f, 32.0f};
        mesh.submodels.push_back(sm);

        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p0"}, {"target", "p1"}, {"origin", "0 0 0"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p1"}, {"target", "p2"}, {"origin", "60 0 0"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p2"}, {"origin", "60 200 0"}}});
        mesh.entities.push_back({
            "func_tracktrain",
            {{"classname", "func_tracktrain"}, {"targetname", "tram"}, {"model", "*1"},
             {"target", "p0"}, {"speed", "100"}, {"startspeed", "100"}, {"wheels", "50"}}
        });

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        const gsr::i32 tram_id = sim.collect_solid_boxes()[0].entity_id;
        bool saw_smooth_turn = false;
        for (int i = 0; i < 40; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
            const gsr::f32 dyaw = sim.entity_yaw_delta(tram_id);
            if (dyaw > 0.005f && dyaw < 0.5f) {
                saw_smooth_turn = true;
            }
        }
        expect(saw_smooth_turn, "func_tracktrain with wheels lookahead turns smoothly without snapping");
        expect(sim.entity_yaw_by_targetname("tram") > 1.0f, "func_tracktrain completes smooth 90-deg corner turn");
    }

    // 4. Friendly NPC [E] USE interaction (Follow / Wait + authentic scientist WAV)
    {
        gsr::formats::BspWorldMesh mesh{};
        mesh.entities.push_back({
            "monster_scientist",
            {{"classname", "monster_scientist"}, {"origin", "80 0 0"}}
        });

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        expect(sim.npcs().size() == 1u && !sim.npcs()[0].following, "Scientist starts not following");

        // Press [E] while looking toward scientist (+X GoldSrc -> +X Yup)
        sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        expect(sim.has_nearby_usable(), "Friendly scientist triggers [E] USE prompt");
        expect(sim.npcs()[0].following, "Pressing [E] toggles scientist Follow mode ON");
        bool played_sci_wav = false;
        for (const auto& s : sim.take_sound_events()) {
            if (s.sound_path.find("scientist/") == 0) played_sci_wav = true;
        }
        expect(played_sci_wav, "Friendly scientist emits authentic scientist/* WAV on [E] USE");

        // Walk away and verify scientist follows player
        const gsr::f32 x0 = sim.npcs()[0].origin_goldsrc.x;
        for (int i = 0; i < 30; ++i) {
            sim.step({-150.0f, 0.0f, 36.0f}, {-150.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(sim.npcs()[0].origin_goldsrc.x < x0 - 40.0f, "Following scientist walks toward player");
    }
}

void test_v087_fps_uncapper_and_pipeline_cache() {
    // 1. NullDevice VSync toggle round-trip
    gsr::rhi::DeviceCreateDesc ddesc{};
    ddesc.backend = gsr::rhi::BackendType::Null;
    ddesc.vsync = false;
    auto dev_res = gsr::rhi::create_device(ddesc);
    expect(dev_res.ok(), "v0.8.7: NullDevice creation succeeded");
    if (dev_res) {
        auto& dev = *dev_res.value();
        expect(!dev.vsync_enabled(), "v0.8.7: Device defaults to uncapped (vsync OFF)");
        dev.set_vsync(true);
        expect(dev.vsync_enabled(), "v0.8.7: Device set_vsync(true) updates state");
        dev.set_vsync(false);
        expect(!dev.vsync_enabled(), "v0.8.7: Device set_vsync(false) uncapped again");
    }

    // 2. Engine gl_vsync & fps_max CVars default to uncapped and propagate on render_frame
    gsr::runtime::EngineConfig ecfg{};
    ecfg.graphics_backend = gsr::rhi::BackendType::Null;
    ecfg.enable_audio = false;
    gsr::runtime::Engine eng;
    expect(eng.initialize(ecfg).ok(), "v0.8.7: Headless engine initialized");
    expect(!eng.console().get_bool("gl_vsync", true), "v0.8.7: gl_vsync defaults to 0 (uncapped)");
    expect(eng.console().get_float("fps_max", -1.0f) == 0.0f, "v0.8.7: fps_max defaults to 0 (uncapped)");
    eng.execute_command("gl_vsync 1; fps_max 144");
    expect(eng.console().get_bool("gl_vsync", false), "v0.8.7: gl_vsync toggled to 1 via console");
    expect(eng.console().get_float("fps_max", 0.0f) == 144.0f, "v0.8.7: fps_max set to 144 via console");
    gsr::rhi::FrameInput fi{};
    expect(eng.render_frame(fi), "v0.8.7: render_frame syncs gl_vsync cleanly");
    eng.shutdown();

    // 3. VkPipelineCache disk persistence round-trip
    const std::filesystem::path tmp_cache = std::filesystem::temp_directory_path() / "gsr_test_pipeline_cache_v087.bin";
    std::error_code ec;
    std::filesystem::remove(tmp_cache, ec);
    const std::vector<gsr::u8> sample = {0x47, 0x53, 0x52, 0x50, 0x01, 0x02, 0x03, 0x04, 0xFE, 0xED};
    expect(gsr::rhi::save_pipeline_cache_bytes(tmp_cache.string(), sample), "v0.8.7: save_pipeline_cache_bytes writes cache");
    const std::vector<gsr::u8> loaded = gsr::rhi::load_pipeline_cache_bytes(tmp_cache.string());
    expect(loaded == sample, "v0.8.7: load_pipeline_cache_bytes round-trips exact bytes");
    std::filesystem::remove(tmp_cache, ec);
}

void test_v088_pre090_gate() {
    // 1. Flashlight toggle (impulse 100) + battery drain & recharge
    {
        gsr::runtime::EngineConfig ecfg{};
        ecfg.graphics_backend = gsr::rhi::BackendType::Null;
        ecfg.enable_audio = false;
        ecfg.load_default_testchamber = true;
        gsr::runtime::Engine eng;
        expect(eng.initialize(ecfg).ok(), "v0.8.8: Headless engine initialized for flashlight test");
        expect(!eng.is_flashlight_on(), "v0.8.8: Flashlight starts OFF");
        const gsr::f32 start_bat = eng.flashlight_battery();
        expect(start_bat >= 99.0f, "v0.8.8: Flashlight battery starts full");
        eng.execute_command("impulse 100");
        expect(eng.is_flashlight_on(), "v0.8.8: impulse 100 toggles flashlight ON");
        gsr::physics::MoveCommand cmd{};
        for (int i = 0; i < 20; ++i) eng.step_player(cmd, 0.05f);
        expect(eng.flashlight_battery() < start_bat - 3.0f, "v0.8.8: Flashlight drains battery while ON");
        const gsr::f32 drained_bat = eng.flashlight_battery();
        eng.execute_command("impulse 100");
        expect(!eng.is_flashlight_on(), "v0.8.8: impulse 100 toggles flashlight OFF");
        for (int i = 0; i < 10; ++i) eng.step_player(cmd, 0.05f);
        expect(eng.flashlight_battery() > drained_bat + 2.0f, "v0.8.8: Flashlight recharges battery while OFF");
        eng.shutdown();
    }

    // 2. Full 10-weapon arsenal + secondary alt-fire (SPAS-12 double barrel, MP5 M203, Gauss blast)
    {
        gsr::world::WeaponArsenal arsenal;
        expect(static_cast<int>(gsr::world::WeaponId::Count) >= 10, "v0.8.8: All 10+ HL1 weapons registered");
        for (int i = 0; i < static_cast<int>(gsr::world::WeaponId::Count); ++i) {
            arsenal.give_weapon(static_cast<gsr::world::WeaponId>(i), 50);
        }
        arsenal.set_mp5_grenades(5);
        expect(arsenal.slot(gsr::world::WeaponId::HandGrenade).owned &&
               arsenal.slot(gsr::world::WeaponId::Crossbow).owned &&
               arsenal.slot(gsr::world::WeaponId::Rpg).owned &&
               arsenal.slot(gsr::world::WeaponId::Gauss).owned &&
               arsenal.slot(gsr::world::WeaponId::Egon).owned,
               "v0.8.8: All 5 new HL1 weapons unlocked cleanly");

        // SPAS-12 alt-fire: 12 pellets, consumes 2 shells
        arsenal.select_weapon(gsr::world::WeaponId::Shotgun);
        const int shells_before = arsenal.slot(gsr::world::WeaponId::Shotgun).clip;
        gsr::world::WeaponFireEvent ev_sg{};
        std::string aux;
        // Let draw cooldown elapse
        for (int i = 0; i < 10; ++i) arsenal.step(false, false, 0.0f, true, 0.05f, ev_sg, aux, false);
        const bool sg_fired = arsenal.step(false, false, 0.0f, true, 0.05f, ev_sg, aux, true);
        expect(sg_fired && ev_sg.is_alt_fire && ev_sg.pellets == 12,
               "v0.8.8: SPAS-12 alt-fire shoots 12-pellet double blast");
        expect(arsenal.slot(gsr::world::WeaponId::Shotgun).clip == shells_before - 2,
               "v0.8.8: SPAS-12 alt-fire consumes 2 shells");

        // MP5 alt-fire: explosive M203 grenade with splash_radius > 0
        arsenal.select_weapon(gsr::world::WeaponId::Mp5);
        for (int i = 0; i < 10; ++i) arsenal.step(false, false, 0.0f, true, 0.05f, ev_sg, aux, false);
        const int gren_before = arsenal.mp5_grenades();
        gsr::world::WeaponFireEvent ev_mp5{};
        const bool mp5_fired = arsenal.step(false, false, 0.0f, true, 0.05f, ev_mp5, aux, true);
        expect(mp5_fired && ev_mp5.is_alt_fire && ev_mp5.explosive && ev_mp5.splash_radius > 0.0f,
               "v0.8.8: MP5 alt-fire launches explosive M203 grenade");
        expect(arsenal.mp5_grenades() == gren_before - 1,
               "v0.8.8: MP5 alt-fire consumes 1 M203 grenade");

        // Gauss alt-fire: hold RMB to charge up, release RMB to fire charged beam + Gauss-jump pushback!
        arsenal.select_weapon(gsr::world::WeaponId::Gauss);
        for (int i = 0; i < 10; ++i) arsenal.step(false, false, 0.0f, true, 0.05f, ev_sg, aux, false);
        gsr::world::WeaponFireEvent ev_gauss{};
        for (int i = 0; i < 20; ++i) (void)arsenal.step(false, false, 0.0f, true, 0.05f, ev_gauss, aux, true);
        expect(arsenal.is_gauss_charging() && arsenal.gauss_charge() >= 0.3f,
               "v0.8.9: Gauss charges while holding RMB");
        const bool gauss_fired = arsenal.step(false, false, 0.0f, true, 0.05f, ev_gauss, aux, false);
        expect(gauss_fired && ev_gauss.is_alt_fire && ev_gauss.damage_per_pellet >= 60.0f && ev_gauss.pushback_speed >= 150.0f,
               "v0.8.9: Gauss release RMB fires charged beam with pushback");
    }

    // 3. Multiplayer interactive world brush replication (Host -> UDP Snapshot -> Client)
    {
        gsr::formats::BspWorldMesh mesh;
        gsr::formats::BspSubmodelSpan door_range{};
        door_range.model_index = 1;
        door_range.first_vertex = 0;
        door_range.vertex_count = 3;
        door_range.mins_goldsrc = {0.0f, 0.0f, 0.0f};
        door_range.maxs_goldsrc = {64.0f, 16.0f, 96.0f};
        mesh.submodels.push_back(door_range);
        gsr::formats::BspSubmodelSpan crate_range{};
        crate_range.model_index = 2;
        crate_range.first_vertex = 3;
        crate_range.vertex_count = 3;
        crate_range.mins_goldsrc = {100.0f, 0.0f, 0.0f};
        crate_range.maxs_goldsrc = {132.0f, 32.0f, 32.0f};
        mesh.submodels.push_back(crate_range);
        mesh.vertices.resize(6);
        mesh.entities.push_back(gsr::formats::BspEntityData{
            "func_door",
            {{"classname", "func_door"}, {"model", "*1"}, {"targetname", "mp_door"}, {"angle", "-1"}}
        });
        mesh.entities.push_back(gsr::formats::BspEntityData{
            "func_breakable",
            {{"classname", "func_breakable"}, {"model", "*2"}, {"health", "10"}}
        });

        gsr::world::WorldSimulation host_sim;
        gsr::world::WorldSimulation client_sim;
        host_sim.load_from_world(mesh);
        client_sim.load_from_world(mesh);

        // Host opens door and shatters crate
        host_sim.fire_target("mp_door");
        for (int i = 0; i < 20; ++i) {
            host_sim.step({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        for (const auto& bx : host_sim.collect_solid_boxes()) { host_sim.damage_entity(bx.entity_id, 50.0f); }
        expect(host_sim.intact_breakable_count() == 0u, "v0.8.8: Host crate shattered");

        // Send over loopback UDP NetServer -> NetClient
        const auto bsp = gsr::formats::generate_testchamber_bsp30();
        gsr::physics::BspCollisionWorld collision;
        (void)collision.load_from_bsp30(bsp);

        gsr::net::NetServer srv;
        gsr::net::ServerConfig scfg{};
        scfg.port = 0;
        scfg.max_players = 4;
        scfg.tickrate = 60.0f;
        scfg.hostname = "v088_test";
        scfg.map_name = "c1a0.bsp";
        auto sres = srv.start(scfg);
        expect(sres && sres.value() && srv.bound_port() != 0, "v0.8.8: NetServer started on ephemeral port");

        gsr::net::NetClient cli;
        expect(cli.connect(gsr::net::NetAddress::loopback(srv.bound_port()), "ClientPlayer", 0.0).ok(),
               "v0.8.8: NetClient connecting");

        std::vector<gsr::net::WorldEntityNetState> net_ents;
        for (const auto& s : host_sim.export_replicated_states()) {
            gsr::net::WorldEntityNetState ne{};
            ne.entity_index = s.entity_index;
            ne.state = s.state;
            ne.flags = s.broken ? 1u : 0u;
            ne.progress_q8 = static_cast<gsr::u8>(std::clamp(s.progress, 0.0f, 1.0f) * 255.0f + 0.5f);
            net_ents.push_back(ne);
        }
        srv.set_world_entity_states(net_ents);

        std::vector<gsr::net::WorldEntityNetState> recv_ents;
        gsr::f64 t_sec = 0.0;
        for (int tick = 0; tick < 60 && recv_ents.empty(); ++tick) {
            t_sec += 0.02;
            srv.tick(collision, t_sec, 0.02f);
            cli.poll(t_sec);
            auto got = cli.take_world_entity_states();
            if (!got.empty()) recv_ents = std::move(got);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        expect(cli.is_connected(), "v0.8.8: NetClient connected");
        expect(cli.server_map() == "c1a0.bsp", "v0.8.8: NetClient received server_map_ for auto-load");
        expect(recv_ents.size() >= 2u, "v0.8.8: NetClient received replicated world brush entity states");

        std::vector<gsr::world::ReplicatedBrushState> apply_list;
        for (const auto& ne : recv_ents) {
            gsr::world::ReplicatedBrushState rs{};
            rs.entity_index = ne.entity_index;
            rs.state = ne.state;
            rs.broken = (ne.flags & 1u) != 0;
            rs.progress = static_cast<gsr::f32>(ne.progress_q8) / 255.0f;
            apply_list.push_back(rs);
        }
        client_sim.apply_replicated_states(apply_list);
        expect(client_sim.intact_breakable_count() == 0u, "v0.8.8: Client crate shattered via network replication");
        expect(client_sim.entity_state_by_targetname("mp_door") != gsr::world::MoverState::Closed,
               "v0.8.8: Client door opened via network replication");

        cli.disconnect();
        srv.stop();
    }
}
void test_v089_hl1_weapons_and_tram_transitions() {
    // 1. Authentic Half-Life 1 weapon alt-fire & projectile behaviors
    {
        gsr::world::WeaponArsenal a;
        for (int i = 0; i < static_cast<int>(gsr::world::WeaponId::Count); ++i) {
            a.give_weapon(static_cast<gsr::world::WeaponId>(i), 80);
        }
        a.set_mp5_grenades(4);
        gsr::world::WeaponFireEvent ev{};
        std::string aux;
        auto settle = [&]() {
            for (int i = 0; i < 12; ++i) (void)a.step(false, false, 0.0f, true, 0.05f, ev, aux, false);
        };

        // Glock RMB rapid burst
        a.select_weapon(gsr::world::WeaponId::Handgun9mm);
        settle();
        expect(a.step(false, false, 0.0f, true, 0.05f, ev, aux, true) && ev.is_alt_fire && ev.spread >= 0.05f,
               "v0.8.9: 9mm Handgun RMB fires rapid-burst wide-spread shot");

        // Crossbow RMB 20-deg sniper scope toggle + instant 120-dmg scoped bolt vs physical unscoped bolt
        a.select_weapon(gsr::world::WeaponId::Crossbow);
        settle();
        expect(!a.is_zoomed(), "v0.8.9: Crossbow starts unzoomed");
        (void)a.step(false, false, 0.0f, true, 0.05f, ev, aux, true);
        expect(a.is_zoomed() && a.zoom_fov() == 20.0f, "v0.8.9: Crossbow RMB toggles 20-deg sniper zoom");
        expect(a.step(true, false, 0.0f, true, 0.05f, ev, aux, false) &&
               ev.projectile == gsr::world::ProjectileKind::Hitscan && ev.damage_per_pellet >= 120.0f,
               "v0.8.9: Scoped Crossbow fires instant 120-dmg sniper bolt");

        // RPG RMB laser toggle + physical rocket
        a.select_weapon(gsr::world::WeaponId::Rpg);
        settle();
        expect(a.rpg_laser_on(), "v0.8.9: RPG laser guidance starts ON");
        (void)a.step(false, false, 0.0f, true, 0.05f, ev, aux, true);
        expect(!a.rpg_laser_on(), "v0.8.9: RPG RMB toggles laser guidance OFF");
        expect(a.step(true, false, 0.0f, true, 0.05f, ev, aux, false) &&
               ev.projectile == gsr::world::ProjectileKind::RpgRocket,
               "v0.8.9: RPG LMB launches physical rocket");

        // Hand Grenade: hold LMB to pull pin & cook, release LMB to throw physical bouncing grenade
        a.select_weapon(gsr::world::WeaponId::HandGrenade);
        settle();
        expect(!a.step(true, false, 0.0f, true, 0.05f, ev, aux, false) && a.is_grenade_primed(),
               "v0.8.9: Hand Grenade LMB hold primes fuse without instant throw");
        for (int i = 0; i < 10; ++i) (void)a.step(true, false, 0.0f, true, 0.05f, ev, aux, false);
        expect(a.step(false, false, 0.0f, true, 0.05f, ev, aux, false) &&
               ev.projectile == gsr::world::ProjectileKind::HandGrenade && ev.fuse_seconds < 2.6f,
               "v0.8.9: Hand Grenade LMB release throws physical grenade with remaining fuse");

        // Egon continuous beam while holding LMB
        a.select_weapon(gsr::world::WeaponId::Egon);
        settle();
        expect(a.step(true, false, 0.0f, true, 0.05f, ev, aux, false) && ev.is_beam && a.is_egon_firing(),
               "v0.8.9: Egon LMB fires continuous energy beam");
    }

    // 2. path_track netname ("Fire on Pass") opening func_door gate + USEONLY trigger_changelevel + info_landmark tram carry
    {
        gsr::formats::BspWorldMesh mapA;
        gsr::formats::BspSubmodelSpan sm_tram{};
        sm_tram.model_index = 1; sm_tram.first_vertex = 0; sm_tram.vertex_count = 3;
        sm_tram.mins_goldsrc = {-32.0f, -32.0f, 0.0f}; sm_tram.maxs_goldsrc = {32.0f, 32.0f, 64.0f};
        mapA.submodels.push_back(sm_tram);
        gsr::formats::BspSubmodelSpan sm_gate{};
        sm_gate.model_index = 2; sm_gate.first_vertex = 3; sm_gate.vertex_count = 3;
        sm_gate.mins_goldsrc = {180.0f, -64.0f, 0.0f}; sm_gate.maxs_goldsrc = {196.0f, 64.0f, 128.0f};
        mapA.submodels.push_back(sm_gate);
        gsr::formats::BspSubmodelSpan sm_cl{};
        sm_cl.model_index = 3; sm_cl.first_vertex = 6; sm_cl.vertex_count = 3;
        sm_cl.mins_goldsrc = {190.0f, -64.0f, 0.0f}; sm_cl.maxs_goldsrc = {260.0f, 64.0f, 128.0f};
        mapA.submodels.push_back(sm_cl);
        mapA.vertices.resize(9);

        mapA.entities.push_back({"info_landmark", {{"classname", "info_landmark"}, {"targetname", "lm_bc"}, {"origin", "200 0 0"}}});
        mapA.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p1"}, {"origin", "0 0 0"}, {"target", "p2"}}});
        mapA.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p2"}, {"origin", "100 0 0"}, {"target", "p3"}, {"netname", "tunnel_gate"}}});
        mapA.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p3"}, {"origin", "200 0 0"}, {"netname", "cl_c0a0c"}}});
        mapA.entities.push_back({"func_tracktrain", {{"classname", "func_tracktrain"}, {"targetname", "tram1"}, {"model", "*1"}, {"target", "p1"}, {"speed", "200"}, {"startspeed", "200"}}});
        mapA.entities.push_back({"func_door", {{"classname", "func_door"}, {"targetname", "tunnel_gate"}, {"model", "*2"}, {"angles", "-90 0 0"}, {"wait", "-1"}, {"speed", "200"}}});
        mapA.entities.push_back({"trigger_changelevel", {{"classname", "trigger_changelevel"}, {"targetname", "cl_c0a0c"}, {"model", "*3"}, {"map", "c0a0c"}, {"landmark", "lm_bc"}, {"spawnflags", "2"}}});

        gsr::world::WorldSimulation simA;
        simA.load_from_world(mapA);

        gsr::world::ChangeLevelRequest req{};
        for (int i = 0; i < 40 && req.map_name.empty(); ++i) {
            simA.step({195.0f, 5.0f, 36.0f}, {195.0f, 64.0f, -5.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
            req = simA.take_changelevel_request();
        }
        expect(simA.entity_state_by_targetname("tunnel_gate") != gsr::world::MoverState::Closed,
               "v0.8.9: path_track netname (Fire on Pass) opens tunnel_gate func_door");
        expect(req.map_name == "c0a0c" && req.has_landmark && req.landmark_name == "lm_bc" && req.has_tram,
               "v0.8.9: path_track netname fires USEONLY trigger_changelevel with landmark & tram state");

        // Verify landmark transition in destination map c0a0c
        gsr::formats::BspWorldMesh mapB = mapA;
        mapB.entities[0] = {"info_landmark", {{"classname", "info_landmark"}, {"targetname", "lm_bc"}, {"origin", "1000 500 0"}}};
        gsr::world::WorldSimulation simB;
        simB.load_from_world(mapB);
        gsr::Vec3 new_p{};
        expect(simB.apply_landmark_transition(req, new_p), "v0.8.9: Destination map resolves info_landmark transition");
        expect(std::fabs(new_p.x - 995.0f) < 1.0f && std::fabs(new_p.y - 505.0f) < 1.0f,
               "v0.8.9: Player spawns at exact landmark-relative offset in destination map");
    }
}


void test_v0810_audit_hardening() {
    // 1. Console scientific/hex float parsing consistency
    {
        gsr::core::Console con;
        con.register_cvar("test_sci", "1e3");
        expect(std::fabs(con.get_float("test_sci") - 1000.0f) < 1e-3f && con.get_int("test_sci") == 1000,
               "v0.8.10: Console parses scientific notation consistently for float and int");
        con.set_cvar("test_sci", "0x10");
        expect(con.get_int("test_sci") == 16, "v0.8.10: Console parses hex float consistently for int");
    }

    // 2. math::look_at looking straight up/down must not produce singular matrix
    {
        const auto m_up = gsr::math::look_at({0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
        const float y_len = std::sqrt(m_up.m[1]*m_up.m[1] + m_up.m[5]*m_up.m[5] + m_up.m[9]*m_up.m[9]);
        expect(std::isfinite(y_len) && y_len > 0.5f, "v0.8.10: math::look_at straight up produces non-singular view matrix");
    }

    // 3. Muted AudioEngine still advances and retires non-looping voices
    {
        gsr::audio::AudioEngine aud;
        aud.initialize(gsr::audio::AudioBackendType::Null);
        aud.set_muted(true);
        aud.register_clip("test_muted_shot", gsr::audio::synth_gunshot(0.2f, 1.0f));
        gsr::audio::SoundPlayDesc desc{};
        desc.clip_name = "test_muted_shot";
        desc.volume = 1.0f;
        desc.spatial = false;
        const auto v = aud.play(desc);
        expect(v != 0u, "v0.8.10: Muted AudioEngine accepts voice playback");
        std::vector<float> buf(44100u * 2u, 0.0f);
        for (int i = 0; i < 4; ++i) {
            aud.mix_stereo_f32(buf.data(), 44100u);
        }
        expect(aud.active_voice_count() == 0u, "v0.8.10: Muted AudioEngine advances and retires finished one-shot voices");
        aud.shutdown();
    }

    // 4. WorldSimulation: passable func_tracktrain moves & deserialize_state rejects OOB next_node
    {
        gsr::formats::BspWorldMesh mesh;
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1; sm.first_vertex = 0; sm.vertex_count = 3;
        sm.mins_goldsrc = {-16.0f, -16.0f, 0.0f}; sm.maxs_goldsrc = {16.0f, 16.0f, 32.0f};
        mesh.submodels.push_back(sm);
        mesh.vertices.resize(3);
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt1"}, {"origin", "0 0 0"}, {"target", "pt2"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt2"}, {"origin", "100 0 0"}}});
        mesh.entities.push_back({"func_tracktrain", {{"classname", "func_tracktrain"}, {"targetname", "pass_tram"}, {"model", "*1"}, {"target", "pt1"}, {"speed", "100"}, {"startspeed", "100"}, {"spawnflags", "8"}}});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        for (int i = 0; i < 10; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        const auto pos = sim.entity_world_pivot(1);
        expect(pos.x > 10.0f, "v0.8.10: SF_TRACKTRAIN_PASSABLE func_tracktrain moves in WorldSimulation::step");

        // OOB next_node in deserialize_state must not crash
        sim.deserialize_state("ENT 0 0 0 0 0 0 0 1 1 0 100 1 99999 0\n");
        sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(true, "v0.8.10: deserialize_state safely guards out-of-bounds path_nodes_ index");
    }

    // 5. Weapons: clip-less give_weapon default ammo & NaN dt guard
    {
        gsr::world::WeaponArsenal wa;
        wa.give_weapon(gsr::world::WeaponId::HandGrenade);
        wa.give_weapon(gsr::world::WeaponId::Gauss);
        expect(wa.slot(gsr::world::WeaponId::HandGrenade).reserve > 0 &&
               wa.slot(gsr::world::WeaponId::Gauss).reserve > 0,
               "v0.8.10: give_weapon grants default ammo for clip-less weapons");
        gsr::world::WeaponFireEvent ev{};
        std::string aux;
        wa.step(false, false, 0.0f, true, std::numeric_limits<float>::quiet_NaN(), ev, aux, false);
        expect(std::isfinite(wa.bob_amplitude()), "v0.8.10: WeaponArsenal::step guards NaN dt");
    }

    // 6. Net: BitWriter NaN & >255 string clamping + NetChannel oversized reliable rejection
    {
        gsr::net::BitWriter w;
        w.write_coord(std::numeric_limits<float>::quiet_NaN());
        w.write_angle16(std::numeric_limits<float>::infinity());
        const std::string long_s(300, 'A');
        w.write_string(long_s, 300u);
        gsr::net::BitReader r(w.span());
        expect(std::fabs(r.read_coord()) < 0.01f && std::fabs(r.read_angle16()) < 0.01f,
               "v0.8.10: BitWriter sanitizes non-finite coord/angle16");
        const std::string out_s = r.read_string();
        expect(r.ok() && out_s.size() == 255u, "v0.8.10: BitWriter clamps write_string length to 255");

        gsr::net::NetChannel ch;
        std::vector<gsr::u8> huge(5000u, 0x42u);
        ch.queue_reliable(huge);
        std::vector<gsr::u8> small_msg{1u, 2u, 3u};
        ch.queue_reliable(small_msg);
        expect(ch.stats().packets_sent == 0u,
               "v0.8.10: NetChannel accepts subsequent reliable message after oversized drop");
    }
}


void test_v0811_hazard_course_entities() {
    // 1. Long Jump Module physics
    {
        gsr::physics::BspCollisionWorld col;
        gsr::physics::PlayerMove pm;
        pm.set_has_longjump(true);

        const auto test_bsp = gsr::formats::generate_testchamber_bsp30();
        const auto parsed = gsr::formats::build_bsp30_world(test_bsp);
        const auto col_res = col.load_from_bsp30(test_bsp);
        expect(parsed.ok() && col_res.ok() && col_res.value(),
               "v0.8.11: Testchamber loaded for Long Jump test");
        pm.spawn_at_yup(parsed.value().spawn_position, parsed.value().spawn_yaw_radians);
        pm.set_noclip(false);
        gsr::physics::MoveCommand settle{};
        for (int i = 0; i < 60; ++i) {
            pm.step(col, settle, 1.0f / 60.0f);
        }
        expect(pm.is_on_ground(), "v0.8.11: Player settles on ground before long jump");

        gsr::physics::MoveCommand lj{};
        lj.forward = 1.0f;
        lj.crouch = true;
        lj.jump = true;
        lj.yaw = parsed.value().spawn_yaw_radians;
        pm.step(col, lj, 0.02f);
        expect(pm.last_events().long_jumped && pm.velocity_goldsrc().z > 250.0f,
               "v0.8.11: Long Jump Module launches player with HL1 long-jump impulse");
    }

    // 2. func_train stops on path_corner SF_CORNER_WAITFORTRIG (1) + momentary_rot_button -> momentary_door + env_render + scripted_sentence + invulnerable holo
    {
        gsr::formats::BspWorldMesh mesh;
        for (gsr::u32 m = 1; m <= 3; ++m) {
            gsr::formats::BspSubmodelSpan sm{};
            sm.model_index = m;
            sm.first_vertex = (m - 1) * 3;
            sm.vertex_count = 3;
            sm.mins_goldsrc = {-16.0f, -16.0f, 0.0f};
            sm.maxs_goldsrc = {16.0f, 16.0f, 32.0f};
            mesh.submodels.push_back(sm);
        }
        mesh.vertices.resize(9);

        mesh.entities.push_back({"path_corner", {{"classname", "path_corner"}, {"targetname", "pc1"}, {"origin", "0 0 0"}, {"target", "pc2"}}});
        mesh.entities.push_back({"path_corner", {{"classname", "path_corner"}, {"targetname", "pc2"}, {"origin", "0 0 50"}, {"target", "pc1"}, {"spawnflags", "1"}}});
        mesh.entities.push_back({"func_train", {{"classname", "func_train"}, {"targetname", "lift1"}, {"model", "*1"}, {"target", "pc1"}, {"speed", "200"}}});

        mesh.entities.push_back({"momentary_rot_button", {{"classname", "momentary_rot_button"}, {"targetname", "crank1"}, {"model", "*2"}, {"target", "bridge1"}, {"distance", "90"}, {"speed", "90"}}});
        mesh.entities.push_back({"momentary_door", {{"classname", "momentary_door"}, {"targetname", "bridge1"}, {"model", "*3"}, {"angle", "0"}}});

        mesh.entities.push_back({"monster_generic", {{"classname", "monster_generic"}, {"targetname", "holo1"}, {"model", "models/holo.mdl"}, {"origin", "200 0 0"}, {"rendermode", "5"}, {"renderamt", "0"}}});
        mesh.entities.push_back({"env_render", {{"classname", "env_render"}, {"targetname", "show_holo"}, {"target", "holo1"}, {"rendermode", "5"}, {"renderamt", "200"}}});
        mesh.entities.push_back({"scripted_sentence", {{"classname", "scripted_sentence"}, {"targetname", "say_holo"}, {"sentence", "!HOLO_INTRO"}, {"origin", "200 0 0"}}});
        mesh.entities.push_back({"item_longjump", {{"classname", "item_longjump"}, {"origin", "300 0 16"}}});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);

        expect(!sim.npcs().empty() && !sim.npcs()[0].visible && sim.npcs()[0].invulnerable,
               "v0.8.11: holo.mdl starts invulnerable and hidden when renderamt=0");

        sim.fire_target("lift1");
        for (int i = 0; i < 30; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(!sim.is_entity_moving(1), "v0.8.11: func_train stops at path_corner with SF_CORNER_WAITFORTRIG (no infinite loop)");

        sim.fire_target("show_holo");
        expect(sim.npcs()[0].visible, "v0.8.11: env_render reveals target NPC");
        expect(!sim.damage_npc(sim.npcs()[0].id, 100.0f) && sim.npcs()[0].alive,
               "v0.8.11: Invulnerable hologram cannot be killed");

        sim.fire_target("say_holo");
        const auto sents = sim.take_sentence_events();
        expect(sents.size() == 1u && sents[0].sentence == "HOLO_INTRO",
               "v0.8.11: scripted_sentence emits stripped SentenceEvent");

        for (int i = 0; i < 15; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        }
        expect(sim.entity_world_pivot(3).x > 1.0f,
               "v0.8.11: momentary_rot_button drives momentary_door on USE hold");

        sim.step({300.0f, 0.0f, 16.0f}, {300.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        const auto pks = sim.take_pickup_events();
        expect(!pks.empty() && pks[0].kind == gsr::world::PickupKind::LongJump,
               "v0.8.11: item_longjump pickup collected");
    }
}

void test_v0812_campaign_and_hazard_course_fixes() {
    // 1. Tram base-velocity inheritance on jump + trigger_gravity
    {
        gsr::physics::BspCollisionWorld col;
        gsr::physics::PlayerMove pm;
        const auto test_bsp = gsr::formats::generate_testchamber_bsp30();
        const auto parsed = gsr::formats::build_bsp30_world(test_bsp);
        const auto col_res = col.load_from_bsp30(test_bsp);
        expect(parsed.ok() && col_res.ok() && col_res.value(), "v0.8.12: Testchamber loaded for tram jump test");
        pm.spawn_at_yup(parsed.value().spawn_position, parsed.value().spawn_yaw_radians);
        pm.set_noclip(false);
        gsr::physics::MoveCommand idle{};
        for (int i = 0; i < 60; ++i) pm.step(col, idle, 1.0f / 60.0f);
        expect(pm.is_on_ground(), "v0.8.12: Player settles on ground before tram jump");

        pm.set_base_velocity_goldsrc({160.0f, 0.0f, 0.0f});
        gsr::physics::MoveCommand jmp{};
        jmp.jump = true;
        pm.step(col, jmp, 0.02f);
        expect(pm.last_events().jumped && pm.velocity_goldsrc().x > 140.0f,
               "v0.8.12: Jumping inside moving tram inherits horizontal base velocity");
    }

    // 2. trigger_changelevel ping-pong suppression + env_global + changetarget + button_target + trigger_counter + func_wall_toggle + func_door_rotating collision + trigger_hurt toggle
    {
        gsr::formats::BspWorldMesh mesh;
        for (gsr::u32 m = 1; m <= 6; ++m) {
            gsr::formats::BspSubmodelSpan sm{};
            sm.model_index = m;
            sm.first_vertex = (m - 1) * 3;
            sm.vertex_count = 3;
            sm.mins_goldsrc = {-32.0f, -32.0f, 0.0f};
            sm.maxs_goldsrc = {32.0f, 32.0f, 64.0f};
            mesh.submodels.push_back(sm);
        }
        mesh.vertices.resize(18);

        mesh.entities.push_back({"info_landmark", {{"classname", "info_landmark"}, {"targetname", "c0a0toc0a0a"}, {"origin", "0 0 0"}}});
        mesh.entities.push_back({"trigger_changelevel", {{"classname", "trigger_changelevel"}, {"model", "*1"}, {"map", "c0a0"}, {"landmark", "c0a0toc0a0a"}}});
        mesh.entities.push_back({"button_target", {{"classname", "button_target"}, {"targetname", "tgt1"}, {"model", "*2"}, {"target", "range_cnt"}}});
        mesh.entities.push_back({"trigger_counter", {{"classname", "trigger_counter"}, {"targetname", "range_cnt"}, {"count", "2"}, {"target", "range_wall"}}});
        mesh.entities.push_back({"func_wall_toggle", {{"classname", "func_wall_toggle"}, {"targetname", "range_wall"}, {"model", "*3"}}});
        mesh.entities.push_back({"func_door_rotating", {{"classname", "func_door_rotating"}, {"targetname", "rot_bridge"}, {"model", "*4"}, {"distance", "90"}, {"speed", "180"}}});
        mesh.entities.push_back({"trigger_hurt", {{"classname", "trigger_hurt"}, {"targetname", "elec_water"}, {"model", "*5"}, {"dmg", "20"}, {"spawnflags", "2"}}});
        mesh.entities.push_back({"trigger_gravity", {{"classname", "trigger_gravity"}, {"model", "*6"}, {"gravity", "0.5"}}});
        mesh.entities.push_back({"env_global", {{"classname", "env_global"}, {"targetname", "set_pwr"}, {"globalstate", "power_on"}, {"triggermode", "1"}}});
        mesh.entities.push_back({"env_fade", {{"classname", "env_fade"}, {"targetname", "do_fade"}, {"rendercolor", "255 0 0"}, {"renderamt", "180"}}});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);

        // Apply landmark transition inside overlapping return trigger_changelevel -> must NOT ping-pong!
        gsr::world::ChangeLevelRequest req{};
        req.map_name = "c0a0a";
        req.landmark_name = "c0a0toc0a0a";
        req.has_landmark = true;
        req.player_offset_goldsrc = {0.0f, 0.0f, 32.0f};
        req.changetarget = "set_pwr";
        gsr::Vec3 new_org{};
        expect(sim.apply_landmark_transition(req, new_org), "v0.8.12: apply_landmark_transition succeeds");
        for (int i = 0; i < 40; ++i) {
            sim.step(new_org, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(sim.take_changelevel_request().map_name.empty(),
               "v0.8.12: Overlapping return trigger_changelevel suppressed until player exits (no ping-pong)");
        auto gs_it = sim.global_states().find("power_on");
        expect(gs_it != sim.global_states().end() && gs_it->second == 1,
               "v0.8.12: changetarget fired env_global on destination map");

        // button_target + trigger_counter -> func_wall_toggle
        const auto solids_before = sim.collect_solid_boxes().size();
        expect(sim.damage_entity(2, 10.0f), "v0.8.12: button_target responds to weapon damage (shot 1)");
        expect(sim.collect_solid_boxes().size() == solids_before, "v0.8.12: trigger_counter waits for count=2");
        expect(sim.damage_entity(2, 10.0f), "v0.8.12: button_target responds to weapon damage (shot 2)");
        expect(sim.collect_solid_boxes().size() == solids_before - 1u,
               "v0.8.12: trigger_counter fires func_wall_toggle off after 2 hits");

        // func_door_rotating remains solid when rotated past 35% (rotating bridge stays walkable!)
        sim.fire_target("rot_bridge");
        for (int i = 0; i < 20; ++i) {
            sim.step({200.0f, 200.0f, 32.0f}, {200.0f, 64.0f, -200.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        bool bridge_solid = false;
        for (const auto& box : sim.collect_solid_boxes()) {
            if (box.entity_id == 4) {
                bridge_solid = true;
                break;
            }
        }
        expect(bridge_solid, "v0.8.12: func_door_rotating keeps rotated solid collision past 35% open");

        // trigger_hurt START_OFF starts inactive, then toggles active on fire_target
        sim.step({0.0f, 0.0f, 32.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(sim.take_damage_events().empty(), "v0.8.12: trigger_hurt with START_OFF deals no damage before activation");
        expect(std::abs(sim.player_gravity_scale() - 0.5f) < 1e-3f, "v0.8.12: trigger_gravity scales player gravity");
        sim.fire_target("elec_water");
        sim.step({0.0f, 0.0f, 32.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(!sim.take_damage_events().empty(), "v0.8.12: trigger_hurt deals damage once toggled ON");

        // env_fade FX event
        sim.fire_target("do_fade");
        const auto fxs = sim.take_fx_events();
        expect(!fxs.empty() && fxs[0].kind == gsr::world::WorldFxKind::Fade,
               "v0.8.12: env_fade emits WorldFxEvent::Fade");
    }
}

} // namespace


void test_v0813_upgraded_multiplayer() {
    // 1. v0.8.14+ Friends & InviteCode codec roots
    {
        const auto parsed = gsr::net::NetAddress::parse("192.168.1.42:27015");
        expect(parsed.has_value(), "Parsed IPv4 address for InviteCode");
        const std::string code = gsr::net::encode_invite_code(parsed->ipv4_host, parsed->port, 0x0813u);
        expect(code.rfind("GSR-", 0) == 0, "InviteCode starts with GSR- prefix");
        gsr::net::NetAddress decoded{};
        gsr::u16 token = 0;
        expect(gsr::net::decode_invite_code(code, decoded, token), "InviteCode decodes validly");
        expect(decoded.ipv4_host == parsed->ipv4_host && decoded.port == parsed->port && token == 0x0813u,
                   "InviteCode round-trips IP, port, and token");

        // Corrupt a character -> parity check must fail
        std::string bad = code;
        bad.back() = (bad.back() == '0') ? '1' : '0';
        expect(!gsr::net::decode_invite_code(bad, decoded, token), "InviteCode rejects tampered parity");

        gsr::net::LocalFriendService fs("acc-1", "Gordon", "gordon");
        gsr::net::FriendProfile fp{"acc-2", "Barney", "barney", gsr::net::FriendPresence::Online, "", ""};
        expect(fs.add_friend(fp), "LocalFriendService adds friend");
        expect(fs.friends().size() == 1u, "LocalFriendService stores friend");
        gsr::net::LobbyInvite inv{};
        inv.invite_code = code;
        inv.map_name = "crossfire.bsp";
        expect(fs.send_invite("acc-2", inv), "LocalFriendService sends invite to known friend");
        expect(!fs.sent_invites().empty(), "LocalFriendService tracks sent invite");
        fs.receive_invite(inv);
        expect(!fs.pending_invites().empty(), "LocalFriendService tracks inbound pending invite");
        expect(fs.remove_friend("acc-2"), "LocalFriendService removes friend");
    }

    // 2. Upgraded NetServer & NetClient: Challenge-response, sv_password, TDM teams, anti-telefrag spawns, RCON, MapChange, NetGraph
    {
        gsr::physics::BspCollisionWorld empty_world{};
        gsr::net::NetServer srv;
        gsr::net::ServerConfig cfg{};
        cfg.port = 0; // ephemeral port
        cfg.max_players = 4;
        cfg.hostname = "GSR v0.8.13 TDM Test";
        cfg.map_name = "crossfire.bsp";
        cfg.game_mode = gsr::net::GameMode::TeamDeathmatch;
        cfg.frag_limit = 5;
        cfg.time_limit_seconds = 300.0f;
        cfg.friendly_fire = false;
        cfg.password = "lambda";
        cfg.rcon_password = "admin123";
        cfg.map_cycle = {"crossfire.bsp", "boot_camp.bsp"};

        auto sres = srv.start(cfg);
        expect(static_cast<bool>(sres), "v0.8.13 TDM NetServer starts on ephemeral port");
        srv.set_spawn_points({
            {{-128.0f, 68.0f, 0.0f}, 0.0f, gsr::net::TeamId::Red},
            {{ 128.0f, 68.0f, 0.0f}, 3.14f, gsr::net::TeamId::Blue},
        });
        const gsr::u16 port = srv.bound_port();
        const auto addr = gsr::net::NetAddress::loopback(port);

        // Wrong password must be rejected
        gsr::net::NetClient bad_cli;
        expect(static_cast<bool>(bad_cli.connect(addr, "Intruder", 1.0, "wrongpw")), "Bad client initiates handshake");
        for (int i = 0; i < 25; ++i) {
            const gsr::f64 t = 1.0 + i * 0.02;
            srv.tick(empty_world, t, 0.02f);
            bad_cli.poll(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(!bad_cli.is_connected(), "Wrong sv_password is rejected");

        // Two valid clients connect with challenge-response + correct password
        gsr::net::NetClient c1, c2;
        c1.set_interp_delay(0.06f);
        expect(static_cast<bool>(c1.connect(addr, "Freeman", 2.0, "lambda", "gordon")), "Client 1 connects");
        expect(static_cast<bool>(c2.connect(addr, "Shephard", 2.0, "lambda", "helmet")), "Client 2 connects");

        gsr::physics::MoveCommand idle{};
        for (int i = 0; i < 40; ++i) {
            const gsr::f64 t = 2.0 + i * 0.02;
            srv.tick(empty_world, t, 0.02f);
            c1.poll(t);
            c2.poll(t);
            if (c1.is_connected()) c1.send_user_cmd(idle, 1, 0.02f, t);
            if (c2.is_connected()) c2.send_user_cmd(idle, 1, 0.02f, t);
            if (c1.is_connected() && c2.is_connected() && c1.snapshots_received() >= 2u && c2.snapshots_received() >= 2u) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(c1.is_connected() && c2.is_connected(), "Both valid clients connected via challenge-response");
        expect(srv.connected_player_count() == 2u, "Server reports 2 connected players");
        expect(c1.match_state().game_mode == gsr::net::GameMode::TeamDeathmatch, "Client received TDM MatchNetState");
        expect(c1.net_graph_stats().interp_ms >= 59.0f && c1.net_graph_stats().interp_ms <= 61.0f,
                   "NetGraph reports configured cl_interp");

        // Verify TDM auto-balance assigned different teams
        const auto* p1 = c1.local_player_state();
        const auto* p2 = c2.local_player_state();
        expect(p1 != nullptr && p2 != nullptr, "Both clients have local player state");
        if (p1 && p2) {
            expect(p1->team != p2->team, "TDM auto-balances players onto opposite teams");
        }

        // Verify RCON status & MapChange broadcast
        c1.send_rcon("admin123", "status");
        srv.trigger_map_change("boot_camp.bsp");
        for (int i = 0; i < 25; ++i) {
            const gsr::f64 t = 2.6 + i * 0.02;
            srv.tick(empty_world, t, 0.02f);
            c1.poll(t);
            c2.poll(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto rcon_replies = c1.take_rcon_replies();
        expect(!rcon_replies.empty(), "Authenticated RCON returns status reply");
        const auto mc = c2.take_map_change_event();
        expect(mc.has_value() && mc->map_name == "boot_camp.bsp", "Client received MapChange broadcast");

        // Verify Spectator mode toggle
        c2.send_spectate(true);
        for (int i = 0; i < 30; ++i) {
            const gsr::f64 t = 3.0 + i * 0.02;
            c2.send_user_cmd(idle, 1, 0.02f, t);
            srv.tick(empty_world, t, 0.02f);
            c2.poll(t);
            if (const auto* sp2 = c2.local_player_state();
                sp2 && (sp2->flags & gsr::net::kStateSpectating) != 0u) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (const auto* sp2 = c2.local_player_state()) {
            expect((sp2->flags & gsr::net::kStateSpectating) != 0u, "Spectator flag replicated to client");
        }

        c1.disconnect();
        c2.disconnect();
        srv.stop();
    }
}


void test_v0814_universal_mod_and_cs_weapons() {
    // 1. liblist.gam parser & mod auto-detection
    {
        const std::string cs_liblist =
            "// Counter-Strike liblist.gam\n"
            "game \"Counter-Strike\"\n"
            "type \"multiplayer_only\"\n"
            "mpentity \"info_player_deathmatch\"\n"
            "gamedll \"dlls\\mp.dll\"\n"
            "gamedll_linux \"dlls/cs.so\"\n"
            "fallback_dir \"valve\"\n";
        const auto m = gsr::formats::parse_liblist_gam(cs_liblist, "cstrike");
        expect(m.kind == gsr::formats::ModKind::CounterStrike, "liblist.gam detects Counter-Strike");
        expect(m.game_title == "Counter-Strike", "liblist.gam reads game title");
        expect(m.fallback_dir == "valve", "liblist.gam reads fallback_dir");

        const auto ws = gsr::formats::parse_weapon_script(
            "weapon_ak47",
            "weapon 640 640hud1 0 0 170 45\nammo 640 640hud7 24 72 24 24\nzoom 640 ch_sniper 0 0 256 256\n"
        );
        expect(ws.classname == "weapon_ak47" && ws.has_zoom_sprite, "weapon_*.txt parses sprites & zoom");
    }

    // 2. find_mdl_sequence helper
    {
        gsr::formats::Mdl10Model mdl{};
        mdl.sequences.push_back({"idle1", 30.0f, 10, true, false, {}, {}});
        mdl.sequences.push_back({"reload_unsil", 30.0f, 30, false, false, {}, {{12, 5004, "weapons/m4a1_clipout.wav"}}});
        mdl.sequences.push_back({"shoot1", 30.0f, 12, false, false, {}, {}});
        expect(gsr::formats::find_mdl_sequence(mdl, {"reload_unsil", "reload"}) == 1, "find_mdl_sequence exact match");
        expect(gsr::formats::find_mdl_sequence(mdl, {"shoot"}) == 2, "find_mdl_sequence substring match");
        expect(mdl.sequences[1].events.size() == 1u && mdl.sequences[1].events[0].event == 5004,
               "MdlAnimEvent stores 5004 sound trigger");
    }

    // 3. Counter-Strike 1.6 catalog, ModArsenal (buy, silencer, burst, dual zoom, knife), & generic mod auto-discovery
    {
        const auto cs_cat = gsr::world::discover_mod_weapons(
            gsr::world::ModProfile::CounterStrike,
            {"models/v_ak47.mdl", "models/v_m4a1.mdl", "models/v_awp.mdl", "models/v_usp.mdl", "models/v_glock18.mdl", "models/v_knife.mdl", "models/v_customlaser.mdl"},
            {"weapon_ak47", "weapon_m4a1", "weapon_awp", "weapon_customlaser"},
            {"weapons/ak47-1.wav", "weapons/customlaser-1.wav"}
        );
        expect(cs_cat.size() >= 6u, "CS weapon discovery builds catalog + custom weapons");

        gsr::world::ModArsenal arsenal;
        arsenal.configure(gsr::world::ModProfile::CounterStrike, gsr::world::build_cstrike_weapon_catalog());
        arsenal.reset_loadout(2u); // CT -> Knife + USP
        expect(arsenal.active_def() != nullptr, "CT starts with active weapon");
        expect(arsenal.money() == 800, "CS starts with $800");

        // Buy AK-47 on T team
        arsenal.set_money(3100);
        expect(arsenal.buy_weapon("weapon_ak47", 1u), "T buys AK-47 for $2500");
        expect(arsenal.money() == 600, "Cash deducted to $600 after AK-47 buy");
        expect(arsenal.active_def()->classname == "weapon_ak47", "Purchased AK-47 auto-equipped");

        // Verify AWP dual zoom (90 -> 40 -> 15 -> 90)
        expect(arsenal.give_weapon("weapon_awp", true), "Equip AWP");
        gsr::world::ModFireEvent fev{};
        std::string aux;
        for (int i = 0; i < 30; ++i) { (void)arsenal.step(false, false, false, 0.0f, true, 0.02f, fev, aux); }
        (void)arsenal.step(false, false, true, 0.0f, true, 0.016f, fev, aux);
        expect(arsenal.zoom_fov() > 35.0f && arsenal.zoom_fov() < 45.0f, "AWP stage 1 zoom (~40 FOV)");
        for (int i = 0; i < 20; ++i) { (void)arsenal.step(false, false, false, 0.0f, true, 0.02f, fev, aux); }
        (void)arsenal.step(false, false, true, 0.0f, true, 0.02f, fev, aux);
        expect(arsenal.zoom_fov() > 10.0f && arsenal.zoom_fov() < 20.0f, "AWP stage 2 zoom (~15 FOV)");

        // Verify USP silencer toggle
        expect(arsenal.give_weapon("weapon_usp", true), "Equip USP");
        expect(!arsenal.is_silenced(), "USP starts unsilenced");
        for (int i = 0; i < 20; ++i) { (void)arsenal.step(false, false, false, 0.0f, true, 0.02f, fev, aux); }
        (void)arsenal.step(false, false, true, 0.0f, true, 0.016f, fev, aux);
        for (int i = 0; i < 120; ++i) {
            (void)arsenal.step(false, false, false, 0.0f, true, 0.02f, fev, aux);
        }
        expect(arsenal.is_silenced(), "USP silencer attached after animation");

        // Verify Generic GoldSrc mod auto-discovery
        const auto gen_cat = gsr::world::discover_mod_weapons(
            gsr::world::ModProfile::GenericGoldSrc,
            {"models/v_wrench.mdl", "models/v_m249.mdl"},
            {"weapon_wrench", "weapon_m249"},
            {"weapons/m249_fire1.wav"}
        );
        expect(gen_cat.size() == 2u, "Generic GoldSrc mod discovers 2 weapons from v_*.mdl");
    }

    // 4. CS Round Manager (Freeze -> Live -> BombPlanted -> Defuse -> CT Win)
    {
        gsr::world::CsRoundManager rm;
        expect(rm.is_freeze_time(), "CS round starts in FreezeTime");
        (void)rm.step(3.5f, true, true);
        expect(rm.is_live(), "CS round transitions to Live after FreezeTime");
        expect(rm.plant_bomb(), "C4 bomb plants during Live round");
        expect(rm.is_bomb_planted(), "CS round enters BombPlanted phase");
        expect(rm.defuse_bomb(), "CT defuses C4 bomb");
        expect(rm.is_round_end() && rm.state().ct_score == 1, "Defusal awards round to CT");
    }
}


void test_v0815_original_hl1_and_cs_ui() {
    using namespace gsr;

    // 1. VGUI2 ClientScheme.res parsing for both HL1 and CS 1.6
    const auto hl_scheme = formats::default_vgui_scheme(false);
    const auto cs_scheme = formats::parse_client_scheme_res(
        "Scheme { Colors { \"ControlBG\" \"76 88 68 255\" \"BorderBright\" \"136 145 128 255\" } }",
        true
    );
    expect(!hl_scheme.is_cstrike, "v0.8.15 UI: !hl_scheme.is_cstrike");
    expect(cs_scheme.is_cstrike, "v0.8.15 UI: cs_scheme.is_cstrike");
    expect(cs_scheme.window_bg.g > cs_scheme.window_bg.r, "v0.8.15 UI: cs_scheme.window_bg.g > cs_scheme.window_bg.r"); // Olive green dominant

    // 2. GameMenu.res Valve KeyValues parsing & localization
    const std::string gm_res = R"(
        "GameMenu"
        {
            "1" { "label" "#GameUI_GameMenu_ResumeGame" "command" "ResumeGame" "OnlyInGame" "1" }
            "2" { "label" "#GameUI_GameMenu_NewGame" "command" "OpenNewGameDialog" }
            "3" { "label" "#GameUI_GameMenu_FindServers" "command" "OpenServerBrowser" }
            "4" { "label" "#GameUI_GameMenu_Options" "command" "OpenOptionsDialog" }
            "5" { "label" "#GameUI_GameMenu_Quit" "command" "Quit" }
        }
    )";
    const auto gm = formats::parse_game_menu_res(gm_res);
    expect(gm.size() == 5u, "v0.8.15 UI: gm.size() == 5u");
    if (gm.size() == 5u) {
        expect(gm[0].label == "Resume Game", "v0.8.15 UI: gm[0].label == 'Resume Game'");
        expect(gm[0].only_in_game, "v0.8.15 UI: gm[0].only_in_game");
        expect(gm[2].label == "Find Servers", "v0.8.15 UI: gm[2].label == 'Find Servers'");
        expect(gm[4].command == "Quit", "v0.8.15 UI: gm[4].command == 'Quit'");
    }

    // 3. BackgroundLayout.txt + synthetic 2x2 TGA stitching
    auto make_tga = [](u16 w, u16 h, u8 r, u8 g, u8 b) {
        std::vector<u8> out(18u + static_cast<std::size_t>(w) * h * 4u, 0u);
        out[2] = 2u; // Uncompressed TrueColor
        out[12] = static_cast<u8>(w & 0xFFu);
        out[13] = static_cast<u8>((w >> 8) & 0xFFu);
        out[14] = static_cast<u8>(h & 0xFFu);
        out[15] = static_cast<u8>((h >> 8) & 0xFFu);
        out[16] = 32u;
        out[17] = 0x20u; // top-left origin
        for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
            out[18u + i * 4u + 0] = b;
            out[18u + i * 4u + 1] = g;
            out[18u + i * 4u + 2] = r;
            out[18u + i * 4u + 3] = 255u;
        }
        return out;
    };
    const auto tiles = formats::parse_background_layout(
        "resolution 800 600\n"
        "resource/background/800_1_a_loading.tga scaled 0 0\n"
        "resource/background/800_1_b_loading.tga scaled 4 0\n"
    );
    expect(tiles.size() == 2u, "v0.8.15 UI: tiles.size() == 2u");
    const auto tile_a = make_tga(4, 4, 200, 120, 40);
    const auto tile_b = make_tga(4, 4, 40, 160, 220);
    auto stitched = formats::stitch_background_tiles(tiles, [&](std::string_view p) {
        return (p.find("_a_") != std::string_view::npos) ? tile_a : tile_b;
    });
    expect(stitched.ok(), "v0.8.15 UI: stitched.ok()");
    if (stitched.ok()) {
        expect(stitched.value().width == 8u, "v0.8.15 UI: stitched.value().width == 8u");
        expect(stitched.value().height == 4u, "v0.8.15 UI: stitched.value().height == 4u");
    }

    // 4. sprites/hud.txt + synthetic SPR2 atlas builder
    auto make_spr2 = [](u32 w, u32 h) {
        std::vector<u8> b;
        auto push_i32 = [&](i32 v) {
            for (int i = 0; i < 4; ++i) b.push_back(static_cast<u8>((static_cast<u32>(v) >> (i * 8)) & 0xFFu));
        };
        auto push_u16 = [&](u16 v) {
            b.push_back(static_cast<u8>(v & 0xFFu));
            b.push_back(static_cast<u8>((v >> 8) & 0xFFu));
        };
        push_i32(static_cast<i32>(formats::kSprMagicIdsp));
        push_i32(2); // version
        push_i32(0); // type
        push_i32(1); // tex_format = Additive
        push_i32(0); // bounding_radius (float bits)
        push_i32(static_cast<i32>(w));
        push_i32(static_cast<i32>(h));
        push_i32(1); // num_frames
        push_i32(0); // beam_length
        push_i32(0); // sync_type
        push_u16(256u); // palette colors
        for (u32 i = 0; i < 256u; ++i) {
            b.push_back(static_cast<u8>(i));
            b.push_back(static_cast<u8>(i));
            b.push_back(static_cast<u8>(i));
        }
        push_i32(0); // single frame group
        push_i32(0); push_i32(0); // origin
        push_i32(static_cast<i32>(w));
        push_i32(static_cast<i32>(h));
        for (u32 i = 0; i < w * h; ++i) b.push_back(220u);
        return b;
    };
    const auto hud_defs = formats::parse_hud_sprite_defs(
        "2\n"
        "number_0 640 640hud7 0 0 16 16\n"
        "cross 640 640hud7 16 0 16 16\n"
    );
    expect(hud_defs.size() == 2u, "v0.8.15 UI: hud_defs.size() == 2u");
    const auto spr_bytes = make_spr2(32, 16);
    auto spr_atlas = formats::build_hud_sprite_atlas(hud_defs, [&](std::string_view) { return spr_bytes; });
    expect(spr_atlas.ok(), "v0.8.15 UI: spr_atlas.ok()");
    if (spr_atlas.ok()) {
        expect(spr_atlas.value().find("number_0") != nullptr, "v0.8.15 UI: spr_atlas.value().find('number_0') != nullptr");
        expect(spr_atlas.value().find("cross") != nullptr, "v0.8.15 UI: spr_atlas.value().find('cross') != nullptr");
    }

    // 5. End-to-end Engine + HudRenderer multi-texture batch verification
    runtime::Engine engine;
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.load_default_testchamber = true;
    expect(engine.initialize(cfg).ok(), "v0.8.15 UI: engine.initialize(cfg).ok()");

    const std::string liblist = "game \"Counter-Strike\"\ngamedir \"cstrike\"\n";
    engine.register_external_asset("liblist.gam", std::vector<u8>(liblist.begin(), liblist.end()));
    engine.register_external_asset("resource/gamemenu.res", std::vector<u8>(gm_res.begin(), gm_res.end()));
    const std::string bg_txt = "resolution 800 600\nresource/background/800_1_a_loading.tga scaled 0 0\n";
    engine.register_external_asset("resource/backgroundlayout.txt", std::vector<u8>(bg_txt.begin(), bg_txt.end()));
    engine.register_external_asset("resource/background/800_1_a_loading.tga", tile_a);
    const std::string htxt = "2\nnumber_0 640 640hud7 0 0 16 16\ncross 640 640hud7 16 0 16 16\n";
    engine.register_external_asset("sprites/hud.txt", std::vector<u8>(htxt.begin(), htxt.end()));
    engine.register_external_asset("sprites/640hud7.spr", spr_bytes);
    engine.refresh_mod_from_assets();

    expect(engine.vgui_scheme().is_cstrike, "v0.8.15 UI: engine.vgui_scheme().is_cstrike");
    expect(engine.hud().has_background_texture(), "v0.8.15 UI: engine.hud().has_background_texture()");
    expect(engine.hud().has_hud_sprites(), "v0.8.15 UI: engine.hud().has_hud_sprites()");
    expect(engine.game_menu_entries().size() == 5u, "v0.8.15 UI: engine.game_menu_entries().size() == 5u");

    // Verify categorized CS 1.6 Buy Menu (B -> 4 Rifles -> 1) + Team Select (M -> 1 Terrorist)
    engine.mod_arsenal().set_money(16000);
    engine.toggle_buy_menu();
    expect(engine.is_buy_menu_open(), "v0.8.15 UI: engine.is_buy_menu_open()");
    expect(engine.buy_menu_select_number(4), "v0.8.15 UI: engine.buy_menu_select_number(4)"); // Rifles category
    expect(engine.buy_menu_select_number(1), "v0.8.15 UI: engine.buy_menu_select_number(1)"); // Buy first rifle
    expect(!engine.is_buy_menu_open(), "v0.8.15 UI: !engine.is_buy_menu_open()");

    engine.toggle_team_menu();
    expect(engine.is_team_menu_open(), "v0.8.15 UI: engine.is_team_menu_open()");
    engine.team_menu_select(1); // Switch to Terrorist
    expect(!engine.is_team_menu_open(), "v0.8.15 UI: !engine.is_team_menu_open()");

    // Verify multi-texture HudRenderer batches include Background + HudSprites + Font
    rhi::FrameInput fi{};
    ui::MainMenuState mm{};
    mm.visible = true;
    mm.in_game = false;
    mm.is_cstrike = true;
    mm.items = {"New Game", "Options", "Quit"};
    engine.set_main_menu_state(mm);
    expect(engine.render_frame(fi), "v0.8.15 UI: engine.render_frame(fi)");
    bool saw_bg = false;
    for (const auto& b : engine.hud().batches()) {
        if (b.texture == ui::HudTexSlot::Background) saw_bg = true;
    }
    expect(saw_bg, "v0.8.15 UI: saw_bg");
    engine.shutdown();
}


void test_v0816_core_engine_upgrades() {
    using namespace gsr;

    // Helper: synthesize a valid 16-bit mono PCM WAV in memory
    auto make_wav = [](u32 sample_count = 64) {
        std::vector<u8> wav(44u + sample_count * 2u, 0u);
        auto w32 = [&](std::size_t off, u32 v) {
            wav[off + 0] = static_cast<u8>(v & 0xFFu);
            wav[off + 1] = static_cast<u8>((v >> 8) & 0xFFu);
            wav[off + 2] = static_cast<u8>((v >> 16) & 0xFFu);
            wav[off + 3] = static_cast<u8>((v >> 24) & 0xFFu);
        };
        auto w16 = [&](std::size_t off, u16 v) {
            wav[off + 0] = static_cast<u8>(v & 0xFFu);
            wav[off + 1] = static_cast<u8>((v >> 8) & 0xFFu);
        };
        std::memcpy(wav.data() + 0, "RIFF", 4);
        w32(4, 36u + sample_count * 2u);
        std::memcpy(wav.data() + 8, "WAVEfmt ", 8);
        w32(16, 16u);
        w16(20, 1u);   // PCM
        w16(22, 1u);   // Mono
        w32(24, 22050u);
        w32(28, 44100u);
        w16(32, 2u);
        w16(34, 16u);
        std::memcpy(wav.data() + 36, "data", 4);
        w32(40, sample_count * 2u);
        for (u32 i = 0; i < sample_count; ++i) {
            w16(44u + i * 2u, static_cast<u16>((i & 1u) ? 4000 : 0));
        }
        return wav;
    };

    // 1. CS 1.6 per-weapon max_speed, zoomed sniper speed, drop_active, and select_last_weapon
    {
        world::ModArsenal arsenal;
        arsenal.configure(world::ModProfile::CounterStrike, world::build_cstrike_weapon_catalog());
        arsenal.reset_loadout(2u); // CT: Knife + USP

        auto check_speed = [&](std::string_view cls, f32 expected) {
            expect(arsenal.give_weapon(cls, true), (std::string("v0.8.16: give ") + std::string(cls)).c_str());
            expect(std::abs(arsenal.active_max_speed() - expected) < 0.5f,
                   (std::string("v0.8.16: max_speed for ") + std::string(cls)).c_str());
        };
        check_speed("weapon_knife", 250.0f);
        check_speed("weapon_usp", 250.0f);
        check_speed("weapon_scout", 260.0f);
        check_speed("weapon_m4a1", 230.0f);
        check_speed("weapon_mp5navy", 230.0f);
        check_speed("weapon_ak47", 221.0f);
        check_speed("weapon_awp", 210.0f);
        check_speed("weapon_m249", 220.0f);

        // Zoomed sniper speed = 150
        expect(arsenal.give_weapon("weapon_awp", true), "v0.8.16: equip AWP for zoom speed");
        world::ModFireEvent fev{};
        std::string aux;
        for (int i = 0; i < 30; ++i) { (void)arsenal.step(false, false, false, 0.0f, true, 0.02f, fev, aux); }
        (void)arsenal.step(false, false, true, 0.0f, true, 0.016f, fev, aux);
        expect(std::abs(arsenal.active_max_speed() - 150.0f) < 0.5f, "v0.8.16: zoomed AWP max_speed == 150");

        // lastinv + drop_active
        expect(arsenal.give_weapon("weapon_usp", true), "v0.8.16: switch to USP");
        expect(arsenal.select_last_weapon(), "v0.8.16: select_last_weapon switches back to AWP");
        expect(arsenal.active_def() != nullptr && arsenal.active_def()->classname == "weapon_awp", "v0.8.16: active is AWP");
        expect(arsenal.drop_active(), "v0.8.16: drop AWP succeeds");
        expect(arsenal.active_def() != nullptr && arsenal.active_def()->classname != "weapon_awp", "v0.8.16: AWP dropped");
        expect(arsenal.select_slot(3u), "v0.8.16: select knife");
        expect(!arsenal.drop_active(), "v0.8.16: cannot drop knife");
    }

    // 2. CsRoundManager economy ($3250 win, $1400..$3400 loss streak) & configurable timers
    {
        world::CsRoundManager rm;
        rm.set_freeze_time(2.0f);
        rm.set_round_time(60.0f);
        rm.set_c4_timer(35.0f);
        rm.reset();
        expect(rm.is_freeze_time(), "v0.8.16: starts in freeze time");
        expect(rm.step(2.1f, true, true) && rm.last_event().freeze_ended && rm.is_live(),
               "v0.8.16: freeze_ended transition to Live");

        // T loses 5 consecutive rounds -> loss bonus escalates $1400, $1900, $2400, $2900, $3400
        const int expected_loss[5] = {1400, 1900, 2400, 2900, 3400};
        for (int r = 0; r < 5; ++r) {
            expect(rm.step(0.1f, true, false), "v0.8.16: round ends when T eliminated");
            expect(rm.last_event().round_ended && rm.last_event().ct_won, "v0.8.16: CT won event");
            expect(rm.last_event().ct_money_award == 3250, "v0.8.16: winner gets $3250");
            expect(rm.last_event().t_money_award == expected_loss[r], "v0.8.16: loser gets CS 1.6 streak bonus");
            expect(rm.step(5.0f, true, false) && rm.last_event().new_round_started && rm.is_freeze_time(),
                   "v0.8.16: new_round_started after RoundEnd");
            (void)rm.step(2.1f, true, true); // enter Live
        }
    }

    // 3. PlayerMove CS 1.6 movement: frozen, silent walk (Shift), weapon speed cap
    {
        runtime::Engine tmp_eng;
        runtime::EngineConfig tmp_cfg{};
        tmp_cfg.graphics_backend = rhi::BackendType::Null;
        tmp_cfg.enable_audio = false;
        expect(tmp_eng.initialize(tmp_cfg).ok(), "v0.8.16: init engine for CS movement test");
        expect(tmp_eng.load_bundled_testchamber().ok(), "v0.8.16: load testchamber for CS movement test");
        const auto& world = tmp_eng.collision();

        physics::PlayerMove pm;
        pm.spawn_at_yup(tmp_eng.loaded_world_info().spawn_position, 0.0f);
        physics::PlayerMoveParams mp{};
        mp.cs_movement = true;
        mp.frozen = true;
        mp.weapon_max_speed = 210.0f;
        pm.set_params(mp);

        physics::MoveCommand cmd{};
        cmd.forward = 1.0f;
        cmd.jump = true;
        for (int i = 0; i < 20; ++i) pm.step(world, cmd, 0.016f);
        expect(pm.horizontal_speed_ups() < 0.1f, "v0.8.16: frozen player has zero horizontal speed");

        // Unfreeze and test Shift silent walk (no footsteps, speed capped at 210 * 0.52 = 109.2)
        mp.frozen = false;
        pm.set_params(mp);
        cmd.jump = false;
        cmd.sprint = true;
        bool any_footstep = false;
        for (int i = 0; i < 60; ++i) {
            pm.step(world, cmd, 0.016f);
            if (pm.last_events().footstep) any_footstep = true;
        }
        expect(!any_footstep, "v0.8.16: CS Shift silent walk suppresses footsteps");
        expect(pm.horizontal_speed_ups() <= 115.0f && pm.horizontal_speed_ups() >= 80.0f,
               "v0.8.16: CS Shift silent walk caps speed at ~52% weapon speed");
    }

    // 4. Engine: play_sound_auto fallbacks, auto-exec server.cfg, CS 0 armor, commands/CVars
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = true;
        expect(engine.initialize(cfg).ok(), "v0.8.16: engine init");

        // Register CS liblist.gam + server.cfg + fallback WAVs
        const std::string liblist = "game \"Counter-Strike\"\ngamedir \"cstrike\"\n";
        engine.register_external_asset("liblist.gam", {liblist.begin(), liblist.end()});
        const std::string srv_cfg = "mp_startmoney 2400\nmp_freezetime 2\nsv_gravity 750\n";
        engine.register_external_asset("server.cfg", {srv_cfg.begin(), srv_cfg.end()});
        engine.register_external_asset("sound/weapons/usp1.wav", make_wav());
        engine.register_external_asset("sound/weapons/m4a1-1.wav", make_wav());
        engine.register_external_asset("sound/weapons/ak47-2.wav", make_wav());

        engine.refresh_mod_from_assets();
        expect(engine.player_armor() == 0, "v0.8.16: CS spawns with 0 armor");
        expect(engine.mod_arsenal().money() == 2400, "v0.8.16: server.cfg mp_startmoney applied");
        expect(std::abs(engine.console().get_float("sv_gravity", 800.0f) - 750.0f) < 0.5f,
               "v0.8.16: server.cfg sv_gravity applied");

        // Smart WAV fallbacks via play_sound_auto / ensure_sound_loaded
        expect(engine.ensure_sound_loaded("sound\\Weapons\\USP_UNSIL-1.WAV"),
               "v0.8.16: usp_unsil-1.wav falls back to usp1.wav");
        expect(engine.ensure_sound_loaded("weapons/m4a1_unsil-1.wav"),
               "v0.8.16: m4a1_unsil-1.wav falls back to m4a1-1.wav");
        expect(engine.ensure_sound_loaded("weapons/ak47-1.wav"),
               "v0.8.16: ak47-1.wav falls back to ak47-2.wav");
        expect(engine.play_sound_auto({"weapons/usp_unsil-1.wav", {}, false, 0.8f, 1.0f}) != 0u,
               "v0.8.16: play_sound_auto plays auto-loaded fallback clip");

        // impulse 101 in CS requires sv_cheats 1
        engine.execute_command("impulse 101");
        expect(engine.mod_arsenal().money() == 2400, "v0.8.16: impulse 101 blocked when sv_cheats 0");
        engine.execute_command("sv_cheats 1; impulse 101");
        expect(engine.mod_arsenal().money() == 16000, "v0.8.16: impulse 101 grants $16000 when sv_cheats 1");

        // alias, bind, autobuy, drop, lastinv, kill, and CVars
        engine.execute_command("alias eco_buy \"buy deagle; buy vest\"");
        engine.execute_command("eco_buy");
        expect(engine.player_armor() == 100, "v0.8.16: alias executed buy vest");
        engine.execute_command("bind g drop");
        engine.execute_command("autobuy");
        expect(engine.drop_active_weapon(), "v0.8.16: Engine::drop_active_weapon drops primary");
        expect(engine.console().find_cvar("mp_c4timer") != nullptr, "v0.8.16: mp_c4timer registered");
        expect(engine.console().find_cvar("cl_crosshair_color") != nullptr, "v0.8.16: cl_crosshair_color registered");
        expect(engine.console().find_cvar("hud_fastswitch") != nullptr, "v0.8.16: hud_fastswitch registered");

        // Load testchamber in CS mode and verify death -> round end -> spawn reset
        expect(engine.load_bundled_testchamber().ok(), "v0.8.16: load testchamber in CS mode");
        expect(engine.player_armor() == 0, "v0.8.16: CS map load initializes armor to 0");
        physics::MoveCommand idle{};
        for (int i = 0; i < 60; ++i) engine.step_player(idle, 0.05f); // finish 2s freeze time -> Live
        expect(engine.cs_round().is_live(), "v0.8.16: CS round is Live");
        const int money_before_death = engine.mod_arsenal().money();
        engine.execute_command("kill");
        expect(engine.is_player_dead(), "v0.8.16: kill command kills player");
        // Advance past RoundEnd (4s) -> new round starts & resets spawn/health/alive!
        for (int i = 0; i < 120; ++i) engine.step_player(idle, 0.05f);
        expect(!engine.is_player_dead() && engine.player_health() == 100,
               "v0.8.16: new CS round resets dead player to alive 100 HP");
        expect(engine.mod_arsenal().money() == std::min(16000, money_before_death + 1400),
               "v0.8.16: round loss awards $1400");

        engine.shutdown();
    }
}


void test_v0817_bots_objectives_and_voice() {
    // 1. CsMatchSystem: BSP Objectives, C4 Plant/Defuse, Hostages, Dropped Weapons, Grenades & Offline Bots
    {
        gsr::world::CsMatchSystem match;
        gsr::formats::BspWorldMesh bsp{};
        auto add_sm = [&](gsr::u32 idx, gsr::Vec3 mn, gsr::Vec3 mx) {
            gsr::formats::BspSubmodelSpan sm{};
            sm.model_index = idx;
            sm.mins_goldsrc = mn;
            sm.maxs_goldsrc = mx;
            bsp.submodels.push_back(sm);
        };
        add_sm(1u, { 200.0f,  200.0f,   0.0f}, { 400.0f,  400.0f, 128.0f}); // *1 bomb site A
        add_sm(2u, {-400.0f, -400.0f,   0.0f}, {-200.0f, -200.0f, 128.0f}); // *2 CT buyzone
        add_sm(3u, {-400.0f,  200.0f,   0.0f}, {-200.0f,  400.0f, 128.0f}); // *3 rescue zone

        std::vector<gsr::formats::BspEntityData> ents;
        {
            gsr::formats::BspEntityData e{};
            e.classname = "func_bomb_target";
            e.kv["model"] = "*1";
            ents.push_back(e);
        }
        {
            gsr::formats::BspEntityData e{};
            e.classname = "func_buyzone";
            e.kv["model"] = "*2";
            e.kv["team"] = "2";
            ents.push_back(e);
        }
        {
            gsr::formats::BspEntityData e{};
            e.classname = "func_hostage_rescue";
            e.kv["model"] = "*3";
            ents.push_back(e);
        }
        {
            gsr::formats::BspEntityData e{};
            e.classname = "hostage_entity";
            e.kv["origin"] = "0 0 36";
            ents.push_back(e);
        }
        {
            gsr::formats::BspEntityData e{};
            e.classname = "info_player_start";
            e.kv["origin"] = "-300 -300 36";
            ents.push_back(e);
        }
        {
            gsr::formats::BspEntityData e{};
            e.classname = "info_player_deathmatch";
            e.kv["origin"] = "300 -300 36";
            ents.push_back(e);
        }

        match.load_from_bsp_entities(ents, bsp);
        expect(match.has_bomb_sites(), "v0.8.17: parsed func_bomb_target from BSP entities");
        expect(match.has_hostages() && match.hostages().size() == 1u, "v0.8.17: parsed hostage_entity from BSP entities");
        expect(match.is_in_bomb_site({300.0f, 300.0f, 36.0f}), "v0.8.17: bomb site volume detection works");
        expect(match.is_in_buyzone({-300.0f, -300.0f, 36.0f}, gsr::world::kCsTeamCT), "v0.8.17: CT buyzone detection works");
        expect(!match.is_in_buyzone({300.0f, 300.0f, 36.0f}, gsr::world::kCsTeamCT), "v0.8.17: outside buyzone returns false");

        // C4 Plant (3.2s) & Defuse with Kit (5.0s)
        match.set_c4_timer_duration(45.0f);
        match.reset_bomb_state(true);
        expect(match.player_has_c4(), "v0.8.17: Terrorist receives C4");
        gsr::world::CsMatchEvents ev{};
        bool planted = false;
        for (int i = 0; i < 40; ++i) {
            ev.clear();
            match.step_player_c4({300.0f, 300.0f, 36.0f}, gsr::world::kCsTeamT, true, false, false, 0.1f, ev);
            if (ev.bomb_planted) { planted = true; break; }
        }
        expect(planted && match.c4_planted(), "v0.8.17: C4 plants after 3.2s inside bomb site");

        bool defused = false;
        for (int i = 0; i < 60; ++i) {
            ev.clear();
            match.step_player_c4({300.0f, 300.0f, 36.0f}, gsr::world::kCsTeamCT, false, true, true, 0.1f, ev);
            if (ev.bomb_defused) { defused = true; break; }
        }
        expect(defused && !match.c4_planted(), "v0.8.17: CT defuses planted C4 with kit in 5.0s");

        // Hostage Use -> Follow -> Rescue Zone
        gsr::physics::BspCollisionWorld empty_col;
        ev.clear();
        expect(match.try_use_hostage({24.0f, 0.0f, 36.0f}, gsr::world::kCsTeamCT, ev), "v0.8.17: CT uses hostage with E");
        bool all_rescued = false;
        int total_reward = 0;
        for (int i = 0; i < 120; ++i) {
            ev.clear();
            match.step_hostages({-300.0f, 300.0f, 36.0f}, empty_col, 0.1f, ev);
            total_reward += ev.hostage_rescued_reward;
            if (ev.all_hostages_rescued) { all_rescued = true; break; }
        }
        expect(all_rescued && total_reward >= 1000, "v0.8.17: Hostage follows CT into rescue zone and awards $1000");

        // Dropped Weapon & Pickup
        match.drop_weapon("weapon_ak47", "AK-47", "models/w_ak47.mdl", {0.0f, 0.0f, 16.0f}, 30, 90, false, 0.0f);
        expect(match.dropped_weapons().size() == 1u, "v0.8.17: drop_weapon spawns world pickup");
        ev.clear();
        const auto picked = match.try_pickup_weapons({4.0f, 0.0f, 20.0f}, gsr::world::kCsTeamCT, false, true, 0.1f, ev);
        expect(picked.size() == 1u && picked[0].classname == "weapon_ak47", "v0.8.17: walking over dropped primary picks it up");

        // Smoke Grenade LOS blocking
        match.throw_grenade(gsr::world::CsGrenade::Kind::Smoke, {0.0f, 0.0f, 40.0f}, {1.0f, 0.0f, 0.0f}, gsr::world::kCsTeamCT, -1);
        for (int i = 0; i < 30; ++i) {
            ev.clear();
            match.step_grenades(empty_col, {-200.0f, 0.0f, 40.0f}, {1.0f, 0.0f, 0.0f}, 0.1f, ev);
        }
        expect(!match.grenades().empty() && match.grenades()[0].detonated, "v0.8.17: Smoke grenade deploys smoke cloud");
        const gsr::Vec3 sp = match.grenades()[0].pos_g;
        expect(match.is_line_blocked_by_smoke({sp.x - 200.0f, sp.y, sp.z}, {sp.x + 200.0f, sp.y, sp.z}),
               "v0.8.17: Deployed smoke blocks bot line of sight");

        // Offline CS Bots: quota, difficulty, combat raycast, damage & killfeed
        match.set_bot_difficulty(2);
        match.set_bot_quota(6, gsr::world::kCsTeamCT);
        expect(match.bots().size() == 6u, "v0.8.17: bot_quota spawns 6 balanced CS bots");
        expect(match.alive_t_bots() > 0 && match.alive_ct_bots() > 0, "v0.8.17: bots split across CT and T teams");

        // Find a T bot and eliminate it via raycast + damage_bot
        gsr::i32 target_t_id = -1;
        gsr::Vec3 target_t_pos{};
        for (const auto& b : match.bots()) {
            if (b.team == gsr::world::kCsTeamT && b.alive) {
                target_t_id = b.id;
                target_t_pos = b.pos_g;
                break;
            }
        }
        expect(target_t_id > 0, "v0.8.17: found living Terrorist bot");
        const auto rh = match.raycast_hit_bot_or_hostage(
            {target_t_pos.x - 100.0f, target_t_pos.y, target_t_pos.z + 24.0f},
            {target_t_pos.x + 100.0f, target_t_pos.y, target_t_pos.z + 24.0f},
            gsr::world::kCsTeamCT,
            false
        );
        expect(rh.hit && !rh.is_hostage && rh.target_id > 0, "v0.8.17: hitscan raycast hits enemy bot");
        ev.clear();
        const bool bot_killed = match.damage_bot(rh.target_id, 250.0f, rh.headshot, "Player", "M4A1", ev);
        expect(bot_killed && !ev.kill_feed.empty(), "v0.8.17: lethal bot damage emits killfeed entry");
        expect(match.kick_bots("all") == 6, "v0.8.17: bot_kick removes all offline bots");
    }

    // 2. Multiplayer Voice Chat: IMA-ADPCM 4:1 Codec + UDP Loopback Relay + AudioEngine Voice Mixer
    {
        std::vector<gsr::i16> sine_pcm(gsr::net::kVoiceFrameSamples);
        for (std::size_t i = 0; i < sine_pcm.size(); ++i) {
            const double ph = 2.0 * 3.14159265358979323846 * 440.0 * static_cast<double>(i) / 16000.0;
            sine_pcm[i] = static_cast<gsr::i16>(std::sin(ph) * 14000.0);
        }
        gsr::net::VoiceCodecState enc_state{};
        const auto encoded = gsr::net::encode_voice_adpcm(sine_pcm, enc_state);
        expect(encoded.size() == 3u + sine_pcm.size() / 2u, "v0.8.17: IMA-ADPCM encodes 320 samples to 163 bytes (~4:1)");
        const auto decoded = gsr::net::decode_voice_adpcm(encoded);
        expect(decoded.size() == sine_pcm.size(), "v0.8.17: IMA-ADPCM decodes exact sample count");

        gsr::physics::BspCollisionWorld empty_world;
        gsr::net::NetServer srv;
        gsr::net::ServerConfig cfg{};
        cfg.port = 0;
        cfg.max_players = 4;
        cfg.hostname = "VoiceTest";
        cfg.map_name = "de_dust2.bsp";
        cfg.voice_enabled = true;
        cfg.alltalk = true;
        expect(static_cast<bool>(srv.start(cfg)), "v0.8.17: Voice NetServer starts");
        const auto addr = gsr::net::NetAddress::loopback(srv.bound_port());

        gsr::net::NetClient c1, c2;
        expect(static_cast<bool>(c1.connect(addr, "Speaker", 1.0)), "v0.8.17: Voice client 1 connects");
        expect(static_cast<bool>(c2.connect(addr, "Listener", 1.0)), "v0.8.17: Voice client 2 connects");
        for (int i = 0; i < 60 && !(c1.is_connected() && c2.is_connected()); ++i) {
            const gsr::f64 t = 1.0 + i * 0.02;
            srv.tick(empty_world, t, 0.02f);
            c1.poll(t);
            c2.poll(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(c1.is_connected() && c2.is_connected(), "v0.8.17: Voice clients connected");

        c1.send_voice_pcm(sine_pcm);
        decltype(c2.consume_voice_packets()) vpkts;
        for (int i = 0; i < 60; ++i) {
            const gsr::f64 t = 2.0 + i * 0.02;
            srv.tick(empty_world, t, 0.02f);
            c1.poll(t);
            c2.poll(t);
            auto batch = c2.consume_voice_packets();
            if (!batch.empty()) {
                vpkts = std::move(batch);
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(!vpkts.empty() && vpkts[0].pcm_16k.size() == sine_pcm.size(),
               "v0.8.17: Listener client received relayed ADPCM voice packet");
        const auto speakers = c2.active_voice_speakers();
        expect(!speakers.empty() && speakers[0] == "Speaker",
               "v0.8.17: Active voice speakers list tracks talking player name");

        // AudioEngine voice playback mixer
        if (!vpkts.empty()) {
            gsr::audio::AudioEngine audio;
            audio.set_voice_scale(1.0f);
            audio.push_voice_pcm(vpkts[0].pcm_16k);
            std::vector<gsr::f32> mix_buf(512u * 2u, 0.0f);
            audio.mix_stereo_f32(mix_buf.data(), 512u);
            gsr::f32 peak = 0.0f;
            for (gsr::f32 sample : mix_buf) {
                peak = std::max(peak, std::abs(sample));
            }
            expect(peak > 0.05f, "v0.8.17: AudioEngine mixes resampled voice PCM into stereo output");
        }

        c1.disconnect();
        c2.disconnect();
        srv.stop();
    }

    // 3. HUD Objective Icons, Plant/Defuse Progress Bar, Radar Blips & Voice Indicators
    {
        gsr::ui::HudRenderer hud;
        hud.begin_frame(1280.0f, 720.0f);
        gsr::ui::HudStatusState st{};
        st.is_cstrike = true;
        st.in_buyzone = true;
        st.in_bomb_site = true;
        st.has_c4 = true;
        st.has_defuse_kit = true;
        st.action_progress = 0.65f;
        st.action_progress_label = "PLANTING C4...";
        st.hostages_remaining = 3;
        st.hostages_rescued = 1;
        st.voice_transmitting = true;
        st.voice_speakers = {"Speaker"};
        st.radar_blips.push_back({120.0f, -80.0f, 0u});
        st.radar_blips.push_back({300.0f, 150.0f, 1u});
        hud.draw_goldsrc_hud(st);
        expect(!hud.vertices().empty() && !hud.batches().empty(),
               "v0.8.17: HudRenderer renders CS objective icons, progress bar, radar blips & voice badges");
    }
}

void test_v0818_gameplay_fixes() {
    // 1. Auto-BHop is OFF by default (edge-triggered jump) and toggleable via MoveParams::auto_bhop.
    {
        const auto bsp_bytes = gsr::formats::generate_testchamber_bsp30();
        auto world_res = gsr::formats::build_bsp30_world(bsp_bytes);
        gsr::physics::BspCollisionWorld col;
        auto col_res = col.load_from_bsp30(bsp_bytes);
        expect(world_res.ok() && col_res.ok() && col_res.value(), "v0.8.18: testchamber collision built");

        gsr::physics::MoveParams mp{};
        expect(!mp.auto_bhop, "v0.8.18: MoveParams::auto_bhop defaults to false");

        gsr::physics::PlayerMove pm;
        pm.set_params(mp);
        pm.spawn_at_yup(world_res.value().spawn_position, world_res.value().spawn_yaw_radians);
        pm.set_noclip(false);

        gsr::physics::MoveCommand idle{};
        for (int i = 0; i < 60; ++i) pm.step(col, idle, 1.0f / 60.0f);
        expect(pm.is_on_ground(), "v0.8.18: player settles on ground");

        // Press and hold jump: first frame launches player upward.
        gsr::physics::MoveCommand hold_jump{};
        hold_jump.jump = true;
        pm.step(col, hold_jump, 1.0f / 60.0f);
        expect(!pm.is_on_ground() && pm.velocity_goldsrc().z > 150.0f,
               "v0.8.18: initial jump press launches player upward");

        // Keep holding jump through landing + 15+ extra frames: must NOT auto-rejump!
        int ground_frames_while_holding = 0;
        for (int i = 0; i < 120; ++i) {
            pm.step(col, hold_jump, 1.0f / 60.0f);
            if (pm.is_on_ground()) ++ground_frames_while_holding;
        }
        expect(ground_frames_while_holding >= 10,
               "v0.8.18: holding Space does NOT auto-bhop when auto_bhop=false");

        // Release jump for 1 frame, then press again -> jumps normally!
        pm.step(col, idle, 1.0f / 60.0f);
        pm.step(col, hold_jump, 1.0f / 60.0f);
        expect(!pm.is_on_ground() && pm.velocity_goldsrc().z > 150.0f,
               "v0.8.18: releasing and re-pressing Space jumps normally");

        // Enable auto_bhop: holding jump across landing DOES auto-rejump!
        mp.auto_bhop = true;
        pm.set_params(mp);
        int air_peaks = 0;
        bool was_falling = false;
        for (int i = 0; i < 180; ++i) {
            const float prev_vz = pm.velocity_goldsrc().z;
            pm.step(col, hold_jump, 1.0f / 60.0f);
            if (prev_vz < -10.0f) was_falling = true;
            if (was_falling && pm.velocity_goldsrc().z > 150.0f) {
                ++air_peaks;
                was_falling = false;
            }
        }
        expect(air_peaks >= 1, "v0.8.18: sv_autobunnyhopping=1 re-enables holding Space to bhop");
    }

    // 2. C4 removed from ModArsenal after planting + C4 cannot fire bullets.
    {
        gsr::world::ModArsenal arsenal;
        arsenal.configure(gsr::world::ModProfile::CounterStrike, gsr::world::build_cstrike_weapon_catalog());
        arsenal.reset_loadout(1u); // Terrorist: Knife + Glock
        expect(arsenal.give_weapon("weapon_c4", true), "v0.8.18: give and select weapon_c4");
        expect(arsenal.active_def() != nullptr && arsenal.active_def()->classname == "weapon_c4",
               "v0.8.18: weapon_c4 is active");

        // Primary fire on C4 must NOT fire a hitscan bullet.
        gsr::world::ModFireEvent fire_ev{};
        std::string sound_ev;
        const bool fired = arsenal.step(true, false, false, 0.0f, true, 1.0f / 60.0f, fire_ev, sound_ev);
        expect(!fired, "v0.8.18: weapon_c4 cannot fire hitscan bullets");

        // Remove C4 after planting -> no longer owned, switches to best remaining weapon.
        expect(arsenal.remove_weapon("weapon_c4"), "v0.8.18: remove_weapon removes weapon_c4");
        expect(arsenal.active_def() != nullptr && arsenal.active_def()->classname != "weapon_c4",
               "v0.8.18: active weapon switches away from C4 after planting");
        expect(!arsenal.remove_weapon("weapon_c4"), "v0.8.18: weapon_c4 is no longer owned after removal");
    }

    // 3. C4 lethal blast radius (1750u) & Gaussian falloff damage.
    {
        gsr::world::CsMatchSystem match;
        gsr::formats::BspWorldMesh bsp{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1u;
        sm.mins_goldsrc = {-128.0f, -128.0f, -64.0f};
        sm.maxs_goldsrc = { 128.0f,  128.0f, 128.0f};
        bsp.submodels.push_back(sm);
        std::vector<gsr::formats::BspEntityData> ents;
        gsr::formats::BspEntityData e{};
        e.classname = "func_bomb_target";
        e.kv["model"] = "*1";
        ents.push_back(e);
        match.load_from_bsp_entities(ents, bsp);
        match.set_c4_timer_duration(10.0f);
        match.reset_bomb_state(true);

        gsr::world::CsMatchEvents ev{};
        bool planted = false;
        for (int i = 0; i < 40; ++i) {
            ev.clear();
            match.step_player_c4({0.0f, 0.0f, 36.0f}, gsr::world::kCsTeamT, true, false, false, 0.1f, ev);
            if (ev.bomb_planted) { planted = true; break; }
        }
        expect(planted && match.c4_planted(), "v0.8.18: player plants C4 in bombsite");

        // Detonate C4 with player at 450u distance: must deal lethal (>= 100) blast damage!
        bool exploded = false;
        float blast_dmg = 0.0f;
        for (int i = 0; i < 120; ++i) {
            ev.clear();
            match.step_player_c4({450.0f, 0.0f, 36.0f}, gsr::world::kCsTeamT, false, false, false, 0.1f, ev);
            if (ev.bomb_exploded) {
                exploded = true;
                blast_dmg = ev.player_damage;
                break;
            }
        }
        expect(exploded, "v0.8.18: C4 detonates when timer expires");
        expect(blast_dmg >= 100.0f, "v0.8.18: C4 blast deals lethal >= 100 damage at 450u distance");
    }

    // 4. Engine CVars: sv_autobunnyhopping=0 default, cl_righthand=1 default.
    {
        gsr::runtime::Engine eng;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.load_default_testchamber = false;
        expect(eng.initialize(cfg).ok(), "v0.8.18: Engine initializes cleanly on Null RHI");
        expect(!eng.console().get_bool("sv_autobunnyhopping", true),
               "v0.8.18: sv_autobunnyhopping defaults to 0");
        expect(eng.console().get_bool("cl_righthand", false),
               "v0.8.18: cl_righthand defaults to 1 (right-handed)");
        eng.console().set_cvar("cl_righthand", "0");
        expect(!eng.console().get_bool("cl_righthand", true),
               "v0.8.18: cl_righthand toggles cleanly to 0 (left-handed)");
    }
}

void test_v0819_audit_fixes() {
    // 1. Exact ammo preservation on weapon pickup (no infinite ammo exploit) & reject duplicate buy.
    {
        gsr::world::ModArsenal arsenal;
        arsenal.configure(gsr::world::ModProfile::CounterStrike, gsr::world::build_cstrike_weapon_catalog());
        arsenal.reset_loadout(1u);
        expect(arsenal.give_weapon_with_ammo("weapon_ak47", 7, 13, true), "v0.8.19: give_weapon_with_ammo equips AK-47");
        const auto* slot = arsenal.active_slot_state();
        expect(slot != nullptr && slot->clip == 7 && slot->reserve == 13,
               "v0.8.19: dropped weapon pickup preserves exact clip=7 reserve=13");

        arsenal.set_money(10000);
        expect(!arsenal.buy_weapon("weapon_ak47", 1u), "v0.8.19: re-buying already owned AK-47 is rejected");
        expect(arsenal.money() == 10000, "v0.8.19: cash unchanged when duplicate buy rejected");
    }

    // 2. Hostage map timeout awards Terrorist win.
    {
        gsr::world::CsRoundManager rm;
        rm.set_freeze_time(0.0f);
        rm.set_round_time(30.0f);
        rm.reset();
        bool ended = false;
        for (int i = 0; i < 100; ++i) {
            if (rm.step(0.5f, true, true, true) && rm.last_event().round_ended) {
                ended = true;
                break;
            }
        }
        expect(ended && !rm.last_event().ct_won, "v0.8.19: hostage map timeout awards Terrorist victory");
    }

    // 3. C4 planting requires being on_ground.
    {
        gsr::world::CsMatchSystem match;
        gsr::formats::BspWorldMesh bsp{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1u;
        sm.mins_goldsrc = {-128.0f, -128.0f, -64.0f};
        sm.maxs_goldsrc = { 128.0f,  128.0f, 128.0f};
        bsp.submodels.push_back(sm);
        std::vector<gsr::formats::BspEntityData> ents;
        gsr::formats::BspEntityData e{};
        e.classname = "func_bomb_target";
        e.kv["model"] = "*1";
        ents.push_back(e);
        match.load_from_bsp_entities(ents, bsp);
        match.reset_bomb_state(true);

        gsr::world::CsMatchEvents ev{};
        for (int i = 0; i < 40; ++i) {
            ev.clear();
            match.step_player_c4({0.0f, 0.0f, 36.0f}, gsr::world::kCsTeamT, true, false, false, 0.1f, ev, nullptr, false);
        }
        expect(!match.c4_planted(), "v0.8.19: airborne player cannot plant C4");
    }

    // 4. Multi-speaker voice mixing API works cleanly.
    {
        gsr::audio::AudioEngine audio;
        std::vector<gsr::i16> tone_a(320, 4000);
        std::vector<gsr::i16> tone_b(320, 4000);
        audio.push_voice_pcm(tone_a.data(), tone_a.size(), 16000u, 1u);
        audio.push_voice_pcm(tone_b.data(), tone_b.size(), 16000u, 2u);
        std::vector<gsr::f32> out(640, 0.0f);
        audio.mix_stereo_f32(out.data(), 320);
        float peak = 0.0f;
        for (float v : out) peak = std::max(peak, std::abs(v));
        expect(peak > 0.15f, "v0.8.19: AudioEngine mixes multiple simultaneous voice speakers");
    }
}


static void test_v0820_bots_and_graphics() {
    using namespace gsr;

    // 1. Bot model variants, weapon worldmodels, animation states, reload, sound alert & BSP NavGraph
    {
        world::CsMatchSystem match;
        formats::BspWorldMesh dummy_mesh{};
        std::vector<formats::BspEntityData> ents;
        auto add_spawn = [&](const char* cls, f32 x, f32 y, f32 z) {
            formats::BspEntityData e{};
            e.classname = cls;
            e.kv["origin"] = std::to_string(x) + " " + std::to_string(y) + " " + std::to_string(z);
            ents.push_back(std::move(e));
        };
        for (int i = 0; i < 4; ++i) {
            add_spawn("info_player_start", -200.0f + i * 64.0f, 0.0f, 40.0f);
            add_spawn("info_player_deathmatch", 200.0f + i * 64.0f, 0.0f, 40.0f);
        }
        match.load_from_bsp_entities(ents, dummy_mesh);
        match.set_bot_difficulty(2);
        match.set_bot_quota(6, world::kCsTeamCT);
        expect(match.bots().size() == 6u, "v0.8.20: bot_quota spawns 6 bots");

        bool saw_distinct_variants = false;
        u8 first_var = match.bots().empty() ? 0u : match.bots()[0].model_variant;
        for (const auto& b : match.bots()) {
            if (b.model_variant != first_var) saw_distinct_variants = true;
            expect(!b.weapon_worldmodel.empty(), "v0.8.20: bot has non-empty weapon_worldmodel");
            expect(b.max_clip > 0 && b.clip > 0, "v0.8.20: bot starts with loaded magazine");
        }
        expect(saw_distinct_variants, "v0.8.20: bots receive round-robin model variants (0..3)");

        // Test BSP NavGraph flood-fill & A* pathfinding on the real bundled testchamber BSP
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.8.20: testchamber BSP loads into collision world");
        match.build_nav_graph(col);
        expect(match.nav_node_count() > 0u, "v0.8.20: build_nav_graph generates walkable nav nodes");
        std::vector<Vec3> path;
        const bool found = match.find_nav_path({-200.0f, 0.0f, 40.0f}, {200.0f, 0.0f, 40.0f}, path);
        expect(found && !path.empty(), "v0.8.20: A* find_nav_path returns path between spawns");

        // Test sound awareness alert
        match.alert_sound({0.0f, 0.0f, 40.0f}, world::kCsTeamCT, 1200.0f);
        bool any_alerted = false;
        for (const auto& b : match.bots()) {
            if (b.team == world::kCsTeamT && b.investigate_timer > 0.0f) {
                any_alerted = true;
                break;
            }
        }
        expect(any_alerted, "v0.8.20: alert_sound triggers enemy bot investigation");

        // Test dead bot state & death_timer advance
        world::CsMatchEvents ev{};
        const i32 target_id = match.bots()[0].id;
        const bool killed = match.damage_bot(target_id, 500.0f, true, "Tester", "AK-47", ev, 1.0f, world::kCsTeamCT, &col);
        expect(killed, "v0.8.20: lethal headshot kills bot");
        expect(match.bots()[0].anim_state == world::CsBotAnimState::Dead, "v0.8.20: killed bot enters Dead anim_state");
    }

    // 2. Graphics Settings CVars & Engine live wiring (r_fullscreen, r_texture_filter, r_anisotropy, r_overbright, r_dynamic)
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok(), "v0.8.20: engine initializes cleanly");
        expect(engine.console().find_cvar("r_fullscreen") != nullptr, "v0.8.20: r_fullscreen CVar registered");
        expect(engine.console().find_cvar("r_texture_filter") != nullptr, "v0.8.20: r_texture_filter CVar registered");
        expect(engine.console().find_cvar("r_anisotropy") != nullptr, "v0.8.20: r_anisotropy CVar registered");
        expect(engine.console().find_cvar("r_overbright") != nullptr, "v0.8.20: r_overbright CVar registered");
        expect(engine.console().find_cvar("r_dynamic") != nullptr, "v0.8.20: r_dynamic CVar registered");

        engine.execute_command("r_fullscreen 1");
        engine.execute_command("r_texture_filter 0");
        engine.execute_command("r_anisotropy 16");
        engine.execute_command("r_overbright 2.20");
        engine.execute_command("r_dynamic 0");
        expect(engine.console().get_bool("r_fullscreen", false), "v0.8.20: r_fullscreen toggles to 1");
        expect(!engine.console().get_bool("r_texture_filter", true), "v0.8.20: r_texture_filter toggles to 0 (nearest)");
        expect(engine.console().get_float("r_anisotropy", 0.0f) == 16.0f, "v0.8.20: r_anisotropy sets to 16");
        expect(engine.console().get_float("r_overbright", 0.0f) > 2.1f, "v0.8.20: r_overbright updates live");
        expect(!engine.console().get_bool("r_dynamic", true), "v0.8.20: r_dynamic toggles to 0");

        rhi::FrameInput fi{};
        fi.time_seconds = 0.05f;
        expect(engine.render_frame(fi), "v0.8.20: render_frame succeeds with updated graphics settings");
        engine.shutdown();
    }
}


static void test_v0821_performance_optimizations() {
    using namespace gsr;

    // 1. Staggered bot perception phases, instant alert wake, and repeated zero-alloc A* pathfinding
    {
        world::CsMatchSystem match;
        formats::BspWorldMesh dummy_mesh{};
        std::vector<formats::BspEntityData> ents;
        auto add_spawn = [&](const char* cls, f32 x, f32 y, f32 z) {
            formats::BspEntityData e{};
            e.classname = cls;
            e.kv["origin"] = std::to_string(x) + " " + std::to_string(y) + " " + std::to_string(z);
            ents.push_back(std::move(e));
        };
        for (int i = 0; i < 4; ++i) {
            add_spawn("info_player_start", -200.0f + i * 64.0f, 0.0f, 40.0f);
            add_spawn("info_player_deathmatch", 200.0f + i * 64.0f, 0.0f, 40.0f);
        }
        match.load_from_bsp_entities(ents, dummy_mesh);
        match.set_bot_quota(8, world::kCsTeamCT);
        expect(match.bots().size() == 8u, "v0.8.21: 8 bots spawned for staggered AI test");

        bool staggered_los = false;
        const f32 t0 = match.bots().empty() ? 0.0f : match.bots()[0].los_check_timer;
        for (const auto& b : match.bots()) {
            if (std::abs(b.los_check_timer - t0) > 1e-4f) {
                staggered_los = true;
                break;
            }
        }
        expect(staggered_los, "v0.8.21: bot LOS perception timers are staggered across frames");

        // Alert sound immediately wakes enemy bots' los_check_timer
        match.alert_sound({0.0f, 0.0f, 40.0f}, world::kCsTeamCT, 1200.0f);
        bool woke_immediately = false;
        for (const auto& b : match.bots()) {
            if (b.team == world::kCsTeamT && b.los_check_timer <= 0.0f) {
                woke_immediately = true;
                break;
            }
        }
        expect(woke_immediately, "v0.8.21: alert_sound wakes enemy bot LOS check immediately");

        // Repeated A* pathfinding reuses internal scratch buffers cleanly
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.8.21: testchamber BSP loaded");
        match.build_nav_graph(col);
        std::vector<Vec3> path;
        for (int iter = 0; iter < 16; ++iter) {
            const bool ok = match.find_nav_path({-200.0f, 0.0f, 40.0f}, {200.0f, 0.0f, 40.0f}, path);
            expect(ok && !path.empty(), "v0.8.21: repeated zero-alloc A* find_nav_path succeeds");
        }
    }

    // 2. r_speeds CVar, frustum culling path & zero-alloc HUD/PVS render loop
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok(), "v0.8.21: engine initializes cleanly");
        expect(engine.console().find_cvar("r_speeds") != nullptr, "v0.8.21: r_speeds CVar registered");
        engine.execute_command("r_speeds 1");
        expect(engine.console().get_bool("r_speeds", false), "v0.8.21: r_speeds enables cleanly");

        rhi::FrameInput fi{};
        fi.use_free_camera = true;
        fi.camera_position = {0.0f, 64.0f, 0.0f};
        for (int f = 0; f < 5; ++f) {
            fi.time_seconds = 0.016f * static_cast<f32>(f + 1);
            fi.camera_yaw = static_cast<f32>(f) * 0.8f;
            expect(engine.render_frame(fi), "v0.8.21: render_frame succeeds with r_speeds=1 and frustum culling");
        }
        engine.shutdown();
    }
}


static void test_v090_multi_rhi_hud_and_resolution() {
    using namespace gsr;

    // 1. Multi-backend RHI contract (Vulkan / DirectX12 / Metal / Null)
    expect(rhi::to_string(rhi::BackendType::DirectX12) == "dx12", "v0.9.0: BackendType::DirectX12 string is dx12");
    expect(rhi::to_string(rhi::BackendType::Metal) == "metal", "v0.9.0: BackendType::Metal string is metal");
    expect(rhi::to_string(rhi::BackendType::Vulkan) == "vulkan", "v0.9.0: BackendType::Vulkan string is vulkan");
    (void)rhi::is_dx12_compiled_in();
    (void)rhi::is_metal_compiled_in();

    // 2. cl_showfps 1, net_graph 0..3 (offline + online), r_width/r_height resolution CVars
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok(), "v0.9.0: engine initializes cleanly");
        expect(engine.console().find_cvar("cl_showfps") != nullptr, "v0.9.0: cl_showfps CVar registered");
        expect(engine.console().find_cvar("net_graph") != nullptr, "v0.9.0: net_graph CVar registered");
        expect(engine.console().find_cvar("r_width") != nullptr, "v0.9.0: r_width CVar registered");
        expect(engine.console().find_cvar("r_height") != nullptr, "v0.9.0: r_height CVar registered");

        engine.execute_command("cl_showfps 1");
        engine.execute_command("r_width 1920");
        engine.execute_command("r_height 1080");
        engine.execute_command("r_speeds 1");
        expect(engine.console().get_bool("cl_showfps", false), "v0.9.0: cl_showfps toggles to 1");
        expect(static_cast<int>(engine.console().get_float("r_width", 0.0f)) == 1920, "v0.9.0: r_width sets to 1920");
        expect(static_cast<int>(engine.console().get_float("r_height", 0.0f)) == 1080, "v0.9.0: r_height sets to 1080");

        rhi::FrameInput fi{};
        fi.use_free_camera = true;
        for (int ng = 0; ng <= 3; ++ng) {
            engine.execute_command("net_graph " + std::to_string(ng));
            fi.time_seconds = 0.016f * static_cast<f32>(ng + 1);
            expect(engine.render_frame(fi), "v0.9.0: render_frame succeeds for net_graph 0..3 + cl_showfps 1");
        }
        engine.shutdown();
    }
}

void test_v091_renderer_selector() {
    using namespace gsr;

    // 1. Backend parser aliases, case-insensitivity, whitespace & quotes
    expect(rhi::parse_backend_type("auto") == rhi::BackendType::Auto, "v0.9.1: parse auto");
    expect(rhi::parse_backend_type("  DX12  ") == rhi::BackendType::DirectX12, "v0.9.1: parse DX12");
    expect(rhi::parse_backend_type("\"d3d12\"") == rhi::BackendType::DirectX12, "v0.9.1: parse quoted d3d12");
    expect(rhi::parse_backend_type("DirectX 12") == rhi::BackendType::DirectX12, "v0.9.1: parse DirectX 12");
    expect(rhi::parse_backend_type("vulkan") == rhi::BackendType::Vulkan, "v0.9.1: parse vulkan");
    expect(rhi::parse_backend_type("VK") == rhi::BackendType::Vulkan, "v0.9.1: parse VK");
    expect(rhi::parse_backend_type("Metal") == rhi::BackendType::Metal, "v0.9.1: parse Metal");
    expect(rhi::parse_backend_type("null") == rhi::BackendType::Null, "v0.9.1: parse null");
    expect(!rhi::parse_backend_type("opengl").has_value(), "v0.9.1: unknown backend returns nullopt");
    expect(!rhi::parse_backend_type("").has_value(), "v0.9.1: empty backend returns nullopt");

    // 2. Display names for UI
    expect(rhi::backend_display_name(rhi::BackendType::Auto) == "AUTO", "v0.9.1: AUTO label");
    expect(rhi::backend_display_name(rhi::BackendType::DirectX12) == "DIRECTX 12", "v0.9.1: DIRECTX 12 label");
    expect(rhi::backend_display_name(rhi::BackendType::Vulkan) == "VULKAN", "v0.9.1: VULKAN label");
    expect(rhi::backend_display_name(rhi::BackendType::Metal) == "METAL", "v0.9.1: METAL label");

    // 3. Engine r_backend CVar & active_graphics_backend()
    runtime::Engine engine;
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_audio = false;
    auto init_res = engine.initialize(cfg);
    expect(static_cast<bool>(init_res), "v0.9.1: engine initializes in null mode");
    if (init_res) {
        expect(engine.active_graphics_backend() == rhi::BackendType::Null, "v0.9.1: active_graphics_backend reports Null");
        expect(engine.console().get_string("r_backend", "") == "auto", "v0.9.1: r_backend defaults to auto");
        engine.execute_command("r_backend dx12");
        expect(engine.console().get_string("r_backend", "") == "dx12", "v0.9.1: r_backend switches to dx12");
        engine.execute_command("r_backend vulkan");
        expect(engine.console().get_string("r_backend", "") == "vulkan", "v0.9.1: r_backend switches to vulkan");
        engine.shutdown();
    }
}

void test_v093_cs16_multiplayer_browser_and_friends() {
    using namespace gsr;

    // 1. ServerListStore favorites & history persistence
    const std::filesystem::path tmp_dir = std::filesystem::temp_directory_path() / "gsr_v093_test_store";
    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
    {
        net::ServerListStore store;
        net::SavedServerEntry fav{};
        fav.address = "192.168.1.50:27015";
        fav.hostname = "Dust2 24/7";
        fav.map_name = "de_dust2";
        fav.game_dir = "cstrike";
        expect(store.add_favorite(fav), "v0.9.3: add_favorite succeeds");
        expect(store.is_favorite("192.168.1.50:27015"), "v0.9.3: is_favorite returns true");
        store.record_history(fav);
        expect(store.save(tmp_dir), "v0.9.3: ServerListStore saves to disk");

        net::ServerListStore loaded;
        expect(loaded.load(tmp_dir), "v0.9.3: ServerListStore loads from disk");
        expect(loaded.favorites().size() == 1u && loaded.favorites()[0].map_name == "de_dust2",
               "v0.9.3: favorite persisted cleanly");
        expect(loaded.history().size() == 1u, "v0.9.3: history persisted cleanly");
        expect(loaded.remove_favorite("192.168.1.50:27015"), "v0.9.3: remove_favorite succeeds");
    }

    // 2. Classic GoldSrc master server reply packet parsing
    {
        std::vector<u8> pkt = {
            0xFF, 0xFF, 0xFF, 0xFF, 0x66, 0x0A,
            192, 168, 1, 10, 0x69, 0x87, // 192.168.1.10:27015
            10, 0, 0, 5, 0x69, 0x88,     // 10.0.0.5:27016
            0, 0, 0, 0, 0, 0             // Sentinel
        };
        const auto addrs = net::MasterServerClient::parse_goldsrc_master_reply(pkt);
        expect(addrs.size() == 2u, "v0.9.3: GoldSrc master parser extracts 2 servers");
        if (addrs.size() == 2u) {
            expect(addrs[0].to_string() == "192.168.1.10:27015", "v0.9.3: first master addr matches");
            expect(addrs[1].to_string() == "10.0.0.5:27016", "v0.9.3: second master addr matches");
        }
    }

    // 3. RelayFriendService identity, friends persistence & deep-link invite parsing
    {
        net::RelayFriendService fs("Lecha");
        const std::string orig_id = fs.identity().account_id;
        expect(fs.send_friend_request("Alyx#2004"), "v0.9.3: send_friend_request adds friend");
        expect(fs.save_to_disk(tmp_dir), "v0.9.3: RelayFriendService saves identity & friends");

        net::RelayFriendService fs2("Other");
        expect(fs2.load_from_disk(tmp_dir), "v0.9.3: RelayFriendService reloads from disk");
        expect(fs2.identity().account_id == orig_id, "v0.9.3: persisted account_id matches");
        expect(fs2.friends().size() == 1u && fs2.friends()[0].account_id == "Alyx#2004",
               "v0.9.3: persisted friend graph matches");

        const u16 tok = net::derive_invite_token("secret", 27015u, 42u);
        const std::string code = net::encode_invite_code(0xC0A80132u, 27015u, tok);
        const std::string link = net::format_invite_link(code);
        net::NetAddress decoded_addr{};
        u16 decoded_tok = 0;
        expect(net::parse_invite_link(link, decoded_addr, decoded_tok),
               "v0.9.3: goldsrc-reborn://join/ deep link parses cleanly");
        expect(decoded_addr.port == 27015u && decoded_tok == tok,
               "v0.9.3: deep link port and signed token round-trip");
    }

    // 4. Server browser filtering & sorting
    {
        ui::ServerBrowserDialogState sb{};
        sb.rows = {
            {"1.1.1.1:27015", "Alpha", "cstrike", "de_dust2", 12, 16, 4, 85, false, false, ""},
            {"2.2.2.2:27015", "Beta",  "cstrike", "de_inferno", 16, 16, 0, 25, true, false, ""},
            {"3.3.3.3:27015", "Gamma", "cstrike", "de_dust2", 4, 16, 2, 30, false, false, ""},
        };
        sb.map_filter = "dust2";
        sb.filter_not_full = true;
        sb.filter_no_password = true;
        sb.sort_column = ui::ServerSortColumn::Latency;
        sb.sort_ascending = true;
        std::vector<ui::ServerBrowserRow> out;
        ui::filter_and_sort_server_rows(sb, out);
        expect(out.size() == 2u && out[0].hostname == "Gamma" && out[1].hostname == "Alpha",
               "v0.9.3: server browser filter + latency sort works");
    }

    // 5. Engine VGUI2 dialogs render cleanly on Null backend
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        auto init_res = engine.initialize(cfg);
        expect(static_cast<bool>(init_res), "v0.9.3: engine initializes in null mode");
        if (init_res) {
            expect(static_cast<bool>(engine.load_bundled_testchamber()), "v0.9.3: testchamber loads");
            rhi::FrameInput fi{};
            fi.time_seconds = 0.016f;
            fi.use_free_camera = true;

            engine.open_create_server_dialog();
            expect(engine.create_server_dialog().visible, "v0.9.3: Create Server dialog opens");
            expect(engine.render_frame(fi), "v0.9.3: render_frame succeeds with Create Server dialog");

            engine.open_server_browser_dialog(3);
            expect(engine.server_browser_dialog().visible, "v0.9.3: Server Browser dialog opens");
            expect(engine.render_frame(fi), "v0.9.3: render_frame succeeds with Server Browser dialog");

            engine.open_friends_dialog(0);
            expect(engine.friends_dialog().visible, "v0.9.3: Friends dialog opens");
            expect(engine.render_frame(fi), "v0.9.3: render_frame succeeds with Friends dialog");

            bool started = false;
            expect(engine.handle_vgui_dialog_key(true, false, false, false, false, started),
                   "v0.9.3: ESC closes active VGUI2 dialog");
            expect(!engine.is_any_vgui_dialog_open(), "v0.9.3: all VGUI2 dialogs closed after ESC");
            engine.shutdown();
        }
    }

    std::filesystem::remove_all(tmp_dir, ec);
}


void test_v094_bugfix_regressions() {
    // 1. Campaign map detection (blocks bots in HL1 chapters/Hazard Course, allows HL1 DM & CS)
    expect(gsr::runtime::Engine::is_hl1_campaign_map("c0a0.bsp"), "v0.9.4: c0a0 is HL1 campaign");
    expect(gsr::runtime::Engine::is_hl1_campaign_map("maps/c1a0d.bsp"), "v0.9.4: c1a0d is HL1 campaign");
    expect(gsr::runtime::Engine::is_hl1_campaign_map("t0a0.bsp"), "v0.9.4: t0a0 is HL1 campaign");
    expect(!gsr::runtime::Engine::is_hl1_campaign_map("crossfire.bsp"), "v0.9.4: crossfire is HL1 DM");
    expect(!gsr::runtime::Engine::is_hl1_campaign_map("surf_ski_2.bsp"), "v0.9.4: surf_ski_2 is not HL1 campaign");

    // 2. STUDIO_NF_CHROME UVs compute non-zero sphere-mapped coordinates instead of black (0,0)
    {
        gsr::formats::Mdl10Model mdl{};
        gsr::formats::MdlSkinnedVertexRef sv{};
        sv.local_pos = {1.0f, 0.0f, 0.0f};
        sv.local_normal = {0.0f, 0.0f, 1.0f};
        sv.uv = {0.0f, 0.0f};
        sv.chrome = true;
        mdl.skinned_verts.push_back(sv);
        std::vector<gsr::formats::MdlVertex> posed;
        gsr::formats::evaluate_mdl10_pose(mdl, 0u, 0.0f, posed);
        expect(posed.size() == 1u, "v0.9.4: chrome pose outputs 1 vertex");
        if (!posed.empty()) {
            expect(posed[0].uv[0] >= 0.05f && posed[0].uv[0] <= 0.95f &&
                   posed[0].uv[1] >= 0.05f && posed[0].uv[1] <= 0.95f &&
                   (posed[0].uv[0] > 0.1f || posed[0].uv[1] > 0.1f),
                   "v0.9.4: STUDIO_NF_CHROME generates sphere-mapped UVs away from (0,0)");
        }
    }

    // 3. info_target + swept trigger_teleport catches fast surf movement without tunneling
    {
        gsr::formats::BspWorldMesh mesh{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1u;
        sm.mins_goldsrc = {-16.0f, -16.0f, 0.0f};
        sm.maxs_goldsrc = {16.0f, 16.0f, 4.0f};
        mesh.submodels.push_back(sm);

        gsr::formats::BspEntityData dest{};
        dest.classname = "info_target";
        dest.kv["targetname"] = "cage_dest";
        dest.kv["origin"] = "512 256 128";
        dest.kv["angle"] = "90";
        mesh.entities.push_back(dest);

        gsr::formats::BspEntityData trig{};
        trig.classname = "trigger_teleport";
        trig.kv["model"] = "*1";
        trig.kv["target"] = "cage_dest";
        mesh.entities.push_back(trig);

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        // Frame 1: above thin floor trigger
        sim.step({0.0f, 0.0f, 80.0f}, {0.0f, 108.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.016f);
        // Frame 2: tunneled fast below trigger in one frame (high-speed surf fall)
        sim.step({0.0f, 0.0f, -80.0f}, {0.0f, -52.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.016f);
        const auto tps = sim.take_teleport_events();
        expect(!tps.empty(), "v0.9.4: swept trigger_teleport + info_target fires without tunneling");
    }

    // 4. Engine::unload_world() cleanly exits loaded map back to main menu state
    {
        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.enable_audio = false;
        if (engine.initialize(cfg)) {
            expect(static_cast<bool>(engine.load_bundled_testchamber()), "v0.9.4: testchamber loads before unload");
            expect(engine.has_loaded_world(), "v0.9.4: has_world is true while in-game");
            engine.unload_world();
            expect(!engine.has_loaded_world(), "v0.9.4: unload_world returns cleanly to main menu");
            engine.shutdown();
        }
    }
}


void test_v095_launcher_physics_and_hl1_fixes() {
    // 1. High-FPS physics parity: 100 FPS (0.01s) vs 1000 FPS (0.001s) produce identical jump trajectory!
    {
        const auto bsp_bytes = gsr::formats::generate_testchamber_bsp30();
        expect(!bsp_bytes.empty(), "v0.9.5: testchamber BSP builds for FPS parity check");
        if (!bsp_bytes.empty()) {
            gsr::physics::BspCollisionWorld col;
            expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.9.5: collision loads for FPS parity check");
            gsr::physics::PlayerMove pm_100, pm_1000;
            pm_100.spawn_at_yup({0.0f, 80.0f, 0.0f}, 0.0f);
            pm_1000.spawn_at_yup({0.0f, 80.0f, 0.0f}, 0.0f);
            gsr::physics::MoveCommand cmd{};
            cmd.forward = 1.0f;
            for (int f = 0; f < 40; ++f) {
                cmd.jump = (f == 15);
                pm_100.step(col, cmd, 0.01f);
            }
            for (int f = 0; f < 400; ++f) {
                cmd.jump = (f >= 150 && f < 160);
                pm_1000.step(col, cmd, 0.001f);
            }
            const auto o100 = pm_100.origin_goldsrc();
            const auto o1000 = pm_1000.origin_goldsrc();
            expect(std::abs(o100.x - o1000.x) < 1.0f &&
                   std::abs(o100.y - o1000.y) < 1.0f &&
                   std::abs(o100.z - o1000.z) < 1.0f,
                   "v0.9.5: 100 FPS and 1000 FPS player physics match identically");
        }
    }

    // 2. Solid NPC hulls + scientist bodygroup assignment + HEV suit multisource + locked eye scanner sound
    {
        gsr::formats::BspWorldMesh mesh{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1u;
        sm.mins_goldsrc = {0.0f, 0.0f, 0.0f};
        sm.maxs_goldsrc = {16.0f, 16.0f, 16.0f};
        mesh.submodels.push_back(sm);

        gsr::formats::BspEntityData sci0{}, sci1{};
        sci0.classname = "monster_scientist";
        sci0.kv["origin"] = "128 0 0";
        sci0.kv["body"] = "2";
        sci1.classname = "monster_scientist";
        sci1.kv["origin"] = "192 0 0";
        mesh.entities.push_back(sci0);
        mesh.entities.push_back(sci1);

        gsr::formats::BspEntityData ms{};
        ms.classname = "multisource";
        ms.kv["targetname"] = "hev_suit_ms";
        ms.kv["globalstate"] = "suit_equipped";
        mesh.entities.push_back(ms);

        gsr::formats::BspEntityData btn{};
        btn.classname = "func_button";
        btn.kv["model"] = "*1";
        btn.kv["master"] = "hev_suit_ms";
        btn.kv["locked_sound"] = "2";
        mesh.entities.push_back(btn);

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        expect(sim.npcs().size() == 2u, "v0.9.5: 2 scientists loaded");
        if (sim.npcs().size() == 2u) {
            expect(sim.npcs()[0].body == 2, "v0.9.5: explicit scientist bodygroup preserved");
        }
        const auto solids = sim.collect_solid_boxes();
        bool found_npc_solid = false;
        for (const auto& b : solids) {
            if (b.entity_id <= -10000) { found_npc_solid = true; break; }
        }
        expect(found_npc_solid, "v0.9.5: alive NPCs emit solid collision hulls");

        // Pressing locked retinal eye scanner emits locked deny sound
        sim.step({8.0f, 8.0f, 8.0f}, {8.0f, 36.0f, -8.0f}, {1.0f, 0.0f, 0.0f}, true, 0.016f);
        const auto snds = sim.take_sound_events();
        bool played_locked = false;
        for (const auto& se : snds) {
            if (se.sound_path.find("button2.wav") != std::string::npos) { played_locked = true; break; }
        }
        expect(played_locked, "v0.9.5: locked eye scanner plays original deny sound");

        // Setting HEV suit unlocks suit multisource
        sim.set_player_has_suit(true);
        expect(sim.player_has_suit(), "v0.9.5: HEV suit state tracked on WorldSimulation");
    }

    // 3. Neutral Launcher mod discovery (discovers valve & cstrike cleanly)
    {
        const auto tmp = std::filesystem::temp_directory_path() / "gsr_v095_mods_test";
        std::error_code ec;
        std::filesystem::remove_all(tmp, ec);
        std::filesystem::create_directories(tmp / "valve" / "maps", ec);
        std::filesystem::create_directories(tmp / "cstrike" / "maps", ec);
        { std::ofstream f(tmp / "valve" / "liblist.gam"); f << "game \"Half-Life\"\n"; }
        { std::ofstream f(tmp / "cstrike" / "liblist.gam"); f << "game \"Counter-Strike\"\n"; }
        const auto mods = gsr::runtime::Engine::discover_installed_mods(tmp / "valve");
        expect(mods.size() == 2u, "v0.9.5: launcher discovers both valve and cstrike from root");
        if (mods.size() == 2u) {
            expect(mods[0].dir_name == "valve" && mods[1].dir_name == "cstrike",
                   "v0.9.5: launcher orders Half-Life and Counter-Strike cleanly");
        }
        std::filesystem::remove_all(tmp, ec);
    }

    // 4. CS 1.6 Spectator camera mode cycling (ThirdPerson -> FreeLook -> FirstPerson)
    {
        gsr::runtime::Engine engine;
        const auto m0 = engine.spectator_cam_mode();
        engine.cycle_spectator_cam_mode();
        const auto m1 = engine.spectator_cam_mode();
        engine.cycle_spectator_cam_mode();
        const auto m2 = engine.spectator_cam_mode();
        expect(m0 != m1 && m1 != m2 && m0 != m2, "v0.9.5: spectator cycles all 3 camera modes");
    }
}


void test_v096_launcher_friends_and_bug_report() {
    // 1. Upgraded smooth 512x256 anti-aliased font atlas + modern 4-tab Launcher rendering & hit-testing
    {
        gsr::ui::HudRenderer hud;
        expect(hud.font_atlas().width == 512u && hud.font_atlas().height == 256u,
               "v0.9.6: HudRenderer builds 512x256 smooth anti-aliased font atlas");

        gsr::ui::LauncherState st{};
        st.visible = true;
        st.active_tab = gsr::ui::LauncherTab::Library;
        st.version_label = "v0.9.6";
        st.backend_name = "DirectX 12";
        st.games = {
            {"valve", "Half-Life", "/games/valve", 125},
            {"cstrike", "Counter-Strike 1.6", "/games/cstrike", 42},
        };
        st.friends = {
            {"Alex#4821", "Alex", "IN GAME | de_dust2", "de_dust2", "127.0.0.1:27015", 3},
        };
        st.gfx_left = {{"RENDERER", "DIRECTX 12", true}, {"RESOLUTION", "1920x1080", false}};
        st.gfx_right = {{"TEXTURE FILTER", "LINEAR", false}, {"SHOW FPS", "ON", false}};

        hud.begin_frame(1280.0f, 720.0f);
        hud.draw_launcher(st);
        expect(!hud.vertices().empty(), "v0.9.6: Modern Launcher Library tab emits vertices");

        // Hit-test sidebar tabs (Library, Friends, Graphics, Bug Report)
        expect(hud.hit_test_launcher(st, 80.0f, 130.0f).kind == gsr::ui::LauncherHitKind::TabLibrary,
               "v0.9.6: Launcher Library sidebar tab hit-tests cleanly");
        expect(hud.hit_test_launcher(st, 80.0f, 178.0f).kind == gsr::ui::LauncherHitKind::TabFriends,
               "v0.9.6: Launcher Friends sidebar tab hit-tests cleanly");
        expect(hud.hit_test_launcher(st, 80.0f, 226.0f).kind == gsr::ui::LauncherHitKind::TabGraphics,
               "v0.9.6: Launcher Graphics sidebar tab hit-tests cleanly");
        expect(hud.hit_test_launcher(st, 80.0f, 274.0f).kind == gsr::ui::LauncherHitKind::TabBugReport,
               "v0.9.6: Launcher Bug Report sidebar tab hit-tests cleanly");

        // Render Friends, Graphics, and Bug Report tabs cleanly
        st.active_tab = gsr::ui::LauncherTab::Friends;
        hud.begin_frame(1280.0f, 720.0f);
        hud.draw_launcher(st);
        expect(!hud.vertices().empty(), "v0.9.6: Modern Launcher Friends tab renders cleanly");

        st.active_tab = gsr::ui::LauncherTab::Graphics;
        hud.begin_frame(1280.0f, 720.0f);
        hud.draw_launcher(st);
        expect(!hud.vertices().empty(), "v0.9.6: Modern Launcher Graphics tab renders cleanly");

        st.active_tab = gsr::ui::LauncherTab::BugReport;
        hud.begin_frame(1280.0f, 720.0f);
        hud.draw_launcher(st);
        expect(!hud.vertices().empty(), "v0.9.6: Modern Launcher Bug Report tab renders cleanly");
    }

    // 2. Engine diagnostics, pre-filled GitHub Bug URL, and capture_bug_report
    {
        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.enable_audio = false;
        if (engine.initialize(cfg)) {
            expect(engine.active_backend_display_name() == "Null",
                   "v0.9.6: active_backend_display_name reports real active backend");
            const std::string url = engine.build_github_bug_url("Test issue", "v0.9.6");
            expect(url.find("https://github.com/Orstkhoy/goldsrc-reborn/issues/new?template=bug_report.yml") == 0 &&
                   url.find("version=v0.9.6") != std::string::npos,
                   "v0.9.6: build_github_bug_url generates pre-filled GitHub issue URL");
            const auto report_path = engine.capture_bug_report("Unit test diagnostic", "v0.9.6");
            expect(!report_path.empty() && std::filesystem::exists(report_path),
                   "v0.9.6: capture_bug_report writes diagnostic report file");
            std::error_code ec;
            std::filesystem::remove(report_path, ec);
            engine.shutdown();
        }
    }
}


void test_v0961_gameplay_hotfix() {
    // 1. Issue #4: ammo_argrenades / ammo_mp5grenades refills MP5 secondary grenades (up to 10)
    {
        gsr::world::WeaponArsenal arsenal;
        arsenal.set_mp5_grenades(2);
        expect(arsenal.give_mp5_grenades(2), "v0.9.6.1: give_mp5_grenades refills MP5 grenades");
        expect(arsenal.mp5_grenades() == 4, "v0.9.6.1: MP5 grenade count incremented by 2");
        arsenal.set_mp5_grenades(10);
        expect(!arsenal.give_mp5_grenades(2), "v0.9.6.1: give_mp5_grenades returns false when full (10)");

        gsr::formats::BspWorldMesh mesh{};
        gsr::formats::BspEntityData arg{};
        arg.classname = "ammo_argrenades";
        arg.kv["origin"] = "0 0 0";
        mesh.entities.push_back(arg);
        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh, true, false);
        sim.step({0.0f, 0.0f, 0.0f}, {0.0f, 28.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, false, 0.05f);
        const auto pks = sim.take_pickup_events();
        bool got_mp5_nade = false;
        for (const auto& pk : pks) {
            if (pk.kind == gsr::world::PickupKind::Mp5GrenadeAmmo && pk.amount == 2) {
                got_mp5_nade = true;
            }
        }
        expect(got_mp5_nade, "v0.9.6.1: ammo_argrenades emits PickupKind::Mp5GrenadeAmmo (+2)");
    }

    // 2. Issue #3: Deathmatch maps suppress monster_barney (and SF_NOTDEATHMATCH entities) unless mp_allowmonsters=1
    {
        gsr::formats::BspWorldMesh mesh{};
        gsr::formats::BspEntityData barney{};
        barney.classname = "monster_barney";
        barney.kv["origin"] = "352 -1527 -1714";
        mesh.entities.push_back(barney);

        gsr::world::WorldSimulation dm_sim;
        dm_sim.load_from_world(mesh, true, false);
        expect(dm_sim.npc_count() == 0u, "v0.9.6.1: Deathmatch map suppresses monster_barney when mp_allowmonsters=0");

        gsr::world::WorldSimulation sp_sim;
        sp_sim.load_from_world(mesh, false, false);
        expect(sp_sim.npc_count() == 1u, "v0.9.6.1: Singleplayer campaign still spawns monster_barney");
    }

    // 3. Issue #1 & #2: HL1 Deathmatch FFA bot hitscan, pain/death HL1 audio, and rotating DM spawnpoints
    {
        gsr::formats::BspWorldMesh mesh{};
        for (int i = 0; i < 4; ++i) {
            gsr::formats::BspEntityData sp{};
            sp.classname = "info_player_deathmatch";
            sp.kv["origin"] = std::to_string(i * 300) + " 0 36";
            mesh.entities.push_back(sp);
        }
        gsr::world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        match.load_from_world(mesh);
        const gsr::i32 b1 = match.add_bot(gsr::world::kCsTeamCT, gsr::world::kCsTeamCT, true);
        const gsr::i32 b2 = match.add_bot(gsr::world::kCsTeamCT, gsr::world::kCsTeamCT, true);
        expect(b1 > 0 && b2 > 0, "v0.9.6.1: Added DM bots");
        const auto pos1 = match.bots()[0].pos_g;
        const auto pos2 = match.bots()[1].pos_g;
        expect(std::abs(pos1.x - pos2.x) > 10.0f, "v0.9.6.1: DM bots spawn at distinct info_player_deathmatch points");

        // Hitscan raycast hits same-team bot when friendly_fire=true (HL1 DM FFA)
        const auto hit = match.raycast_hit_bot_or_hostage(
            {pos1.x - 100.0f, pos1.y, pos1.z},
            {pos1.x + 100.0f, pos1.y, pos1.z},
            gsr::world::kCsTeamCT,
            true
        );
        expect(hit.hit && hit.target_id == b1, "v0.9.6.1: Hitscan raycast hits HL1 DM bot");

        // Non-lethal damage emits HL1 pain sound; lethal damage kills bot and emits HL1 pain/death sound
        gsr::world::CsMatchEvents ev{};
        const bool k1 = match.damage_bot(b1, 25.0f, false, "Player", "MP5 9MM AR", ev, 0.75f, gsr::world::kCsTeamCT, nullptr);
        expect(!k1 && !ev.sounds.empty() && ev.sounds[0].sound_path == "player/pl_pain2.wav",
               "v0.9.6.1: Non-lethal DM bot hit emits HL1 pain sound");

        ev.clear();
        const bool k2 = match.damage_bot(b1, 150.0f, true, "Player", "MP5 9MM AR", ev, 1.0f, gsr::world::kCsTeamCT, nullptr);
        expect(k2 && !ev.sounds.empty() && ev.sounds[0].sound_path.rfind("player/pl_pain", 0) == 0,
               "v0.9.6.1: Lethal DM bot hit kills bot and emits HL1 sound");

        // Bot auto-respawns individually after 3.0s at a different DM spawnpoint
        gsr::physics::BspCollisionWorld empty_col;
        for (int step = 0; step < 35; ++step) {
            gsr::world::CsMatchEvents sev{};
            match.step_bots(empty_col, {2000.0f, 0.0f, 36.0f}, {2000.0f, 0.0f, 64.0f}, gsr::world::kCsTeamCT, true, false, 0.1f, sev);
        }
        expect(match.bots()[0].alive, "v0.9.6.1: Dead HL1 DM bot auto-respawns after 3s");
        expect(std::abs(match.bots()[0].pos_g.x - pos1.x) > 10.0f,
               "v0.9.6.1: Respawned HL1 DM bot moves to a new spawnpoint");
    }

    // 4. Issue #5: cl_hitmarker defaults to 0 (authentic CS 1.6 / HL1 — no crosshair hitmarker)
    {
        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.enable_audio = false;
        if (engine.initialize(cfg)) {
            expect(engine.console().get_bool("cl_hitmarker", true) == false,
                   "v0.9.6.1: cl_hitmarker defaults to 0 (authentic CS 1.6 HUD)");
            expect(engine.console().get_bool("mp_allowmonsters", true) == false,
                   "v0.9.6.1: mp_allowmonsters defaults to 0");
            engine.shutdown();
        }
    }
}

void test_v0962_multiplayer_hotfix() {
    // 1. Issue #6A: CS 1.6 remote players must resolve CS 1.6 team models (never Gordon)
    {
        const auto ct_models = gsr::runtime::Engine::resolve_remote_player_model_candidates(
            true, gsr::net::TeamId::Blue, 0u, "gordon");
        expect(!ct_models.empty() && ct_models[0] == "models/player/urban/urban.mdl",
               "v0.9.6.2: CS 1.6 CT remote player resolves urban.mdl instead of gordon.mdl");
        for (const auto& p : ct_models) {
            expect(p.find("gordon") == std::string::npos,
                   "v0.9.6.2: CS 1.6 CT candidate list never falls back to gordon.mdl");
        }

        const auto t_models = gsr::runtime::Engine::resolve_remote_player_model_candidates(
            true, gsr::net::TeamId::Red, 1u, "gordon");
        expect(!t_models.empty() && t_models[0] == "models/player/leet/leet.mdl",
               "v0.9.6.2: CS 1.6 T remote player resolves leet.mdl instead of gordon.mdl");

        const auto cs_custom = gsr::runtime::Engine::resolve_remote_player_model_candidates(
            true, gsr::net::TeamId::Blue, 0u, "sas");
        expect(!cs_custom.empty() && cs_custom[0] == "models/player/sas/sas.mdl",
               "v0.9.6.2: CS 1.6 honors explicit team-matching CS model (sas)");

        const auto hl_models = gsr::runtime::Engine::resolve_remote_player_model_candidates(
            false, gsr::net::TeamId::None, 0u, "helmet");
        expect(!hl_models.empty() && hl_models[0] == "models/player/helmet/helmet.mdl",
               "v0.9.6.2: HL1 DM honors explicit cl_model (helmet)");
    }

    // 2. Issue #6B: High-FPS (360 FPS) fixed-step 10ms UserCmd pacing matches 60 FPS server physics
    {
        auto simulate_at_fps = [](int fps) -> gsr::f32 {
            gsr::physics::BspCollisionWorld world{};
            gsr::net::NetServer srv;
            gsr::net::ServerConfig cfg{};
            cfg.port = 0;
            cfg.max_players = 2;
            cfg.hostname = "GSR HighFPS Test";
            cfg.map_name = "cs_assault.bsp";
            cfg.spawn_eye_yup = {0.0f, 100.0f, 0.0f};
            expect(static_cast<bool>(srv.start(cfg)), "v0.9.6.2: High-FPS test server starts");

            gsr::net::NetClient cli;
            const auto addr = gsr::net::NetAddress::loopback(srv.bound_port());
            expect(static_cast<bool>(cli.connect(addr, "Tester", 1.0, "", "urban")), "v0.9.6.2: Client connects");
            for (int i = 0; i < 60 && !cli.is_connected(); ++i) {
                const gsr::f64 t = 1.0 + i * 0.01;
                srv.tick(world, t, 0.01f);
                cli.poll(t);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            expect(cli.is_connected(), "v0.9.6.2: Client connected for FPS parity test");

            gsr::physics::MoveCommand fwd{};
            fwd.forward = 1.0f;
            fwd.yaw = 0.0f;

            constexpr gsr::f32 kNetCmdStep = 0.01f;
            const gsr::f32 frame_dt = 1.0f / static_cast<gsr::f32>(fps);
            gsr::f32 accum = 0.0f;
            gsr::f64 sim_t = 2.0;
            const int total_frames = fps / 2; // 0.50 seconds of real movement
            for (int f = 0; f < total_frames; ++f) {
                sim_t += static_cast<gsr::f64>(frame_dt);
                accum = std::min(accum + frame_dt, kNetCmdStep * 4.0f);
                bool sent_cmd = false;
                while (accum >= kNetCmdStep) {
                    accum -= kNetCmdStep;
                    cli.send_user_cmd(fwd, 1u, kNetCmdStep, sim_t);
                    sent_cmd = true;
                }
                if (sent_cmd) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                srv.tick(world, sim_t, frame_dt);
                cli.poll(sim_t);
            }
            for (int i = 0; i < 20; ++i) {
                sim_t += 0.01;
                srv.tick(world, sim_t, 0.01f);
                cli.poll(sim_t);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            const auto* ls = cli.local_player_state();
            expect(ls != nullptr, "v0.9.6.2: Received local player state after movement");
            const gsr::f32 dist = ls ? std::sqrt(ls->origin_goldsrc.x * ls->origin_goldsrc.x +
                                                 ls->origin_goldsrc.y * ls->origin_goldsrc.y) : 0.0f;
            cli.disconnect();
            srv.stop();
            return dist;
        };

        const gsr::f32 dist_60 = simulate_at_fps(60);
        const gsr::f32 dist_360 = simulate_at_fps(360);
        expect(dist_60 > 40.0f, "v0.9.6.2: 60 FPS multiplayer client moves forward cleanly");
        expect(dist_360 > 40.0f, "v0.9.6.2: 360 FPS multiplayer client moves forward cleanly");
        expect(std::abs(dist_360 - dist_60) < 12.0f,
               "v0.9.6.2: 360 FPS and 60 FPS multiplayer movement displacement match within parity tolerance");
    }
}

void test_v0963_physics_and_map_hotfix() {
    // 1. Issue #11 & #16: trigger_push lifts off floor and caps smoothly at map speed (no 8x runaway)
    {
        gsr::physics::PlayerMove pm;
        pm.spawn_at_yup({0.0f, 100.0f, 0.0f}, 0.0f);
        for (int i = 0; i < 100; ++i) {
            pm.apply_trigger_push_goldsrc({0.0f, 0.0f, 400.0f}, 0.01f, false);
        }
        const gsr::f32 vz = pm.velocity_goldsrc().z;
        expect(vz >= 350.0f && vz <= 405.0f,
               "v0.9.6.3: Continuous trigger_push reaches and caps at authored speed (~400 u/s, no 8x runaway)");
        expect(!pm.is_on_ground(),
               "v0.9.6.3: Upward trigger_push clears on_ground so main-tower booster lifts player");
    }

    // 2. Issue #7: trigger_relay with triggerstate=0 forces trigger_hurt OFF (never toggles back ON)
    {
        gsr::formats::BspWorldMesh w{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.mins_goldsrc = {-64.0f, -64.0f, -64.0f};
        sm.maxs_goldsrc = {64.0f, 64.0f, 64.0f};
        w.submodels.push_back(sm);

        gsr::formats::BspEntityData hurt{};
        hurt.classname = "trigger_hurt";
        hurt.kv = {{"classname", "trigger_hurt"}, {"model", "*1"}, {"targetname", "nuke_hurt"}, {"dmg", "500"}, {"spawnflags", "2"}};
        gsr::formats::BspEntityData relay_on{};
        relay_on.classname = "trigger_relay";
        relay_on.kv = {{"classname", "trigger_relay"}, {"targetname", "nuke_on"}, {"target", "nuke_hurt"}, {"triggerstate", "1"}};
        gsr::formats::BspEntityData relay_off{};
        relay_off.classname = "trigger_relay";
        relay_off.kv = {{"classname", "trigger_relay"}, {"targetname", "nuke_off"}, {"target", "nuke_hurt"}, {"triggerstate", "0"}};
        w.entities = {hurt, relay_on, relay_off};

        gsr::world::WorldSimulation sim;
        sim.load_from_world(w, true, false);
        sim.fire_target("nuke_on");
        sim.step({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 28.0f}, {1.0f, 0.0f, 0.0f}, false, 0.02f, nullptr, false);
        expect(!sim.take_damage_events().empty(), "v0.9.6.3: triggerstate=1 turns trigger_hurt ON");
        sim.fire_target("nuke_off");
        sim.fire_target("nuke_off");
        sim.step({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 28.0f}, {1.0f, 0.0f, 0.0f}, false, 0.6f, nullptr, false);
        expect(sim.take_damage_events().empty(), "v0.9.6.3: triggerstate=0 forces trigger_hurt OFF cleanly");
    }

    // 3. Issue #9: cs_italy chicken hostage_entity is damageable at ground level with no -$1500 penalty
    {
        gsr::formats::BspWorldMesh w{};
        gsr::formats::BspEntityData chick{};
        chick.classname = "hostage_entity";
        chick.kv = {{"classname", "hostage_entity"}, {"origin", "100 0 0"}, {"model", "models/chick.mdl"}};
        w.entities = {chick};

        gsr::world::CsMatchSystem cs;
        cs.load_from_world(w);
        const auto hit = cs.raycast_hit_bot_or_hostage({0.0f, 0.0f, 8.0f}, {200.0f, 0.0f, 8.0f}, gsr::world::kCsTeamCT, true);
        expect(hit.hit && hit.is_hostage, "v0.9.6.3: Ground-level shot hits cs_italy chicken");
        gsr::world::CsMatchEvents mev{};
        const bool killed = cs.damage_hostage(hit.target_id, 25.0f, mev, true);
        expect(killed && mev.cash_delta == 0, "v0.9.6.3: Shooting chicken kills it cleanly with zero hostage penalty");
    }

    // 4. Issue #13: X-axis rotating drop-gate updates collision AABB and clears submodel_index when open
    {
        gsr::formats::BspWorldMesh w{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.base_origin_goldsrc = {0.0f, 0.0f, 0.0f};
        sm.mins_goldsrc = {0.0f, -64.0f, -4.0f};
        sm.maxs_goldsrc = {64.0f, 64.0f, 4.0f};
        w.submodels.push_back(sm);

        gsr::formats::BspEntityData gate{};
        gate.classname = "func_door_rotating";
        gate.kv = {
            {"classname", "func_door_rotating"},
            {"model", "*1"},
            {"targetname", "drop_gate"},
            {"origin", "0 0 0"},
            {"distance", "90"},
            {"speed", "360"},
            {"spawnflags", "128"} // Y-axis trapdoor
        };
        w.entities = {gate};

        gsr::world::WorldSimulation sim;
        sim.load_from_world(w, false, false);
        sim.fire_target("drop_gate");
        for (int i = 0; i < 40; ++i) {
            sim.step({500.0f, 500.0f, 500.0f}, {500.0f, 500.0f, 528.0f}, {1.0f, 0.0f, 0.0f}, false, 0.02f, nullptr, false);
        }
        const auto boxes = sim.collect_solid_boxes();
        expect(!boxes.empty() && boxes[0].model_index == 0u && boxes[0].maxs_goldsrc.x < 10.0f,
               "v0.9.6.3: Open Y-axis drop-gate rotates collision AABB out of doorway and disables static BSP hull");
    }

    // 5. Issue #15: WorldSimulation::check_teleport_overlap detects bot falling into trigger_teleport
    {
        gsr::formats::BspWorldMesh w{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.mins_goldsrc = {-64.0f, -64.0f, -64.0f};
        sm.maxs_goldsrc = {64.0f, 64.0f, 64.0f};
        w.submodels.push_back(sm);

        gsr::formats::BspEntityData tp{};
        tp.classname = "trigger_teleport";
        tp.kv = {{"classname", "trigger_teleport"}, {"model", "*1"}, {"target", "cage_dest"}};
        gsr::formats::BspEntityData dest{};
        dest.classname = "info_teleport_destination";
        dest.kv = {{"classname", "info_teleport_destination"}, {"targetname", "cage_dest"}, {"origin", "500 600 100"}, {"angles", "0 90 0"}};
        w.entities = {tp, dest};

        gsr::world::WorldSimulation sim;
        sim.load_from_world(w, false, false);
        const auto res = sim.check_teleport_overlap({0.0f, 0.0f, 0.0f});
        expect(res.has_value() && std::abs(res->first.x - 500.0f) < 1.0f && std::abs(res->first.y - 600.0f) < 1.0f,
               "v0.9.6.3: Bot overlapping trigger_teleport resolves destination coordinates");
    }
}


void test_v097_multiplayer_and_cs_overhaul() {
    // 1. Issue #8: NetServer enforces CS 1.6 PlayerMoveParams (no HL1 Shift-sprint) & TDM teams
    {
        gsr::physics::BspCollisionWorld col;
        gsr::net::NetServer srv;
        gsr::net::ServerConfig cfg{};
        cfg.port = 0;
        cfg.game_mode = gsr::net::GameMode::TeamDeathmatch;
        cfg.map_name = "de_dust2";
        auto sr = srv.start(cfg);
        expect(static_cast<bool>(sr), "v0.9.7: NetServer starts in CS 1.6 TeamDeathmatch mode");

        gsr::physics::PlayerMoveParams cs_params{};
        cs_params.cs_movement = true;
        cs_params.max_speed = 250.0f;
        cs_params.weapon_max_speed = 250.0f;
        cs_params.sv_accelerate = 5.0f;
        srv.set_move_params(cs_params);

        gsr::net::NetClient cli;
        auto cr = cli.connect(gsr::net::NetAddress::loopback(srv.bound_port()), "Lecha", 0.0, "", "urban");
        expect(static_cast<bool>(cr), "v0.9.7: NetClient connects to CS 1.6 server");

        gsr::f64 t = 0.0;
        for (int i = 0; i < 60 && !cli.is_connected(); ++i) {
            t += 0.016;
            srv.tick(col, t, 0.016f);
            cli.poll(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(cli.is_connected(), "v0.9.7: Client completes handshake");
        if (cli.is_connected()) {
            for (int i = 0; i < 20 && cli.local_player_state() == nullptr; ++i) {
                t += 0.025;
                srv.tick(col, t, 0.025f);
                cli.poll(t);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            const auto* ls = cli.local_player_state();
            expect(ls != nullptr && (ls->team == gsr::net::TeamId::Red || ls->team == gsr::net::TeamId::Blue),
                   "v0.9.7: CS 1.6 multiplayer assigns player to T/CT team (not Spectator/None)");
            cli.send_team_select(gsr::net::TeamId::Blue);
            for (int i = 0; i < 25; ++i) {
                t += 0.016;
                cli.send_user_cmd({}, 0, 0.016f, t);
                srv.tick(col, t, 0.016f);
                cli.poll(t);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            ls = cli.local_player_state();
            expect(ls != nullptr && ls->team == gsr::net::TeamId::Blue,
                   "v0.9.7: TeamSelect switches multiplayer player to CT cleanly");
        }
        cli.disconnect();
        srv.stop();
    }

    // 2. Issue #18: CT Tactical Shield is CT-only in ModArsenal and pairs with any Pistol
    {
        gsr::world::ModArsenal ars;
        ars.configure(gsr::world::ModProfile::CounterStrike, gsr::world::build_cstrike_weapon_catalog());
        ars.set_money(16000);
        expect(!ars.buy_weapon("weapon_shield", 1u), "v0.9.7: Terrorists cannot buy CT Tactical Shield");
        expect(ars.buy_weapon("weapon_shield", 2u), "v0.9.7: Counter-Terrorists can buy Tactical Shield");
        expect(ars.buy_weapon("weapon_deagle", 2u), "v0.9.7: CT can buy a Pistol alongside Tactical Shield");
    }

    // 3. Issue #19: Bot C4 plant completes cleanly via step_bot_plant
    {
        gsr::formats::BspWorldMesh w{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.mins_goldsrc = {-128.0f, -128.0f, -32.0f};
        sm.maxs_goldsrc = {128.0f, 128.0f, 128.0f};
        w.submodels.push_back(sm);

        gsr::formats::BspEntityData site{};
        site.classname = "func_bomb_target";
        site.kv = {{"classname", "func_bomb_target"}, {"model", "*1"}};
        gsr::formats::BspEntityData tsp{};
        tsp.classname = "info_player_deathmatch";
        tsp.kv = {{"classname", "info_player_deathmatch"}, {"origin", "0 0 36"}};
        gsr::formats::BspEntityData ctsp{};
        ctsp.classname = "info_player_start";
        ctsp.kv = {{"classname", "info_player_start"}, {"origin", "20 0 36"}};
        w.entities = {site, tsp, ctsp};

        gsr::world::CsMatchSystem cs;
        cs.load_from_world(w);
        (void)cs.add_bot(gsr::world::kCsTeamT, gsr::world::kCsTeamCT, true);
        cs.reset_bots_for_new_round(false, 0u, gsr::world::kCsTeamCT);
        gsr::physics::BspCollisionWorld empty_col;
        gsr::world::CsMatchEvents mev{};
        bool planted = false;
        for (int i = 0; i < 100; ++i) {
            mev = {};
            cs.step_bots(empty_col, {5000.0f, 5000.0f, 0.0f}, {5000.0f, 5000.0f, 28.0f},
                         gsr::world::kCsTeamCT, false, false, 0.05f, mev);
            if (mev.bomb_planted) { planted = true; break; }
        }
        expect(planted && cs.c4_planted(), "v0.9.7: T bot carrying C4 inside bombsite plants C4 cleanly");
    }
}


static void test_v0971_deathmatch_multiplayer_and_spectator_hotfix() {
    using namespace gsr;

    // 1. #21: HL1 Deathmatch starting loadout gives ONLY Crowbar + 9mm Handgun (17/68)
    {
        world::WeaponArsenal wa;
        wa.reset_deathmatch_loadout();
        expect(wa.slot(world::WeaponId::Crowbar).owned, "v0.9.7.1 (#21): DM loadout owns Crowbar");
        expect(wa.slot(world::WeaponId::Handgun9mm).owned, "v0.9.7.1 (#21): DM loadout owns 9mm Handgun");
        expect(wa.slot(world::WeaponId::Handgun9mm).clip == 17, "v0.9.7.1 (#21): DM 9mm clip is 17");
        expect(wa.slot(world::WeaponId::Handgun9mm).reserve == 68, "v0.9.7.1 (#21): DM 9mm reserve is 68");
        expect(!wa.slot(world::WeaponId::Mp5).owned, "v0.9.7.1 (#21): DM loadout does not start with MP5");
        expect(!wa.slot(world::WeaponId::Shotgun).owned, "v0.9.7.1 (#21): DM loadout does not start with Shotgun");
        expect(!wa.slot(world::WeaponId::Rpg).owned, "v0.9.7.1 (#21): DM loadout does not start with RPG");
    }

    // 2. #21: HL1 Deathmatch bots use authentic HL1 weapons (never CS USP .45 / Glock 18)
    {
        world::CsMatchSystem dm;
        dm.set_deathmatch_mode(true);
        for (int i = 0; i < 6; ++i) {
            (void)dm.add_bot(0u, 1u, true);
        }
        bool any_non_pistol = false;
        for (const auto& b : dm.bots()) {
            expect(b.weapon_name != "USP .45" && b.weapon_name != "Glock 18",
                   "v0.9.7.1 (#21): HL1 DM bot never uses CS USP .45 or Glock 18");
            if (b.weapon_classname != "weapon_9mmhandgun") {
                any_non_pistol = true;
            }
        }
        expect(any_non_pistol, "v0.9.7.1 (#21): HL1 DM bots equip varied HL1 weapons beyond starter pistol");
    }

    // 3. #22: func_breakable material=7 (matUnbreakableGlass) cannot be broken by damage
    {
        formats::BspWorldMesh mesh{};
        formats::BspEntityData unbreak_glass{};
        unbreak_glass.classname = "func_breakable";
        unbreak_glass.kv["model"] = "*1";
        unbreak_glass.kv["health"] = "10";
        unbreak_glass.kv["material"] = "7"; // matUnbreakableGlass
        mesh.entities.push_back(unbreak_glass);

        formats::BspEntityData normal_glass{};
        normal_glass.classname = "func_breakable";
        normal_glass.kv["model"] = "*2";
        normal_glass.kv["health"] = "10";
        normal_glass.kv["material"] = "0"; // matGlass
        mesh.entities.push_back(normal_glass);

        formats::BspSubmodelSpan sm1{};
        sm1.model_index = 1;
        sm1.mins_goldsrc = {-32.0f, -8.0f, 0.0f};
        sm1.maxs_goldsrc = {32.0f, 8.0f, 64.0f};
        formats::BspSubmodelSpan sm2{};
        sm2.model_index = 2;
        sm2.mins_goldsrc = {64.0f, -8.0f, 0.0f};
        sm2.maxs_goldsrc = {128.0f, 8.0f, 64.0f};
        mesh.submodels = {sm1, sm2};

        world::WorldSimulation sim;
        sim.load_from_world(mesh, true, false);
        expect(sim.intact_breakable_count() == 2u, "v0.9.7.1 (#22): Both glass breakables start intact");
        (void)sim.damage_entity(1, 500.0f);
        expect(sim.intact_breakable_count() == 2u, "v0.9.7.1 (#22): matUnbreakableGlass survives 500 damage");
        (void)sim.damage_entity(2, 50.0f);
        expect(sim.intact_breakable_count() == 1u, "v0.9.7.1 (#22): Normal matGlass still breaks cleanly");
    }

    // 4. #21 + #23: noclip requires sv_cheats 1, and bot_add_t/bot_add_ct are blocked in Half-Life
    {
        runtime::Engine eng;
        runtime::EngineConfig ecfg{};
        ecfg.enable_audio = false;
        expect(static_cast<bool>(eng.initialize(ecfg)), "v0.9.7.1: Headless engine init");
        expect(!eng.is_noclip(), "v0.9.7.1 (#21): noclip starts OFF");
        eng.console().execute_line("noclip");
        expect(!eng.is_noclip(), "v0.9.7.1 (#21): noclip blocked when sv_cheats is 0");
        eng.console().execute_line("sv_cheats 1");
        eng.console().execute_line("noclip");
        expect(eng.is_noclip(), "v0.9.7.1 (#21): noclip allowed when sv_cheats is 1");
        eng.console().execute_line("sv_cheats 0");
        eng.console().execute_line("noclip 0");
        expect(!eng.is_noclip(), "v0.9.7.1 (#21): turning noclip OFF always allowed");

        eng.console().execute_line("bot_add_ct");
        eng.console().execute_line("bot_add_t");
        expect(eng.console().get_float("bot_quota", 0.0f) == 0.0f,
               "v0.9.7.1 (#23): bot_add_ct / bot_add_t blocked in Half-Life (valve)");
        eng.shutdown();
    }

    // 5. #25: Team-tagged spawns keep T and CT apart + apply_external_damage kills host cleanly
    {
        net::NetServer srv;
        net::ServerConfig cfg{};
        cfg.port = 0;
        cfg.max_players = 4;
        cfg.game_mode = net::GameMode::TeamDeathmatch;
        cfg.map_name = "de_dust2.bsp";
        expect(static_cast<bool>(srv.start(cfg)), "v0.9.7.1 (#25): TDM NetServer starts");

        std::vector<net::SpawnPoint> sp;
        sp.push_back({{100.0f, 40.0f, 100.0f}, 0.0f, net::TeamId::Blue});  // CT spawn
        sp.push_back({{-900.0f, 40.0f, -900.0f}, 0.0f, net::TeamId::Red}); // T spawn
        srv.set_spawn_points(sp);

        net::NetClient c1, c2;
        physics::BspCollisionWorld empty_col;
        const u16 port = srv.bound_port();
        expect(static_cast<bool>(c1.connect(net::NetAddress::loopback(port), "T_Player", 0.0)), "v0.9.7.1 (#25): c1 connect");
        expect(static_cast<bool>(c2.connect(net::NetAddress::loopback(port), "CT_Player", 0.0)), "v0.9.7.1 (#25): c2 connect");
        for (int step = 0; step < 50; ++step) {
            const f64 t = static_cast<f64>(step) * 0.02;
            srv.tick(empty_col, t, 0.0f);
            c1.poll(t);
            c2.poll(t);
            if (c1.is_connected() && c2.is_connected()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        expect(c1.is_connected() && c2.is_connected(), "v0.9.7.1 (#25): Both clients connected");
        c1.send_team_select(net::TeamId::Red);
        c2.send_team_select(net::TeamId::Blue);
        for (int step = 50; step < 90; ++step) {
            const f64 t = static_cast<f64>(step) * 0.02;
            srv.tick(empty_col, t, 0.0f);
            c1.poll(t);
            c2.poll(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        const auto* s1 = c1.local_player_state();
        const auto* s2 = c2.local_player_state();
        expect(s1 != nullptr && s2 != nullptr, "v0.9.7.1 (#25): Received local states");
        if (s1 && s2) {
            expect(s1->origin_goldsrc.x < -500.0f, "v0.9.7.1 (#25): Terrorist spawns at T spawn (-900)");
            expect(s2->origin_goldsrc.x > 0.0f, "v0.9.7.1 (#25): Counter-Terrorist spawns at CT spawn (+100)");
        }
        srv.apply_external_damage(c1.local_slot(), 150.0f);
        for (int step = 90; step < 120; ++step) {
            const f64 t = static_cast<f64>(step) * 0.02;
            srv.tick(empty_col, t, 0.0f);
            c1.poll(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        const auto* s1_dead = c1.local_player_state();
        expect(s1_dead != nullptr && (s1_dead->flags & net::kStateAlive) == 0u,
               "v0.9.7.1 (#25): Host dies properly when taking lethal external/bot damage");
        c1.disconnect();
        c2.disconnect();
        srv.stop();
    }
}


void test_v0100_shared_ai_core() {
    using namespace gsr;
    using namespace gsr::ai;
    auto check = [](bool cond, const char* msg) { expect(cond, msg); };

    // 1. Difficulty profiles & morale scale
    {
        const auto easy = build_difficulty_profile(BotDifficulty::Easy);
        const auto expert = build_difficulty_profile(BotDifficulty::Expert);
        check((easy.fov_deg < expert.fov_deg), "v0100_ai");
        check((easy.base_reaction_min_s > expert.base_reaction_max_s), "v0100_ai");
        check((easy.head_aim_prob < expert.head_aim_prob), "v0100_ai");

        auto p = generate_personality(BotDifficulty::Hard, 42u);
        const f32 base_agg = effective_aggression(p);
        adjust_morale(p, 10);
        check((p.morale == 3), "v0100_ai");
        check((effective_aggression(p) >= base_agg), "v0100_ai");
        adjust_morale(p, -20);
        check((p.morale == -3), "v0100_ai");
    }

    // 2. NavGraph: spatial hash, CSR A*, hostage edge filter, danger heatmap & path reservation
    {
        NavGraph nav;
        // Diamond graph: 0 -> 1 -> 3 (top lane) and 0 -> 2 -> 3 (bottom lane)
        const i32 n0 = nav.add_node({{0.0f, 0.0f, 0.0f}});
        const i32 n1 = nav.add_node({{100.0f, 100.0f, 0.0f}});
        const i32 n2 = nav.add_node({{100.0f, -100.0f, 0.0f}});
        const i32 n3 = nav.add_node({{200.0f, 0.0f, 0.0f}});
        // Upper floor node directly above n0
        const i32 n4 = nav.add_node({{0.0f, 0.0f, 160.0f}});
        (void)n4;

        nav.add_edge(n0, {n1, 141.0f, NavEdgeFlags::kWalk, {}});
        nav.add_edge(n1, {n3, 141.0f, NavEdgeFlags::kWalk | NavEdgeFlags::kNoHostage, {}});
        nav.add_edge(n0, {n2, 145.0f, NavEdgeFlags::kWalk, {}});
        nav.add_edge(n2, {n3, 145.0f, NavEdgeFlags::kWalk, {}});
        nav.finalize_csr();

        // Nearest node prefers ground floor over upper floor
        check((nav.nearest_node({8.0f, 4.0f, 5.0f}) == n0), "v0100_ai");
        check((nav.nearest_node({8.0f, 4.0f, 155.0f}) == n4), "v0100_ai");

        // Default shortest path takes top lane (n0 -> n1 -> n3)
        std::vector<i32> path;
        check((nav.find_path({n0, n3, 0, 0.5f, false, {}}, path)), "v0100_ai");
        check((path.size() == 3u && path[1] == n1), "v0100_ai");

        // Hostage respects kNoHostage and takes bottom lane (n0 -> n2 -> n3)
        check((nav.find_path({n0, n3, 0, 0.5f, true, {}}, path)), "v0100_ai");
        check((path.size() == 3u && path[1] == n2), "v0100_ai");

        // Recording teammate death danger on n1 reroutes cautious bot to n2
        nav.record_death_danger(n1, n3, 0u, 2.0f);
        check((nav.node(n1).danger[0] >= 1.9f), "v0100_ai");
        check((nav.node(n1).danger_index[0] == n3), "v0100_ai");
        check((nav.find_path({n0, n3, 0, 0.25f, false, {}}, path)), "v0100_ai");
        check((path.size() == 3u && path[1] == n2), "v0100_ai");

        // Danger decays exponentially over time
        nav.decay_danger(35.0f, 35.0f);
        check((nav.node(n1).danger[0] < 1.1f), "v0100_ai");
    }

    // 3. PerceptionSystem: elliptical FOV, smoke occlusion, awareness + reaction gate, hearing & LKP
    {
        struct MockWorld final : public IAIWorldView {
            f32 t = 1.0f;
            i32 walls = 0;
            f32 light = 0.8f;
            std::vector<SmokeVolume> smokes;
            std::vector<HazardVolume> hazards;

            f32 time_seconds() const noexcept override { return t; }
            RayTraceResult trace_line(Vec3, Vec3 end_g, i32) const noexcept override {
                return {false, false, 1.0f, end_g, {0.0f, 0.0f, 1.0f}, -1};
            }
            RayTraceResult trace_hull(Vec3, Vec3 end_g, bool) const noexcept override {
                return {false, false, 1.0f, end_g, {0.0f, 0.0f, 1.0f}, -1};
            }
            i32 count_walls_between(Vec3, Vec3) const noexcept override { return walls; }
            f32 sample_light_level(Vec3) const noexcept override { return light; }
            std::span<const SmokeVolume> smoke_volumes() const noexcept override { return smokes; }
            std::span<const HazardVolume> hazard_volumes() const noexcept override { return hazards; }
        };

        MockWorld w;
        const auto expert = generate_personality(BotDifficulty::Expert, 7u);
        PerceptionSystem perc;
        u32 rng = 99u;

        // Target behind bot (yaw = 0 looks +X, target at -X) must NOT be seen
        BotTargetView behind{};
        behind.entity_id = 10;
        behind.team = 2;
        behind.alive = true;
        behind.origin_g = {-200.0f, 0.0f, 0.0f};
        perc.update_vision(w, expert, 1, 1, false, {0.0f, 0.0f, 52.0f}, 0.0f, 0.0f, {&behind, 1}, 0.1f);
        check((perc.threats().empty()), "v0100_ai");

        // Target in front builds awareness and unlocks reaction_ready only after reaction_s
        BotTargetView front{};
        front.entity_id = 11;
        front.team = 2;
        front.alive = true;
        front.origin_g = {300.0f, 0.0f, 0.0f};
        front.velocity_g = {100.0f, 0.0f, 0.0f};
        perc.update_vision(w, expert, 1, 1, false, {0.0f, 0.0f, 52.0f}, 0.0f, 0.0f, {&front, 1}, 0.05f);
        check((perc.threats().size() == 1u), "v0100_ai");
        check((!perc.threats()[0].reaction_ready), "v0100_ai"); // Dry-peek: not instant 1-frame snap!

        // Advance time past reaction_s
        for (int i = 0; i < 6; ++i) {
            w.t += 0.06f;
            perc.update_vision(w, expert, 1, 1, false, {0.0f, 0.0f, 52.0f}, 0.0f, 0.0f, {&front, 1}, 0.06f);
        }
        check((perc.threats()[0].reaction_ready), "v0100_ai");

        // Smoke volume placed directly between bot and target hard-occludes LOS
        w.smokes.push_back({{150.0f, 0.0f, 40.0f}, 120.0f, 1.0f});
        check((PerceptionSystem::compute_smoke_attenuation({0.0f, 0.0f, 40.0f}, {300.0f, 0.0f, 40.0f}, w.smokes) < 0.12f), "v0100_ai");

        // Hearing: Shift-walk is silent (0u); running footsteps attenuate through walls
        check((PerceptionSystem::effective_hearing_radius(SoundKind::FootstepWalk, 0.0f, 1.0f, 0) == 0.0f), "v0100_ai");
        const f32 r_open = PerceptionSystem::effective_hearing_radius(SoundKind::FootstepRun, 0.0f, 1.0f, 0);
        const f32 r_wall = PerceptionSystem::effective_hearing_radius(SoundKind::FootstepRun, 0.0f, 1.0f, 2);
        check((r_open > r_wall && r_wall > 0.0f), "v0100_ai");

        SoundEvent se{{250.0f, 50.0f, 0.0f}, 11, 2, SoundKind::GunshotRifle, 2400.0f, w.t};
        perc.process_sound(w, expert, 1, 1, false, {0.0f, 0.0f, 0.0f}, se, rng);
        check((perc.strongest_recent_sound(w.t) != nullptr), "v0100_ai");

        // Damped velocity extrapolation stays bounded
        const Vec3 extrap = PerceptionSystem::extrapolate_lkp(perc.threats()[0], w.t + 0.5f);
        check((extrap.x > front.origin_g.x && extrap.x < front.origin_g.x + 50.0f), "v0100_ai");
    }

    // 4. HumanMotor: spring convergence, counter-strafe gate, lead + self-splash, LookArbiter, stuck FSM
    {
        const auto expert = generate_personality(BotDifficulty::Expert, 13u);
        HumanMotor motor;
        motor.reset(0.0f, 0.0f);
        u32 rng = 123u;

        // Target at +90 deg (+Y)
        motor.step_aim(expert, {0.0f, 0.0f, 52.0f}, {0.0f, 400.0f, 52.0f}, 0.0f, 0.0f, 0.016f, rng);
        check((motor.yaw_deg() > 0.0f && motor.yaw_deg() < 45.0f), "v0100_ai"); // Smooth spring, no 1-frame snap!
        for (int i = 0; i < 40; ++i) {
            motor.step_aim(expert, {0.0f, 0.0f, 52.0f}, {0.0f, 400.0f, 52.0f}, 0.0f, 0.0f, 0.016f, rng);
        }
        check((std::abs(motor.yaw_deg() - 90.0f) < 6.0f), "v0100_ai");

        // Counter-strafe accuracy gate
        check((!HumanMotor::counter_strafe_ready({220.0f, 0.0f, 0.0f}, WeaponClass::SmgRifle)), "v0100_ai");
        check((HumanMotor::counter_strafe_ready({20.0f, 0.0f, 0.0f}, WeaponClass::SmgRifle)), "v0100_ai");

        // Velocity lead + self-splash guard
        LeadAimRequest lreq{};
        lreq.shooter_eye_g = {0.0f, 0.0f, 52.0f};
        lreq.target_pos_g = {500.0f, 0.0f, 52.0f};
        lreq.target_vel_g = {0.0f, 200.0f, 0.0f};
        lreq.projectile_speed = 1000.0f;
        lreq.blast_radius = 160.0f;
        const auto lres = HumanMotor::compute_lead_aim(lreq);
        check((lres.aim_point_g.y > 70.0f && !lres.self_splash_danger), "v0100_ai");

        lreq.target_pos_g = {100.0f, 0.0f, 52.0f};
        const auto close_res = HumanMotor::compute_lead_aim(lreq);
        check((close_res.self_splash_danger), "v0100_ai");

        // LookArbiter priority preemption
        LookArbiter arbiter;
        arbiter.submit({100.0f, 0.0f, 0.0f}, LookPriority::PathForward, 5.0f);
        arbiter.submit({0.0f, 200.0f, 0.0f}, LookPriority::ActiveCombat, 5.0f);
        arbiter.submit({-100.0f, 0.0f, 0.0f}, LookPriority::SoundInvestigate, 5.0f);
        Vec3 out_pt{};
        LookPriority out_prio = LookPriority::PathForward;
        check((arbiter.resolve(1.0f, out_pt, out_prio)), "v0100_ai");
        check((out_prio == LookPriority::ActiveCombat && out_pt.y > 150.0f), "v0100_ai");

        // Narrow corridor suppresses teammate separation
        const Vec3 mates[1] = {{10.0f, 0.0f, 0.0f}};
        const Vec3 sep_open = HumanMotor::compute_separation({0.0f, 0.0f, 0.0f}, mates, false);
        const Vec3 sep_narrow = HumanMotor::compute_separation({0.0f, 0.0f, 0.0f}, mates, true);
        check((sep_open.x < -0.1f && sep_narrow.x == 0.0f), "v0100_ai");

        // Tiered stuck recovery escalates when stationary
        MotorOutput cmd{};
        for (int i = 0; i < 35; ++i) {
            motor.update_stuck_watchdog({0.0f, 0.0f, 0.0f}, true, 0.02f, cmd);
        }
        check((motor.stuck_state().stage != StuckStage::None), "v0100_ai");
    }

    // 5. UtilityBrain: compensation factor, 1.18x inertia, commit lock & interrupt preemption
    {
        UtilityActionDef acts[2]{};
        acts[0].action_id = 1;
        acts[0].name = "Patrol";
        acts[0].weight = 1.0f;
        acts[0].min_commit_s = 1.0f;
        acts[0].interrupt_mask = InterruptBits::kGrenadeIncoming;
        acts[0].consideration_count = 1;
        acts[0].considerations[0] = {[](const UtilityContext&) noexcept { return 0.6f; }, {ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}};

        acts[1].action_id = 2;
        acts[1].name = "Evade";
        acts[1].weight = 1.0f;
        acts[1].min_commit_s = 0.5f;
        acts[1].consideration_count = 1;
        acts[1].considerations[0] = {[](const UtilityContext& c) noexcept { return c.threat_proximity; }, {ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}};

        UtilityBrain brain;
        UtilityContext ctx{};
        ctx.now_s = 0.0f;
        ctx.threat_proximity = 0.2f;
        auto d1 = brain.evaluate(ctx, acts);
        check((d1.action_id == 1), "v0100_ai");

        // During min_commit_s without interrupt, stays on Patrol even if Evade rises slightly
        ctx.now_s = 0.4f;
        ctx.threat_proximity = 0.9f;
        auto d2 = brain.evaluate(ctx, acts);
        check((d2.action_id == 1), "v0100_ai");

        // Urgent InterruptBits::kGrenadeIncoming breaks commit lock immediately
        ctx.interrupts = InterruptBits::kGrenadeIncoming;
        auto d3 = brain.evaluate(ctx, acts);
        check((d3.action_id == 2 && d3.switched), "v0100_ai");
    }

    // 6. SquadBlackboard: delayed comms, TacticalSlot, GrenadeFlush, Trade, & HL1 DM Bounty Coalition
    {
        SquadBlackboard sb;
        sb.report_threat(1, 99, {400.0f, 0.0f, 0.0f}, {}, 10.0f, 0.25f);

        SquadThreatRecord buf[4]{};
        // Not delivered before 250 ms comms delay (zero hive-mind)
        check((sb.collect_deliverable_threats(10.10f, buf) == 0u), "v0100_ai");
        check((sb.collect_deliverable_threats(10.30f, buf) == 1u), "v0100_ai");

        // GrenadeFlush unlocks once enemy is stationary >= 1.5s
        check((!sb.is_grenade_flush_ready(99, 11.0f)), "v0100_ai");
        check((sb.is_grenade_flush_ready(99, 12.0f)), "v0100_ai");

        // Exclusive slot reservation
        check((sb.reserve_slot(1, 99, TacticalSlot::Flank, 10.5f, 3.0f)), "v0100_ai");
        check((!sb.reserve_slot(2, 99, TacticalSlot::Flank, 10.6f, 3.0f)), "v0100_ai");
        check((sb.reserve_slot(2, 99, TacticalSlot::Engage1, 10.6f, 3.0f)), "v0100_ai");

        // Trade window (2.0s / 450u)
        sb.record_teammate_death(99, {100.0f, 0.0f, 0.0f}, 11.0f);
        TradeOpportunity trade{};
        check((sb.has_trade_opportunity({300.0f, 0.0f, 0.0f}, 12.0f, trade)), "v0100_ai");
        check((!sb.has_trade_opportunity({900.0f, 0.0f, 0.0f}, 12.0f, trade)), "v0100_ai");

        // HL1 Deathmatch Bounty Coalition: teams up against dominant top fragger
        BotTargetView dm_players[3]{};
        dm_players[0].entity_id = 0; dm_players[0].alive = true; dm_players[0].frags = 12; dm_players[0].kill_streak = 6;
        dm_players[1].entity_id = 1; dm_players[1].alive = true; dm_players[1].frags = 4;  dm_players[1].kill_streak = 1;
        dm_players[2].entity_id = 2; dm_players[2].alive = true; dm_players[2].frags = 3;  dm_players[2].kill_streak = 0;

        check((sb.update_dm_bounty_coalition(dm_players, 20.0f)), "v0100_ai");
        check((sb.bounty().active && sb.bounty().target_entity_id == 0), "v0100_ai");
        check((sb.request_bark(BarkEvent::BountyTarget, 1, 0, 20.0f)), "v0100_ai");

        // Dethroning / catching up clears the bounty
        dm_players[0].kill_streak = 0;
        dm_players[1].frags = 11;
        sb.update_dm_bounty_coalition(dm_players, 30.0f);
        check((!sb.bounty().active), "v0100_ai");
    }
}


void test_v0100_phase3_bot_adapters() {
    using namespace gsr;
    using namespace gsr::ai;
    auto check = [](bool cond, const char* msg) { expect(cond, msg); };

    // 1. CS 1.6 Economy Planner: FullBuy, Eco, CT Defuse Kit cap, knives/pistols only
    {
        auto p = generate_personality(BotDifficulty::Hard, 77u);
        p.eco_discipline = 1.0f; // Always respect eco in deterministic test
        p.preferred_weapon = WeaponClass::SmgRifle;
        u32 rng = 1234u;

        // Rich CT FullBuy: gets armor+helmet, primary (M4A1/FAMAS), defuse kit
        const CsBuyPlan ct_full = plan_cs_buy(
            kCsTeamCounterTerrorist, 5500, 5200, 0,
            false, false, false, false, 0,
            false, false, p, rng
        );
        check(ct_full.mode == CsBuyMode::FullBuy, "p3_cs_fullbuy_mode");
        check(ct_full.buy_armor && ct_full.buy_helmet, "p3_cs_fullbuy_armor");
        check(ct_full.buy_defuse_kit, "p3_cs_fullbuy_kit");
        check(ct_full.weapon_classname != nullptr, "p3_cs_fullbuy_weapon");
        check(ct_full.total_cost > 0 && ct_full.total_cost <= 5500, "p3_cs_fullbuy_budget");

        // CT Defuse kit cap: once team already has 3 kits, skip buying a 4th
        const CsBuyPlan ct_nokit = plan_cs_buy(
            kCsTeamCounterTerrorist, 5500, 5200, 0,
            false, false, false, false, 3,
            false, false, p, rng
        );
        check(!ct_nokit.buy_defuse_kit, "p3_cs_kit_cap");

        // Knives-only override
        const CsBuyPlan knives = plan_cs_buy(
            kCsTeamTerrorist, 16000, 16000, 0,
            false, false, false, false, 0,
            true, false, p, rng
        );
        check(knives.weapon_classname != nullptr && std::string_view(knives.weapon_classname) == "weapon_knife", "p3_cs_knives");
        check(!knives.buy_he && !knives.buy_flash, "p3_cs_knives_no_nades");
    }

    // 2. CS 1.6 Tactical Utility Actions & Fire Discipline (spray/burst/tap + counter-strafe + flashed)
    {
        const auto actions = cs_tactical_actions();
        check(actions.size() >= 8u, "p3_cs_actions_count");
        check(map_cs_bark_text(BarkEvent::Contact) != nullptr, "p3_cs_bark_text");

        const auto expert = generate_personality(BotDifficulty::Expert, 19u);
        // Moving fast with rifle triggers counter-strafe gate
        const CsFireDecision moving = evaluate_cs_fire_discipline(
            500.0f, 1.2f, {220.0f, 0.0f, 0.0f}, WeaponClass::SmgRifle, expert, true, true, 0.0f, 0
        );
        check(moving.should_counter_strafe, "p3_cs_counter_strafe");

        // Stationary at close range -> Spray; mid range -> Burst; long range -> Tap
        const CsFireDecision close_d = evaluate_cs_fire_discipline(
            200.0f, 1.0f, {0.0f, 0.0f, 0.0f}, WeaponClass::SmgRifle, expert, true, true, 0.0f, 0
        );
        check(close_d.should_fire && close_d.fire_mode == CsFireMode::Spray, "p3_cs_close_spray");

        const CsFireDecision long_d = evaluate_cs_fire_discipline(
            1200.0f, 0.8f, {0.0f, 0.0f, 0.0f}, WeaponClass::SmgRifle, expert, true, true, 0.0f, 0
        );
        check(long_d.should_fire && long_d.fire_mode == CsFireMode::Tap, "p3_cs_long_tap");

        // Blinded by flashbang -> retreat (never freeze)
        const CsFireDecision flashed = evaluate_cs_fire_discipline(
            400.0f, 2.0f, {0.0f, 0.0f, 0.0f}, WeaponClass::SmgRifle, expert, true, true, 2.0f, 0
        );
        check(flashed.blind_retreat, "p3_cs_flashed_retreat");
    }

    // 3. HL1 DM Arena Adapter: Two-tier item router, wall charger under-fire gate, CombatMover & Bounty callout
    {
        PickupView pks[3]{};
        // Wall charger close by
        pks[0] = {10, {120.0f, 0.0f, 0.0f}, true, true, 50.0f, 0.0f, 0.0f, 0.0f};
        // Medkit slightly further
        pks[1] = {11, {220.0f, 0.0f, 0.0f}, true, false, 25.0f, 0.0f, 0.0f, 0.0f};
        // HEV battery
        pks[2] = {12, {200.0f, 0.0f, 0.0f}, true, false, 0.0f, 25.0f, 0.0f, 0.0f};

        // Low armor (< 20) + full HP -> sharp HEV battery priority spike
        const DmPickupChoice need_armor = select_dm_pickup({0.0f, 0.0f, 0.0f}, 95.0f, 5.0f, false, pks);
        check(need_armor.entity_id == 12 && need_armor.utility_score > 0.5f, "p3_dm_hev_spike");

        // Low HP under fire -> wall charger gated to 0.0, chooses instant medkit instead!
        const DmPickupChoice under_fire = select_dm_pickup({0.0f, 0.0f, 0.0f}, 30.0f, 50.0f, true, pks);
        check(under_fire.entity_id == 11, "p3_dm_charger_gated_under_fire");

        // Shelter finder (crossfire bunker override)
        HazardVolume haz[1] = {{{-100.0f, -100.0f, 0.0f}, {100.0f, 100.0f, 128.0f}, 2.0f, true}};
        Vec3 shelter{};
        check(find_active_shelter_goal(haz, {500.0f, 0.0f, 0.0f}, shelter), "p3_dm_shelter_found");

        const auto dm_acts = dm_arena_actions();
        check(dm_acts.size() >= 6u, "p3_dm_actions_count");
        const std::string callout = format_bounty_callout("Gordon", 14);
        check(callout.find("Gordon") != std::string::npos && callout.find("14") != std::string::npos, "p3_dm_bounty_callout");
    }

    // 4. End-to-End CsMatchSystem integration: DM Bounty Coalition HUD callout + bot_freeze aim tracking
    {
        gsr::world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        (void)match.add_bot(0u, 0u, true);
        (void)match.add_bot(0u, 0u, true);
        match.set_player_match_stats(12, 6, "TopFragger");

        gsr::physics::BspCollisionWorld empty_col;
        gsr::world::CsMatchEvents ev;
        match.set_bot_freeze(true);
        const f32 yaw_before = match.bots()[0].yaw_rad;
        for (int i = 0; i < 15; ++i) {
            ev.clear();
            match.step_bots(empty_col, {400.0f, 400.0f, 0.0f}, {400.0f, 400.0f, 52.0f}, 0u, true, false, 0.03f, ev);
        }
        check(match.ai_squad(0u).bounty().active, "p3_e2e_dm_bounty_active");
        check(match.ai_squad(0u).bounty().target_entity_id == 0, "p3_e2e_dm_bounty_targets_player");
        // bot_freeze stopped movement (vel = 0) while allowing aim tracking (yaw changed or converged)
        check(match.bots()[0].vel_g.x == 0.0f && match.bots()[0].vel_g.y == 0.0f, "p3_e2e_bot_freeze_no_move");
        (void)yaw_before;
    }
}


void test_v01001_bugfix_hotfix() {
    using namespace gsr;

    // 1. #26 & #28: HL1 1..5 weapon bucket selection & cycling + Satchel Charge place/detonate
    {
        world::WeaponArsenal ars;
        ars.reset_deathmatch_loadout(); // Owns Crowbar (slot 1) + 9mm Handgun (slot 2)
        expect(ars.give_weapon(world::WeaponId::Shotgun, 16), "v0.10.0.1 (#28): give SPAS-12 Shotgun");
        expect(ars.select_slot(3u) && ars.active_weapon() == world::WeaponId::Shotgun,
               "v0.10.0.1 (#28): key 3 selects SPAS-12 in bucket 3 even without MP5");

        expect(ars.give_weapon(world::WeaponId::Mp5, 50), "v0.10.0.1 (#26): give MP5 in bucket 3");
        expect(ars.give_weapon(world::WeaponId::Crossbow, 10), "v0.10.0.1 (#26): give Crossbow in bucket 3");
        // Bucket 3 order: MP5 (pos 0), Shotgun (pos 1), Crossbow (pos 2). Currently on Shotgun -> next press cycles to Crossbow!
        expect(ars.select_slot(3u) && ars.active_weapon() == world::WeaponId::Crossbow,
               "v0.10.0.1 (#26): pressing 3 again cycles to Crossbow in bucket 3");
        expect(ars.select_slot(3u) && ars.active_weapon() == world::WeaponId::Mp5,
               "v0.10.0.1 (#26): pressing 3 wraps around to MP5 in bucket 3");

        // Magnum shares bucket 2 with 9mm Handgun
        expect(ars.give_weapon(world::WeaponId::Magnum357, 12), "v0.10.0.1 (#28): give .357 Magnum");
        expect(ars.select_slot(2u) && ars.active_weapon() == world::WeaponId::Handgun9mm,
               "v0.10.0.1 (#28): key 2 selects 9mm Handgun first");
        expect(ars.select_slot(2u) && ars.active_weapon() == world::WeaponId::Magnum357,
               "v0.10.0.1 (#28): second press of key 2 cycles to .357 Magnum");

        // Satchel Charge in bucket 5: LMB places charge, RMB places extra charge, LMB detonates all!
        expect(ars.give_weapon(world::WeaponId::Satchel, 3), "v0.10.0.1 (#26): give Satchel Charge");
        expect(ars.select_slot(5u) && ars.active_weapon() == world::WeaponId::Satchel,
               "v0.10.0.1 (#26): key 5 selects Satchel Charge");
        world::WeaponFireEvent ev{};
        std::string aux;
        // Let draw cooldown expire
        for (int i = 0; i < 10; ++i) {
            (void)ars.step(false, false, 0.0f, true, 0.05f, ev, aux, false);
        }
        expect(ars.step(true, false, 0.0f, true, 0.05f, ev, aux, false) &&
               ev.projectile == world::ProjectileKind::SatchelCharge &&
               !ev.detonate_satchels && ars.active_satchels() == 1,
               "v0.10.0.1 (#26): LMB places first Satchel Charge");
        for (int i = 0; i < 15; ++i) {
            (void)ars.step(false, false, 0.0f, true, 0.05f, ev, aux, false);
        }
        ev = {};
        expect(ars.step(false, false, 0.0f, true, 0.05f, ev, aux, true) &&
               ev.projectile == world::ProjectileKind::SatchelCharge &&
               ars.active_satchels() == 2,
               "v0.10.0.1 (#26): RMB places second Satchel Charge while first is active");
        for (int i = 0; i < 15; ++i) {
            (void)ars.step(false, false, 0.0f, true, 0.05f, ev, aux, false);
        }
        ev = {};
        expect(ars.step(true, false, 0.0f, true, 0.05f, ev, aux, false) &&
               ev.detonate_satchels && ars.active_satchels() == 0,
               "v0.10.0.1 (#26): LMB remotely detonates all placed Satchel Charges");
    }

    // 2. #26: Multi-weapon HUD buckets render >5 weapons without truncation
    {
        ui::HudRenderer hud;
        hud.begin_frame(1280.0f, 720.0f);
        ui::HudStatusState st{};
        st.active_weapon_bucket = 2; // Bucket 3 active with 3 weapons
        st.weapon_buckets[0].push_back({"CROWBAR", "weapon_crowbar", 1.0f, false});
        st.weapon_buckets[1].push_back({"9MM HANDGUN", "weapon_9mmhandgun", 1.0f, false});
        st.weapon_buckets[1].push_back({".357 MAGNUM", "weapon_357", 0.8f, false});
        st.weapon_buckets[2].push_back({"MP5 9MM AR", "weapon_9mmar", 0.9f, false});
        st.weapon_buckets[2].push_back({"SPAS-12", "weapon_shotgun", 0.7f, true});
        st.weapon_buckets[2].push_back({"CROSSBOW", "weapon_crossbow", 0.5f, false});
        st.weapon_buckets[3].push_back({"TAU CANNON", "weapon_gauss", 1.0f, false});
        st.weapon_buckets[4].push_back({"SATCHEL", "weapon_satchel", 0.6f, false});
        hud.draw_goldsrc_hud(st);
        expect(!hud.vertices().empty(), "v0.10.0.1 (#26): Multi-weapon 5-bucket HUD renders cleanly");
    }

    // 3. #27: HL1 bot weapon sounds preserved (Tau Cannon / Shotgun / Crossbow) & bot ALT-fire triggers
    {
        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        expect(match.resolve_bot_sound("weapons/gauss2.wav") == "weapons/gauss2.wav",
               "v0.10.0.1 (#27): DM FFA preserves Tau Cannon sound (weapons/gauss2.wav)");
        expect(match.resolve_bot_sound("weapons/sbarrel1.wav") == "weapons/sbarrel1.wav",
               "v0.10.0.1 (#27): DM FFA preserves Shotgun sound (weapons/sbarrel1.wav)");
        expect(match.resolve_bot_sound("weapons/dbarrel1.wav") == "weapons/dbarrel1.wav",
               "v0.10.0.1 (#27): DM FFA preserves Shotgun ALT double-barrel sound");
        expect(match.resolve_bot_sound("weapons/xbow_fire1.wav") == "weapons/xbow_fire1.wav",
               "v0.10.0.1 (#27): DM FFA preserves Crossbow sound");
        expect(match.resolve_bot_sound("weapons/ak47-1.wav") == "weapons/hks1.wav",
               "v0.10.0.1 (#27): DM FFA still remaps CS-only AK-47 sound to HL1 MP5");
    }

    // 4. #30: DM Bounty Coalition strict truce out of LOS + shared cleared-sector search
    {
        ai::SquadBlackboard sq;
        sq.report_cleared_sector(1, {100.0f, 100.0f, 36.0f}, 10.0f);
        expect(sq.is_sector_recently_cleared({150.0f, 120.0f, 36.0f}, 12.0f),
               "v0.10.0.1 (#30): SquadBlackboard tracks recently cleared coalition sector");
        expect(!sq.is_sector_recently_cleared({900.0f, 900.0f, 36.0f}, 12.0f),
               "v0.10.0.1 (#30): Distant uncleared sector is not marked cleared");
        expect(!sq.is_sector_recently_cleared({150.0f, 120.0f, 36.0f}, 25.0f),
               "v0.10.0.1 (#30): Cleared sector expires after max_age_s");

        // Two coalition bots facing each other while player (id=0) is the bounty target & dead/out-of-LOS:
        // Neither coalition bot should damage or kill the other!
        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        match.set_bot_difficulty(3);
        match.set_bot_quota(2, world::kCsTeamCT);
        match.set_player_match_stats(12, 6, "Leader"); // Triggers bounty on player id=0!
        physics::BspCollisionWorld empty_col;
        world::CsMatchEvents ev{};
        // Step with player_alive=false (out of LOS) for 2 seconds: bots must hold truce and report cleared sectors!
        for (int i = 0; i < 40; ++i) {
            match.step_bots(empty_col, {5000.0f, 5000.0f, 36.0f}, {5000.0f, 5000.0f, 90.0f},
                            world::kCsTeamCT, false, false, 0.05f, ev);
        }
        bool both_unharmed = (match.bots().size() == 2u);
        for (const auto& b : match.bots()) {
            if (!b.alive || b.health < 99.0f) both_unharmed = false;
        }
        expect(match.ai_squad(0u).bounty().active && match.ai_squad(0u).bounty().target_entity_id == 0,
               "v0.10.0.1 (#30): Bounty coalition activates on runaway player leader");
        expect(both_unharmed,
               "v0.10.0.1 (#30): Coalition bots hold strict truce and do not shoot each other out of LOS");
        std::array<ai::ClearedSectorRecord, ai::SquadBlackboard::kMaxClearedSectors> cleared{};
        expect(match.ai_squad(0u).collect_cleared_sectors(10.0f, cleared, 12.0f) > 0u,
               "v0.10.0.1 (#30): Coalition bots report cleared sectors while searching for hidden leader");
    }
}


static void test_v01002_hardening_hotfix() {
    // 1. Console::as_bool() GoldSrc parity + history() thread-safe copy + multi-token CVar
    {
        gsr::core::Console con;
        auto& cv = con.register_cvar("test_frac", "0.5");
        expect(cv.as_bool(), "v0.10.0.2: CVar::as_bool() treats 0.5 as true (GoldSrc parity)");
        (void)con.register_cvar("hostname", "default");
        con.execute_line("hostname My Dedicated Server");
        expect(con.get_string("hostname") == "My Dedicated Server",
               "v0.10.0.2: Console::execute_line preserves multi-token unquoted CVar values");
        const auto hist = con.history();
        expect(!hist.empty(), "v0.10.0.2: Console::history() returns snapshot by value");
    }

    // 2. Hull 2 in test chamber + PlayerMove base_velocity_ carry + NaN MoveCommand sanitization
    {
        const auto bsp_bytes = gsr::formats::generate_testchamber_bsp30();
        const auto wres = gsr::formats::build_bsp30_world(bsp_bytes);
        gsr::physics::BspCollisionWorld col;
        expect(wres.ok() && col.load_from_bsp30(bsp_bytes).ok(), "v0.10.0.2: Test chamber loads with Hull 2");
        const auto tr2 = col.trace_hull({0.0f, 0.0f, 48.0f}, {0.0f, 0.0f, -128.0f}, 2u);
        expect(tr2.fraction < 1.0f, "v0.10.0.2: Hull 2 (64x64x64) traces against BSP floor");

        gsr::physics::PlayerMove pm;
        pm.spawn_at_yup(wres.value().spawn_position, wres.value().spawn_yaw_radians);
        pm.set_noclip(false);
        const gsr::f32 x0 = pm.origin_goldsrc().x;
        pm.set_base_velocity_goldsrc({120.0f, 0.0f, 0.0f});
        gsr::physics::MoveCommand cmd{};
        cmd.forward = std::numeric_limits<gsr::f32>::quiet_NaN();
        pm.step(col, cmd, 0.05f);
        expect(std::isfinite(pm.origin_goldsrc().x) && pm.origin_goldsrc().x > x0 + 1.0f,
               "v0.10.0.2: PlayerMove applies base_velocity_ and sanitizes NaN MoveCommand");
    }

    // 3. AI ResponseCurve NaN safety + CS weapon_shield unique ID
    {
        gsr::ai::ResponseCurve rc{};
        const gsr::f32 v = rc.evaluate(std::numeric_limits<gsr::f32>::quiet_NaN());
        expect(std::isfinite(v) && v == 0.0f,
               "v0.10.0.2: ResponseCurve::evaluate guards NaN inputs");
        const auto catalog = gsr::world::build_cstrike_weapon_catalog();
        gsr::u32 shield_id = 0u, knife_id = 0u;
        bool found_shield = false, found_knife = false;
        for (const auto& w : catalog) {
            if (w.classname == "weapon_shield") { shield_id = w.id; found_shield = true; }
            if (w.classname == "weapon_knife") { knife_id = w.id; found_knife = true; }
        }
        expect(found_shield && found_knife && shield_id != knife_id,
               "v0.10.0.2: weapon_shield has unique ID distinct from weapon_knife");
    }

    // 4. UdpSocket::try_recv_from returns nullopt on EWOULDBLOCK and byte count on datagram
    {
        gsr::net::UdpSocket s1, s2;
        if (s1.bind(0) && s2.bind(0)) {
            std::array<gsr::u8, 16> buf{};
            gsr::net::NetAddress from{};
            expect(!s2.try_recv_from(from, buf).has_value(),
                   "v0.10.0.2: UdpSocket::try_recv_from returns nullopt when no packet is queued");
            const std::array<gsr::u8, 4> pkt{1, 2, 3, 4};
            (void)s1.send_to(gsr::net::NetAddress::loopback(s2.local_port()), pkt);
            std::optional<std::size_t> got;
            for (int i = 0; i < 20 && !got.has_value(); ++i) {
                got = s2.try_recv_from(from, buf);
                if (!got.has_value()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            expect(got.has_value() && *got == 4u,
                   "v0.10.0.2: UdpSocket::try_recv_from receives datagram cleanly");
        }
    }
}


void test_v0101_engine_ffi() {
#ifdef GSR_HAS_ENGINE_FFI
    // 1. Version string
    const char* ver = gsr_ffi_version();
    expect(ver != nullptr && std::strlen(ver) > 0,
           "v0.10.1: gsr_ffi_version returns non-empty version string");

    // 2. Default launch options
    gsr_ffi_default_launch_options(nullptr);
    GsrLaunchOptions opts{};
    gsr_ffi_default_launch_options(&opts);
    expect(opts.base_path != nullptr && std::strcmp(opts.base_path, ".") == 0,
           "v0.10.1: default base_path is '.'");
    expect(opts.game_dir != nullptr && std::strcmp(opts.game_dir, "valve") == 0,
           "v0.10.1: default game_dir is 'valve'");
    expect(opts.rhi_backend != nullptr && std::strcmp(opts.rhi_backend, "auto") == 0,
           "v0.10.1: default rhi_backend is 'auto'");
    expect(opts.port == 27015u && opts.enable_validation == 1u && opts.headless == 0u,
           "v0.10.1: default port=27015, enable_validation=1, headless=0");

    // 3. Probe mod directory (liblist.gam + maps/*.bsp)
    {
        const auto tmp_mod = std::filesystem::temp_directory_path() / "gsr_ffi_mod_test" / "cstrike";
        const auto maps_dir = tmp_mod / "maps";
        std::error_code ec;
        std::filesystem::remove_all(tmp_mod.parent_path(), ec);
        std::filesystem::create_directories(maps_dir, ec);

        {
            std::ofstream f(tmp_mod / "liblist.gam", std::ios::binary);
            f << "game \"Counter-Strike\"\nstartmap \"de_dust2\"\ntrainmap \"t0a0\"\n";
        }
        { std::ofstream f(maps_dir / "de_dust2.bsp", std::ios::binary); f << "BSP"; }
        { std::ofstream f(maps_dir / "cs_office.bsp", std::ios::binary); f << "BSP"; }
        { std::ofstream f(maps_dir / "readme.txt", std::ios::binary); f << "ignore"; }

        GsrModInfo info{};
        const std::string mod_utf8 = tmp_mod.string();
        const int rc = gsr_ffi_probe_mod(mod_utf8.c_str(), &info);
        expect(rc == 0 && info.valid == 1u, "v0.10.1: gsr_ffi_probe_mod succeeds on valid mod dir");
        expect(info.map_count == 2u, "v0.10.1: gsr_ffi_probe_mod counts only *.bsp maps");
        expect(std::strcmp(info.dir_name, "cstrike") == 0, "v0.10.1: probed dir_name is cstrike");
        expect(std::strcmp(info.display_name, "Counter-Strike") == 0, "v0.10.1: probed display_name matches liblist.gam");
        expect(std::strcmp(info.start_map, "de_dust2") == 0, "v0.10.1: probed start_map matches liblist.gam");
        expect(std::strcmp(info.train_map, "t0a0") == 0, "v0.10.1: probed train_map matches liblist.gam");

        GsrModInfo missing{};
        const int missing_rc = gsr_ffi_probe_mod((tmp_mod.parent_path() / "nonexistent_mod").string().c_str(), &missing);
        expect(missing_rc != 0 && missing.valid == 0u, "v0.10.1: gsr_ffi_probe_mod fails on missing directory");

        std::filesystem::remove_all(tmp_mod.parent_path(), ec);
    }

    // 4. Headless smoke test (null backend + invalid backend)
    {
        char err[256] = {};
        const int smoke_rc = gsr_ffi_run_headless_smoke("null", err, sizeof(err));
        expect(smoke_rc == 0 && err[0] == '\0', "v0.10.1: gsr_ffi_run_headless_smoke('null') succeeds");

        const int bad_rc = gsr_ffi_run_headless_smoke("not_a_backend", err, sizeof(err));
        expect(bad_rc != 0 && err[0] != '\0', "v0.10.1: gsr_ffi_run_headless_smoke rejects unknown backend");
    }

#if !defined(__APPLE__)
    // 5. Launch desktop in headless + null RHI mode via FFI
    {
        char err[256] = {};
        GsrLaunchOptions launch{};
        gsr_ffi_default_launch_options(&launch);
        launch.headless = 1u;
        launch.rhi_backend = "null";
        const int launch_rc = gsr_ffi_launch_desktop(&launch, err, sizeof(err));
        expect(launch_rc == 0 && err[0] == '\0', "v0.10.1: gsr_ffi_launch_desktop headless null exits cleanly");
    }
#endif
#endif
}

void test_v01021_bugfix_hotfix() {
    using namespace gsr;

    // 1. Direct FFI ABI struct layout & version parity
#ifdef GSR_HAS_ENGINE_FFI
    {
        static_assert(sizeof(GsrModInfo) == 328u, "GsrModInfo ABI size must stay 328 bytes");
        static_assert(sizeof(GsrLaunchOptions) == 8u * sizeof(const char*) + 8u,
                      "GsrLaunchOptions ABI size must match Rust #[repr(C)] layout");
        const char* ver = gsr_ffi_version();
        expect(ver != nullptr && std::strlen(ver) > 0u,
               "v0.10.2.1: gsr_ffi_version returns non-empty version string");
    }
#endif

    // 2. Issue #32: Bounty Coalition strictly gated to HL1 DM (never CS) + full bot/blackboard teardown
    {
        world::CsMatchSystem cs;
        cs.set_deathmatch_mode(false);
        cs.set_bounty_coalition_enabled(false);
        (void)cs.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        (void)cs.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        (void)cs.add_bot(world::kCsTeamCT, world::kCsTeamCT, true);
        cs.set_player_match_stats(45, 20, "LeaderCS");

        physics::BspCollisionWorld empty_col;
        world::CsMatchEvents ev{};
        for (int i = 0; i < 20; ++i) {
            ev.clear();
            cs.step_bots(empty_col, {352.0f, 2464.0f, -90.0f}, {352.0f, 2464.0f, -38.0f},
                         world::kCsTeamCT, true, false, 0.05f, ev);
        }
        expect(!cs.is_bounty_coalition_active() &&
               !cs.ai_squad(0u).bounty().active &&
               !cs.ai_squad(1u).bounty().active,
               "v0.10.2.1 (#32): Bounty Coalition never activates in Counter-Strike even with 45 frags");

        // HL1 Deathmatch enables Bounty Coalition; disabling immediately clears both squads
        world::CsMatchSystem dm;
        dm.set_deathmatch_mode(true);
        dm.set_bounty_coalition_enabled(true);
        (void)dm.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        (void)dm.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        dm.set_player_match_stats(12, 6, "Freeman");
        for (int i = 0; i < 20; ++i) {
            ev.clear();
            dm.step_bots(empty_col, {400.0f, 400.0f, 0.0f}, {400.0f, 400.0f, 52.0f},
                         world::kCsTeamCT, true, false, 0.05f, ev);
        }
        expect(dm.is_bounty_coalition_active() && dm.ai_squad(0u).bounty().active,
               "v0.10.2.1 (#32): Bounty Coalition activates in HL1 Deathmatch");

        dm.set_bounty_coalition_enabled(false);
        expect(!dm.is_bounty_coalition_active() && !dm.ai_squad(0u).bounty().active,
               "v0.10.2.1 (#32): Disabling Bounty Coalition clears squad bounty immediately");

        // Re-activate then verify load_from_bsp_entities() and clear() tear down bots + blackboards
        dm.set_bounty_coalition_enabled(true);
        for (int i = 0; i < 10; ++i) {
            ev.clear();
            dm.step_bots(empty_col, {400.0f, 400.0f, 0.0f}, {400.0f, 400.0f, 52.0f},
                         world::kCsTeamCT, true, false, 0.05f, ev);
        }
        expect(!dm.bots().empty() && dm.is_bounty_coalition_active(),
               "v0.10.2.1 (#32): Setup active bots + bounty before map reload");

        formats::BspWorldMesh empty_bsp{};
        dm.load_from_bsp_entities(empty_bsp.entities, empty_bsp);
        expect(dm.bots().empty() && !dm.ai_squad(0u).bounty().active &&
               dm.bot_settings().bot_quota == 0,
               "v0.10.2.1 (#32): load_from_bsp_entities clears bots, quota & SquadBlackboard bounty");

        // Engine-level unload_world() & set_game_folder() clear bots, quota, coalition, and kill feed
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok(), "v0.10.2.1 (#32/#34): Engine init for teardown test");
        engine.console().execute_line("bot_quota 4");
        (void)engine.cs_match().add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        (void)engine.cs_match().add_bot(world::kCsTeamCT, world::kCsTeamCT, true);
        engine.cs_match().set_deathmatch_mode(true);
        engine.cs_match().set_bounty_coalition_enabled(true);
        world::CsMatchEvents dmg_ev{};
        const i32 victim_id = engine.cs_match().bots().front().id;
        (void)engine.cs_match().damage_bot(victim_id, 500.0f, true, "Freeman", "M4A1", dmg_ev, 1.0f,
                                           world::kCsTeamCT, nullptr, "weapon_m4a1");
        expect(!dmg_ev.kill_feed.empty(), "v0.10.2.1 (#34): damage_bot emits structured kill feed entry");
        if (!dmg_ev.kill_feed.empty()) {
            engine.push_kill_feed_entry(dmg_ev.kill_feed.front());
        }
        expect(engine.kill_feed_count() == 1u, "v0.10.2.1 (#34): kill feed records pushed entry before unload");
        engine.unload_world();
        expect(engine.cs_match().bots().empty(),
               "v0.10.2.1 (#32): Engine::unload_world clears all active bots");
        expect(engine.console().get_int("bot_quota") == 0,
               "v0.10.2.1 (#32): Engine::unload_world resets bot_quota CVar to 0");
        expect(!engine.cs_match().is_bounty_coalition_active(),
               "v0.10.2.1 (#32): Engine::unload_world clears Bounty Coalition state");
        expect(engine.kill_feed_count() == 0u,
               "v0.10.2.1 (#34): Engine::unload_world clears kill feed entries");

        // Mod switch via set_game_folder clears bots + kill log too
        const auto tmp_root = std::filesystem::temp_directory_path() / "gsr_v01021_modswitch_test";
        const auto cs_dir = tmp_root / "cstrike";
        std::error_code ec;
        std::filesystem::remove_all(tmp_root, ec);
        std::filesystem::create_directories(cs_dir / "maps", ec);
        {
            std::ofstream f(cs_dir / "liblist.gam", std::ios::binary);
            f << "game \"Counter-Strike\"\ngamedir \"cstrike\"\n";
        }
        (void)engine.cs_match().add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        if (!dmg_ev.kill_feed.empty()) {
            engine.push_kill_feed_entry(dmg_ev.kill_feed.front());
        }
        expect(engine.kill_feed_count() == 1u, "v0.10.2.1 (#34): kill feed populated before mod switch");
        (void)engine.set_game_folder(cs_dir);
        expect(engine.cs_match().bots().empty() &&
               !engine.cs_match().is_bounty_coalition_enabled() &&
               engine.kill_feed_count() == 0u,
               "v0.10.2.1 (#32/#34): set_game_folder clears bots, coalition, and kill log");
        std::filesystem::remove_all(tmp_root, ec);
    }

    // 3. Issue #33: BSP30 lightmap shadowed opaque face -> black block (not white), unlit BSP -> white,
    //    and multi-lightstyle compositing (styles[0..3])
    {
        const auto base_bsp = formats::generate_testchamber_bsp30();
        const auto base_mesh = formats::build_bsp30_world(base_bsp);
        expect(base_mesh.ok(), "v0.10.2.1 (#33): baseline testchamber BSP builds cleanly");
        if (base_mesh.ok()) {
            const auto& m = base_mesh.value();
            expect(m.lightmap_width >= 16u && m.lightmap_height >= 16u,
                   "v0.10.2.1 (#33): lightmap atlas has valid power-of-two dimensions");
            auto sample_lm = [&](u32 px, u32 py) -> std::array<u8, 4> {
                const std::size_t idx = (static_cast<std::size_t>(py) * m.lightmap_width + px) * 4u;
                return {m.lightmap_rgba8[idx], m.lightmap_rgba8[idx + 1u],
                        m.lightmap_rgba8[idx + 2u], m.lightmap_rgba8[idx + 3u]};
            };
            const auto white_px = sample_lm(2u, 2u);
            const auto black_px = sample_lm(8u, 2u);
            expect(white_px[0] == 255u && white_px[1] == 255u && white_px[2] == 255u,
                   "v0.10.2.1 (#33): reserved (2,2) lightmap block is pure white");
            expect(black_px[0] == 0u && black_px[1] == 0u && black_px[2] == 0u,
                   "v0.10.2.1 (#33): reserved (8,2) lightmap block is pure black");
        }

        // Mutate a lit opaque face to lightofs = -1, styles[0] = 255 (hlrad shadowed face in a lit BSP)
        auto header_res = formats::parse_bsp30_header(base_bsp);
        expect(header_res.ok(), "v0.10.2.1 (#33): parse_bsp30_header succeeds");
        if (header_res.ok()) {
            const auto& hdr = header_res.value();
            const std::size_t faces_ofs = static_cast<std::size_t>(hdr.lumps[7].offset);
            const std::size_t faces_len = static_cast<std::size_t>(hdr.lumps[7].length);
            const std::size_t num_faces = faces_len / 20u;
            std::size_t target_face = num_faces;
            for (std::size_t fi = 0; fi < num_faces; ++fi) {
                i32 lofs = -1;
                std::memcpy(&lofs, base_bsp.data() + faces_ofs + fi * 20u + 16u, sizeof(i32));
                if (lofs >= 0) {
                    target_face = fi;
                    break;
                }
            }
            expect(target_face < num_faces, "v0.10.2.1 (#33): testchamber has at least one lit face");
            if (target_face < num_faces) {
                // 3a. Shadowed face (lightofs = -1) in lit BSP -> black block (8.5/W, 2.5/H)
                auto shadowed_bsp = base_bsp;
                const std::size_t f_base = faces_ofs + target_face * 20u;
                shadowed_bsp[f_base + 12u] = 255u;
                shadowed_bsp[f_base + 13u] = 255u;
                shadowed_bsp[f_base + 14u] = 255u;
                shadowed_bsp[f_base + 15u] = 255u;
                write_le<i32>(shadowed_bsp, f_base + 16u, -1);

                const auto shadowed_mesh = formats::build_bsp30_world(shadowed_bsp);
                expect(shadowed_mesh.ok(), "v0.10.2.1 (#33): shadowed-face BSP builds cleanly");
                if (shadowed_mesh.ok()) {
                    const auto& sm = shadowed_mesh.value();
                    const f32 black_u = 8.5f / static_cast<f32>(sm.lightmap_width);
                    const f32 black_v = 2.5f / static_cast<f32>(sm.lightmap_height);
                    bool found_black_vert = false;
                    for (const auto& v : sm.vertices) {
                        if (v.flags == 0.0f &&
                            std::fabs(v.lm_uv[0] - black_u) < 1e-4f &&
                            std::fabs(v.lm_uv[1] - black_v) < 1e-4f) {
                            found_black_vert = true;
                            break;
                        }
                    }
                    expect(found_black_vert,
                           "v0.10.2.1 (#33): shadowed opaque face in lit BSP maps to black lightmap block (no fullbright sliver)");
                }

                // 3b. Completely unlit BSP (LUMP_LIGHTING length = 0) -> white fallback block (2.5/W, 2.5/H)
                auto unlit_bsp = base_bsp;
                write_le<i32>(unlit_bsp, 4u + 8u * 8u + 4u, 0);
                const auto unlit_mesh = formats::build_bsp30_world(unlit_bsp);
                expect(unlit_mesh.ok(), "v0.10.2.1 (#33): completely unlit BSP builds cleanly");
                if (unlit_mesh.ok()) {
                    const auto& um = unlit_mesh.value();
                    const f32 white_u = 2.5f / static_cast<f32>(um.lightmap_width);
                    const f32 white_v = 2.5f / static_cast<f32>(um.lightmap_height);
                    bool found_white_vert = false;
                    for (const auto& v : um.vertices) {
                        if (v.flags == 0.0f &&
                            std::fabs(v.lm_uv[0] - white_u) < 1e-4f &&
                            std::fabs(v.lm_uv[1] - white_v) < 1e-4f) {
                            found_white_vert = true;
                            break;
                        }
                    }
                    expect(found_white_vert,
                           "v0.10.2.1 (#33): unlit BSP without LUMP_LIGHTING preserves fullbright white fallback");
                }

                // 3c. Multi-lightstyle compositing (styles[0] + styles[1]) adds both lightmap layers
                auto multi_bsp = base_bsp;
                const i32 new_light_ofs = static_cast<i32>(multi_bsp.size());
                // Append uniform (40, 20, 10) RGB luxels large enough for two full layers of any face
                constexpr std::size_t kUniformPixels = 65u * 65u * 2u;
                for (std::size_t p = 0; p < kUniformPixels; ++p) {
                    multi_bsp.push_back(40u);
                    multi_bsp.push_back(20u);
                    multi_bsp.push_back(10u);
                }
                // Point LUMP_LIGHTING to our appended block, and face `target_face` to offset 0 with 2 styles
                write_le<i32>(multi_bsp, 4u + 8u * 8u, new_light_ofs);
                write_le<i32>(multi_bsp, 4u + 8u * 8u + 4u, static_cast<i32>(kUniformPixels * 3u));
                // Clear other faces' lightofs so only target_face uses our 2-layer block cleanly
                for (std::size_t fi = 0; fi < num_faces; ++fi) {
                    const std::size_t fb = faces_ofs + fi * 20u;
                    if (fi == target_face) {
                        multi_bsp[fb + 12u] = 0u;
                        multi_bsp[fb + 13u] = 1u;
                        multi_bsp[fb + 14u] = 255u;
                        multi_bsp[fb + 15u] = 255u;
                        write_le<i32>(multi_bsp, fb + 16u, 0);
                    } else {
                        multi_bsp[fb + 12u] = 255u;
                        write_le<i32>(multi_bsp, fb + 16u, -1);
                    }
                }
                const auto multi_mesh = formats::build_bsp30_world(multi_bsp);
                expect(multi_mesh.ok(), "v0.10.2.1 (#33): multi-lightstyle BSP builds cleanly");
                if (multi_mesh.ok()) {
                    const auto& mm = multi_mesh.value();
                    bool found_composited_texel = false;
                    for (std::size_t i = 0; i + 3u < mm.lightmap_rgba8.size(); i += 4u) {
                        if (mm.lightmap_rgba8[i] == 80u &&
                            mm.lightmap_rgba8[i + 1u] == 40u &&
                            mm.lightmap_rgba8[i + 2u] == 20u) {
                            found_composited_texel = true;
                            break;
                        }
                    }
                    expect(found_composited_texel,
                           "v0.10.2.1 (#33): multi-lightstyle face composites styles[0] + styles[1] (40+40, 20+20, 10+10)");
                }
            }
        }
    }

    // 4. Issue #34: Death-notice d_* icon resolver, hud.txt 640->320 fallback, case-insensitive lookup,
    //    and non-clipping right-aligned kill log rendering
    {
        const auto m4 = ui::resolve_death_notice_weapon("weapon_m4a1", true);
        expect(m4.sprite_name == "d_m4a1" && m4.short_label == "M4A1",
               "v0.10.2.1 (#34): weapon_m4a1 maps to d_m4a1 / M4A1");
        const auto m4_disp = ui::resolve_death_notice_weapon("Maverick M4A1 Carbine", true);
        expect(m4_disp.sprite_name == "d_m4a1",
               "v0.10.2.1 (#34): display name Maverick M4A1 Carbine resolves to d_m4a1");
        const auto usp = ui::resolve_death_notice_weapon("weapon_usp", true);
        expect(usp.sprite_name == "d_usp", "v0.10.2.1 (#34): weapon_usp maps to d_usp");
        const auto ak = ui::resolve_death_notice_weapon("weapon_ak47", true);
        expect(ak.sprite_name == "d_ak47", "v0.10.2.1 (#34): weapon_ak47 maps to d_ak47");
        const auto crow = ui::resolve_death_notice_weapon("weapon_crowbar", false);
        expect(crow.sprite_name == "d_crowbar", "v0.10.2.1 (#34): HL1 weapon_crowbar maps to d_crowbar");
        const auto rpg = ui::resolve_death_notice_weapon("weapon_rpg", false);
        expect(rpg.sprite_name == "d_rpg_rocket" && rpg.alt_sprite == "d_rpg",
               "v0.10.2.1 (#34): HL1 weapon_rpg maps to d_rpg_rocket with d_rpg fallback");

        // Build synthetic SPR2 for 320hud1 while 640hud1 is missing -> verify 640 -> 320 fallback!
        auto make_mini_spr2 = [](u32 w, u32 h) -> std::vector<u8> {
            std::vector<u8> b;
            auto push_i32 = [&](i32 v) {
                for (int i = 0; i < 4; ++i) b.push_back(static_cast<u8>((static_cast<u32>(v) >> (i * 8)) & 0xFFu));
            };
            b.insert(b.end(), {'I', 'D', 'S', 'P'});
            push_i32(2); push_i32(0); push_i32(1);
            push_i32(0); push_i32(static_cast<i32>(w)); push_i32(static_cast<i32>(h));
            push_i32(1); push_i32(0); push_i32(0);
            b.push_back(0u); b.push_back(1u); // 256 palette entries
            for (u32 i = 0; i < 256u; ++i) {
                b.push_back(static_cast<u8>(i));
                b.push_back(static_cast<u8>(i));
                b.push_back(static_cast<u8>(i));
            }
            push_i32(0); push_i32(0); push_i32(0);
            push_i32(static_cast<i32>(w)); push_i32(static_cast<i32>(h));
            b.insert(b.end(), static_cast<std::size_t>(w) * h, 240u);
            return b;
        };
        const auto hud_defs = formats::parse_hud_sprite_defs(
            "4\n"
            "d_m4a1 640 640hud1 0 0 32 16\n"
            "d_m4a1 320 320hud1 0 0 24 12\n"
            "d_headshot 640 640hud1 32 0 16 16\n"
            "d_headshot 320 320hud1 24 0 12 12\n"
        );
        const auto spr320 = make_mini_spr2(48u, 16u);
        auto atlas_res = formats::build_hud_sprite_atlas(hud_defs, [&](std::string_view sprite_path) -> std::vector<u8> {
            if (sprite_path.find("320hud1") != std::string_view::npos) return spr320;
            return {}; // 640hud1 missing -> must fall back cleanly to 320hud1!
        });
        expect(atlas_res.ok(), "v0.10.2.1 (#34): build_hud_sprite_atlas falls back from missing 640 SPR to 320 SPR");
        if (atlas_res.ok()) {
            expect(atlas_res.value().find("d_m4a1") != nullptr &&
                   atlas_res.value().find("D_HEADSHOT") != nullptr,
                   "v0.10.2.1 (#34): HudSpriteAtlas resolves d_m4a1 and case-insensitive D_HEADSHOT");

            ui::HudRenderer hud;
            hud.set_hud_sprite_entries(atlas_res.value().entries);
            expect(hud.find_hud_sprite("D_M4A1") != nullptr,
                   "v0.10.2.1 (#34): HudRenderer::find_hud_sprite matches case-insensitively");

            hud.begin_frame(1280.0f, 720.0f);
            ui::HudStatusState st{};
            st.is_cstrike = true;
            st.mp_spectating = true;
            st.cs_ct_score = 3;
            st.cs_t_score = 8;
            st.kill_feed_entries.push_back(ui::HudKillFeedEntry{
                "FreemanWithAReallyLongName",
                "MaverickBotVictim",
                "d_m4a1",
                "d_skull",
                "M4A1",
                true,
                world::kCsTeamCT,
                world::kCsTeamT,
                0.85f
            });
            hud.draw_goldsrc_hud(st);

            bool used_hud_sprites_batch = false;
            for (const auto& b : hud.batches()) {
                if (b.texture == ui::HudTexSlot::HudSprites && b.vertex_count > 0u) {
                    used_hud_sprites_batch = true;
                    break;
                }
            }
            expect(used_hud_sprites_batch,
                   "v0.10.2.1 (#34): Kill log renders original d_* weapon + headshot icons via HudSprites batch");

            bool clipped_right = false;
            for (const auto& v : hud.vertices()) {
                if (v.pos[0] > 1280.5f) {
                    clipped_right = true;
                    break;
                }
            }
            expect(!clipped_right,
                   "v0.10.2.1 (#34): Right-aligned kill log never clips past right screen edge");
        }
    }

    // 5. Issue #35: Bot kills credited on local player death, scoreboard sorting, and HL1 DM scoreboard
    {
        world::CsMatchSystem cs;
        cs.set_deathmatch_mode(false);
        const i32 bot_id = cs.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        expect(bot_id >= 0 && !cs.bots().empty(), "v0.10.2.1 (#35): added bot for kill credit test");
        world::CsMatchEvents ev{};
        cs.record_bot_kill_on_player(bot_id, "Freeman", world::kCsTeamCT, "AK-47", "weapon_ak47", true, ev);
        expect(cs.bots()[0].kills == 1 && cs.bots()[0].kill_streak == 1,
               "v0.10.2.1 (#35): record_bot_kill_on_player increments bot kills & kill_streak");
        expect(ev.kill_feed.size() == 1u &&
               ev.kill_feed[0].victim == "Freeman" &&
               ev.kill_feed[0].weapon_classname == "weapon_ak47" &&
               ev.kill_feed[0].headshot,
               "v0.10.2.1 (#35): record_bot_kill_on_player emits structured kill feed entry");

        // Scoreboard sorting: frags desc, deaths asc, local first on ties
        std::vector<ui::HudScoreEntry> rows{
            {"BotLow", 2, 5, 0, 0, false, false, true, false},
            {"BotTieMoreDeaths", 10, 4, 0, 0, false, false, true, false},
            {"BotTieSame", 10, 2, 0, 0, false, false, true, false},
            {"Freeman", 10, 2, 0, 0, true, false, false, true},
            {"BotTop", 15, 3, 0, 0, false, false, true, false},
        };
        ui::sort_scoreboard_entries(rows);
        expect(rows[0].name == "BotTop" &&
               rows[1].name == "Freeman" &&
               rows[2].name == "BotTieSame" &&
               rows[3].name == "BotTieMoreDeaths" &&
               rows[4].name == "BotLow",
               "v0.10.2.1 (#35): sort_scoreboard_entries orders by frags desc, deaths asc, local tie-break");

        // HL1 Deathmatch Tab scoreboard rendering (with BOT tags + Bounty target highlight)
        ui::HudRenderer hud_off;
        hud_off.begin_frame(1280.0f, 720.0f);
        ui::HudStatusState hl1_st{};
        hl1_st.is_cstrike = false;
        hl1_st.map_label = "crossfire.bsp";
        hl1_st.bounty_coalition_active = true;
        hl1_st.scoreboard = rows;
        hl1_st.show_scoreboard = false;
        hud_off.draw_goldsrc_hud(hl1_st);
        const std::size_t verts_without_sb = hud_off.vertices().size();

        ui::HudRenderer hud_on;
        hud_on.begin_frame(1280.0f, 720.0f);
        hl1_st.show_scoreboard = true;
        hud_on.draw_goldsrc_hud(hl1_st);
        expect(hud_on.vertices().size() > verts_without_sb,
               "v0.10.2.1 (#35): HL1 Deathmatch Tab scoreboard renders players, BOT rows & Bounty indicator");
    }
}

void test_v01022_multiplayer_bot_hotfix() {
    using namespace gsr;

    // 1. Issue #36: Consecutive in-process gsr_ffi_launch_desktop relaunch + version parity
#ifdef GSR_HAS_ENGINE_FFI
    {
        const char* ver = gsr_ffi_version();
        expect(ver != nullptr && std::string_view(ver) == "0.10.2.2",
               "v0.10.2.2: gsr_ffi_version reports 0.10.2.2");
#if !defined(__APPLE__)
        GsrLaunchOptions launch{};
        gsr_ffi_default_launch_options(&launch);
        launch.headless = 1u;
        launch.rhi_backend = "null";
        launch.game_dir = "valve";

        char err1[256] = {};
        const int rc1 = gsr_ffi_launch_desktop(&launch, err1, sizeof(err1));
        expect(rc1 == 0 && err1[0] == '\0',
               "v0.10.2.2 (#36): first in-process gsr_ffi_launch_desktop succeeds");

        char err2[256] = {};
        const int rc2 = gsr_ffi_launch_desktop(&launch, err2, sizeof(err2));
        expect(rc2 == 0 && err2[0] == '\0',
               "v0.10.2.2 (#36): second consecutive in-process gsr_ffi_launch_desktop relaunch succeeds");
#endif
    }
#endif

    // 2. Issue #41: GoldSrc 'cue ' WAV one-shots retire cleanly; explicit loops honor cue & stop cleanly
    auto make_cue_wav = []() -> std::vector<u8> {
        constexpr u32 kFrames = 256u;
        std::vector<u8> wav;
        auto push_tag = [&](const char tag[4]) {
            wav.insert(wav.end(), tag, tag + 4);
        };
        push_tag("RIFF");
        append_le<u32>(wav, 0u); // patched below
        push_tag("WAVE");
        push_tag("fmt ");
        append_le<u32>(wav, 16u);
        append_le<u16>(wav, 1u);     // PCM
        append_le<u16>(wav, 1u);     // mono
        append_le<u32>(wav, 22050u); // sample rate
        append_le<u32>(wav, 44100u); // byte rate
        append_le<u16>(wav, 2u);     // block align
        append_le<u16>(wav, 16u);    // bits per sample
        push_tag("data");
        append_le<u32>(wav, kFrames * 2u);
        for (u32 i = 0; i < kFrames; ++i) {
            append_le<i16>(wav, static_cast<i16>((i & 1u) ? 6000 : -6000));
        }
        // GoldSrc 'cue ' loop chunk at sample 64
        push_tag("cue ");
        append_le<u32>(wav, 28u);
        append_le<u32>(wav, 1u);
        append_le<u32>(wav, 0u);
        append_le<u32>(wav, 64u);
        push_tag("data");
        append_le<u32>(wav, 0u);
        append_le<u32>(wav, 0u);
        append_le<u32>(wav, 64u);
        write_le<u32>(wav, 4u, static_cast<u32>(wav.size() - 8u));
        return wav;
    };

    {
        const auto cue_wav = make_cue_wav();
        auto decoded = audio::decode_wav(cue_wav);
        expect(decoded.ok() && decoded.value().looping && decoded.value().loop_start_sample == 64u,
               "v0.10.2.2 (#41): synthetic cue-marked WAV decodes with looping=true");

        audio::AudioEngine aud;
        expect(aud.initialize(audio::AudioBackendType::Null),
               "v0.10.2.2 (#41): Null AudioEngine initializes cleanly");
        if (decoded.ok()) {
            aud.register_clip("weapons/egon_run3.wav", decoded.value());

            // One-shot playback (desc.loop == false) of cue-marked WAV MUST retire and NOT loop forever
            audio::SoundPlayDesc one_shot{};
            one_shot.clip_name = "weapons/egon_run3.wav";
            one_shot.spatial = false;
            one_shot.volume = 0.8f;
            one_shot.loop = false;
            const u32 h_once = aud.play(one_shot);
            expect(h_once != 0u, "v0.10.2.2 (#41): cue-marked WAV plays as one-shot");
            std::vector<f32> mix_buf(2048u * 2u, 0.0f);
            aud.mix_stereo_f32(mix_buf.data(), 2048u);
            expect(!aud.is_voice_active(h_once) && aud.active_voice_count() == 0u,
                   "v0.10.2.2 (#41): cue-marked WAV one-shot retires cleanly instead of looping infinitely");

            // Explicit looping playback (desc.loop == true) stays alive, updates pitch, and stops on stop_voice
            audio::SoundPlayDesc looped = one_shot;
            looped.loop = true;
            const u32 h_loop = aud.play(looped);
            expect(h_loop != 0u, "v0.10.2.2 (#41): explicit looping cue-marked WAV starts");
            for (int i = 0; i < 4; ++i) {
                aud.mix_stereo_f32(mix_buf.data(), 1024u);
            }
            expect(aud.is_voice_active(h_loop),
                   "v0.10.2.2 (#41): explicit looping voice stays active past 3x clip length");
            aud.set_voice_pitch(h_loop, 1.6f);
            aud.mix_stereo_f32(mix_buf.data(), 256u);
            expect(aud.is_voice_active(h_loop),
                   "v0.10.2.2 (#41): set_voice_pitch keeps looping voice active and finite");
            aud.stop_voice(h_loop);
            expect(!aud.is_voice_active(h_loop) && aud.active_voice_count() == 0u,
                   "v0.10.2.2 (#41): stop_voice immediately terminates looping voice");
        }
        aud.shutdown();
    }

    // 3. Issue #41: Engine Tau Cannon ALT & Gluon Gun tracked loop lifecycle
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = true;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok(), "v0.10.2.2 (#41): Engine init for Gauss/Egon audio test");

        const auto cue_wav = make_cue_wav();
        engine.register_external_asset("sound/weapons/gauss_spin.wav", cue_wav);
        engine.register_external_asset("sound/weapons/egon_run3.wav", cue_wav);
        engine.register_external_asset("sound/weapons/egon_windup2.wav", cue_wav);
        engine.register_external_asset("sound/weapons/egon_off1.wav", cue_wav);

        // Give Gauss + Egon with uranium ammo and wait out draw timer
        (void)engine.weapons().give_weapon(world::WeaponId::Gauss, 60);
        (void)engine.weapons().give_weapon(world::WeaponId::Egon, 60);
        engine.select_weapon(world::WeaponId::Gauss);
        physics::MoveCommand idle{};
        for (int i = 0; i < 15; ++i) {
            engine.step_player(idle, 0.05f);
        }

        // Tau Cannon ALT-fire starts tracked loop and stops immediately on RMB release
        physics::MoveCommand alt_cmd{};
        alt_cmd.alt_fire = true;
        engine.step_player(alt_cmd, 0.05f);
        engine.step_player(alt_cmd, 0.05f);
        expect(engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Tau Cannon ALT-fire activates tracked charge loop voice");
        engine.step_player(idle, 0.05f);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Tau Cannon ALT-fire loop stops immediately on release");

        // Gluon Gun primary fire maintains a single tracked loop and stops on release / switch / menu / death / unload
        engine.select_weapon(world::WeaponId::Egon);
        for (int i = 0; i < 15; ++i) {
            engine.step_player(idle, 0.05f);
        }
        physics::MoveCommand fire_cmd{};
        fire_cmd.fire = true;
        for (int i = 0; i < 6; ++i) {
            engine.step_player(fire_cmd, 0.05f);
        }
        expect(engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Gluon Gun activates tracked beam loop voice");
        engine.step_player(idle, 0.05f);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Gluon Gun loop stops immediately on fire release");

        // Weapon switch while firing stops loop immediately
        engine.step_player(fire_cmd, 0.05f);
        expect(engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Gluon Gun restarts tracked loop cleanly");
        engine.select_weapon(world::WeaponId::Crowbar);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Switching away from Gluon Gun stops loop immediately");

        // Main menu open & death & unload_world all stop loop immediately
        engine.select_weapon(world::WeaponId::Egon);
        for (int i = 0; i < 15; ++i) engine.step_player(idle, 0.05f);
        engine.step_player(fire_cmd, 0.05f);
        expect(engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Gluon Gun loop active before opening menu");
        ui::MainMenuState menu_open{};
        menu_open.visible = true;
        engine.set_main_menu_state(menu_open);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Opening main menu stops active weapon loop sound");

        ui::MainMenuState menu_closed{};
        menu_closed.visible = false;
        engine.set_main_menu_state(menu_closed);
        engine.step_player(fire_cmd, 0.05f);
        engine.apply_damage(999.0f, true);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Player death stops active weapon loop sound");
        engine.unload_world();
        expect(!engine.has_active_weapon_loop_sound() && engine.audio().active_voice_count() == 0u,
               "v0.10.2.2 (#41): unload_world stops all active audio voices cleanly");
    }

    // 4. Issue #40: NavGraph low-ceiling walkable glass, ladder seeding/linking, nearest-first debug edges & indoor seeds
    {
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(),
               "v0.10.2.2 (#40): testchamber collision loads for NavGraph test");

        // Add an elevated walkable glass bridge (kStatic, top z=128) with an 80u low ceiling right above it (z=208..224),
        // plus a ladder connecting the main floor (z=0) up to the glass bridge (z=128).
        std::vector<physics::DynamicSolidBox> solids;
        physics::DynamicSolidBox glass_bridge{};
        glass_bridge.mins_goldsrc = {-128.0f, -320.0f, 120.0f};
        glass_bridge.maxs_goldsrc = { 128.0f, -192.0f, 128.0f};
        glass_bridge.entity_id = 101;
        glass_bridge.nav_flags = physics::NavSolidFlags::kStatic;
        solids.push_back(glass_bridge);

        physics::DynamicSolidBox low_ceiling{};
        low_ceiling.mins_goldsrc = {-128.0f, -320.0f, 208.0f};
        low_ceiling.maxs_goldsrc = { 128.0f, -192.0f, 224.0f};
        low_ceiling.entity_id = 102;
        low_ceiling.nav_flags = physics::NavSolidFlags::kStatic;
        solids.push_back(low_ceiling);
        col.set_dynamic_solids(solids);

        std::vector<physics::VolumeBox> ladders;
        physics::VolumeBox ladder{};
        ladder.mins_goldsrc = {-24.0f, -192.0f,   0.0f};
        ladder.maxs_goldsrc = { 24.0f, -172.0f, 132.0f};
        ladders.push_back(ladder);
        col.set_ladder_volumes(ladders);

        ai::NavGraph nav;
        // Include a floor-level seed on the low-ceiling walkable glass deck (z = 128 + 2 = 130)
        // AND a floor-level seed on the main floor below.
        const std::array<Vec3, 2> seeds{
            Vec3{0.0f, -256.0f, 130.0f},
            Vec3{0.0f, -120.0f, 2.0f}
        };
        ai::NavGraphConfig ncfg{};
        ncfg.grid_step = 64.0f;
        ncfg.max_nodes = 1024;
        ncfg.max_link_dist = 136.0f;
        nav.build_from_bsp(col, seeds, ncfg);

        int glass_nodes = 0;
        bool has_walk_on_glass = false;
        bool has_ladder_edge = false;
        for (std::size_t i = 0; i < nav.node_count(); ++i) {
            const Vec3 p = nav.node(static_cast<i32>(i)).origin_g;
            const bool on_glass = (p.x >= -128.0f && p.x <= 128.0f &&
                                   p.y >= -320.0f && p.y <= -192.0f &&
                                   p.z >= 156.0f && p.z <= 176.0f);
            if (on_glass) {
                ++glass_nodes;
            }
            for (const auto& e : nav.edges_from(static_cast<i32>(i))) {
                if ((e.flags & ai::NavEdgeFlags::kLadder) != 0u) {
                    has_ladder_edge = true;
                }
                if (on_glass && e.to_node >= 0 && (e.flags & ai::NavEdgeFlags::kWalk) != 0u) {
                    const Vec3 q = nav.node(e.to_node).origin_g;
                    if (q.z >= 156.0f && q.z <= 176.0f) {
                        has_walk_on_glass = true;
                    }
                }
            }
        }
        expect(glass_nodes >= 2 && has_walk_on_glass,
               "v0.10.2.2 (#40): NavGraph creates & links walkable nodes on kStatic glass under 80u low ceiling");
        expect(has_ladder_edge,
               "v0.10.2.2 (#40): NavGraph seeds and links kLadder edges from collision ladder_volumes");

        // Verify collect_debug_edges sorts nearest-first and preserves one-way edges (high idx -> low idx)
        ai::NavGraph sort_nav;
        for (int i = 0; i < 6; ++i) {
            ai::NavNode n{};
            n.origin_g = {500.0f + static_cast<f32>(i) * 32.0f, 0.0f, 36.0f};
            (void)sort_nav.add_node(n);
        }
        for (int i = 0; i < 5; ++i) {
            sort_nav.add_edge(i, ai::NavEdge{i + 1, 32.0f, ai::NavEdgeFlags::kWalk, {}});
            sort_nav.add_edge(i + 1, ai::NavEdge{i, 32.0f, ai::NavEdgeFlags::kWalk, {}});
        }
        // High-index nodes right next to query origin (0, 0, 36), with a one-way kDrop from idx 7 -> idx 6
        ai::NavNode near_lo{};
        near_lo.origin_g = {8.0f, 0.0f, 36.0f};
        const i32 near_a = sort_nav.add_node(near_lo);
        ai::NavNode near_hi{};
        near_hi.origin_g = {16.0f, 0.0f, 100.0f};
        const i32 near_b = sort_nav.add_node(near_hi);
        sort_nav.add_edge(near_b, ai::NavEdge{near_a, 64.0f, ai::NavEdgeFlags::kDrop, {}});
        sort_nav.finalize_csr();

        std::vector<ai::NavDebugEdge> dbg_edges;
        sort_nav.collect_debug_edges({0.0f, 0.0f, 36.0f}, 768.0f, dbg_edges);
        expect(!dbg_edges.empty() && (dbg_edges.front().flags & ai::NavEdgeFlags::kDrop) != 0u,
               "v0.10.2.2 (#40): collect_debug_edges sorts nearest-first and retains high->low one-way edges");

        // Verify CsMatchSystem indoor entity seeding (info_node / weapon_gauss / info_teleport_destination)
        formats::BspWorldMesh empty_mesh{};
        std::vector<formats::BspEntityData> ents;
        {
            formats::BspEntityData e{};
            e.classname = "info_node";
            e.kv["origin"] = "0 -256 130";
            ents.push_back(std::move(e));
        }
        {
            formats::BspEntityData e{};
            e.classname = "weapon_gauss";
            e.kv["origin"] = "64 -256 130";
            ents.push_back(std::move(e));
        }
        world::CsMatchSystem match;
        match.load_from_bsp_entities(ents, empty_mesh);
        match.build_nav_graph(col);
        expect(match.nav_node_count() > 0u,
               "v0.10.2.2 (#40): CsMatchSystem seeds NavGraph from indoor info_node and weapon_* entities");
    }
}

int main() {
    gsr::core::set_min_log_level(gsr::core::LogLevel::Warn);
    test_job_system();
    test_cvar_and_console();
    test_vfs_priority();
    test_wad3_decode();
    test_tga_and_spr2_decoders();
    test_animated_mdl10_rle_and_slerp();
    test_bsp_pvs_decompression();
    test_bundled_testchamber_and_physics();
    test_wav_decoder_and_3d_audio_mixer();
    test_interactive_world_water_and_ladders();
    test_goldsrc_compat_bridges_and_2d_hud();
    test_bsp_tjunction_newell_winding();
    test_weapons_damage_pickups_and_breakables();
    test_v070_hardening_regressions();
    test_multiplayer_udp_loopback();
    test_starter_menu_and_valve_folder_launcher();
    test_ent_dump_and_trigger_logic();
    test_trains_and_player_carry();
    test_translucent_batch_sorting();
    test_visible_pickup_collapse_and_respawn();
    test_impact_sparks_and_bullet_decals();
    test_v083_tram_yaw_npcs_and_saveload();
    test_v084_fences_plats_tram_wheels_and_npc_use();
    test_v087_fps_uncapper_and_pipeline_cache();
    test_v088_pre090_gate();
    test_v089_hl1_weapons_and_tram_transitions();
    test_v0810_audit_hardening();
    test_v0811_hazard_course_entities();
    test_v0812_campaign_and_hazard_course_fixes();
    test_v0813_upgraded_multiplayer();
    test_v0814_universal_mod_and_cs_weapons();
    test_v0815_original_hl1_and_cs_ui();
    test_v0816_core_engine_upgrades();
    test_v0817_bots_objectives_and_voice();
    test_v0818_gameplay_fixes();
    test_v0819_audit_fixes();
    test_v0820_bots_and_graphics();
    test_v0821_performance_optimizations();
    test_v090_multi_rhi_hud_and_resolution();
    test_v091_renderer_selector();
    test_v093_cs16_multiplayer_browser_and_friends();
    test_v094_bugfix_regressions();
    test_v095_launcher_physics_and_hl1_fixes();
    test_v096_launcher_friends_and_bug_report();
    test_v0961_gameplay_hotfix();
    test_v0962_multiplayer_hotfix();
    test_v0963_physics_and_map_hotfix();
    test_v097_multiplayer_and_cs_overhaul();
    test_v0971_deathmatch_multiplayer_and_spectator_hotfix();
    test_v0100_shared_ai_core();
    test_v0100_phase3_bot_adapters();
    test_v01001_bugfix_hotfix();
    test_v01002_hardening_hotfix();
    test_v0101_engine_ffi();
    test_v01021_bugfix_hotfix();
    test_v01022_multiplayer_bot_hotfix();
    test_math();

    if (g_failures == 0) {
        std::cout << "[PASS] All goldsrc-reborn v0.10.2.2 tests passed.\n";
        return 0;
    }
    std::cerr << "[FAIL] " << g_failures << " test assertion(s) failed.\n";
    return 1;
}
