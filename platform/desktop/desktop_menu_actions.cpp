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

    if (page == Page::Launcher) {
        const int mod_count = static_cast<int>(launcher_mods.size());
        if (selected >= 0 && selected < mod_count) {
            save_per_game_settings(engine);
            const auto& mod = launcher_mods[static_cast<std::size_t>(selected)];
            engine.unload_world();
            const gsr::u32 cnt = engine.set_game_folder(mod.folder_path);
            save_valve_folder(engine.game_folder_path());
            load_per_game_settings(engine);
            page = Page::Main;
            selected = 0;
            status_notice = "LAUNCHED " + mod.display_name + " (" + std::to_string(cnt) + " MAPS)";
            sync_to_engine(engine);
            return false;
        } else if (choice == "PLAY: BUNDLED TEST CHAMBER") {
            if (engine.load_bundled_testchamber()) {
                page = Page::Main;
                open = false;
                status_notice.clear();
            }
        } else if (choice == "GRAPHICS SETTINGS...") {
            graphics_return_page = Page::Launcher;
            page = Page::Graphics;
            selected = 0;
            status_notice.clear();
        } else if (choice == "SELECT HALF-LIFE FOLDER...") {
            if (pick_folder_cb) {
                const auto picked = pick_folder_cb();
                if (!picked.empty()) {
                    (void)engine.set_game_folder(picked);
                    save_valve_folder(engine.game_folder_path());
                    launcher_mods = gsr::runtime::Engine::discover_installed_mods(engine.game_folder_path());
                    launcher_mods_cached_root_ = engine.game_folder_path();
                    launcher_mods_dirty_ = false;
                    status_notice = "FOUND " + std::to_string(launcher_mods.size()) + " GAME(S) IN FOLDER";
                }
            }
        } else if (choice == "QUIT") {
            return true;
        } else if (choice.rfind("PLAY: ", 0) == 0) {
            page = Page::Main;
            selected = 0;
            status_notice.clear();
        }
    } else if (page == Page::Main) {
        if (cmd == "ResumeGame" || choice == "RESUME GAME" || choice == "Resume Game") {
            open = false;
            status_notice.clear();
        } else if (cmd == "OpenNewGameDialog" || choice == "NEW GAME" || choice == "New Game") {
            auto r = engine.start_new_game();
            if (r) {
                cam.yaw = r.value().spawn_yaw_radians;
                cam.pitch = 0.0f;
                open = false;
                status_notice.clear();
            } else {
                status_notice = r.error().message;
            }
        } else if (cmd == "engine map t0a0" || choice == "HAZARD COURSE" || choice == "Hazard Course") {
            auto r = engine.start_hazard_course();
            if (r) {
                cam.yaw = r.value().spawn_yaw_radians;
                cam.pitch = 0.0f;
                open = false;
                status_notice.clear();
            } else {
                status_notice = r.error().message;
            }
        } else if (cmd == "OpenMapBrowser" || choice == "CHAPTERS / MAPS..." || choice == "Maps") {
            page = Page::Maps;
            map_page = 0;
            selected = 0;
            status_notice.clear();
        } else if (cmd == "OpenLoadGameDialog" || cmd == "OpenSaveGameDialog" || choice == "SAVE / LOAD...") {
            page = Page::SaveLoad;
            selected = 0;
            status_notice.clear();
        } else if (cmd == "OpenOptionsDialog" || choice == "Options") {
            engine.open_options_dialog(0);
            status_notice.clear();
        } else if (choice == "OPTIONS & TOOLS...") {
            page = Page::Settings;
            selected = 0;
            status_notice.clear();
        } else if (cmd == "OpenServerBrowser" || choice == "JOIN SERVER (LAN / IP)..." || choice == "Find Servers") {
            engine.open_server_browser_dialog(3);
            status_notice.clear();
        } else if (cmd == "OpenChangeGameDialog" || choice == "SELECT /VALVE/ FOLDER" || choice == "Change Game / Folder") {
            save_per_game_settings(engine);
            engine.unload_world();
            page = Page::Launcher;
            selected = 0;
            status_notice.clear();
        } else if (cmd == "OpenCreateMultiplayerGameDialog" || choice == "HOST SERVER LOBBY..." || choice == "Create Server") {
            engine.open_create_server_dialog();
            status_notice.clear();
        } else if (cmd == "OpenFriendsDialog" || choice == "Friends") {
            engine.open_friends_dialog(0);
            status_notice.clear();
        } else if (cmd == "CaptureBugReport") {
            const auto path = engine.capture_bug_report({}, GSR_VERSION_LABEL);
            status_notice = path.empty() ? "FAILED TO SAVE BUG REPORT" : ("SAVED: " + path.string());
            open_url_in_browser(engine.build_github_bug_url({}, GSR_VERSION_LABEL));
        } else if (cmd == "Disconnect" || cmd == "engine disconnect") {
            engine.unload_world();
            open = true;
            page = Page::Main;
            selected = 0;
            status_notice = "RETURNED TO MAIN MENU";
        } else if (cmd == "Quit" || choice == "QUIT" || choice == "Quit") {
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

void DesktopMenuController::handle_launcher_hover(gsr::runtime::Engine& engine, gsr::f32 mx, gsr::f32 my) {
    if (page != Page::Launcher || !open) return;
    launcher_mouse_x = mx;
    launcher_mouse_y = my;
    sync_to_engine(engine);
}

bool DesktopMenuController::handle_launcher_char(gsr::runtime::Engine& engine, char ch) {
    if (page != Page::Launcher || !open || (!launcher_add_friend_active && !launcher_edit_name_active)) return false;
    if (ch >= 32 && ch <= 126 && launcher_add_friend_input.size() < 48u) {
        launcher_add_friend_input.push_back(ch);
        sync_to_engine(engine);
    }
    return true;
}

bool DesktopMenuController::handle_launcher_backspace(gsr::runtime::Engine& engine) {
    if (page != Page::Launcher || !open || (!launcher_add_friend_active && !launcher_edit_name_active)) return false;
    if (!launcher_add_friend_input.empty()) {
        launcher_add_friend_input.pop_back();
        sync_to_engine(engine);
    }
    return true;
}

void DesktopMenuController::submit_launcher_add_friend(gsr::runtime::Engine& engine) {
    std::string raw = launcher_add_friend_input;
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front()))) raw.erase(raw.begin());
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back()))) raw.pop_back();
    if (raw.empty()) {
        launcher_add_friend_active = false;
        launcher_edit_name_active = false;
        sync_to_engine(engine);
        return;
    }
    if (launcher_edit_name_active) {
        if (raw.size() > 24u) raw.resize(24u);
        engine.friends().set_display_name(raw);
        engine.console().set_cvar("name", raw);
        engine.save_multiplayer_stores(".");
        save_per_game_settings(engine);
        status_notice = "NICKNAME UPDATED: " + engine.friends().identity().account_id;
        launcher_add_friend_input.clear();
        launcher_edit_name_active = false;
        sync_to_engine(engine);
        return;
    }
    gsr::net::NetAddress addr{};
    gsr::u16 tok = 0;
    if (gsr::net::parse_invite_link(raw, addr, tok) || gsr::net::decode_invite_code(raw, addr, tok)) {
        auto jres = engine.join_by_invite_code(raw);
        if (jres) {
            page = Page::Main;
            open = false;
            status_notice = "JOINING INVITE " + addr.to_string();
        } else {
            status_notice = "JOIN FAILED: " + jres.error().message;
        }
    } else {
        (void)engine.friends().send_friend_request(raw);
        engine.save_multiplayer_stores(".");
        status_notice = "ADDED FRIEND: " + raw;
    }
    launcher_add_friend_input.clear();
    launcher_add_friend_active = false;
    sync_to_engine(engine);
}

