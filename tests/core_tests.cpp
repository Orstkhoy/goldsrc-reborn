#include "gsr/core/console.hpp"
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
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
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

std::vector<gsr::u8> string_to_bytes(std::string_view s) {
    return std::vector<gsr::u8>(s.begin(), s.end());
}

std::vector<gsr::u8> make_uncompressed_tga_rgba(
    gsr::u16 w,
    gsr::u16 h,
    gsr::u8 r,
    gsr::u8 g,
    gsr::u8 b,
    gsr::u8 a = 255u
) {
    std::vector<gsr::u8> tga(18, 0);
    tga[2] = 2u; // Uncompressed TrueColor
    write_le<gsr::u16>(tga, 12, w);
    write_le<gsr::u16>(tga, 14, h);
    tga[16] = 32u;   // 32 bpp BGRA
    tga[17] = 0x28u; // top-left origin + 8 alpha bits
    const std::size_t count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    tga.reserve(18u + count * 4u);
    for (std::size_t i = 0; i < count; ++i) {
        tga.push_back(b);
        tga.push_back(g);
        tga.push_back(r);
        tga.push_back(a);
    }
    return tga;
}

std::vector<gsr::u8> make_spr2_single(
    gsr::formats::SprOrientation orient,
    gsr::formats::SprTexFormat fmt,
    gsr::i32 origin_x,
    gsr::i32 origin_y,
    gsr::i32 width,
    gsr::i32 height,
    const std::vector<gsr::u8>& pixels,
    const std::vector<gsr::u8>& palette_rgb
) {
    std::vector<gsr::u8> buf;
    append_le<gsr::u32>(buf, gsr::formats::kSprMagicIdsp);
    append_le<gsr::i32>(buf, gsr::formats::kSprVersionGoldSrc);
    append_le<gsr::i32>(buf, static_cast<gsr::i32>(orient));
    append_le<gsr::i32>(buf, static_cast<gsr::i32>(fmt));
    append_le<gsr::f32>(buf, 16.0f);
    append_le<gsr::i32>(buf, width);
    append_le<gsr::i32>(buf, height);
    append_le<gsr::i32>(buf, 1);    // num_frames = 1
    append_le<gsr::f32>(buf, 0.0f); // beam_length
    append_le<gsr::i32>(buf, 0);    // sync_type

    const gsr::u16 num_colors = static_cast<gsr::u16>(palette_rgb.size() / 3u);
    append_le<gsr::u16>(buf, num_colors);
    buf.insert(buf.end(), palette_rgb.begin(), palette_rgb.end());

    append_le<gsr::i32>(buf, 0); // SPR_SINGLE
    append_le<gsr::i32>(buf, origin_x);
    append_le<gsr::i32>(buf, origin_y);
    append_le<gsr::i32>(buf, width);
    append_le<gsr::i32>(buf, height);
    buf.insert(buf.end(), pixels.begin(), pixels.end());
    return buf;
}

std::vector<gsr::u8> make_spr2_group(
    gsr::formats::SprOrientation orient,
    gsr::formats::SprTexFormat fmt,
    const std::vector<gsr::f32>& intervals,
    const std::vector<std::vector<gsr::u8>>& frame_pixels,
    gsr::i32 width,
    gsr::i32 height,
    const std::vector<gsr::u8>& palette_rgb
) {
    std::vector<gsr::u8> buf;
    append_le<gsr::u32>(buf, gsr::formats::kSprMagicIdsp);
    append_le<gsr::i32>(buf, gsr::formats::kSprVersionGoldSrc);
    append_le<gsr::i32>(buf, static_cast<gsr::i32>(orient));
    append_le<gsr::i32>(buf, static_cast<gsr::i32>(fmt));
    append_le<gsr::f32>(buf, 24.0f);
    append_le<gsr::i32>(buf, width);
    append_le<gsr::i32>(buf, height);
    append_le<gsr::i32>(buf, 1);    // 1 SPR_GROUP entry
    append_le<gsr::f32>(buf, 0.0f);
    append_le<gsr::i32>(buf, 0);

    const gsr::u16 num_colors = static_cast<gsr::u16>(palette_rgb.size() / 3u);
    append_le<gsr::u16>(buf, num_colors);
    buf.insert(buf.end(), palette_rgb.begin(), palette_rgb.end());

    append_le<gsr::i32>(buf, 1); // SPR_GROUP
    append_le<gsr::i32>(buf, static_cast<gsr::i32>(frame_pixels.size()));
    for (gsr::f32 iv : intervals) {
        append_le<gsr::f32>(buf, iv);
    }
    for (std::size_t i = 0; i < frame_pixels.size(); ++i) {
        append_le<gsr::i32>(buf, -width / 2);
        append_le<gsr::i32>(buf, height / 2);
        append_le<gsr::i32>(buf, width);
        append_le<gsr::i32>(buf, height);
        buf.insert(buf.end(), frame_pixels[i].begin(), frame_pixels[i].end());
    }
    return buf;
}

std::vector<gsr::u8> make_animated_mdl10(bool corrupt_zero_total_rle) {
    std::vector<gsr::u8> mdl(244, 0);
    write_le<gsr::u32>(mdl, 0, gsr::formats::kMdlMagicIdst);
    write_le<gsr::i32>(mdl, 4, gsr::formats::kMdlVersionGoldSrc);
    std::memcpy(mdl.data() + 8, "models/anim_test.mdl", 20);

    // 2 bones (2 * 112 bytes)
    const gsr::i32 bone_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 2u * 112u, 0);

    // Bone 0 ("root"): parent = -1, scale[0] = 0.5f (pos X channel)
    std::memcpy(mdl.data() + static_cast<std::size_t>(bone_ofs), "root", 4);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bone_ofs) + 32, -1);
    write_le<gsr::f32>(mdl, static_cast<std::size_t>(bone_ofs) + 88 + 0 * 4, 0.5f);

    // Bone 1 ("arm"): parent = 0, scale[5] = pi/180 (rot Z channel in degrees)
    const std::size_t bone1_ofs = static_cast<std::size_t>(bone_ofs) + 112u;
    std::memcpy(mdl.data() + bone1_ofs, "arm", 3);
    write_le<gsr::i32>(mdl, bone1_ofs + 32, 0);
    write_le<gsr::f32>(mdl, bone1_ofs + 88 + 5 * 4, gsr::math::kPi / 180.0f);

    // mstudioanim_t[2] (2 * 12 bytes) followed by RLE value streams
    const gsr::i32 anim_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 2u * 12u, 0);

    // Bone 0 channel 0 (pos X): raw {0, 20, 40} * 0.5 -> {0.0, 10.0, 20.0}
    const std::size_t rle0_ofs = mdl.size();
    if (corrupt_zero_total_rle) {
        mdl.push_back(1u); // valid = 1
        mdl.push_back(0u); // total = 0 (corrupt!)
        append_le<gsr::i16>(mdl, 0);
    } else {
        mdl.push_back(3u); // valid = 3
        mdl.push_back(3u); // total = 3
        append_le<gsr::i16>(mdl, 0);
        append_le<gsr::i16>(mdl, 20);
        append_le<gsr::i16>(mdl, 40);
    }
    write_le<gsr::u16>(
        mdl,
        static_cast<std::size_t>(anim_ofs) + 0u * 2u,
        static_cast<gsr::u16>(rle0_ofs - static_cast<std::size_t>(anim_ofs))
    );

    // Bone 1 channel 5 (rot Z): raw {0, 90, 270} deg -> {0, pi/2, 3*pi/2}
    // Note: 270 deg -> 0 deg wrap exercises shortest-arc quaternion SLERP!
    const std::size_t rle1_ofs = mdl.size();
    if (corrupt_zero_total_rle) {
        mdl.push_back(0u); // valid = 0
        mdl.push_back(0u); // total = 0 (corrupt!)
    } else {
        mdl.push_back(3u); // valid = 3
        mdl.push_back(3u); // total = 3
        append_le<gsr::i16>(mdl, 0);
        append_le<gsr::i16>(mdl, 90);
        append_le<gsr::i16>(mdl, 270);
    }
    const std::size_t bone1_anim_ofs = static_cast<std::size_t>(anim_ofs) + 12u;
    write_le<gsr::u16>(
        mdl,
        bone1_anim_ofs + 5u * 2u,
        static_cast<gsr::u16>(rle1_ofs - bone1_anim_ofs)
    );

    // mstudioseqdesc_t (176 bytes): fps=10, 3 frames, STUDIO_LOOPING
    const gsr::i32 seq_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 176u, 0);
    std::memcpy(mdl.data() + static_cast<std::size_t>(seq_ofs), "swing", 5);
    write_le<gsr::f32>(mdl, static_cast<std::size_t>(seq_ofs) + 32, 10.0f);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 36, gsr::formats::kStudioLooping);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 56, 3);        // numframes
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 120, 1);       // numblends
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 124, anim_ofs); // animindex
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 156, 0);       // seqgroup

    // Verts (3), norms (3), bone bindings ({1, 1, 0})
    const gsr::i32 vert_ofs = static_cast<gsr::i32>(mdl.size());
    const gsr::f32 vs[3][3] = {{10.0f, 0.0f, 0.0f}, {10.0f, 5.0f, 0.0f}, {0.0f, 0.0f, 10.0f}};
    for (const auto& v : vs) {
        append_le<gsr::f32>(mdl, v[0]);
        append_le<gsr::f32>(mdl, v[1]);
        append_le<gsr::f32>(mdl, v[2]);
    }
    const gsr::i32 norm_ofs = static_cast<gsr::i32>(mdl.size());
    for (int i = 0; i < 3; ++i) {
        append_le<gsr::f32>(mdl, 0.0f);
        append_le<gsr::f32>(mdl, 0.0f);
        append_le<gsr::f32>(mdl, 1.0f);
    }
    const gsr::i32 vinfo_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.insert(mdl.end(), {1u, 1u, 0u});

    // TriCmds: 1 strip of 3 vertices + terminator 0
    const gsr::i32 tri_ofs = static_cast<gsr::i32>(mdl.size());
    append_le<gsr::i16>(mdl, 3);
    for (gsr::u16 i = 0; i < 3; ++i) {
        append_le<gsr::u16>(mdl, i);
        append_le<gsr::u16>(mdl, i);
        append_le<gsr::i16>(mdl, static_cast<gsr::i16>(i * 2));
        append_le<gsr::i16>(mdl, 0);
    }
    append_le<gsr::i16>(mdl, 0);

    // Mesh (20 bytes)
    const gsr::i32 mesh_ofs = static_cast<gsr::i32>(mdl.size());
    append_le<gsr::i32>(mdl, 1);
    append_le<gsr::i32>(mdl, tri_ofs);
    append_le<gsr::i32>(mdl, 0);
    append_le<gsr::i32>(mdl, 3);
    append_le<gsr::i32>(mdl, 0);

    // Submodel (112 bytes)
    const gsr::i32 model_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 112u, 0);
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
    mdl.resize(mdl.size() + 76u, 0);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bp_ofs) + 64, 1);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bp_ofs) + 72, model_ofs);

    // Header indices
    write_le<gsr::i32>(mdl, 140, 2);
    write_le<gsr::i32>(mdl, 144, bone_ofs);
    write_le<gsr::i32>(mdl, 164, 1);
    write_le<gsr::i32>(mdl, 168, seq_ofs);
    write_le<gsr::i32>(mdl, 204, 1);
    write_le<gsr::i32>(mdl, 208, bp_ofs);

    return mdl;
}

