#include "gsr/core/log.hpp"
#include "gsr/runtime/engine.hpp"

#ifndef GSR_VERSION_LABEL
#define GSR_VERSION_LABEL "v0.10.2.2"
#endif
#define GSR_WIDEN_IMPL(x) L##x
#define GSR_WIDEN(x) GSR_WIDEN_IMPL(x)

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <mmsystem.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#endif
#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

std::atomic<bool> g_dedicated_stop{false};

void handle_dedicated_signal(int) {
    g_dedicated_stop.store(true, std::memory_order_relaxed);
}

void print_usage() {
    std::cout
        << "GoldSrc Reborn " GSR_VERSION_LABEL " - Half-Life PC Launcher & Vulkan GoldSrc Engine\n"
        << "Usage: goldsrc_reborn [map.bsp] [options]\n"
        << "  --map=<path/to/map.bsp>        Launch directly into a GoldSrc BSP v30 map\n"
        << "  --host                         Host a LAN listen server on startup (UDP 27015)\n"
        << "  --dedicated                    Run a headless 60 Hz dedicated UDP server\n"
        << "  --port=<port>                  UDP port for --host / --dedicated (default: 27015)\n"
        << "  --connect=<ip[:port]>          Connect to a multiplayer server on startup\n"
        << "  --name=<player>                Set multiplayer player name\n"
        << "  --cmd=\"<console commands>\"     Execute GoldSrc console commands on startup\n"
        << "  --exec=<file.cfg>              Execute a GoldSrc .cfg file on startup\n"
        << "  --rhi=<auto|vulkan|dx12|metal|null> Select RHI backend (default: auto)\n"
        << "  --backend=<auto|vulkan|dx12|metal|null> Alias for --rhi\n"
        << "  --game=<mod_dir>               Game/mod directory (default: valve)\n"
        << "  --base=<path>                  Base Half-Life installation path (contains valve/)\n"
        << "  --headless                     Run single-frame headless smoke test (no window)\n"
        << "  --no-validation                Disable Vulkan validation layers\n"
        << "  --help                         Show this message\n";
}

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

struct CameraInputState {
    gsr::f32 yaw = 0.0f;
    gsr::f32 pitch = 0.0f;
};

struct DesktopResolution {
    int width;
    int height;
};

constexpr std::array<DesktopResolution, 8> kDesktopResolutions = {{
    {800, 600},
    {1024, 768},
    {1280, 720},
    {1366, 768},
    {1600, 900},
    {1920, 1080},
    {2560, 1440},
    {3840, 2160},
}};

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

