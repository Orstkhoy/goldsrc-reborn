#include "gsr/core/job_system.hpp"
#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/core/vfs.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/wad3.hpp"
#include "gsr/runtime/engine.hpp"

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

    data.resize(mip3_ofs + mip3_sz, 1u); // All pixels use palette index 1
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

    // Directory entry (32 bytes)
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

void test_bsp30_full_world_builder() {
    // Construct a complete synthetic GoldSrc BSP v30 with:
    // - Entities (info_player_start at 10 20 30)
    // - 1 plane (normal 0,0,1)
    // - 1 embedded 16x16 miptex
    // - 4 vertices forming a 64x64 floor quad
    // - 4 edges, 4 surfedges, 1 texinfo, 1 face with a 5x5 RGB lightmap
    constexpr std::size_t kHeaderSize = 4 + gsr::formats::kBspLumpCount * 8;
    std::vector<gsr::u8> bsp(kHeaderSize, 0);
    write_le<gsr::i32>(bsp, 0, gsr::formats::kBspVersionGoldSrc);

    auto set_lump = [&](gsr::formats::BspLumpType type, const std::vector<gsr::u8>& data) {
        const gsr::i32 ofs = static_cast<gsr::i32>(bsp.size());
        const gsr::i32 len = static_cast<gsr::i32>(data.size());
        const std::size_t idx = static_cast<std::size_t>(type);
        write_le<gsr::i32>(bsp, 4 + idx * 8, ofs);
        write_le<gsr::i32>(bsp, 4 + idx * 8 + 4, len);
        bsp.insert(bsp.end(), data.begin(), data.end());
    };

    // 0: Entities
    const std::string ent_str = "{\"classname\" \"worldspawn\"}\n{\"classname\" \"info_player_start\" \"origin\" \"10 20 30\"}\n";
    set_lump(gsr::formats::BspLumpType::Entities, std::vector<gsr::u8>(ent_str.begin(), ent_str.end()));

    // 1: Planes
    std::vector<gsr::u8> planes;
    append_le<gsr::f32>(planes, 0.0f);
    append_le<gsr::f32>(planes, 0.0f);
    append_le<gsr::f32>(planes, 1.0f);
    append_le<gsr::f32>(planes, 0.0f);
    append_le<gsr::i32>(planes, 2);
    set_lump(gsr::formats::BspLumpType::Planes, planes);

    // 2: Textures (1 embedded miptex)
    const auto mt = make_synthetic_miptex("FLOOR01", 16, 16, 180, 140, 100);
    std::vector<gsr::u8> tex_lump;
    append_le<gsr::i32>(tex_lump, 1);
    append_le<gsr::i32>(tex_lump, 8);
    tex_lump.insert(tex_lump.end(), mt.begin(), mt.end());
    set_lump(gsr::formats::BspLumpType::Textures, tex_lump);

    // 3: Vertices (64x64 quad at z = 0)
    std::vector<gsr::u8> verts;
    const gsr::f32 quad[4][3] = {{0, 0, 0}, {64, 0, 0}, {64, 64, 0}, {0, 64, 0}};
    for (const auto& v : quad) {
        append_le<gsr::f32>(verts, v[0]);
        append_le<gsr::f32>(verts, v[1]);
        append_le<gsr::f32>(verts, v[2]);
    }
    set_lump(gsr::formats::BspLumpType::Vertices, verts);

    // 6: TexInfo (40 bytes)
    std::vector<gsr::u8> texinfo;
    // s_vec = (1,0,0,0), t_vec = (0,1,0,0), miptex = 0, flags = 0
    append_le<gsr::f32>(texinfo, 1.0f); append_le<gsr::f32>(texinfo, 0.0f); append_le<gsr::f32>(texinfo, 0.0f); append_le<gsr::f32>(texinfo, 0.0f);
    append_le<gsr::f32>(texinfo, 0.0f); append_le<gsr::f32>(texinfo, 1.0f); append_le<gsr::f32>(texinfo, 0.0f); append_le<gsr::f32>(texinfo, 0.0f);
    append_le<gsr::i32>(texinfo, 0);
    append_le<gsr::i32>(texinfo, 0);
    set_lump(gsr::formats::BspLumpType::TexInfo, texinfo);

    // 12: Edges (dummy edge 0 + 4 quad edges)
    std::vector<gsr::u8> edges;
    append_le<gsr::u16>(edges, 0); append_le<gsr::u16>(edges, 0);
    append_le<gsr::u16>(edges, 0); append_le<gsr::u16>(edges, 1);
    append_le<gsr::u16>(edges, 1); append_le<gsr::u16>(edges, 2);
    append_le<gsr::u16>(edges, 2); append_le<gsr::u16>(edges, 3);
    append_le<gsr::u16>(edges, 3); append_le<gsr::u16>(edges, 0);
    set_lump(gsr::formats::BspLumpType::Edges, edges);

    // 13: SurfEdges
    std::vector<gsr::u8> surfedges;
    for (gsr::i32 e = 1; e <= 4; ++e) append_le<gsr::i32>(surfedges, e);
    set_lump(gsr::formats::BspLumpType::SurfEdges, surfedges);

    // 8: Lighting (5x5 RGB luxels = 75 bytes, warm glow 200, 150, 100)
    std::vector<gsr::u8> light(5 * 5 * 3, 0);
    for (std::size_t i = 0; i < 25; ++i) {
        light[i * 3 + 0] = 200;
        light[i * 3 + 1] = 150;
        light[i * 3 + 2] = 100;
    }
    set_lump(gsr::formats::BspLumpType::Lighting, light);

    // 7: Faces (20 bytes)
    std::vector<gsr::u8> faces;
    append_le<gsr::u16>(faces, 0);  // planenum
    append_le<gsr::i16>(faces, 0);  // side
    append_le<gsr::i32>(faces, 0);  // firstedge
    append_le<gsr::i16>(faces, 4);  // numedges
    append_le<gsr::i16>(faces, 0);  // texinfo
    faces.push_back(0); faces.push_back(255); faces.push_back(255); faces.push_back(255);
    append_le<gsr::i32>(faces, 0);  // lightofs
    set_lump(gsr::formats::BspLumpType::Faces, faces);

    auto world_res = gsr::formats::build_bsp30_world(bsp);
    expect(world_res.ok(), "build_bsp30_world succeeds on synthetic BSP v30");
    if (world_res) {
        const auto& w = world_res.value();
        expect(w.vertices.size() == 4, "BSP world emitted 4 quad vertices");
        expect(w.indices.size() == 6, "BSP world triangulated quad into 2 triangles (6 indices)");
        expect(w.batches.size() == 1, "BSP world emitted 1 texture batch");
        expect(w.textures.size() == 1 && w.textures[0].rgba8[0] == 180, "BSP world decoded embedded miptex");
        expect(std::fabs(w.spawn_position.x - 10.0f) < 1e-3f, "BSP spawn X parsed from info_player_start");
        expect(std::fabs(w.spawn_position.y - 66.0f) < 1e-3f, "BSP spawn Y converted from Z+36");
        expect(std::fabs(w.spawn_position.z + 20.0f) < 1e-3f, "BSP spawn Z converted from -Y");
    }

    // Verify full Engine::load_bsp_memory path on Null RHI
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    expect(engine.initialize(cfg).ok(), "Engine initializes for BSP upload test");
    auto load_res = engine.load_bsp_memory(bsp);
    expect(load_res.ok(), "Engine::load_bsp_memory uploads synthetic BSP cleanly");
    expect(engine.has_loaded_world(), "Engine reports has_loaded_world() == true");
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
    test_bsp30_full_world_builder();
    test_math();

    if (g_failures == 0) {
        std::cout << "[PASS] All goldsrc-reborn v0.2.0 core & BSP/WAD tests passed.\n";
        return 0;
    }
    std::cerr << "[FAIL] " << g_failures << " test assertion(s) failed.\n";
    return 1;
}