std::vector<gsr::u8> build_bsp_lump_file(
    const std::array<std::vector<gsr::u8>, gsr::formats::kBspLumpCount>& lumps
) {
    constexpr std::size_t kHeaderSize = 4u + gsr::formats::kBspLumpCount * 8u;
    std::vector<gsr::u8> bsp(kHeaderSize, 0);
    write_le<gsr::i32>(bsp, 0, gsr::formats::kBspVersionGoldSrc);

    for (std::size_t i = 0; i < gsr::formats::kBspLumpCount; ++i) {
        while ((bsp.size() & 3u) != 0u) {
            bsp.push_back(0u);
        }
        const gsr::i32 ofs = static_cast<gsr::i32>(bsp.size());
        const gsr::i32 len = static_cast<gsr::i32>(lumps[i].size());
        write_le<gsr::i32>(bsp, 4u + i * 8u, ofs);
        write_le<gsr::i32>(bsp, 4u + i * 8u + 4u, len);
        bsp.insert(bsp.end(), lumps[i].begin(), lumps[i].end());
    }
    return bsp;
}

std::vector<gsr::u8> make_two_room_pvs_bsp30() {
    std::array<std::vector<gsr::u8>, gsr::formats::kBspLumpCount> lumps{};

    // 0: Entities
    const std::string ents =
        "{\n\"classname\" \"worldspawn\"\n\"skyname\" \"desert\"\n}\n"
        "{\n\"classname\" \"info_player_start\"\n\"origin\" \"-100 0 32\"\n\"angle\" \"0\"\n}\n";
    lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Entities)] = string_to_bytes(ents);
    lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Entities)].push_back(0u);

    // 1: Planes (Plane 0: X=0 split, Plane 1: X=-500 solid boundary, Plane 2: Z=0 floor)
    auto& planes = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Planes)];
    auto push_plane = [&](gsr::f32 nx, gsr::f32 ny, gsr::f32 nz, gsr::f32 dist, gsr::i32 type) {
        append_le<gsr::f32>(planes, nx);
        append_le<gsr::f32>(planes, ny);
        append_le<gsr::f32>(planes, nz);
        append_le<gsr::f32>(planes, dist);
        append_le<gsr::i32>(planes, type);
    };
    push_plane(1.0f, 0.0f, 0.0f, 0.0f, 0);
    push_plane(1.0f, 0.0f, 0.0f, -500.0f, 0);
    push_plane(0.0f, 0.0f, 1.0f, 0.0f, 2);

    // 2: Textures (2 distinct miptex textures so Room A and Room B form 2 batches)
    const auto tex_a = make_synthetic_miptex("ROOMA_FLR", 16, 16, 200, 60, 60);
    const auto tex_b = make_synthetic_miptex("ROOMB_FLR", 16, 16, 60, 60, 200);
    auto& tex_lump = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Textures)];
    append_le<gsr::i32>(tex_lump, 2);
    tex_lump.resize(12, 0);
    write_le<gsr::i32>(tex_lump, 4, static_cast<gsr::i32>(tex_lump.size()));
    tex_lump.insert(tex_lump.end(), tex_a.begin(), tex_a.end());
    while ((tex_lump.size() & 3u) != 0u) tex_lump.push_back(0u);
    write_le<gsr::i32>(tex_lump, 8, static_cast<gsr::i32>(tex_lump.size()));
    tex_lump.insert(tex_lump.end(), tex_b.begin(), tex_b.end());

    // 3: Vertices (Room A quad at x<0, Room B quad at x>0)
    auto& verts = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Vertices)];
    const gsr::f32 vdata[8][3] = {
        {-200.0f, -64.0f, 0.0f}, {-50.0f, -64.0f, 0.0f}, {-50.0f, 64.0f, 0.0f}, {-200.0f, 64.0f, 0.0f},
        {50.0f, -64.0f, 0.0f},   {200.0f, -64.0f, 0.0f}, {200.0f, 64.0f, 0.0f}, {50.0f, 64.0f, 0.0f}
    };
    for (const auto& v : vdata) {
        append_le<gsr::f32>(verts, v[0]);
        append_le<gsr::f32>(verts, v[1]);
        append_le<gsr::f32>(verts, v[2]);
    }

    // 4: Visibility (vis_leafs=10 -> 2 bytes/row, exercising GoldSrc RLE 0x00, count compression)
    // Leaf 1 (ofs 0): sees only Leaf 1 -> {0x01, 0x00, 0x01}
    // Leaf 2 (ofs 3): sees only Leaf 2 -> {0x02, 0x00, 0x01}
    // Leaf 10 (ofs 6): leading zero-run skipping leaves 1..8, bit 1 of byte 1 -> {0x00, 0x01, 0x02}
    lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Visibility)] = {
        0x01u, 0x00u, 0x01u,
        0x02u, 0x00u, 0x01u,
        0x00u, 0x01u, 0x02u
    };

    // 5: Nodes (Node 0 splits at Plane 0 X=0: front->Leaf 2 (-3), back->Node 1;
    //           Node 1 splits at Plane 1 X=-500: front->Leaf 1 (-2), back->Leaf 0 (-1))
    auto& nodes = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Nodes)];
    auto push_node = [&](gsr::u32 plane_num, gsr::i16 c0, gsr::i16 c1) {
        append_le<gsr::u32>(nodes, plane_num);
        append_le<gsr::i16>(nodes, c0);
        append_le<gsr::i16>(nodes, c1);
        for (int k = 0; k < 3; ++k) append_le<gsr::i16>(nodes, -500);
        for (int k = 0; k < 3; ++k) append_le<gsr::i16>(nodes, 500);
        append_le<gsr::u16>(nodes, 0u);
        append_le<gsr::u16>(nodes, 0u);
    };
    push_node(0u, -3, 1);
    push_node(1u, -2, -1);

    // 6: TexInfo (2 entries referencing miptex 0 and 1)
    auto& texinfo = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::TexInfo)];
    for (gsr::i32 mi = 0; mi < 2; ++mi) {
        append_le<gsr::f32>(texinfo, 1.0f); append_le<gsr::f32>(texinfo, 0.0f);
        append_le<gsr::f32>(texinfo, 0.0f); append_le<gsr::f32>(texinfo, 0.0f);
        append_le<gsr::f32>(texinfo, 0.0f); append_le<gsr::f32>(texinfo, 1.0f);
        append_le<gsr::f32>(texinfo, 0.0f); append_le<gsr::f32>(texinfo, 0.0f);
        append_le<gsr::i32>(texinfo, mi);
        append_le<gsr::i32>(texinfo, 1); // TEX_SPECIAL (unlit)
    }

    // 7: Faces (Face 0 in Room A, Face 1 in Room B)
    auto& faces = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Faces)];
    for (gsr::i16 fi = 0; fi < 2; ++fi) {
        append_le<gsr::u16>(faces, 2u); // Plane 2 (Z=0)
        append_le<gsr::i16>(faces, 0);
        append_le<gsr::i32>(faces, static_cast<gsr::i32>(fi) * 4);
        append_le<gsr::i16>(faces, 4);
        append_le<gsr::i16>(faces, fi);
        faces.insert(faces.end(), {255u, 255u, 255u, 255u});
        append_le<gsr::i32>(faces, -1);
    }

    // 10: Leaves (Leaf 0 solid, Leaf 1 Room A, Leaf 2 Room B, Leaves 3..10)
    auto& leaves = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Leaves)];
    auto push_leaf = [&](gsr::i32 contents, gsr::i32 vis_ofs, gsr::u16 first_ms, gsr::u16 num_ms) {
        append_le<gsr::i32>(leaves, contents);
        append_le<gsr::i32>(leaves, vis_ofs);
        for (int k = 0; k < 3; ++k) append_le<gsr::i16>(leaves, -200);
        for (int k = 0; k < 3; ++k) append_le<gsr::i16>(leaves, 200);
        append_le<gsr::u16>(leaves, first_ms);
        append_le<gsr::u16>(leaves, num_ms);
        leaves.insert(leaves.end(), {0u, 0u, 0u, 0u});
    };
    push_leaf(-2, -1, 0u, 0u); // Leaf 0: solid
    push_leaf(-1, 0, 0u, 1u);  // Leaf 1: Room A -> MarkSurface 0 (Face 0)
    push_leaf(-1, 3, 1u, 1u);  // Leaf 2: Room B -> MarkSurface 1 (Face 1)
    for (int li = 3; li <= 9; ++li) {
        push_leaf(-1, 0, 0u, 0u);
    }
    push_leaf(-1, 6, 0u, 0u);  // Leaf 10: RLE leading-zero test row

    // 11: MarkSurfaces
    auto& ms = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::MarkSurfaces)];
    append_le<gsr::u16>(ms, 0u);
    append_le<gsr::u16>(ms, 1u);

    // 12: Edges (Edge 0 dummy + 8 quad edges)
    auto& edges = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Edges)];
    const gsr::u16 edata[9][2] = {
        {0u, 0u},
        {0u, 1u}, {1u, 2u}, {2u, 3u}, {3u, 0u},
        {4u, 5u}, {5u, 6u}, {6u, 7u}, {7u, 4u}
    };
    for (const auto& e : edata) {
        append_le<gsr::u16>(edges, e[0]);
        append_le<gsr::u16>(edges, e[1]);
    }

    // 13: SurfEdges
    auto& se = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::SurfEdges)];
    for (gsr::i32 i = 1; i <= 8; ++i) {
        append_le<gsr::i32>(se, i);
    }

    // 14: Models (Model 0 = worldspawn)
    auto& models = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Models)];
    append_le<gsr::f32>(models, -500.0f); append_le<gsr::f32>(models, -128.0f); append_le<gsr::f32>(models, 0.0f);
    append_le<gsr::f32>(models, 500.0f);  append_le<gsr::f32>(models, 128.0f);  append_le<gsr::f32>(models, 128.0f);
    append_le<gsr::f32>(models, 0.0f);    append_le<gsr::f32>(models, 0.0f);    append_le<gsr::f32>(models, 0.0f);
    append_le<gsr::i32>(models, 0);  // headnode[0]
    append_le<gsr::i32>(models, -1); // headnode[1]
    append_le<gsr::i32>(models, -1); // headnode[2]
    append_le<gsr::i32>(models, -1); // headnode[3]
    append_le<gsr::i32>(models, 10); // visleafs
    append_le<gsr::i32>(models, 0);  // firstface
    append_le<gsr::i32>(models, 2);  // numfaces

    return build_bsp_lump_file(lumps);
}

