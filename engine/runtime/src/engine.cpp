#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/mdl10.hpp"
#include "gsr/formats/spr.hpp"
#include "gsr/formats/test_map_gen.hpp"
#include "gsr/formats/tga.hpp"
#include "gsr/formats/wad3.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace gsr::runtime {

using namespace engine_detail;

namespace {

class EngineServerHost final : public compat::IServerHost {
public:
    EngineServerHost(
        physics::BspCollisionWorld& collision,
        std::function<u32(const audio::PlayDesc&)> play_sound_fn,
        core::Console& console,
        std::string& pending_changelevel
    )
        : collision_(collision)
        , play_sound_fn_(std::move(play_sound_fn))
        , console_(console)
        , pending_changelevel_(pending_changelevel) {}

    compat::ServerTraceHit trace_hull(Vec3 start_g, Vec3 end_g, u32 hull_index) override {
        const auto tr = collision_.trace_hull(start_g, end_g, hull_index);
        compat::ServerTraceHit hit{};
        hit.all_solid = tr.all_solid;
        hit.start_solid = tr.start_solid;
        hit.in_open = tr.in_open;
        hit.in_water = tr.in_water;
        hit.fraction = tr.fraction;
        hit.end_pos = tr.end_pos;
        hit.plane_normal = tr.plane_normal;
        hit.plane_dist = tr.plane_dist;
        return hit;
    }

    i32 point_contents(Vec3 point_g) override {
        return collision_.point_contents(point_g, 0u);
    }

    void emit_sound(const std::string& sample, Vec3 origin_g, f32 volume, f32 pitch, bool spatial) override {
        audio::SoundPlayDesc desc{};
        desc.clip_name = sample;
        desc.position_yup = physics::BspCollisionWorld::goldsrc_to_yup(origin_g);
        desc.spatial = spatial;
        desc.volume = volume;
        desc.pitch = pitch;
        if (play_sound_fn_) {
            (void)play_sound_fn_(desc);
        }
    }

    void register_cvar(const std::string& name, const std::string& value) override {
        if (!console_.find_cvar(name)) {
            console_.register_cvar(name, value, "Game DLL CVar");
        }
    }

    f32 get_cvar_float(const std::string& name) override {
        return console_.get_float(name, 0.0f);
    }

    std::string get_cvar_string(const std::string& name) override {
        return console_.get_string(name, "");
    }

    void set_cvar_string(const std::string& name, const std::string& value) override {
        console_.set_cvar(name, value);
    }

    void console_print(const std::string& text) override {
        console_.print(text);
    }

    void request_changelevel(const std::string& map_name) override {
        pending_changelevel_ = map_name;
    }

private:
    physics::BspCollisionWorld& collision_;
    std::function<u32(const audio::PlayDesc&)> play_sound_fn_;
    core::Console& console_;
    std::string& pending_changelevel_;
};

class EngineClientHost final : public compat::IClientHost {
public:
    EngineClientHost(
        ui::HudRenderer& hud,
        std::function<u32(const audio::PlayDesc&)> play_sound_fn,
        core::Console& console,
        f32& last_time
    )
        : hud_(hud)
        , play_sound_fn_(std::move(play_sound_fn))
        , console_(console)
        , last_time_(last_time) {}

    u32 screen_width() const noexcept override { return static_cast<u32>(hud_.screen_width()); }
    u32 screen_height() const noexcept override { return static_cast<u32>(hud_.screen_height()); }
    f32 client_time() const noexcept override { return last_time_; }

    void draw_fill_rgba(f32 x, f32 y, f32 w, f32 h, u8 r, u8 g, u8 b, u8 a) override {
        hud_.draw_rect(x, y, w, h,
                       static_cast<f32>(r) / 255.0f,
                       static_cast<f32>(g) / 255.0f,
                       static_cast<f32>(b) / 255.0f,
                       static_cast<f32>(a) / 255.0f);
    }

    void draw_text(f32 x, f32 y, std::string_view text, f32 r, f32 g, f32 b, f32 a) override {
        hud_.draw_text(x, y, 1.0f, text, r, g, b, a);
    }

    void draw_sprite_rect(i32 /*sprite_handle*/, i32 /*frame*/, f32 x, f32 y, f32 w, f32 h, f32 r, f32 g, f32 b, bool /*additive*/) override {
        hud_.draw_rect(x, y, std::max(1.0f, w), std::max(1.0f, h), r, g, b, 0.85f);
    }

    i32 load_hud_sprite(const std::string& /*path*/, i32& out_w, i32& out_h, i32& out_frames) override {
        out_w = 16;
        out_h = 16;
        out_frames = 1;
        return 1;
    }

    void play_sound_by_name(const std::string& name, f32 volume) override {
        audio::SoundPlayDesc desc{};
        desc.clip_name = name;
        desc.volume = volume;
        if (play_sound_fn_) {
            (void)play_sound_fn_(desc);
        }
    }

    void execute_client_cmd(const std::string& cmd) override {
        console_.execute_line(cmd);
    }

    void console_print(const std::string& text) override {
        console_.print(text);
    }

    f32 get_cvar_float(const std::string& name) override {
        return console_.get_float(name, 0.0f);
    }

    std::string get_cvar_string(const std::string& name) override {
        return console_.get_string(name, "");
    }

    void set_cvar_float(const std::string& name, f32 value) override {
        console_.set_cvar(name, std::to_string(value));
    }

private:
    ui::HudRenderer& hud_;
    std::function<u32(const audio::PlayDesc&)> play_sound_fn_;
    core::Console& console_;
    f32& last_time_;
};

} // namespace

Engine::Engine() = default;

Engine::~Engine() {
    shutdown();
}


