#pragma once

#include "gsr/audio/audio_capture.hpp"
#include "gsr/audio/audio_engine.hpp"
#include "gsr/compat/client_bridge.hpp"
#include "gsr/compat/server_bridge.hpp"
#include "gsr/core/cvar.hpp"
#include "gsr/core/job_system.hpp"
#include "gsr/core/types.hpp"
#include "gsr/core/vfs.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/goldsrc_aux.hpp"
#include "gsr/formats/mdl10.hpp"
#include "gsr/formats/wad3.hpp"
#include "gsr/net/client.hpp"
#include "gsr/net/invite_code.hpp"
#include "gsr/net/server_list_store.hpp"
#include "gsr/runtime/engine_ffi.h"
#include "gsr/runtime/npc_animation.hpp"
#include "gsr/ui/multiplayer_dialogs.hpp"
#include "gsr/ui/vgui_options_menus.hpp"
#include "gsr/net/server.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"
#include "gsr/physics/sv_physics.hpp"
#include "gsr/rhi/rhi_device.hpp"
#include "gsr/ui/hud_renderer.hpp"
#include "gsr/formats/mod_manifest.hpp"
#include "gsr/formats/vgui_resources.hpp"
#include "gsr/world/cs_match.hpp"
#include "gsr/world/mod_weapons.hpp"
#include "gsr/world/weapons.hpp"
#include "gsr/world/world_simulation.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gsr::runtime {

struct EngineConfig {
    std::string app_name = "GoldSrc Reborn";
    std::string game_dir = "valve";
    std::filesystem::path base_path = ".";
    std::filesystem::path initial_map_path;
    std::filesystem::path server_library_path;
    std::filesystem::path client_library_path;
    std::vector<std::string> pre_world_commands; // Applied before initial_map_path loads (e.g. r_hd_textures, hd_pack)
    bool load_default_testchamber = false;
    rhi::BackendType graphics_backend = rhi::BackendType::Auto;
    bool enable_gpu_validation = true;
    bool enable_audio = true;
    bool unattended = false; // For bots and tools: no automatic saves, and the training does not end in the menu
    rhi::NativeSurfaceDesc surface{};
};

// A text of `titles.txt` on the screen, such as the name of a chapter.
struct ScreenTitle {
    formats::TitleMessageDef def;
    f32 age = 0.0f;
};

struct InstalledModInfo {
    std::string dir_name;
    std::string display_name;
    std::filesystem::path folder_path;
    std::size_t map_count = 0;
};

enum class AiStudioCamMode : u8 {
    Player = 0,
    BotFirstPerson = 1,
    BotChase = 2,
    FreeCam = 3
};

enum class SpectatorCamMode : u8 {
    FirstPerson = 0,
    ThirdPerson = 1,
    FreeLook = 2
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
    u32 sprite_count = 0;
    u32 interactive_entity_count = 0;
    bool has_collision = false;
    bool has_pvs = false;
    bool has_custom_skybox = false;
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

    // Mounts a Half-Life /valve/ (or parent Half-Life install) folder and scans maps/*.bsp.
    u32 set_game_folder(const std::filesystem::path& folder_path);
    // Mounts an external .zip / .pk3 HD texture pack at high priority (persists across set_game_folder).
    bool mount_hd_pack(const std::filesystem::path& zip_path);
    [[nodiscard]] const std::filesystem::path& game_folder_path() const noexcept { return game_folder_path_; }
    [[nodiscard]] const std::vector<std::filesystem::path>& discovered_maps() const noexcept { return discovered_maps_; }
    [[nodiscard]] Result<LoadedWorldInfo> start_new_game();
    [[nodiscard]] Result<LoadedWorldInfo> start_hazard_course();
    [[nodiscard]] std::string consume_external_changelevel();
    void set_main_menu_state(ui::MainMenuState menu);
    [[nodiscard]] const ui::MainMenuState& main_menu_state() const noexcept { return main_menu_state_; }

    // Classic CS 1.6 VGUI2 Create Server & Server Browser Dialogs (with Stateless Room Codes)
    [[nodiscard]] ui::CreateServerDialogState& create_server_dialog() noexcept { return create_server_dialog_; }
    [[nodiscard]] const ui::CreateServerDialogState& create_server_dialog() const noexcept { return create_server_dialog_; }
    [[nodiscard]] ui::ServerBrowserDialogState& server_browser_dialog() noexcept { return server_browser_dialog_; }
    [[nodiscard]] const ui::ServerBrowserDialogState& server_browser_dialog() const noexcept { return server_browser_dialog_; }
    void open_create_server_dialog();
    void open_server_browser_dialog(int initial_tab = 3);
    void open_join_room_code_dialog();
    void refresh_server_browser_rows();
    [[nodiscard]] bool is_any_vgui_dialog_open() const noexcept;
    bool handle_vgui_dialog_click(f32 mx, f32 my, bool& out_started_game, std::string& out_clipboard_text);
    bool handle_vgui_dialog_mouse_move(f32 mx, f32 my) noexcept;
    bool handle_vgui_dialog_mouse_up() noexcept;
    bool handle_vgui_dialog_wheel(int delta) noexcept;
    bool handle_vgui_dialog_bind_capture(std::string_view key_name);
    bool handle_vgui_dialog_char(char ch);
    bool handle_vgui_dialog_key(bool is_escape, bool is_enter, bool is_backspace,
                                bool is_f1, bool is_f2, bool& out_started_game);

    // v0.10.4 Batch 5: VGUI2 Multi-Tab Options, Server/Map MOTD, CS Class Select, CS Radio, FastSwitch & Sentences
    [[nodiscard]] ui::OptionsDialogState& options_dialog() noexcept { return options_dialog_; }
    [[nodiscard]] const ui::OptionsDialogState& options_dialog() const noexcept { return options_dialog_; }
    [[nodiscard]] ui::MotdDialogState& motd_dialog() noexcept { return motd_dialog_; }
    [[nodiscard]] const ui::MotdDialogState& motd_dialog() const noexcept { return motd_dialog_; }
    void open_options_dialog(int initial_tab = 0);
    void apply_options_dialog_to_cvars();
    void adjust_options_dialog_row(int row_idx, int delta);
    void set_options_dialog_slider(int row_idx, f32 norm) noexcept;
    void select_options_dialog_dropdown_item(int row_idx, int option_idx);
    void sync_options_keybinds();
    void open_motd_dialog();
    void close_motd_dialog() noexcept { motd_dialog_.visible = false; }
    void load_map_motd(std::string_view map_stem);
    [[nodiscard]] bool is_class_menu_open() const noexcept { return class_menu_open_; }
    [[nodiscard]] int active_class_menu_selection() const noexcept { return class_menu_selected_; }
    [[nodiscard]] u8 cs_player_class() const noexcept { return cs_player_class_; }
    void open_class_menu() noexcept;
    void class_menu_move(int delta) noexcept;
    void class_menu_select(int option);
    void class_menu_close() noexcept { class_menu_open_ = false; }
    [[nodiscard]] bool is_radio_menu_open() const noexcept { return radio_menu_page_ >= 1 && radio_menu_page_ <= 3; }
    [[nodiscard]] int active_radio_menu_page() const noexcept { return radio_menu_page_; }
    [[nodiscard]] int active_radio_menu_selection() const noexcept { return radio_menu_selected_; }
    void toggle_radio_menu(int page) noexcept;
    void radio_menu_move(int delta) noexcept;
    bool radio_menu_select(int num);
    void radio_menu_close() noexcept { radio_menu_page_ = 0; }
    [[nodiscard]] bool is_fastswitch_preview_open() const noexcept { return fastswitch_preview_open_; }
    [[nodiscard]] int fastswitch_preview_bucket() const noexcept { return fastswitch_bucket_; }
    [[nodiscard]] int fastswitch_preview_item() const noexcept { return fastswitch_item_; }
    void handle_fastswitch_slot_key(u8 slot_num);
    void cycle_fastswitch_preview(int direction);
    bool confirm_fastswitch_preview();
    void cancel_fastswitch_preview() noexcept;
    void console_scroll(int delta_lines) noexcept;
    void console_reset_scroll() noexcept { console_scroll_offset_ = 0; }
    [[nodiscard]] int console_scroll_offset() const noexcept { return console_scroll_offset_; }
    [[nodiscard]] std::string compute_console_autocomplete_hint() const;