std::vector<gsr::u8> make_world_entities_bsp30() {
    std::array<std::vector<gsr::u8>, gsr::formats::kBspLumpCount> lumps{};

    const std::string ents =
        "{\n\"classname\" \"worldspawn\"\n\"skyname\" \"nebula\"\n}\n"
        "{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 0 32\"\n\"angle\" \"90\"\n}\n"
        "{\n\"classname\" \"env_glow\"\n\"model\" \"sprites/test_glow.spr\"\n\"origin\" \"64 0 48\"\n"
        "\"scale\" \"0.5\"\n\"renderamt\" \"204\"\n\"rendercolor\" \"255 128 64\"\n}\n"
        "{\n\"classname\" \"env_sprite\"\n\"model\" \"sprites/test_anim.spr\"\n\"origin\" \"-64 0 48\"\n"
        "\"scale\" \"1.25\"\n\"framerate\" \"10\"\n\"rendermode\" \"2\"\n\"renderamt\" \"255\"\n}\n"
        "{\n\"classname\" \"cycler\"\n\"model\" \"models/test_anim.mdl\"\n\"origin\" \"0 96 0\"\n"
        "\"angles\" \"0 90 0\"\n\"sequence\" \"0\"\n\"framerate\" \"1.0\"\n}\n";
    lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Entities)] = string_to_bytes(ents);
    lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Entities)].push_back(0u);

    // Minimal floor quad so world mesh uploads cleanly
    auto& planes = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Planes)];
    append_le<gsr::f32>(planes, 0.0f); append_le<gsr::f32>(planes, 0.0f);
    append_le<gsr::f32>(planes, 1.0f); append_le<gsr::f32>(planes, 0.0f);
    append_le<gsr::i32>(planes, 2);

    const auto floor_tex = make_synthetic_miptex("FLOOR01", 16, 16, 120, 120, 120);
    auto& tex_lump = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Textures)];
    append_le<gsr::i32>(tex_lump, 1);
    append_le<gsr::i32>(tex_lump, 8);
    tex_lump.insert(tex_lump.end(), floor_tex.begin(), floor_tex.end());

    auto& verts = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Vertices)];
    const gsr::f32 vdata[4][3] = {
        {-128.0f, -128.0f, 0.0f}, {128.0f, -128.0f, 0.0f},
        {128.0f, 128.0f, 0.0f},   {-128.0f, 128.0f, 0.0f}
    };
    for (const auto& v : vdata) {
        append_le<gsr::f32>(verts, v[0]);
        append_le<gsr::f32>(verts, v[1]);
        append_le<gsr::f32>(verts, v[2]);
    }

    auto& texinfo = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::TexInfo)];
    append_le<gsr::f32>(texinfo, 1.0f); append_le<gsr::f32>(texinfo, 0.0f);
    append_le<gsr::f32>(texinfo, 0.0f); append_le<gsr::f32>(texinfo, 0.0f);
    append_le<gsr::f32>(texinfo, 0.0f); append_le<gsr::f32>(texinfo, 1.0f);
    append_le<gsr::f32>(texinfo, 0.0f); append_le<gsr::f32>(texinfo, 0.0f);
    append_le<gsr::i32>(texinfo, 0);
    append_le<gsr::i32>(texinfo, 1);

    auto& faces = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Faces)];
    append_le<gsr::u16>(faces, 0u);
    append_le<gsr::i16>(faces, 0);
    append_le<gsr::i32>(faces, 0);
    append_le<gsr::i16>(faces, 4);
    append_le<gsr::i16>(faces, 0);
    faces.insert(faces.end(), {255u, 255u, 255u, 255u});
    append_le<gsr::i32>(faces, -1);

    auto& edges = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Edges)];
    const gsr::u16 edata[5][2] = {{0u, 0u}, {0u, 1u}, {1u, 2u}, {2u, 3u}, {3u, 0u}};
    for (const auto& e : edata) {
        append_le<gsr::u16>(edges, e[0]);
        append_le<gsr::u16>(edges, e[1]);
    }
    auto& se = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::SurfEdges)];
    for (gsr::i32 i = 1; i <= 4; ++i) append_le<gsr::i32>(se, i);

    auto& models = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Models)];
    append_le<gsr::f32>(models, -128.0f); append_le<gsr::f32>(models, -128.0f); append_le<gsr::f32>(models, 0.0f);
    append_le<gsr::f32>(models, 128.0f);  append_le<gsr::f32>(models, 128.0f);  append_le<gsr::f32>(models, 128.0f);
    append_le<gsr::f32>(models, 0.0f);    append_le<gsr::f32>(models, 0.0f);    append_le<gsr::f32>(models, 0.0f);
    append_le<gsr::i32>(models, -1);
    append_le<gsr::i32>(models, -1);
    append_le<gsr::i32>(models, -1);
    append_le<gsr::i32>(models, -1);
    append_le<gsr::i32>(models, 0);
    append_le<gsr::i32>(models, 0);
    append_le<gsr::i32>(models, 1);

    return build_bsp_lump_file(lumps);
}

std::vector<gsr::u8> make_crouch_vent_bsp30() {
    std::array<std::vector<gsr::u8>, gsr::formats::kBspLumpCount> lumps{};

    // Planes:
    // 0: Z = 1000 (Hull 1 standing is solid everywhere below z=1000)
    // 1: Z = 18   (Hull 3 vent floor)
    // 2: Z = 46   (Hull 3 vent ceiling)
    // 3: X = 100  (Hull 3 vent east wall)
    // 4: X = -100 (Hull 3 vent west wall)
    auto& planes = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Planes)];
    auto push_plane = [&](gsr::f32 nx, gsr::f32 ny, gsr::f32 nz, gsr::f32 dist, gsr::i32 type) {
        append_le<gsr::f32>(planes, nx);
        append_le<gsr::f32>(planes, ny);
        append_le<gsr::f32>(planes, nz);
        append_le<gsr::f32>(planes, dist);
        append_le<gsr::i32>(planes, type);
    };
    push_plane(0.0f, 0.0f, 1.0f, 1000.0f, 2);
    push_plane(0.0f, 0.0f, 1.0f, 18.0f, 2);
    push_plane(0.0f, 0.0f, 1.0f, 46.0f, 2);
    push_plane(1.0f, 0.0f, 0.0f, 100.0f, 0);
    push_plane(1.0f, 0.0f, 0.0f, -100.0f, 0);

    // ClipNodes:
    // 0 (Hull 1 root): plane 0 -> front(z>=1000)=EMPTY(-1), back(z<1000)=SOLID(-2)
    // 1 (Hull 3 west): plane 4 -> front(x>=-100)=EMPTY(-1), back(x<-100)=SOLID(-2)
    // 2 (Hull 3 east): plane 3 -> front(x>=100)=SOLID(-2),  back(x<100)=node 1
    // 3 (Hull 3 ceil): plane 2 -> front(z>=46)=SOLID(-2),   back(z<46)=node 2
    // 4 (Hull 3 root): plane 1 -> front(z>=18)=node 3,      back(z<18)=SOLID(-2)
    auto& clips = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::ClipNodes)];
    auto push_clip = [&](gsr::i32 plane_num, gsr::i16 front, gsr::i16 back) {
        append_le<gsr::i32>(clips, plane_num);
        append_le<gsr::i16>(clips, front);
        append_le<gsr::i16>(clips, back);
    };
    push_clip(0, -1, -2);
    push_clip(4, -1, -2);
    push_clip(3, -2, 1);
    push_clip(2, -2, 2);
    push_clip(1, 3, -2);

    // Model 0: headnode[1] = 0 (standing), headnode[3] = 4 (crouching)
    auto& models = lumps[static_cast<std::size_t>(gsr::formats::BspLumpType::Models)];
    append_le<gsr::f32>(models, -100.0f); append_le<gsr::f32>(models, -100.0f); append_le<gsr::f32>(models, 0.0f);
    append_le<gsr::f32>(models, 100.0f);  append_le<gsr::f32>(models, 100.0f);  append_le<gsr::f32>(models, 64.0f);
    append_le<gsr::f32>(models, 0.0f);    append_le<gsr::f32>(models, 0.0f);    append_le<gsr::f32>(models, 0.0f);
    append_le<gsr::i32>(models, 0); // headnode[0]
    append_le<gsr::i32>(models, 0); // headnode[1] (standing)
    append_le<gsr::i32>(models, 0); // headnode[2]
    append_le<gsr::i32>(models, 4); // headnode[3] (crouching)
    append_le<gsr::i32>(models, 0); // visleafs
    append_le<gsr::i32>(models, 0); // firstface
    append_le<gsr::i32>(models, 0); // numfaces

    return build_bsp_lump_file(lumps);
}