Result<bool> Engine::initialize(const EngineConfig& config) {
    if (initialized_) {
        return true;
    }

    base_path_ = config.base_path;
    game_dir_ = config.game_dir;
    register_default_cvars_and_commands();

    core::log_info("Engine", "Booting " + config.app_name + " (C++20 / Vulkan-first " GSR_VERSION_LABEL ")");
    core::log_info("Engine", "JobSystem ready with " + std::to_string(jobs_.worker_count()) + " worker threads.");

    const auto audio_mode = (!config.enable_audio || config.graphics_backend == rhi::BackendType::Null)
                                ? audio::AudioBackendType::Null
                                : audio::AudioBackendType::Auto;
    audio_.initialize(audio_mode);
    audio_.set_master_volume(console_.get_float("volume", 0.8f));
    audio_.set_muted(console_.get_bool("snd_mute", false));

    vfs_.clear_mounts();
    (void)vfs_.mount_goldsrc_search_chain(
        config.base_path,
        config.game_dir.empty() ? "valve" : config.game_dir,
        "valve"
    );

    // Auto-detect an existing Half-Life /valve/ folder if present in base_path (or standard Steam path on Windows)
    {
        std::error_code ec;
        std::vector<std::filesystem::path> candidates = {
            config.base_path / config.game_dir,
            config.base_path / "valve",
            config.base_path
        };
#if defined(_WIN32)
        candidates.emplace_back("C:/Program Files (x86)/Steam/steamapps/common/Half-Life/valve");
        candidates.emplace_back("C:/Program Files/Steam/steamapps/common/Half-Life/valve");
#endif
        for (const auto& cand : candidates) {
            if (std::filesystem::is_directory(cand / "maps", ec) && !ec) {
                (void)set_game_folder(cand);
                break;
            }
        }
    }

    // Automatically run autoexec.cfg if present in VFS
    if (auto cfg_res = vfs_.read_file("autoexec.cfg"); cfg_res) {
        const std::string_view text(reinterpret_cast<const char*>(cfg_res.value().data()), cfg_res.value().size());
        console_.execute_config(text);
    }

    rhi::DeviceCreateDesc rhi_desc{};
    rhi_desc.backend = config.graphics_backend;
    rhi_desc.app_name = config.app_name;
    rhi_desc.enable_validation = config.enable_gpu_validation;
    rhi_desc.surface = config.surface;

    auto dev_res = rhi::create_device(rhi_desc);
    if (!dev_res) {
        audio_.shutdown();
        return dev_res.error();
    }

    device_ = std::move(dev_res).value();
    auto play_sound_cb = [this](const audio::PlayDesc& desc) -> u32 {
        return play_sound_auto(desc);
    };
    server_host_ = std::make_unique<EngineServerHost>(collision_, play_sound_cb, console_, pending_changelevel_);
    client_host_ = std::make_unique<EngineClientHost>(hud_, play_sound_cb, console_, last_frame_time_);

    const auto& font = hud_.font_atlas();
    (void)device_->upload_hud_font(rhi::WorldTextureData{font.width, font.height, font.rgba8});
    load_original_ui_resources();

    initialized_ = true;
    has_world_ = false;
    frame_index_ = 0;
    if (!ai_studio_udp_.bind_loopback(static_cast<u16>(GSR_AI_STUDIO_DEFAULT_PORT))) {
        (void)ai_studio_udp_.bind_loopback(0u);
    }
    register_active_ffi_instance(this);

    if (!config.server_library_path.empty()) {
        auto sr = load_server_library(config.server_library_path);
        if (!sr) core::log_warn("Engine", "Server DLL load warning: " + sr.error().message);
    }
    if (!config.client_library_path.empty()) {
        auto cr = load_client_library(config.client_library_path);
        if (!cr) core::log_warn("Engine", "Client DLL load warning: " + cr.error().message);
    }

    core::log_info(
        "Engine",
        "Active RHI: " + std::string(rhi::to_string(device_->info().backend)) +
            " (" + device_->info().adapter_name + ")"
    );

    if (!config.initial_map_path.empty()) {
        auto map_res = load_bsp_file(config.initial_map_path);
        if (!map_res) {
            core::log_warn("Engine", "Failed to load initial map: " + map_res.error().message);
        }
    } else if (config.load_default_testchamber) {
        auto tc_res = load_bundled_testchamber();
        if (!tc_res) {
            core::log_warn("Engine", "Could not boot bundled testchamber: " + tc_res.error().message);
        }
    }

    refresh_ai_studio_cached_snapshot();
    return true;
}

Result<bool> Engine::load_server_library(const std::filesystem::path& library_path) {
    if (!initialized_ || !server_host_) {
        return Error{"Engine must be initialized before loading server library"};
    }
    return server_bridge_.load_library(library_path, server_host_.get());
}

Result<bool> Engine::load_client_library(const std::filesystem::path& library_path) {
    if (!initialized_ || !client_host_) {
        return Error{"Engine must be initialized before loading client library"};
    }
    return client_bridge_.load_library(library_path, client_host_.get());
}


u32 Engine::register_wad_bytes(std::span<const u8> wad_bytes) {
    auto tex_res = formats::decode_wad3_textures(wad_bytes);
    if (!tex_res) {
        return 0;
    }
    u32 added = 0;
    {
        std::scoped_lock lock(asset_mutex_);
        for (auto& tex : tex_res.value()) {
            const std::string key = formats::to_lower_ascii(tex.name);
            if (!key.empty()) {
                registered_wad_textures_[key] = std::move(tex);
                ++added;
            }
        }
    }
    core::log_info("WAD3", "Registered " + std::to_string(added) + " textures from external WAD buffer.");
    return added;
}

void Engine::register_external_asset(std::string relative_path, std::vector<u8> bytes) {
    const std::string key = normalize_rel_key(relative_path);
    if (key.empty() || bytes.empty()) return;
    if (key.size() > 4 && key.substr(key.size() - 4) == ".wav") {
        (void)audio_.load_wav_bytes(key, bytes);
    }
    vfs_.register_memory_file(key, bytes);
    std::scoped_lock lock(asset_mutex_);
    missing_sound_cache_.clear();
    registered_assets_[key] = std::move(bytes);
    if (key.find("models/v_") != std::string::npos) {
        uploaded_vm_weapon_ = world::WeaponId::Count;
        remote_player_mdl_dirty_ = true;
    }
}

void Engine::unregister_external_asset(std::string_view relative_path) {
    const std::string key = normalize_rel_key(relative_path);
    if (key.empty()) return;
    vfs_.unregister_memory_file(key);
    std::scoped_lock lock(asset_mutex_);
    if (registered_assets_.erase(key) > 0u) {
        if (key.find("models/v_") != std::string::npos) {
            uploaded_vm_weapon_ = world::WeaponId::Count;
            remote_player_mdl_dirty_ = true;
        }
    }
}

void Engine::clear_registered_assets() {
    vfs_.clear_memory_files();
    {
        std::scoped_lock lock(asset_mutex_);
        missing_sound_cache_.clear();
        registered_wad_textures_.clear();
        registered_assets_.clear();
        uploaded_vm_weapon_ = world::WeaponId::Count;
        remote_player_mdl_dirty_ = true;
    }
    audio_.clear_external_clips();
}


std::string Engine::consume_external_changelevel() {
    std::string out = std::move(external_changelevel_request_);
    external_changelevel_request_.clear();
    return out;
}


bool Engine::should_mirror_viewmodel_x() const noexcept {
    const bool want_right = console_.get_bool("cl_righthand", true);
    // Original CS 1.6 v_*.mdl viewmodels are authored left-handed and mirrored when cl_righthand=1;
    // Half-Life 1 v_*.mdl viewmodels are authored right-handed and mirrored when cl_righthand=0.
    if (mod_manifest_.kind == formats::ModKind::CounterStrike) {
        return want_right;
    }
    return !want_right;
}