gsr::rhi::BackendType read_saved_backend_from_cfg(const std::filesystem::path& cfg_path = "gsr_engine.cfg") {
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

struct DesktopMenuController {
    enum class Page { Launcher, Main, Maps, SaveLoad, Settings, Graphics, HostServer, JoinServer };

    bool open = true;
    int selected = 0;
    Page page = Page::Launcher;
    Page graphics_return_page = Page::Settings;
    int map_page = 0;
    std::string status_notice;
    std::vector<gsr::runtime::InstalledModInfo> launcher_mods;
    gsr::ui::LauncherTab launcher_tab = gsr::ui::LauncherTab::Library;
    int launcher_selected_game = 0;
    bool launcher_add_friend_active = false;
    bool launcher_edit_name_active = false;
    std::string launcher_add_friend_input;
    gsr::f32 launcher_mouse_x = -1.0f;
    gsr::f32 launcher_mouse_y = -1.0f;

    void load_saved_valve_folder(gsr::runtime::Engine& engine) {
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

    static void save_valve_folder(const std::filesystem::path& path) {
        std::ofstream f("gsr_valve_path.txt", std::ios::trunc);
        if (f) f << path.string();
    }

    static std::string fmt_num(gsr::f32 v) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f", v);
        return std::string(buf);
    }

    // Returns true if menu was closed; false if it stepped back to Main page
    bool handle_escape(gsr::runtime::Engine& engine) {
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

    void sync_to_engine(gsr::runtime::Engine& engine) {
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
            launcher_mods = gsr::runtime::Engine::discover_installed_mods(engine.game_folder_path());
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

    bool apply_graphics_option(gsr::runtime::Engine& engine, const std::string& choice, int dir) {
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

    void adjust_selected(gsr::runtime::Engine& engine, int dir) {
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
    bool activate_selected(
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
            } else if (cmd == "OpenOptionsDialog" || choice == "OPTIONS & TOOLS..." || choice == "Options") {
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

    void handle_launcher_hover(gsr::runtime::Engine& engine, gsr::f32 mx, gsr::f32 my) {
        if (page != Page::Launcher || !open) return;
        launcher_mouse_x = mx;
        launcher_mouse_y = my;
        sync_to_engine(engine);
    }

    bool handle_launcher_char(gsr::runtime::Engine& engine, char ch) {
        if (page != Page::Launcher || !open || (!launcher_add_friend_active && !launcher_edit_name_active)) return false;
        if (ch >= 32 && ch <= 126 && launcher_add_friend_input.size() < 48u) {
            launcher_add_friend_input.push_back(ch);
            sync_to_engine(engine);
        }
        return true;
    }

    bool handle_launcher_backspace(gsr::runtime::Engine& engine) {
        if (page != Page::Launcher || !open || (!launcher_add_friend_active && !launcher_edit_name_active)) return false;
        if (!launcher_add_friend_input.empty()) {
            launcher_add_friend_input.pop_back();
            sync_to_engine(engine);
        }
        return true;
    }

    void submit_launcher_add_friend(gsr::runtime::Engine& engine) {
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

    bool handle_launcher_click(gsr::runtime::Engine& engine, CameraInputState& cam, const std::function<std::filesystem::path()>& pick_folder_cb, gsr::f32 mx, gsr::f32 my) {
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
};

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
namespace {

bool is_gameplay_overlay_open(const gsr::runtime::Engine& engine) noexcept {
    return engine.is_buy_menu_open() || engine.is_team_menu_open() || engine.is_chat_input_open();
}

int team_menu_option_for_index(int idx) noexcept {
    static constexpr int kOptions[4] = {1, 2, 5, 6};
    return kOptions[((idx % 4) + 4) % 4];
}

} // namespace
#endif

#if defined(_WIN32)

struct Win32AppState {
    gsr::runtime::Engine* engine = nullptr;
    HWND hwnd = nullptr;
    bool running = true;
    bool minimized = false;
    bool is_fullscreen = false;
    DWORD saved_style = 0;
    DWORD saved_ex_style = 0;
    RECT saved_rect{};
    int applied_width = 1280;
    int applied_height = 720;
    bool want_mouse_lock = false;
    bool mouse_locked = false;
    bool cursor_hidden = false;
    bool raw_input_active = false;
    int raw_dx = 0;
    int raw_dy = 0;
    bool suppress_next_chat_char = false;
    bool suppress_next_fire = false;
    int team_menu_selected = 1;
    int last_team_choice = 2;
    CameraInputState cam{};
    DesktopMenuController menu{};
};

void apply_win32_fullscreen(
    HWND hwnd,
    bool want_fullscreen,
    bool& is_fullscreen,
    DWORD& saved_style,
    DWORD& saved_ex_style,
    RECT& saved_rect,
    bool mouse_locked
) {
    if (!hwnd || is_fullscreen == want_fullscreen) {
        return;
    }
    if (want_fullscreen) {
        saved_style = static_cast<DWORD>(GetWindowLongW(hwnd, GWL_STYLE));
        saved_ex_style = static_cast<DWORD>(GetWindowLongW(hwnd, GWL_EXSTYLE));
        GetWindowRect(hwnd, &saved_rect);

        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
            const RECT& rc = mi.rcMonitor;
            SetWindowLongW(hwnd, GWL_STYLE, static_cast<LONG>(WS_POPUP | WS_VISIBLE));
            SetWindowLongW(
                hwnd,
                GWL_EXSTYLE,
                static_cast<LONG>(saved_ex_style & ~static_cast<DWORD>(
                    WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE
                ))
            );
            SetWindowPos(
                hwnd,
                HWND_TOP,
                rc.left,
                rc.top,
                rc.right - rc.left,
                rc.bottom - rc.top,
                SWP_FRAMECHANGED | SWP_NOOWNERZORDER
            );
            is_fullscreen = true;
        }
    } else {
        const DWORD restore_style = saved_style ? saved_style : static_cast<DWORD>(WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowLongW(hwnd, GWL_STYLE, static_cast<LONG>(restore_style));
        SetWindowLongW(hwnd, GWL_EXSTYLE, static_cast<LONG>(saved_ex_style));
        const int w = std::max(320, static_cast<int>(saved_rect.right - saved_rect.left));
        const int h = std::max(240, static_cast<int>(saved_rect.bottom - saved_rect.top));
        SetWindowPos(
            hwnd,
            HWND_NOTOPMOST,
            saved_rect.left,
            saved_rect.top,
            w,
            h,
            SWP_FRAMECHANGED | SWP_NOOWNERZORDER
        );
        is_fullscreen = false;
    }
    if (mouse_locked) {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
        ClientToScreen(hwnd, &tl);
        ClientToScreen(hwnd, &br);
        RECT clip{tl.x, tl.y, br.x, br.y};
        ClipCursor(&clip);
    }
}

void apply_win32_resolution(HWND hwnd, int w, int h) {
    if (!hwnd) {
        return;
    }
    const int clamped_w = std::clamp(w, 320, 7680);
    const int clamped_h = std::clamp(h, 240, 4320);
    RECT rc{0, 0, clamped_w, clamped_h};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    SetWindowPos(
        hwnd,
        nullptr,
        0,
        0,
        rc.right - rc.left,
        rc.bottom - rc.top,
        SWP_NOMOVE | SWP_NOZORDER
    );
}

void set_win32_mouse_lock(Win32AppState& state, bool lock) {
    if (state.mouse_locked == lock) return;
    state.mouse_locked = lock;
    state.raw_dx = 0;
    state.raw_dy = 0;
    if (lock && state.hwnd) {
        RECT rc{};
        GetClientRect(state.hwnd, &rc);
        POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
        ClientToScreen(state.hwnd, &tl);
        ClientToScreen(state.hwnd, &br);
        RECT clip{tl.x, tl.y, br.x, br.y};
        ClipCursor(&clip);
        if (!state.raw_input_active) {
            SetCursorPos((tl.x + br.x) / 2, (tl.y + br.y) / 2);
        }
        if (!state.cursor_hidden) {
            ShowCursor(FALSE);
            state.cursor_hidden = true;
        }
    } else {
        ClipCursor(nullptr);
        if (state.cursor_hidden) {
            ShowCursor(TRUE);
            state.cursor_hidden = false;
        }
    }
}

std::filesystem::path browse_win32_folder(HWND owner) {
    const HRESULT hr_com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool com_init = SUCCEEDED(hr_com);

    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = L"Select your Half-Life /valve/ (or Half-Life install) folder";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    std::filesystem::path out;
    if (pidl) {
        wchar_t path_buf[MAX_PATH]{};
        if (SHGetPathFromIDListW(pidl, path_buf)) {
            out = std::filesystem::path(path_buf);
        }
        CoTaskMemFree(pidl);
    }
    if (com_init) {
        CoUninitialize();
    }
    return out;
}

void update_win32_title(Win32AppState& state, int fps, bool shift_held = false) {
    if (!state.hwnd || !state.engine) return;
    const std::string title = build_desktop_window_title(*state.engine, fps, shift_held);
    SetWindowTextA(state.hwnd, title.c_str());
}

LRESULT CALLBACK win32_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    auto* state = reinterpret_cast<Win32AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CLOSE:
        case WM_DESTROY:
            if (state) {
                state->running = false;
                PostQuitMessage(0);
            }
            return 0;
        case WM_SIZE:
            if (state && state->engine) {
                const gsr::u32 w = static_cast<gsr::u32>(LOWORD(lparam));
                const gsr::u32 h = static_cast<gsr::u32>(HIWORD(lparam));
                if (wparam == SIZE_MINIMIZED || w == 0 || h == 0) {
                    state->minimized = true;
                    state->want_mouse_lock = false;
                    set_win32_mouse_lock(*state, false);
                    state->engine->set_scoreboard_visible(false);
                    state->engine->set_voice_push_to_talk(false);
                } else {
                    state->minimized = false;
                    state->engine->resize(w, h);
                    if (state->mouse_locked) {
                        RECT rc{};
                        GetClientRect(hwnd, &rc);
                        POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
                        ClientToScreen(hwnd, &tl);
                        ClientToScreen(hwnd, &br);
                        RECT clip{tl.x, tl.y, br.x, br.y};
                        ClipCursor(&clip);
                    }
                }
            }
            return 0;
        case WM_DROPFILES:
            if (state && state->engine) {
                HDROP hdrop = reinterpret_cast<HDROP>(wparam);
                wchar_t file_buf[MAX_PATH]{};
                if (DragQueryFileW(hdrop, 0, file_buf, MAX_PATH) > 0) {
                    const std::filesystem::path dropped(file_buf);
                    auto res = state->engine->load_bsp_file(dropped);
                    if (res) {
                        state->cam.yaw = res.value().spawn_yaw_radians;
                        state->cam.pitch = 0.0f;
                        state->menu.open = false;
                        state->want_mouse_lock = true;
                        state->menu.sync_to_engine(*state->engine);
                        update_win32_title(*state, 60);
                    } else {
                        MessageBoxA(
                            hwnd,
                            ("Could not load BSP map:\n" + res.error().message).c_str(),
                            "GoldSrc Reborn " GSR_VERSION_LABEL,
                            MB_ICONWARNING | MB_OK
                        );
                    }
                }
                DragFinish(hdrop);
            }
            return 0;
        case WM_SYSKEYDOWN:
            if (state && state->engine) {
                const bool is_repeat = (lparam & 0x40000000L) != 0;
                if (wparam == VK_RETURN && (lparam & (1 << 29)) != 0) {
                    if (!is_repeat) {
                        const bool fs = !state->engine->console().get_bool("r_fullscreen", false);
                        state->engine->console().set_cvar("r_fullscreen", fs ? "1" : "0");
                        (void)save_desktop_settings(*state->engine);
                        if (state->menu.open) {
                            state->menu.sync_to_engine(*state->engine);
                        }
                    }
                    return 0;
                }
            }
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        case WM_KEYDOWN:
            if (state && state->engine) {
                if (state->engine->is_any_vgui_dialog_open() || state->engine->invite_toast().visible) {
                    const bool is_esc = (wparam == VK_ESCAPE);
                    const bool is_ent = (wparam == VK_RETURN);
                    const bool is_bs  = (wparam == VK_BACK);
                    const bool is_f1  = (wparam == VK_F1);
                    const bool is_f2  = (wparam == VK_F2);
                    if (is_esc || is_ent || is_bs || is_f1 || is_f2) {
                        bool started = false;
                        if (state->engine->handle_vgui_dialog_key(is_esc, is_ent, is_bs, is_f1, is_f2, started)) {
                            if (started) {
                                state->menu.open = false;
                                if (state->engine->has_loaded_world()) state->want_mouse_lock = true;
                            }
                            return 0;
                        }
                    }
                }
                const bool is_repeat = (lparam & 0x40000000L) != 0;
                if (wparam == VK_F11) {
                    if (!is_repeat) {
                        const bool fs = !state->engine->console().get_bool("r_fullscreen", false);
                        state->engine->console().set_cvar("r_fullscreen", fs ? "1" : "0");
                        (void)save_desktop_settings(*state->engine);
                        if (state->menu.open) {
                            state->menu.sync_to_engine(*state->engine);
                        }
                    }
                    return 0;
                }
                if (wparam == VK_OEM_3) { // '`' / '~' toggle 2D Vulkan Console overlay
                    if (!is_repeat) {
                        state->engine->toggle_console_overlay();
                        if (state->engine->is_console_overlay_open()) {
                            state->want_mouse_lock = false;
                            set_win32_mouse_lock(*state, false);
                            state->engine->set_scoreboard_visible(false);
                        }
                    }
                    return 0;
                }
                if (state->engine->is_console_overlay_open()) {
                    if (wparam == VK_ESCAPE) {
                        if (!is_repeat) {
                            state->engine->toggle_console_overlay();
                        }
                    } else if (wparam == VK_RETURN) {
                        if (!is_repeat) {
                            state->engine->console_submit_input();
                        }
                    } else if (wparam == VK_BACK) {
                        state->engine->console_backspace();
                    }
                    return 0;
                }
                if (state->menu.open) {
                    if (wparam == VK_ESCAPE) {
                        if (!is_repeat) {
                            if (state->menu.handle_escape(*state->engine)) {
                                state->want_mouse_lock = true;
                            }
                        }
                    } else if (wparam == VK_UP) {
                        --state->menu.selected;
                        state->menu.sync_to_engine(*state->engine);
                    } else if (wparam == VK_DOWN) {
                        ++state->menu.selected;
                        state->menu.sync_to_engine(*state->engine);
                    } else if (wparam == VK_LEFT) {
                        state->menu.adjust_selected(*state->engine, -1);
                    } else if (wparam == VK_RIGHT) {
                        state->menu.adjust_selected(*state->engine, 1);
                    } else if (wparam == VK_RETURN && !is_repeat) {
                        if (state->menu.activate_selected(*state->engine, state->cam,
                                                          [hwnd]() { return browse_win32_folder(hwnd); })) {
                            state->running = false;
                            PostQuitMessage(0);
                        } else if (!state->menu.open && state->engine->has_loaded_world()) {
                            state->want_mouse_lock = true;
                        }
                    }
                    return 0;
                }
                if (state->engine->is_buy_menu_open()) {
                    if (wparam == VK_ESCAPE || wparam == 'B') {
                        if (!is_repeat) state->engine->buy_menu_close();
                    } else if (wparam == VK_UP) {
                        state->engine->buy_menu_move(-1);
                    } else if (wparam == VK_DOWN) {
                        state->engine->buy_menu_move(1);
                    } else if (wparam == VK_RETURN && !is_repeat) {
                        (void)state->engine->buy_menu_confirm();
                    } else if (wparam >= '0' && wparam <= '8' && !is_repeat) {
                        (void)state->engine->buy_menu_select_number(static_cast<int>(wparam - '0'));
                    }
                    return 0;
                }
                if (state->engine->is_team_menu_open()) {
                    auto apply_team_opt = [&](int opt) {
                        state->engine->team_menu_select(opt);
                        if (opt == 1 || opt == 2) state->last_team_choice = opt;
                        else if (opt == 5) state->last_team_choice = (state->last_team_choice == 1) ? 2 : 1;
                    };
                    if (wparam == VK_ESCAPE || wparam == 'M') {
                        if (!is_repeat) state->engine->team_menu_close();
                    } else if (wparam == VK_UP) {
                        state->engine->team_menu_move(-1);
                        state->team_menu_selected = (state->team_menu_selected + 3) % 4;
                    } else if (wparam == VK_DOWN) {
                        state->engine->team_menu_move(1);
                        state->team_menu_selected = (state->team_menu_selected + 1) % 4;
                    } else if (wparam == '1' && !is_repeat) {
                        apply_team_opt(1);
                    } else if (wparam == '2' && !is_repeat) {
                        apply_team_opt(2);
                    } else if (wparam == '5' && !is_repeat) {
                        apply_team_opt(5);
                    } else if (wparam == '6' && !is_repeat) {
                        apply_team_opt(6);
                    } else if (wparam == VK_RETURN && !is_repeat) {
                        apply_team_opt(team_menu_option_for_index(state->team_menu_selected));
                    }
                    return 0;
                }
                if (wparam == 'B' && !is_repeat && !state->engine->is_chat_input_open()) {
                    state->engine->toggle_buy_menu();
                    return 0;
                }
                if (wparam == 'M' && !is_repeat && !state->engine->is_chat_input_open()) {
                    state->engine->toggle_team_menu();
                    state->team_menu_selected = (state->last_team_choice == 1) ? 0 : 1;
                    return 0;
                }
                if (state->engine->is_chat_input_open()) {
                    if (wparam == VK_ESCAPE) {
                        state->engine->chat_input_cancel();
                        state->suppress_next_chat_char = false;
                    } else if (wparam == VK_RETURN) {
                        state->engine->chat_input_submit();
                        state->suppress_next_chat_char = false;
                    } else if (wparam == VK_BACK) {
                        state->engine->chat_input_backspace();
                    }
                    return 0;
                }
                if (wparam == 'Y' && !is_repeat && state->engine->is_multiplayer_connected()) {
                    state->engine->open_chat_input(false);
                    state->suppress_next_chat_char = true;
                    return 0;
                }
                if (wparam == 'U' && !is_repeat && state->engine->is_multiplayer_connected()) {
                    state->engine->open_chat_input(true);
                    state->suppress_next_chat_char = true;
                    return 0;
                }
                if (wparam == VK_ESCAPE) {
                    if (!is_repeat) {
                        state->want_mouse_lock = false;
                        set_win32_mouse_lock(*state, false);
                        state->engine->set_scoreboard_visible(false);
                        state->menu.open = true;
                        state->menu.selected = 0;
                        state->menu.sync_to_engine(*state->engine);
                    }
                } else if (wparam == 'F') {
                    if (!is_repeat) {
                        state->engine->toggle_flashlight();
                    }
                } else if (wparam == 'G') {
                    if (!is_repeat) {
                        if (state->engine->mod_manifest().kind == gsr::formats::ModKind::CounterStrike) {
                            state->engine->execute_command("drop");
                        } else {
                            const bool fb = !state->engine->console().get_bool("r_fullbright", false);
                            state->engine->console().set_cvar("r_fullbright", fb ? "1" : "0");
                        }
                    }
                } else if (wparam == VK_F4) {
                    if (!is_repeat) {
                        const bool fb = !state->engine->console().get_bool("r_fullbright", false);
                        state->engine->console().set_cvar("r_fullbright", fb ? "1" : "0");
                    }
                } else if (wparam == 'V') {
                    if (!is_repeat) {
                        state->engine->execute_command("noclip");
                    }
                } else if (wparam == 'P') {
                    if (!is_repeat) {
                        const bool pvs = !state->engine->console().get_bool("r_pvs", true);
                        state->engine->console().set_cvar("r_pvs", pvs ? "1" : "0");
                    }

                } else if (wparam == VK_F6) {
                    if (!is_repeat) {
                        (void)state->engine->save_game("quicksave");
                    }
                } else if (wparam == VK_F7) {
                    if (!is_repeat) {
                        const int rm = (static_cast<int>(state->engine->console().get_float("vm_rot_mode", 1.0f)) + 1) % 6;
                        state->engine->console().set_cvar("vm_rot_mode", std::to_string(rm));
                        state->engine->console().set_cvar("vm_debug", "1");
                    }
                } else if (wparam == VK_F8) {
                    if (!is_repeat) {
                        state->engine->console().set_cvar("vm_debug", "1");
                        state->engine->execute_command("vm_dump");
                    }
                } else if (wparam == VK_F9) {
                    if (!is_repeat) {
                        (void)state->engine->load_game("quicksave");
                    }
                } else if (wparam == VK_F10) {
                    if (!is_repeat) {
                        const auto path = state->engine->capture_bug_report({}, GSR_VERSION_LABEL);
                        state->menu.status_notice = path.empty() ? "FAILED TO SAVE BUG REPORT" : ("SAVED BUG REPORT: " + path.string());
                        state->engine->console().print(state->menu.status_notice);
                        if (state->menu.open) state->menu.sync_to_engine(*state->engine);
                    }
                } else if (wparam == VK_OEM_4) { // '[' decrease FOV
                    const float f = std::clamp(state->engine->console().get_float("default_fov", 90.0f) - 5.0f, 60.0f, 120.0f);
                    state->engine->console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                } else if (wparam == VK_OEM_6) { // ']' increase FOV
                    const float f = std::clamp(state->engine->console().get_float("default_fov", 90.0f) + 5.0f, 60.0f, 120.0f);
                    state->engine->console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                } else if (wparam >= static_cast<WPARAM>('1') && wparam <= static_cast<WPARAM>('5')) {
                    if (!is_repeat) {
                        state->engine->select_weapon_slot(static_cast<gsr::u8>(wparam - static_cast<WPARAM>('0')));
                    }
                } else if (wparam >= static_cast<WPARAM>('6') && wparam <= static_cast<WPARAM>('9')) {
                    if (!is_repeat) {
                        state->engine->select_weapon(static_cast<gsr::world::WeaponId>(wparam - static_cast<WPARAM>('1')));
                    }
                } else if (wparam == static_cast<WPARAM>('0')) {
                    if (!is_repeat) {
                        state->engine->select_weapon(gsr::world::WeaponId::Egon);
                    }
                } else if (wparam == 'Q') {
                    if (!is_repeat) {
                        state->engine->execute_command("lastinv");
                    }
                }
            }
            return 0;
        case WM_CHAR:
            if (state && state->engine && state->menu.open && state->menu.page == DesktopMenuController::Page::Launcher && state->menu.launcher_add_friend_active) {
                if (wparam == '\r') {
                    state->menu.submit_launcher_add_friend(*state->engine);
                } else if (wparam == '\b') {
                    (void)state->menu.handle_launcher_backspace(*state->engine);
                } else if (wparam >= 32u && wparam <= 126u) {
                    (void)state->menu.handle_launcher_char(*state->engine, static_cast<char>(wparam));
                }
                return 0;
            }
            if (state && state->engine && state->engine->is_any_vgui_dialog_open()) {
                if (wparam >= 32u && wparam <= 126u) {
                    (void)state->engine->handle_vgui_dialog_char(static_cast<char>(wparam));
                }
                return 0;
            }
            if (state && state->engine && state->engine->is_console_overlay_open()) {
                if (wparam >= 32u && wparam <= 126u) {
                    const char ch = static_cast<char>(wparam);
                    if (ch != '`' && ch != '~') {
                        state->engine->console_append_char(ch);
                    }
                }
            } else if (state && state->engine && state->engine->is_chat_input_open()) {
                if (state->suppress_next_chat_char) {
                    state->suppress_next_chat_char = false;
                    return 0;
                }
                if (wparam >= 32u && wparam <= 126u) {
                    state->engine->chat_input_append_char(static_cast<char>(wparam));
                }
            }
            return 0;
        case WM_KILLFOCUS:
            if (state) {
                state->want_mouse_lock = false;
                state->suppress_next_chat_char = false;
                set_win32_mouse_lock(*state, false);
                if (state->engine) {
                    state->engine->set_scoreboard_visible(false);
                    state->engine->set_voice_push_to_talk(false);
                }
            }
            return 0;
        case WM_NCLBUTTONDOWN:
            if (state) {
                state->want_mouse_lock = false;
                set_win32_mouse_lock(*state, false);
            }
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        case WM_MOUSEWHEEL:
            if (state && state->engine && !state->engine->is_console_overlay_open() &&
                !state->menu.open && !is_gameplay_overlay_open(*state->engine)) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
                if (delta != 0) {
                    state->engine->cycle_weapon(delta > 0 ? 1 : -1);
                }
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (state && state->engine && !state->engine->is_console_overlay_open()) {
                RECT crc{};
                GetClientRect(hwnd, &crc);
                const gsr::f32 cw = static_cast<gsr::f32>(std::max<LONG>(1, crc.right - crc.left));
                const gsr::f32 ch = static_cast<gsr::f32>(std::max<LONG>(1, crc.bottom - crc.top));
                const gsr::f32 mx = static_cast<gsr::f32>(GET_X_LPARAM(lparam)) * (std::max(1.0f, state->engine->hud().screen_width()) / cw);
                const gsr::f32 my = static_cast<gsr::f32>(GET_Y_LPARAM(lparam)) * (std::max(1.0f, state->engine->hud().screen_height()) / ch);
                if (state->engine->is_any_vgui_dialog_open() || state->engine->invite_toast().visible) {
                    bool started = false;
                    std::string clip;
                    if (state->engine->handle_vgui_dialog_click(mx, my, started, clip)) {
                        if (!clip.empty()) {
                            set_win32_clipboard_utf8(hwnd, clip);
                        }
                        if (started) {
                            state->menu.open = false;
                            save_desktop_settings(*state->engine);
                            if (state->engine->has_loaded_world()) {
                                state->want_mouse_lock = true;
                            }
                        } else {
                            state->engine->save_multiplayer_stores(".");
                        }
                        return 0;
                    }
                }
                if (state->menu.open && state->menu.page == DesktopMenuController::Page::Launcher) {
                    if (state->menu.handle_launcher_click(*state->engine, state->cam, [hwnd]() { return browse_win32_folder(hwnd); }, mx, my)) {
                        state->running = false;
                    }
                    return 0;
                }
                if (state->menu.open) {
                    const int hit = state->engine->hud().hit_test_main_menu(
                        state->engine->main_menu_state(),
                        static_cast<gsr::f32>(mx),
                        static_cast<gsr::f32>(my)
                    );
                    if (hit >= 0) {
                        state->menu.selected = hit;
                        if (state->menu.activate_selected(*state->engine, state->cam,
                                                          [hwnd]() { return browse_win32_folder(hwnd); })) {
                            state->running = false;
                            PostQuitMessage(0);
                        } else if (!state->menu.open && state->engine->has_loaded_world()) {
                            state->want_mouse_lock = true;
                        }
                    }
                    return 0;
                }
                if (is_gameplay_overlay_open(*state->engine)) {
                    return 0;
                }
                if (!state->mouse_locked && state->engine->has_loaded_world()) {
                    state->want_mouse_lock = true;
                    state->suppress_next_fire = true;
                    set_win32_mouse_lock(*state, true);
                }
            }
            return 0;
        case WM_INPUT:
            if (state && state->mouse_locked && state->raw_input_active) {
                RAWINPUT raw{};
                UINT sz = sizeof(raw);
                if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, &raw, &sz, sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1)) {
                    if (raw.header.dwType == RIM_TYPEMOUSE && (raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0) {
                        state->raw_dx += static_cast<int>(raw.data.mouse.lLastX);
                        state->raw_dy += static_cast<int>(raw.data.mouse.lLastY);
                    }
                }
            }
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        case WM_MOUSEMOVE:
            if (state && state->engine && !state->engine->is_console_overlay_open()) {
                RECT crc{};
                GetClientRect(hwnd, &crc);
                const gsr::f32 cw = static_cast<gsr::f32>(std::max<LONG>(1, crc.right - crc.left));
                const gsr::f32 ch = static_cast<gsr::f32>(std::max<LONG>(1, crc.bottom - crc.top));
                const gsr::f32 mx = static_cast<gsr::f32>(GET_X_LPARAM(lparam)) * (std::max(1.0f, state->engine->hud().screen_width()) / cw);
                const gsr::f32 my = static_cast<gsr::f32>(GET_Y_LPARAM(lparam)) * (std::max(1.0f, state->engine->hud().screen_height()) / ch);
                if (state->menu.open && state->menu.page == DesktopMenuController::Page::Launcher) {
                    state->menu.handle_launcher_hover(*state->engine, mx, my);
                    return 0;
                }
                if (state->menu.open) {
                    const int hit = state->engine->hud().hit_test_main_menu(
                        state->engine->main_menu_state(),
                        mx,
                        my
                    );
                    if (hit >= 0 && hit != state->menu.selected) {
                        state->menu.selected = hit;
                        state->menu.sync_to_engine(*state->engine);
                    }
                    return 0;
                }
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

struct Win32MicCapture {
    HWAVEIN handle = nullptr;
    static constexpr int kBuffers = 4;
    static constexpr int kSamples = 320; // 20 ms at 16 kHz
    WAVEHDR headers[kBuffers]{};
    gsr::i16 pcm[kBuffers][kSamples]{};
    bool active = false;

    void start() {
        if (active) return;
        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = 1;
        fmt.nSamplesPerSec = 16000;
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = 2;
        fmt.nAvgBytesPerSec = 32000;
        if (waveInOpen(&handle, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
            handle = nullptr;
            return;
        }
        for (int i = 0; i < kBuffers; ++i) {
            headers[i] = {};
            headers[i].lpData = reinterpret_cast<LPSTR>(pcm[i]);
            headers[i].dwBufferLength = static_cast<DWORD>(kSamples * sizeof(gsr::i16));
            if (waveInPrepareHeader(handle, &headers[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR ||
                waveInAddBuffer(handle, &headers[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                stop();
                return;
            }
        }
        if (waveInStart(handle) != MMSYSERR_NOERROR) {
            stop();
            return;
        }
        active = true;
    }

    void poll(gsr::runtime::Engine& engine) {
        if (!active || !handle) return;
        for (int i = 0; i < kBuffers; ++i) {
            if ((headers[i].dwFlags & WHDR_DONE) != 0) {
                const std::size_t n = headers[i].dwBytesRecorded / sizeof(gsr::i16);
                if (n > 0) {
                    engine.push_local_voice_pcm(std::span<const gsr::i16>(pcm[i], n));
                }
                headers[i].dwBytesRecorded = 0;
                headers[i].dwFlags &= ~static_cast<DWORD>(WHDR_DONE);
                if (waveInAddBuffer(handle, &headers[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                    stop();
                    return;
                }
            }
        }
    }

    void stop() {
        if (!handle) {
            active = false;
            return;
        }
        waveInReset(handle);
        for (int i = 0; i < kBuffers; ++i) {
            if ((headers[i].dwFlags & WHDR_PREPARED) != 0) {
                waveInUnprepareHeader(handle, &headers[i], sizeof(WAVEHDR));
            }
        }
        waveInClose(handle);
        handle = nullptr;
        active = false;
    }

    ~Win32MicCapture() { stop(); }
};

int run_win32_windowed(
    gsr::runtime::EngineConfig config,
    const std::vector<std::string>& startup_cmds,
    bool explicit_game_arg
) {
    HINSTANCE hinst = GetModuleHandleW(nullptr);
    const wchar_t* kClassName = L"GoldSrcRebornWindowClass";

    if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {
        using SetDpiCtxFn = BOOL(WINAPI*)(HANDLE);
        auto fn = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(u32, "SetProcessDpiAwarenessContext"));
        if (fn != nullptr) {
            (void)fn(reinterpret_cast<HANDLE>(-4)); // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
        } else {
            SetProcessDPIAware();
        }
    }

    // Drain any stale thread messages (e.g. WM_QUIT from an earlier in-process FFI session on this thread).
    {
        MSG stale_msg{};
        while (PeekMessageW(&stale_msg, nullptr, 0, 0, PM_REMOVE)) {}
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = win32_wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = kClassName;

    const ATOM class_atom = RegisterClassExW(&wc);
    if (class_atom == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        gsr::core::log_error("Desktop", "Failed to register Win32 window class.");
        return 1;
    }

    auto unregister_win32_class = [&]() {
        (void)UnregisterClassW(kClassName, hinst);
    };

    constexpr int kInitWidth = 1280;
    constexpr int kInitHeight = 720;
    RECT rect{0, 0, kInitWidth, kInitHeight};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);

    HWND hwnd = CreateWindowExW(
        0,
        kClassName,
        L"GoldSrc Reborn " GSR_WIDEN(GSR_VERSION_LABEL) L" - Launcher",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        rect.right - rect.left,
        rect.bottom - rect.top,
        nullptr,
        nullptr,
        hinst,
        nullptr
    );

    if (!hwnd) {
        gsr::core::log_error("Desktop", "Failed to create Win32 window.");
        unregister_win32_class();
        return 1;
    }

    DragAcceptFiles(hwnd, TRUE);

    Win32AppState state{};
    state.hwnd = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));

    {
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01; // HID_USAGE_PAGE_GENERIC
        rid.usUsage = 0x02;     // HID_USAGE_GENERIC_MOUSE
        rid.dwFlags = 0;
        rid.hwndTarget = hwnd;
        state.raw_input_active = (RegisterRawInputDevices(&rid, 1, sizeof(rid)) != FALSE);
        if (!state.raw_input_active) {
            gsr::core::log_warn("Desktop", "Win32 RegisterRawInputDevices failed; falling back to cursor polling.");
        }
    }

    auto teardown_win32_window = [&]() {
        set_win32_mouse_lock(state, false);
        ClipCursor(nullptr);
        if (state.raw_input_active) {
            RAWINPUTDEVICE rid{};
            rid.usUsagePage = 0x01;
            rid.usUsage = 0x02;
            rid.dwFlags = RIDEV_REMOVE;
            rid.hwndTarget = nullptr;
            (void)RegisterRawInputDevices(&rid, 1, sizeof(rid));
            state.raw_input_active = false;
        }
        state.engine = nullptr;
        if (hwnd != nullptr) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            DragAcceptFiles(hwnd, FALSE);
            DestroyWindow(hwnd);
            hwnd = nullptr;
            state.hwnd = nullptr;
        }
        MSG drain_msg{};
        while (PeekMessageW(&drain_msg, nullptr, 0, 0, PM_REMOVE)) {}
        unregister_win32_class();
    };

    config.surface.window_handle = hwnd;
    config.surface.display_handle = hinst;
    config.surface.width = static_cast<gsr::u32>(kInitWidth);
    config.surface.height = static_cast<gsr::u32>(kInitHeight);

    gsr::runtime::Engine engine;
    auto init_res = engine.initialize(config);
    if (!init_res) {
        gsr::core::log_error("Desktop", "Engine initialization failed: " + init_res.error().message);
        MessageBoxA(
            hwnd,
            ("Failed to initialize graphics:\n" + init_res.error().message).c_str(),
            "GoldSrc Reborn " GSR_VERSION_LABEL,
            MB_ICONERROR | MB_OK
        );
        teardown_win32_window();
        return 1;
    }
    state.engine = &engine;
    load_desktop_settings(engine);
    if (!config.initial_map_path.empty() || explicit_game_arg || (!config.game_dir.empty() && config.game_dir != "valve")) {
        state.menu.page = DesktopMenuController::Page::Main;
    }
    state.menu.load_saved_valve_folder(engine);

    for (const auto& cmd : startup_cmds) {
        engine.execute_command(cmd);
    }

    if (engine.has_loaded_world()) {
        state.cam.yaw = engine.loaded_world_info().spawn_yaw_radians;
        state.cam.pitch = 0.0f;
        state.menu.open = false;
        state.want_mouse_lock = true;
    } else {
        state.menu.open = true;
        state.want_mouse_lock = false;
    }
    state.menu.sync_to_engine(engine);
    update_win32_title(state, 60, false);

    const auto start_time = std::chrono::steady_clock::now();
    auto last_time = start_time;
    auto last_hud_time = start_time;
    int hud_frames = 0;

    MSG msg{};
    Win32MicCapture win_mic{};
    while (state.running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                state.running = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (!state.running) break;

        {
            const bool want_fs = engine.console().get_bool("r_fullscreen", false);
            const int want_w = std::clamp(
                static_cast<int>(std::lround(engine.console().get_float("r_width", static_cast<float>(state.applied_width)))),
                320,
                7680
            );
            const int want_h = std::clamp(
                static_cast<int>(std::lround(engine.console().get_float("r_height", static_cast<float>(state.applied_height)))),
                240,
                4320
            );
            if (want_fs != state.is_fullscreen) {
                state.applied_width = want_w;
                state.applied_height = want_h;
                apply_win32_fullscreen(
                    hwnd,
                    want_fs,
                    state.is_fullscreen,
                    state.saved_style,
                    state.saved_ex_style,
                    state.saved_rect,
                    state.mouse_locked
                );
                engine.resize(static_cast<gsr::u32>(want_w), static_cast<gsr::u32>(want_h));
            } else if (want_w != state.applied_width || want_h != state.applied_height) {
                state.applied_width = want_w;
                state.applied_height = want_h;
                if (!state.is_fullscreen) {
                    apply_win32_resolution(hwnd, want_w, want_h);
                }
                engine.resize(static_cast<gsr::u32>(want_w), static_cast<gsr::u32>(want_h));
                if (!state.is_fullscreen) {
                    if (state.mouse_locked) {
                        RECT rc{};
                        GetClientRect(hwnd, &rc);
                        POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
                        ClientToScreen(hwnd, &tl);
                        ClientToScreen(hwnd, &br);
                        RECT clip{tl.x, tl.y, br.x, br.y};
                        ClipCursor(&clip);
                    }
                } else {
                    RECT rc{0, 0, want_w, want_h};
                    const DWORD style = state.saved_style ? state.saved_style : static_cast<DWORD>(WS_OVERLAPPEDWINDOW);
                    AdjustWindowRect(&rc, style, FALSE);
                    state.saved_rect.right = state.saved_rect.left + (rc.right - rc.left);
                    state.saved_rect.bottom = state.saved_rect.top + (rc.bottom - rc.top);
                }
            }
        }

        if (state.minimized || IsIconic(hwnd)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            last_time = std::chrono::steady_clock::now();
            continue;
        }

        const auto now = std::chrono::steady_clock::now();
        const float elapsed = std::chrono::duration<float>(now - start_time).count();
        const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
        last_time = now;

        gsr::physics::MoveCommand cmd{};
        cmd.yaw = state.cam.yaw;
        cmd.pitch = state.cam.pitch;

        const bool can_lock = (GetForegroundWindow() == hwnd) &&
                              !engine.is_console_overlay_open() &&
                              !state.menu.open &&
                              !is_gameplay_overlay_open(engine) &&
                              engine.has_loaded_world();
        if (!can_lock) {
            state.want_mouse_lock = false;
            engine.set_scoreboard_visible(false);
        }
        set_win32_mouse_lock(state, state.want_mouse_lock && can_lock);
        if (state.mouse_locked) {
            if (state.raw_input_active) {
                const int dx = state.raw_dx;
                const int dy = state.raw_dy;
                state.raw_dx = 0;
                state.raw_dy = 0;
                if (dx != 0 || dy != 0) {
                    const gsr::f32 sens = engine.console().get_float("sensitivity", 3.0f);
                    const gsr::f32 inv_y = engine.console().get_bool("m_invert_y", false) ? -1.0f : 1.0f;
                    const gsr::f32 scale = 0.00075f * sens;
                    state.cam.yaw += static_cast<gsr::f32>(dx) * scale;
                    state.cam.pitch = std::clamp(
                        state.cam.pitch - static_cast<gsr::f32>(dy) * scale * inv_y,
                        -1.50f,
                        1.50f
                    );
                }
            } else {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
                ClientToScreen(hwnd, &tl);
                ClientToScreen(hwnd, &br);
                const int cx = (tl.x + br.x) / 2;
                const int cy = (tl.y + br.y) / 2;
                POINT cur{};
                if (GetCursorPos(&cur)) {
                    const int dx = cur.x - cx;
                    const int dy = cur.y - cy;
                    if (dx != 0 || dy != 0) {
                        const gsr::f32 sens = engine.console().get_float("sensitivity", 3.0f);
                        const gsr::f32 inv_y = engine.console().get_bool("m_invert_y", false) ? -1.0f : 1.0f;
                        const gsr::f32 scale = 0.00075f * sens;
                        state.cam.yaw += static_cast<gsr::f32>(dx) * scale;
                        state.cam.pitch = std::clamp(
                            state.cam.pitch - static_cast<gsr::f32>(dy) * scale * inv_y,
                            -1.50f,
                            1.50f
                        );
                        SetCursorPos(cx, cy);
                    }
                }
            }
            cmd.yaw = state.cam.yaw;
            cmd.pitch = state.cam.pitch;

            auto key_down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
            cmd.forward  = (key_down('W') || key_down(VK_UP) ? 1.0f : 0.0f) -
                           (key_down('S') || key_down(VK_DOWN) ? 1.0f : 0.0f);
            cmd.right    = (key_down('D') || key_down(VK_RIGHT) ? 1.0f : 0.0f) -
                           (key_down('A') || key_down(VK_LEFT) ? 1.0f : 0.0f);
            cmd.up       = (key_down(VK_SPACE) ? 1.0f : 0.0f) -
                           (key_down(VK_CONTROL) || key_down('C') ? 1.0f : 0.0f);
            cmd.jump     = key_down(VK_SPACE);
            cmd.crouch   = key_down(VK_CONTROL) || key_down('C');
            cmd.sprint   = key_down(VK_SHIFT);
            cmd.use      = key_down('E');
            if (!key_down(VK_LBUTTON)) {
                state.suppress_next_fire = false;
            }
            cmd.fire     = (!state.suppress_next_fire && key_down(VK_LBUTTON)) || key_down(VK_RETURN);
            cmd.alt_fire = key_down(VK_RBUTTON);
            cmd.reload   = key_down('R');
            engine.set_scoreboard_visible(key_down(VK_TAB));
            const bool ptt = key_down('K');
            engine.set_voice_push_to_talk(ptt);
            if (ptt && engine.is_multiplayer_connected()) {
                win_mic.start();
                win_mic.poll(engine);
            } else if (win_mic.active) {
                win_mic.stop();
            }
        } else {
            if (win_mic.active) {
                win_mic.stop();
            }
            engine.set_voice_push_to_talk(false);
        }

        if (!state.menu.open && engine.has_loaded_world()) {
            engine.step_player(cmd, dt);
        }
        {
            gsr::f32 ry = 0.0f, rp = 0.0f;
            if (engine.take_restored_view_angles(ry, rp)) {
                state.cam.yaw = ry;
                state.cam.pitch = rp;
            }
        }

        gsr::rhi::FrameInput frame{};
        frame.time_seconds = elapsed;
        frame.camera_yaw = state.cam.yaw;
        frame.camera_pitch = state.cam.pitch;
        frame.use_free_camera = engine.has_loaded_world();
        frame.camera_position = engine.player().eye_position_yup();

        if (!engine.render_frame(frame)) {
            gsr::core::log_error("Desktop", "Frame rendering failed; exiting.");
            break;
        }
        pace_frame_if_capped(now, engine.console().get_float("fps_max", 0.0f));

        ++hud_frames;
        const float hud_elapsed = std::chrono::duration<float>(now - last_hud_time).count();
        if (hud_elapsed >= 0.35f) {
            const int fps = static_cast<int>(std::round(static_cast<float>(hud_frames) / hud_elapsed));
            update_win32_title(state, fps, cmd.sprint);
            if (state.menu.open && state.menu.page == DesktopMenuController::Page::JoinServer) {
                state.menu.sync_to_engine(engine);
            }
            hud_frames = 0;
            last_hud_time = now;
        }
    }

    win_mic.stop();
    set_win32_mouse_lock(state, false);
    state.engine = nullptr;
    engine.shutdown();
    teardown_win32_window();
    return 0;
}

#elif defined(GSR_HAS_X11) && GSR_HAS_X11

void apply_x11_fullscreen(Display* dpy, Window win, bool want_fullscreen) {
    if (!dpy || !win) {
        return;
    }
    Atom wm_state = XInternAtom(dpy, "_NET_WM_STATE", False);
    Atom wm_fullscreen = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    if (wm_state == None || wm_fullscreen == None) {
        return;
    }

    XEvent xev{};
    xev.type = ClientMessage;
    xev.xclient.window = win;
    xev.xclient.message_type = wm_state;
    xev.xclient.format = 32;
    xev.xclient.data.l[0] = want_fullscreen ? 1 : 0;
    xev.xclient.data.l[1] = static_cast<long>(wm_fullscreen);
    xev.xclient.data.l[2] = 0;
    xev.xclient.data.l[3] = 1;
    xev.xclient.data.l[4] = 0;

    XSendEvent(
        dpy,
        DefaultRootWindow(dpy),
        False,
        SubstructureRedirectMask | SubstructureNotifyMask,
        &xev
    );
    XFlush(dpy);
}

void apply_x11_resolution(Display* dpy, Window win, int w, int h) {
    if (!dpy || !win) {
        return;
    }
    const unsigned int clamped_w = static_cast<unsigned int>(std::clamp(w, 320, 7680));
    const unsigned int clamped_h = static_cast<unsigned int>(std::clamp(h, 240, 4320));
    XResizeWindow(dpy, win, clamped_w, clamped_h);
    XFlush(dpy);
}

int run_x11_windowed(
    gsr::runtime::EngineConfig config,
    const std::vector<std::string>& startup_cmds,
    bool explicit_game_arg
) {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        gsr::core::log_warn("Desktop", "No X11 DISPLAY available; running single-frame headless fallback.");
        gsr::runtime::Engine engine;
        auto res = engine.initialize(config);
        if (!res) {
            gsr::core::log_error("Desktop", "Engine init failed: " + res.error().message);
            return 1;
        }
        for (const auto& cmd : startup_cmds) engine.execute_command(cmd);
        engine.tick_once();
        engine.shutdown();
        return 0;
    }

    constexpr gsr::u32 kInitWidth = 1280;
    constexpr gsr::u32 kInitHeight = 720;
    const int screen = DefaultScreen(dpy);
    Window win = XCreateSimpleWindow(
        dpy, RootWindow(dpy, screen), 50, 50, kInitWidth, kInitHeight, 1,
        BlackPixel(dpy, screen), BlackPixel(dpy, screen)
    );

    XStoreName(dpy, win, "GoldSrc Reborn " GSR_VERSION_LABEL " - Launcher");
    Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_delete, 1);
    XSelectInput(
        dpy, win,
        ExposureMask | KeyPressMask | KeyReleaseMask | StructureNotifyMask |
            FocusChangeMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask
    );
    XMapWindow(dpy, win);
    XFlush(dpy);

    config.surface.display_handle = dpy;
    config.surface.x11_window = static_cast<std::uintptr_t>(win);
    config.surface.width = kInitWidth;
    config.surface.height = kInitHeight;

    gsr::runtime::Engine engine;
    auto init_res = engine.initialize(config);
    if (!init_res) {
        gsr::core::log_error("Desktop", "Engine initialization failed: " + init_res.error().message);
        XDestroyWindow(dpy, win);
        XCloseDisplay(dpy);
        return 1;
    }
    DesktopMenuController menu{};
    load_desktop_settings(engine);
    if (!config.initial_map_path.empty() || explicit_game_arg || (!config.game_dir.empty() && config.game_dir != "valve")) {
        menu.page = DesktopMenuController::Page::Main;
    }
    menu.load_saved_valve_folder(engine);
    for (const auto& cmd : startup_cmds) engine.execute_command(cmd);

    CameraInputState cam{};
    if (engine.has_loaded_world()) {
        cam.yaw = engine.loaded_world_info().spawn_yaw_radians;
        cam.pitch = 0.0f;
        menu.open = false;
    } else {
        menu.open = true;
    }
    menu.sync_to_engine(engine);
    XStoreName(dpy, win, build_desktop_window_title(engine, 60, false).c_str());

    bool running = true;
    bool is_fullscreen = false;
    bool x11_focused = true;
    bool x11_mapped = true;
    bool x11_skip_next_motion = false;
    bool k_w = false, k_s = false, k_a = false, k_d = false, k_sp = false, k_ctrl = false, k_sh = false, k_use = false;
    bool k_fire = false, k_alt_fire = false, k_reload = false;
    bool x11_cursor_hidden = false;
    Pixmap blank_pm = XCreatePixmap(dpy, win, 1, 1, 1);
    XColor dummy_col{};
    Cursor blank_cursor = XCreatePixmapCursor(dpy, blank_pm, blank_pm, &dummy_col, &dummy_col, 0, 0);
    XFreePixmap(dpy, blank_pm);
    std::array<bool, 256> key_down{};
    gsr::u32 cur_w = kInitWidth;
    gsr::u32 cur_h = kInitHeight;
    int applied_width = static_cast<int>(kInitWidth);
    int applied_height = static_cast<int>(kInitHeight);
    bool pending_windowed_resize = false;
    int x11_team_menu_selected = 1;
    int x11_last_team_choice = 2;

    auto clear_held_inputs = [&]() {
        k_alt_fire = false;
        k_w = false;
        k_s = false;
        k_a = false;
        k_d = false;
        k_sp = false;
        k_ctrl = false;
        k_sh = false;
        k_use = false;
        k_fire = false;
        k_reload = false;
        engine.set_scoreboard_visible(false);
        engine.set_voice_push_to_talk(false);
    };

    const auto start_time = std::chrono::steady_clock::now();
    auto last_time = start_time;
    auto last_hud_time = start_time;
    int hud_frames = 0;

    while (running) {
        while (XPending(dpy) > 0) {
            XEvent ev{};
            XNextEvent(dpy, &ev);
            if (ev.type == ClientMessage && static_cast<Atom>(ev.xclient.data.l[0]) == wm_delete) {
                running = false;
            } else if (ev.type == FocusIn) {
                x11_focused = true;
            } else if (ev.type == FocusOut) {
                x11_focused = false;
                clear_held_inputs();
                key_down.fill(false);
            } else if (ev.type == UnmapNotify) {
                x11_mapped = false;
                clear_held_inputs();
                key_down.fill(false);
            } else if (ev.type == MapNotify) {
                x11_mapped = true;
            } else if (ev.type == KeyRelease) {
                // Filter synthetic KeyRelease+KeyPress auto-repeat pairs so held movement doesn't stutter
                // and discrete toggles / Escape can detect repeats via key_down[keycode].
                bool is_auto_repeat_release = false;
                if (XEventsQueued(dpy, QueuedAfterReading) > 0) {
                    XEvent next{};
                    XPeekEvent(dpy, &next);
                    if (next.type == KeyPress &&
                        next.xkey.time == ev.xkey.time &&
                        next.xkey.keycode == ev.xkey.keycode) {
                        is_auto_repeat_release = true;
                    }
                }
                if (is_auto_repeat_release) {
                    continue;
                }

                const unsigned int kc = ev.xkey.keycode;
                if (kc < key_down.size()) {
                    key_down[kc] = false;
                }

                const KeySym sym = XLookupKeysym(&ev.xkey, 0);
                if (sym == XK_w || sym == XK_W || sym == XK_Up) k_w = false;
                if (sym == XK_s || sym == XK_S || sym == XK_Down) k_s = false;
                if (sym == XK_a || sym == XK_A || sym == XK_Left) k_a = false;
                if (sym == XK_d || sym == XK_D || sym == XK_Right) k_d = false;
                if (sym == XK_space) k_sp = false;
                if (sym == XK_e || sym == XK_E) k_use = false;
                if (sym == XK_r || sym == XK_R) k_reload = false;
                if (sym == XK_Return) k_fire = false;
                if (sym == XK_Tab) engine.set_scoreboard_visible(false);
                if (sym == XK_k || sym == XK_K) engine.set_voice_push_to_talk(false);
                if (sym == XK_Control_L || sym == XK_Control_R || sym == XK_c || sym == XK_C) k_ctrl = false;
                if (sym == XK_Shift_L || sym == XK_Shift_R) k_sh = false;
            } else if (ev.type == KeyPress) {
                const unsigned int kc = ev.xkey.keycode;
                const bool is_repeat = (kc < key_down.size()) ? key_down[kc] : false;
                if (kc < key_down.size()) {
                    key_down[kc] = true;
                }

                char text_buf[16]{};
                KeySym typed_sym = NoSymbol;
                const int text_len = XLookupString(
                    &ev.xkey,
                    text_buf,
                    static_cast<int>(sizeof(text_buf) - 1),
                    &typed_sym,
                    nullptr
                );
                const KeySym sym = XLookupKeysym(&ev.xkey, 0);
                const bool is_fullscreen_toggle =
                    (sym == XK_F11) ||
                    (((ev.xkey.state & Mod1Mask) != 0) && (sym == XK_Return || sym == XK_KP_Enter));
                const bool is_console_toggle = (sym == XK_grave || sym == XK_asciitilde ||
                                                typed_sym == XK_grave || typed_sym == XK_asciitilde);

                if (is_fullscreen_toggle) {
                    if (!is_repeat) {
                        const bool fs = !engine.console().get_bool("r_fullscreen", false);
                        engine.console().set_cvar("r_fullscreen", fs ? "1" : "0");
                        (void)save_desktop_settings(engine);
                        if (menu.open) {
                            menu.sync_to_engine(engine);
                        }
                    }
                } else if (is_console_toggle) {
                    if (!is_repeat) {
                        engine.toggle_console_overlay();
                        if (engine.is_console_overlay_open()) {
                            clear_held_inputs();
                        }
                    }
                } else if (engine.is_console_overlay_open()) {
                    if (sym == XK_Escape) {
                        if (!is_repeat) {
                            engine.toggle_console_overlay();
                        }
                    } else if (sym == XK_Return || sym == XK_KP_Enter) {
                        if (!is_repeat) {
                            engine.console_submit_input();
                        }
                    } else if (sym == XK_BackSpace) {
                        engine.console_backspace();
                    } else {
                        for (int i = 0; i < text_len; ++i) {
                            const unsigned char uch = static_cast<unsigned char>(text_buf[i]);
                            if (uch >= 32u && uch <= 126u && uch != '`' && uch != '~') {
                                engine.console_append_char(static_cast<char>(uch));
                            }
                        }
                    }
                } else if (engine.is_buy_menu_open()) {
                    if ((sym == XK_Escape || sym == XK_b || sym == XK_B) && !is_repeat) {
                        engine.buy_menu_close();
                    } else if (sym == XK_Up) {
                        engine.buy_menu_move(-1);
                    } else if (sym == XK_Down) {
                        engine.buy_menu_move(1);
                    } else if ((sym == XK_Return || sym == XK_KP_Enter) && !is_repeat) {
                        (void)engine.buy_menu_confirm();
                    } else if (sym >= XK_0 && sym <= XK_8 && !is_repeat) {
                        (void)engine.buy_menu_select_number(static_cast<int>(sym - XK_0));
                    }
                } else if (engine.is_team_menu_open()) {
                    auto apply_team_opt = [&](int opt) {
                        engine.team_menu_select(opt);
                        if (opt == 1 || opt == 2) x11_last_team_choice = opt;
                        else if (opt == 5) x11_last_team_choice = (x11_last_team_choice == 1) ? 2 : 1;
                    };
                    if ((sym == XK_Escape || sym == XK_m || sym == XK_M) && !is_repeat) {
                        engine.team_menu_close();
                    } else if (sym == XK_Up) {
                        engine.team_menu_move(-1);
                        x11_team_menu_selected = (x11_team_menu_selected + 3) % 4;
                    } else if (sym == XK_Down) {
                        engine.team_menu_move(1);
                        x11_team_menu_selected = (x11_team_menu_selected + 1) % 4;
                    } else if (sym == XK_1 && !is_repeat) {
                        apply_team_opt(1);
                    } else if (sym == XK_2 && !is_repeat) {
                        apply_team_opt(2);
                    } else if (sym == XK_5 && !is_repeat) {
                        apply_team_opt(5);
                    } else if (sym == XK_6 && !is_repeat) {
                        apply_team_opt(6);
                    } else if ((sym == XK_Return || sym == XK_KP_Enter) && !is_repeat) {
                        apply_team_opt(team_menu_option_for_index(x11_team_menu_selected));
                    }
                } else if (engine.is_chat_input_open()) {
                    if (sym == XK_Escape) {
                        if (!is_repeat) engine.chat_input_cancel();
                    } else if (sym == XK_Return || sym == XK_KP_Enter) {
                        if (!is_repeat) engine.chat_input_submit();
                    } else if (sym == XK_BackSpace) {
                        engine.chat_input_backspace();
                    } else {
                        for (int i = 0; i < text_len; ++i) {
                            const unsigned char uch = static_cast<unsigned char>(text_buf[i]);
                            if (uch >= 32u && uch <= 126u) {
                                engine.chat_input_append_char(static_cast<char>(uch));
                            }
                        }
                    }
                } else if (menu.open) {
                    if (sym == XK_Escape && !is_repeat) {
                        (void)menu.handle_escape(engine);
                    } else if (sym == XK_Up) {
                        --menu.selected;
                        menu.sync_to_engine(engine);
                    } else if (sym == XK_Down) {
                        ++menu.selected;
                        menu.sync_to_engine(engine);
                    } else if (sym == XK_Left) {
                        menu.adjust_selected(engine, -1);
                    } else if (sym == XK_Right) {
                        menu.adjust_selected(engine, 1);
                    } else if ((sym == XK_Return || sym == XK_KP_Enter) && !is_repeat) {
                        if (menu.activate_selected(engine, cam, nullptr)) {
                            running = false;
                        }
                    }
                } else {
                    if (!is_repeat) {
                        if (sym == XK_Escape) {
                            menu.open = true;
                            menu.selected = 0;
                            menu.sync_to_engine(engine);
                            clear_held_inputs();
                        } else if (sym == XK_b || sym == XK_B) {
                            engine.toggle_buy_menu();
                            clear_held_inputs();
                        } else if (sym == XK_m || sym == XK_M) {
                            engine.toggle_team_menu();
                            x11_team_menu_selected = (x11_last_team_choice == 1) ? 0 : 1;
                            clear_held_inputs();
                        } else if ((sym == XK_y || sym == XK_Y) && engine.is_multiplayer_connected()) {
                            engine.open_chat_input(false);
                            clear_held_inputs();
                        } else if ((sym == XK_u || sym == XK_U) && engine.is_multiplayer_connected()) {
                            engine.open_chat_input(true);
                            clear_held_inputs();
                        } else if (sym == XK_f || sym == XK_F) {
                            engine.toggle_flashlight();
                        } else if (sym == XK_g || sym == XK_G) {
                            if (engine.mod_manifest().kind == gsr::formats::ModKind::CounterStrike) {
                                engine.execute_command("drop");
                            } else {
                                const bool fb = !engine.console().get_bool("r_fullbright", false);
                                engine.console().set_cvar("r_fullbright", fb ? "1" : "0");
                            }
                        } else if (sym == XK_F4) {
                            const bool fb = !engine.console().get_bool("r_fullbright", false);
                            engine.console().set_cvar("r_fullbright", fb ? "1" : "0");
                        } else if (sym == XK_v || sym == XK_V) {
                            engine.execute_command("noclip");
                        } else if (sym == XK_p || sym == XK_P) {
                            const bool pvs = !engine.console().get_bool("r_pvs", true);
                            engine.console().set_cvar("r_pvs", pvs ? "1" : "0");
                        } else if (sym == XK_k || sym == XK_K) {
                            engine.set_voice_push_to_talk(true);
                        } else if (sym >= XK_1 && sym <= XK_5) {
                            engine.select_weapon_slot(static_cast<gsr::u8>(sym - XK_0));
                        } else if (sym >= XK_6 && sym <= XK_9) {
                            engine.select_weapon(static_cast<gsr::world::WeaponId>(sym - XK_1));
                        } else if (sym == XK_0) {
                            engine.select_weapon(gsr::world::WeaponId::Egon);
                        } else if (sym == XK_q || sym == XK_Q) {
                            engine.execute_command("lastinv");
                        } else if (sym == XK_F6) {
                            (void)engine.save_game("quicksave");
                        } else if (sym == XK_F7) {
                            const int rm = (static_cast<int>(engine.console().get_float("vm_rot_mode", 1.0f)) + 1) % 6;
                            engine.console().set_cvar("vm_rot_mode", std::to_string(rm));
                            engine.console().set_cvar("vm_debug", "1");
                        } else if (sym == XK_F8) {
                            engine.console().set_cvar("vm_debug", "1");
                            engine.execute_command("vm_dump");
                        } else if (sym == XK_F9) {
                            (void)engine.load_game("quicksave");
                        } else if (sym == XK_F10) {
                            const auto path = engine.capture_bug_report({}, GSR_VERSION_LABEL);
                            menu.status_notice = path.empty() ? "FAILED TO SAVE BUG REPORT" : ("SAVED BUG REPORT: " + path.string());
                            engine.console().print(menu.status_notice);
                            if (menu.open) menu.sync_to_engine(engine);
                        }
                    }
                    if (sym == XK_bracketleft) {
                        const float f = std::clamp(engine.console().get_float("default_fov", 90.0f) - 5.0f, 60.0f, 120.0f);
                        engine.console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                    } else if (sym == XK_bracketright) {
                        const float f = std::clamp(engine.console().get_float("default_fov", 90.0f) + 5.0f, 60.0f, 120.0f);
                        engine.console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                    }
                    if (sym == XK_w || sym == XK_W || sym == XK_Up) k_w = true;
                    if (sym == XK_s || sym == XK_S || sym == XK_Down) k_s = true;
                    if (sym == XK_a || sym == XK_A || sym == XK_Left) k_a = true;
                    if (sym == XK_d || sym == XK_D || sym == XK_Right) k_d = true;
                    if (sym == XK_space) k_sp = true;
                    if (sym == XK_e || sym == XK_E) k_use = true;
                    if (sym == XK_r || sym == XK_R) k_reload = true;
                    if (sym == XK_Return) k_fire = true;
                    if (sym == XK_Tab) engine.set_scoreboard_visible(true);
                    if (sym == XK_Control_L || sym == XK_Control_R || sym == XK_c || sym == XK_C) k_ctrl = true;
                    if (sym == XK_Shift_L || sym == XK_Shift_R) k_sh = true;
                }
            } else if (ev.type == ConfigureNotify) {
                const gsr::u32 new_w = static_cast<gsr::u32>(std::max(0, ev.xconfigure.width));
                const gsr::u32 new_h = static_cast<gsr::u32>(std::max(0, ev.xconfigure.height));
                if (new_w != cur_w || new_h != cur_h) {
                    cur_w = new_w;
                    cur_h = new_h;
                    engine.resize(cur_w, cur_h);
                }
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button1) {
                if (!engine.is_console_overlay_open()) {
                    XWindowAttributes wa{};
                    XGetWindowAttributes(dpy, win, &wa);
                    const gsr::f32 xw = static_cast<gsr::f32>(std::max(1, wa.width));
                    const gsr::f32 xh = static_cast<gsr::f32>(std::max(1, wa.height));
                    const gsr::f32 mx = static_cast<gsr::f32>(ev.xbutton.x) * (std::max(1.0f, engine.hud().screen_width()) / xw);
                    const gsr::f32 my = static_cast<gsr::f32>(ev.xbutton.y) * (std::max(1.0f, engine.hud().screen_height()) / xh);
                    bool started = false;
                    std::string clip;
                    if ((engine.is_any_vgui_dialog_open() || engine.invite_toast().visible) &&
                        engine.handle_vgui_dialog_click(mx, my, started, clip)) {
                        if (started) {
                            menu.open = false;
                            save_desktop_settings(engine);
                        } else {
                            engine.save_multiplayer_stores(".");
                        }
                    } else if (menu.open && menu.page == DesktopMenuController::Page::Launcher) {
                        if (menu.handle_launcher_click(engine, cam, nullptr, mx, my)) {
                            running = false;
                        }
                    } else if (menu.open) {
                        const int hit = engine.hud().hit_test_main_menu(
                            engine.main_menu_state(), mx, my
                        );
                        if (hit >= 0) {
                            menu.selected = hit;
                            if (menu.activate_selected(engine, cam, nullptr)) {
                                running = false;
                            }
                        }
                    } else if (!is_gameplay_overlay_open(engine)) {
                        if (x11_cursor_hidden) {
                            k_fire = true;
                        }
                    }
                }
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
                k_fire = false;
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button3) {
                if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
                    k_alt_fire = true;
                }
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button3) {
                k_alt_fire = false;
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button4) {
                if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
                    engine.cycle_weapon(1);
                }
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button5) {
                if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
                    engine.cycle_weapon(-1);
                }
            } else if (ev.type == MotionNotify && !engine.is_console_overlay_open()) {
                if (menu.open) {
                    XWindowAttributes wa{};
                    XGetWindowAttributes(dpy, win, &wa);
                    const gsr::f32 xw = static_cast<gsr::f32>(std::max(1, wa.width));
                    const gsr::f32 xh = static_cast<gsr::f32>(std::max(1, wa.height));
                    const gsr::f32 mx = static_cast<gsr::f32>(ev.xmotion.x) * (std::max(1.0f, engine.hud().screen_width()) / xw);
                    const gsr::f32 my = static_cast<gsr::f32>(ev.xmotion.y) * (std::max(1.0f, engine.hud().screen_height()) / xh);
                    if (menu.page == DesktopMenuController::Page::Launcher) {
                        menu.handle_launcher_hover(engine, mx, my);
                        continue;
                    }
                    const int hit = engine.hud().hit_test_main_menu(
                        engine.main_menu_state(), mx, my
                    );
                    if (hit >= 0 && hit != menu.selected) {
                        menu.selected = hit;
                        menu.sync_to_engine(engine);
                    }
                } else if (engine.has_loaded_world() && x11_focused && x11_cursor_hidden && !is_gameplay_overlay_open(engine)) {
                    const int cx = static_cast<int>(cur_w / 2);
                    const int cy = static_cast<int>(cur_h / 2);
                    if (ev.xmotion.x == cx && ev.xmotion.y == cy) {
                        // Ignore synthetic MotionNotify produced by XWarpPointer
                        continue;
                    }
                    if (x11_skip_next_motion) {
                        x11_skip_next_motion = false;
                        XWarpPointer(dpy, None, win, 0, 0, 0, 0, cx, cy);
                        continue;
                    }
                    const int dx = std::clamp(ev.xmotion.x - cx, -512, 512);
                    const int dy = std::clamp(ev.xmotion.y - cy, -512, 512);
                    const gsr::f32 sens = engine.console().get_float("sensitivity", 3.0f);
                    const gsr::f32 inv_y = engine.console().get_bool("m_invert_y", false) ? -1.0f : 1.0f;
                    const gsr::f32 scale = 0.00075f * sens;
                    cam.yaw += static_cast<gsr::f32>(dx) * scale;
                    cam.pitch = std::clamp(cam.pitch - static_cast<gsr::f32>(dy) * scale * inv_y, -1.50f, 1.50f);
                    XWarpPointer(dpy, None, win, 0, 0, 0, 0, cx, cy);
                }
            }
        }

        if (!running) break;

        {
            const bool want_fs = engine.console().get_bool("r_fullscreen", false);
            if (want_fs != is_fullscreen) {
                apply_x11_fullscreen(dpy, win, want_fs);
                is_fullscreen = want_fs;
                if (!is_fullscreen && pending_windowed_resize) {
                    apply_x11_resolution(dpy, win, applied_width, applied_height);
                    cur_w = static_cast<gsr::u32>(applied_width);
                    cur_h = static_cast<gsr::u32>(applied_height);
                    engine.resize(cur_w, cur_h);
                    pending_windowed_resize = false;
                }
            }
            const int want_w = std::clamp(
                static_cast<int>(std::lround(engine.console().get_float("r_width", static_cast<float>(applied_width)))),
                320,
                7680
            );
            const int want_h = std::clamp(
                static_cast<int>(std::lround(engine.console().get_float("r_height", static_cast<float>(applied_height)))),
                240,
                4320
            );
            if (want_w != applied_width || want_h != applied_height) {
                applied_width = want_w;
                applied_height = want_h;
                if (!is_fullscreen) {
                    apply_x11_resolution(dpy, win, want_w, want_h);
                    cur_w = static_cast<gsr::u32>(want_w);
                    cur_h = static_cast<gsr::u32>(want_h);
                    engine.resize(cur_w, cur_h);
                    pending_windowed_resize = false;
                } else {
                    pending_windowed_resize = true;
                }
            }
        }

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
        last_time = now;

        gsr::physics::MoveCommand cmd{};
        cmd.yaw = cam.yaw; cmd.pitch = cam.pitch;
        if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
            cmd.forward = (k_w ? 1.0f : 0.0f) - (k_s ? 1.0f : 0.0f);
            cmd.right = (k_d ? 1.0f : 0.0f) - (k_a ? 1.0f : 0.0f);
            cmd.up = (k_sp ? 1.0f : 0.0f) - (k_ctrl ? 1.0f : 0.0f);
            cmd.jump = k_sp; cmd.crouch = k_ctrl; cmd.sprint = k_sh; cmd.use = k_use;
            cmd.fire = k_fire; cmd.alt_fire = k_alt_fire; cmd.reload = k_reload;
        }
        const bool want_x11_hide = x11_focused &&
                                   !engine.is_console_overlay_open() &&
                                   !menu.open &&
                                   !is_gameplay_overlay_open(engine) &&
                                   engine.has_loaded_world();
        if (want_x11_hide != x11_cursor_hidden) {
            x11_cursor_hidden = want_x11_hide;
            if (x11_cursor_hidden) {
                x11_skip_next_motion = true;
                XDefineCursor(dpy, win, blank_cursor);
                XWarpPointer(dpy, None, win, 0, 0, 0, 0, static_cast<int>(cur_w / 2), static_cast<int>(cur_h / 2));
            } else {
                XUndefineCursor(dpy, win);
            }
        }
        if (!x11_mapped) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        if (!menu.open && engine.has_loaded_world()) {
            engine.step_player(cmd, dt);
        }
        {
            gsr::f32 ry = 0.0f, rp = 0.0f;
            if (engine.take_restored_view_angles(ry, rp)) {
                cam.yaw = ry;
                cam.pitch = rp;
            }
        }

        gsr::rhi::FrameInput frame{};
        frame.time_seconds = std::chrono::duration<float>(now - start_time).count();
        frame.camera_yaw = cam.yaw;
        frame.camera_pitch = cam.pitch;
        frame.use_free_camera = engine.has_loaded_world();
        frame.camera_position = engine.player().eye_position_yup();

        if (!engine.render_frame(frame)) break;
        pace_frame_if_capped(now, engine.console().get_float("fps_max", 0.0f));

        ++hud_frames;
        const float hud_elapsed = std::chrono::duration<float>(now - last_hud_time).count();
        if (hud_elapsed >= 0.35f) {
            const int fps = static_cast<int>(std::round(static_cast<float>(hud_frames) / hud_elapsed));
            XStoreName(dpy, win, build_desktop_window_title(engine, fps, cmd.sprint).c_str());
            if (menu.open && menu.page == DesktopMenuController::Page::JoinServer) {
                menu.sync_to_engine(engine);
            }
            hud_frames = 0;
            last_hud_time = now;
        }
    }

    XFreeCursor(dpy, blank_cursor);
    engine.shutdown();
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}

#endif

} // namespace

extern "C" int gsr_desktop_entry(int argc, char** argv) {
    gsr::runtime::EngineConfig config{};
    std::vector<std::string> startup_cmds;
    bool headless = false;
    bool dedicated = false;
    bool cli_backend_override = false;
    bool explicit_game_arg = false;
    gsr::u16 listen_port = gsr::net::kDefaultPort;

    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        } else if (arg.starts_with("--rhi=") || arg.starts_with("--backend=")) {
            const std::size_t eq = arg.find('=');
            const std::string_view raw_val = arg.substr(eq + 1);
            if (auto parsed = gsr::rhi::parse_backend_type(raw_val)) {
                config.graphics_backend = *parsed;
                cli_backend_override = true;
                if (*parsed == gsr::rhi::BackendType::Null) {
                    headless = true;
                }
            } else {
                gsr::core::log_warn("Desktop", "Ignoring unknown RHI backend: " + std::string(raw_val) + " (expected auto|vulkan|dx12|metal|null)");
            }
        } else if (arg == "--headless") {
            headless = true;
        } else if (arg == "--dedicated") {
            dedicated = true;
            headless = true;
            cli_backend_override = true;
            config.graphics_backend = gsr::rhi::BackendType::Null;
            config.enable_audio = false;
        } else if (arg == "--host") {
            startup_cmds.emplace_back("host");
        } else if (arg.starts_with("--port=")) {
            try {
                const int parsed = std::stoi(std::string(arg.substr(7)));
                if (parsed >= 1 && parsed <= 65535) {
                    listen_port = static_cast<gsr::u16>(parsed);
                } else {
                    gsr::core::log_warn("Desktop", "Ignoring out-of-range --port value (must be 1..65535)");
                }
            } catch (...) {
                gsr::core::log_warn("Desktop", "Ignoring invalid --port value");
            }
            startup_cmds.push_back("port " + std::to_string(listen_port));
        } else if (arg.starts_with("--connect=")) {
            const std::string_view val = arg.substr(10);
            if (is_safe_cli_connect(val)) {
                startup_cmds.push_back("connect " + std::string(val));
            } else {
                gsr::core::log_warn("Desktop", "Ignoring unsafe --connect value");
            }
        } else if (arg.starts_with("--name=")) {
            const std::string clean_name = sanitize_cli_name(arg.substr(7));
            if (!clean_name.empty()) {
                startup_cmds.push_back("name \"" + clean_name + "\"");
            }
        } else if (arg.starts_with("--map=")) {
            config.initial_map_path = std::string(arg.substr(6));
        } else if (arg.starts_with("--server-dll=")) {
            config.server_library_path = std::string(arg.substr(13));
        } else if (arg.starts_with("--client-dll=")) {
            config.client_library_path = std::string(arg.substr(13));
        } else if (arg.starts_with("--cmd=")) {
            startup_cmds.emplace_back(arg.substr(6));
        } else if (arg.starts_with("--exec=")) {
            const std::string_view val = arg.substr(7);
            if (is_safe_cli_exec(val)) {
                startup_cmds.push_back("exec \"" + std::string(val) + "\"");
            } else {
                gsr::core::log_warn("Desktop", "Ignoring unsafe --exec value");
            }
        } else if (arg.starts_with("--game=")) {
            config.game_dir = std::string(arg.substr(7));
            explicit_game_arg = !config.game_dir.empty();
        } else if (arg.starts_with("--base=")) {
            config.base_path = std::string(arg.substr(7));
        } else if (arg == "--no-validation") {
            config.enable_gpu_validation = false;
        } else if (!arg.starts_with("-") && config.initial_map_path.empty()) {
            config.initial_map_path = std::string(arg);
        } else {
            gsr::core::log_warn("Desktop", "Ignoring unknown argument: " + std::string(arg));
        }
    }

    if (!headless && !cli_backend_override) {
        const auto saved_be = read_saved_backend_from_cfg();
        if (saved_be != gsr::rhi::BackendType::Null) {
            config.graphics_backend = saved_be;
        }
    }

    if (!headless) {
#if defined(_WIN32)
        return run_win32_windowed(std::move(config), startup_cmds, explicit_game_arg);
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
        return run_x11_windowed(std::move(config), startup_cmds, explicit_game_arg);
#endif
    }
    (void)explicit_game_arg;

    if (dedicated && config.initial_map_path.empty()) {
        config.load_default_testchamber = true;
    }

    gsr::runtime::Engine engine;
    auto init_res = engine.initialize(config);
    if (!init_res) {
        gsr::core::log_error("Desktop", "Failed to initialize engine: " + init_res.error().message);
        return 1;
    }
    for (const auto& cmd : startup_cmds) engine.execute_command(cmd);
    if (dedicated) {
        if (!engine.has_loaded_world()) {
            auto tc_res = engine.load_bundled_testchamber();
            if (!tc_res) {
                gsr::core::log_error("Dedicated", "Failed to load bundled testchamber: " + tc_res.error().message);
                engine.shutdown();
                return 1;
            }
        }
        gsr::net::ServerConfig scfg{};
        scfg.port = listen_port;
        scfg.dedicated = true;
        scfg.hostname = engine.console().get_string("hostname", "GoldSrc Reborn Dedicated");
        scfg.map_name = engine.loaded_world_info().map_name;
        scfg.spawn_eye_yup = engine.loaded_world_info().spawn_position;
        scfg.spawn_yaw = engine.loaded_world_info().spawn_yaw_radians;
        {
            std::string gm = engine.console().get_string("mp_gamemode", "dm");
            for (char& ch : gm) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            if (gm == "tdm" || gm == "team" || gm == "teamdeathmatch" || gm == "1") {
                scfg.game_mode = gsr::net::GameMode::TeamDeathmatch;
            } else if (gm == "coop" || gm == "co-op" || gm == "2") {
                scfg.game_mode = gsr::net::GameMode::Coop;
            } else {
                scfg.game_mode = gsr::net::GameMode::Deathmatch;
            }
        }
        scfg.frag_limit = static_cast<gsr::i16>(
            std::clamp<int>(static_cast<int>(std::lround(engine.console().get_float("mp_fraglimit", 20.0f))), 0, 1000)
        );
        scfg.time_limit_seconds = std::max(0.0f, engine.console().get_float("mp_timelimit", 10.0f)) * 60.0f;
        scfg.friendly_fire = engine.console().get_bool("mp_friendlyfire", false);
        scfg.max_players = static_cast<gsr::u32>(
            std::clamp<int>(static_cast<int>(std::lround(engine.console().get_float("maxplayers", 8.0f))), 1, static_cast<int>(gsr::net::kMaxPlayers))
        );
        scfg.password = engine.console().get_string("sv_password", "");
        scfg.rcon_password = engine.console().get_string("rcon_password", "");
        scfg.voice_enabled = engine.console().get_bool("sv_voiceenable", true);
        scfg.alltalk = engine.console().get_bool("sv_alltalk", true);
        auto sres = engine.net_server().start(scfg);
        if (!sres) {
            gsr::core::log_error("Dedicated", sres.error().message);
            engine.shutdown();
            return 1;
        }
        g_dedicated_stop.store(false, std::memory_order_relaxed);
        std::signal(SIGINT, handle_dedicated_signal);
        std::signal(SIGTERM, handle_dedicated_signal);
        gsr::core::log_info("Dedicated", "Running headless dedicated server on UDP " +
                                             std::to_string(engine.net_server().bound_port()) + " (Ctrl+C to stop)...");
        const auto t0 = std::chrono::steady_clock::now();
        auto prev_t = t0;
        while (engine.net_server().is_running() && !g_dedicated_stop.load(std::memory_order_relaxed)) {
            const auto now = std::chrono::steady_clock::now();
            const double now_s = std::chrono::duration<double>(now - t0).count();
            const float dt = std::clamp(std::chrono::duration<float>(now - prev_t).count(), 0.001f, 0.05f);
            prev_t = now;

            engine.world_sim().step(
                engine.loaded_world_info().spawn_position,
                engine.loaded_world_info().spawn_position,
                {0.0f, 0.0f, -1.0f},
                false,
                dt
            );
            const auto rep = engine.world_sim().export_replicated_states();
            std::vector<gsr::net::WorldEntityNetState> net_ents;
            net_ents.reserve(rep.size());
            for (const auto& r : rep) {
                gsr::net::WorldEntityNetState we{};
                we.entity_index = r.entity_index;
                we.state = r.state;
                we.flags = r.broken ? 1u : 0u;
                we.progress_q8 = static_cast<gsr::u8>(std::clamp(std::round(r.progress * 255.0f), 0.0f, 255.0f));
                net_ents.push_back(we);
            }
            engine.net_server().set_world_entity_states(std::move(net_ents));
            engine.net_server().tick(engine.collision(), now_s, dt);
            if (auto next_map = engine.net_server().take_pending_map_change()) {
                if (is_safe_map_ident(*next_map)) {
                    gsr::core::log_info("Dedicated", "Changing map to: " + *next_map);
                    engine.execute_command("map " + *next_map);
                    const auto& wi = engine.loaded_world_info();
                    engine.net_server().set_map_info(wi.map_name, wi.spawn_position, wi.spawn_yaw_radians);
                    engine.net_server().restart_match();
                } else {
                    gsr::core::log_warn("Dedicated", "Rejected unsafe pending map change: " + *next_map);
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        engine.net_server().stop();
        engine.shutdown();
        return 0;
    }

    engine.tick_once();
    engine.shutdown();
    return 0;
}

#if !defined(GSR_FFI_LIBRARY)
int main(int argc, char** argv) {
    return gsr_desktop_entry(argc, argv);
}
#endif