void test_cvar_and_console() {
    // 1. CVarRegistry tests
    gsr::core::CVarRegistry reg;
    int change_calls = 0;
    std::string last_cb_name;
    std::string last_cb_val;

    reg.register_cvar(
        gsr::core::CVarDesc{
            "sv_test_speed",
            "500",
            "Bounded test speed",
            gsr::core::cvar_flag(gsr::core::CVarFlags::Archive),
            10.0f,
            200.0f
        },
        [&](std::string_view name, std::string_view val) {
            ++change_calls;
            last_cb_name = std::string(name);
            last_cb_val = std::string(val);
        }
    );

    expect(reg.exists("SV_TEST_SPEED"), "CVarRegistry lookup is case-insensitive");
    expect(std::fabs(reg.get_float("sv_test_speed") - 200.0f) < 1e-4f, "CVar default is clamped to max_value");
    expect(reg.get_help("SV_Test_Speed") == "Bounded test speed", "CVar help lookup is case-insensitive");

    expect(reg.set_float("SV_TEST_SPEED", -50.0f), "CVar set_float accepts finite value and clamps");
    expect(std::fabs(reg.get_float("sv_test_speed") - 10.0f) < 1e-4f, "CVar clamps below min_value");
    expect(change_calls == 1 && last_cb_name == "sv_test_speed" && last_cb_val == "10", "CVar on_change fires on value change");

    expect(reg.set_int("sv_test_speed", 10), "CVar set_int to identical value succeeds");
    expect(change_calls == 1, "CVar on_change does not re-fire when value is unchanged");

    expect(reg.set_string("sv_test_speed", "999"), "CVar set_string clamps to max");
    expect(reg.get_int("sv_test_speed") == 200 && change_calls == 2, "CVar set_string updates and fires callback");

    // NaN / Inf / non-numeric rejection
    expect(!reg.set_float("sv_test_speed", std::numeric_limits<gsr::f32>::quiet_NaN()), "CVar rejects NaN float");
    expect(!reg.set_float("sv_test_speed", std::numeric_limits<gsr::f32>::infinity()), "CVar rejects +Inf float");
    expect(!reg.set_float("sv_test_speed", -std::numeric_limits<gsr::f32>::infinity()), "CVar rejects -Inf float");
    expect(!reg.set_string("sv_test_speed", "nan"), "CVar rejects 'nan' string on bounded CVar");
    expect(!reg.set_string("sv_test_speed", "inf"), "CVar rejects 'inf' string on bounded CVar");
    expect(!reg.set_string("sv_test_speed", "not_a_number"), "CVar rejects non-numeric string on bounded CVar");
    expect(reg.get_int("sv_test_speed") == 200, "Rejected writes leave CVar value intact");

    // ReadOnly enforcement
    reg.register_cvar(gsr::core::CVarDesc{
        "version_ro",
        "0.4.0",
        "Read-only version string",
        gsr::core::cvar_flag(gsr::core::CVarFlags::ReadOnly),
        std::nullopt,
        std::nullopt
    });
    expect(!reg.set_string("version_ro", "9.9.9"), "ReadOnly CVar rejects set_string");
    expect(!reg.set_float("version_ro", 1.0f), "ReadOnly CVar rejects set_float");
    expect(!reg.set_int("version_ro", 1), "ReadOnly CVar rejects set_int");
    expect(!reg.set_bool("version_ro", true), "ReadOnly CVar rejects set_bool");
    expect(reg.get_string("version_ro") == "0.4.0", "ReadOnly CVar preserves initial value");

    // get_bool variants
    reg.register_cvar(gsr::core::CVarDesc{"flag_var", "0", "Boolean test", 0u, std::nullopt, std::nullopt});
    for (const char* truthy : {"1", "true", "TRUE", "on", "Yes", "2.5"}) {
        expect(reg.set_string("flag_var", truthy), "CVar accepts truthy string");
        expect(reg.get_bool("flag_var", false) == true, "CVar get_bool parses truthy variant");
    }
    for (const char* falsy : {"0", "false", "FALSE", "off", "no", "", "0.0"}) {
        expect(reg.set_string("flag_var", falsy), "CVar accepts falsy string");
        expect(reg.get_bool("flag_var", true) == false, "CVar get_bool parses falsy variant");
    }
    expect(reg.set_string("flag_var", "maybe"), "CVar accepts arbitrary string");
    expect(reg.get_bool("flag_var", true) == true && reg.get_bool("flag_var", false) == false,
           "CVar get_bool returns fallback for unrecognized text");

    // 2. Console tokenizer & built-in commands
    const auto toks = gsr::core::Console::tokenize_script(
        "echo \"hello \\\"world\\\" \\\\ path\"; sv_test_speed 75 // trailing comment\n"
        "// full-line comment\n"
        "echo \"semi;inside//quotes\"; flag_var 1\n"
    );
    expect(toks.size() == 4u, "Console::tokenize_script splits ; and newlines while ignoring // comments");
    if (toks.size() == 4u) {
        expect(toks[0].size() == 2u && toks[0][0] == "echo" && toks[0][1] == "hello \"world\" \\ path",
               "Console tokenizer handles quotes and escaped quotes/backslashes");
        expect(toks[1].size() == 2u && toks[1][0] == "sv_test_speed" && toks[1][1] == "75",
               "Console tokenizer splits on ; and strips // comments");
        expect(toks[2].size() == 2u && toks[2][1] == "semi;inside//quotes",
               "Console tokenizer preserves ; and // inside quotes");
        expect(toks[3].size() == 2u && toks[3][0] == "flag_var" && toks[3][1] == "1",
               "Console tokenizer parses final chained command");
    }

    gsr::core::Console con(reg);
    con.execute_line("echo GoldSrc Reborn v0.4.0");
    expect(!con.lines().empty() && con.lines().back() == "GoldSrc Reborn v0.4.0", "echo prints to console scrollback");

    reg.set_bool("flag_var", false);
    con.execute_line("toggle flag_var");
    expect(reg.get_bool("flag_var") == true, "toggle flips 0 -> 1");
    con.execute_line("toggle flag_var");
    expect(reg.get_bool("flag_var") == false, "toggle flips 1 -> 0");
    con.execute_line("toggle flag_var alpha beta");
    expect(reg.get_string("flag_var") == "alpha", "toggle with 2 custom values picks first");
    con.execute_line("toggle flag_var alpha beta");
    expect(reg.get_string("flag_var") == "beta", "toggle with 2 custom values alternates to second");

    con.execute_line("clear");
    expect(con.lines().empty(), "clear command empties console scrollback");

    con.execute_line("find test_speed");
    expect(con.joined_lines().find("sv_test_speed") != std::string::npos, "find locates matching CVar");
    con.execute_line("clear");
    con.execute_line("cvarlist sv_");
    expect(con.joined_lines().find("sv_test_speed") != std::string::npos, "cvarlist lists matching CVars");
    con.execute_line("clear");
    con.execute_line("cmdlist ec");
    expect(con.joined_lines().find("echo") != std::string::npos, "cmdlist lists matching commands");

    // .cfg parsing via Vfs memory files (config.cfg + autoexec.cfg)
    gsr::core::Vfs cfg_vfs;
    cfg_vfs.mount_memory_file(
        "config.cfg",
        string_to_bytes("// config defaults\nsv_test_speed 50\nflag_var \"from_config\"\n")
    );
    cfg_vfs.mount_memory_file(
        "autoexec.cfg",
        string_to_bytes("sv_test_speed 125; echo \"autoexec ran\"\n")
    );
    con.bind_vfs(&cfg_vfs);

    auto cfg_res = con.exec_file(cfg_vfs, "config.cfg");
    expect(cfg_res.ok() && cfg_res.value() == 2u, "exec_file parses config.cfg cleanly");
    expect(reg.get_int("sv_test_speed") == 50 && reg.get_string("flag_var") == "from_config",
           "config.cfg applies CVar values");

    auto auto_res = con.exec_file(cfg_vfs, "autoexec"); // Implicit .cfg extension
    expect(auto_res.ok() && auto_res.value() == 2u, "exec_file supports implicit .cfg suffix");
    expect(reg.get_int("sv_test_speed") == 125, "autoexec.cfg overrides config.cfg");

    // Infinite recursive exec guard (a.cfg -> b.cfg -> a.cfg must terminate cleanly within depth 8)
    int rec_steps = 0;
    con.register_command("rec_tick", "Count recursive exec ticks", [&](std::span<const std::string_view>, gsr::core::Console&) {
        ++rec_steps;
    });
    cfg_vfs.mount_memory_file("a.cfg", string_to_bytes("rec_tick\nexec b.cfg\n"));
    cfg_vfs.mount_memory_file("b.cfg", string_to_bytes("rec_tick\nexec a.cfg\n"));
    con.execute_line("clear");
    auto rec_res = con.exec_file(cfg_vfs, "a.cfg");
    expect(rec_res.ok(), "Recursive exec chain terminates cleanly without crashing");
    expect(rec_steps == static_cast<int>(gsr::core::Console::kMaxExecDepth),
           "Recursive exec guard stops exactly at kMaxExecDepth (8)");
    expect(con.joined_lines().find("recursion depth limit") != std::string::npos,
           "Recursive exec guard logs depth limit message");

    // enqueue_command / execute_pending
    con.enqueue_command("sv_test_speed 88");
    con.enqueue_command("echo queued_ok");
    expect(reg.get_int("sv_test_speed") == 125, "Enqueued commands do not run until execute_pending");
    const gsr::u32 ran = con.execute_pending();
    expect(ran == 2u && reg.get_int("sv_test_speed") == 88, "execute_pending drains all queued commands");
    expect(con.execute_pending() == 0u, "Subsequent execute_pending returns 0");

    // 3. Engine CVar / Command integration
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig ecfg{};
    ecfg.graphics_backend = gsr::rhi::BackendType::Null;
    ecfg.load_default_testchamber = true;
    expect(engine.initialize(ecfg).ok(), "Engine initializes for CVar/Console integration test");

    // sv_gravity modifies PlayerMove::gravity() and slows fall velocity
    expect(std::fabs(engine.player().gravity() - 800.0f) < 1e-3f, "Default sv_gravity is 800");
    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 5; ++i) {
        engine.step_player(idle, 1.0f / 60.0f);
    }
    const gsr::f32 normal_fall_vz = engine.player().velocity_goldsrc().z;

    engine.execute_command("map gsr_testchamber");
    engine.execute_command("sv_gravity 200");
    expect(std::fabs(engine.player().gravity() - 200.0f) < 1e-3f, "sv_gravity command updates PlayerMove::gravity()");
    for (int i = 0; i < 5; ++i) {
        engine.step_player(idle, 1.0f / 60.0f);
    }
    const gsr::f32 low_fall_vz = engine.player().velocity_goldsrc().z;
    expect(normal_fall_vz < -40.0f && low_fall_vz < 0.0f && std::fabs(low_fall_vz) < std::fabs(normal_fall_vz) * 0.5f,
           "Lower sv_gravity slows player fall velocity");

    // r_fullbright, r_overbright, cl_showpos, format_showpos
    engine.execute_command("r_fullbright 1; r_overbright 2.25; cl_showpos 1");
    expect(engine.cvars().get_bool("r_fullbright") == true, "r_fullbright CVar updates via console");
    expect(std::fabs(engine.cvars().get_float("r_overbright") - 2.25f) < 1e-4f, "r_overbright CVar updates via console");
    expect(engine.cvars().get_bool("cl_showpos") == true, "cl_showpos CVar updates via console");

    const std::string showpos = engine.format_showpos(0.5f, -0.25f);
    expect(showpos.find("pos:(") != std::string::npos &&
               showpos.find("ang:(") != std::string::npos &&
               showpos.find("vel:") != std::string::npos,
           "format_showpos formats position, angles, and velocity");

    // noclip toggle command
    expect(!engine.is_noclip(), "Testchamber boots with noclip OFF");
    engine.execute_command("noclip");
    expect(engine.is_noclip(), "noclip command toggles noclip ON");
    engine.execute_command("noclip");
    expect(!engine.is_noclip(), "noclip command toggles noclip OFF");

    // map gsr_testchamber reloads cleanly and triggers consume_spawn_reset()
    gsr::f32 reset_yaw = 0.0f;
    gsr::f32 reset_pitch = 1.0f;
    (void)engine.consume_spawn_reset(reset_yaw, reset_pitch);
    expect(!engine.consume_spawn_reset(reset_yaw, reset_pitch), "consume_spawn_reset clears after first read");

    engine.execute_command("map gsr_testchamber");
    expect(engine.has_loaded_world() && engine.loaded_world_info().map_name == "gsr_testchamber.bsp",
           "map gsr_testchamber reloads cleanly");
    expect(engine.consume_spawn_reset(reset_yaw, reset_pitch) && std::fabs(reset_pitch) < 1e-6f,
           "map reload triggers consume_spawn_reset()");
    expect(!engine.consume_spawn_reset(reset_yaw, reset_pitch), "consume_spawn_reset fires once per map load");

    // Engine::exec_startup_configs() loads config.cfg then autoexec.cfg from VFS
    engine.vfs().mount_memory_file("config.cfg", string_to_bytes("sv_gravity 600\ncl_showpos 0\n"));
    engine.vfs().mount_memory_file("autoexec.cfg", string_to_bytes("sv_gravity 450\n"));
    engine.exec_startup_configs();
    expect(std::fabs(engine.player().gravity() - 450.0f) < 1e-3f && engine.cvars().get_bool("cl_showpos") == false,
           "Engine::exec_startup_configs executes config.cfg followed by autoexec.cfg");

    engine.execute_command("status");
    engine.shutdown();
}