void Engine::upload_active_viewmodel() {
    if (!initialized_ || !device_) {
        return;
    }
    const bool use_mod = mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr;
    const world::WeaponId active = weapons_.active_weapon();
    const std::string desired_vm_path = use_mod
        ? mod_arsenal_.active_def()->viewmodel_path
        : std::string(world::weapon_spec(active).viewmodel_path);
    const bool want_righthand = console_.get_bool("cl_righthand", true);
    {
        std::scoped_lock lock(asset_mutex_);
        if (want_righthand == uploaded_vm_righthand_) {
            if (!use_mod && active == uploaded_vm_weapon_ && uploaded_vm_path_ == desired_vm_path) {
                return;
            }
            if (use_mod && uploaded_vm_path_ == desired_vm_path && !desired_vm_path.empty()) {
                return;
            }
        }
        uploaded_vm_weapon_ = active;
        uploaded_vm_path_ = desired_vm_path;
        uploaded_vm_righthand_ = want_righthand;
    }
    active_vm_is_mdl_ = false;
    active_vm_mdl_ = {};
    vm_last_event_seq_ = -1;
    vm_last_event_frame_ = -1;

    // Try authentic mod or /valve/ models/v_*.mdl (+ optional *t.mdl) first
    const std::string key = normalize_rel_key(desired_vm_path);
    if (auto mdl_bytes = read_registered_asset(key); mdl_bytes) {
        std::vector<u8> tex_mdl_bytes;
        if (key.size() > 4) {
            const std::string t_key = key.substr(0, key.size() - 4) + "t.mdl";
            if (auto tb = read_registered_asset(t_key); tb) {
                tex_mdl_bytes = std::move(*tb);
            }
        }
        if (auto parsed = formats::parse_mdl10(mdl_bytes.value(), tex_mdl_bytes);
            parsed && !parsed.value().indices.empty()) {
            active_vm_mdl_ = std::move(parsed).value();
            active_vm_is_mdl_ = true;

            const bool mirror_x = should_mirror_viewmodel_x();
            active_vm_rot_mode_ = std::clamp(static_cast<int>(console_.get_float("vm_rot_mode", 1.0f)), 0, 5);
            auto xf_vm = [&](const formats::MdlVertex& v) -> rhi::WorldVertexData {
                f32 px = v.pos[0], py = v.pos[1], pz = v.pos[2];
                f32 nx = v.normal[0], ny = v.normal[1], nz = v.normal[2];
                if (active_vm_rot_mode_ == 1) {
                    px = v.pos[2]; pz = -v.pos[0]; nx = v.normal[2]; nz = -v.normal[0];
                } else if (active_vm_rot_mode_ == 2) {
                    px = -v.pos[2]; pz = v.pos[0]; nx = -v.normal[2]; nz = v.normal[0];
                } else if (active_vm_rot_mode_ == 3) {
                    px = -v.pos[0]; pz = -v.pos[2]; nx = -v.normal[0]; nz = -v.normal[2];
                } else if (active_vm_rot_mode_ == 4) {
                    py = -v.pos[2]; pz = v.pos[1]; ny = -v.normal[2]; nz = v.normal[1];
                } else if (active_vm_rot_mode_ == 5) {
                    py = v.pos[2]; pz = -v.pos[1]; ny = v.normal[2]; nz = -v.normal[1];
                }
                if (mirror_x) {
                    px = -px;
                    nx = -nx;
                }
                return rhi::WorldVertexData{{px, py, pz}, {nx, ny, nz}, {v.uv[0], v.uv[1]}, {0.0f, 0.0f}, 5.0f};
            };

            scratch_vm_gpu_.clear();
            scratch_vm_gpu_.reserve(active_vm_mdl_.vertices.size());
            for (const auto& v : active_vm_mdl_.vertices) {
                scratch_vm_gpu_.push_back(xf_vm(v));
            }

            std::vector<u32> vm_indices = active_vm_mdl_.indices;
            if (mirror_x) {
                for (std::size_t i = 0; i + 2 < vm_indices.size(); i += 3) {
                    std::swap(vm_indices[i + 1], vm_indices[i + 2]);
                }
            }

            std::vector<rhi::WorldBatchData> batches;
            batches.reserve(active_vm_mdl_.batches.size());
            for (const auto& b : active_vm_mdl_.batches) {
                const bool masked = (b.texture_index < active_vm_mdl_.textures.size()) &&
                                    active_vm_mdl_.textures[b.texture_index].alpha_masked;
                batches.push_back(rhi::WorldBatchData{b.texture_index, b.first_index, b.index_count, false, 0u, 1.0f, {}, masked});
            }

            rhi::ViewmodelUploadData up{};
            up.vertices = scratch_vm_gpu_;
            up.indices = vm_indices;
            up.batches = batches;
            up.textures.reserve(active_vm_mdl_.textures.size());
            for (const auto& t : active_vm_mdl_.textures) {
                up.textures.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
            }
            (void)device_->upload_viewmodel(up);
            core::log_info("Viewmodel", "Uploaded GoldSrc MDL v10 viewmodel: " + key);
            return;
        }
    }

    // Fallback: clean-room procedural 3D weapon mesh oriented down Vulkan -Z
    const auto proc = world::build_procedural_viewmodel(active);
    scratch_vm_gpu_.clear();
    scratch_vm_gpu_.reserve(proc.vertices.size());
    const bool proc_mirror = !want_righthand;
    for (const auto& v : proc.vertices) {
        scratch_vm_gpu_.push_back(rhi::WorldVertexData{
            {proc_mirror ? -v.pos[0] : v.pos[0], v.pos[1], v.pos[2]},
            {proc_mirror ? -v.normal[0] : v.normal[0], v.normal[1], v.normal[2]},
            {v.uv[0], v.uv[1]},
            {v.lm_uv[0], v.lm_uv[1]},
            v.flags
        });
    }
    std::vector<u32> proc_indices = proc.indices;
    if (proc_mirror) {
        for (std::size_t i = 0; i + 2 < proc_indices.size(); i += 3) {
            std::swap(proc_indices[i + 1], proc_indices[i + 2]);
        }
    }
    std::array<rhi::WorldBatchData, 1> batch{{{0u, 0u, static_cast<u32>(proc_indices.size()), false}}};
    rhi::ViewmodelUploadData up{};
    up.vertices = scratch_vm_gpu_;
    up.indices = proc_indices;
    up.batches = batch;
    up.textures.push_back(rhi::WorldTextureData{proc.texture.width, proc.texture.height, proc.texture.rgba8});
    (void)device_->upload_viewmodel(up);
}