    struct SentenceToken {
        std::string clip_path;
        f32 pitch = 1.0f;
        f32 volume = 1.0f;
        f32 start_frac = 0.0f;
        f32 end_frac = 1.0f;
        f32 time_compress = 0.0f;
        f32 pause_after_s = 0.0f;
        bool pause_only = false;
    };
    [[nodiscard]] static std::vector<SentenceToken> parse_goldsrc_sentence_tokens(std::string_view rhs);
    void load_sentences_from_text(std::string_view text);
    bool enqueue_sentence_or_vox(std::string_view phrase, Vec3 pos_yup, f32 volume, bool spatial, i32 entity_id = 0);

    // Registers external WAD3 or relative game assets (gfx/env/*.tga, models/*.mdl, sprites/*.spr)
    // e.g. from Android SAF Game Folder picker.
    u32 register_wad_bytes(std::span<const u8> wad_bytes);
    void register_external_asset(std::string relative_path, std::vector<u8> bytes);
    void unregister_external_asset(std::string_view relative_path);
    void clear_registered_assets();

    [[nodiscard]] Result<bool> load_server_library(const std::filesystem::path& library_path);
    [[nodiscard]] Result<bool> load_client_library(const std::filesystem::path& library_path);
    [[nodiscard]] compat::ServerBridge& server_bridge() noexcept { return server_bridge_; }
    [[nodiscard]] compat::ClientBridge& client_bridge() noexcept { return client_bridge_; }
    [[nodiscard]] ui::HudRenderer& hud() noexcept { return hud_; }

    void toggle_console_overlay();
    [[nodiscard]] bool is_console_key(std::string_view key_name) const;
    [[nodiscard]] bool is_console_overlay_open() const noexcept { return console_overlay_open_; }
    void console_append_char(char c);
    void console_backspace();
    void console_submit_input();
    void console_clear_input();
    [[nodiscard]] const std::string& console_input() const noexcept { return console_input_; }

    bool execute_command(std::string_view line);
    [[nodiscard]] core::Console& console() noexcept { return console_; }
    [[nodiscard]] const core::Console& console() const noexcept { return console_; }

    // GoldSrc Keybinding & +/- Hold Action System (v0.10.4)
    void reset_default_key_binds();
    void bind_key(std::string_view key_name, std::string_view command);
    bool unbind_key(std::string_view key_name);
    void unbind_all_keys();
    [[nodiscard]] std::string get_key_binding(std::string_view key_name) const;
    [[nodiscard]] std::string serialize_key_bindings() const;
    [[nodiscard]] std::string serialize_config_cfg() const;
    bool handle_key_event(std::string_view key_name, bool pressed);
    bool handle_mouse_wheel(int delta);
    void clear_held_key_binds() noexcept;
    bool take_bound_view_angle_delta(f32& out_dyaw_rad, f32& out_dpitch_rad) noexcept;
    void console_autocomplete_input();
    void console_history_navigate(int delta);

    void step_player(const physics::MoveCommand& cmd, f32 dt);
    // Field of view of the scope in degrees, 0 without zoom
    [[nodiscard]] f32 active_zoom_fov() const noexcept;
    // Factor for mouse and touch: zoomed in, the view turns slower (`zoom_sensitivity_ratio`, as in the original game)
    [[nodiscard]] f32 look_scale() const;
    // One frame for the platform hosts, call it every frame. A single-player game stops while the menu is open or no
    // map is loaded. The network never stops, so that joining, server lists and hosting work from the menu too.
    void step_frame(const physics::MoveCommand& cmd, f32 dt, bool menu_open);
    // The last command with the bound keys in it
    [[nodiscard]] const physics::MoveCommand& last_player_command() const noexcept { return last_player_command_; }
    void set_noclip(bool enabled) noexcept { player_.set_noclip(enabled); }
    [[nodiscard]] bool is_noclip() const noexcept { return player_.is_noclip(); }
    [[nodiscard]] const physics::PlayerMove& player() const noexcept { return player_; }
    // Everybody on the server but this player
    [[nodiscard]] std::vector<net::RemotePlayerRenderState> other_players() const;
    // For tests: what there is to see besides the map and its people
    struct EffectsView {
        std::size_t beams = 0;
        std::size_t blood_drops = 0;
        std::vector<Vec3> flying_goldsrc;
    };
    [[nodiscard]] EffectsView effects() const;
    // For test tools: puts a healthy player at an exact place.
    void place_player_goldsrc(Vec3 origin, Vec3 velocity, bool crouching) noexcept {
        player_.restore_state_goldsrc(origin, velocity, false, crouching);
        player_dead_ = false;
        health_f_ = 100.0f;
        hud_health_ = 100;
        drown_timer_ = 0.0f;
    }
    [[nodiscard]] const physics::BspCollisionWorld& collision() const noexcept { return collision_; }
    [[nodiscard]] audio::AudioEngine& audio() noexcept { return audio_; }
    [[nodiscard]] const audio::AudioEngine& audio() const noexcept { return audio_; }
    [[nodiscard]] world::WorldSimulation& world_sim() noexcept { return world_sim_; }
    [[nodiscard]] const world::WorldSimulation& world_sim() const noexcept { return world_sim_; }
    [[nodiscard]] world::WeaponArsenal& weapons() noexcept { return weapons_; }
    [[nodiscard]] const world::WeaponArsenal& weapons() const noexcept { return weapons_; }

    void select_weapon(world::WeaponId id);
    void select_weapon_slot(u8 slot_num);
    void cycle_weapon(int direction = 1);
    bool drop_active_weapon();
    bool switch_last_weapon();
    void reset_cs_round_spawn(bool reset_loadout = false);
    void step_cs_round(f32 dt);
    void show_new_round_phase();
    [[nodiscard]] bool follows_server_round() const noexcept;
    [[nodiscard]] world::CsRoundState round_of_server(f32 dt);
    bool end_cs_round_here(bool ct_won, std::string_view banner, world::CsRoundEndReason reason);
    u32 play_sound_auto(const audio::PlayDesc& desc);
    bool ensure_sound_loaded(std::string_view clip_path);
    void apply_damage(f32 amount, bool bypass_armor = false);
    void drop_cs_death_gear();
    [[nodiscard]] std::filesystem::path downloaded_maps_dir() const;
    bool save_and_load_downloaded_map(const std::string& clean_name, std::span<const u8> bytes);
    void begin_server_map_download(const std::string& server_map);
    void begin_inband_map_download(const std::string& clean_name);
    void step_server_map_download();
    void follow_server_map();
    void step_network_only(f32 dt);
    void poll_server_lists();
    [[nodiscard]] std::string why_not_as_guest(const std::vector<std::string>& args, u32 cvar_flags) const;
    [[nodiscard]] bool is_searching_servers() const noexcept;
    void show_server_search_result();
    void note_connection_end();
    [[nodiscard]] world::WeaponId active_net_weapon_id() const noexcept;
    [[nodiscard]] u8 active_net_weapon_code() const noexcept;
    [[nodiscard]] std::span<const u8> loaded_map_bsp_bytes() const noexcept { return loaded_map_bsp_bytes_; }
    void apply_cs_damage(f32 amount, f32 armor_penetration, bool headshot = false, i32 hitgroup = 0);
    void respawn_player();
    [[nodiscard]] std::size_t active_projectile_count() const noexcept { return projectiles_.size(); }
    [[nodiscard]] bool has_cs_defuse_kit() const noexcept { return cs_has_defuse_kit_; }
    [[nodiscard]] int player_health() const noexcept { return hud_health_; }
    [[nodiscard]] int player_armor() const noexcept { return hud_suit_; }
    [[nodiscard]] bool is_player_dead() const noexcept { return player_dead_; }
    void toggle_flashlight();
    [[nodiscard]] bool is_flashlight_on() const noexcept { return flashlight_on_; }
    [[nodiscard]] f32 flashlight_battery() const noexcept { return flashlight_battery_; }
    void toggle_nightvision();
    [[nodiscard]] bool has_nightvision() const noexcept { return cs_has_nightvision_; }
    [[nodiscard]] bool is_nightvision_on() const noexcept { return cs_nightvision_on_; }
    [[nodiscard]] Vec2 view_punch_angle_deg() const noexcept {
        return mod_arsenal_.is_active() ? mod_arsenal_.punch_angle_deg() : Vec2{0.0f, 0.0f};
    }
    [[nodiscard]] char trace_ground_surface_material() const noexcept;
    [[nodiscard]] const formats::MaterialSurfaceMap& surface_materials() const noexcept { return surface_materials_; }
    [[nodiscard]] u32 active_spark_count() const noexcept { return static_cast<u32>(sparks_.size()); }
    [[nodiscard]] u32 active_decal_count() const noexcept { return static_cast<u32>(surface_marks_.size()); }
    [[nodiscard]] std::vector<Vec3> marks_yup() const; // The middle of each bullet hole, blood stain and logo
    [[nodiscard]] bool has_active_weapon_loop_sound() const noexcept {
        return gauss_charge_voice_ != 0u || egon_beam_voice_ != 0u;
    }