void test_vfs_memory_and_security() {
    const auto tmp_root = std::filesystem::temp_directory_path() / "gsr_vfs_mem_sec_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp_root, ec);
    std::filesystem::create_directories(tmp_root / "cfg", ec);
    std::filesystem::create_directories(tmp_root / "maps", ec);

    {
        std::ofstream f(tmp_root / "cfg" / "User.cfg", std::ios::binary);
        f << "disk_value";
    }
    {
        std::ofstream f(tmp_root / "maps" / "arena.bsp", std::ios::binary);
        f << "bsp";
    }
    {
        std::ofstream f(tmp_root / "secret.cfg", std::ios::binary);
        f << "secret";
    }

    gsr::core::Vfs vfs;
    vfs.mount_directory(tmp_root, 10);
    vfs.mount_memory_file("cfg/user.cfg", string_to_bytes("memory_override"), 20);
    vfs.mount_memory_file("maps/custom.bsp", string_to_bytes("mem_bsp"), 20);
    vfs.mount_memory_file("maps/readme.txt", string_to_bytes("notes"), 20);
    vfs.mount_memory_file("gfx/env/skyrt.tga", string_to_bytes("tga"), 20);

    expect(vfs.memory_file_count() == 4u, "VFS tracks mounted memory file count");
    expect(vfs.exists("CFG/USER.CFG"), "VFS case-insensitive exists works on memory files");
    auto mem_res = vfs.read_file("CFG\\User.CFG");
    expect(mem_res.ok(), "VFS reads memory file with mixed case and backslash");
    if (mem_res) {
        std::string content(mem_res.value().begin(), mem_res.value().end());
        expect(content == "memory_override", "VFS memory file overrides lower-priority host mount");
    }

    const auto bsp_list = vfs.list_files("maps/", ".bsp");
    expect(bsp_list.size() == 2u && bsp_list[0] == "maps/arena.bsp" && bsp_list[1] == "maps/custom.bsp",
           "VFS list_files filters by prefix and extension across memory and host mounts");

    const auto tga_list = vfs.list_files("GFX/ENV/", "tga");
    expect(tga_list.size() == 1u && tga_list[0] == "gfx/env/skyrt.tga",
           "VFS list_files matches prefix/extension case-insensitively");

    // clear_memory_files restores host mount fallback
    vfs.clear_memory_files();
    expect(vfs.memory_file_count() == 0u, "VFS clear_memory_files removes all memory overlays");
    auto disk_res = vfs.read_file("CFG/user.cfg");
    expect(disk_res.ok(), "VFS falls back to host mount with case-insensitive lookup");
    if (disk_res) {
        std::string content(disk_res.value().begin(), disk_res.value().end());
        expect(content == "disk_value", "VFS reads original host file after clearing memory files");
    }

    // Path traversal & absolute path rejection
    vfs.mount_memory_file("../escape.cfg", string_to_bytes("bad"), 30);
    expect(vfs.memory_file_count() == 0u, "VFS refuses mounting path traversal into memory files");
    expect(!vfs.exists("../secret.cfg") && !vfs.read_file("../secret.cfg").ok(),
           "VFS rejects '../secret.cfg' path traversal");
    expect(!vfs.exists("maps/../../secret") && !vfs.read_file("maps/../../secret").ok(),
           "VFS rejects 'maps/../../secret' path traversal");
    expect(!vfs.exists("/etc/passwd") && !vfs.read_file("/etc/passwd").ok(),
           "VFS rejects POSIX absolute path");
    expect(!vfs.exists("C:/Windows/win.ini") && !vfs.read_file("C:/Windows/win.ini").ok(),
           "VFS rejects Windows drive-letter path");

    std::filesystem::remove_all(tmp_root, ec);
}

void test_spr2_parser() {
    std::vector<gsr::u8> pal(256u * 3u, 0u);
    pal[1u * 3u + 0u] = 200u; pal[1u * 3u + 1u] = 100u; pal[1u * 3u + 2u] = 50u;
    pal[2u * 3u + 0u] = 20u;  pal[2u * 3u + 1u] = 180u; pal[2u * 3u + 2u] = 90u;
    pal[255u * 3u + 0u] = 240u; pal[255u * 3u + 1u] = 160u; pal[255u * 3u + 2u] = 80u;

    // 1. SPR_NORMAL single frame
    const auto normal_bytes = make_spr2_single(
        gsr::formats::SprOrientation::VpParallel,
        gsr::formats::SprTexFormat::Normal,
        -1, 2, 2, 2,
        {1u, 2u, 2u, 1u},
        pal
    );
    auto normal_res = gsr::formats::parse_spr2(normal_bytes);
    expect(normal_res.ok(), "SPR v2 parses SPR_NORMAL single frame");
    if (normal_res) {
        const auto& spr = normal_res.value();
        expect(spr.tex_format == gsr::formats::SprTexFormat::Normal && spr.frames.size() == 1u,
               "SPR_NORMAL metadata and frame count match");
        const auto& fr = spr.frames[0];
        expect(fr.width == 2u && fr.height == 2u && fr.origin_x == -1 && fr.origin_y == 2,
               "SPR_NORMAL dimensions and origin_x/y match");
        expect(fr.rgba8[0] == 200u && fr.rgba8[1] == 100u && fr.rgba8[2] == 50u && fr.rgba8[3] == 255u,
               "SPR_NORMAL pixel 0 RGBA8 matches palette");
        expect(fr.rgba8[4] == 20u && fr.rgba8[5] == 180u && fr.rgba8[6] == 90u && fr.rgba8[7] == 255u,
               "SPR_NORMAL pixel 1 RGBA8 matches palette");
    }

    // 2. SPR_ALPHTEST: index 255 -> alpha 0, others -> alpha 255
    const auto alpha_bytes = make_spr2_single(
        gsr::formats::SprOrientation::VpParallelUpright,
        gsr::formats::SprTexFormat::AlphaTest,
        0, 1, 2, 1,
        {255u, 1u},
        pal
    );
    auto alpha_res = gsr::formats::parse_spr2(alpha_bytes);
    expect(alpha_res.ok(), "SPR v2 parses SPR_ALPHTEST frame");
    if (alpha_res) {
        const auto& rgba = alpha_res.value().frames[0].rgba8;
        expect(rgba[3] == 0u, "SPR_ALPHTEST palette index 255 produces alpha 0");
        expect(rgba[4] == 200u && rgba[5] == 100u && rgba[6] == 50u && rgba[7] == 255u,
               "SPR_ALPHTEST non-255 index produces opaque palette RGB");
    }

    // 3. SPR_INDEXALPHA: RGB == palette[255], alpha == pixel index
    const auto idx_alpha_bytes = make_spr2_single(
        gsr::formats::SprOrientation::FacingUpright,
        gsr::formats::SprTexFormat::IndexAlpha,
        0, 1, 2, 1,
        {42u, 200u},
        pal
    );
    auto idx_res = gsr::formats::parse_spr2(idx_alpha_bytes);
    expect(idx_res.ok(), "SPR v2 parses SPR_INDEXALPHA frame");
    if (idx_res) {
        const auto& rgba = idx_res.value().frames[0].rgba8;
        expect(rgba[0] == 240u && rgba[1] == 160u && rgba[2] == 80u && rgba[3] == 42u,
               "SPR_INDEXALPHA pixel 0 uses palette[255] RGB and index as alpha");
        expect(rgba[4] == 240u && rgba[5] == 160u && rgba[6] == 80u && rgba[7] == 200u,
               "SPR_INDEXALPHA pixel 1 uses palette[255] RGB and index as alpha");
    }

    // 4. SPR_ADDITIVE + SPR_GROUP (3 sub-frames with custom intervals)
    const auto group_bytes = make_spr2_group(
        gsr::formats::SprOrientation::VpParallel,
        gsr::formats::SprTexFormat::Additive,
        {0.2f, 0.5f, 0.3f},
        {{1u}, {2u}, {255u}},
        1, 1,
        pal
    );
    auto group_res = gsr::formats::parse_spr2(group_bytes);
    expect(group_res.ok(), "SPR v2 parses SPR_ADDITIVE SPR_GROUP");
    if (group_res) {
        const auto& spr = group_res.value();
        expect(spr.tex_format == gsr::formats::SprTexFormat::Additive && spr.frames.size() == 3u,
               "SPR_GROUP expands into 3 sub-frames");
        expect(std::fabs(spr.frames[0].interval - 0.2f) < 1e-5f &&
                   std::fabs(spr.frames[1].interval - 0.5f) < 1e-5f &&
                   std::fabs(spr.frames[2].interval - 0.3f) < 1e-5f,
               "SPR_GROUP decodes per-frame intervals");

        // Interval-based timing (framerate <= 0): [0,0.2)->0, [0.2,0.7)->1, [0.7,1.0)->2
        expect(gsr::formats::select_spr_frame(spr, 0.0f, 0.0f) == 0u, "select_spr_frame(t=0) selects frame 0");
        expect(gsr::formats::select_spr_frame(spr, 0.25f, 0.0f) == 1u, "select_spr_frame(t=0.25) selects frame 1");
        expect(gsr::formats::select_spr_frame(spr, 0.80f, 0.0f) == 2u, "select_spr_frame(t=0.80) selects frame 2");
        expect(gsr::formats::select_spr_frame(spr, 1.25f, 0.0f) == 1u, "select_spr_frame wraps positive time");
        expect(gsr::formats::select_spr_frame(spr, -0.10f, 0.0f) == 2u, "select_spr_frame wraps negative time to frame 2");
        expect(gsr::formats::select_spr_frame(spr, -0.85f, 0.0f) == 0u, "select_spr_frame wraps negative time to frame 0");

        // Fixed framerate mode
        expect(gsr::formats::select_spr_frame(spr, 0.0f, 10.0f) == 0u, "select_spr_frame fixed fps t=0 -> 0");
        expect(gsr::formats::select_spr_frame(spr, 0.15f, 10.0f) == 1u, "select_spr_frame fixed fps t=0.15 -> 1");
        expect(gsr::formats::select_spr_frame(spr, -0.05f, 10.0f) == 2u, "select_spr_frame fixed fps negative time -> 2");
    }

    // 5. Malformed magic / version / truncated buffers rejected cleanly
    auto bad_magic = normal_bytes;
    bad_magic[0] = 'X';
    expect(!gsr::formats::parse_spr2(bad_magic).ok(), "SPR v2 rejects bad magic");

    auto bad_ver = normal_bytes;
    write_le<gsr::i32>(bad_ver, 4, 1);
    expect(!gsr::formats::parse_spr2(bad_ver).ok(), "SPR v2 rejects unsupported version");

    std::vector<gsr::u8> truncated(normal_bytes.begin(), normal_bytes.end() - 2);
    expect(!gsr::formats::parse_spr2(truncated).ok(), "SPR v2 rejects truncated pixel buffer");
    expect(!gsr::formats::parse_spr2(std::span<const gsr::u8>(normal_bytes.data(), 16)).ok(),
           "SPR v2 rejects truncated header");
}

