#include "macos_menu.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>

namespace gsr::macos_desktop {

std::vector<gsr::rhi::BackendType> available_macos_backends() {
    std::vector<gsr::rhi::BackendType> out;
    out.push_back(gsr::rhi::BackendType::Auto);
    if (gsr::rhi::is_metal_compiled_in()) {
        out.push_back(gsr::rhi::BackendType::Metal);
    }
    if (gsr::rhi::is_vulkan_compiled_in()) {
        out.push_back(gsr::rhi::BackendType::Vulkan);
    }
    return out;
}

gsr::rhi::BackendType read_saved_backend_from_cfg(const std::filesystem::path& cfg_path) {
    std::ifstream f(cfg_path);
    if (!f) {
        return gsr::rhi::BackendType::Auto;
    }
    std::string line;
    while (std::getline(f, line)) {
        std::size_t start = 0;
        while (start < line.size() && std::isspace(static_cast<unsigned char>(line[start]))) {
            ++start;
        }
        if (start >= line.size()) {
            continue;
        }
        if (line[start] == '#' || (line[start] == '/' && start + 1 < line.size() && line[start + 1] == '/')) {
            continue;
        }
        std::string_view sv(line.data() + start, line.size() - start);
        if (sv.starts_with("r_backend") && sv.size() > 9 && std::isspace(static_cast<unsigned char>(sv[9]))) {
            if (auto parsed = gsr::rhi::parse_backend_type(sv.substr(9)); parsed && *parsed != gsr::rhi::BackendType::Null) {
                return *parsed;
            }
        }
    }
    return gsr::rhi::BackendType::Auto;
}

void ensure_desktop_graphics_cvars(gsr::runtime::Engine& engine, gsr::u32 init_w, gsr::u32 init_h, bool init_fs) {
    auto& con = engine.console();
    if (!con.find_cvar("r_backend")) {
        con.register_cvar("r_backend", "auto", "Preferred graphics API on next launch (auto|metal|vulkan)");
    }
    con.register_cvar("r_fullscreen", init_fs ? "1" : "0", "Enable fullscreen display mode (0/1)");
    con.register_cvar("r_width", std::to_string(init_w), "Windowed display width in points");
    con.register_cvar("r_height", std::to_string(init_h), "Windowed display height in points");
    con.register_cvar("r_texture_filter", "1", "Texture filtering mode (1 = Linear, 0 = Nearest retro)");
    con.register_cvar("r_anisotropy", "8", "Anisotropic texture filtering level (1/2/4/8/16)");
    con.register_cvar("r_dynamic", "1", "Enable dynamic lighting (0/1)");
}

bool save_desktop_settings(const gsr::runtime::Engine& engine) {
    std::ofstream f("gsr_settings.cfg", std::ios::trunc);
    if (!f) {
        return false;
    }
    const auto& con = engine.console();
    const auto saved_be = gsr::rhi::parse_backend_type(con.get_string("r_backend", "auto")).value_or(gsr::rhi::BackendType::Auto);
    f << "// GoldSrc Reborn macOS Desktop Settings\n";
    f << "r_backend " << gsr::rhi::to_string(saved_be == gsr::rhi::BackendType::Null ? gsr::rhi::BackendType::Auto : saved_be) << "\n";
    f << "r_fullscreen " << (con.get_bool("r_fullscreen", false) ? 1 : 0) << "\n";
    f << "r_width " << static_cast<int>(std::round(con.get_float("r_width", 1280.0f))) << "\n";
    f << "r_height " << static_cast<int>(std::round(con.get_float("r_height", 720.0f))) << "\n";
    f << "gl_vsync " << (con.get_bool("gl_vsync", false) ? 1 : 0) << "\n";
    f << "fps_max " << static_cast<int>(std::round(con.get_float("fps_max", 0.0f))) << "\n";
    f << "default_fov " << static_cast<int>(std::round(con.get_float("default_fov", 90.0f))) << "\n";
    f << "r_texture_filter " << (con.get_bool("r_texture_filter", true) ? 1 : 0) << "\n";
    f << "r_anisotropy " << static_cast<int>(std::round(con.get_float("r_anisotropy", 8.0f))) << "\n";
    f << "r_overbright " << con.get_string("r_overbright", "1.85") << "\n";
    f << "r_dynamic " << (con.get_bool("r_dynamic", true) ? 1 : 0) << "\n";
    f << "r_fullbright " << (con.get_bool("r_fullbright", false) ? 1 : 0) << "\n";
    f << "cl_righthand " << (con.get_bool("cl_righthand", true) ? 1 : 0) << "\n";
    f << "vm_fov " << con.get_string("vm_fov", "74.0") << "\n";
    f << "sv_autobunnyhopping " << (con.get_bool("sv_autobunnyhopping", false) ? 1 : 0) << "\n";
    f << "sensitivity " << con.get_string("sensitivity", "3.0") << "\n";
    f << "volume " << con.get_string("volume", "0.80") << "\n";
    return static_cast<bool>(f);
}

void load_desktop_settings(gsr::runtime::Engine& engine, gsr::u32 init_w, gsr::u32 init_h, bool init_fs) {
    ensure_desktop_graphics_cvars(engine, init_w, init_h, init_fs);
    std::ifstream f("gsr_settings.cfg");
    if (!f) {
        return;
    }
    std::string line;
    while (std::getline(f, line)) {
        std::size_t start = 0;
        while (start < line.size() && std::isspace(static_cast<unsigned char>(line[start]))) {
            ++start;
        }
        if (start >= line.size()) continue;
        if (line[start] == '#' || (line[start] == '/' && start + 1 < line.size() && line[start + 1] == '/')) {
            continue;
        }
        engine.execute_command(line.substr(start));
    }
}

bool is_gameplay_overlay_open(const gsr::runtime::Engine& engine) noexcept {
    return engine.is_buy_menu_open() || engine.is_team_menu_open() ||
           engine.is_class_menu_open() || engine.is_radio_menu_open() ||
           engine.is_chat_input_open();
}

int team_menu_option_for_index(int idx) noexcept {
    static constexpr int kOptions[4] = {1, 2, 5, 6};
    return kOptions[((idx % 4) + 4) % 4];
}


std::string backend_label(const gsr::runtime::Engine& engine) {
    if (const auto* dev = engine.gpu_device()) {
        const auto name = gsr::rhi::to_string(dev->info().backend);
        std::string out(name);
        for (char& c : out) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        return out;
    }
    return "METAL";
}

void MacMenuController::load_saved_valve_folder(gsr::runtime::Engine& engine) {
    if (!engine.game_folder_path().empty()) return;
    std::ifstream f("gsr_valve_path.txt");
    std::string saved;
    if (std::getline(f, saved) && !saved.empty()) {
        (void)engine.set_game_folder(saved);
    }
}

void MacMenuController::save_valve_folder(const std::filesystem::path& path) {
    std::ofstream f("gsr_valve_path.txt", std::ios::trunc);
    if (f) f << path.string();
}

std::string MacMenuController::fmt_num(gsr::f32 v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f", v);
    return std::string(buf);
}

bool MacMenuController::handle_escape(gsr::runtime::Engine& engine) {
    if (page == Page::Graphics) {
        page = Page::Settings;
        selected = 0;
        sync_to_engine(engine);
        return false;
    }
    if (page != Page::Main) {
        page = Page::Main;
        selected = 0;
        sync_to_engine(engine);
        return false;
    }
    if (engine.has_loaded_world()) {
        open = false;
        sync_to_engine(engine);
        return true;
    }
    return false;
}

void MacMenuController::sync_to_engine(gsr::runtime::Engine& engine) {
    gsr::ui::MainMenuState m{};
    m.visible = open;
    m.in_game = engine.has_loaded_world();
    m.is_cstrike = (engine.mod_manifest().kind == gsr::formats::ModKind::CounterStrike);
    m.is_dialog = (page != Page::Main);
    m.title = engine.mod_manifest().game_title.empty() ? "HALF-LIFE" : engine.mod_manifest().game_title;
    for (char& c : m.title) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }

    if (page == Page::Maps) {
        m.subtitle = "GOLDSRC REBORN " GSR_VERSION_LABEL "  -  MAP BROWSER";
        m.dialog_title = "CHAPTERS / MAPS";
    } else if (page == Page::SaveLoad) {
        m.subtitle = "GOLDSRC REBORN " GSR_VERSION_LABEL "  -  SAVE / LOAD";
        m.dialog_title = "LOAD / SAVE GAME";
    } else if (page == Page::Settings) {
        m.subtitle = "GOLDSRC REBORN " GSR_VERSION_LABEL "  -  SETTINGS & VIEWMODEL DEBUGGER";
        m.dialog_title = "OPTIONS";
    } else if (page == Page::Graphics) {
        m.subtitle = "GOLDSRC REBORN " GSR_VERSION_LABEL "  -  GRAPHICS SETTINGS";
        m.dialog_title = "GRAPHICS SETTINGS";
    } else if (page == Page::HostServer) {
        m.subtitle = "GOLDSRC REBORN " GSR_VERSION_LABEL "  -  HOST GAME LOBBY";
        m.dialog_title = "CREATE SERVER";
    } else if (page == Page::JoinServer) {
        m.subtitle = "GOLDSRC REBORN " GSR_VERSION_LABEL "  -  JOIN SERVER (LAN / IP)";
        m.dialog_title = "FIND SERVERS";
    } else {
        m.subtitle = "GOLDSRC REBORN " GSR_VERSION_LABEL "  [" + backend_label(engine) + "]";
    }

