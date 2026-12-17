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

void pace_frame_if_capped(const std::chrono::steady_clock::time_point& frame_start, float fps_max) {
    if (fps_max < 10.0f) return;
    const auto target = std::chrono::duration<double>(1.0 / static_cast<double>(fps_max));
    const auto now = std::chrono::steady_clock::now();
    const auto elapsed = now - frame_start;
    if (elapsed < target) {
        const auto rem = target - elapsed;
#ifdef _WIN32
        // Windows std::this_thread::sleep_for uses ~15.6ms OS timer granularity (~64 FPS ceiling!).
        // Use a Windows 10+ high-resolution waitable timer (~0.5ms) with a 1.5ms spin finish.
        // Kept thread_local with RAII CloseHandle so repeated in-process FFI launches on worker
        // threads never leak handles or contend across threads.
        if (rem > std::chrono::microseconds(2000)) {
            struct ScopedHiResTimer {
                HANDLE handle = nullptr;
                ScopedHiResTimer() {
                    handle = CreateWaitableTimerExW(
                        nullptr, nullptr, 0x00000002 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
                }
                ~ScopedHiResTimer() {
                    if (handle != nullptr) {
                        CloseHandle(handle);
                    }
                }
                ScopedHiResTimer(const ScopedHiResTimer&) = delete;
                ScopedHiResTimer& operator=(const ScopedHiResTimer&) = delete;
            };
            thread_local ScopedHiResTimer t_hi_timer;
            if (t_hi_timer.handle != nullptr) {
                const auto sleep_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    rem - std::chrono::microseconds(1500)).count();
                if (sleep_ns > 0) {
                    LARGE_INTEGER due{};
                    due.QuadPart = -(sleep_ns / 100); // relative 100ns units
                    if (SetWaitableTimer(t_hi_timer.handle, &due, 0, nullptr, nullptr, FALSE)) {
                        WaitForSingleObject(t_hi_timer.handle, INFINITE);
                    } else if (rem > std::chrono::milliseconds(16)) {
                        std::this_thread::sleep_for(rem - std::chrono::milliseconds(16));
                    }
                }
            } else if (rem > std::chrono::milliseconds(16)) {
                std::this_thread::sleep_for(rem - std::chrono::milliseconds(16));
            }
        }
#else
        if (rem > std::chrono::milliseconds(2)) {
            std::this_thread::sleep_for(rem - std::chrono::milliseconds(1));
        }
#endif
        while (std::chrono::steady_clock::now() - frame_start < target) {
            std::this_thread::yield();
        }
    }
}

std::vector<gsr::rhi::BackendType> available_desktop_backends() {
    std::vector<gsr::rhi::BackendType> out;
    out.push_back(gsr::rhi::BackendType::Auto);
    if (gsr::rhi::is_dx12_compiled_in()) {
        out.push_back(gsr::rhi::BackendType::DirectX12);
    }
    if (gsr::rhi::is_vulkan_compiled_in()) {
        out.push_back(gsr::rhi::BackendType::Vulkan);
    }
    if (gsr::rhi::is_metal_compiled_in()) {
        out.push_back(gsr::rhi::BackendType::Metal);
    }
    return out;
}