void test_mdl10_animation_and_external_textures() {
    // 1. Procedural 2-bone animated MDL v10 (pos X + rot Z with shortest-arc SLERP)
    const auto anim_bytes = make_animated_mdl10(false);
    auto anim_res = gsr::formats::parse_mdl10(anim_bytes);
    expect(anim_res.ok(), "Animated 2-bone MDL v10 parses cleanly");
    if (anim_res) {
        const auto& mdl = anim_res.value();
        expect(mdl.bones.size() == 2u && mdl.sequences.size() == 1u, "Parsed 2 bones and 1 sequence");
        expect(mdl.sequences[0].num_frames == 3 && std::fabs(mdl.sequences[0].fps - 10.0f) < 1e-4f,
               "Sequence fps=10 and num_frames=3 match");

        std::vector<gsr::formats::MdlBoneMatrix> bones;
        std::vector<gsr::formats::MdlVertex> skinned;

        // Frame 0 (t = 0.0): root pos X = 0, arm rot Z = 0 deg
        gsr::formats::evaluate_mdl10_pose(mdl, 0u, 0.0f, bones, true);
        expect(bones.size() == 2u, "evaluate_mdl10_pose outputs 2 bone matrices");
        expect(std::fabs(bones[0].m[0][3] - 0.0f) < 1e-4f, "Frame 0 root pos X == 0");
        expect(std::fabs(bones[1].m[0][0] - 1.0f) < 1e-4f && std::fabs(bones[1].m[1][0] - 0.0f) < 1e-4f,
               "Frame 0 arm rot Z == 0 deg");

        gsr::formats::skin_mdl10_vertices(mdl, bones, skinned);
        expect(skinned.size() == 3u &&
                   std::fabs(skinned[0].pos[0] - 10.0f) < 1e-3f &&
                   std::fabs(skinned[0].pos[1] - 0.0f) < 1e-3f &&
                   std::fabs(skinned[0].pos[2] - 0.0f) < 1e-3f,
               "Frame 0 skinned vertex 0 sits at (10, 0, 0)");

        // Frame 0.5 (t = 0.05): root pos X = 5, arm rot Z = 45 deg
        gsr::formats::evaluate_mdl10_pose(mdl, 0u, 0.05f, bones, true);
        const gsr::f32 c45 = std::cos(gsr::math::kPi * 0.25f);
        const gsr::f32 s45 = std::sin(gsr::math::kPi * 0.25f);
        expect(std::fabs(bones[0].m[0][3] - 5.0f) < 1e-3f, "Frame 0.5 interpolates root pos X to 5.0");
        expect(std::fabs(bones[1].m[0][0] - c45) < 1e-3f && std::fabs(bones[1].m[1][0] - s45) < 1e-3f,
               "Frame 0.5 SLERPs arm rot Z to 45 deg");

        gsr::formats::skin_mdl10_vertices(mdl, bones, skinned);
        // GoldSrc: (5 + 10*c45, 10*s45, 0) -> Y-up: (5 + 10*c45, 0, -10*s45)
        expect(std::fabs(skinned[0].pos[0] - (5.0f + 10.0f * c45)) < 1e-2f &&
                   std::fabs(skinned[0].pos[2] - (-10.0f * s45)) < 1e-2f,
               "Frame 0.5 skinned vertex 0 matches interpolated bone transform");

        // Frame 1 (t = 0.1): root pos X = 10, arm rot Z = 90 deg
        gsr::formats::evaluate_mdl10_pose(mdl, 0u, 0.1f, bones, true);
        expect(std::fabs(bones[0].m[0][3] - 10.0f) < 1e-3f, "Frame 1 root pos X == 10.0");
        expect(std::fabs(bones[1].m[0][0] - 0.0f) < 1e-3f && std::fabs(bones[1].m[1][0] - 1.0f) < 1e-3f,
               "Frame 1 arm rot Z == 90 deg");

        gsr::formats::skin_mdl10_vertices(mdl, bones, skinned);
        // GoldSrc: (10, 10, 0) -> Y-up: (10, 0, -10)
        expect(std::fabs(skinned[0].pos[0] - 10.0f) < 1e-2f &&
                   std::fabs(skinned[0].pos[2] - (-10.0f)) < 1e-2f,
               "Frame 1 skinned vertex 0 sits at (10, 0, -10)");

        // Frame 2.5 (t = 0.25): wrap 270 deg -> 0 deg must SLERP via shortest arc (-45 deg, cos=+0.707, sin=-0.707)
        gsr::formats::evaluate_mdl10_pose(mdl, 0u, 0.25f, bones, true);
        expect(std::fabs(bones[1].m[0][0] - c45) < 1e-3f && std::fabs(bones[1].m[1][0] + s45) < 1e-3f,
               "Frame 2.5 uses shortest-arc SLERP from 270 deg to 0 deg (-45 deg)");

        // 120Hz step smoothness check over [0, 0.1]
        bool smooth = true;
        gsr::formats::evaluate_mdl10_pose(mdl, 0u, 0.0f, bones, true);
        gsr::formats::skin_mdl10_vertices(mdl, bones, skinned);
        gsr::Vec3 prev{skinned[0].pos[0], skinned[0].pos[1], skinned[0].pos[2]};
        for (int step = 1; step <= 12; ++step) {
            const gsr::f32 t = static_cast<gsr::f32>(step) / 120.0f;
            gsr::formats::evaluate_mdl10_pose(mdl, 0u, t, bones, true);
            gsr::formats::skin_mdl10_vertices(mdl, bones, skinned);
            const gsr::Vec3 cur{skinned[0].pos[0], skinned[0].pos[1], skinned[0].pos[2]};
            const gsr::f32 dx = cur.x - prev.x;
            const gsr::f32 dy = cur.y - prev.y;
            const gsr::f32 dz = cur.z - prev.z;
            const gsr::f32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (!std::isfinite(dist) || dist <= 0.0f || dist > 2.5f) {
                smooth = false;
                break;
            }
            prev = cur;
        }
        expect(smooth, "120Hz MDL v10 pose interpolation steps smoothly with bounded per-frame deltas");
    }

    // 2. Corrupt RLE span with total == 0 does not hang or crash
    const auto corrupt_bytes = make_animated_mdl10(true);
    auto corrupt_res = gsr::formats::parse_mdl10(corrupt_bytes);
    expect(corrupt_res.ok(), "Corrupt MDL RLE span (total==0) parses without hang or crash");
    if (corrupt_res) {
        std::vector<gsr::formats::MdlBoneMatrix> bones;
        gsr::formats::evaluate_mdl10_pose(corrupt_res.value(), 0u, 0.05f, bones, true);
        expect(bones.size() == 2u && std::isfinite(bones[0].m[0][3]), "Corrupt RLE model evaluates finite fallback pose");
    }

    // 3. External texture model (*T.mdl) path helper & UV normalization
    expect(gsr::formats::make_external_texture_mdl_path("models/barney.mdl") == "models/barneyT.mdl",
           "make_external_texture_mdl_path inserts 'T' before .mdl extension");

    // Main .mdl with num_textures=0 and vertex UV (s=8, t=4)
    std::vector<gsr::u8> main_mdl(244, 0);
    write_le<gsr::u32>(main_mdl, 0, gsr::formats::kMdlMagicIdst);
    write_le<gsr::i32>(main_mdl, 4, gsr::formats::kMdlVersionGoldSrc);
    std::memcpy(main_mdl.data() + 8, "models/barney.mdl", 17);

    const gsr::i32 m_bone_ofs = static_cast<gsr::i32>(main_mdl.size());
    main_mdl.resize(main_mdl.size() + 112u, 0);
    write_le<gsr::i32>(main_mdl, static_cast<std::size_t>(m_bone_ofs) + 32, -1);

    const gsr::i32 m_vert_ofs = static_cast<gsr::i32>(main_mdl.size());
    const gsr::f32 mvs[3][3] = {{0.0f, 0.0f, 0.0f}, {8.0f, 0.0f, 0.0f}, {0.0f, 8.0f, 0.0f}};
    for (const auto& v : mvs) {
        append_le<gsr::f32>(main_mdl, v[0]);
        append_le<gsr::f32>(main_mdl, v[1]);
        append_le<gsr::f32>(main_mdl, v[2]);
    }
    const gsr::i32 m_norm_ofs = static_cast<gsr::i32>(main_mdl.size());
    for (int i = 0; i < 3; ++i) {
        append_le<gsr::f32>(main_mdl, 0.0f);
        append_le<gsr::f32>(main_mdl, 0.0f);
        append_le<gsr::f32>(main_mdl, 1.0f);
    }
    const gsr::i32 m_vinfo_ofs = static_cast<gsr::i32>(main_mdl.size());
    main_mdl.insert(main_mdl.end(), {0u, 0u, 0u});

    const gsr::i32 m_tri_ofs = static_cast<gsr::i32>(main_mdl.size());
    append_le<gsr::i16>(main_mdl, 3);
    const gsr::i16 st_coords[3][2] = {{8, 4}, {16, 0}, {0, 16}};
    for (gsr::u16 i = 0; i < 3; ++i) {
        append_le<gsr::u16>(main_mdl, i);
        append_le<gsr::u16>(main_mdl, i);
        append_le<gsr::i16>(main_mdl, st_coords[i][0]);
        append_le<gsr::i16>(main_mdl, st_coords[i][1]);
    }
    append_le<gsr::i16>(main_mdl, 0);

    const gsr::i32 m_mesh_ofs = static_cast<gsr::i32>(main_mdl.size());
    append_le<gsr::i32>(main_mdl, 1);
    append_le<gsr::i32>(main_mdl, m_tri_ofs);
    append_le<gsr::i32>(main_mdl, 0);
    append_le<gsr::i32>(main_mdl, 3);
    append_le<gsr::i32>(main_mdl, 0);

    const gsr::i32 m_model_ofs = static_cast<gsr::i32>(main_mdl.size());
    main_mdl.resize(main_mdl.size() + 112u, 0);
    write_le<gsr::i32>(main_mdl, static_cast<std::size_t>(m_model_ofs) + 72, 1);
    write_le<gsr::i32>(main_mdl, static_cast<std::size_t>(m_model_ofs) + 76, m_mesh_ofs);
    write_le<gsr::i32>(main_mdl, static_cast<std::size_t>(m_model_ofs) + 80, 3);
    write_le<gsr::i32>(main_mdl, static_cast<std::size_t>(m_model_ofs) + 84, m_vinfo_ofs);
    write_le<gsr::i32>(main_mdl, static_cast<std::size_t>(m_model_ofs) + 88, m_vert_ofs);
    write_le<gsr::i32>(main_mdl, static_cast<std::size_t>(m_model_ofs) + 92, 3);
    write_le<gsr::i32>(main_mdl, static_cast<std::size_t>(m_model_ofs) + 96, m_vinfo_ofs);
    write_le<gsr::i32>(main_mdl, static_cast<std::size_t>(m_model_ofs) + 100, m_norm_ofs);

    const gsr::i32 m_bp_ofs = static_cast<gsr::i32>(main_mdl.size());
    main_mdl.resize(main_mdl.size() + 76u, 0);
    write_le<gsr::i32>(main_mdl, static_cast<std::size_t>(m_bp_ofs) + 64, 1);
    write_le<gsr::i32>(main_mdl, static_cast<std::size_t>(m_bp_ofs) + 72, m_model_ofs);

    write_le<gsr::i32>(main_mdl, 140, 1);
    write_le<gsr::i32>(main_mdl, 144, m_bone_ofs);
    write_le<gsr::i32>(main_mdl, 180, 0); // num_textures = 0 (external *T.mdl!)
    write_le<gsr::i32>(main_mdl, 204, 1);
    write_le<gsr::i32>(main_mdl, 208, m_bp_ofs);

    // Synthetic *T.mdl containing 16x16 paletted texture
    std::vector<gsr::u8> tex_mdl(244, 0);
    write_le<gsr::u32>(tex_mdl, 0, gsr::formats::kMdlMagicIdst);
    write_le<gsr::i32>(tex_mdl, 4, gsr::formats::kMdlVersionGoldSrc);
    std::memcpy(tex_mdl.data() + 8, "models/barneyT.mdl", 18);

    const gsr::i32 t_desc_ofs = static_cast<gsr::i32>(tex_mdl.size());
    tex_mdl.resize(tex_mdl.size() + 80u, 0);
    const gsr::i32 t_skin_ofs = static_cast<gsr::i32>(tex_mdl.size());
    append_le<gsr::u16>(tex_mdl, 0u);
    const gsr::i32 t_px_ofs = static_cast<gsr::i32>(tex_mdl.size());
    tex_mdl.insert(tex_mdl.end(), 16u * 16u, 7u);
    for (int i = 0; i < 256; ++i) {
        tex_mdl.push_back(i == 7 ? 42u : 0u);
        tex_mdl.push_back(i == 7 ? 180u : 0u);
        tex_mdl.push_back(i == 7 ? 220u : 0u);
    }

    std::memcpy(tex_mdl.data() + static_cast<std::size_t>(t_desc_ofs), "ext_skin.bmp", 12);
    write_le<gsr::i32>(tex_mdl, static_cast<std::size_t>(t_desc_ofs) + 64, 0);
    write_le<gsr::i32>(tex_mdl, static_cast<std::size_t>(t_desc_ofs) + 68, 16);
    write_le<gsr::i32>(tex_mdl, static_cast<std::size_t>(t_desc_ofs) + 72, 16);
    write_le<gsr::i32>(tex_mdl, static_cast<std::size_t>(t_desc_ofs) + 76, t_px_ofs);

    write_le<gsr::i32>(tex_mdl, 180, 1);
    write_le<gsr::i32>(tex_mdl, 184, t_desc_ofs);
    write_le<gsr::i32>(tex_mdl, 192, 1);
    write_le<gsr::i32>(tex_mdl, 200, t_skin_ofs);

    auto ext_res = gsr::formats::parse_mdl10(main_mdl, tex_mdl);
    expect(ext_res.ok(), "MDL v10 parses cleanly with external *T.mdl textures");
    if (ext_res) {
        const auto& em = ext_res.value();
        expect(em.uses_external_textures, "External *T.mdl sets uses_external_textures == true");
        expect(em.textures.size() == 1u && em.textures[0].width == 16u && em.textures[0].height == 16u,
               "External 16x16 texture loaded from *T.mdl");
        expect(em.textures[0].rgba8[0] == 42u && em.textures[0].rgba8[1] == 180u && em.textures[0].rgba8[2] == 220u,
               "External texture palette RGB decoded accurately");
        expect(!em.vertices.empty() &&
                   std::fabs(em.vertices[0].uv[0] - 0.5f) < 1e-4f &&
                   std::fabs(em.vertices[0].uv[1] - 0.25f) < 1e-4f,
               "External texture UVs divided by 16.0f (not 4.0f default)");
    }
}