void Engine::update_viewmodel_animation() {
    if (!initialized_ || !device_ || !active_vm_is_mdl_ || active_vm_mdl_.sequences.empty()) {
        return;
    }

    const bool use_mod = mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr;
    u32 seq_idx = 0u;
    bool is_idle = false;
    f32 vm_t = 0.0f;

    if (use_mod) {
        const auto mstate = mod_arsenal_.anim_state();
        const bool sil = mod_arsenal_.is_silenced();
        vm_t = mod_arsenal_.anim_time();
        i32 found = -1;
        switch (mstate) {
            case world::ModAnimState::Attack:
                found = sil
                    ? formats::find_mdl_sequence(active_vm_mdl_, {"shoot1", "shoot2", "shoot", "fire", "midslash1", "slash1", "attack"})
                    : formats::find_mdl_sequence(active_vm_mdl_, {"shoot1_unsil", "shoot_unsil", "shoot1", "shoot", "fire", "midslash1", "slash1", "attack"});
                break;
            case world::ModAnimState::AttackAlt:
                found = formats::find_mdl_sequence(active_vm_mdl_, {"stab", "stab_miss", "shoot2", "alt", "attack2", "shoot1"});
                break;
            case world::ModAnimState::Reload:
                found = sil
                    ? formats::find_mdl_sequence(active_vm_mdl_, {"reload", "insert"})
                    : formats::find_mdl_sequence(active_vm_mdl_, {"reload_unsil", "reload", "insert"});
                break;
            case world::ModAnimState::Draw:
                found = sil
                    ? formats::find_mdl_sequence(active_vm_mdl_, {"draw", "deploy"})
                    : formats::find_mdl_sequence(active_vm_mdl_, {"draw_unsil", "draw", "deploy"});
                break;
            case world::ModAnimState::AddSilencer:
                found = formats::find_mdl_sequence(active_vm_mdl_, {"add_silencer", "silencer"});
                break;
            case world::ModAnimState::DetachSilencer:
                found = formats::find_mdl_sequence(active_vm_mdl_, {"detach_silencer", "unsil"});
                break;
            case world::ModAnimState::Idle:
            default:
                is_idle = true;
                found = sil
                    ? formats::find_mdl_sequence(active_vm_mdl_, {"idle1", "idle"})
                    : formats::find_mdl_sequence(active_vm_mdl_, {"idle_unsil", "idle1", "idle"});
                break;
        }
        seq_idx = (found >= 0) ? static_cast<u32>(found) : 0u;
    } else {
        const int state = weapons_.anim_state();
        vm_t = weapons_.anim_time();
        i32 found = -1;
        if (state == 1) {
            found = formats::find_mdl_sequence(active_vm_mdl_, {"shoot1", "shoot", "fire1", "fire", "attack1hit", "attack1", "attack", "swing"});
            seq_idx = (found >= 0) ? static_cast<u32>(found) : (active_vm_mdl_.sequences.size() > 1 ? 1u : 0u);
        } else if (state == 2) {
            found = formats::find_mdl_sequence(active_vm_mdl_, {"reload"});
            seq_idx = (found >= 0) ? static_cast<u32>(found) : 0u;
        } else if (state == 3) {
            found = formats::find_mdl_sequence(active_vm_mdl_, {"draw", "deploy"});
            seq_idx = (found >= 0) ? static_cast<u32>(found) : 0u;
        } else {
            is_idle = true;
            found = formats::find_mdl_sequence(active_vm_mdl_, {"idle"});
            seq_idx = (found >= 0) ? static_cast<u32>(found) : 0u;
        }
    }

    if (seq_idx < active_vm_mdl_.sequences.size()) {
        const auto& sq = active_vm_mdl_.sequences[seq_idx];
        const f32 dur = (sq.fps > 1e-3f && sq.num_frames > 1) ? static_cast<f32>(sq.num_frames) / sq.fps : 0.0f;
        if (is_idle && dur > 1e-3f) {
            vm_t = std::fmod(std::max(0.0f, vm_t), dur);
        }
        // Fire embedded GoldSrc mstudioevent_t sound triggers (event 5004) as frames cross them!
        const i32 cur_frame = static_cast<i32>(std::floor(std::max(0.0f, vm_t) * std::max(1.0f, sq.fps)));
        if (static_cast<i32>(seq_idx) != vm_last_event_seq_ || cur_frame < vm_last_event_frame_) {
            vm_last_event_seq_ = static_cast<i32>(seq_idx);
            vm_last_event_frame_ = -1;
        }
        for (const auto& ev : sq.events) {
            if (ev.frame > vm_last_event_frame_ && ev.frame <= cur_frame) {
                if (ev.event == 5004 && !ev.options.empty()) {
                    play_sound_auto({ev.options, {}, false, 0.72f, 1.0f});
                }
            }
        }
        vm_last_event_frame_ = cur_frame;
    }
    const bool mirror_x = should_mirror_viewmodel_x();
    active_vm_rot_mode_ = std::clamp(static_cast<int>(console_.get_float("vm_rot_mode", 1.0f)), 0, 5);
    const i32 qframe = static_cast<i32>(std::lround(std::max(0.0f, vm_t) * 60.0f));
    if (seq_idx == vm_cached_seq_ && qframe == vm_cached_qframe_ &&
        mirror_x == vm_cached_mirror_ && active_vm_rot_mode_ == vm_cached_rot_mode_) {
        return;
    }
    vm_cached_seq_ = seq_idx;
    vm_cached_qframe_ = qframe;
    vm_cached_mirror_ = mirror_x;
    vm_cached_rot_mode_ = active_vm_rot_mode_;
    formats::evaluate_mdl10_pose(active_vm_mdl_, seq_idx, vm_t, scratch_vm_pose_);
    scratch_vm_gpu_.resize(scratch_vm_pose_.size());
    for (std::size_t i = 0; i < scratch_vm_pose_.size(); ++i) {
        const auto& v = scratch_vm_pose_[i];
        f32 px = v.pos[0], py = v.pos[1], pz = v.pos[2];
        f32 nx = v.normal[0], ny = v.normal[1], nz = v.normal[2];
        if (active_vm_rot_mode_ == 1) {
            px = v.pos[2]; pz = -v.pos[0]; nx = v.normal[2]; nz = -v.normal[0];
        } else if (active_vm_rot_mode_ == 2) {
            px = -v.pos[2]; pz = v.pos[0]; nx = -v.normal[2]; nz = v.normal[0];
        } else if (active_vm_rot_mode_ == 3) {
            px = -v.pos[0]; pz = -v.pos[2]; nx = -v.normal[0]; nz = -v.normal[2];
        } else if (active_vm_rot_mode_ == 4) {
            py = -v.pos[2]; pz = v.pos[1]; ny = -v.normal[2]; nz = v.normal[1];
        } else if (active_vm_rot_mode_ == 5) {
            py = v.pos[2]; pz = -v.pos[1]; ny = v.normal[2]; nz = -v.normal[1];
        }
        if (mirror_x) {
            px = -px;
            nx = -nx;
        }
        scratch_vm_gpu_[i] = rhi::WorldVertexData{{px, py, pz}, {nx, ny, nz}, {v.uv[0], v.uv[1]}, {0.0f, 0.0f}, 5.0f};
    }
    device_->update_viewmodel_vertices(scratch_vm_gpu_);
}