    if (!status_notice.empty()) {
        m.folder_status = status_notice;
    } else if (!engine.game_folder_path().empty()) {
        m.folder_status = "VALVE FOLDER: " + engine.game_folder_path().filename().string() +
                          "  (" + std::to_string(engine.discovered_maps().size()) + " MAPS READY)";
    } else {
        m.folder_status = "NO /VALVE/ FOLDER SELECTED - CLICK SELECT /VALVE/ FOLDER BELOW";
    }
    m.hint_line = "UP/DOWN OR MOUSE  |  ENTER/CLICK SELECT  |  ESC BACK/RESUME  |  F6/F9 SAVE/LOAD  |  F11 FULLSCREEN  |  ~ CONSOLE";

    if (page == Page::Main) {
        const auto& gm = engine.game_menu_entries();
        bool has_change_game = false;
        bool has_maps = false;
        for (const auto& entry : gm) {
            if (entry.only_in_game && !m.in_game) continue;
            if (entry.not_in_game && m.in_game) continue;
            if (entry.only_multi && !engine.is_multiplayer_connected()) continue;
            if (entry.label.empty()) continue;
            m.items.push_back(entry.label);
            m.commands.push_back(entry.command);
            if (entry.command == "OpenChangeGameDialog") has_change_game = true;
            if (entry.command == "OpenMapBrowser") has_maps = true;
        }
        if (!has_maps) {
            m.items.push_back("Maps");
            m.commands.push_back("OpenMapBrowser");
        }
        if (!has_change_game) {
            m.items.push_back("Change Game / Folder");
            m.commands.push_back("OpenChangeGameDialog");
        }
    } else if (page == Page::Maps) {
        const auto& maps = engine.discovered_maps();
        constexpr int kPerPage = 8;
        const int total_pages = std::max(1, (static_cast<int>(maps.size()) + kPerPage - 1) / kPerPage);
        map_page = std::clamp(map_page, 0, total_pages - 1);
        const int start = map_page * kPerPage;
        const int end = std::min(static_cast<int>(maps.size()), start + kPerPage);
        for (int i = start; i < end; ++i) {
            m.items.push_back("MAP: " + maps[static_cast<std::size_t>(i)].filename().string());
        }
        if (maps.empty()) {
            m.items.push_back("(NO MAPS - SELECT /VALVE/ FOLDER FIRST)");
        }
        if (map_page > 0) m.items.push_back("< PREV PAGE");
        if (map_page + 1 < total_pages) m.items.push_back("NEXT PAGE >");
        m.items.push_back("BACK");
    } else if (page == Page::SaveLoad) {
        m.items.push_back("QUICK SAVE (F6)");
        m.items.push_back("QUICK LOAD (F9)");
        m.items.push_back("BACK");
    } else if (page == Page::Settings) {
        const bool vsync = engine.console().get_bool("gl_vsync", false);
        const int fps_cap = static_cast<int>(std::round(engine.console().get_float("fps_max", 0.0f)));
        const bool vm_dbg = engine.console().get_bool("vm_debug", false);
        const int vm_rm = std::clamp(static_cast<int>(engine.console().get_float("vm_rot_mode", 1.0f)), 0, 5);
        const gsr::f32 vm_oy = engine.console().get_float("vm_offset_y", -1.0f);
        const gsr::f32 vm_oz = engine.console().get_float("vm_offset_z", 0.0f);
        const gsr::f32 vm_fov = engine.console().get_float("vm_fov", 74.0f);
        const bool noclip = engine.player().is_noclip();
        const bool fb = engine.console().get_bool("r_fullbright", false);
        const bool righthand = engine.console().get_bool("cl_righthand", true);
        const bool autobhop = engine.console().get_bool("sv_autobunnyhopping", false);

        m.items.push_back("GRAPHICS SETTINGS...");
        m.items.push_back(std::string("VSYNC: ") + (vsync ? "ON (LOCKED)" : "OFF (UNCAPPED)"));
        m.items.push_back(std::string("FPS MAX: ") + (fps_cap <= 0 ? "UNCAPPED" : std::to_string(fps_cap) + " FPS"));
        m.items.push_back(std::string("VIEWMODEL HAND: ") + (righthand ? "RIGHT" : "LEFT"));
        m.items.push_back(std::string("AUTO BHOP: ") + (autobhop ? "ON" : "OFF"));
        m.items.push_back(std::string("VIEWMODEL DEBUGGER: ") + (vm_dbg ? "ON" : "OFF"));
        m.items.push_back("VM ROT MODE: " + std::to_string(vm_rm) + "  (CYCLE 0..5)");
        m.items.push_back("VM OFFSET Y: " + fmt_num(vm_oy) + "  (CYCLE)");
        m.items.push_back("VM OFFSET Z: " + fmt_num(vm_oz) + "  (CYCLE)");
        m.items.push_back("VM FOV: " + fmt_num(vm_fov) + " DEG  (CYCLE)");
        m.items.push_back(std::string("NOCLIP: ") + (noclip ? "ON" : "OFF"));
        m.items.push_back(std::string("FULLBRIGHT: ") + (fb ? "ON" : "OFF"));
        m.items.push_back("DUMP VIEWMODEL INFO (LOG)");
        m.items.push_back("RESET VIEWMODEL DEFAULTS");
        m.items.push_back("BACK");
    } else if (page == Page::Graphics) {
        const bool fullscreen = engine.console().get_bool("r_fullscreen", false);
        const bool vsync = engine.console().get_bool("gl_vsync", false);
        const int fps_cap = static_cast<int>(std::round(engine.console().get_float("fps_max", 0.0f)));
        const int fov = static_cast<int>(std::round(engine.console().get_float("default_fov", 90.0f)));
        const bool linear_filter = engine.console().get_bool("r_texture_filter", true);
        const int aniso = static_cast<int>(std::round(engine.console().get_float("r_anisotropy", 8.0f)));
        const gsr::f32 overbright = engine.console().get_float("r_overbright", 1.85f);
        const bool dynamic_light = engine.console().get_bool("r_dynamic", true);
        const bool fb = engine.console().get_bool("r_fullbright", false);
        const bool righthand = engine.console().get_bool("cl_righthand", true);
        const int vm_fov = static_cast<int>(std::round(engine.console().get_float("vm_fov", 74.0f)));

        char ob_buf[32];
        std::snprintf(ob_buf, sizeof(ob_buf), "%.2fX", overbright);

        const auto active_be = engine.active_graphics_backend();
        const auto selected_be = gsr::rhi::parse_backend_type(
            engine.console().get_string("r_backend", "auto")
        ).value_or(gsr::rhi::BackendType::Auto);
        std::string renderer_label;
        if (selected_be == gsr::rhi::BackendType::Auto) {
            renderer_label = std::string("AUTO (") +
                             std::string(gsr::rhi::backend_display_name(active_be)) + ")";
        } else {
            renderer_label = std::string(gsr::rhi::backend_display_name(selected_be));
            if (selected_be != active_be) {
                renderer_label += " (RESTART)";
            }
        }
        m.items.push_back("RENDERER: " + renderer_label);
        m.items.push_back(std::string("DISPLAY MODE: ") + (fullscreen ? "FULLSCREEN (F11)" : "WINDOWED (F11)"));
        m.items.push_back(std::string("VSYNC: ") + (vsync ? "ON (LOCKED)" : "OFF (UNCAPPED)"));
        m.items.push_back(std::string("FPS MAX: ") + (fps_cap <= 0 ? "UNCAPPED" : std::to_string(fps_cap)));
        m.items.push_back("FIELD OF VIEW: " + std::to_string(fov) + " DEG");
        m.items.push_back(std::string("TEXTURE FILTER: ") + (linear_filter ? "LINEAR" : "NEAREST (RETRO)"));
        m.items.push_back(std::string("ANISOTROPIC FILTER: ") + (aniso <= 1 ? "OFF" : std::to_string(aniso) + "X"));
        m.items.push_back(std::string("LIGHTMAP OVERBRIGHT: ") + ob_buf);
        m.items.push_back(std::string("DYNAMIC LIGHTING: ") + (dynamic_light ? "ON" : "OFF"));
        m.items.push_back(std::string("FULLBRIGHT: ") + (fb ? "ON" : "OFF"));
        m.items.push_back(std::string("VIEWMODEL HAND: ") + (righthand ? "RIGHT" : "LEFT"));
        m.items.push_back("VIEWMODEL FOV: " + std::to_string(vm_fov) + " DEG");
        m.items.push_back("SAVE SETTINGS");
        m.items.push_back("BACK");
    } else if (page == Page::HostServer) {
        const std::string gm = engine.console().get_string("mp_gamemode", "dm");
        const int fl = static_cast<int>(engine.console().get_float("mp_fraglimit", 20.0f));
        const int tl = static_cast<int>(engine.console().get_float("mp_timelimit", 10.0f));
        const bool ff = engine.console().get_bool("mp_friendlyfire", false);
        const int maxp = static_cast<int>(engine.console().get_float("maxplayers", 8.0f));
        const int bq = static_cast<int>(engine.console().get_float("bot_quota", 0.0f));
        const int bd = std::clamp(static_cast<int>(engine.console().get_float("bot_difficulty", 1.0f)), 0, 3);
        static constexpr const char* kDiffLabels[] = {"EASY", "NORMAL", "HARD", "EXPERT"};

        m.items.push_back("START LAN SERVER");
        m.items.push_back("GAME MODE: " + (gm == "tdm" ? std::string("TEAM DEATHMATCH") : (gm == "coop" ? std::string("CO-OP") : std::string("DEATHMATCH"))));
        m.items.push_back("FRAG LIMIT: " + (fl <= 0 ? std::string("UNLIMITED") : std::to_string(fl)));
        m.items.push_back("TIME LIMIT: " + (tl <= 0 ? std::string("UNLIMITED") : std::to_string(tl) + " MIN"));
        m.items.push_back(std::string("FRIENDLY FIRE: ") + (ff ? "ON" : "OFF"));
        m.items.push_back("MAX PLAYERS: " + std::to_string(maxp));
        m.items.push_back("BOT QUOTA: " + (bq > 0 ? std::to_string(bq) : std::string("OFF")));
        m.items.push_back(std::string("BOT DIFFICULTY: ") + kDiffLabels[bd]);
        m.items.push_back("BACK");
    } else if (page == Page::JoinServer) {
        m.items.push_back("JOIN LOCALHOST (127.0.0.1:27015)");
        m.items.push_back("SCAN LAN SERVERS");
        for (const auto& s : engine.lan_servers()) {
            std::string tag = (s.game_mode == gsr::net::GameMode::TeamDeathmatch) ? "[TDM] "
                            : (s.game_mode == gsr::net::GameMode::Coop ? "[COOP] " : "[DM] ");
            if (s.password_protected) tag += "[LOCK] ";
            m.items.push_back("LAN: " + s.address.to_string() + " | " + tag + s.hostname + " (" + s.map_name + ")");
        }
        if (engine.is_multiplayer_connected()) {
            m.items.push_back("DISCONNECT");
        }
        m.items.push_back("BACK");
    }

