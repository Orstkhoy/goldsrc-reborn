#pragma once

#include "gsr/core/job_system.hpp"
#include "gsr/core/types.hpp"
#include "gsr/core/vfs.hpp"
#include "gsr/rhi/rhi_device.hpp"

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace gsr::runtime {

struct EngineConfig {
    std::string app_name = "GoldSrc Reborn";
    std::string game_dir = "valve";
    std::filesystem::path base_path = ".";
    std::filesystem::path initial_map_path;
    rhi::BackendType graphics_backend = rhi::BackendType::Auto;
    bool enable_gpu_validation = true;
    rhi::NativeSurfaceDesc surface{};
};

struct LoadedWorldInfo {
    Vec3 spawn_position{0.0f, 64.0f, 0.0f};
    f32 spawn_yaw_radians = 0.0f;
    u32 vertex_count = 0;
    u32 triangle_count = 0;
    u32 texture_count = 0;
    u32 batch_count = 0;
};

class Engine {
public:
    Engine();
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    [[nodiscard]] Result<bool> initialize(const EngineConfig& config);
    [[nodiscard]] Result<LoadedWorldInfo> load_bsp_file(const std::filesystem::path& bsp_path);
    [[nodiscard]] Result<LoadedWorldInfo> load_bsp_memory(
        std::span<const u8> bsp_bytes,
        const std::vector<std::filesystem::path>& wad_search_dirs = {}
    );

    void resize(u32 width, u32 height);
    bool render_frame(const rhi::FrameInput& input);
    void tick_once();
    void shutdown();

    [[nodiscard]] bool is_running() const noexcept { return initialized_; }
    [[nodiscard]] bool has_loaded_world() const noexcept { return has_world_; }
    [[nodiscard]] const LoadedWorldInfo& loaded_world_info() const noexcept { return world_info_; }
    [[nodiscard]] core::Vfs& vfs() noexcept { return vfs_; }
    [[nodiscard]] core::JobSystem& jobs() noexcept { return jobs_; }
    [[nodiscard]] const rhi::Device* gpu_device() const noexcept { return device_.get(); }

private:
    bool initialized_ = false;
    bool has_world_ = false;
    u64 frame_index_ = 0;
    std::filesystem::path base_path_ = ".";
    std::string game_dir_ = "valve";
    LoadedWorldInfo world_info_{};
    core::Vfs vfs_;
    core::JobSystem jobs_;
    std::unique_ptr<rhi::Device> device_;
};

} // namespace gsr::runtime