void Engine::step_world_sound_fx_and_sentences(f32 dt) {
    for (const auto& sev : world_sim_.take_sound_events()) {
        if (sev.stop && sev.ambient_id > 0) {
            if (auto it = ambient_voices_.find(sev.ambient_id); it != ambient_voices_.end()) {
                audio_.stop_voice(it->second);
                ambient_voices_.erase(it);
            }
            continue;
        }
        if (ensure_sound_loaded(sev.sound_path)) {
            if (sev.ambient_id > 0 && sev.loop) {
                if (auto it = ambient_voices_.find(sev.ambient_id); it != ambient_voices_.end()) {
                    audio_.stop_voice(it->second);
                    ambient_voices_.erase(it);
                }
            }
            audio::SoundPlayDesc desc{};
            desc.clip_name = sev.sound_path;
            desc.position_yup = sev.position_yup;
            desc.spatial = sev.spatial;
            desc.volume = sev.volume;
            desc.pitch = sev.pitch;
            desc.loop = sev.loop;
            const u32 h = play_sound_auto(desc);
            if (h != 0u && sev.ambient_id > 0 && sev.loop) {
                ambient_voices_[sev.ambient_id] = h;
            }
        }
    }

    // Handle world FX events (env_explosion, env_shake, env_fade, env_beam/env_laser, env_spark)
    if (shake_timer_ > 0.0f) {
        shake_timer_ = std::max(0.0f, shake_timer_ - dt);
        if (shake_timer_ <= 0.0f) {
            shake_amplitude_ = 0.0f;
        }
    }
    for (const auto& fx : world_sim_.take_fx_events()) {
        const Vec3 pos_g = physics::BspCollisionWorld::yup_to_goldsrc(fx.position_yup);
        if (fx.kind == world::WorldFxKind::Explosion) {
            spawn_impact_sparks(pos_g, {0.0f, 0.0f, 1.0f}, 16);
            const std::string exp_sfx = ensure_sound_loaded("weapons/explode3.wav")
                ? "weapons/explode3.wav"
                : "weapons/cbar_hit1.wav";
            play_sound_auto({exp_sfx, fx.position_yup, true, 0.95f, 0.95f});
            shake_timer_ = std::max(shake_timer_, 0.65f);
            shake_amplitude_ = std::max(shake_amplitude_, std::clamp(fx.magnitude * 0.08f, 2.0f, 12.0f));
            if (fx.radius > 1.0f && fx.magnitude > 0.0f) {
                const Vec3 p_g = player_.origin_goldsrc();
                const f32 pd = std::sqrt(
                    (p_g.x - pos_g.x) * (p_g.x - pos_g.x) +
                    (p_g.y - pos_g.y) * (p_g.y - pos_g.y) +
                    (p_g.z - pos_g.z) * (p_g.z - pos_g.z)
                );
                if (pd < fx.radius) {
                    apply_damage(fx.magnitude * (1.0f - pd / fx.radius), false);
                }
                for (const auto& npc : world_sim_.npcs()) {
                    if (!npc.alive) continue;
                    const f32 nd = std::sqrt(
                        (npc.origin_goldsrc.x - pos_g.x) * (npc.origin_goldsrc.x - pos_g.x) +
                        (npc.origin_goldsrc.y - pos_g.y) * (npc.origin_goldsrc.y - pos_g.y) +
                        (npc.origin_goldsrc.z - pos_g.z) * (npc.origin_goldsrc.z - pos_g.z)
                    );
                    if (nd < fx.radius) {
                        (void)world_sim_.damage_npc(npc.id, fx.magnitude * (1.0f - nd / fx.radius));
                    }
                }
            }
        } else if (fx.kind == world::WorldFxKind::Shake) {
            shake_timer_ = std::max(shake_timer_, std::max(0.25f, fx.duration));
            shake_amplitude_ = std::max(shake_amplitude_, std::clamp(fx.magnitude, 1.0f, 16.0f));
        } else if (fx.kind == world::WorldFxKind::Fade) {
            trigger_screen_flash(
                static_cast<f32>(fx.color_r) / 255.0f,
                static_cast<f32>(fx.color_g) / 255.0f,
                static_cast<f32>(fx.color_b) / 255.0f,
                std::clamp(static_cast<f32>(fx.color_a) / 255.0f, 0.15f, 0.95f)
            );
        } else if (fx.kind == world::WorldFxKind::Beam) {
            BeamTrail bt{};
            bt.start_yup = fx.position_yup;
            bt.end_yup = fx.end_position_yup;
            bt.r = static_cast<f32>(fx.color_r) / 255.0f;
            bt.g = static_cast<f32>(fx.color_g) / 255.0f;
            bt.b = static_cast<f32>(fx.color_b) / 255.0f;
            bt.life = (fx.duration > 0.01f) ? fx.duration : 0.25f;
            bt.max_life = bt.life;
            beam_trails_.push_back(bt);
        } else if (fx.kind == world::WorldFxKind::Spark) {
            spawn_impact_sparks(pos_g, {0.0f, 0.0f, 1.0f}, 8);
            if (ensure_sound_loaded("buttons/spark1.wav")) {
                play_sound_auto({"buttons/spark1.wav", fx.position_yup, true, 0.75f, 1.0f});
            }
        } else if (fx.kind == world::WorldFxKind::Debris) {
            const int chunks = std::clamp(static_cast<int>(fx.magnitude), 8, 32);
            spawn_debris_chunks(
                pos_g,
                std::max(10.0f, fx.radius),
                static_cast<f32>(fx.color_r) / 255.0f,
                static_cast<f32>(fx.color_g) / 255.0f,
                static_cast<f32>(fx.color_b) / 255.0f,
                chunks
            );
        }
    }

    if (world_sim_.take_weapon_strip_event()) {
        stop_weapon_loop_sounds(false);
        weapons_.cancel_active_actions();
        for (int wi = 0; wi < static_cast<int>(world::WeaponId::Count); ++wi) {
            const auto wid = static_cast<world::WeaponId>(wi);
            weapons_.set_slot_state(wid, wid == world::WeaponId::Crowbar, 0, 0);
        }
        weapons_.set_mp5_grenades(0);
        weapons_.select_weapon(world::WeaponId::Crowbar);
        upload_active_viewmodel();
    }

    for (const auto& sv : world_sim_.take_sentence_events()) {
        const std::string key = formats::to_lower_ascii(sv.sentence);
        const auto it = sentences_map_.find(key);
        if (it != sentences_map_.end()) {
            for (const auto& clip : it->second) {
                if (sentence_queue_.size() >= 64u) break;
                sentence_queue_.push_back({clip, sv.position_yup, sv.volume, sv.spatial});
            }
        }
    }
    if (sentence_wait_timer_ > 0.0f) {
        sentence_wait_timer_ = std::max(0.0f, sentence_wait_timer_ - dt);
    }
    if (sentence_wait_timer_ <= 0.0f && !sentence_queue_.empty()) {
        const auto next_clip = std::move(sentence_queue_.front());
        sentence_queue_.pop_front();
        if (ensure_sound_loaded(next_clip.clip_path)) {
            const std::string norm = normalize_sound_clip_path(next_clip.clip_path);
            audio::SoundPlayDesc desc{};
            desc.clip_name = norm;
            desc.position_yup = next_clip.position_yup;
            desc.spatial = next_clip.spatial;
            desc.volume = next_clip.volume;
            desc.max_distance = 1400.0f;
            (void)play_sound_auto(desc);
            const f32 measured = audio_.clip_duration_seconds(norm);
            const f32 dur_s = (measured > 0.0f) ? measured : 0.45f;
            sentence_wait_timer_ = std::max(0.08f, dur_s + 0.04f);
        }
    }

    // Push any moved or shattered brush entity vertices (doors, buttons, plats, breakables) to GPU
    if (device_) {
        for (const auto& slice : world_sim_.take_dirty_vertex_slices()) {
            scratch_gpu_verts_.resize(slice.vertices.size());
            for (std::size_t i = 0; i < slice.vertices.size(); ++i) {
                const auto& v = slice.vertices[i];
                scratch_gpu_verts_[i] = rhi::WorldVertexData{
                    {v.pos[0], v.pos[1], v.pos[2]},
                    {v.normal[0], v.normal[1], v.normal[2]},
                    {v.uv[0], v.uv[1]},
                    {v.lm_uv[0], v.lm_uv[1]},
                    v.flags
                };
            }
            device_->update_world_vertex_slice(slice.first_vertex, scratch_gpu_verts_);
        }

        // Apply GoldSrc toggleable +0 <-> +a submodel texture frame swaps (#45, #48)
        const auto tex_events = world_sim_.take_submodel_tex_frame_events();
        if (!tex_events.empty()) {
            bool batch_changed = false;
            for (const auto& ev : tex_events) {
                world_pvs_.submodel_tex_frames[ev.submodel_index] = ev.frame;
                for (std::size_t bi = 0; bi < full_world_batches_.size() && bi < full_world_batch_submodels_.size(); ++bi) {
                    if (full_world_batch_submodels_[bi] != ev.submodel_index) continue;
                    const u32 base_t = full_world_batch_base_tex_[bi];
                    u32 desired_t = base_t;
                    if ((ev.frame & 1u) != 0u) {
                        if (base_t < world_alt_textures_.size() && world_alt_textures_[base_t] >= 0) {
                            desired_t = static_cast<u32>(world_alt_textures_[base_t]);
                        }
                    } else if (base_t < world_frame0_textures_.size() && world_frame0_textures_[base_t] >= 0) {
                        desired_t = static_cast<u32>(world_frame0_textures_[base_t]);
                    }
                    if (full_world_batches_[bi].texture_index != desired_t) {
                        full_world_batches_[bi].texture_index = desired_t;
                        batch_changed = true;
                    }
                }
            }
            if (world_pvs_.valid() && last_pvs_enabled_ && last_pvs_leaf_ > 0) {
                last_pvs_leaf_ = -999999; // Force PVS rebuild with updated submodel texture frames
            } else if (batch_changed) {
                device_->update_world_indices(full_world_indices_, full_world_batches_);
            }
        }

        // Apply named env_sprite / env_glow visibility toggles (#45, #48)
        const auto spr_events = world_sim_.take_sprite_toggle_events();
        if (!spr_events.empty() && !world_sprite_base_verts_.empty()) {
            bool spr_changed = false;
            for (const auto& ev : spr_events) {
                if (ev.sprite_index >= world_sprite_placement_to_quad_.size()) continue;
                const i32 qi = world_sprite_placement_to_quad_[ev.sprite_index];
                if (qi < 0 || static_cast<std::size_t>(qi) >= world_sprite_quad_active_.size()) continue;
                const u8 want = ev.active ? u8{1} : u8{0};
                if (world_sprite_quad_active_[static_cast<std::size_t>(qi)] != want) {
                    world_sprite_quad_active_[static_cast<std::size_t>(qi)] = want;
                    spr_changed = true;
                }
            }
            if (spr_changed) {
                std::vector<rhi::SpriteVertexData> live_verts = world_sprite_base_verts_;
                for (std::size_t q = 0; q < world_sprite_quad_active_.size(); ++q) {
                    if (world_sprite_quad_active_[q] == 0u && (q * 6u + 6u) <= live_verts.size()) {
                        for (std::size_t k = 0; k < 6u; ++k) {
                            live_verts[q * 6u + k].corner[0] = 0.0f;
                            live_verts[q * 6u + k].corner[1] = 0.0f;
                            live_verts[q * 6u + k].color[3] = 0.0f;
                        }
                    }
                }
                device_->update_sprite_vertices(live_verts);
            }
        }
    }
}

