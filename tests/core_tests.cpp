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
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"
#include "gsr/runtime/engine.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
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
        expect(f.width == 2 && f.height == 2 && f.rgba8[0] == 250 && f.rgba8[3] == 250, "SPR v2 additive alpha & RGB match");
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
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 52, 2); // 2 frames
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 100, anim_ofs);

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

} // namespace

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
    test_math();

    if (g_failures == 0) {
        std::cout << "[PASS] All goldsrc-reborn v0.4.2 tests passed.\n";
        return 0;
    }
    std::cerr << "[FAIL] " << g_failures << " test assertion(s) failed.\n";
    return 1;
}