    if (selected < 0) selected = static_cast<int>(m.items.size()) - 1;
    if (selected >= static_cast<int>(m.items.size())) selected = 0;
    m.selected_index = selected;
    engine.set_main_menu_state(std::move(m));
}

bool MacMenuController::activate_selected(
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

    if (page == Page::Main) {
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
            page = Page::JoinServer;
            selected = 0;
            engine.start_lan_scan();
            status_notice = "SCANNING LAN (OR TYPE 'CONNECT IP:PORT' IN ~ CONSOLE)";
        } else if (cmd == "OpenChangeGameDialog" || choice == "SELECT /VALVE/ FOLDER" || choice == "Change Game / Folder") {
            if (pick_folder_cb) {
                const auto picked = pick_folder_cb();
                if (!picked.empty()) {
                    const gsr::u32 count = engine.set_game_folder(picked);
                    if (count > 0) {
                        save_valve_folder(engine.game_folder_path());
                        status_notice = "LOADED " + engine.mod_manifest().game_title + " (" + std::to_string(count) + " MAPS)";
                    } else {
                        status_notice = "NO .BSP MAPS FOUND IN SELECTED FOLDER";
                    }
                }
            } else {
                status_notice = "RUN WITH --base=/PATH/TO/HALF-LIFE OR --game=cstrike";
            }
        } else if (cmd == "OpenCreateMultiplayerGameDialog" || choice == "HOST SERVER LOBBY..." || choice == "Create Server") {
            page = Page::HostServer;
            selected = 0;
            status_notice = "CONFIGURE MODE & RULES, THEN SELECT START LAN SERVER";
        } else if (cmd == "Disconnect" || cmd == "engine disconnect") {
            engine.disconnect_multiplayer();
            status_notice = "DISCONNECTED";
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
        if (choice.rfind("RENDERER:", 0) == 0) {
            const auto backends = available_macos_backends();
            const auto cur_be = gsr::rhi::parse_backend_type(
                engine.console().get_string("r_backend", "auto")
            ).value_or(gsr::rhi::BackendType::Auto);
            const int n = static_cast<int>(backends.size());
            int idx = 0;
            for (int i = 0; i < n; ++i) {
                if (backends[static_cast<std::size_t>(i)] == cur_be) {
                    idx = i;
                    break;
                }
            }
            const auto next_be = backends[static_cast<std::size_t>((idx + 1) % n)];
            engine.console().set_cvar("r_backend", std::string(gsr::rhi::to_string(next_be)));
            (void)save_desktop_settings(engine);
            const auto active_be = engine.active_graphics_backend();
            if (next_be != gsr::rhi::BackendType::Auto && next_be != active_be) {
                status_notice = std::string("RENDERER: ") +
                                std::string(gsr::rhi::backend_display_name(next_be)) +
                                " (SAVED - RESTART TO APPLY)";
            } else {
                status_notice = std::string("RENDERER: ") +
                                std::string(gsr::rhi::backend_display_name(next_be)) + " (SAVED)";
            }
        } else if (choice.rfind("DISPLAY MODE:", 0) == 0) {
            const bool fs = !engine.console().get_bool("r_fullscreen", false);
            engine.console().set_cvar("r_fullscreen", fs ? "1" : "0");
            (void)save_desktop_settings(engine);
            status_notice = fs ? "DISPLAY MODE: FULLSCREEN" : "DISPLAY MODE: WINDOWED";
        } else if (choice.rfind("VSYNC:", 0) == 0) {
            const bool v = !engine.console().get_bool("gl_vsync", false);
            engine.console().set_cvar("gl_vsync", v ? "1" : "0");
            (void)save_desktop_settings(engine);
        } else if (choice.rfind("FPS MAX:", 0) == 0) {
            static constexpr int kCaps[] = {0, 60, 120, 144, 240, 360};
            const int cur = static_cast<int>(std::round(engine.console().get_float("fps_max", 0.0f)));
            int next = kCaps[0];
            for (std::size_t i = 0; i < 6; ++i) {
                if (cur == kCaps[i]) { next = kCaps[(i + 1) % 6]; break; }
            }
            engine.console().set_cvar("fps_max", std::to_string(next));
            (void)save_desktop_settings(engine);
        } else if (choice.rfind("FIELD OF VIEW:", 0) == 0) {
            static constexpr int kFovs[] = {75, 80, 90, 100, 110, 120};
            const int cur = static_cast<int>(std::round(engine.console().get_float("default_fov", 90.0f)));
            int next = kFovs[0];
            for (std::size_t i = 0; i < 6; ++i) {
                if (cur == kFovs[i]) { next = kFovs[(i + 1) % 6]; break; }
                if (kFovs[i] > cur) { next = kFovs[i]; break; }
            }
            engine.console().set_cvar("default_fov", std::to_string(next));
            (void)save_desktop_settings(engine);
        } else if (choice.rfind("TEXTURE FILTER:", 0) == 0) {
            const bool lin = !engine.console().get_bool("r_texture_filter", true);
            engine.console().set_cvar("r_texture_filter", lin ? "1" : "0");
            (void)save_desktop_settings(engine);
        } else if (choice.rfind("ANISOTROPIC FILTER:", 0) == 0) {
            static constexpr int kAniso[] = {1, 2, 4, 8, 16};
            const int cur = static_cast<int>(std::round(engine.console().get_float("r_anisotropy", 8.0f)));
            int next = kAniso[0];
            for (std::size_t i = 0; i < 5; ++i) {
                if (cur == kAniso[i]) { next = kAniso[(i + 1) % 5]; break; }
                if (kAniso[i] > cur) { next = kAniso[i]; break; }
            }
            engine.console().set_cvar("r_anisotropy", std::to_string(next));
            (void)save_desktop_settings(engine);
        } else if (choice.rfind("LIGHTMAP OVERBRIGHT:", 0) == 0) {
            static constexpr gsr::f32 kObs[] = {1.0f, 1.5f, 1.85f};
            static constexpr const char* kObStrs[] = {"1.0", "1.5", "1.85"};
            const gsr::f32 cur = engine.console().get_float("r_overbright", 1.85f);
            std::size_t next_idx = 0;
            for (std::size_t i = 0; i < 3; ++i) {
                if (std::abs(cur - kObs[i]) < 0.08f) { next_idx = (i + 1) % 3; break; }
                if (kObs[i] > cur) { next_idx = i; break; }
            }
            engine.console().set_cvar("r_overbright", kObStrs[next_idx]);
            (void)save_desktop_settings(engine);
        } else if (choice.rfind("DYNAMIC LIGHTING:", 0) == 0) {
            const bool dyn = !engine.console().get_bool("r_dynamic", true);
            engine.console().set_cvar("r_dynamic", dyn ? "1" : "0");
            (void)save_desktop_settings(engine);
        } else if (choice.rfind("FULLBRIGHT:", 0) == 0) {
            const bool fb = !engine.console().get_bool("r_fullbright", false);
            engine.console().set_cvar("r_fullbright", fb ? "1" : "0");
            (void)save_desktop_settings(engine);
        } else if (choice.rfind("VIEWMODEL HAND:", 0) == 0) {
            const bool rh = !engine.console().get_bool("cl_righthand", true);
            engine.console().set_cvar("cl_righthand", rh ? "1" : "0");
            (void)save_desktop_settings(engine);
        } else if (choice.rfind("VIEWMODEL FOV:", 0) == 0) {
            static constexpr int kVmFovs[] = {60, 68, 74, 82, 90};
            const int cur = static_cast<int>(std::round(engine.console().get_float("vm_fov", 74.0f)));
            int next = kVmFovs[0];
            for (std::size_t i = 0; i < 5; ++i) {
                if (cur == kVmFovs[i]) { next = kVmFovs[(i + 1) % 5]; break; }
                if (kVmFovs[i] > cur) { next = kVmFovs[i]; break; }
            }
            engine.console().set_cvar("vm_fov", std::to_string(next));
            (void)save_desktop_settings(engine);
        } else if (choice == "SAVE SETTINGS") {
            status_notice = save_desktop_settings(engine)
                ? "SETTINGS SAVED TO GSR_SETTINGS.CFG"
                : "FAILED TO SAVE GSR_SETTINGS.CFG";
        } else if (choice == "BACK") {
            page = Page::Settings;
            selected = 0;
            status_notice.clear();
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

std::string build_macos_window_title(gsr::runtime::Engine& engine, int fps, bool shift_held) {
    const std::string game_title = engine.mod_manifest().game_title.empty()
        ? std::string("Half-Life")
        : engine.mod_manifest().game_title;
    const std::string rhi_tag = backend_label(engine);
    if (!engine.has_loaded_world()) {
        return game_title + " - GoldSrc Reborn " GSR_VERSION_LABEL " [" + rhi_tag + "] | Main Menu";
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
    return game_title + " - GoldSrc Reborn " GSR_VERSION_LABEL " [" + rhi_tag + "] | " + wi.map_name +
           " | " + wep + mp_tag + " | " + mode + " | FOV " + std::to_string(fov) +
           " | " + std::to_string(fps) + " FPS | " + std::to_string(spd) + " ups" + use_hint +
           " | LMB Fire | RMB Alt | F Light | ESC Menu | ~ Console";
}

} // namespace gsr::macos_desktop