    // Save / Load Game System (Desktop F6/F9 + Console save/load + Android Menu)
    void set_save_directory(std::filesystem::path dir) { save_dir_ = std::move(dir); }
    [[nodiscard]] Result<bool> save_game(std::string_view slot = "quicksave");
    [[nodiscard]] Result<bool> load_game(std::string_view slot = "quicksave");
    [[nodiscard]] bool has_save_slot(std::string_view slot = "quicksave") const;
    // The newest saved game or, when there is none that works, the map from its beginning
    void reload_after_failure();
    [[nodiscard]] std::string serialize_save_state() const;
    [[nodiscard]] Result<bool> deserialize_save_state(std::string_view data);
    void show_title(std::string_view name);
    [[nodiscard]] const std::vector<ScreenTitle>& screen_titles() const noexcept { return screen_titles_; }
    [[nodiscard]] u32 shown_map_decal_count() const noexcept;
    bool take_restored_view_angles(f32& out_yaw_rad, f32& out_pitch_rad) noexcept;

    // Multiplayer (LAN, Self-Hosted Listen/Dedicated Server & Non-VAC Community Servers)
    [[nodiscard]] Result<bool> host_lan_server(u16 port = net::kDefaultPort, u32 max_players = 8, std::string hostname = "");
    [[nodiscard]] Result<bool> connect_to_server(std::string_view address_text, std::string_view password = {});
    void disconnect_multiplayer();
    void tell_server_about_items(); // For a server that is not started by `host_lan_server`
    // Plays on the server of somebody else. See engine_guest_rules.cpp.
    [[nodiscard]] bool is_guest() const noexcept { return net_client_.is_connected() && !net_server_.is_running(); }
    void leave_server_of_others();
    // Unloads the active BSP world and returns cleanly to the main menu background (Leave Game / disconnect).
    void unload_world();
    [[nodiscard]] static bool is_hl1_campaign_map(std::string_view map_name) noexcept;
    [[nodiscard]] static std::vector<InstalledModInfo> discover_installed_mods(const std::filesystem::path& root_or_mod_dir);
    // False when `GSR_NO_STEAM_AUTODETECT` is set, so test suites never mount the developer's own game files.
    [[nodiscard]] static bool steam_autodetect_enabled() noexcept;
    [[nodiscard]] static std::filesystem::path discover_steam_halflife_root();
    [[nodiscard]] std::string active_backend_display_name() const;
    [[nodiscard]] std::string format_system_diagnostics(std::string_view version_label = "v0.11.7") const;
    [[nodiscard]] std::filesystem::path capture_bug_report(std::string_view summary = {}, std::string_view version_label = "v0.11.7") const;
    // v0.9.6.2: Resolves ordered MDL candidate paths for a remote multiplayer player
    [[nodiscard]] static std::vector<std::string> resolve_remote_player_model_candidates(
        bool is_cs_mode, net::TeamId team, u8 slot, std::string_view requested_model);
    // Resolves ordered third-person weapon MDL candidate paths (models/p_*.mdl first, models/w_*.mdl fallback)
    [[nodiscard]] static std::vector<std::string> resolve_held_weapon_model_candidates(
        std::string_view weapon_classname, std::string_view weapon_worldmodel = {});
    [[nodiscard]] std::string build_github_bug_url(std::string_view summary = {}, std::string_view version_label = "v0.11.7") const;
    [[nodiscard]] SpectatorCamMode spectator_cam_mode() const noexcept { return spec_cam_mode_; }
    void cycle_spectator_cam_mode() noexcept;
    void cycle_spectator_target(int delta) noexcept;

    // v0.10.3 Rust AI Debug Studio C-ABI FFI & Loopback Telemetry Bridge (F4 / ai_debug_studio 1)
    void toggle_ai_debug_studio() noexcept;
    void set_ai_debug_studio_open(bool open) noexcept;
    [[nodiscard]] bool is_ai_debug_studio_open() const noexcept { return ai_studio_open_; }
    void ai_debug_studio_cycle_bot(int delta) noexcept;
    void ai_debug_studio_cycle_cam() noexcept;
    [[nodiscard]] AiStudioCamMode ai_debug_studio_cam_mode() const noexcept { return ai_studio_cam_mode_; }
    [[nodiscard]] bool is_ai_debug_studio_paused() const noexcept { return ai_studio_paused_; }
    [[nodiscard]] f32 ai_debug_studio_time_scale() const noexcept { return ai_studio_time_scale_; }
    [[nodiscard]] u16 ai_debug_studio_udp_port() const noexcept { return ai_studio_udp_.local_port(); }
    void export_ai_studio_snapshot(GsrAiStudioSnapshot& out_snap) const noexcept;
    void read_cached_ai_studio_snapshot(GsrAiStudioSnapshot& out_snap) const noexcept;
    void enqueue_ai_studio_command(const GsrAiStudioCommand& cmd);
    void apply_ai_studio_command(const GsrAiStudioCommand& cmd);
    static void register_active_ffi_instance(Engine* eng) noexcept;
    static void unregister_active_ffi_instance(Engine* eng) noexcept;
    [[nodiscard]] static int read_active_ai_studio_snapshot(GsrAiStudioSnapshot& out_snap) noexcept;
    [[nodiscard]] static int dispatch_active_ai_studio_command(const GsrAiStudioCommand& cmd) noexcept;
    [[nodiscard]] const std::vector<std::string>& last_hud_debug_lines() const noexcept { return last_hud_debug_lines_; }
    void send_chat_message(std::string_view text, bool team_only = false);
    void start_lan_scan(u16 port = net::kDefaultPort);
    void set_scoreboard_visible(bool visible) noexcept { scoreboard_open_ = visible; }
    void toggle_scoreboard() noexcept { scoreboard_open_ = !scoreboard_open_; }
    [[nodiscard]] bool is_scoreboard_visible() const noexcept { return scoreboard_open_; }
    [[nodiscard]] bool is_multiplayer_connected() const noexcept { return net_client_.is_connected(); }
    [[nodiscard]] bool is_hosting_server() const noexcept { return net_server_.is_running(); }
    // Hosting, connected or still connecting
    [[nodiscard]] bool is_multiplayer_active() const noexcept {
        return net_server_.is_running() || net_client_.state() != net::ClientConnState::Disconnected || async_dns_ != nullptr;
    }
    // Why the connection to a server failed or ended, once. The hosts show it in the menu.
    [[nodiscard]] std::optional<std::string> take_connection_notice();
    [[nodiscard]] std::string multiplayer_status_summary() const;
    [[nodiscard]] std::vector<net::ServerBrowserEntry> lan_servers() const { return lan_scanner_.results(); }
    [[nodiscard]] std::vector<net::ServerBrowserEntry> master_servers() const { return master_client_.results(); }
    [[nodiscard]] bool is_master_querying() const noexcept { return master_client_.is_querying(); }
    void scan_internet_servers(std::string_view game_dir_filter = {});
    void probe_server_addresses(const std::vector<net::NetAddress>& addrs);
    [[nodiscard]] net::ServerListStore& server_list_store() noexcept { return server_list_store_; }
    [[nodiscard]] const net::ServerListStore& server_list_store() const noexcept { return server_list_store_; }
    void load_multiplayer_stores(const std::filesystem::path& config_dir);
    void save_multiplayer_stores(const std::filesystem::path& config_dir) const;
    [[nodiscard]] std::string generate_active_invite_code();
    [[nodiscard]] const std::string& active_invite_code() const noexcept { return active_invite_code_; }
    [[nodiscard]] Result<bool> join_by_invite_code(std::string_view code_or_link);
    [[nodiscard]] net::NetServer& net_server() noexcept { return net_server_; }
    [[nodiscard]] net::NetClient& net_client() noexcept { return net_client_; }

