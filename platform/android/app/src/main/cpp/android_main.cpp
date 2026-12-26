#include "android_bridge_helpers.hpp"

#include "gsr/core/log.hpp"
#include "gsr/formats/mod_manifest.hpp"
#include "gsr/formats/wad3.hpp"
#include "gsr/runtime/engine.hpp"

#include <android/native_window_jni.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using ByteBufferPtr = std::shared_ptr<const std::vector<gsr::u8>>;
using gsr::android_bridge::is_cstrike_map_label;
using gsr::android_bridge::jstring_to_std;
using gsr::android_bridge::load_android_engine_settings;
using gsr::android_bridge::normalize_rel_key;
using gsr::android_bridge::sanitize_modified_utf8;
using gsr::android_bridge::PendingKeyEvent;
using gsr::android_bridge::PendingPointerEvent;
using gsr::android_bridge::dispatch_key_events;
using gsr::android_bridge::dispatch_pointer_events;
using gsr::android_bridge::dispatch_wheel_delta;
using gsr::android_bridge::format_lan_servers_rows;
using gsr::android_bridge::save_android_engine_settings;

constexpr std::size_t kMaxSingleWadBytes = 64u * 1024u * 1024u;
constexpr std::size_t kMaxCachedWadBytes = 160u * 1024u * 1024u;
constexpr std::size_t kMaxSingleAssetBytes = 16u * 1024u * 1024u;
constexpr std::size_t kMaxCoreAssetBytes = 160u * 1024u * 1024u;
constexpr std::size_t kMaxMapAssetBytes = 64u * 1024u * 1024u;
constexpr std::size_t kMaxBspBytes = 64u * 1024u * 1024u;

enum class AssetOpKind {
    ClearAll,
    ClearMapAssets,
    RegisterWad,
    RegisterAsset,
    MountArchive,
    RefreshMod,
};

struct PendingAssetOp {
    AssetOpKind kind = AssetOpKind::ClearAll;
    std::string key;
    ByteBufferPtr data;
    std::vector<std::string> keys_to_remove;
    bool is_zip = false;
};

struct AndroidRuntime {
    std::mutex lifecycle_mutex;
    std::mutex state_mutex;
    std::atomic<bool> running{false};
    std::atomic<bool> surface_error{false};
    std::thread render_thread;

    ANativeWindow* native_window = nullptr;
    std::unique_ptr<gsr::runtime::Engine> engine;
    std::filesystem::path base_path;
    std::string game_dir = "valve";

    bool resize_pending = false;
    gsr::u32 pending_w = 0;
    gsr::u32 pending_h = 0;

    bool pending_bsp = false;
    std::vector<gsr::u8> pending_bsp_bytes;
    std::string pending_bsp_name;
    std::string pending_changelevel_out;
    std::vector<std::string> pending_commands;

    bool toggle_buy_menu_pending = false;
    bool toggle_team_menu_pending = false;
    std::vector<int> pending_buy_numbers;
    std::vector<int> pending_team_options;
    std::vector<int> pending_weapon_slots;
    std::vector<PendingPointerEvent> pending_pointers;
    std::vector<PendingKeyEvent> pending_keys;
    int pending_wheel_delta = 0;
    int open_options_tab_pending = -1;
    bool voice_ptt_active = false;
    std::vector<std::vector<gsr::i16>> pending_voice_pcm;

    gsr::f32 camera_yaw = 0.0f;
    gsr::f32 camera_pitch = 0.0f;
    gsr::f32 cached_sensitivity = 1.0f;
    gsr::f32 cached_look_scale = 1.0f; // Slower while zoomed in
    bool cached_invert_y = false;
    gsr::f32 move_forward = 0.0f;
    gsr::f32 move_strafe = 0.0f;
    bool jump_pressed = false;
    bool use_pressed = false;
    bool fire_pressed = false;
    bool alt_fire_pressed = false;
    bool sprint_enabled = false;
    bool reload_pending = false;
    int weapon_cycle_delta = 0;
    bool crouch_enabled = false;
    bool noclip_enabled = false;
    bool noclip_dirty = false;
    bool fullbright = false;
    bool fullbright_dirty = false;

    std::atomic<int> current_fps{0};
    std::atomic<int> current_speed_ups{0};
    std::atomic<bool> has_nearby_usable{false};
    std::atomic<bool> is_counter_strike_cache{false};
    std::atomic<bool> buy_menu_open_cache{false};
    std::atomic<bool> team_menu_open_cache{false};
    std::atomic<bool> engine_ui_open_cache{false};
    std::atomic<bool> rt_supported_cache{false};
    std::string gpu_name_cache = "Mobile GPU";
    std::string mod_title_cache = "Half-Life";
    std::string mp_status_cache = "Offline";
    std::string lan_servers_cache;

    // Survives surfaceDestroyed/surfaceCreated (e.g. while Android SAF Game Folder picker is open).
    // All Engine mutations are queued into pending_asset_ops and drained exclusively on render_thread.
    std::mutex asset_cache_mutex;
    std::vector<ByteBufferPtr> cached_wads;
    std::size_t cached_wad_bytes = 0;
    std::unordered_map<std::string, ByteBufferPtr> cached_core_assets;
    std::size_t cached_core_bytes = 0;
    std::unordered_map<std::string, ByteBufferPtr> cached_map_assets;
    std::size_t cached_map_bytes = 0;
    std::vector<std::pair<std::string, bool>> cached_archives;
    std::vector<PendingAssetOp> pending_asset_ops;
};

AndroidRuntime g_app;

void sync_cached_input_cvars_on_render_thread() {
    if (!g_app.engine) return;
    const gsr::f32 sens = g_app.engine->console().get_float("sensitivity", 1.0f);
    const bool inv_y = g_app.engine->console().get_bool("m_invert_y", false);
    std::scoped_lock lock(g_app.state_mutex);
    g_app.cached_sensitivity = sens;
    g_app.cached_invert_y = inv_y;
}

