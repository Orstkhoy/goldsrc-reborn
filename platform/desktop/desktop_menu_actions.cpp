#include "desktop_common.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#else
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace gsr::desktop {

void DesktopMenuController::adjust_selected(gsr::runtime::Engine& engine, int dir) {
    if (page != Page::Graphics) return;
    sync_to_engine(engine);
    const auto& items = engine.main_menu_state().items;
    if (selected < 0 || static_cast<std::size_t>(selected) >= items.size()) return;
    const std::string choice = items[static_cast<std::size_t>(selected)];
    if (apply_graphics_option(engine, choice, dir)) {
        engine.play_ui_sound(true);
        sync_to_engine(engine);
    }
}

// Returns true if user selected QUIT
bool DesktopMenuController::activate_selected(
    gsr::runtime::Engine& engine,
    CameraInputState& cam,
    const std::function<std::filesystem::path()>& pick_folder_cb
) {
    sync_to_engine(engine);
    const auto& items = engine.main_menu_state().items;
    if (selected < 0 || static_cast<std::size_t>(selected) >= items.size()) return false;
    const std::string choice = items[static_cast<std::size_t>(selected)];
    const auto& cmds = engine.main_menu_state().commands;
    const std::string cmd = (static_cast<std::size_t>(selected) < cmds.size()) ? cmds[static_cast<std::size_t>(selected)] : "";
    engine.play_ui_sound(true);

    if (page == Page::ChangeGame) {
        if (selected < static_cast<int>(installed_games.size())) {
            const auto game = installed_games[static_cast<std::size_t>(selected)];
            if (switch_game_folder(engine, game.folder_path)) {
                page = Page::Main;
                selected = 0;
                status_notice = "SWITCHED TO " + game.display_name;
            } else {
                status_notice = "NO MAPS FOUND FOR " + game.display_name;
            }
        } else if (choice == "AUTO-DETECT STEAM") {
            const auto root = gsr::runtime::Engine::discover_steam_halflife_root();
            const auto games = root.empty() ? std::vector<gsr::runtime::InstalledModInfo>{}
                                            : gsr::runtime::Engine::discover_installed_mods(root);
            if (!games.empty()) {
                installed_games = games;
                selected = 0;
                status_notice = "STEAM: " + std::to_string(games.size()) + " GAME(S) FOUND";
            } else {
                status_notice = "STEAM HALF-LIFE NOT FOUND";
            }
        } else if (choice == "SELECT HALF-LIFE FOLDER...") {
            if (!pick_folder_cb) {
                status_notice = "NO FOLDER PICKER HERE - START WITH --base=/PATH/TO/HALF-LIFE/VALVE";
            } else if (const auto picked = pick_folder_cb(); !picked.empty()) {
                auto games = gsr::runtime::Engine::discover_installed_mods(picked);
                if (!games.empty()) {
                    installed_games = std::move(games);
                    selected = 0;
                    status_notice = "FOUND " + std::to_string(installed_games.size()) + " GAME(S) - CHOOSE ONE";
                } else if (switch_game_folder(engine, picked)) {
                    page = Page::Main;
                    selected = 0;
                    status_notice = "LOADED " + picked.filename().string();
                } else {
                    status_notice = "NO GAME FOUND IN THAT FOLDER";
                }
            }
        } else if (choice == "BUNDLED TEST CHAMBER") {
            if (engine.load_bundled_testchamber()) {
                page = Page::Main;
                selected = 0;
                open = false;
                status_notice.clear();
            }
        } else if (choice == "BACK") {
            page = Page::Main;
            selected = 0;
            status_notice.clear();
        }
    } else if (page == Page::Main) {
        // An entry does what its command says. Other games use the same labels for something else: "New Game" of Counter-Strike
        // opens "Create Server".
        const auto is = [&](std::string_view command, std::initializer_list<std::string_view> labels = {}) {
            if (!cmd.empty()) return cmd == command;
            return std::find(labels.begin(), labels.end(), choice) != labels.end();
        };
        if (is("ResumeGame", {"RESUME GAME", "Resume Game"})) {
            open = false;
            status_notice.clear();
        } else if (is("OpenNewGameDialog", {"NEW GAME", "New Game"})) {
            auto r = engine.start_new_game();
            if (r) {
                cam.yaw = r.value().spawn_yaw_radians;
                cam.pitch = 0.0f;
                open = false;
                status_notice.clear();
            } else {
                status_notice = r.error().message;
            }
        } else if (is("engine map t0a0", {"HAZARD COURSE", "Hazard Course"})) {
            auto r = engine.start_hazard_course();
            if (r) {
                cam.yaw = r.value().spawn_yaw_radians;
                cam.pitch = 0.0f;
                open = false;
                status_notice.clear();
            } else {
                status_notice = r.error().message;
            }
        } else if (is("OpenMapBrowser", {"CHAPTERS / MAPS...", "Maps"})) {
            page = Page::Maps;
            map_page = 0;
            selected = 0;
            status_notice.clear();
        } else if (is("OpenLoadGameDialog", {"SAVE / LOAD..."}) || is("OpenSaveGameDialog")) {
            page = Page::SaveLoad;
            selected = 0;
            status_notice.clear();
        } else if (is("OpenOptionsDialog", {"Options"})) {
            engine.open_options_dialog(0);
            status_notice.clear();
        } else if (choice == "OPTIONS & TOOLS...") {
            page = Page::Settings;
            selected = 0;
            status_notice.clear();
        } else if (is("OpenServerBrowser", {"JOIN SERVER (LAN / IP)...", "Find Servers"})) {
            engine.open_server_browser_dialog(3);
            status_notice.clear();
        } else if (is("OpenChangeGameDialog", {"SELECT /VALVE/ FOLDER", "Change Game / Folder"})) {
            open_change_game_page(engine);
        } else if (is("OpenCreateMultiplayerGameDialog", {"HOST SERVER LOBBY...", "Create Server"})) {
            engine.open_create_server_dialog();
            status_notice.clear();
        } else if (is("OpenJoinRoomCodeDialog", {"Join Room Code"})) {
            engine.open_join_room_code_dialog();
            status_notice.clear();
        } else if (is("CaptureBugReport")) {
            const auto path = engine.capture_bug_report({}, GSR_VERSION_LABEL);
            status_notice = path.empty() ? "FAILED TO SAVE BUG REPORT" : ("SAVED: " + path.string());
            open_url_in_browser(engine.build_github_bug_url({}, GSR_VERSION_LABEL));
        } else if (is("Disconnect") || is("engine disconnect")) {
            engine.unload_world();
            open = true;
            page = Page::Main;
            selected = 0;
            status_notice = "RETURNED TO MAIN MENU";
        } else if (is("Quit", {"QUIT", "Quit"})) {
            return true;
        }
    } else if (page == Page::Maps) {
        if (choice == "BACK") {
            page = Page::Main;
            selected = 0;
        } else if (choice == "< PREV PAGE") {
            if (map_page > 0) --map_page;
            selected = 0;
        } else if (choice == "NEXT PAGE >") {
            ++map_page;
            selected = 0;
        } else if (choice.rfind("MAP: ", 0) == 0) {
            const std::string target_fn = choice.substr(5);
            for (const auto& mp : engine.discovered_maps()) {
                if (mp.filename().string() == target_fn) {
                    engine.leave_server_of_others();
                    auto r = engine.load_bsp_file(mp);
                    if (r) {
                        cam.yaw = r.value().spawn_yaw_radians;
                        cam.pitch = 0.0f;
                        page = Page::Main;
                        open = false;
                        status_notice.clear();
                    } else {
                        status_notice = r.error().message;
                    }
                    break;
                }
            }
        }
    } else if (page == Page::SaveLoad) {
        if (choice == "QUICK SAVE (F6)") {
            auto r = engine.save_game("quicksave");
            status_notice = r ? "SAVED QUICKSAVE!" : r.error().message;
        } else if (choice == "QUICK LOAD (F9)") {
            auto r = engine.load_game("quicksave");
            if (r) {
                page = Page::Main;
                open = false;
                status_notice.clear();
            } else {
                status_notice = r.error().message;
            }
        } else if (choice == "BACK") {
            page = Page::Main;
            selected = 0;
        }
    } else if (page == Page::Settings) {
        if (choice == "GRAPHICS SETTINGS...") {
            graphics_return_page = Page::Settings;
            page = Page::Graphics;
            selected = 0;
            status_notice.clear();
        } else if (choice.rfind("VSYNC:", 0) == 0) {
            const bool v = !engine.console().get_bool("gl_vsync", false);
            engine.console().set_cvar("gl_vsync", v ? "1" : "0");
        } else if (choice.rfind("FPS MAX:", 0) == 0) {
            static constexpr int kCaps[] = {0, 60, 120, 144, 240, 360};
            const int cur = static_cast<int>(std::round(engine.console().get_float("fps_max", 0.0f)));
            int next = kCaps[0];
            for (std::size_t i = 0; i < 6; ++i) {
                if (cur == kCaps[i]) { next = kCaps[(i + 1) % 6]; break; }
            }
            engine.console().set_cvar("fps_max", std::to_string(next));
        } else if (choice.rfind("VIEWMODEL HAND:", 0) == 0) {
            const bool rh = !engine.console().get_bool("cl_righthand", true);
            engine.console().set_cvar("cl_righthand", rh ? "1" : "0");
            status_notice = rh ? "VIEWMODEL: RIGHT-HANDED" : "VIEWMODEL: LEFT-HANDED";
        } else if (choice.rfind("AUTO BHOP:", 0) == 0) {
            const bool bh = !engine.console().get_bool("sv_autobunnyhopping", false);
            engine.console().set_cvar("sv_autobunnyhopping", bh ? "1" : "0");
            status_notice = bh ? "AUTO BUNNYHOP: ON" : "AUTO BUNNYHOP: OFF";
        } else if (choice.rfind("VIEWMODEL DEBUGGER:", 0) == 0) {
            const bool v = !engine.console().get_bool("vm_debug", false);
            engine.console().set_cvar("vm_debug", v ? "1" : "0");
        } else if (choice.rfind("VM ROT MODE:", 0) == 0) {
            const int rm = (static_cast<int>(engine.console().get_float("vm_rot_mode", 1.0f)) + 1) % 6;
            engine.console().set_cvar("vm_rot_mode", std::to_string(rm));
        } else if (choice.rfind("VM OFFSET Y:", 0) == 0) {
            static constexpr gsr::f32 kVals[] = {-12.0f, -8.0f, -4.0f, -1.0f, 0.0f, 4.0f};
            const gsr::f32 cur = engine.console().get_float("vm_offset_y", -1.0f);
            gsr::f32 next = kVals[0];
            for (std::size_t i = 0; i < 6; ++i) {
                if (std::abs(cur - kVals[i]) < 0.2f) { next = kVals[(i + 1) % 6]; break; }
            }
            engine.console().set_cvar("vm_offset_y", fmt_num(next));
        } else if (choice.rfind("VM OFFSET Z:", 0) == 0) {
            static constexpr gsr::f32 kVals[] = {-16.0f, -10.0f, -6.0f, 0.0f, 6.0f};
            const gsr::f32 cur = engine.console().get_float("vm_offset_z", 0.0f);
            gsr::f32 next = kVals[0];
            for (std::size_t i = 0; i < 5; ++i) {
                if (std::abs(cur - kVals[i]) < 0.2f) { next = kVals[(i + 1) % 5]; break; }
            }
            engine.console().set_cvar("vm_offset_z", fmt_num(next));
        } else if (choice.rfind("VM FOV:", 0) == 0) {
            static constexpr gsr::f32 kVals[] = {60.0f, 68.0f, 74.0f, 82.0f, 90.0f};
            const gsr::f32 cur = engine.console().get_float("vm_fov", 74.0f);
            gsr::f32 next = kVals[0];
            for (std::size_t i = 0; i < 5; ++i) {
                if (std::abs(cur - kVals[i]) < 0.5f) { next = kVals[(i + 1) % 5]; break; }
            }
            engine.console().set_cvar("vm_fov", fmt_num(next));
        } else if (choice.rfind("NOCLIP:", 0) == 0) {
            engine.execute_command("noclip");
        } else if (choice.rfind("FULLBRIGHT:", 0) == 0) {
            const bool fb = !engine.console().get_bool("r_fullbright", false);
            engine.console().set_cvar("r_fullbright", fb ? "1" : "0");
        } else if (choice == "DUMP VIEWMODEL INFO (LOG)") {
            engine.execute_command("vm_dump");
            status_notice = "VIEWMODEL BBOX & BONES DUMPED TO CONSOLE (~)";
        } else if (choice == "RESET VIEWMODEL DEFAULTS") {
            engine.execute_command("vm_reset");
            status_notice = "VIEWMODEL TRANSFORM RESET TO DEFAULTS";
        } else if (choice == "BACK") {
            page = Page::Main;
            selected = 0;
        }
    } else if (page == Page::Graphics) {
        if (choice == "SAVE SETTINGS") {
            status_notice = save_desktop_settings(engine)
                ? "SETTINGS SAVED TO GSR_SETTINGS.CFG"
                : "FAILED TO SAVE GSR_SETTINGS.CFG";
        } else if (choice == "BACK") {
            page = Page::Settings;
            selected = 0;
            status_notice.clear();
        } else {
            apply_graphics_option(engine, choice, 1);
        }
    } else if (page == Page::HostServer) {
        if (choice == "START LAN SERVER") {
            if (!engine.has_loaded_world()) {
                auto r = engine.start_new_game();
                if (r) {
                    cam.yaw = r.value().spawn_yaw_radians;
                    cam.pitch = 0.0f;
                }
            }
            if (engine.has_loaded_world()) {
                const gsr::u32 maxp = static_cast<gsr::u32>(std::clamp(static_cast<int>(engine.console().get_float("maxplayers", 8.0f)), 1, 16));
                auto hr = engine.host_lan_server(27015, maxp);
                if (hr) {
                    open = false;
                    page = Page::Main;
                    status_notice.clear();
                } else {
                    status_notice = hr.error().message;
                }
            } else {
                status_notice = "SELECT /VALVE/ FOLDER FIRST BEFORE HOSTING";
            }
        } else if (choice.rfind("GAME MODE:", 0) == 0) {
            const std::string cur = engine.console().get_string("mp_gamemode", "dm");
            const char* next = (cur == "dm") ? "tdm" : (cur == "tdm" ? "coop" : "dm");
            engine.console().set_cvar("mp_gamemode", next);
        } else if (choice.rfind("FRAG LIMIT:", 0) == 0) {
            const int cur = static_cast<int>(engine.console().get_float("mp_fraglimit", 20.0f));
            const int next = (cur == 0) ? 10 : (cur == 10 ? 20 : (cur == 20 ? 30 : (cur == 30 ? 50 : 0)));
            engine.console().set_cvar("mp_fraglimit", std::to_string(next));
        } else if (choice.rfind("TIME LIMIT:", 0) == 0) {
            const int cur = static_cast<int>(engine.console().get_float("mp_timelimit", 10.0f));
            const int next = (cur == 0) ? 5 : (cur == 5 ? 10 : (cur == 10 ? 20 : 0));
            engine.console().set_cvar("mp_timelimit", std::to_string(next));
        } else if (choice.rfind("FRIENDLY FIRE:", 0) == 0) {
            const bool ff = !engine.console().get_bool("mp_friendlyfire", false);
            engine.console().set_cvar("mp_friendlyfire", ff ? "1" : "0");
        } else if (choice.rfind("MAX PLAYERS:", 0) == 0) {
            const int cur = static_cast<int>(engine.console().get_float("maxplayers", 8.0f));
            const int next = (cur == 2) ? 4 : (cur == 4 ? 8 : (cur == 8 ? 12 : (cur == 12 ? 16 : 2)));
            engine.console().set_cvar("maxplayers", std::to_string(next));
        } else if (choice.rfind("BOT QUOTA:", 0) == 0) {
            const int cur = static_cast<int>(engine.console().get_float("bot_quota", 0.0f));
            const int next = (cur == 0) ? 4 : (cur == 4 ? 8 : (cur == 8 ? 10 : (cur == 10 ? 16 : 0)));
            engine.console().set_cvar("bot_quota", std::to_string(next));
        } else if (choice.rfind("BOT DIFFICULTY:", 0) == 0) {
            const int cur = static_cast<int>(engine.console().get_float("bot_difficulty", 1.0f));
            engine.console().set_cvar("bot_difficulty", std::to_string((cur + 1) % 4));
        } else if (choice == "BACK") {
            page = Page::Main;
            selected = 0;
        }
    } else if (page == Page::JoinServer) {
        if (choice == "JOIN LOCALHOST (127.0.0.1:27015)") {
            auto cr = engine.connect_to_server("127.0.0.1:27015");
            if (cr) {
                page = Page::Main;
                open = false;
                status_notice.clear();
            } else {
                status_notice = cr.error().message;
            }
        } else if (choice == "SCAN LAN SERVERS") {
            engine.start_lan_scan();
            status_notice = "LAN SCAN SENT ON UDP 27015";
        } else if (choice.rfind("LAN: ", 0) == 0) {
            const auto sep = choice.find(" | ");
            const std::string addr = (sep != std::string::npos) ? choice.substr(5, sep - 5) : choice.substr(5);
            auto cr = engine.connect_to_server(addr);
            if (cr) {
                page = Page::Main;
                open = false;
                status_notice.clear();
            } else {
                status_notice = cr.error().message;
            }
        } else if (choice == "DISCONNECT") {
            engine.disconnect_multiplayer();
            status_notice = "DISCONNECTED FROM SERVER";
        } else if (choice == "BACK") {
            page = Page::Main;
            selected = 0;
        }
    }
    sync_to_engine(engine);
    return false;
}

void DesktopMenuController::open_change_game_page(gsr::runtime::Engine& engine) {
    // The running game stays loaded until another one is actually chosen, so BACK / ESC is always safe.
    installed_games = gsr::runtime::Engine::discover_installed_mods(engine.game_folder_path());
    page = Page::ChangeGame;
    selected = 0;
    status_notice.clear();
}

bool DesktopMenuController::switch_game_folder(gsr::runtime::Engine& engine, const std::filesystem::path& folder) {
    save_per_game_settings(engine);
    engine.unload_world();
    if (engine.set_game_folder(folder) == 0u) return false;
    save_valve_folder(engine.game_folder_path());
    load_per_game_settings(engine);
    return true;
}

#if defined(_WIN32) || (defined(GSR_HAS_X11) && GSR_HAS_X11)
std::string build_desktop_window_title(gsr::runtime::Engine& engine, int fps, bool shift_held) {
    const std::string backend = engine.active_backend_display_name();
    const std::string game_title = engine.mod_manifest().game_title.empty()
        ? std::string("Half-Life")
        : engine.mod_manifest().game_title;
    if (!engine.has_loaded_world()) {
        return game_title + " - GoldSrc Reborn " GSR_VERSION_LABEL " [" + backend + "] | Main Menu";
    }
    const auto& wi = engine.loaded_world_info();
    const int spd = static_cast<int>(std::round(engine.player().horizontal_speed_ups()));
    const int fov = static_cast<int>(std::round(engine.console().get_float("default_fov", 90.0f)));
    const bool is_cs = (engine.mod_manifest().kind == gsr::formats::ModKind::CounterStrike);
    const char* mode = engine.is_noclip()
        ? "NOCLIP"
        : (shift_held ? (is_cs ? "SILENT WALK" : "SPRINT") : "WALK");
    std::string wep;
    if (engine.mod_arsenal().is_active()) {
        if (const auto* def = engine.mod_arsenal().active_def()) {
            wep = def->display_name;
        }
    }
    if (wep.empty()) {
        wep = engine.weapons().active_spec().display_name;
    }
    const std::string use_hint = engine.world_sim().has_nearby_usable() ? " | [E] USE" : "";
    const std::string mp_tag = engine.is_multiplayer_connected()
        ? (" | MP " + std::to_string(engine.net_client().ping_ms()) + "ms")
        : "";
    return game_title + " - GoldSrc Reborn " GSR_VERSION_LABEL " [" + backend + "] | " + wi.map_name + " | " + wep + mp_tag +
           " | " + mode + " | FOV " + std::to_string(fov) + " | " + std::to_string(fps) + " FPS | " + std::to_string(spd) +
           " ups" + use_hint + " | LMB Fire | RMB Alt | F Light | ESC Menu | ~ Console";
}
#endif

#if defined(_WIN32) || (defined(GSR_HAS_X11) && GSR_HAS_X11)

bool is_gameplay_overlay_open(const gsr::runtime::Engine& engine) noexcept {
    return engine.is_gameplay_overlay_open();
}

int team_menu_option_for_index(int idx) noexcept {
    static constexpr int kOptions[4] = {1, 2, 5, 6};
    return kOptions[((idx % 4) + 4) % 4];
}

#endif

} // namespace gsr::desktop