bool Engine::step_compat_bridges_and_changelevel(const physics::MoveCommand& cmd, f32 dt) {
    // Tick GoldSrc C-ABI Server & Client game bridges if loaded
    if (server_bridge_.is_loaded()) {
        const Vec3 angles_deg{
            -cmd.pitch * 180.0f / math::kPi,
            90.0f - cmd.yaw * 180.0f / math::kPi,
            0.0f
        };
        server_bridge_.tick(dt, player_.origin_goldsrc(), angles_deg);

        for (const auto& msg : server_bridge_.take_user_messages()) {
            if (msg.name == "Health" && !msg.payload.empty()) {
                hud_health_ = static_cast<int>(msg.payload[0]);
                health_f_ = static_cast<f32>(hud_health_);
                if (hud_health_ == 0) {
                    player_dead_ = true;
                    flashlight_on_ = false;
                    stop_weapon_loop_sounds(false);
                    weapons_.cancel_active_actions();
                }
            } else if (msg.name == "Battery" && !msg.payload.empty()) {
                if (msg.payload.size() >= 2u) {
                    const i16 val = static_cast<i16>(
                        static_cast<u16>(msg.payload[0]) | (static_cast<u16>(msg.payload[1]) << 8u)
                    );
                    hud_suit_ = static_cast<int>(val);
                } else {
                    hud_suit_ = static_cast<int>(msg.payload[0]);
                }
                suit_f_ = static_cast<f32>(hud_suit_);
            }
            if (client_bridge_.is_loaded()) {
                client_bridge_.dispatch_user_message(msg.name, msg.payload);
            }
        }
    }

    if (!pending_changelevel_.empty()) {
        const std::string srv_map = std::move(pending_changelevel_);
        pending_changelevel_.clear();
        std::string clean_map = normalize_rel_key(srv_map);
        if (clean_map.starts_with("maps/")) {
            clean_map.erase(0, 5);
        }
        if (clean_map.ends_with(".bsp")) {
            clean_map.erase(clean_map.size() - 4);
        }
        if (!clean_map.empty()) {
            const std::string bsp_rel = "maps/" + clean_map + ".bsp";
            const std::string label = clean_map + ".bsp";

            std::optional<std::vector<u8>> bytes = read_registered_asset(bsp_rel);
            if (!bytes) {
                if (auto vfs_res = vfs_.read_file(bsp_rel); vfs_res) {
                    bytes = std::move(vfs_res).value();
                }
            }
            if (bytes) {
                core::log_info("Engine", "Changelevel -> " + bsp_rel);
                const auto dirs = active_asset_dirs_;
                auto res = load_bsp_memory(bytes.value(), dirs, label);
                if (!res) {
                    core::log_warn("Engine", "Changelevel failed for " + bsp_rel + ": " + res.error().message);
                } else {
                    return true;
                }
            } else {
                core::log_warn("Engine", "Changelevel target not found: " + bsp_rel);
            }
        }
    }

    if (client_bridge_.is_loaded()) {
        const Vec3 angles_deg{
            -cmd.pitch * 180.0f / math::kPi,
            90.0f - cmd.yaw * 180.0f / math::kPi,
            0.0f
        };
        client_bridge_.frame(
            static_cast<f64>(dt),
            player_.origin_goldsrc(),
            angles_deg,
            console_.get_float("default_fov", 90.0f)
        );
    }
    return false;
}