    // Universal GoldSrc Mod Auto-Loader, Data-Driven Arsenal & CS 1.6 Buy Menu (v0.8.14)
    [[nodiscard]] const formats::ModManifest& mod_manifest() const noexcept { return mod_manifest_; }
    [[nodiscard]] world::ModArsenal& mod_arsenal() noexcept { return mod_arsenal_; }
    [[nodiscard]] const world::ModArsenal& mod_arsenal() const noexcept { return mod_arsenal_; }
    [[nodiscard]] world::CsRoundManager& cs_round() noexcept { return cs_round_; }
    [[nodiscard]] world::CsMatchSystem& cs_match() noexcept { return cs_match_; }
    [[nodiscard]] const world::CsMatchSystem& cs_match() const noexcept { return cs_match_; }
    [[nodiscard]] std::size_t kill_feed_count() const noexcept { return kill_feed_entries_.size(); }
    void push_kill_feed_entry(const world::CsKillFeedEntry& kf);
    void clear_kill_feed() noexcept;
    void set_voice_push_to_talk(bool active) noexcept;
    [[nodiscard]] bool is_voice_push_to_talk() const noexcept { return voice_ptt_active_; }
    void push_local_voice_pcm(std::span<const i16> pcm_16k);
    bool try_spray_decal();
    [[nodiscard]] std::vector<std::string> load_active_mapcycle_entries() const;
    void refresh_mod_from_assets();
    void toggle_buy_menu() noexcept;
    [[nodiscard]] bool is_buy_menu_open() const noexcept { return buy_menu_open_; }
    [[nodiscard]] bool is_gameplay_overlay_open() const noexcept {
        return buy_menu_open_ || team_menu_open_ || class_menu_open_ || (radio_menu_page_ > 0) || chat_input_open_;
    }
    bool handle_cs_overlay_mouse_move(f32 mx, f32 my) noexcept;
    bool handle_cs_overlay_click(f32 mx, f32 my);
    void buy_menu_move(int delta) noexcept;
    bool buy_menu_confirm();
    void buy_menu_close() noexcept { buy_menu_open_ = false; }
    bool buy_menu_select_number(int num);
    void toggle_team_menu() noexcept;
    [[nodiscard]] bool is_team_menu_open() const noexcept { return team_menu_open_; }
    void team_menu_move(int delta) noexcept;
    void team_menu_select(int option);
    void team_menu_close() noexcept { team_menu_open_ = false; }
    [[nodiscard]] const std::vector<formats::GameMenuEntry>& game_menu_entries() const noexcept { return game_menu_entries_; }
    [[nodiscard]] const formats::VguiScheme& vgui_scheme() const noexcept { return vgui_scheme_; }
    void play_ui_sound(bool click);
    void load_original_ui_resources();

    // In-game chat input bar (Y = All Chat, U = Team Chat)
    void open_chat_input(bool team_only = false) noexcept;
    [[nodiscard]] bool is_chat_input_open() const noexcept { return chat_input_open_; }
    void chat_input_append_char(char ch);
    void chat_input_backspace();
    void chat_input_submit();
    void chat_input_cancel() noexcept;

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
    [[nodiscard]] rhi::BackendType active_graphics_backend() const noexcept {
        return device_ ? device_->info().backend : rhi::BackendType::Null;
    }
    [[nodiscard]] rhi::NeuralRenderStatus neural_render_status() const noexcept {
        return device_ ? device_->neural_render_status() : rhi::NeuralRenderStatus{};
    }
    [[nodiscard]] rhi::RayTracingCaps ray_tracing_caps() const noexcept {
        return device_ ? device_->info().rt_caps : rhi::RayTracingCaps{};
    }
    [[nodiscard]] rhi::RayTracingStatus ray_tracing_status() const noexcept {
        return device_ ? device_->ray_tracing_status() : rhi::RayTracingStatus{};
    }
    [[nodiscard]] rhi::RtSceneStats rt_scene_stats() const noexcept {
        return device_ ? device_->rt_scene_stats() : rhi::RtSceneStats{};
    }

private:
    struct AnimatedStudioInstance {
        // Never null. All instances of a model share it, because a monstermaker alone can have twelve
        std::shared_ptr<const formats::Mdl10Model> model = std::make_shared<const formats::Mdl10Model>();
        Vec3 origin_yup{};
        f32 yaw_radians = 0.0f;
        u32 vertex_offset = 0;
        i32 npc_id = -1;
        NpcAnimation animation;
        f32 npc_clock = -1.0f; // Its `anim_time` when it was drawn last
        bool hidden = false; // Its vertices are already collapsed on the GPU
        i32 changing_body = -1; // -1: its parts never change, and only those of its body are in `batches`
        std::vector<u32> hidden_part_vertices;
        std::vector<formats::BspRenderVertex> fallback_local_verts;
        f32 fallback_height = 1.0f;
        std::vector<u32> indices;
        std::vector<rhi::WorldBatchData> batches;
    };

    struct StaticPropRenderEntry {
        std::vector<u32> indices;
        std::vector<rhi::WorldBatchData> batches;
    };

    struct MapDecal {
        u32 batch_index = 0;    // In full_world_batches_
        std::string targetname; // Not empty: hidden until it is triggered
        bool shown = true;
    };