void test_bsp30_pvs_decompression_and_culling() {
    const auto bsp_bytes = make_two_room_pvs_bsp30();
    auto world_res = gsr::formats::build_bsp30_world(bsp_bytes);
    expect(world_res.ok(), "2-room PVS BSP v30 parses cleanly");
    if (!world_res) {
        return;
    }

    const auto& pvs = world_res.value().pvs;
    expect(gsr::formats::has_valid_pvs(pvs), "2-room BSP reports has_valid_pvs == true");
    expect(gsr::formats::find_bsp_leaf(pvs, {-100.0f, 32.0f, 0.0f}) == 1, "find_bsp_leaf finds Room A (Leaf 1)");
    expect(gsr::formats::find_bsp_leaf(pvs, {100.0f, 32.0f, 0.0f}) == 2, "find_bsp_leaf finds Room B (Leaf 2)");
    expect(gsr::formats::find_bsp_leaf(pvs, {-600.0f, 32.0f, 0.0f}) == 0, "find_bsp_leaf finds solid outside (Leaf 0)");

    std::vector<gsr::u8> bitset;
    gsr::formats::decompress_pvs_row(pvs, 1, bitset);
    expect(gsr::formats::is_leaf_visible(bitset, 1) && !gsr::formats::is_leaf_visible(bitset, 2),
           "Leaf 1 PVS sees Leaf 1 and culls Leaf 2");

    gsr::formats::decompress_pvs_row(pvs, 2, bitset);
    expect(!gsr::formats::is_leaf_visible(bitset, 1) && gsr::formats::is_leaf_visible(bitset, 2),
           "Leaf 2 PVS sees Leaf 2 and culls Leaf 1");

    // Verify leading zero-run RLE decompression (0x00, 0x01, 0x02 -> Leaf 10 only)
    gsr::formats::decompress_pvs_row(pvs, 10, bitset);
    expect(!gsr::formats::is_leaf_visible(bitset, 1) &&
               !gsr::formats::is_leaf_visible(bitset, 2) &&
               !gsr::formats::is_leaf_visible(bitset, 9) &&
               gsr::formats::is_leaf_visible(bitset, 10),
           "RLE zero-run PVS decompression skips leading zero byte and sets Leaf 10");

    // Leaf 0 solid fallback marks all leaves visible
    gsr::formats::decompress_pvs_row(pvs, 0, bitset);
    expect(gsr::formats::is_leaf_visible(bitset, 1) &&
               gsr::formats::is_leaf_visible(bitset, 2) &&
               gsr::formats::is_leaf_visible(bitset, 10),
           "Leaf 0 solid PVS fallback returns all leaves visible");

    // Engine PVS culling verification on NullDevice
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.load_default_testchamber = false;
    expect(engine.initialize(cfg).ok(), "Engine initializes for PVS culling test");

    auto load_res = engine.load_bsp_memory(bsp_bytes, {}, "two_room_pvs.bsp");
    expect(load_res.ok() && load_res.value().has_pvs && load_res.value().batch_count == 2u,
           "Engine loads 2-room PVS world with 2 total batches");

    gsr::rhi::FrameInput frame{};
    frame.use_free_camera = true;

    // Room A (Leaf 1): only Room A face (texture 0, 6 indices) visible
    frame.camera_position = {-100.0f, 32.0f, 0.0f};
    expect(engine.render_frame(frame), "Engine renders Room A frame");
    expect(engine.is_pvs_culling_active(), "PVS culling is active inside Room A");
    expect(engine.loaded_world_info().pvs_leaf == 1, "Engine tracks camera in Leaf 1");
    expect(engine.visible_batches().size() == 1u &&
               engine.visible_batches()[0].texture_index == 0u &&
               engine.visible_batches()[0].index_count == 6u,
           "Room A PVS emits only Room A batch (6 indices < 12 total)");

    // Room B (Leaf 2): only Room B face (texture 1, 6 indices) visible
    frame.camera_position = {100.0f, 32.0f, 0.0f};
    expect(engine.render_frame(frame), "Engine renders Room B frame");
    expect(engine.is_pvs_culling_active(), "PVS culling is active inside Room B");
    expect(engine.loaded_world_info().pvs_leaf == 2, "Engine tracks camera in Leaf 2");
    expect(engine.visible_batches().size() == 1u &&
               engine.visible_batches()[0].texture_index == 1u &&
               engine.visible_batches()[0].index_count == 6u,
           "Room B PVS emits only Room B batch");

    // r_novis 1 disables PVS culling
    engine.execute_command("r_novis 1");
    expect(engine.render_frame(frame), "Engine renders frame with r_novis 1");
    expect(!engine.is_pvs_culling_active(), "r_novis 1 disables PVS culling");
    expect(engine.loaded_world_info().visible_batch_count == engine.loaded_world_info().batch_count,
           "r_novis 1 reports all batches visible");

    engine.shutdown();
}

void test_skybox_tga_and_world_entities() {
    // 1. RLE-compressed 32-bit TGA with horizontal-flip descriptor bit (0x10) + top-origin (0x20)
    std::vector<gsr::u8> rle_tga(18, 0);
    rle_tga[2] = 10u; // RLE TrueColor
    write_le<gsr::u16>(rle_tga, 12, 4u);
    write_le<gsr::u16>(rle_tga, 14, 2u);
    rle_tga[16] = 32u;   // 32 bpp BGRA
    rle_tga[17] = 0x38u; // top-origin (0x20) | horizontal-flip (0x10) | 8 alpha bits
    // Row 0 (stored right-to-left): run of 2 BGRA(10,20,30,128), then 2 raw pixels BGRA(40,50,60,200), BGRA(70,80,90,255)
    rle_tga.insert(rle_tga.end(), {0x81u, 10u, 20u, 30u, 128u});
    rle_tga.insert(rle_tga.end(), {0x01u, 40u, 50u, 60u, 200u, 70u, 80u, 90u, 255u});
    // Row 1: run of 4 BGRA(5,15,25,64)
    rle_tga.insert(rle_tga.end(), {0x83u, 5u, 15u, 25u, 64u});

    auto rle_res = gsr::formats::decode_tga(rle_tga);
    expect(rle_res.ok(), "TGA decoder succeeds on RLE 32-bit horizontally flipped image");
    if (rle_res) {
        const auto& img = rle_res.value();
        expect(img.width == 4u && img.height == 2u, "RLE TGA dimensions are 4x2");
        // After horizontal flip: x=0 gets (90,80,70,255), x=1 gets (60,50,40,200), x=2..3 get (30,20,10,128)
        expect(img.rgba8[0] == 90u && img.rgba8[1] == 80u && img.rgba8[2] == 70u && img.rgba8[3] == 255u,
               "RLE TGA horizontal-flip pixel (0,0) matches");
        expect(img.rgba8[4] == 60u && img.rgba8[5] == 50u && img.rgba8[6] == 40u && img.rgba8[7] == 200u,
               "RLE TGA horizontal-flip pixel (1,0) matches");
        expect(img.rgba8[8] == 30u && img.rgba8[9] == 20u && img.rgba8[10] == 10u && img.rgba8[11] == 128u,
               "RLE TGA horizontal-flip pixel (2,0) matches");
        expect(img.rgba8[12] == 30u && img.rgba8[13] == 20u && img.rgba8[14] == 10u && img.rgba8[15] == 128u,
               "RLE TGA horizontal-flip pixel (3,0) matches");
        expect(img.rgba8[16] == 25u && img.rgba8[17] == 15u && img.rgba8[18] == 5u && img.rgba8[19] == 64u,
               "RLE TGA row 1 pixel (0,1) matches");
    }

    // 2. 6-sided TGA skybox loaded from VFS + Engine::load_bundled_testchamber()
    gsr::core::Vfs sky_vfs;
    for (std::size_t i = 0; i < gsr::formats::kSkyboxFaceSuffixes.size(); ++i) {
        const std::string path = "gfx/env/desert" + std::string(gsr::formats::kSkyboxFaceSuffixes[i]) + ".tga";
        const gsr::u8 r = static_cast<gsr::u8>(40u + i * 30u);
        sky_vfs.mount_memory_file(path, make_uncompressed_tga_rgba(4u, 4u, r, 100u, 180u));
    }
    auto sky_res = gsr::formats::load_skybox_from_vfs(sky_vfs, "desert");
    expect(sky_res.ok(), "load_skybox_from_vfs loads all 6 desert TGA faces");
    if (sky_res) {
        for (std::size_t i = 0; i < 6u; ++i) {
            const gsr::u8 expected_r = static_cast<gsr::u8>(40u + i * 30u);
            expect(sky_res.value().faces[i].width == 4u &&
                       sky_res.value().faces[i].height == 4u &&
                       sky_res.value().faces[i].rgba8[0] == expected_r,
                   "Skybox face TGA dimensions and color match");
        }
    }
    expect(!gsr::formats::load_skybox_from_vfs(sky_vfs, "nonexistent_sky").ok(),
           "load_skybox_from_vfs fails cleanly when skybox faces are missing");

    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.load_default_testchamber = false;
    expect(engine.initialize(cfg).ok(), "Engine initializes for skybox and entity test");

    for (std::size_t i = 0; i < gsr::formats::kSkyboxFaceSuffixes.size(); ++i) {
        const std::string path = "gfx/env/desert" + std::string(gsr::formats::kSkyboxFaceSuffixes[i]) + ".tga";
        engine.vfs().mount_memory_file(path, make_uncompressed_tga_rgba(4u, 4u, 220u, 180u, 120u));
    }
    auto tc_res = engine.load_bundled_testchamber();
    expect(tc_res.ok() && engine.loaded_world_info().has_tga_skybox,
           "Engine::load_bundled_testchamber activates 6-sided TGA skybox when desert faces are mounted");

    // 3. worldspawn skyname + env_glow + env_sprite + animated MDL entity loading & rendering on NullDevice
    for (std::size_t i = 0; i < gsr::formats::kSkyboxFaceSuffixes.size(); ++i) {
        const std::string path = "gfx/env/nebula" + std::string(gsr::formats::kSkyboxFaceSuffixes[i]) + ".tga";
        engine.vfs().mount_memory_file(path, make_uncompressed_tga_rgba(4u, 4u, 30u, 20u, 90u));
    }

    std::vector<gsr::u8> spr_pal(256u * 3u, 128u);
    spr_pal[1u * 3u + 0u] = 255u; spr_pal[1u * 3u + 1u] = 200u; spr_pal[1u * 3u + 2u] = 80u;
    engine.vfs().mount_memory_file(
        "sprites/test_glow.spr",
        make_spr2_single(
            gsr::formats::SprOrientation::VpParallel,
            gsr::formats::SprTexFormat::Additive,
            -2, 2, 4, 4,
            std::vector<gsr::u8>(16u, 1u),
            spr_pal
        )
    );
    engine.vfs().mount_memory_file(
        "sprites/test_anim.spr",
        make_spr2_group(
            gsr::formats::SprOrientation::VpParallelUpright,
            gsr::formats::SprTexFormat::AlphaTest,
            {0.1f, 0.1f},
            {std::vector<gsr::u8>(4u, 1u), std::vector<gsr::u8>(4u, 255u)},
            2, 2,
            spr_pal
        )
    );
    engine.vfs().mount_memory_file("models/test_anim.mdl", make_animated_mdl10(false));

    const auto ent_bsp = make_world_entities_bsp30();
    auto parsed_world = gsr::formats::build_bsp30_world(ent_bsp);
    expect(parsed_world.ok(), "Entity world BSP parses cleanly");
    if (parsed_world) {
        expect(parsed_world.value().skyname == "nebula", "worldspawn skyname parsed as 'nebula'");
        expect(parsed_world.value().sprite_entities.size() == 2u, "Parsed env_glow and env_sprite entities");
        expect(parsed_world.value().studio_props.size() == 1u, "Parsed animated MDL studio prop entity");
    }

    auto ent_load = engine.load_bsp_memory(ent_bsp, {}, "entity_world.bsp");
    expect(ent_load.ok(), "Engine loads world with skybox, sprites, and animated MDL");
    if (ent_load) {
        const auto& info = engine.loaded_world_info();
        expect(info.skyname == "nebula" && info.has_tga_skybox, "Engine loads custom worldspawn 'nebula' TGA skybox");
        expect(info.sprite_count == 2u, "Engine instantiates both env_glow and env_sprite billboards");
        expect(info.studio_prop_count == 1u, "Engine instantiates animated MDL studio prop");
    }

    gsr::rhi::FrameInput frame{};
    frame.use_free_camera = true;
    frame.camera_position = {0.0f, 48.0f, 0.0f};
    frame.time_seconds = 0.0f;
    expect(engine.render_frame(frame), "NullDevice renders world + skybox + animated MDL + sprites at t=0");
    frame.time_seconds = 0.075f;
    expect(engine.render_frame(frame), "NullDevice renders animated MDL + sprites cleanly at t=0.075");

    engine.shutdown();
}