void Engine::resize(u32 width, u32 height) {
    if (initialized_ && device_) {
        device_->resize(width, height);
    }
    hud_.set_screen_size(static_cast<f32>(std::max(1u, width)), static_cast<f32>(std::max(1u, height)));
}


void Engine::tick_once() {
    (void)console_.cbuf_execute();
    rhi::FrameInput input{};
    input.time_seconds = static_cast<f32>(frame_index_) * (1.0f / 60.0f);
    input.use_free_camera = has_world_;
    input.camera_position = player_.eye_position_yup();
    (void)render_frame(input);
}

void Engine::shutdown() {
    if (!initialized_) {
        return;
    }

    unregister_active_ffi_instance(this);
    ai_studio_udp_.close();
    {
        std::scoped_lock lock(ai_studio_ffi_mutex_);
        std::memset(&ai_studio_cached_snapshot_, 0, sizeof(ai_studio_cached_snapshot_));
        ai_studio_cmd_queue_.clear();
    }
    lan_scanner_.stop();
    master_client_.stop();
    disconnect_multiplayer();
    jobs_.wait_idle();
    client_bridge_.unload();
    server_bridge_.unload();
    client_host_.reset();
    server_host_.reset();
    stop_weapon_loop_sounds(false);
    audio_.shutdown();
    loaded_entities_.clear();
    sparks_.clear();
    bullet_decals_.clear();
    decal_write_idx_ = 0;
    decals_dirty_ = false;
    world_sim_.clear();
    if (device_) {
        device_->wait_idle();
        device_.reset();
    }
    collision_.clear();
    animated_studios_.clear();
    static_pickup_props_.clear();
    full_world_indices_.clear();
    full_world_batches_.clear();
    full_world_batch_submodels_.clear();
    full_world_batch_base_tex_.clear();
    world_frame0_textures_.clear();
    world_alt_textures_.clear();
    world_sprite_textures_.clear();
    world_sprite_base_verts_.clear();
    world_sprite_batches_.clear();
    world_sprite_placement_to_quad_.clear();
    world_sprite_quad_active_.clear();
    world_pvs_ = {};
    pending_changelevel_.clear();
    projectiles_.clear();
    beam_trails_.clear();
    rpg_laser_dot_visible_ = false;
    pending_transition_ = {};
    pending_save_state_.clear();
    pending_save_map_.clear();
    chat_lines_.clear();
    clear_kill_feed();
    external_changelevel_request_.clear();
    last_auto_loaded_server_map_.clear();
    flashlight_on_ = false;
    flashlight_battery_ = 100.0f;
    console_input_.clear();
    {
        std::scoped_lock lock(asset_mutex_);
        uploaded_vm_weapon_ = world::WeaponId::Count;
        uploaded_vm_path_.clear();
        remote_player_mdl_dirty_ = true;
    }
    world_mdl_cache_.clear();
    explosions_.clear();
    flash_blind_timer_ = 0.0f;
    flash_blind_max_ = 0.0f;
    spec_cam_active_ = false;
    buy_menu_open_ = false;
    team_menu_open_ = false;
    async_dns_.reset();
    vm_cached_seq_ = ~0u;
    vm_cached_qframe_ = -1;
    active_vm_is_mdl_ = false;
    active_vm_mdl_ = {};
    initialized_ = false;
    has_world_ = false;
    core::log_info("Engine", "Engine shutdown complete after " + std::to_string(frame_index_) + " frames.");
}


std::string Engine::serialize_save_state() const {
    std::ostringstream oss;
    oss << "GSR_SAVE_V1\n";
    oss << "map " << (world_info_.map_name.empty() ? "gsr_testchamber.bsp" : world_info_.map_name) << '\n';
    const Vec3 pos = player_.origin_goldsrc();
    const Vec3 vel = player_.velocity_goldsrc();
    oss << "player_pos " << pos.x << ' ' << pos.y << ' ' << pos.z << '\n';
    oss << "player_vel " << vel.x << ' ' << vel.y << ' ' << vel.z << '\n';
    oss << "player_view " << last_view_yaw_ << ' ' << last_view_pitch_ << '\n';
    oss << "player_flags " << (player_.is_noclip() ? 1 : 0) << ' '
        << (player_.is_crouching() ? 1 : 0) << ' '
        << (player_dead_ ? 1 : 0) << '\n';
    oss << "vitals " << health_f_ << ' ' << suit_f_ << '\n';
    oss << "has_suit " << (has_suit_ ? 1 : 0) << '\n';
    oss << "flashlight " << (flashlight_on_ ? 1 : 0) << ' ' << flashlight_battery_ << '\n';
    oss << "secondary_ammo " << weapons_.mp5_grenades() << '\n';
    oss << "active_weapon " << static_cast<int>(weapons_.active_weapon()) << '\n';
    for (int i = 0; i < static_cast<int>(world::WeaponId::Count); ++i) {
        const auto& sl = weapons_.slot(static_cast<world::WeaponId>(i));
        oss << "weapon " << i << ' ' << (sl.owned ? 1 : 0) << ' ' << sl.clip << ' ' << sl.reserve << '\n';
    }
    std::string world_str;
    world_sim_.serialize_state(world_str);
    oss << world_str;
    return oss.str();
}