    void register_default_cvars_and_commands();
    void register_music_and_menu_commands();
    void register_bot_debug_cvars_and_commands();
    void register_cs_gameplay_commands();
    void configure_bot_pip_camera(rhi::FrameInput& effective, u32 disp_w, u32 disp_h) noexcept;
    void draw_bot_pip_hud_overlay(u32 disp_w, u32 disp_h);
    void append_bot_hitbox_debug_ribbons(Vec3 cam_pos_yup);
    [[nodiscard]] int resolve_watched_bot_index() const noexcept;
    void resolve_first_person_bot_ids(i32& out_main_fp_id, i32& out_pip_fp_id) const noexcept;
    [[nodiscard]] Vec3 trace_player_crosshair_ground_goldsrc(f32 max_dist = 4096.0f) const noexcept;
    void populate_crosshair_and_menu_hud(ui::HudStatusState& st) const;
    [[nodiscard]] std::vector<u32> collect_bucket_entries(u8 slot_1_to_5) const;
    [[nodiscard]] std::vector<std::string> collect_console_argument_candidates(std::string_view cmd_lower, std::string_view arg_prefix) const;
    bool load_and_upload_skybox(const std::string& skyname, const std::vector<std::filesystem::path>& dirs);
    u32 load_and_upload_sprites(
        const std::vector<formats::BspSpritePlacement>& placements,
        const std::vector<std::filesystem::path>& dirs,
        bool is_testchamber
    );
    void update_pvs_if_needed(Vec3 camera_yup, f32 time_seconds = 0.0f);
    void update_animated_studios(const rhi::FrameInput& cam);
    void build_and_upload_rt_world_scene(
        const formats::BspWorldMesh& mesh,
        const std::vector<std::filesystem::path>& wad_search_dirs,
        std::string_view map_label
    );
    void upload_world_vertex_slice_tracked(u32 first_vertex, std::span<const rhi::WorldVertexData> vertices);
    void resolve_dynamic_entity_prev_positions(u64 entity_key, u32 first_vertex, u32 end_vertex);
    void submit_rt_frame_motion(const rhi::FrameInput& effective);
    [[nodiscard]] Vec3 sample_entity_ambient_rgb(Vec3 pos_goldsrc) const noexcept;
    [[nodiscard]] Vec2 sample_entity_ambient_packed(Vec3 pos_goldsrc) const noexcept;
    void populate_frame_lighting_and_fx(rhi::FrameInput& effective);
    void update_world_sprites_and_lightmaps(const rhi::FrameInput& cam);
    void apply_world_sim_visual_events();
    void spawn_surface_decal(Vec3 hit_pos_goldsrc, Vec3 normal_goldsrc, char mat_char, bool is_scorch);
    void keep_newest_marks(std::size_t count);
    void move_marks_with_things();
    void clear_traces_of_fight();
    static void append_beam_ribbon_quads(
        std::vector<rhi::SpriteVertexData>& out_verts,
        Vec3 start_yup,
        Vec3 end_yup,
        Vec3 cam_pos_yup,
        f32 half_width,
        f32 r,
        f32 g,
        f32 b,
        f32 alpha,
        f32 time_seconds = 0.0f,
        f32 noise_amp = 0.0f
    );
    void upload_active_viewmodel();
    void update_viewmodel_animation();
    [[nodiscard]] world::ViewmodelAnimInput viewmodel_anim_input() const noexcept;
    // True when the model's own reload / silencer / pin sounds cover the current action
    [[nodiscard]] bool viewmodel_plays_action_sound() const noexcept;
    void play_viewmodel_event_sounds(const formats::MdlSequence& sq, i32 after_frame, i32 through_frame);
    // Plays a gun sound, alternating between its recordings (ak47-1 / ak47-2) like the original games
    u32 play_weapon_sound(audio::PlayDesc desc);
    void ensure_remote_player_model_loaded();
    void poll_async_dns_connect();
    void update_remote_player_meshes(const rhi::FrameInput& cam, f32 aspect);
    void spawn_impact_sparks(Vec3 hit_pos_goldsrc, Vec3 normal_goldsrc, int count);
    void spawn_bubbles(Vec3 low_yup, Vec3 high_yup, int count);
    void spawn_funnel(const world::WorldFxEvent& fx);
    void spawn_blood_decal(Vec3 hit_pos_goldsrc, Vec3 normal_goldsrc, bool heavy_splatter = false);
    void spawn_spray_decal(Vec3 hit_pos_goldsrc, Vec3 normal_goldsrc, u8 logo_id = 0u);
    void spawn_blood_fx(Vec3 hit_pos_goldsrc, Vec3 shot_dir_goldsrc, bool headshot = false, bool killed = false);
    void spawn_debris_chunks(Vec3 center_goldsrc, f32 radius, f32 r, f32 g, f32 b, int count);
    void spawn_bullet_decal(Vec3 hit_pos_goldsrc, Vec3 normal_goldsrc);
    void detonate_explosion(Vec3 pos_goldsrc, Vec3 normal_goldsrc, f32 damage, f32 radius);
    void step_projectiles(f32 dt, Vec3 eye_goldsrc, Vec3 look_dir_goldsrc);
    void release_wild_snarks();
    void step_sparks_and_decals(f32 dt);
    void update_ai_debug_studio_camera(const physics::MoveCommand& cmd, f32 raw_dt) noexcept;
    void poll_ai_studio_bridge();
    void refresh_ai_studio_cached_snapshot() noexcept;
    void trigger_screen_flash(f32 r, f32 g, f32 b, f32 a) noexcept;
    void apply_cs_match_events(const world::CsMatchEvents& ev);
    void tick_kill_feed(f32 dt) noexcept;
    [[nodiscard]] bool should_mirror_viewmodel_x() const noexcept;
    [[nodiscard]] bool can_buy_now(std::string& out_reason) const;
    void spawn_explosion_fx(Vec3 pos_goldsrc, f32 radius, bool is_c4);
    enum class MdlWeaponGrip : u8 {
        Unarmed = 0,
        Melee,
        OneHanded,
        Shotgun,
        RifleOrMp5,
        SniperOrCrossbow,
        HeavyOrRpg,
        ThrowableOrC4,
        Count
    };
    struct MdlGripSeqSet {
        u32 stand_aim = 0;
        u32 stand_shoot = 0;
        u32 stand_reload = 0;
        u32 crouch_aim = 0;
        u32 crouch_shoot = 0;
        u32 crouch_reload = 0;
    };
    struct CachedWorldMdl {
        formats::Mdl10Model model;
        u32 tex_base = 0;
        f32 rest_min_y = 0.0f;
        u32 seq_idle = 0;
        u32 seq_run = 0;
        u32 seq_walk = 0;
        u32 seq_crouch = 0;
        u32 seq_crouch_idle = 0;
        u32 seq_crouch_walk = 0;
        u32 seq_shoot = 0;
        u32 seq_reload = 0;
        u32 seq_plant = 0;
        u32 seq_dead = 0;
        u32 seq_cower = 0;
        std::array<MdlGripSeqSet, static_cast<std::size_t>(MdlWeaponGrip::Count)> grip_seqs{};
        std::array<std::optional<MdlGripSeqSet>, world::kPlayerPoses.size()> pose_seqs{}; // Poses this model has
        bool valid = false;
    };
    [[nodiscard]] static MdlWeaponGrip classify_weapon_grip(
        std::string_view weapon_classname, std::string_view weapon_worldmodel = {}) noexcept;
    // The weapon's own pose when the player model has it, else the closest grip
    [[nodiscard]] static const MdlGripSeqSet& weapon_pose(
        const CachedWorldMdl& mdl, std::string_view weapon_classname, std::string_view weapon_worldmodel = {}) noexcept;
    const CachedWorldMdl* get_or_load_world_mdl(std::string_view rel_path);
    const CachedWorldMdl* resolve_held_weapon_mdl(
        std::string_view weapon_classname, std::string_view weapon_worldmodel, bool& out_is_p_model);
    void rebuild_dynamic_entity_texture_atlas();

    bool initialized_ = false;
    bool has_world_ = false;
    bool unattended_ = false;
    bool plays_music_ = true;
    u64 frame_index_ = 0;
    std::filesystem::path base_path_ = ".";
    std::string game_dir_ = "valve";
    std::filesystem::path game_folder_path_;
    std::vector<std::filesystem::path> discovered_maps_;
    std::vector<std::filesystem::path> active_asset_dirs_;
    LoadedWorldInfo world_info_{};
    ui::MainMenuState main_menu_state_{};
    ui::CreateServerDialogState create_server_dialog_{};
    ui::ServerBrowserDialogState server_browser_dialog_{};
    ui::OptionsDialogState options_dialog_{};
    ui::MotdDialogState motd_dialog_{};
    std::string external_changelevel_request_;

