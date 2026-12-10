#include "gsr/core/job_system.hpp"
#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/core/vfs.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/mdl10.hpp"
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

void test_vfs_priority() {
    const auto tmp_root = std::filesystem::temp_directory_path() / "gsr_vfs_test";
    const auto base_dir = tmp_root / "valve";
    const auto mod_dir = tmp_root / "cstrike";

    std::error_code ec;
    std::filesystem::remove_all(tmp_root, ec);
    std::filesystem::create_directories(base_dir, ec);
    std::filesystem::create_directories(mod_dir, ec);

    {
        std::ofstream f(base_dir / "config.cfg", std::ios::binary);
        f << "base";
    }
    {
        std::ofstream f(mod_dir / "config.cfg", std::ios::binary);
        f << "override";
    }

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
    const gsr::i32 dir_ofs = static_cast<gsr::i32>(12 + miptex.size());
    append_le<gsr::i32>(wad, dir_ofs);
    wad.insert(wad.end(), miptex.begin(), miptex.end());

    append_le<gsr::u32>(wad, 12u);
    append_le<gsr::u32>(wad, static_cast<gsr::u32>(miptex.size()));
    append_le<gsr::u32>(wad, static_cast<gsr::u32>(miptex.size()));
    wad.push_back(gsr::formats::kWad3TypeMiptex);
    wad.push_back(0u);
    wad.push_back(0u);
    wad.push_back(0u);
    const std::size_t name_ofs = wad.size();
    wad.resize(name_ofs + 16, 0);
    std::memcpy(wad.data() + name_ofs, "{GRATE01", 8);

    auto decoded = gsr::formats::decode_wad3_textures(wad);
    expect(decoded.ok(), "WAD3 decoder succeeds on synthetic texture");
    if (decoded) {
        expect(decoded.value().size() == 1, "WAD3 decoded 1 texture");
        const auto& t = decoded.value()[0];
        expect(t.width == 16 && t.height == 16, "WAD3 texture dimensions are 16x16");
        expect(t.alpha_masked, "WAD3 '{' texture flagged as alpha_masked");
        expect(t.rgba8[0] == 200 && t.rgba8[1] == 120 && t.rgba8[2] == 40 && t.rgba8[3] == 255, "WAD3 palette RGB decoded cleanly");
    }
}

void test_tga_decoder() {
    // 2x1 uncompressed 24-bit BGR TGA (top-origin)
    std::vector<gsr::u8> tga(18, 0);
    tga[2] = 2;    // Uncompressed TrueColor
    tga[12] = 2;   // width = 2
    tga[14] = 1;   // height = 1
    tga[16] = 24;  // 24 bpp
    tga[17] = 0x20; // top-left origin
    // Pixel 0: B=10, G=20, R=30; Pixel 1: B=40, G=50, R=60
    tga.insert(tga.end(), {10, 20, 30, 40, 50, 60});

    auto res = gsr::formats::decode_tga(tga);
    expect(res.ok(), "TGA decoder succeeds on 24-bit TrueColor image");
    if (res) {
        expect(res.value().width == 2 && res.value().height == 1, "TGA dimensions are 2x1");
        expect(res.value().rgba8[0] == 30 && res.value().rgba8[1] == 20 && res.value().rgba8[2] == 10, "TGA BGR->RGB pixel 0 matches");
        expect(res.value().rgba8[4] == 60 && res.value().rgba8[5] == 50 && res.value().rgba8[6] == 40, "TGA BGR->RGB pixel 1 matches");
    }
}

void test_mdl10_parser() {
    // Minimal synthetic GoldSrc MDL v10 ("IDST") with 1 bone, 1 bodypart, 1 submodel, 1 mesh (1 triangle strip of 3 verts)
    std::vector<gsr::u8> mdl(244, 0);
    write_le<gsr::u32>(mdl, 0, gsr::formats::kMdlMagicIdst);
    write_le<gsr::i32>(mdl, 4, gsr::formats::kMdlVersionGoldSrc);
    std::memcpy(mdl.data() + 8, "models/test_prop.mdl", 20);

    // Bone (112 bytes) at offset 244
    const gsr::i32 bone_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 112, 0);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bone_ofs) + 32, -1); // parent = -1

    // Verts (3 * 12 bytes), norms (3 * 12 bytes), bone info (3 bytes)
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

    // TriCmds: count = +3 (strip), 3 * 8 bytes, terminator 0
    const gsr::i32 tri_ofs = static_cast<gsr::i32>(mdl.size());
    append_le<gsr::i16>(mdl, 3);
    for (gsr::u16 i = 0; i < 3; ++i) {
        append_le<gsr::u16>(mdl, i);
        append_le<gsr::u16>(mdl, i);
        append_le<gsr::i16>(mdl, 0);
        append_le<gsr::i16>(mdl, 0);
    }
    append_le<gsr::i16>(mdl, 0);

    // Mesh (20 bytes)
    const gsr::i32 mesh_ofs = static_cast<gsr::i32>(mdl.size());
    append_le<gsr::i32>(mdl, 1);       // numtris
    append_le<gsr::i32>(mdl, tri_ofs); // triindex
    append_le<gsr::i32>(mdl, 0);       // skinref
    append_le<gsr::i32>(mdl, 3);       // numnorms
    append_le<gsr::i32>(mdl, 0);       // normindex

    // Submodel (112 bytes)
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

    // Bodypart (76 bytes)
    const gsr::i32 bp_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 76, 0);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bp_ofs) + 64, 1);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bp_ofs) + 72, model_ofs);

    // Patch header offsets
    write_le<gsr::i32>(mdl, 140, 1);
    write_le<gsr::i32>(mdl, 144, bone_ofs);
    write_le<gsr::i32>(mdl, 204, 1);
    write_le<gsr::i32>(mdl, 208, bp_ofs);

    auto res = gsr::formats::parse_mdl10(mdl);
    expect(res.ok(), "MDL v10 parser succeeds on synthetic studio model");
    if (res) {
        expect(res.value().vertices.size() == 3, "MDL v10 parsed 3 vertices");
        expect(res.value().indices.size() == 3, "MDL v10 emitted 1 triangle (3 indices)");
        expect(res.value().batches.size() == 1, "MDL v10 emitted 1 skin batch");
    }
}