gsr::rhi::BackendType read_saved_backend_from_cfg(const std::filesystem::path& cfg_path) {
    std::ifstream f(cfg_path);
    if (!f && cfg_path == "gsr_engine.cfg") {
        f.open("gsr_settings.cfg");
    }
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

void ensure_desktop_graphics_cvars(gsr::runtime::Engine& engine) {
    auto& con = engine.console();
    auto ensure = [&](const char* name, const char* def, const char* help) {
        if (!con.find_cvar(name)) {
            con.register_cvar(name, def, help);
        }
    };
    ensure("r_backend", "auto", "Preferred graphics API on next launch (auto|dx12|vulkan|metal)");
    ensure("r_width", "1280", "Desktop window width in pixels");
    ensure("r_height", "720", "Desktop window height in pixels");
    ensure("r_fullscreen", "0", "Enable fullscreen display mode (0/1)");
    ensure("r_texture_filter", "1", "Texture filtering mode (1 = Linear, 0 = Nearest retro)");
    ensure("r_anisotropy", "1", "Anisotropic texture filtering level (1/2/4/8/16)");
    ensure("r_dynamic", "1", "Enable dynamic lighting (0/1)");
    ensure("cl_showfps", "0", "Show top-left GoldSrc FPS counter (0/1)");
    ensure("net_graph", "0", "Show live NetGraph HUD (0=off, 1=bar, 2=detailed, 3=compact)");
    ensure("r_speeds", "0", "Show live renderer performance stats (0/1)");
}

void save_per_game_settings(const gsr::runtime::Engine& engine) {
    if (engine.game_folder_path().empty()) return;
    std::ofstream gf(engine.game_folder_path() / "gsr_config.cfg", std::ios::trunc);
    if (!gf) return;
    const auto& con = engine.console();
    gf << "// GoldSrc Reborn Per-Game Settings (" << engine.game_folder_path().filename().string() << ")\n";
    gf << "sensitivity " << con.get_string("sensitivity", "1.0") << "\n";
    gf << "default_fov " << static_cast<int>(std::round(con.get_float("default_fov", 90.0f))) << "\n";
    gf << "cl_righthand " << (con.get_bool("cl_righthand", true) ? 1 : 0) << "\n";
    gf << "vm_fov " << con.get_string("vm_fov", "74.0") << "\n";
    gf << "sv_autobunnyhopping " << (con.get_bool("sv_autobunnyhopping", false) ? 1 : 0) << "\n";
    gf << "sv_lan " << (con.get_bool("sv_lan", true) ? 1 : 0) << "\n";
    gf << "mp_roundtime " << con.get_string("mp_roundtime", "2.0") << "\n";
    gf << "mp_freezetime " << con.get_string("mp_freezetime", "3") << "\n";
    gf << "mp_startmoney " << con.get_string("mp_startmoney", "800") << "\n";
    gf << "mp_winlimit " << con.get_string("mp_winlimit", "16") << "\n";
    gf << engine.serialize_key_bindings();
}

void exec_cfg_file(gsr::runtime::Engine& engine, const std::filesystem::path& path) {
    std::ifstream f(path);
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        std::size_t start = 0;
        while (start < line.size() && std::isspace(static_cast<unsigned char>(line[start]))) ++start;
        if (start >= line.size()) continue;
        if (line[start] == '#' || (line[start] == '/' && start + 1 < line.size() && line[start + 1] == '/')) continue;
        engine.execute_command(line.substr(start));
    }
}

void load_per_game_settings(gsr::runtime::Engine& engine) {
    if (engine.game_folder_path().empty()) return;
    exec_cfg_file(engine, engine.game_folder_path() / "gsr_config.cfg");
}

bool save_desktop_settings(const gsr::runtime::Engine& engine) {
    std::ofstream f("gsr_engine.cfg", std::ios::trunc);
    if (!f) {
        return false;
    }
    const auto& con = engine.console();
    const int rw = std::clamp(static_cast<int>(std::lround(con.get_float("r_width", 1280.0f))), 320, 7680);
    const int rh = std::clamp(static_cast<int>(std::lround(con.get_float("r_height", 720.0f))), 240, 4320);
    const int ng = std::clamp(static_cast<int>(std::lround(con.get_float("net_graph", 0.0f))), 0, 3);
    const auto saved_be = gsr::rhi::parse_backend_type(con.get_string("r_backend", "auto")).value_or(gsr::rhi::BackendType::Auto);
    f << "// GoldSrc Reborn Global Engine & Graphics Settings\n";
    f << "r_backend " << gsr::rhi::to_string(saved_be == gsr::rhi::BackendType::Null ? gsr::rhi::BackendType::Auto : saved_be) << "\n";
    f << "r_width " << rw << "\n";
    f << "r_height " << rh << "\n";
    f << "r_fullscreen " << (con.get_bool("r_fullscreen", false) ? 1 : 0) << "\n";
    f << "cl_showfps " << (con.get_bool("cl_showfps", false) ? 1 : 0) << "\n";
    f << "net_graph " << ng << "\n";
    f << "r_speeds " << (con.get_bool("r_speeds", false) ? 1 : 0) << "\n";
    f << "gl_vsync " << (con.get_bool("gl_vsync", false) ? 1 : 0) << "\n";
    f << "fps_max " << static_cast<int>(std::round(con.get_float("fps_max", 0.0f))) << "\n";
    f << "r_texture_filter " << (con.get_bool("r_texture_filter", true) ? 1 : 0) << "\n";
    f << "r_anisotropy " << static_cast<int>(std::round(con.get_float("r_anisotropy", 1.0f))) << "\n";
    f << "r_overbright " << con.get_string("r_overbright", "1.85") << "\n";
    f << "r_dynamic " << (con.get_bool("r_dynamic", true) ? 1 : 0) << "\n";
    f << "r_fullbright " << (con.get_bool("r_fullbright", false) ? 1 : 0) << "\n";
    f << "volume " << con.get_string("volume", "0.80") << "\n";
    f << "sv_master " << con.get_string("sv_master", "127.0.0.1:27011") << "\n";
    f << "sv_relay " << con.get_string("sv_relay", "") << "\n";
    engine.save_multiplayer_stores(".");
    save_per_game_settings(engine);
    return static_cast<bool>(f);
}