    core::Console console_;
    core::Vfs vfs_;
    core::JobSystem jobs_;
    audio::AudioEngine audio_;
    audio::AudioCaptureDevice desktop_mic_;
    std::vector<i16> scratch_mic_pcm_;
    physics::BspCollisionWorld collision_;
    physics::PlayerMove player_;
    world::WorldSimulation world_sim_;
    world::WeaponArsenal weapons_;
    ui::HudRenderer hud_;
    compat::ServerBridge server_bridge_;
    compat::ClientBridge client_bridge_;
    std::unique_ptr<compat::IServerHost> server_host_;
    std::unique_ptr<compat::IClientHost> client_host_;
    u32 footstep_toggle_ = 0;
    f32 last_frame_time_ = 0.0f;
    bool console_overlay_open_ = false;
    std::string console_input_;
    int hud_health_ = 100;
    int hud_suit_ = 25;
    f32 health_f_ = 100.0f;
    f32 suit_f_ = 25.0f;
    f32 drown_timer_ = 0.0f;
    f32 flash_rgba_[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    bool player_dead_ = false;
    SpectatorCamMode spec_cam_mode_ = SpectatorCamMode::ThirdPerson;
    int spec_target_idx_ = 0;
    bool spec_prev_jump_ = false;
    bool spec_prev_fire_ = false;
    bool spec_prev_alt_fire_ = false;
    bool spec_cam_active_ = false;
    Vec3 spec_cam_eye_yup_{};
    f32 spec_cam_yaw_ = 0.0f;
    f32 spec_cam_pitch_ = 0.0f;
    std::string spec_target_name_;
    int spec_target_hp_ = 0;
    u8 spec_target_team_ = 0;
    bool flashlight_on_ = false;
    f32 flashlight_battery_ = 100.0f;
    bool god_mode_ = false;
    u32 spread_rng_ = 0x5A17C319u;
    std::string pending_changelevel_;
    std::string last_auto_loaded_server_map_;
    std::string connection_notice_;
    net::NetAddress room_code_address_{}; // inside `active_invite_code_`
    bool had_connection_ = false;
    std::size_t listed_servers_ = 0;
    physics::ZoneQuery zones_of_map_; // The player, our server and its correction use the same zones
    std::unique_ptr<net::FastDlTask> fastdl_task_;

    // 3D First-Person Viewmodel State (MDL v10 or clean-room procedural fallback)
    world::WeaponId uploaded_vm_weapon_ = world::WeaponId::Count;
    std::string uploaded_vm_path_;
    bool uploaded_vm_righthand_ = true;
    world::ViewmodelAnimator vm_animator_;
    bool vm_melee_hit_ = false;
    u32 weapon_sound_roll_ = 0u;
    i32 vm_last_event_seq_ = -1;
    i32 vm_last_event_frame_ = -1;
    formats::ModManifest mod_manifest_{};
    world::ModArsenal mod_arsenal_;
    world::CsRoundManager cs_round_;
    world::CsMatchSystem cs_match_;
    bool voice_ptt_active_ = false;
    bool prev_use_pressed_ = false;
    int local_cs_kills_ = 0;
    int local_cs_deaths_ = 0;
    int local_kill_streak_ = 0;
    f32 cs_round_elapsed_s_ = 0.0f;
    f32 flash_blind_timer_ = 0.0f;
    f32 flash_blind_max_ = 0.0f;
    u8 cs_player_team_ = 2; // 1=T, 2=CT
    bool cs_spectating_ = false;
    f32 net_cmd_accum_s_ = 0.0f;
    u8 net_cmd_pending_buttons_ = 0u;
    bool buy_menu_open_ = false;
    int buy_menu_selected_ = 0;
    int buy_menu_quick_hover_ = -1;
    int buy_menu_category_ = 0; // 0=root categories, 1..5=weapon categories, 8=equipment
    bool team_menu_open_ = false;
    int team_menu_selected_ = 0;
    bool class_menu_open_ = false;
    int class_menu_selected_ = 0;
    u8 cs_player_class_ = 1u;
    int radio_menu_page_ = 0;
    int radio_menu_selected_ = 0;
    bool fastswitch_preview_open_ = false;
    int fastswitch_bucket_ = -1;
    int fastswitch_item_ = -1;
    f32 fastswitch_timer_ = 0.0f;
    bool fastswitch_eat_fire_ = false;
    f32 weapon_hud_flash_timer_ = 0.0f;
    struct TimedPickupNotice {
        ui::HudPickupNotice notice{};
        f32 timer_s = 3.5f;
    };
    std::vector<TimedPickupNotice> pickup_notices_;
    void push_pickup_notice(std::string sprite_name, int count = -1);
    int console_scroll_offset_ = 0;
    u8 last_env_room_type_ = 0xFFu;
    bool cs_has_helmet_ = false;
    bool cs_has_defuse_kit_ = false;
    bool cs_has_nightvision_ = false;
    bool cs_nightvision_on_ = false;
    struct TeamSpawnPoint {
        Vec3 eye_yup{};
        f32 yaw_rad = 0.0f;
    };
    std::vector<TeamSpawnPoint> ct_spawns_;
    std::vector<TeamSpawnPoint> t_spawns_;
    u32 ct_spawn_cursor_ = 0;
    u32 t_spawn_cursor_ = 0;
    u32 dm_spawn_cursor_ = 0;
    int last_dm_spawn_idx_ = -1;
    f32 cs_restart_timer_ = 0.0f;
    f32 server_round_time_ = -1.0f; // What the server told last
    bool server_gave_c4_ = false;
    bool died_in_round_ = false; // Who died starts the next round with new weapons, even if the server has already revived them
    std::string last_bought_primary_;
    std::string last_bought_secondary_;
    bool last_bought_vest_ = false;
    bool last_bought_helmet_ = false;
    bool last_bought_defuser_ = false;
    bool last_bought_nvgs_ = false;
    f32 hazard_damage_timer_ = 0.0f;
    bool was_drowning_ = false;
    formats::MaterialSurfaceMap surface_materials_{};
    std::vector<std::filesystem::path> extra_hd_packs_;
    void load_surface_materials();
    void play_material_footstep(char mat_char, f32 volume, f32 pitch);
    // Returns true when it has left the map.
    bool step_story(f32 dt);
    void show_map_decals(const std::string& targetname);
    void show_told_map_decals();
    [[nodiscard]] std::vector<MapDecal> place_map_decals(formats::BspWorldMesh& mesh, const std::vector<std::filesystem::path>& dirs);
    [[nodiscard]] std::vector<ui::HudTitle> hud_titles() const;
    void step_player_hazards_and_footsteps(const physics::MoveEvents& ev, bool is_cs_mode, f32 dt);
    void execute_player_weapon_and_turret_fire(
        const physics::MoveCommand& cmd,
        Vec3 eye_yup,
        Vec3 look_dir_yup,
        bool is_cs_mode,
        f32 dt
    );
    std::unordered_map<std::string, std::string> console_aliases_;
    std::unordered_map<std::string, std::string> key_binds_;
    struct BoundActionState {
        int forward = 0;
        int back = 0;
        int moveleft = 0;
        int moveright = 0;
        int moveup = 0;
        int movedown = 0;
        int jump = 0;
        int duck = 0;
        int speed = 0;
        int use = 0;
        int attack = 0;
        int attack2 = 0;
        int reload = 0;
        int turn_left = 0;
        int turn_right = 0;
        int look_up = 0;
        int look_down = 0;
    };
    BoundActionState bound_actions_{};
    std::unordered_set<std::string> held_bound_keys_;
    std::vector<std::string> pending_wheel_releases_;
    f32 bound_view_dyaw_rad_ = 0.0f;
    f32 bound_view_dpitch_rad_ = 0.0f;
    int console_history_cursor_ = -1;
    std::unordered_set<std::string> missing_sound_cache_;
    formats::VguiScheme vgui_scheme_{formats::default_vgui_scheme(false)};
    std::vector<formats::GameMenuEntry> game_menu_entries_;
    std::string uploaded_preview_path_;
    std::vector<u8> read_ui_asset_bytes(std::string_view rel_path);
    [[nodiscard]] std::optional<std::vector<u8>> read_registered_asset(std::string_view rel_path);
    void step_world_sound_fx_and_sentences(f32 dt);
    void update_weapon_loop_sounds();
    void stop_weapon_loop_sounds(bool play_egon_off_sfx = false);
    bool step_compat_bridges_and_changelevel(const physics::MoveCommand& cmd, f32 dt);
    struct SpectatorTargetView {
        std::string name;
        Vec3 eye_g{};
        f32 yaw_yup_rad = 0.0f;
        f32 pitch_rad = 0.0f;
        int hp = 100;
        u8 team = 0;
    };
    [[nodiscard]] std::vector<SpectatorTargetView> collect_spectator_targets() const;
    bool update_spectator_camera(const physics::MoveCommand& cmd, bool is_cs_mode, f32 dt);
    void step_voice_rcon_and_chat(f32 dt);
    void import_legacy_goldsrc_cfg_if_needed();
    void drain_net_client_events();
    void update_buy_preview_texture(std::string_view weapon_classname);
    void clear_buy_preview_texture() noexcept;
    bool active_vm_is_mdl_ = false;
    int active_vm_rot_mode_ = 0;
    formats::Mdl10Model active_vm_mdl_;
    std::vector<formats::MdlVertex> scratch_vm_pose_;
    std::vector<rhi::WorldVertexData> scratch_vm_gpu_;

    // Networking & Multiplayer State
    net::NetServer net_server_;
    net::NetClient net_client_;
    net::LanScanner lan_scanner_;
    net::MasterServerClient master_client_;
    net::ServerListStore server_list_store_;
    std::string ephemeral_room_secret_;
    std::string active_invite_code_;
    std::vector<net::SpawnPoint> mp_spawn_points_;
    f64 net_clock_s_ = 0.0;
    bool scoreboard_open_ = false;
    bool chat_input_open_ = false;
    bool chat_input_team_ = false;
    std::string chat_input_buffer_;
    f32 hitmarker_timer_ = 0.0f;
    bool hitmarker_kill_ = false;
    struct TimedKillFeedEntry {
        ui::HudKillFeedEntry entry{};
        f32 age_s = 0.0f;
    };
    static constexpr f32 kKillFeedLifetimeS = 6.0f;
    static constexpr f32 kKillFeedFadeOutS = 1.2f;
    std::vector<std::string> chat_lines_;
    std::vector<f32> chat_line_ages_;
    f64 last_local_spray_time_s_ = -100.0;
    bool checked_tempdecal_wad_ = false;
    bool has_custom_tempdecal_logo_ = false;
    std::vector<std::string> last_hud_debug_lines_;
    std::vector<std::string> kill_feed_;
    std::vector<TimedKillFeedEntry> kill_feed_entries_;
    std::vector<rhi::WorldVertexData> scratch_remote_verts_;
    std::vector<rhi::WorldBatchData> scratch_remote_batches_;
    std::vector<rhi::WorldVertexData> scratch_merged_verts_;
    std::vector<rhi::WorldBatchData> scratch_merged_batches_;
    std::vector<u32> scratch_pvs_indices_;
    std::vector<formats::BspDrawBatch> scratch_pvs_bsp_batches_;
    std::vector<rhi::WorldBatchData> scratch_pvs_gpu_batches_;
    std::vector<rhi::HudVertexData> scratch_hud_verts_;
    std::vector<rhi::HudDrawBatch> scratch_hud_batches_;
    u32 last_culled_entities_ = 0;
    f32 cpu_frame_ms_ = 0.0f;
    f32 smoothed_wall_fps_ = 0.0f;
    std::chrono::steady_clock::time_point last_wall_frame_tp_{};
    bool has_wall_frame_tp_ = false;
    std::array<f32, 64> frametime_ring_ms_{};
    u32 frametime_ring_count_ = 0;
    formats::Mdl10Model remote_player_mdl_;
    bool remote_player_mdl_loaded_ = false;
    bool remote_player_mdl_dirty_ = true;
    std::vector<formats::MdlVertex> scratch_remote_pose_;
    std::vector<formats::MdlBoneMatrix> scratch_remote_bones_;
    std::vector<formats::MdlVertex> scratch_attachment_pose_;
    struct RemoteAnimTracker {
        f32 gait_time_s = 0.0f;
        f32 upper_time_s = 0.0f;
        f32 shoot_hold_s = 0.0f;
        bool prev_firing = false;
    };
    std::array<RemoteAnimTracker, net::kMaxPlayers> remote_anim_trackers_{};
    RemoteAnimTracker local_player_anim_tracker_{};
    f64 last_remote_anim_clock_s_ = 0.0;

    // Active Physical Projectiles & Energy Beams (HL1 M203, Hand Grenade, Crossbow Bolt, Guided RPG, Gauss/Egon)
    struct ActiveProjectile {
        world::ProjectileKind kind = world::ProjectileKind::Mp5Grenade;
        Vec3 pos_g{};
        Vec3 vel_g{};
        Vec3 wall_normal_g{0.0f, 0.0f, 1.0f};
        f32 fuse = 3.0f;
        f32 age = 0.0f;
        f32 damage = 100.0f;
        f32 splash_radius = 200.0f;
        f32 aux_timer = 0.0f;
        bool homing = false;
        bool armed = false;
        bool wild = false; // A snark that nobody has thrown
        int owner_slot = -1; // Another player on the server, or -1 for this one. Only the server decides whom theirs hit
    };
    struct BeamTrail {
        Vec3 start_yup{};
        Vec3 end_yup{};
        f32 r = 1.0f, g = 0.85f, b = 0.25f;
        f32 life = 0.12f;
        f32 max_life = 0.12f;
        f32 width = 1.0f;
    };
    std::vector<ActiveProjectile> projectiles_;
    // What the others on a server do. See engine_other_players.cpp.
    struct BodyOnLine {
        f32 fraction = 1.0f;
        Vec3 at_g{};
        bool is_head = false;
        bool is_me = false;
    };
    [[nodiscard]] std::optional<BodyOnLine> body_on_line(Vec3 from_g, Vec3 to_g, int shooter_slot) const;
    [[nodiscard]] std::optional<Vec3> laser_dot_of_other(int slot) const;
    void show_shot_of_other(const net::RemoteWeaponFireEvent& shot);
    // What one sees and hears of soldiers. See engine_npc_fx.cpp.
    void show_fights_of_soldiers();
    void warn_of_grenades();
    [[nodiscard]] std::string pick_sentence(std::string_view group);
    void show_projectile_of_other(const net::NetProjectileEvent& event);
    [[nodiscard]] bool hits_other_player(const ActiveProjectile& pr, Vec3 next_g, f32 nearest);
    struct ActiveExplosion {
        Vec3 pos_yup{};
        f32 age = 0.0f;
        f32 duration = 1.15f;
        f32 max_radius = 96.0f;
        bool is_c4 = false;
    };
    std::vector<BeamTrail> beam_trails_;
    std::vector<ActiveExplosion> explosions_;
    std::unordered_map<std::string, CachedWorldMdl> world_mdl_cache_;
    bool dyn_tex_atlas_dirty_ = true;
    bool rpg_laser_dot_visible_ = false;
    Vec3 rpg_laser_dot_yup_{};

    // Seamless Landmark Level Transition State (c0a0 -> c0a0a -> c0a0b -> c0a0c -> ...)
    struct PendingTransition {
        bool active = false;
        world::ChangeLevelRequest req{};
        Vec3 player_vel_g{};
        bool noclip = false;
        bool crouching = false;
        f32 yaw_rad = 0.0f;
    };
    PendingTransition pending_transition_{};

    // Save / Load Game State
    std::filesystem::path save_dir_{"saves"};
    std::string pending_save_state_;
    std::string pending_save_map_;
    physics::MoveCommand last_player_command_{};
    std::vector<formats::BspEntityData> companions_; // NPCs in this map that came along from another one
    f32 last_view_yaw_ = 0.0f;
    f32 last_view_pitch_ = 0.0f;
    bool has_restored_view_angles_ = false;
    f32 restored_view_yaw_ = 0.0f;
    f32 restored_view_pitch_ = 0.0f;

    // Entity dump cache (populated on map load for ent_dump)
    std::vector<formats::BspEntityData> loaded_entities_;

    // Impact sparks & oriented bullet decal ring buffer
    struct SparkParticle {
        Vec3 pos_yup{};
        Vec3 vel_yup{};
        f32 life = 0.0f;
        f32 max_life = 0.35f;
        f32 r = 1.0f;
        f32 g = 0.75f;
        f32 b = 0.25f;
        f32 base_size = 2.2f;
        bool custom_color = false;
        bool floats = false;   // Neither falls nor hits anything
        bool in_water = false; // A bubble, which is gone at the surface
    };
    static constexpr std::size_t kMaxBulletDecals = 64u;
    static constexpr std::size_t kMaxBulletDecalsCap = 512u;
    std::vector<SparkParticle> sparks_;
    std::vector<rhi::SpriteVertexData> scratch_spark_verts_;
    struct SurfaceMark { // A bullet hole, blood, soot or the logo of a player
        std::array<rhi::WorldVertexData, 6> quad{};
        std::array<rhi::WorldVertexData, 6> at_home{}; // On a door or a crate: where it would be if that had not moved
        i32 entity_id = 0;
        bool is_logo = false;
    };
    std::vector<SurfaceMark> surface_marks_; // The oldest first
    u32 marks_made_ = 0;
    std::vector<rhi::WorldVertexData> scratch_decal_verts_;
    bool decals_dirty_ = false;

    // PVS & Dynamic Studio State
    formats::BspPvsData world_pvs_;
    std::vector<u32> full_world_indices_;
    std::vector<rhi::WorldBatchData> full_world_batches_;
    std::vector<u32> full_world_batch_submodels_;
    std::vector<u32> full_world_batch_base_tex_;
    std::vector<i32> world_frame0_textures_;
    std::vector<i32> world_alt_textures_;
    std::vector<formats::DecodedTexture> world_sprite_textures_;
    std::vector<rhi::SpriteVertexData> world_sprite_base_verts_;
    std::vector<rhi::SpriteBatchData> world_sprite_batches_;
    std::vector<i32> world_sprite_placement_to_quad_;
    std::vector<u8> world_sprite_quad_active_;
    struct WorldSpriteInstance {
        formats::SprModel model{};
        formats::BspSpritePlacement placement{};
        u32 tex_index = 0u;
        u32 cell_w = 1u;
        u32 cell_h = 1u;
        u32 strip_frames = 1u;
        u32 quad_index = 0u;
        bool active = true;
    };
    std::vector<WorldSpriteInstance> world_sprite_instances_;
    std::vector<rhi::SpriteVertexData> scratch_world_sprite_verts_;
    formats::BspWorldMesh active_world_light_mesh_{};
    std::array<f32, 64> active_lightstyles_64_{};
    std::array<f32, 64> prev_lightstyles_64_{};
    bool lightstyles_initialized_ = false;
    bool world_has_animated_textures_ = false;
    std::vector<formats::BspTextureAnimGroup> world_texture_anims_;
    i32 last_pvs_anim_tick_ = -1;
    i32 last_pvs_leaf_ = -1;
    bool last_pvs_enabled_ = true;
    std::vector<AnimatedStudioInstance> animated_studios_;
    std::vector<StaticPropRenderEntry> static_pickup_props_;
    std::vector<MapDecal> map_decals_;
    std::vector<formats::MdlVertex> scratch_pose_verts_;
    std::vector<rhi::WorldVertexData> scratch_gpu_verts_;

    // PR 2 Ray Tracing Scene Partition, Materials, Lights & Previous-Frame Motion State
    std::vector<u32> rt_static_world_indices_;
    std::vector<rhi::RtTriangleSurface> rt_static_triangle_surfaces_;
    std::vector<rhi::WorldBatchData> rt_static_world_batches_;
    std::vector<u32> rt_dynamic_submodel_indices_;
    std::vector<rhi::RtDynamicSubmodelSpan> rt_dynamic_submodels_;
    std::vector<rhi::RtMaterialData> rt_materials_;
    std::vector<rhi::RtLightData> rt_static_lights_;
    std::vector<rhi::RtLightData> rt_frame_lights_;
    Vec3 rt_sky_ambient_linear_{0.08f, 0.09f, 0.11f};
    Vec3 rt_sun_direction_yup_{0.35f, 0.85f, 0.38f};
    Vec3 rt_sun_color_linear_{0.0f, 0.0f, 0.0f};
    bool rt_has_sun_light_ = false;
    u32 rt_translucent_world_batch_count_ = 0u;
    std::unordered_map<u32, std::vector<Vec3>> rt_tracked_world_slices_;
    std::unordered_map<u32, std::size_t> rt_dirty_world_slice_index_;
    std::vector<rhi::RtVertexMotionSlice> rt_dirty_world_slices_;
    std::vector<Vec3> rt_dirty_world_prev_pos_;
    std::unordered_map<u64, std::vector<Vec3>> rt_prev_dyn_entity_verts_;
    std::unordered_map<u64, std::vector<Vec3>> rt_cur_dyn_entity_verts_;
    std::vector<Vec3> scratch_remote_prev_pos_;
    std::vector<Vec3> scratch_merged_prev_pos_;
    std::vector<Vec3> rt_frame_dyn_prev_pos_;
    bool rt_has_prev_camera_ = false;
    Vec3 rt_prev_cam_pos_yup_{};
    f32 rt_prev_cam_yaw_ = 0.0f;
    f32 rt_prev_cam_pitch_ = 0.0f;

    // Half-Life sentences.txt parser & sequential voice playback queue
    struct QueuedVoiceClip {
        std::string clip_path;
        Vec3 position_yup{};
        f32 volume = 1.0f;
        f32 pitch = 1.0f;
        f32 start_frac = 0.0f;
        f32 end_frac = 1.0f;
        f32 time_compress = 0.0f;
        f32 pause_after_s = 0.0f;
        bool pause_only = false;
        bool spatial = true;
        i32 entity_id = 0;
    };
    std::unordered_map<i32, u32> ambient_voices_;
    u32 gauss_charge_voice_ = 0u;
    u32 egon_beam_voice_ = 0u;
    f32 shake_timer_ = 0.0f;
    f32 shake_amplitude_ = 0.0f;

    bool sentences_loaded_ = false;
    bool titles_loaded_ = false;
    formats::TitleMessageTable titles_;
    std::vector<ScreenTitle> screen_titles_;
    std::unordered_map<std::string, std::vector<SentenceToken>> sentences_map_;
    std::deque<QueuedVoiceClip> sentence_queue_;
    u32 sentence_pick_ = 1u;
    f32 sentence_wait_timer_ = 0.0f;
    bool has_suit_ = true;

    int alias_exec_depth_ = 0;
    u32 vm_cached_seq_ = ~0u;
    i32 vm_cached_qframe_ = -1;
    bool vm_cached_mirror_ = false;
    int vm_cached_rot_mode_ = -1;

    struct AsyncDnsState {
        std::mutex mu;
        bool done = false;
        std::optional<net::NetAddress> addr;
        std::string address_text;
        std::string password;
    };
    std::shared_ptr<AsyncDnsState> async_dns_;

    bool ai_studio_open_ = false;
    bool ai_studio_paused_ = false;
    bool ai_studio_step_once_ = false;
    f32 ai_studio_time_scale_ = 1.0f;
    f32 ai_studio_radar_range_u_ = 1024.0f;
    int ai_studio_bot_idx_ = 0;
    AiStudioCamMode ai_studio_cam_mode_ = AiStudioCamMode::Player;
    bool ai_studio_cam_active_ = false;
    Vec3 ai_studio_cam_eye_yup_{};
    f32 ai_studio_cam_yaw_ = 0.0f;
    f32 ai_studio_cam_pitch_ = 0.0f;
    bool ai_studio_show_paths_ = true;
    bool ai_studio_show_nav_ = true;
    bool ai_studio_show_pickups_ = true;
    int active_pip_mode_ = 0;
    i32 active_pip_bot_id_ = -1;
    i32 active_pip_fp_bot_id_ = -1;
    rhi::PipCameraDesc last_pip_desc_{};
    net::UdpSocket ai_studio_udp_;
    mutable std::mutex ai_studio_ffi_mutex_;
    GsrAiStudioSnapshot ai_studio_cached_snapshot_{};
    std::vector<GsrAiStudioCommand> ai_studio_cmd_queue_;

    std::mutex asset_mutex_;
    std::unordered_map<std::string, formats::DecodedTexture> registered_wad_textures_;
    std::unordered_map<std::string, std::vector<u8>> registered_assets_;
    std::vector<u8> loaded_map_bsp_bytes_;
    std::unique_ptr<rhi::Device> device_;
};

} // namespace gsr::runtime