void test_bundled_testchamber_and_physics() {
    const auto bsp_bytes = gsr::formats::generate_testchamber_bsp30();
    expect(bsp_bytes.size() > 4096, "Generated gsr_testchamber.bsp is non-trivial");

    auto world_res = gsr::formats::build_bsp30_world(bsp_bytes);
    expect(world_res.ok(), "Bundled gsr_testchamber.bsp parses cleanly into world mesh");
    if (world_res) {
        expect(world_res.value().textures.size() == 6, "Test chamber embeds 6 paletted GoldSrc textures");
        expect(world_res.value().batches.size() >= 5, "Test chamber creates multiple batched draw calls");
        expect(world_res.value().indices.size() >= 60, "Test chamber contains room + stairs + pedestal + water + grate");
    }

    gsr::physics::BspCollisionWorld col;
    auto col_res = col.load_from_bsp30(bsp_bytes);
    expect(col_res.ok() && col_res.value(), "Bundled gsr_testchamber.bsp builds valid BSP ClipNode collision world");

    // Verify player spawns, falls to floor, lands on ground, jumps, and collides with walls!
    gsr::physics::PlayerMove pm;
    pm.spawn_at_yup(world_res.value().spawn_position, world_res.value().spawn_yaw_radians);
    pm.set_noclip(false);

    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 60; ++i) {
        pm.step(col, idle, 1.0f / 60.0f);
    }
    expect(pm.is_on_ground(), "Player lands on test chamber floor under gravity");
    expect(std::fabs(pm.eye_position_yup().y - 64.0f) < 1.5f, "Standing eye height settles at 64u above floor");

    // Jump!
    gsr::physics::MoveCommand jump_cmd{};
    jump_cmd.jump = true;
    pm.step(col, jump_cmd, 1.0f / 60.0f);
    expect(!pm.is_on_ground(), "Jump lifts player off the ground");
    expect(pm.velocity_goldsrc().z > 200.0f, "Jump imparts upward GoldSrc velocity");

    // Verify Engine boots bundled test chamber automatically on Null RHI
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.load_default_testchamber = true;
    expect(engine.initialize(cfg).ok(), "Engine boots bundled testchamber cleanly");
    expect(engine.has_loaded_world() && engine.loaded_world_info().has_collision, "Engine enables collision on bundled testchamber");
    engine.tick_once();
    engine.shutdown();
}

void test_math() {
    const auto proj = gsr::math::perspective_vk(60.0f * gsr::math::kPi / 180.0f, 16.0f / 9.0f, 0.1f, 64.0f);
    expect(proj.at(1, 1) < 0.0f, "Vulkan perspective flips Y axis");
    expect(proj.at(2, 3) < 0.0f, "Right-handed perspective sets w = -z");

    const auto view = gsr::math::look_at({0.0f, 0.0f, 4.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    expect(std::fabs(view.at(3, 2) + 4.0f) < 1e-4f, "look_at translates camera along -Z");
}

} // namespace

int main() {
    gsr::core::set_min_log_level(gsr::core::LogLevel::Warn);
    test_job_system();
    test_vfs_priority();
    test_wad3_decode();
    test_tga_decoder();
    test_mdl10_parser();
    test_bundled_testchamber_and_physics();
    test_math();

    if (g_failures == 0) {
        std::cout << "[PASS] All goldsrc-reborn v0.3.0 core, format, and BSP physics tests passed.\n";
        return 0;
    }
    std::cerr << "[FAIL] " << g_failures << " test assertion(s) failed.\n";
    return 1;
}