void sync_cached_mod_state_on_render_thread() {
    if (!g_app.engine) return;
    const auto& manifest = g_app.engine->mod_manifest();
    const std::string title = manifest.game_title.empty() ? std::string("Half-Life") : manifest.game_title;
    const bool is_cs = (manifest.kind == gsr::formats::ModKind::CounterStrike);
    g_app.is_counter_strike_cache.store(is_cs, std::memory_order_relaxed);
    g_app.buy_menu_open_cache.store(g_app.engine->is_buy_menu_open(), std::memory_order_relaxed);
    g_app.team_menu_open_cache.store(g_app.engine->is_team_menu_open(), std::memory_order_relaxed);
    const bool ui_open =
        g_app.engine->is_any_vgui_dialog_open() ||
        g_app.engine->is_gameplay_overlay_open() ||
        g_app.engine->is_console_overlay_open();
    g_app.engine_ui_open_cache.store(ui_open, std::memory_order_relaxed);

    const bool rt_sup = g_app.engine->ray_tracing_caps().inline_ray_query_supported;
    g_app.rt_supported_cache.store(rt_sup, std::memory_order_relaxed);
    std::string gpu_label = "Mobile GPU";
    if (const auto* dev = g_app.engine->gpu_device(); dev != nullptr && !dev->info().adapter_name.empty()) {
        gpu_label = dev->info().adapter_name;
    }

    std::scoped_lock lock(g_app.state_mutex);
    g_app.mod_title_cache = title;
    g_app.gpu_name_cache = std::move(gpu_label);
}

void mount_archive_on_render_thread(const std::string& raw_path, bool is_zip) {
    if (!g_app.engine || raw_path.empty()) return;
    const std::filesystem::path p(raw_path);
    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) return;
    if (is_zip) {
        (void)g_app.engine->mount_hd_pack(p);
    } else {
        const std::filesystem::path dir_to_mount =
            std::filesystem::is_directory(p, ec) ? p : p.parent_path();
        if (!dir_to_mount.empty()) {
            g_app.engine->vfs().mount_directory(dir_to_mount, 110);
        }
    }
}

void apply_asset_ops_on_render_thread(const std::vector<PendingAssetOp>& ops) {
    if (!g_app.engine || ops.empty()) return;

    bool need_mod_refresh = false;
    for (const auto& op : ops) {
        if (!g_app.running.load(std::memory_order_acquire)) break;
        switch (op.kind) {
            case AssetOpKind::ClearAll:
                g_app.engine->clear_registered_assets();
                break;
            case AssetOpKind::ClearMapAssets:
                for (const auto& key : op.keys_to_remove) {
                    g_app.engine->unregister_external_asset(key);
                }
                break;
            case AssetOpKind::RegisterWad:
                if (op.data && !op.data->empty()) {
                    (void)g_app.engine->register_wad_bytes(*op.data);
                }
                break;
            case AssetOpKind::RegisterAsset:
                if (op.data && !op.data->empty()) {
                    g_app.engine->register_external_asset(op.key, *op.data);
                    if (op.key == "liblist.gam") {
                        need_mod_refresh = true;
                    }
                }
                break;
            case AssetOpKind::MountArchive:
                mount_archive_on_render_thread(op.key, op.is_zip);
                need_mod_refresh = true;
                break;
            case AssetOpKind::RefreshMod:
                need_mod_refresh = true;
                break;
        }
    }

    if (need_mod_refresh && g_app.running.load(std::memory_order_acquire)) {
        g_app.engine->refresh_mod_from_assets();
        sync_cached_mod_state_on_render_thread();
    }
}

void stop_render_loop() {
    g_app.running.store(false, std::memory_order_release);
    if (g_app.render_thread.joinable()) {
        g_app.render_thread.join();
    }
    g_app.surface_error.store(false, std::memory_order_release);
    g_app.buy_menu_open_cache.store(false, std::memory_order_relaxed);
    g_app.team_menu_open_cache.store(false, std::memory_order_relaxed);
    g_app.engine_ui_open_cache.store(false, std::memory_order_relaxed);
    {
        std::scoped_lock lock(g_app.state_mutex);
        g_app.move_forward = 0.0f;
        g_app.move_strafe = 0.0f;
        g_app.jump_pressed = false;
        g_app.use_pressed = false;
        g_app.fire_pressed = false;
        g_app.alt_fire_pressed = false;
        g_app.reload_pending = false;
        g_app.weapon_cycle_delta = 0;
        g_app.resize_pending = false;
        g_app.toggle_buy_menu_pending = false;
        g_app.toggle_team_menu_pending = false;
        g_app.pending_buy_numbers.clear();
        g_app.pending_team_options.clear();
        g_app.pending_weapon_slots.clear();
        g_app.pending_pointers.clear();
        g_app.pending_keys.clear();
        g_app.pending_wheel_delta = 0;
        g_app.open_options_tab_pending = -1;
        g_app.voice_ptt_active = false;
        g_app.pending_voice_pcm.clear();
    }
    if (g_app.engine) {
        save_android_engine_settings(*g_app.engine, g_app.base_path, g_app.game_dir);
        g_app.engine->shutdown();
        g_app.engine.reset();
    }
    if (g_app.native_window != nullptr) {
        ANativeWindow_release(g_app.native_window);
        g_app.native_window = nullptr;
    }
}

} // namespace