void test_crouch_hull3_backoff() {
    const auto bsp_bytes = make_crouch_vent_bsp30();
    gsr::physics::BspCollisionWorld col;
    auto col_res = col.load_from_bsp30(bsp_bytes);
    expect(col_res.ok() && col_res.value(), "Low-vent ClipNode BSP loads into BspCollisionWorld");

    // Inside the low vent (z=30): Hull 1 (standing) is SOLID, Hull 3 (crouching) is EMPTY!
    const gsr::Vec3 vent_start{0.0f, 0.0f, 30.0f};
    expect(col.point_contents(vent_start, 1u) == gsr::physics::kContentsSolid,
           "Standing Hull 1 is solid everywhere inside the low vent");
    expect(col.point_contents(vent_start, 3u) == gsr::physics::kContentsEmpty,
           "Crouching Hull 3 is open inside the low vent");

    // Trace horizontally into the x=100 vent wall with Hull 3 (must NOT falsely back off via Hull 1!)
    const auto wall_tr = col.trace_hull(vent_start, {200.0f, 0.0f, 30.0f}, 3u);
    expect(!wall_tr.all_solid && !wall_tr.start_solid && wall_tr.in_open,
           "Hull 3 horizontal trace into vent wall succeeds without false all-solid");
    expect(std::fabs(wall_tr.fraction - 0.5f) < 0.02f,
           "Hull 3 wall trace fraction matches exact wall impact (~0.5)");
    expect(wall_tr.plane_normal.x < -0.9f && std::fabs(wall_tr.end_pos.x - 100.0f) < 0.5f,
           "Hull 3 wall trace stops cleanly at x=100 without false Hull 1 backoff");
    expect(col.point_contents(wall_tr.end_pos, 3u) == gsr::physics::kContentsEmpty,
           "Hull 3 wall trace end_pos remains in open space");

    // Trace downward to the z=18 vent floor with Hull 3
    const auto floor_tr = col.trace_hull(vent_start, {0.0f, 0.0f, 0.0f}, 3u);
    expect(!floor_tr.all_solid && !floor_tr.start_solid && floor_tr.in_open,
           "Hull 3 downward trace to vent floor succeeds cleanly");
    expect(floor_tr.plane_normal.z > 0.9f && std::fabs(floor_tr.end_pos.z - 18.0f) < 0.5f,
           "Hull 3 downward trace lands accurately at floor z=18");

    // Confirm Hull 1 trace in the same vent reports all_solid
    const auto stand_tr = col.trace_hull(vent_start, {200.0f, 0.0f, 30.0f}, 1u);
    expect(stand_tr.all_solid, "Standing Hull 1 trace inside low vent reports all_solid");

    // Verify PlayerMove crouches onto the vent floor and cannot uncrouch into solid Hull 1 headroom
    gsr::physics::PlayerMove pm;
    pm.spawn_at_yup(gsr::physics::BspCollisionWorld::goldsrc_to_yup({0.0f, 0.0f, 30.0f + 28.0f}), 0.0f);
    pm.set_noclip(false);
    gsr::physics::MoveCommand crouch_cmd{};
    crouch_cmd.crouch = true;
    for (int i = 0; i < 30; ++i) {
        pm.step(col, crouch_cmd, 1.0f / 60.0f);
    }
    expect(pm.is_crouching() && pm.is_on_ground(), "Player lands on vent floor while crouching in Hull 3");
    crouch_cmd.crouch = false;
    pm.step(col, crouch_cmd, 1.0f / 60.0f);
    expect(pm.is_crouching(), "Player stays crouched when Hull 1 headroom is solid");
}

void test_v040_hardening_regressions() {
    // 1. VFS rejects Windows drive-letter / colon segments anywhere in virtual path
    gsr::core::Vfs vfs;
    vfs.mount_memory_file("maps/C:secret.txt", {'x'});
    vfs.mount_memory_file("a/../D:/win.ini", {'x'});
    expect(vfs.memory_file_count() == 0u, "VFS rejects colon/drive-letter segments in virtual paths");
    expect(!vfs.exists("maps/C:secret.txt"), "VFS exists() rejects drive-letter segment");

    // 2. Console tokenizer isolates unclosed quotes per line and preserves HL1 `bind "\" "+use"`
    const auto hl1_toks = gsr::core::Console::tokenize_script(
        "bind \"\\\" \"+use\"\n"
        "echo \"unterminated quote\n"
        "sv_gravity 400\n"
    );
    expect(hl1_toks.size() == 3u, "Console tokenizer isolates unclosed quotes and parses HL1 backslash bind");
    if (hl1_toks.size() == 3u) {
        expect(hl1_toks[0].size() == 3u && hl1_toks[0][0] == "bind" && hl1_toks[0][1] == "\\" && hl1_toks[0][2] == "+use",
               "Console tokenizer parses HL1 bind \"\\\" \"+use\" accurately");
        expect(hl1_toks[2].size() == 2u && hl1_toks[2][0] == "sv_gravity" && hl1_toks[2][1] == "400",
               "Command after unclosed quote still parses cleanly");
    }

    // 3. BSP PVS NaN coordinate safety and vis_leafs OOM clamp
    gsr::formats::BspPvsData bad_pvs{};
    bad_pvs.planes.push_back({{1.0f, 0.0f, 0.0f}, 0.0f, 0});
    bad_pvs.nodes.push_back({0u, {-2, -3}, {}, {}, 0u, 0u});
    bad_pvs.leaves.resize(3u);
    bad_pvs.leaves[1].vis_offset = 0;
    bad_pvs.leaves[2].vis_offset = 0;
    bad_pvs.visibility = {0x01u};
    bad_pvs.vis_leafs = std::numeric_limits<gsr::i32>::max();
    const gsr::f32 nan_v = std::numeric_limits<gsr::f32>::quiet_NaN();
    expect(gsr::formats::find_bsp_leaf(bad_pvs, {nan_v, 0.0f, 0.0f}) == 0,
           "find_bsp_leaf returns solid fallback leaf 0 on NaN coordinates");
    std::vector<gsr::u8> bits;
    gsr::formats::decompress_pvs_row(bad_pvs, 1, bits);
    expect(bits.size() == 1u, "decompress_pvs_row clamps untrusted vis_leafs against actual leaf count");

    // 4. PlayerMove NaN dt guard and mid-air uncrouch no-climb check
    const auto tc_bytes = gsr::formats::generate_testchamber_bsp30();
    gsr::physics::BspCollisionWorld tc_col;
    expect(tc_col.load_from_bsp30(tc_bytes).ok(), "Testchamber collision loads for hardening test");
    gsr::physics::PlayerMove pm;
    pm.spawn_at_yup({0.0f, 160.0f, 0.0f}, 0.0f);
    pm.set_noclip(false);
    gsr::physics::MoveCommand cmd{};
    pm.step(tc_col, cmd, nan_v);
    expect(std::isfinite(pm.origin_goldsrc().z), "PlayerMove ignores NaN dt without poisoning state");

    // Crouch then uncrouch while airborne must NOT teleport +18u upward
    cmd.crouch = true;
    pm.step(tc_col, cmd, 1.0f / 60.0f);
    const gsr::f32 z_crouched_air = pm.origin_goldsrc().z;
    cmd.crouch = false;
    pm.step(tc_col, cmd, 1.0f / 60.0f);
    expect(pm.origin_goldsrc().z <= z_crouched_air + 1.0f,
           "Mid-air uncrouch does not teleport upward by +18u");

    // 5. Failed BSP load preserves active collision world
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.load_default_testchamber = true;
    expect(engine.initialize(cfg).ok() && engine.collision().valid(), "Engine boots with valid testchamber collision");
    const std::vector<gsr::u8> corrupt_bsp(32u, 0xFFu);
    auto bad_load = engine.load_bsp_memory(corrupt_bsp, {}, "corrupt.bsp");
    expect(!bad_load.ok(), "Corrupt BSP load returns error");
    expect(engine.collision().valid(), "Failed BSP load preserves existing active collision world");
    engine.shutdown();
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
    test_cvar_and_console();
    test_vfs_memory_and_security();
    test_spr2_parser();
    test_mdl10_animation_and_external_textures();
    test_bsp30_pvs_decompression_and_culling();
    test_skybox_tga_and_world_entities();
    test_crouch_hull3_backoff();
    test_v040_hardening_regressions();

    if (g_failures == 0) {
        std::cout << "[PASS] All goldsrc-reborn v0.4.0 tests passed!\n";
        return 0;
    }
    std::cerr << "[FAIL] " << g_failures << " test assertion(s) failed.\n";
    return 1;
}