void load_desktop_settings(gsr::runtime::Engine& engine) {
    engine.load_multiplayer_stores(".");
    ensure_desktop_graphics_cvars(engine);
    if (std::filesystem::exists("gsr_engine.cfg")) {
        exec_cfg_file(engine, "gsr_engine.cfg");
    } else if (std::filesystem::exists("gsr_settings.cfg")) {
        exec_cfg_file(engine, "gsr_settings.cfg");
    }
    load_per_game_settings(engine);
}

bool is_allowed_http_url(std::string_view url) noexcept {
    if (url.empty() || url.size() > 2048u) return false;
    auto starts_with_ci = [](std::string_view s, std::string_view pfx) -> bool {
        if (s.size() < pfx.size()) return false;
        for (std::size_t i = 0; i < pfx.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(s[i])) != pfx[i]) return false;
        }
        return true;
    };
    if (!starts_with_ci(url, "http://") && !starts_with_ci(url, "https://")) {
        return false;
    }
    for (unsigned char c : url) {
        if (c < 0x21u || c == 0x7Fu) return false;
    }
    return true;
}

bool is_safe_cli_connect(std::string_view s) noexcept {
    if (s.empty() || s.size() > 128u) return false;
    for (unsigned char c : s) {
        if (!std::isalnum(c) && c != '.' && c != ':' && c != '-' && c != '_') {
            return false;
        }
    }
    return true;
}

