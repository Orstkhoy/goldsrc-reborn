#pragma once

#include "gsr/core/console.hpp"
#include "gsr/core/cvar.hpp"
#include "gsr/core/job_system.hpp"
#include "gsr/core/types.hpp"
#include "gsr/core/vfs.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/mdl10.hpp"
#include "gsr/formats/spr.hpp"
#include "gsr/formats/wad3.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"
#include "gsr/rhi/rhi_device.hpp"

#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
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
    std::string skyname;
    Vec3 spawn_position{0.0f, 64.0f, 0.0f};
    f32 spawn_yaw_radians = 0.0f;
    u32 vertex_count = 0;
    u32 triangle_count = 0;
    u32 texture_count = 0;
    u32 batch_count = 0;
    u32 visible_batch_count = 0;
    u32 studio_prop_count = 0;
    u32 sprite_count = 0;
    i32 pvs_leaf = 0;
    bool has_collision = false;
    bool has_pvs = false;
    bool has_tga_skybox = false;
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

    // Console & CVar execution (enqueue_command is safe from background/UI threads).
    void execute_command(std::string_view command);
    void enqueue_command(std::string command);
    u32 drain_commands();
    void exec_startup_configs();

    // Returns true once after a map load so platforms can sync camera yaw/pitch to the new spawn.
    [[nodiscard]] bool consume_spawn_reset(f32& out_yaw_rad, f32& out_pitch_rad) noexcept;
    [[nodiscard]] std::string format_showpos(f32 yaw_rad, f32 pitch_rad) const;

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
    [[nodiscard]] bool is_pvs_culling_active() const noexcept { return pvs_culling_active_; }
    [[nodiscard]] const std::vector<rhi::WorldBatchData>& visible_batches() const noexcept { return visible_batches_; }
    [[nodiscard]] core::Vfs& vfs() noexcept { return vfs_; }
    [[nodiscard]] const core::Vfs& vfs() const noexcept { return vfs_; }
    [[nodiscard]] core::CVarRegistry& cvars() noexcept { return cvars_; }
    [[nodiscard]] const core::CVarRegistry& cvars() const noexcept { return cvars_; }
    [[nodiscard]] core::Console& console() noexcept { return console_; }
    [[nodiscard]] const core::Console& console() const noexcept { return console_; }
    [[nodiscard]] core::JobSystem& jobs() noexcept { return jobs_; }
    [[nodiscard]] const rhi::Device* gpu_device() const noexcept { return device_.get(); }

private:
    struct StudioInstance {
        u32 model_index = 0;
        u32 vertex_offset = 0;
        Vec3 origin_yup{};
        f32 yaw_radians = 0.0f;
        i32 sequence = 0;
        f32 framerate = 1.0f;
    };

    struct SpriteResource {
        formats::SprModel model;
        u32 frame_texture_base = 0;
    };

    struct SpriteInstance {
        u32 resource_index = 0;
        Vec3 origin_yup{};
        f32 scale = 1.0f;
        f32 framerate = 10.0f;
        i32 rendermode = 0;
        f32 renderamt = 1.0f;
        Vec3 rendercolor{1.0f, 1.0f, 1.0f};
        Vec3 angles{};
        bool is_glow = false;
    };

    void register_builtin_cvars_and_commands();
    [[nodiscard]] f32 resolve_overbright_scale() const noexcept;
    [[nodiscard]] Result<std::vector<u8>> read_asset(
        std::string_view relative_path,
        const std::vector<std::filesystem::path>& extra_dirs
    ) const;
    void update_pvs_batches(Vec3 camera_pos_yup, bool novis);
    void update_studio_animation(f32 time_seconds);
    void build_sprite_billboards(const rhi::FrameInput& input);

    bool initialized_ = false;
    bool has_world_ = false;
    bool pending_spawn_reset_ = false;
    u64 frame_index_ = 0;
    std::filesystem::path base_path_ = ".";
    std::string game_dir_ = "valve";
    LoadedWorldInfo world_info_{};

    core::Vfs vfs_;
    core::CVarRegistry cvars_;
    core::Console console_;
    core::JobSystem jobs_;
    physics::BspCollisionWorld collision_;
    physics::PlayerMove player_;

    std::mutex wad_mutex_;
    std::unordered_map<std::string, formats::DecodedTexture> registered_wad_textures_;

    // PVS culling state for the active world
    formats::BspPvsData world_pvs_;
    std::vector<formats::BspFaceDrawRange> face_draw_ranges_;
    std::vector<u32> face_vis_frame_;
    u32 vis_frame_ = 0;
    std::vector<u8> pvs_bitset_;
    std::vector<rhi::WorldBatchData> visible_batches_;
    i32 last_pvs_leaf_ = std::numeric_limits<i32>::min();
    bool pvs_dirty_ = true;
    bool pvs_culling_active_ = false;

    // Animated MDL v10 studio model state
    std::vector<formats::Mdl10Model> studio_models_;
    std::vector<StudioInstance> studio_instances_;
    std::vector<rhi::WorldVertexData> studio_frame_vertices_;
    std::vector<formats::MdlBoneMatrix> scratch_bones_;
    std::vector<formats::MdlVertex> scratch_mdl_verts_;

    // SPR v2 billboard state
    std::vector<SpriteResource> sprite_resources_;
    std::vector<SpriteInstance> sprite_instances_;
    std::vector<rhi::SpriteVertexData> sprite_frame_vertices_;
    std::vector<rhi::SpriteBatchData> sprite_frame_batches_;

    std::unique_ptr<rhi::Device> device_;
};

} // namespace gsr::runtime