Result<bool> Engine::deserialize_save_state(std::string_view data) {
    std::istringstream iss{std::string(data)};
    std::string header;
    if (!std::getline(iss, header) || header.rfind("GSR_SAVE_V1", 0) != 0) {
        return Error{"Invalid or unsupported save file format"};
    }

    std::string saved_map;
    Vec3 pos = player_.origin_goldsrc();
    Vec3 vel = player_.velocity_goldsrc();
    f32 yaw = last_view_yaw_, pitch = last_view_pitch_;
    int noclip = player_.is_noclip() ? 1 : 0;
    int crouch = player_.is_crouching() ? 1 : 0;
    int dead = player_dead_ ? 1 : 0;
    f32 hp = health_f_, suit = suit_f_;
    int has_suit_val = has_suit_ ? 1 : 0;
    int fl_on = flashlight_on_ ? 1 : 0;
    f32 fl_bat = flashlight_battery_;
    int sec_ammo = weapons_.mp5_grenades();
    int active_w = static_cast<int>(weapons_.active_weapon());

    struct StagedWeaponSlot { int idx; bool owned; int clip; int res; };
    std::vector<StagedWeaponSlot> staged_weapons;
    std::string line;
    std::string world_lines;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        std::istringstream ls(line);
        std::string tag;
        ls >> tag;
        if (tag == "map") {
            ls >> saved_map;
        } else if (tag == "player_pos") {
            ls >> pos.x >> pos.y >> pos.z;
        } else if (tag == "player_vel") {
            ls >> vel.x >> vel.y >> vel.z;
        } else if (tag == "player_view") {
            ls >> yaw >> pitch;
        } else if (tag == "player_flags") {
            ls >> noclip >> crouch >> dead;
        } else if (tag == "vitals") {
            ls >> hp >> suit;
        } else if (tag == "has_suit") {
            ls >> has_suit_val;
        } else if (tag == "flashlight") {
            ls >> fl_on >> fl_bat;
        } else if (tag == "secondary_ammo") {
            ls >> sec_ammo;
        } else if (tag == "active_weapon") {
            ls >> active_w;
        } else if (tag == "weapon") {
            int idx = 0, owned = 0, clip = 0, res = 0;
            if (ls >> idx >> owned >> clip >> res && idx >= 0 && idx < static_cast<int>(world::WeaponId::Count)) {
                staged_weapons.push_back(StagedWeaponSlot{idx, owned != 0, clip, res});
            }
        } else {
            world_lines += line;
            world_lines += '\n';
        }
    }

    if (!saved_map.empty() && !world_info_.map_name.empty() &&
        formats::to_lower_ascii(saved_map) != formats::to_lower_ascii(world_info_.map_name)) {
        return Error{"Save file is for map '" + saved_map + "', not '" + world_info_.map_name + "'"};
    }

    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) ||
        !std::isfinite(vel.x) || !std::isfinite(vel.y) || !std::isfinite(vel.z) ||
        !std::isfinite(yaw) || !std::isfinite(pitch) ||
        !std::isfinite(hp) || !std::isfinite(suit) || !std::isfinite(fl_bat)) {
        return Error{"Corrupted save state: non-finite numeric value"};
    }

    for (const auto& sw : staged_weapons) {
        weapons_.set_slot_state(static_cast<world::WeaponId>(sw.idx), sw.owned, sw.clip, sw.res);
    }
    player_.restore_state_goldsrc(pos, vel, noclip != 0, crouch != 0);
    last_view_yaw_ = yaw;
    last_view_pitch_ = pitch;
    restored_view_yaw_ = yaw;
    restored_view_pitch_ = pitch;
    has_restored_view_angles_ = true;

    health_f_ = std::clamp(hp, 0.0f, 100.0f);
    suit_f_ = std::clamp(suit, 0.0f, 100.0f);
    hud_health_ = static_cast<int>(std::round(health_f_));
    hud_suit_ = static_cast<int>(std::round(suit_f_));
    has_suit_ = (has_suit_val != 0);
    player_dead_ = (dead != 0) || (health_f_ <= 0.0f);
    flashlight_on_ = !player_dead_ && (fl_on != 0);
    flashlight_battery_ = std::clamp(fl_bat, 0.0f, 100.0f);
    weapons_.set_mp5_grenades(std::max(0, sec_ammo));
    drown_timer_ = 0.0f;
    stop_weapon_loop_sounds(false);
    weapons_.cancel_active_actions();

    projectiles_.clear();
    beam_trails_.clear();
    sparks_.clear();
    bullet_decals_.clear();
    decal_write_idx_ = 0;
    decals_dirty_ = false;
    explosions_.clear();

    if (active_w >= 0 && active_w < static_cast<int>(world::WeaponId::Count)) {
        weapons_.select_weapon(static_cast<world::WeaponId>(active_w));
        upload_active_viewmodel();
    }

    world_sim_.deserialize_state(world_lines);
    collision_.set_dynamic_solids(world_sim_.collect_solid_boxes());
    if (device_) {
        device_->update_dynamic_sprites({});
        device_->update_decals({});
        for (const auto& slice : world_sim_.take_dirty_vertex_slices()) {
            std::vector<rhi::WorldVertexData> gv;
            gv.reserve(slice.vertices.size());
            for (const auto& v : slice.vertices) {
                gv.push_back(rhi::WorldVertexData{
                    {v.pos[0], v.pos[1], v.pos[2]},
                    {v.normal[0], v.normal[1], v.normal[2]},
                    {v.uv[0], v.uv[1]},
                    {v.lm_uv[0], v.lm_uv[1]},
                    v.flags
                });
            }
            device_->update_world_vertex_slice(slice.first_vertex, gv);
        }
    }
    trigger_screen_flash(0.25f, 0.72f, 0.95f, 0.25f);
    return true;
}

bool Engine::take_restored_view_angles(f32& out_yaw_rad, f32& out_pitch_rad) noexcept {
    if (!has_restored_view_angles_) return false;
    out_yaw_rad = restored_view_yaw_;
    out_pitch_rad = restored_view_pitch_;
    has_restored_view_angles_ = false;
    return true;
}

Result<bool> Engine::save_game(std::string_view slot) {
    if (!has_world_) {
        return Error{"No map loaded to save"};
    }
    std::string clean_slot;
    for (char c : slot) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            clean_slot.push_back(c);
        }
    }
    if (clean_slot.empty()) clean_slot = "quicksave";

    std::error_code ec;
    std::filesystem::create_directories(save_dir_, ec);
    const std::filesystem::path file_path = save_dir_ / (clean_slot + ".gsrsave");
    std::ofstream ofs(file_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return Error{"Could not write save file: " + file_path.string()};
    }
    const std::string payload = serialize_save_state();
    ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    if (!ofs.good()) {
        return Error{"I/O error writing save file"};
    }
    trigger_screen_flash(0.95f, 0.72f, 0.20f, 0.22f);
    core::log_info("SaveLoad", "Saved game to " + file_path.string());
    return true;
}

bool Engine::has_save_slot(std::string_view slot) const {
    std::string clean_slot;
    for (char c : slot) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            clean_slot.push_back(c);
        }
    }
    if (clean_slot.empty()) clean_slot = "quicksave";
    std::error_code ec;
    return std::filesystem::is_regular_file(save_dir_ / (clean_slot + ".gsrsave"), ec);
}

Result<bool> Engine::load_game(std::string_view slot) {
    std::string clean_slot;
    for (char c : slot) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            clean_slot.push_back(c);
        }
    }
    if (clean_slot.empty()) clean_slot = "quicksave";

    const std::filesystem::path file_path = save_dir_ / (clean_slot + ".gsrsave");
    std::ifstream ifs(file_path, std::ios::binary);
    if (!ifs) {
        return Error{"Save slot not found: " + clean_slot};
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    const std::string payload = ss.str();

    // Check if save targets a different map than currently loaded
    std::string saved_map;
    {
        std::istringstream iss(payload);
        std::string line;
        while (std::getline(iss, line)) {
            if (line.rfind("map ", 0) == 0) {
                saved_map = line.substr(4);
                break;
            }
        }
    }

    if (!saved_map.empty() &&
        (!has_world_ || formats::to_lower_ascii(saved_map) != formats::to_lower_ascii(world_info_.map_name))) {
        pending_save_state_ = payload;
        pending_save_map_ = saved_map;
        // Try loading directly from discovered maps on Desktop, else request external changelevel (Android SAF)
        const std::string target_l = formats::to_lower_ascii(saved_map);
        for (const auto& mp : discovered_maps_) {
            if (formats::to_lower_ascii(mp.filename().string()) == target_l) {
                auto lr = load_bsp_file(mp);
                if (lr) return true;
            }
        }
        if (target_l == "gsr_testchamber.bsp") {
            auto lr = load_bundled_testchamber();
            if (lr) return true;
        }
        external_changelevel_request_ = saved_map;
        return true;
    }

    return deserialize_save_state(payload);
}


} // namespace gsr::runtime