extern "C" {

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeStart(
    JNIEnv* env,
    jobject /*thiz*/,
    jobject surface,
    jstring base_path,
    jstring game_dir,
    jint width,
    jint height
) {
    std::scoped_lock lifecycle_lock(g_app.lifecycle_mutex);
    stop_render_loop();

    g_app.native_window = ANativeWindow_fromSurface(env, surface);
    if (g_app.native_window == nullptr) {
        gsr::core::log_error("Android", "ANativeWindow_fromSurface returned null.");
        return JNI_FALSE;
    }

    g_app.base_path = jstring_to_std(env, base_path);
    g_app.game_dir = jstring_to_std(env, game_dir);
    if (g_app.game_dir.empty()) {
        g_app.game_dir = "valve";
    }

    if (!g_app.base_path.empty()) {
        std::error_code ec;
        const std::filesystem::path tmp_cache = g_app.base_path / "cache";
        std::filesystem::create_directories(tmp_cache, ec);
        ::setenv("TMPDIR", tmp_cache.c_str(), 1);
    }

    gsr::runtime::EngineConfig config{};
    config.app_name = "GoldSrc Reborn (Android)";
    config.base_path = g_app.base_path;
    config.game_dir = g_app.game_dir;
    config.load_default_testchamber = false;
    config.graphics_backend = gsr::rhi::BackendType::Vulkan;
    config.enable_gpu_validation = false;
    config.surface.window_handle = g_app.native_window;
    config.surface.width = static_cast<gsr::u32>(std::max<jint>(1, width));
    config.surface.height = static_cast<gsr::u32>(std::max<jint>(1, height));

    g_app.engine = std::make_unique<gsr::runtime::Engine>();
    auto res = g_app.engine->initialize(config);
    if (!res) {
        gsr::core::log_error("Android", "Engine initialization failed: " + res.error().message);
        stop_render_loop();
        return JNI_FALSE;
    }
    g_app.engine->set_save_directory(std::filesystem::path(g_app.base_path) / "saves");
    load_android_engine_settings(*g_app.engine, g_app.base_path, g_app.game_dir);
    sync_cached_mod_state_on_render_thread();
    sync_cached_input_cvars_on_render_thread();

    const std::filesystem::path render_base_path = g_app.base_path;
    const std::string render_game_dir = g_app.game_dir;
    g_app.surface_error.store(false, std::memory_order_release);
    g_app.running.store(true, std::memory_order_release);
    g_app.render_thread = std::thread([render_base_path, render_game_dir]() {
        std::vector<ByteBufferPtr> startup_wads;
        std::vector<std::pair<std::string, ByteBufferPtr>> startup_core_assets;
        std::vector<std::pair<std::string, ByteBufferPtr>> startup_map_assets;
        std::vector<std::pair<std::string, bool>> startup_archives;
        {
            std::scoped_lock lock(g_app.asset_cache_mutex);
            startup_wads = g_app.cached_wads;
            startup_archives = g_app.cached_archives;
            startup_core_assets.reserve(g_app.cached_core_assets.size());
            for (const auto& [rel, data] : g_app.cached_core_assets) {
                startup_core_assets.emplace_back(rel, data);
            }
            startup_map_assets.reserve(g_app.cached_map_assets.size());
            for (const auto& [rel, data] : g_app.cached_map_assets) {
                startup_map_assets.emplace_back(rel, data);
            }
            g_app.pending_asset_ops.clear();
        }

        if (g_app.engine) {
            for (const auto& [arc_path, arc_is_zip] : startup_archives) {
                if (!g_app.running.load(std::memory_order_acquire)) break;
                mount_archive_on_render_thread(arc_path, arc_is_zip);
            }
            for (const auto& wad : startup_wads) {
                if (!g_app.running.load(std::memory_order_acquire)) break;
                if (wad && !wad->empty()) {
                    (void)g_app.engine->register_wad_bytes(*wad);
                }
            }
            for (const auto& [rel, data] : startup_core_assets) {
                if (!g_app.running.load(std::memory_order_acquire)) break;
                if (data && !data->empty()) {
                    g_app.engine->register_external_asset(rel, *data);
                }
            }
            for (const auto& [rel, data] : startup_map_assets) {
                if (!g_app.running.load(std::memory_order_acquire)) break;
                if (data && !data->empty()) {
                    g_app.engine->register_external_asset(rel, *data);
                }
            }
            if (g_app.running.load(std::memory_order_acquire)) {
                g_app.engine->refresh_mod_from_assets();
                sync_cached_mod_state_on_render_thread();
                sync_cached_input_cvars_on_render_thread();
            }
        }

        const auto start_time = std::chrono::steady_clock::now();
        auto last_time = start_time;
        auto fps_window = start_time;
        int frames_in_window = 0;

        while (g_app.running.load(std::memory_order_acquire)) {
            const auto now = std::chrono::steady_clock::now();
            const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
            last_time = now;

            bool do_resize = false;
            gsr::u32 rw = 0, rh = 0;
            std::vector<gsr::u8> bsp_to_load;
            std::string bsp_label;
            std::vector<std::string> cmds_to_run;
            std::vector<PendingAssetOp> asset_ops;
            bool do_toggle_buy = false;
            bool voice_ptt = false;
            std::vector<std::vector<gsr::i16>> voice_chunks;
            bool do_toggle_team = false;
            std::vector<int> buy_nums_to_run;
            std::vector<int> team_opts_to_run;
            std::vector<int> slots_to_run;
            std::vector<PendingPointerEvent> pointers_to_run;
            std::vector<PendingKeyEvent> keys_to_run;
            int wheel_delta_to_run = 0;
            int open_options_tab = -1;

            {
                std::scoped_lock lock(g_app.state_mutex, g_app.asset_cache_mutex);
                if (!g_app.pending_asset_ops.empty()) {
                    asset_ops.swap(g_app.pending_asset_ops);
                }
                if (g_app.pending_bsp) {
                    bsp_to_load = std::move(g_app.pending_bsp_bytes);
                    bsp_label = std::move(g_app.pending_bsp_name);
                    g_app.pending_bsp = false;
                }
                if (g_app.resize_pending) {
                    do_resize = true;
                    rw = g_app.pending_w;
                    rh = g_app.pending_h;
                    g_app.resize_pending = false;
                }
                if (!g_app.pending_commands.empty()) {
                    cmds_to_run = std::move(g_app.pending_commands);
                    g_app.pending_commands.clear();
                }
                if (g_app.toggle_buy_menu_pending) {
                    do_toggle_buy = true;
                    g_app.toggle_buy_menu_pending = false;
                }
                voice_ptt = g_app.voice_ptt_active;
                if (!g_app.pending_voice_pcm.empty()) {
                    voice_chunks = std::move(g_app.pending_voice_pcm);
                    g_app.pending_voice_pcm.clear();
                }
                if (g_app.toggle_team_menu_pending) {
                    do_toggle_team = true;
                    g_app.toggle_team_menu_pending = false;
                }
                if (!g_app.pending_buy_numbers.empty()) {
                    buy_nums_to_run = std::move(g_app.pending_buy_numbers);
                    g_app.pending_buy_numbers.clear();
                }
                if (!g_app.pending_team_options.empty()) {
                    team_opts_to_run = std::move(g_app.pending_team_options);
                    g_app.pending_team_options.clear();
                }
                if (!g_app.pending_weapon_slots.empty()) {
                    slots_to_run = std::move(g_app.pending_weapon_slots);
                    g_app.pending_weapon_slots.clear();
                }
                if (!g_app.pending_pointers.empty()) {
                    pointers_to_run = std::move(g_app.pending_pointers);
                    g_app.pending_pointers.clear();
                }
                if (!g_app.pending_keys.empty()) {
                    keys_to_run = std::move(g_app.pending_keys);
                    g_app.pending_keys.clear();
                }
                wheel_delta_to_run = g_app.pending_wheel_delta;
                g_app.pending_wheel_delta = 0;
                open_options_tab = g_app.open_options_tab_pending;
                g_app.open_options_tab_pending = -1;
            }

            apply_asset_ops_on_render_thread(asset_ops);
            if (!g_app.running.load(std::memory_order_acquire)) break;

            if (do_resize && g_app.engine) {
                g_app.engine->resize(rw, rh);
            }

            if (g_app.engine && !cmds_to_run.empty()) {
                for (const auto& c : cmds_to_run) {
                    g_app.engine->execute_command(c);
                }
                sync_cached_input_cvars_on_render_thread();
                sync_cached_mod_state_on_render_thread();
                save_android_engine_settings(*g_app.engine, render_base_path, render_game_dir);
            }

            if (g_app.engine) {
                const bool had_vgui_before_input = g_app.engine->is_any_vgui_dialog_open();

                if (open_options_tab >= 0) {
                    g_app.engine->open_options_dialog(open_options_tab);
                }
                if (do_toggle_buy) {
                    g_app.engine->toggle_buy_menu();
                }
                if (do_toggle_team) {
                    g_app.engine->toggle_team_menu();
                }
                g_app.engine->set_voice_push_to_talk(voice_ptt);
                for (const auto& chunk : voice_chunks) {
                    g_app.engine->push_local_voice_pcm(chunk);
                }
                for (int num : buy_nums_to_run) {
                    (void)g_app.engine->buy_menu_select_number(num);
                }
                for (int opt : team_opts_to_run) {
                    g_app.engine->team_menu_select(opt);
                }
                for (int slot : slots_to_run) {
                    if (slot < 1 || slot > 9) continue;
                    if (g_app.engine->is_radio_menu_open()) {
                        (void)g_app.engine->radio_menu_select(slot);
                    } else if (g_app.engine->is_class_menu_open()) {
                        g_app.engine->class_menu_select(slot);
                    } else if (g_app.engine->is_buy_menu_open()) {
                        (void)g_app.engine->buy_menu_select_number(slot);
                    } else if (g_app.engine->is_team_menu_open()) {
                        g_app.engine->team_menu_select(slot);
                    } else if (slot <= 5) {
                        g_app.engine->select_weapon_slot(static_cast<gsr::u8>(slot));
                    }
                }

                dispatch_pointer_events(*g_app.engine, pointers_to_run);
                dispatch_wheel_delta(*g_app.engine, wheel_delta_to_run);
                dispatch_key_events(*g_app.engine, keys_to_run);

                if (had_vgui_before_input || !pointers_to_run.empty() || !keys_to_run.empty()) {
                    sync_cached_input_cvars_on_render_thread();
                    if (had_vgui_before_input && !g_app.engine->is_any_vgui_dialog_open()) {
                        save_android_engine_settings(*g_app.engine, render_base_path, render_game_dir);
                    }
                }
            }

            if (!bsp_to_load.empty() && g_app.engine) {
                if (is_cstrike_map_label(bsp_label)) {
                    g_app.engine->refresh_mod_from_assets();
                    sync_cached_mod_state_on_render_thread();
                }
                const std::vector<std::filesystem::path> wad_dirs = {
                    render_base_path / render_game_dir,
                    render_base_path / "valve",
                    render_base_path / "cstrike",
                    render_base_path
                };
                auto load_res = g_app.engine->load_bsp_memory(bsp_to_load, wad_dirs, bsp_label);
                if (load_res) {
                    sync_cached_mod_state_on_render_thread();
                    std::scoped_lock lock(g_app.state_mutex);
                    g_app.camera_yaw = load_res.value().spawn_yaw_radians;
                    g_app.camera_pitch = 0.0f;
                    if (g_app.noclip_enabled) {
                        g_app.noclip_dirty = true;
                    }
                } else {
                    gsr::core::log_error("Android", "Failed to load BSP: " + load_res.error().message);
                }
            }

            const bool ui_blocking_input =
                g_app.engine &&
                (g_app.engine->is_any_vgui_dialog_open() ||
                 g_app.engine->is_gameplay_overlay_open() ||
                 g_app.engine->is_console_overlay_open());

            gsr::physics::MoveCommand cmd{};
            gsr::rhi::FrameInput frame{};
            int weapon_cycle_delta = 0;
            bool apply_noclip = false;
            bool noclip_val = false;
            bool apply_fullbright = false;
            bool fullbright_val = false;
            {
                std::scoped_lock lock(g_app.state_mutex);
                if (!ui_blocking_input) {
                    cmd.forward = g_app.move_forward;
                    cmd.right = g_app.move_strafe;
                    cmd.up = g_app.jump_pressed ? 1.0f : (g_app.crouch_enabled ? -1.0f : 0.0f);
                    cmd.jump = g_app.jump_pressed;
                    cmd.crouch = g_app.crouch_enabled;
                    cmd.sprint = g_app.sprint_enabled;
                    cmd.use = g_app.use_pressed;
                    cmd.fire = g_app.fire_pressed;
                    cmd.alt_fire = g_app.alt_fire_pressed;
                    cmd.reload = g_app.reload_pending;
                }
                g_app.reload_pending = false;
                cmd.yaw = g_app.camera_yaw;
                cmd.pitch = g_app.camera_pitch;

                if (g_app.weapon_cycle_delta != 0) {
                    weapon_cycle_delta = g_app.weapon_cycle_delta;
                    g_app.weapon_cycle_delta = 0;
                }
                if (g_app.noclip_dirty) {
                    apply_noclip = true;
                    noclip_val = g_app.noclip_enabled;
                    g_app.noclip_dirty = false;
                }
                if (g_app.fullbright_dirty) {
                    apply_fullbright = true;
                    fullbright_val = g_app.fullbright;
                    g_app.fullbright_dirty = false;
                }

                frame.camera_yaw = g_app.camera_yaw;
                frame.camera_pitch = g_app.camera_pitch;
            }

            if (g_app.engine) {
                if (weapon_cycle_delta != 0 && !ui_blocking_input) {
                    g_app.engine->cycle_weapon(weapon_cycle_delta);
                }
                if (apply_noclip) {
                    g_app.engine->set_noclip(noclip_val);
                }
                if (apply_fullbright) {
                    g_app.engine->console().set_cvar("r_fullbright", fullbright_val ? "1" : "0");
                }

                g_app.engine->step_frame(cmd, dt, false);
                if (g_app.engine->has_loaded_world()) {
                    gsr::f32 ry = 0.0f, rp = 0.0f;
                    if (g_app.engine->take_restored_view_angles(ry, rp)) {
                        std::scoped_lock lk(g_app.state_mutex);
                        g_app.camera_yaw = ry;
                        g_app.camera_pitch = rp;
                        frame.camera_yaw = ry;
                        frame.camera_pitch = rp;
                    }
                }
                {
                    const gsr::f32 look_scale = g_app.engine->look_scale();
                    std::scoped_lock lk(g_app.state_mutex);
                    g_app.cached_look_scale = look_scale;
                }
                frame.use_free_camera = g_app.engine->has_loaded_world();
                frame.camera_position = g_app.engine->player().eye_position_yup();
                g_app.current_speed_ups.store(
                    static_cast<int>(std::round(g_app.engine->player().horizontal_speed_ups())),
                    std::memory_order_relaxed
                );
                g_app.has_nearby_usable.store(
                    g_app.engine->world_sim().has_nearby_usable(),
                    std::memory_order_relaxed
                );
                g_app.buy_menu_open_cache.store(
                    g_app.engine->is_buy_menu_open(),
                    std::memory_order_relaxed
                );
                g_app.team_menu_open_cache.store(
                    g_app.engine->is_team_menu_open(),
                    std::memory_order_relaxed
                );
                g_app.engine_ui_open_cache.store(
                    g_app.engine->is_any_vgui_dialog_open() ||
                        g_app.engine->is_gameplay_overlay_open() ||
                        g_app.engine->is_console_overlay_open(),
                    std::memory_order_relaxed
                );

                std::string chg = g_app.engine->consume_external_changelevel();
                std::string mp_st = g_app.engine->multiplayer_status_summary();
                std::string lan_rows = format_lan_servers_rows(*g_app.engine);
                {
                    std::scoped_lock lock(g_app.state_mutex);
                    g_app.mp_status_cache = std::move(mp_st);
                    g_app.lan_servers_cache = std::move(lan_rows);
                    if (!chg.empty()) {
                        g_app.pending_changelevel_out = std::move(chg);
                    }
                }
            }

            frame.time_seconds = std::chrono::duration<float>(now - start_time).count();

            if (!g_app.engine || !g_app.engine->render_frame(frame)) {
                gsr::core::log_error("Android", "Vulkan render_frame returned false; stopping loop.");
                g_app.surface_error.store(true, std::memory_order_release);
                g_app.running.store(false, std::memory_order_release);
                {
                    std::scoped_lock lock(g_app.state_mutex);
                    g_app.move_forward = 0.0f;
                    g_app.move_strafe = 0.0f;
                    g_app.jump_pressed = false;
                    g_app.use_pressed = false;
                    g_app.fire_pressed = false;
                    g_app.alt_fire_pressed = false;
                    g_app.resize_pending = false;
                }
                break;
            }
            const float fps_cap = g_app.engine->console().get_float("fps_max", 0.0f);
            if (fps_cap >= 10.0f) {
                const auto target = std::chrono::duration<double>(1.0 / static_cast<double>(fps_cap));
                const auto elapsed = std::chrono::steady_clock::now() - now;
                if (elapsed < target) {
                    const auto rem = target - elapsed;
                    if (rem > std::chrono::milliseconds(2)) {
                        std::this_thread::sleep_for(rem - std::chrono::milliseconds(1));
                    }
                    while (std::chrono::steady_clock::now() - now < target) {
                        std::this_thread::yield();
                    }
                }
            }

            ++frames_in_window;
            const float win_s = std::chrono::duration<float>(now - fps_window).count();
            if (win_s >= 0.4f) {
                g_app.current_fps.store(
                    static_cast<int>(std::round(static_cast<float>(frames_in_window) / win_s)),
                    std::memory_order_relaxed
                );
                frames_in_window = 0;
                fps_window = now;
            }
        }
    });

    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeResize(JNIEnv*, jobject, jint width, jint height) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.pending_w = static_cast<gsr::u32>(std::max<jint>(1, width));
    g_app.pending_h = static_cast<gsr::u32>(std::max<jint>(1, height));
    g_app.resize_pending = true;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeOnTouchDrag(JNIEnv*, jobject, jfloat dx, jfloat dy) {
    if (g_app.engine_ui_open_cache.load(std::memory_order_relaxed)) {
        return;
    }
    std::scoped_lock lock(g_app.state_mutex);
    const gsr::f32 sens = g_app.cached_sensitivity * g_app.cached_look_scale;
    const gsr::f32 inv_y = g_app.cached_invert_y ? -1.0f : 1.0f;
    g_app.camera_yaw += dx * 0.005f * sens;
    g_app.camera_pitch = std::clamp(g_app.camera_pitch - dy * 0.005f * sens * inv_y, -1.50f, 1.50f);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeOnPointerEvent(
    JNIEnv*,
    jobject,
    jint action,
    jfloat norm_x,
    jfloat norm_y
) {
    std::scoped_lock lock(g_app.state_mutex);
    if (g_app.pending_pointers.size() < 64u) {
        g_app.pending_pointers.push_back(PendingPointerEvent{
            static_cast<int>(action),
            static_cast<gsr::f32>(norm_x),
            static_cast<gsr::f32>(norm_y)
        });
    }
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeOnMouseWheel(JNIEnv*, jobject, jint delta) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.pending_wheel_delta += static_cast<int>(delta);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeHandleKeyEvent(
    JNIEnv* env,
    jobject,
    jstring key_name,
    jboolean down
) {
    std::string key = jstring_to_std(env, key_name);
    if (key.empty()) return;
    std::scoped_lock lock(g_app.state_mutex);
    if (g_app.pending_keys.size() < 64u) {
        g_app.pending_keys.push_back(PendingKeyEvent{std::move(key), down == JNI_TRUE});
    }
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeOpenOptionsDialog(JNIEnv*, jobject, jint tab) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.open_options_tab_pending = std::clamp(static_cast<int>(tab), 0, 5);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSelectWeaponSlot(JNIEnv*, jobject, jint slot) {
    std::scoped_lock lock(g_app.state_mutex);
    if (g_app.pending_weapon_slots.size() < 16u) {
        g_app.pending_weapon_slots.push_back(static_cast<int>(slot));
    }
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeIsEngineUiOpen(JNIEnv*, jobject) {
    return g_app.engine_ui_open_cache.load(std::memory_order_relaxed) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeIsRayTracingSupported(JNIEnv*, jobject) {
    return g_app.rt_supported_cache.load(std::memory_order_relaxed) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeGetGpuName(JNIEnv* env, jobject) {
    std::string copy;
    {
        std::scoped_lock lock(g_app.state_mutex);
        copy = g_app.gpu_name_cache;
    }
    const std::string safe = sanitize_modified_utf8(copy);
    return env->NewStringUTF(safe.c_str());
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeMountArchivePath(
    JNIEnv* env,
    jobject,
    jstring archive_path,
    jboolean is_zip
) {
    std::string path = jstring_to_std(env, archive_path);
    if (path.empty()) return;
    const bool zip_flag = (is_zip == JNI_TRUE);
    std::scoped_lock lock(g_app.asset_cache_mutex);
    bool already_cached = false;
    for (const auto& [existing_p, existing_z] : g_app.cached_archives) {
        if (existing_p == path && existing_z == zip_flag) {
            already_cached = true;
            break;
        }
    }
    if (!already_cached) {
        g_app.cached_archives.emplace_back(path, zip_flag);
    }
    PendingAssetOp op{};
    op.kind = AssetOpKind::MountArchive;
    op.key = std::move(path);
    op.is_zip = zip_flag;
    g_app.pending_asset_ops.push_back(std::move(op));
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetMoveInput(JNIEnv*, jobject, jfloat forward, jfloat strafe) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.move_forward = std::clamp(forward, -1.0f, 1.0f);
    g_app.move_strafe = std::clamp(strafe, -1.0f, 1.0f);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetJump(JNIEnv*, jobject, jboolean pressed) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.jump_pressed = (pressed == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetUse(JNIEnv*, jobject, jboolean pressed) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.use_pressed = (pressed == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetFire(JNIEnv*, jobject, jboolean pressed) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.fire_pressed = (pressed == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeTriggerReload(JNIEnv*, jobject) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.reload_pending = true;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeCycleWeapon(JNIEnv*, jobject) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.weapon_cycle_delta += 1;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetAltFire(JNIEnv*, jobject, jboolean pressed) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.alt_fire_pressed = (pressed == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetSprint(JNIEnv*, jobject, jboolean enabled) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.sprint_enabled = (enabled == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetCrouch(JNIEnv*, jobject, jboolean enabled) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.crouch_enabled = (enabled == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetNoclip(JNIEnv*, jobject, jboolean enabled) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.noclip_enabled = (enabled == JNI_TRUE);
    g_app.noclip_dirty = true;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetFullbright(JNIEnv*, jobject, jboolean enabled) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.fullbright = (enabled == JNI_TRUE);
    g_app.fullbright_dirty = true;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeExecuteCommand(JNIEnv* env, jobject, jstring command) {
    std::string cmd = jstring_to_std(env, command);
    if (cmd.empty()) return;
    std::scoped_lock lock(g_app.state_mutex);
    g_app.pending_commands.push_back(std::move(cmd));
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeRefreshMod(JNIEnv*, jobject) {
    std::scoped_lock lock(g_app.asset_cache_mutex);
    PendingAssetOp op{};
    op.kind = AssetOpKind::RefreshMod;
    g_app.pending_asset_ops.push_back(std::move(op));
}

JNIEXPORT jstring JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeGetModTitle(JNIEnv* env, jobject) {
    std::string copy;
    {
        std::scoped_lock lock(g_app.state_mutex);
        copy = g_app.mod_title_cache;
    }
    const std::string safe = sanitize_modified_utf8(copy);
    return env->NewStringUTF(safe.c_str());
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeIsCounterStrike(JNIEnv*, jobject) {
    return g_app.is_counter_strike_cache.load(std::memory_order_relaxed) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetVoicePtt(JNIEnv*, jobject, jboolean active) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.voice_ptt_active = (active == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativePushVoicePcm(JNIEnv* env, jobject, jshortArray samples) {
    if (!samples) return;
    const jsize n = env->GetArrayLength(samples);
    constexpr jsize kMaxVoicePcmSamples = 16384;
    if (n <= 0 || n > kMaxVoicePcmSamples) return;
    std::vector<gsr::i16> pcm(static_cast<std::size_t>(n));
    env->GetShortArrayRegion(samples, 0, n, reinterpret_cast<jshort*>(pcm.data()));
    std::scoped_lock lock(g_app.state_mutex);
    if (g_app.pending_voice_pcm.size() < 32u) {
        g_app.pending_voice_pcm.push_back(std::move(pcm));
    }
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeToggleBuyMenu(JNIEnv*, jobject) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.toggle_buy_menu_pending = true;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeBuyMenuNumber(JNIEnv*, jobject, jint num) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.pending_buy_numbers.push_back(static_cast<int>(num));
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeToggleTeamMenu(JNIEnv*, jobject) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.toggle_team_menu_pending = true;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeTeamMenuSelect(JNIEnv*, jobject, jint opt) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.pending_team_options.push_back(static_cast<int>(opt));
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeIsBuyMenuOpen(JNIEnv*, jobject) {
    return g_app.buy_menu_open_cache.load(std::memory_order_relaxed) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeIsTeamMenuOpen(JNIEnv*, jobject) {
    return g_app.team_menu_open_cache.load(std::memory_order_relaxed) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeRegisterWadBytes(JNIEnv* env, jobject, jbyteArray bytes) {
    if (bytes == nullptr) return 0;
    const jsize len = env->GetArrayLength(bytes);
    if (len <= 12) return 0;
    const std::size_t byte_size = static_cast<std::size_t>(len);
    if (byte_size > kMaxSingleWadBytes) {
        gsr::core::log_warn("Android", "WAD exceeds single-file byte limit; skipping.");
        return 0;
    }

    std::vector<gsr::u8> copy(byte_size);
    env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(copy.data()));

    gsr::u32 added = 0;
    if (auto dir_res = gsr::formats::parse_wad3_directory(copy); dir_res) {
        for (const auto& e : dir_res.value().entries) {
            if (e.type == gsr::formats::kWad3TypeMiptex && e.compression == 0) {
                ++added;
            }
        }
    }
    if (added == 0) return 0;

    auto shared_wad = std::make_shared<std::vector<gsr::u8>>(std::move(copy));
    {
        std::scoped_lock lock(g_app.asset_cache_mutex);
        if (g_app.cached_wad_bytes > kMaxCachedWadBytes ||
            byte_size > kMaxCachedWadBytes - g_app.cached_wad_bytes) {
            gsr::core::log_warn("Android", "WAD cache byte budget exceeded; skipping WAD.");
            return 0;
        }
        g_app.cached_wad_bytes += byte_size;
        g_app.cached_wads.push_back(shared_wad);

        PendingAssetOp op{};
        op.kind = AssetOpKind::RegisterWad;
        op.data = std::move(shared_wad);
        g_app.pending_asset_ops.push_back(std::move(op));
    }
    return static_cast<jint>(added);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeRegisterExternalAsset(
    JNIEnv* env,
    jobject,
    jstring rel_path,
    jbyteArray bytes,
    jboolean is_core
) {
    if (bytes == nullptr) return;
    const jsize len = env->GetArrayLength(bytes);
    if (len <= 0) return;
    const std::size_t byte_size = static_cast<std::size_t>(len);
    if (byte_size > kMaxSingleAssetBytes) return;

    std::string key = normalize_rel_key(jstring_to_std(env, rel_path));
    if (key.empty()) return;

    std::vector<gsr::u8> copy(byte_size);
    env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(copy.data()));
    auto shared_data = std::make_shared<std::vector<gsr::u8>>(std::move(copy));

    if (key == "liblist.gam") {
        const std::string_view ltxt(reinterpret_cast<const char*>(shared_data->data()), shared_data->size());
        const auto manifest = gsr::formats::parse_liblist_gam(ltxt, "valve");
        const std::string title = manifest.game_title.empty() ? std::string("Half-Life") : manifest.game_title;
        const bool is_cs = (manifest.kind == gsr::formats::ModKind::CounterStrike);
        g_app.is_counter_strike_cache.store(is_cs, std::memory_order_relaxed);
        std::scoped_lock lock(g_app.state_mutex);
        g_app.mod_title_cache = title;
    } else if (key == "models/v_ak47.mdl" || key == "models/v_m4a1.mdl" ||
               key == "models/v_awp.mdl" || key == "models/v_deagle.mdl") {
        if (!g_app.is_counter_strike_cache.load(std::memory_order_relaxed)) {
            std::scoped_lock lock(g_app.state_mutex);
            if (g_app.mod_title_cache == "Half-Life") {
                g_app.mod_title_cache = "Counter-Strike";
                g_app.is_counter_strike_cache.store(true, std::memory_order_relaxed);
            }
        }
    }

    std::scoped_lock lock(g_app.asset_cache_mutex);
    if (is_core == JNI_TRUE) {
        if (auto map_it = g_app.cached_map_assets.find(key); map_it != g_app.cached_map_assets.end()) {
            if (map_it->second) {
                g_app.cached_map_bytes -= std::min(g_app.cached_map_bytes, map_it->second->size());
            }
            g_app.cached_map_assets.erase(map_it);
        }
        std::size_t existing_size = 0;
        if (auto it = g_app.cached_core_assets.find(key); it != g_app.cached_core_assets.end() && it->second) {
            existing_size = it->second->size();
        }
        const std::size_t base_bytes = g_app.cached_core_bytes - std::min(g_app.cached_core_bytes, existing_size);
        if (base_bytes > kMaxCoreAssetBytes || byte_size > kMaxCoreAssetBytes - base_bytes) {
            gsr::core::log_warn("Android", "Core asset cache budget exceeded; skipping: " + key);
            return;
        }
        g_app.cached_core_bytes = base_bytes + byte_size;
        g_app.cached_core_assets[key] = shared_data;
    } else {
        if (g_app.cached_core_assets.find(key) != g_app.cached_core_assets.end()) {
            return;
        }
        std::size_t existing_size = 0;
        if (auto it = g_app.cached_map_assets.find(key); it != g_app.cached_map_assets.end() && it->second) {
            existing_size = it->second->size();
        }
        const std::size_t base_bytes = g_app.cached_map_bytes - std::min(g_app.cached_map_bytes, existing_size);
        if (base_bytes > kMaxMapAssetBytes || byte_size > kMaxMapAssetBytes - base_bytes) {
            gsr::core::log_warn("Android", "Per-map asset cache budget exceeded; skipping: " + key);
            return;
        }
        g_app.cached_map_bytes = base_bytes + byte_size;
        g_app.cached_map_assets[key] = shared_data;
    }

    PendingAssetOp op{};
    op.kind = AssetOpKind::RegisterAsset;
    op.key = std::move(key);
    op.data = std::move(shared_data);
    g_app.pending_asset_ops.push_back(std::move(op));
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeClearRegisteredAssets(JNIEnv*, jobject) {
    std::scoped_lock lock(g_app.state_mutex, g_app.asset_cache_mutex);
    g_app.pending_bsp = false;
    g_app.pending_bsp_bytes.clear();
    g_app.pending_bsp_name.clear();
    g_app.cached_wads.clear();
    g_app.cached_wad_bytes = 0;
    g_app.cached_core_assets.clear();
    g_app.cached_core_bytes = 0;
    g_app.cached_map_assets.clear();
    g_app.cached_map_bytes = 0;
    g_app.cached_archives.clear();
    g_app.pending_asset_ops.clear();
    g_app.mod_title_cache = "Half-Life";
    g_app.is_counter_strike_cache.store(false, std::memory_order_relaxed);
    g_app.buy_menu_open_cache.store(false, std::memory_order_relaxed);
    g_app.team_menu_open_cache.store(false, std::memory_order_relaxed);
    g_app.engine_ui_open_cache.store(false, std::memory_order_relaxed);

    PendingAssetOp op{};
    op.kind = AssetOpKind::ClearAll;
    g_app.pending_asset_ops.push_back(std::move(op));
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeClearMapAssets(JNIEnv*, jobject) {
    std::scoped_lock lock(g_app.state_mutex, g_app.asset_cache_mutex);
    if (g_app.cached_map_assets.empty()) {
        return;
    }

    std::vector<std::string> evicted_keys;
    evicted_keys.reserve(g_app.cached_map_assets.size());
    for (const auto& entry : g_app.cached_map_assets) {
        evicted_keys.push_back(entry.first);
    }
    g_app.cached_map_assets.clear();
    g_app.cached_map_bytes = 0;

    PendingAssetOp op{};
    op.kind = AssetOpKind::ClearMapAssets;
    op.keys_to_remove = std::move(evicted_keys);
    g_app.pending_asset_ops.push_back(std::move(op));
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeLoadBspBytes(JNIEnv* env, jobject, jbyteArray bytes, jstring name) {
    if (bytes == nullptr) return JNI_FALSE;
    const jsize len = env->GetArrayLength(bytes);
    if (len < 124 || static_cast<std::size_t>(len) > kMaxBspBytes) return JNI_FALSE;

    std::vector<gsr::u8> copy(static_cast<std::size_t>(len));
    env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(copy.data()));

    gsr::i32 version = 0;
    std::memcpy(&version, copy.data(), sizeof(gsr::i32));
    if (version != 30) return JNI_FALSE;

    std::string bsp_name = jstring_to_std(env, name);
    {
        std::scoped_lock lock(g_app.state_mutex, g_app.asset_cache_mutex);
        g_app.pending_bsp_bytes = std::move(copy);
        g_app.pending_bsp_name = std::move(bsp_name);
        g_app.pending_bsp = true;
    }
    return JNI_TRUE;
}

JNIEXPORT jstring JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeConsumeChangelevelRequest(JNIEnv* env, jobject) {
    std::string out;
    {
        std::scoped_lock lock(g_app.state_mutex);
        out = std::move(g_app.pending_changelevel_out);
        g_app.pending_changelevel_out.clear();
    }
    const std::string safe = sanitize_modified_utf8(out);
    return env->NewStringUTF(safe.c_str());
}

JNIEXPORT jint JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeGetFps(JNIEnv*, jobject) {
    return g_app.current_fps.load(std::memory_order_relaxed);
}

JNIEXPORT jint JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeGetSpeedUps(JNIEnv*, jobject) {
    return g_app.current_speed_ups.load(std::memory_order_relaxed);
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeHasNearbyUsable(JNIEnv*, jobject) {
    return g_app.has_nearby_usable.load(std::memory_order_relaxed) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeGetMpStatus(JNIEnv* env, jobject) {
    std::string copy;
    {
        std::scoped_lock lock(g_app.state_mutex);
        copy = g_app.mp_status_cache;
    }
    const std::string safe = sanitize_modified_utf8(copy);
    return env->NewStringUTF(safe.c_str());
}

JNIEXPORT jstring JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeGetLanServers(JNIEnv* env, jobject) {
    std::string copy;
    {
        std::scoped_lock lock(g_app.state_mutex);
        copy = g_app.lan_servers_cache;
    }
    const std::string safe = sanitize_modified_utf8(copy);
    return env->NewStringUTF(safe.c_str());
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeStop(JNIEnv*, jobject) {
    std::scoped_lock lifecycle_lock(g_app.lifecycle_mutex);
    stop_render_loop();
}

} // extern "C"