bool DesktopMenuController::handle_launcher_click(gsr::runtime::Engine& engine, CameraInputState& cam, const std::function<std::filesystem::path()>& pick_folder_cb, gsr::f32 mx, gsr::f32 my) {
    if (page != Page::Launcher || !open) return false;
    launcher_mouse_x = mx;
    launcher_mouse_y = my;
    const auto hit = engine.hit_test_launcher(mx, my);
    using K = gsr::ui::LauncherHitKind;
    switch (hit.kind) {
        case K::Nothing:
            return false;
        case K::TabLibrary:
            launcher_tab = gsr::ui::LauncherTab::Library;
            launcher_add_friend_active = false;
            launcher_edit_name_active = false;
            break;
        case K::TabFriends:
            launcher_tab = gsr::ui::LauncherTab::Friends;
            break;
        case K::TabGraphics:
            launcher_tab = gsr::ui::LauncherTab::Graphics;
            launcher_add_friend_active = false;
            launcher_edit_name_active = false;
            break;
        case K::TabBugReport:
            launcher_tab = gsr::ui::LauncherTab::BugReport;
            launcher_add_friend_active = false;
            launcher_edit_name_active = false;
            break;
        case K::SidebarQuit:
            return true;
        case K::SidebarBrowseFolder: {
            const auto picked = pick_folder_cb ? pick_folder_cb() : std::filesystem::path{};
            if (!picked.empty()) {
                const auto mods = gsr::runtime::Engine::discover_installed_mods(picked);
                const auto target = mods.empty() ? picked : mods.front().folder_path;
                if (engine.set_game_folder(target)) {
                    save_valve_folder(target);
                    status_notice = "LOADED FOLDER (" + std::to_string(mods.size()) + " GAMES FOUND)";
                }
            }
            break;
        }
        case K::AutoDetectSteam: {
            const auto steam_root = gsr::runtime::Engine::discover_steam_halflife_root();
            if (!steam_root.empty()) {
                const auto mods = gsr::runtime::Engine::discover_installed_mods(steam_root);
                if (!mods.empty() && engine.set_game_folder(mods.front().folder_path)) {
                    save_valve_folder(mods.front().folder_path);
                    status_notice = "STEAM AUTO-DETECTED: " + std::to_string(mods.size()) + " GAMES READY";
                }
            } else {
                status_notice = "STEAM HALF-LIFE NOT FOUND - USE GAME FOLDER BUTTON";
            }
            break;
        }
        case K::SelectGameCard:
            if (hit.index >= 0 && static_cast<std::size_t>(hit.index) < launcher_mods.size()) {
                launcher_selected_game = hit.index;
                (void)engine.set_game_folder(launcher_mods[static_cast<std::size_t>(hit.index)].folder_path);
                status_notice = "SELECTED " + launcher_mods[static_cast<std::size_t>(hit.index)].display_name;
            }
            break;
        case K::PlaySelectedGame:
            if (launcher_selected_game >= 0 && static_cast<std::size_t>(launcher_selected_game) < launcher_mods.size()) {
                const auto& mod = launcher_mods[static_cast<std::size_t>(launcher_selected_game)];
                save_per_game_settings(engine);
                if (engine.has_loaded_world()) {
                    engine.unload_world();
                }
                (void)engine.set_game_folder(mod.folder_path);
                save_valve_folder(mod.folder_path);
                load_per_game_settings(engine);
                page = Page::Main;
                selected = 0;
                status_notice.clear();
            }
            break;
        case K::CopyFriendTag:
            copy_text_to_clipboard(engine.friends().identity().account_id);
            status_notice = "COPIED FRIEND TAG: " + engine.friends().identity().account_id;
            break;
        case K::ToggleEditName:
            launcher_edit_name_active = !launcher_edit_name_active;
            launcher_add_friend_active = false;
            launcher_add_friend_input = launcher_edit_name_active ? engine.friends().identity().display_name : std::string{};
            break;
        case K::ToggleAddFriend:
            launcher_add_friend_active = !launcher_add_friend_active;
            launcher_edit_name_active = false;
            if (launcher_add_friend_active) launcher_add_friend_input.clear();
            break;
        case K::SubmitAddFriend:
            submit_launcher_add_friend(engine);
            return false;
        case K::CancelAddFriend:
            launcher_add_friend_active = false;
            launcher_edit_name_active = false;
            launcher_add_friend_input.clear();
            break;
        case K::AcceptFriendRequest: {
            const auto reqs = engine.friends().incoming_requests();
            if (hit.index >= 0 && static_cast<std::size_t>(hit.index) < reqs.size()) {
                (void)engine.friends().accept_friend_request(reqs[static_cast<std::size_t>(hit.index)].from_account_id);
                engine.save_multiplayer_stores(".");
                status_notice = "ACCEPTED FRIEND REQUEST";
            }
            break;
        }
        case K::DeclineFriendRequest: {
            const auto reqs = engine.friends().incoming_requests();
            if (hit.index >= 0 && static_cast<std::size_t>(hit.index) < reqs.size()) {
                (void)engine.friends().decline_friend_request(reqs[static_cast<std::size_t>(hit.index)].from_account_id);
                engine.save_multiplayer_stores(".");
                status_notice = "DECLINED FRIEND REQUEST";
            }
            break;
        }
        case K::FriendJoin: {
            const auto frs = engine.friends().friends();
            if (hit.index >= 0 && static_cast<std::size_t>(hit.index) < frs.size() && !frs[static_cast<std::size_t>(hit.index)].join_address.empty()) {
                const std::string& addr = frs[static_cast<std::size_t>(hit.index)].join_address;
                engine.execute_command("connect " + addr);
                page = Page::Main;
                open = false;
                status_notice = "CONNECTING TO " + addr;
            }
            break;
        }
        case K::FriendInvite: {
            const auto frs = engine.friends().friends();
            if (hit.index >= 0 && static_cast<std::size_t>(hit.index) < frs.size()) {
                if (!engine.is_hosting_server()) {
                    status_notice = "HOST A SERVER FIRST TO INVITE " + frs[static_cast<std::size_t>(hit.index)].display_name;
                    break;
                }
                const std::string code = engine.generate_active_invite_code();
                gsr::net::NetAddress host_addr{};
                gsr::u16 tok = 0;
                (void)gsr::net::decode_invite_code(code, host_addr, tok);
                gsr::net::LobbyInvite inv{};
                inv.map_name = engine.has_loaded_world() ? engine.loaded_world_info().map_name : "de_dust2";
                inv.server_address = host_addr.to_string();
                inv.invite_code = code;
                (void)engine.friends().send_invite(frs[static_cast<std::size_t>(hit.index)].account_id, inv);
                copy_text_to_clipboard(code);
                status_notice = "INVITED " + frs[static_cast<std::size_t>(hit.index)].display_name + " (CODE COPIED: " + code + ")";
            }
            break;
        }
        case K::FriendRemove: {
            const auto frs = engine.friends().friends();
            if (hit.index >= 0 && static_cast<std::size_t>(hit.index) < frs.size()) {
                (void)engine.friends().remove_friend(frs[static_cast<std::size_t>(hit.index)].account_id);
                engine.save_multiplayer_stores(".");
                status_notice = "REMOVED " + frs[static_cast<std::size_t>(hit.index)].display_name;
            }
            break;
        }
        case K::GfxLeftRow: {
            auto& con = engine.console();
            if (hit.index == 0) {
#if defined(_WIN32)
                const std::string cur = con.get_string("r_backend", "auto");
                const char* next = (cur == "auto") ? "dx12" : (cur == "dx12" ? "vulkan" : "auto");
                con.set_cvar("r_backend", next);
                status_notice = std::string("RENDERER SET TO ") + next + " (RESTART TO APPLY)";
#elif defined(__APPLE__)
                const std::string cur = con.get_string("r_backend", "auto");
                const char* next = (cur == "auto") ? "metal" : (cur == "metal" ? "vulkan" : "auto");
                con.set_cvar("r_backend", next);
                status_notice = std::string("RENDERER SET TO ") + next + " (RESTART TO APPLY)";
#else
                con.set_cvar("r_backend", "vulkan");
                status_notice = "VULKAN IS THE ACTIVE LINUX RENDERER";
#endif
            } else if (hit.index == 1) {
                static constexpr std::pair<int, int> kRes[] = {
                    {800,600},{1024,768},{1280,720},{1600,900},{1920,1080},{2560,1440},{3840,2160}
                };
                const int cw = con.get_int("r_width", 1280);
                int next_i = 0;
                for (int i = 0; i < 7; ++i) {
                    if (kRes[i].first == cw) { next_i = (i + 1) % 7; break; }
                }
                con.set_cvar("r_width", std::to_string(kRes[next_i].first));
                con.set_cvar("r_height", std::to_string(kRes[next_i].second));
                status_notice = "RESOLUTION: " + std::to_string(kRes[next_i].first) + "x" + std::to_string(kRes[next_i].second);
            } else if (hit.index == 2) {
                const bool fs = !con.get_bool("r_fullscreen", false);
                con.set_cvar("r_fullscreen", fs ? "1" : "0");
                status_notice = fs ? "DISPLAY MODE: FULLSCREEN" : "DISPLAY MODE: WINDOWED";
            } else if (hit.index == 3) {
                const bool vs = !con.get_bool("gl_vsync", false);
                con.set_cvar("gl_vsync", vs ? "1" : "0");
            } else if (hit.index == 4) {
                static constexpr int kCaps[] = {0, 60, 120, 144, 240, 300};
                const int c = con.get_int("fps_max", 0);
                int ni = 0;
                for (int i = 0; i < 6; ++i) if (kCaps[i] == c) { ni = (i + 1) % 6; break; }
                con.set_cvar("fps_max", std::to_string(kCaps[ni]));
            } else if (hit.index == 5) {
                const int f = static_cast<int>(std::round(con.get_float("default_fov", 90.0f)));
                const int nf = (f >= 115) ? 75 : (f + 5);
                con.set_cvar("default_fov", std::to_string(nf));
            }
            (void)save_desktop_settings(engine);
            break;
        }
        case K::GfxRightRow: {
            auto& con = engine.console();
            if (hit.index == 0) {
                con.set_cvar("r_texture_filter", con.get_bool("r_texture_filter", true) ? "0" : "1");
            } else if (hit.index == 1) {
                const int a = static_cast<int>(std::round(con.get_float("r_anisotropy", 8.0f)));
                const int na = (a >= 16) ? 1 : (a * 2);
                con.set_cvar("r_anisotropy", std::to_string(na));
            } else if (hit.index == 2) {
                const float b = con.get_float("r_lightmap_overbright", 1.85f);
                const float nb = (b >= 2.20f) ? 1.0f : (b + 0.25f);
                con.set_cvar("r_lightmap_overbright", fmt_num(nb));
            } else if (hit.index == 3) {
                con.set_cvar("r_dynamic", con.get_bool("r_dynamic", true) ? "0" : "1");
            } else if (hit.index == 4) {
                con.set_cvar("cl_showfps", con.get_bool("cl_showfps", false) ? "0" : "1");
            } else if (hit.index == 5) {
                const int ng = (con.get_int("net_graph", 0) + 1) % 4;
                con.set_cvar("net_graph", std::to_string(ng));
            }
            (void)save_desktop_settings(engine);
            break;
        }
        case K::GfxResetEngine: {
            auto& con = engine.console();
            con.set_cvar("r_backend", "auto");
            con.set_cvar("r_width", "1280");
            con.set_cvar("r_height", "720");
            con.set_cvar("r_fullscreen", "0");
            con.set_cvar("gl_vsync", "0");
            con.set_cvar("fps_max", "0");
            con.set_cvar("default_fov", "90");
            con.set_cvar("r_texture_filter", "1");
            con.set_cvar("r_anisotropy", "8");
            con.set_cvar("r_lightmap_overbright", "1.85");
            con.set_cvar("r_dynamic", "1");
            con.set_cvar("cl_showfps", "0");
            con.set_cvar("net_graph", "0");
            (void)save_desktop_settings(engine);
            status_notice = "ENGINE GRAPHICS RESET TO DEFAULTS";
            break;
        }
        case K::BugSaveReport: {
            const auto path = engine.capture_bug_report({}, GSR_VERSION_LABEL);
            status_notice = path.empty() ? "COULD NOT WRITE BUG REPORT" : ("SAVED: " + path.string());
            break;
        }
        case K::BugOpenGitHub: {
            const auto path = engine.capture_bug_report({}, GSR_VERSION_LABEL);
            open_url_in_browser(engine.build_github_bug_url({}, GSR_VERSION_LABEL));
            status_notice = path.empty()
                ? "OPENED PRE-FILLED GITHUB BUG FORM"
                : ("OPENED GITHUB FORM + SAVED " + path.filename().string());
            break;
        }
        case K::BugCopySysInfo:
            copy_text_to_clipboard(engine.format_system_diagnostics(GSR_VERSION_LABEL));
            status_notice = "COPIED SYSTEM DIAGNOSTICS TO CLIPBOARD";
            break;
    }
    (void)cam;
    sync_to_engine(engine);
    return false;
}

#if defined(_WIN32) || (defined(GSR_HAS_X11) && GSR_HAS_X11)
std::string build_desktop_window_title(gsr::runtime::Engine& engine, int fps, bool shift_held) {
    const std::string backend = engine.active_backend_display_name();
    if (engine.launcher_state().visible) {
        return "GoldSrc Reborn " GSR_VERSION_LABEL " [" + backend + "] - Launcher";
    }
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
    return engine.is_buy_menu_open() || engine.is_team_menu_open() ||
           engine.is_class_menu_open() || engine.is_radio_menu_open() ||
           engine.is_chat_input_open();
}

int team_menu_option_for_index(int idx) noexcept {
    static constexpr int kOptions[4] = {1, 2, 5, 6};
    return kOptions[((idx % 4) + 4) % 4];
}

#endif

} // namespace gsr::desktop