std::string sanitize_cli_name(std::string_view s) {
    std::string out;
    out.reserve(std::min<std::size_t>(s.size(), 32u));
    for (unsigned char c : s) {
        if (out.size() >= 32u) break;
        if (c >= 0x20u && c != '"' && c != ';' && c != '\r' && c != '\n') {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

bool is_safe_cli_exec(std::string_view s) noexcept {
    if (s.empty() || s.size() > 128u) return false;
    if (s.find("..") != std::string_view::npos) return false;
    for (unsigned char c : s) {
        if (c < 0x20u || c == '"' || c == ';' || c == '|' || c == '&' || c == '$') {
            return false;
        }
    }
    return true;
}

bool is_safe_map_ident(std::string_view name) noexcept {
    if (name.empty() || name.size() > 64u) return false;
    if (name.size() > 4u) {
        const std::string_view tail = name.substr(name.size() - 4u);
        if (tail[0] == '.' &&
            std::tolower(static_cast<unsigned char>(tail[1])) == 'b' &&
            std::tolower(static_cast<unsigned char>(tail[2])) == 's' &&
            std::tolower(static_cast<unsigned char>(tail[3])) == 'p') {
            name.remove_suffix(4u);
        }
    }
    if (name.empty()) return false;
    for (unsigned char c : name) {
        if (!std::isalnum(c) && c != '_' && c != '-') {
            return false;
        }
    }
    return true;
}

void open_url_in_browser(const std::string& url) {
    if (!is_allowed_http_url(url)) {
        gsr::core::log_warn("Desktop", "Blocked non-HTTP(S) URL launch.");
        return;
    }
#if defined(_WIN32)
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    const char* opener =
#if defined(__APPLE__)
        "open";
#else
        "xdg-open";
#endif
    const pid_t pid = ::fork();
    if (pid == 0) {
        const pid_t pid2 = ::fork();
        if (pid2 == 0) {
            const int devnull = ::open("/dev/null", O_RDWR);
            if (devnull >= 0) {
                (void)::dup2(devnull, STDOUT_FILENO);
                (void)::dup2(devnull, STDERR_FILENO);
                if (devnull > STDERR_FILENO) ::close(devnull);
            }
            char* const argv[] = {
                const_cast<char*>(opener),
                const_cast<char*>("--"),
                const_cast<char*>(url.c_str()),
                nullptr
            };
            ::execvp(opener, argv);
            ::_exit(127);
        }
        ::_exit(0);
    } else if (pid > 0) {
        int status = 0;
        (void)::waitpid(pid, &status, 0);
    }
#endif
}

#if defined(_WIN32)
void set_win32_clipboard_utf8(HWND owner, const std::string& text) {
    if (text.empty() || !OpenClipboard(owner)) return;
    EmptyClipboard();
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (wlen > 0) {
        HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(wlen) * sizeof(wchar_t));
        if (hmem) {
            void* ptr = GlobalLock(hmem);
            if (ptr) {
                MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, static_cast<LPWSTR>(ptr), wlen);
                GlobalUnlock(hmem);
                if (!SetClipboardData(CF_UNICODETEXT, hmem)) {
                    GlobalFree(hmem);
                }
            } else {
                GlobalFree(hmem);
            }
        }
    }
    CloseClipboard();
}
#endif

void copy_text_to_clipboard(const std::string& text) {
#if defined(_WIN32)
    set_win32_clipboard_utf8(nullptr, text);
#elif defined(__APPLE__)
    if (FILE* p = popen("pbcopy", "w")) {
        std::fwrite(text.data(), 1, text.size(), p);
        pclose(p);
    }
#else
    if (FILE* p = popen("xclip -selection clipboard 2>/dev/null || xsel --clipboard --input 2>/dev/null", "w")) {
        std::fwrite(text.data(), 1, text.size(), p);
        pclose(p);
    }
#endif
}

void DesktopMenuController::load_saved_valve_folder(gsr::runtime::Engine& engine) {
    if (!engine.game_folder_path().empty()) return;
    std::ifstream f("gsr_valve_path.txt");
    std::string saved;
    if (std::getline(f, saved) && !saved.empty()) {
        (void)engine.set_game_folder(saved);
        return;
    }
    const auto steam_root = gsr::runtime::Engine::discover_steam_halflife_root();
    if (!steam_root.empty()) {
        const auto mods = gsr::runtime::Engine::discover_installed_mods(steam_root);
        if (!mods.empty()) {
            (void)engine.set_game_folder(mods.front().folder_path);
            save_valve_folder(mods.front().folder_path);
            status_notice = "AUTO-DETECTED STEAM HALF-LIFE (" + std::to_string(mods.size()) + " GAMES FOUND)";
        }
    }
}

void DesktopMenuController::save_valve_folder(const std::filesystem::path& path) {
    std::ofstream f("gsr_valve_path.txt", std::ios::trunc);
    if (f) f << path.string();
}

std::string DesktopMenuController::fmt_num(gsr::f32 v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f", v);
    return std::string(buf);
}

// Returns true if menu was closed; false if it stepped back to Main page
bool DesktopMenuController::handle_escape(gsr::runtime::Engine& engine) {
    if (page == Page::Graphics) {
        page = graphics_return_page;
        selected = 0;
        sync_to_engine(engine);
        return false;
    }
    if (page == Page::Launcher) {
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

void DesktopMenuController::sync_to_engine(gsr::runtime::Engine& engine) {
    gsr::ui::MainMenuState m{};
    m.visible = open;
    m.in_game = engine.has_loaded_world();
    m.is_cstrike = (engine.mod_manifest().kind == gsr::formats::ModKind::CounterStrike);
    m.is_launcher = (page == Page::Launcher);
    m.is_dialog = (page != Page::Main);
    m.title = engine.mod_manifest().game_title.empty() ? "HALF-LIFE" : engine.mod_manifest().game_title;
    for (char& c : m.title) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    if (page == Page::Launcher) {
        m.subtitle = std::string("LAUNCHER " GSR_VERSION_LABEL "  |  BACKEND: ") +
                     std::string(gsr::rhi::backend_display_name(engine.active_graphics_backend()));
        m.dialog_title = "SELECT GAME TO LAUNCH";
    } else if (page == Page::Maps) {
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
        m.subtitle = std::string("GOLDSRC REBORN " GSR_VERSION_LABEL "  [") +
                     std::string(gsr::rhi::backend_display_name(engine.active_graphics_backend())) + "]";
    }

    if (!status_notice.empty()) {
        m.folder_status = status_notice;
    } else if (!engine.game_folder_path().empty()) {
        m.folder_status = "VALVE FOLDER: " + engine.game_folder_path().filename().string() +
                          "  (" + std::to_string(engine.discovered_maps().size()) + " MAPS READY)";
    } else {
        m.folder_status = "NO /VALVE/ FOLDER SELECTED - CLICK SELECT /VALVE/ FOLDER BELOW";
    }
    m.hint_line = "UP/DOWN OR MOUSE  |  ENTER/CLICK SELECT  |  ESC BACK/RESUME  |  F6/F9 SAVE/LOAD  |  F7/F8 VM DEBUG  |  ~ CONSOLE";

    if (page == Page::Launcher && open) {
        if (launcher_mods_dirty_ || launcher_mods_cached_root_ != engine.game_folder_path()) {
            launcher_mods = gsr::runtime::Engine::discover_installed_mods(engine.game_folder_path());
            launcher_mods_cached_root_ = engine.game_folder_path();
            launcher_mods_dirty_ = false;
        }
        gsr::ui::LauncherState ls{};
        ls.visible = true;
        ls.active_tab = launcher_tab;
        ls.version_label = GSR_VERSION_LABEL;
        ls.backend_name = engine.active_backend_display_name();
        const int rw = std::max(640, engine.console().get_int("r_width", 1280));
        const int rh = std::max(480, engine.console().get_int("r_height", 720));
        ls.resolution_label = std::to_string(rw) + "x" + std::to_string(rh);
        ls.display_mode_label = engine.console().get_bool("r_fullscreen", false) ? "FULLSCREEN" : "WINDOWED";
#if defined(_WIN32)
        ls.platform_label = "WINDOWS X64";
#elif defined(__APPLE__)
        ls.platform_label = "MACOS ARM64";
#else
        ls.platform_label = "LINUX X64";
#endif
        ls.root_folder_label = engine.game_folder_path().empty()
            ? std::string{}
            : engine.game_folder_path().string();
        ls.status_notice = status_notice;
        if (engine.has_loaded_world()) {
            ls.last_map_label = engine.loaded_world_info().map_name;
            const auto p = engine.player().origin_goldsrc();
            ls.last_pos_label = "SETPOS " + std::to_string(static_cast<int>(p.x)) + " " +
                                std::to_string(static_cast<int>(p.y)) + " " +
                                std::to_string(static_cast<int>(p.z));
        }
        for (const auto& mod : launcher_mods) {
            ls.games.push_back({mod.dir_name, mod.display_name, mod.folder_path.string(), mod.map_count});
        }
        if (!ls.games.empty()) {
            launcher_selected_game = std::clamp(launcher_selected_game, 0, static_cast<int>(ls.games.size()) - 1);
        } else {
            launcher_selected_game = 0;
        }
        ls.selected_game = launcher_selected_game;

        const auto& ident = engine.friends().identity();
        ls.local_account_id = ident.account_id;
        ls.local_display_name = ident.display_name;
        ls.relay_connected = engine.friends().is_relay_connected();
        ls.add_friend_input_active = launcher_add_friend_active;
        ls.edit_name_input_active = launcher_edit_name_active;
        ls.add_friend_input = launcher_add_friend_input;
        for (const auto& req : engine.friends().incoming_requests()) {
            ls.incoming_requests.push_back({req.from_account_id, req.from_name});
        }
        for (const auto& fr : engine.friends().friends()) {
            gsr::ui::LauncherFriendEntry e{};
            e.account_id = fr.account_id;
            e.display_name = fr.display_name;
            e.current_map = fr.current_map;
            e.join_address = fr.join_address;
            e.presence = static_cast<gsr::u8>(fr.presence);
            if (fr.presence == gsr::net::FriendPresence::InMatch || fr.presence == gsr::net::FriendPresence::InCoop) {
                e.status_text = fr.current_map.empty() ? "IN GAME" : ("IN GAME  |  " + fr.current_map);
            } else if (fr.presence == gsr::net::FriendPresence::Online) {
                e.status_text = "ONLINE";
            } else if (fr.presence == gsr::net::FriendPresence::InMenu) {
                e.status_text = "IN MENU";
            } else {
                e.status_text = "OFFLINE";
            }
            ls.friends.push_back(std::move(e));
        }

        const std::string want_be = engine.console().get_string("r_backend", "auto");
        std::string be_val = engine.active_backend_display_name();
        if (want_be != "auto") {
            std::string up = want_be;
            for (char& ch : up) if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
            if (up == "DX12") up = "DIRECTX 12";
            if (up != be_val && !(up == "DIRECTX 12" && be_val == "DirectX 12") &&
                !(up == "VULKAN" && be_val == "Vulkan") && !(up == "METAL" && be_val == "Metal")) {
                be_val = up + " (RESTART)";
            }
        }
        const int fps_cap = engine.console().get_int("fps_max", 0);
        const int fov = static_cast<int>(std::round(engine.console().get_float("default_fov", 90.0f)));
        ls.gfx_left = {
            {"RENDERER", be_val, true},
            {"RESOLUTION", ls.resolution_label, false},
            {"DISPLAY MODE", ls.display_mode_label, false},
            {"VSYNC", engine.console().get_bool("gl_vsync", false) ? "ON" : "OFF (UNCAPPED)", false},
            {"FPS MAX", fps_cap <= 0 ? "UNCAPPED" : std::to_string(fps_cap), false},
            {"FIELD OF VIEW", std::to_string(fov) + " DEG", false},
        };
        const int aniso = static_cast<int>(std::round(engine.console().get_float("r_anisotropy", 8.0f)));
        const int ng = engine.console().get_int("net_graph", 0);
        ls.gfx_right = {
            {"TEXTURE FILTER", engine.console().get_bool("r_texture_filter", true) ? "LINEAR (SMOOTH)" : "NEAREST (RETRO)", false},
            {"ANISOTROPY", std::to_string(aniso) + "X", false},
            {"LIGHTMAP BRIGHT", fmt_num(engine.console().get_float("r_lightmap_overbright", 1.85f)) + "X", false},
            {"DYNAMIC LIGHTS", engine.console().get_bool("r_dynamic", true) ? "ON" : "OFF", false},
            {"SHOW FPS", engine.console().get_bool("cl_showfps", false) ? "ON" : "OFF", false},
            {"NET GRAPH", ng <= 0 ? "OFF" : ("MODE " + std::to_string(ng)), false},
        };
        ls.mouse_x = launcher_mouse_x;
        ls.mouse_y = launcher_mouse_y;

        engine.set_launcher_state(std::move(ls));
        m.visible = false;
        engine.set_main_menu_state(std::move(m));
        return;
    } else {
        gsr::ui::LauncherState hidden{};
        hidden.visible = false;
        engine.set_launcher_state(std::move(hidden));
    }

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
        m.items.push_back("Friends");
        m.commands.push_back("OpenFriendsDialog");
        if (m.in_game) {
            m.items.push_back("Report a Bug (F10)");
            m.commands.push_back("CaptureBugReport");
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
        const int res_w = std::clamp(static_cast<int>(std::lround(engine.console().get_float("r_width", 1280.0f))), 320, 7680);
        const int res_h = std::clamp(static_cast<int>(std::lround(engine.console().get_float("r_height", 720.0f))), 240, 4320);
        const bool fullscreen = engine.console().get_bool("r_fullscreen", false);
        const bool show_fps = engine.console().get_bool("cl_showfps", false);
        const int net_graph = std::clamp(static_cast<int>(std::lround(engine.console().get_float("net_graph", 0.0f))), 0, 3);
        const bool r_speeds = engine.console().get_bool("r_speeds", false);
        const bool vsync = engine.console().get_bool("gl_vsync", false);
        const int fps_cap = static_cast<int>(std::round(engine.console().get_float("fps_max", 0.0f)));
        const int fov = static_cast<int>(std::round(engine.console().get_float("default_fov", 90.0f)));
        const bool linear_filter = engine.console().get_bool("r_texture_filter", true);
        const int aniso = static_cast<int>(std::round(engine.console().get_float("r_anisotropy", 1.0f)));
        const gsr::f32 overbright = engine.console().get_float("r_overbright", 1.85f);
        const bool dynamic_light = engine.console().get_bool("r_dynamic", true);
        const bool fb = engine.console().get_bool("r_fullbright", false);
        const bool righthand = engine.console().get_bool("cl_righthand", true);
        const int vm_fov = static_cast<int>(std::round(engine.console().get_float("vm_fov", 74.0f)));

        std::string ob_str;
        if (std::abs(overbright - 1.0f) < 0.05f) {
            ob_str = "1.0X";
        } else if (std::abs(overbright - 1.5f) < 0.05f) {
            ob_str = "1.5X";
        } else if (std::abs(overbright - 1.85f) < 0.05f) {
            ob_str = "1.85X";
        } else {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2fX", overbright);
            ob_str = buf;
        }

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
        m.items.push_back("RESOLUTION: " + std::to_string(res_w) + "x" + std::to_string(res_h));
        m.items.push_back(std::string("DISPLAY MODE: ") + (fullscreen ? "FULLSCREEN (F11)" : "WINDOWED (F11)"));
        m.items.push_back(std::string("SHOW FPS (cl_showfps): ") + (show_fps ? "ON" : "OFF"));
        m.items.push_back(std::string("NET GRAPH (net_graph): ") + (net_graph <= 0 ? std::string("OFF") : std::to_string(net_graph)));
        m.items.push_back(std::string("R_SPEEDS: ") + (r_speeds ? "ON" : "OFF"));
        m.items.push_back(std::string("VSYNC: ") + (vsync ? "ON (LOCKED)" : "OFF (UNCAPPED)"));
        m.items.push_back(std::string("FPS MAX: ") + (fps_cap <= 0 ? "UNCAPPED" : std::to_string(fps_cap)));
        m.items.push_back("FIELD OF VIEW: " + std::to_string(fov) + " DEG");
        m.items.push_back(std::string("TEXTURE FILTER: ") + (linear_filter ? "LINEAR" : "NEAREST (RETRO)"));
        m.items.push_back(std::string("ANISOTROPIC FILTER: ") + (aniso <= 1 ? "OFF" : std::to_string(aniso) + "X"));
        m.items.push_back("LIGHTMAP OVERBRIGHT: " + ob_str);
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
        m.items.push_back("START LAN SERVER");
        m.items.push_back("GAME MODE: " + (gm == "tdm" ? std::string("TEAM DEATHMATCH") : (gm == "coop" ? std::string("CO-OP") : std::string("DEATHMATCH"))));
        m.items.push_back("FRAG LIMIT: " + (fl <= 0 ? std::string("UNLIMITED") : std::to_string(fl)));
        m.items.push_back("TIME LIMIT: " + (tl <= 0 ? std::string("UNLIMITED") : std::to_string(tl) + " MIN"));
        m.items.push_back(std::string("FRIENDLY FIRE: ") + (ff ? "ON" : "OFF"));
        m.items.push_back("MAX PLAYERS: " + std::to_string(maxp));
        const int bq = static_cast<int>(engine.console().get_float("bot_quota", 0.0f));
        const int bd = std::clamp(static_cast<int>(engine.console().get_float("bot_difficulty", 1.0f)), 0, 3);
        static constexpr const char* kDiffLabels[] = {"EASY", "NORMAL", "HARD", "EXPERT"};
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

bool DesktopMenuController::apply_graphics_option(gsr::runtime::Engine& engine, const std::string& choice, int dir) {
    const int step = (dir < 0) ? -1 : 1;
    if (choice.rfind("RENDERER:", 0) == 0) {
        const auto backends = available_desktop_backends();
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
        const auto next_be = backends[static_cast<std::size_t>((idx + step + n) % n)];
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
        return true;
        return true;
    } else if (choice.rfind("RESOLUTION:", 0) == 0) {
        const int cur_w = static_cast<int>(std::lround(engine.console().get_float("r_width", 1280.0f)));
        const int cur_h = static_cast<int>(std::lround(engine.console().get_float("r_height", 720.0f)));
        const int n = static_cast<int>(kDesktopResolutions.size());
        int idx = -1;
        for (int i = 0; i < n; ++i) {
            if (kDesktopResolutions[static_cast<std::size_t>(i)].width == cur_w &&
                kDesktopResolutions[static_cast<std::size_t>(i)].height == cur_h) {
                idx = i;
                break;
            }
        }
        int next_idx = 0;
        if (idx >= 0) {
            next_idx = (idx + step + n) % n;
        } else {
            next_idx = (step > 0) ? 0 : (n - 1);
            for (int i = 0; i < n; ++i) {
                if (kDesktopResolutions[static_cast<std::size_t>(i)].width > cur_w) {
                    next_idx = (step > 0) ? i : std::max(0, i - 1);
                    break;
                }
            }
        }
        const auto& res = kDesktopResolutions[static_cast<std::size_t>(next_idx)];
        engine.console().set_cvar("r_width", std::to_string(res.width));
        engine.console().set_cvar("r_height", std::to_string(res.height));
        (void)save_desktop_settings(engine);
        status_notice = "RESOLUTION: " + std::to_string(res.width) + "x" + std::to_string(res.height);
        return true;
    } else if (choice.rfind("DISPLAY MODE:", 0) == 0) {
        const bool fs = !engine.console().get_bool("r_fullscreen", false);
        engine.console().set_cvar("r_fullscreen", fs ? "1" : "0");
        (void)save_desktop_settings(engine);
        status_notice = fs ? "DISPLAY MODE: FULLSCREEN" : "DISPLAY MODE: WINDOWED";
        return true;
    } else if (choice.rfind("SHOW FPS (cl_showfps):", 0) == 0) {
        const bool v = !engine.console().get_bool("cl_showfps", false);
        engine.console().set_cvar("cl_showfps", v ? "1" : "0");
        (void)save_desktop_settings(engine);
        status_notice = v ? "SHOW FPS: ON" : "SHOW FPS: OFF";
        return true;
    } else if (choice.rfind("NET GRAPH (net_graph):", 0) == 0) {
        const int cur = std::clamp(static_cast<int>(std::lround(engine.console().get_float("net_graph", 0.0f))), 0, 3);
        const int next = (cur + step + 4) % 4;
        engine.console().set_cvar("net_graph", std::to_string(next));
        (void)save_desktop_settings(engine);
        status_notice = (next == 0) ? "NET GRAPH: OFF" : ("NET GRAPH: MODE " + std::to_string(next));
        return true;
    } else if (choice.rfind("R_SPEEDS:", 0) == 0) {
        const bool v = !engine.console().get_bool("r_speeds", false);
        engine.console().set_cvar("r_speeds", v ? "1" : "0");
        (void)save_desktop_settings(engine);
        status_notice = v ? "R_SPEEDS: ON" : "R_SPEEDS: OFF";
        return true;
    } else if (choice.rfind("VSYNC:", 0) == 0) {
        const bool v = !engine.console().get_bool("gl_vsync", false);
        engine.console().set_cvar("gl_vsync", v ? "1" : "0");
        (void)save_desktop_settings(engine);
        return true;
    } else if (choice.rfind("FPS MAX:", 0) == 0) {
        static constexpr int kCaps[] = {0, 60, 120, 144, 240, 360};
        const int cur = static_cast<int>(std::round(engine.console().get_float("fps_max", 0.0f)));
        int idx = 0;
        for (int i = 0; i < 6; ++i) {
            if (cur == kCaps[i]) { idx = (i + step + 6) % 6; break; }
        }
        engine.console().set_cvar("fps_max", std::to_string(kCaps[idx]));
        (void)save_desktop_settings(engine);
        return true;
    } else if (choice.rfind("FIELD OF VIEW:", 0) == 0) {
        static constexpr int kFovs[] = {75, 80, 90, 100, 110, 120};
        const int cur = static_cast<int>(std::round(engine.console().get_float("default_fov", 90.0f)));
        int idx = 0;
        for (int i = 0; i < 6; ++i) {
            if (cur == kFovs[i]) { idx = (i + step + 6) % 6; break; }
            if (kFovs[i] > cur) { idx = (step > 0) ? i : std::max(0, i - 1); break; }
        }
        engine.console().set_cvar("default_fov", std::to_string(kFovs[idx]));
        (void)save_desktop_settings(engine);
        return true;
    } else if (choice.rfind("TEXTURE FILTER:", 0) == 0) {
        const bool lin = !engine.console().get_bool("r_texture_filter", true);
        engine.console().set_cvar("r_texture_filter", lin ? "1" : "0");
        (void)save_desktop_settings(engine);
        return true;
    } else if (choice.rfind("ANISOTROPIC FILTER:", 0) == 0) {
        static constexpr int kAniso[] = {1, 2, 4, 8, 16};
        const int cur = static_cast<int>(std::round(engine.console().get_float("r_anisotropy", 1.0f)));
        int idx = 0;
        for (int i = 0; i < 5; ++i) {
            if (cur == kAniso[i]) { idx = (i + step + 5) % 5; break; }
            if (kAniso[i] > cur) { idx = (step > 0) ? i : std::max(0, i - 1); break; }
        }
        engine.console().set_cvar("r_anisotropy", std::to_string(kAniso[idx]));
        (void)save_desktop_settings(engine);
        return true;
    } else if (choice.rfind("LIGHTMAP OVERBRIGHT:", 0) == 0) {
        static constexpr gsr::f32 kObs[] = {1.0f, 1.5f, 1.85f};
        static constexpr const char* kObStrs[] = {"1.0", "1.5", "1.85"};
        const gsr::f32 cur = engine.console().get_float("r_overbright", 1.85f);
        int next_idx = 0;
        for (int i = 0; i < 3; ++i) {
            if (std::abs(cur - kObs[i]) < 0.08f) { next_idx = (i + step + 3) % 3; break; }
            if (kObs[i] > cur) { next_idx = (step > 0) ? i : std::max(0, i - 1); break; }
        }
        engine.console().set_cvar("r_overbright", kObStrs[next_idx]);
        (void)save_desktop_settings(engine);
        return true;
    } else if (choice.rfind("DYNAMIC LIGHTING:", 0) == 0) {
        const bool dyn = !engine.console().get_bool("r_dynamic", true);
        engine.console().set_cvar("r_dynamic", dyn ? "1" : "0");
        (void)save_desktop_settings(engine);
        return true;
    } else if (choice.rfind("FULLBRIGHT:", 0) == 0) {
        const bool fb = !engine.console().get_bool("r_fullbright", false);
        engine.console().set_cvar("r_fullbright", fb ? "1" : "0");
        (void)save_desktop_settings(engine);
        return true;
    } else if (choice.rfind("VIEWMODEL HAND:", 0) == 0) {
        const bool rh = !engine.console().get_bool("cl_righthand", true);
        engine.console().set_cvar("cl_righthand", rh ? "1" : "0");
        (void)save_desktop_settings(engine);
        return true;
    } else if (choice.rfind("VIEWMODEL FOV:", 0) == 0) {
        static constexpr int kVmFovs[] = {60, 68, 74, 82, 90};
        const int cur = static_cast<int>(std::round(engine.console().get_float("vm_fov", 74.0f)));
        int idx = 0;
        for (int i = 0; i < 5; ++i) {
            if (cur == kVmFovs[i]) { idx = (i + step + 5) % 5; break; }
            if (kVmFovs[i] > cur) { idx = (step > 0) ? i : std::max(0, i - 1); break; }
        }
        engine.console().set_cvar("vm_fov", std::to_string(kVmFovs[idx]));
        (void)save_desktop_settings(engine);
        return true;
    }
    return false;
}

} // namespace gsr::desktop
