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
void write_le(std::vector<gsr::u8>& buf, std::size_t offset, T value) {
    std::memcpy(buf.data() + offset, &value, sizeof(T));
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

void test_bsp30_parser() {
    // Minimal synthetic GoldSrc BSP v30 header + 2 vertices + entity string.
    const std::string ent_text = "{\"classname\" \"worldspawn\"}";
    const std::size_t header_size = sizeof(gsr::i32) + gsr::formats::kBspLumpCount * sizeof(gsr::i32) * 2;
    const std::size_t vert_offset = header_size;
    const std::size_t vert_size = sizeof(gsr::formats::BspVertex) * 2;
    const std::size_t ent_offset = vert_offset + vert_size;

    std::vector<gsr::u8> bytes(ent_offset + ent_text.size(), 0);
    write_le<gsr::i32>(bytes, 0, gsr::formats::kBspVersionGoldSrc);

    // Entities lump (index 0)
    write_le<gsr::i32>(bytes, 4 + 0 * 8, static_cast<gsr::i32>(ent_offset));
    write_le<gsr::i32>(bytes, 4 + 0 * 8 + 4, static_cast<gsr::i32>(ent_text.size()));

    // Vertices lump (index 3)
    write_le<gsr::i32>(bytes, 4 + 3 * 8, static_cast<gsr::i32>(vert_offset));
    write_le<gsr::i32>(bytes, 4 + 3 * 8 + 4, static_cast<gsr::i32>(vert_size));

    std::memcpy(bytes.data() + ent_offset, ent_text.data(), ent_text.size());

    auto summary = gsr::formats::inspect_bsp30(bytes);
    expect(summary.ok(), "BSP30 parser succeeds on valid header");
    if (summary) {
        expect(summary.value().version == 30, "BSP30 version is 30");
        expect(summary.value().vertex_count == 2, "BSP30 vertex count is 2");
        expect(summary.value().entity_text_preview.find("worldspawn") != std::string::npos, "BSP30 reads entity preview");
    }
}

void test_wad3_parser() {
    std::vector<gsr::u8> bytes(12 + 32, 0);
    std::memcpy(bytes.data(), "WAD3", 4);
    write_le<gsr::i32>(bytes, 4, 1);  // 1 entry
    write_le<gsr::i32>(bytes, 8, 12); // dir offset = 12
    bytes[12 + 12] = 0x43;            // miptex type
    std::memcpy(bytes.data() + 12 + 16, "CRATE01", 7);

    auto wad = gsr::formats::parse_wad3_directory(bytes);
    expect(wad.ok(), "WAD3 parser succeeds on synthetic archive");
    if (wad) {
        expect(wad.value().entries.size() == 1, "WAD3 entry count is 1");
        expect(wad.value().entries[0].name == "CRATE01", "WAD3 entry name matches");
    }
}

void test_math() {
    const auto proj = gsr::math::perspective_vk(60.0f * gsr::math::kPi / 180.0f, 16.0f / 9.0f, 0.1f, 64.0f);
    expect(proj.at(1, 1) < 0.0f, "Vulkan perspective flips Y axis");
    expect(proj.at(2, 3) < 0.0f, "Right-handed perspective sets w = -z");

    const auto view = gsr::math::look_at({0.0f, 0.0f, 4.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    expect(std::fabs(view.at(3, 2) + 4.0f) < 1e-4f, "look_at translates camera along -Z");
}

void test_engine_null_rhi() {
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    auto init_res = engine.initialize(cfg);
    expect(init_res.ok(), "Engine initializes with Null RHI");
    engine.tick_once();
    engine.shutdown();
    expect(!engine.is_running(), "Engine shuts down cleanly");
}

} // namespace

int main() {
    gsr::core::set_min_log_level(gsr::core::LogLevel::Warn);
    test_job_system();
    test_vfs_priority();
    test_bsp30_parser();
    test_wad3_parser();
    test_math();
    test_engine_null_rhi();

    if (g_failures == 0) {
        std::cout << "[PASS] All goldsrc-reborn core tests passed.\n";
        return 0;
    }
    std::cerr << "[FAIL] " << g_failures << " test assertion(s) failed.\n";
    return 1;
}
