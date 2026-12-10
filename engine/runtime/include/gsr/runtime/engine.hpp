#pragma once

#include "gsr/core/job_system.hpp"
#include "gsr/core/types.hpp"
#include "gsr/core/vfs.hpp"
#include "gsr/formats/wad3.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"
#include "gsr/rhi/rhi_device.hpp"

#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace gsr::runtime {

struct EngineConfig {
    std::string app_name = "GoldSrc Reborn";
    std::string game_dir = "valve";
    std::filesystem::path base_path = ".";
    std::filesystem::path initial_map_path;
    bool load_default_testchamber = true;
    rhi::BackendType graphics_backend = rhi::BackendType::Auto;
    bool enable_gpu_validation = true;
    rhi::NativeSurfaceDesc surface{};
};

struct LoadedWorldInfo {
    std::string map_name;
    Vec3 spawn_position{0.0f, 64.0f, 0.0f};
    f32 spawn_yaw_radians = 0.0f;
    u32 vertex_count = 0;
    u32 triangle_count = 0;
    u32 texture_count = 0;
    u32 batch_count = 0;
    u32 studio_prop_count = 0;
    bool has_collision = false;
};

class Engine {
public:
    Engine();
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    [[nodiscard]] Result<bool> initialize(const EngineConfig& config);
    [[nodiscard]] Result<LoadedWorldInfo> load_bundled_testchamber();
    [[nodiscard]] Result<LoadedWorldInfo> load_bsp_file(const std::filesystem::path& bsp_path);
    [[nodiscard]] Result<LoadedWorldInfo> load_bsp_memory(
        std::span<const u8> bsp_bytes,
        const std::vector<std::filesystem::path>& wad_search_dirs = {},
        std::string map_label = "BSP World"
    );

    // Registers external WAD3 bytes (e.g. from Android SAF Game Folder picker) for subsequent BSP loads.
    u32 register_wad_bytes(std::span<const u8> wad_bytes);
    void clear_registered_wads();

    void step_player(const physics::MoveCommand& cmd, f32 dt);
    void set_noclip(bool enabled) noexcept { player_.set_noclip(enabled); }
    [[nodiscard]] bool is_noclip() const noexcept { return player_.is_noclip(); }
    [[nodiscard]] const physics::PlayerMove& player() const noexcept { return player_; }
    [[nodiscard]] const physics::BspCollisionWorld& collision() const noexcept { return collision_; }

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
    physics::BspCollisionWorld collision_;
    physics::PlayerMove player_;
    std::mutex wad_mutex_;
    std::unordered_map<std::string, formats::DecodedTexture> registered_wad_textures_;
    std::unique_ptr<rhi::Device> device_;
};

} // namespace gsr::runtime
