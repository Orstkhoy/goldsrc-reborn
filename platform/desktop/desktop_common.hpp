#pragma once

#include "gsr/core/log.hpp"
#include "gsr/runtime/engine.hpp"

#ifndef GSR_VERSION_LABEL
#define GSR_VERSION_LABEL "v0.11.5.1"
#endif
#define GSR_WIDEN_IMPL(x) L##x
#define GSR_WIDEN(x) GSR_WIDEN_IMPL(x)

#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::desktop {

struct CameraInputState {
    gsr::f32 yaw = 0.0f;
    gsr::f32 pitch = 0.0f;
};

struct DesktopResolution {
    int width;
    int height;
};

inline constexpr std::array<DesktopResolution, 8> kDesktopResolutions = {{
    {800, 600},
    {1024, 768},
    {1280, 720},
    {1366, 768},
    {1600, 900},
    {1920, 1080},
    {2560, 1440},
    {3840, 2160},
}};

void pace_frame_if_capped(const std::chrono::steady_clock::time_point& frame_start, float fps_max);
std::vector<gsr::rhi::BackendType> available_desktop_backends();
gsr::rhi::BackendType read_saved_backend_from_cfg(const std::filesystem::path& cfg_path = "gsr_engine.cfg");
void ensure_desktop_graphics_cvars(gsr::runtime::Engine& engine);
void save_per_game_settings(const gsr::runtime::Engine& engine);
void exec_cfg_file(gsr::runtime::Engine& engine, const std::filesystem::path& path);
void load_per_game_settings(gsr::runtime::Engine& engine);
bool save_desktop_settings(const gsr::runtime::Engine& engine);
void load_desktop_settings(gsr::runtime::Engine& engine);

bool is_allowed_http_url(std::string_view url) noexcept;
bool is_safe_cli_connect(std::string_view s) noexcept;
std::string sanitize_cli_name(std::string_view s);
bool is_safe_cli_exec(std::string_view s) noexcept;
bool is_safe_map_ident(std::string_view name) noexcept;

void open_url_in_browser(const std::string& url);
void copy_text_to_clipboard(const std::string& text);

struct DesktopMenuController {
    enum class Page { Main, ChangeGame, Maps, SaveLoad, Settings, Graphics, HostServer, JoinServer };

    bool open = true;
    int selected = 0;
    Page page = Page::Main;
    Page graphics_return_page = Page::Settings;
    int map_page = 0;
    std::string status_notice;
    std::vector<gsr::runtime::InstalledModInfo> installed_games; // Refreshed whenever ChangeGame opens

    void load_saved_valve_folder(gsr::runtime::Engine& engine);
    static void save_valve_folder(const std::filesystem::path& path);
    static std::string fmt_num(gsr::f32 v);
    bool handle_escape(gsr::runtime::Engine& engine);
    void sync_to_engine(gsr::runtime::Engine& engine);
    bool apply_graphics_option(gsr::runtime::Engine& engine, const std::string& choice, int dir);
    void adjust_selected(gsr::runtime::Engine& engine, int dir);
    bool activate_selected(
        gsr::runtime::Engine& engine,
        CameraInputState& cam,
        const std::function<std::filesystem::path()>& pick_folder_cb
    );
    void open_change_game_page(gsr::runtime::Engine& engine);
    bool switch_game_folder(gsr::runtime::Engine& engine, const std::filesystem::path& folder);
    // Call after every frame. Without a map, the menu stays open and says how joining a server goes, so the screen is
    // never empty. Returns true when a server was joined and the game should take the mouse.
    bool follow_connection(gsr::runtime::Engine& engine);
    // Call when a window of the menu (Create Server, the server list) started a game: closes the menu, also on the screen.
    void enter_game(gsr::runtime::Engine& engine, CameraInputState& cam);

private:
    bool joining_ = false;
};

#if defined(_WIN32) || (defined(GSR_HAS_X11) && GSR_HAS_X11)
std::string build_desktop_window_title(gsr::runtime::Engine& engine, int fps, bool shift_held);
bool is_gameplay_overlay_open(const gsr::runtime::Engine& engine) noexcept;
int team_menu_option_for_index(int idx) noexcept;
#endif

class PlayRecorder;
class ReplayPlayback;

#if defined(_WIN32)
int run_win32_windowed(
    gsr::runtime::EngineConfig config,
    const std::vector<std::string>& startup_cmds,
    ReplayPlayback* replay = nullptr,
    PlayRecorder* recorder = nullptr
);
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
int run_x11_windowed(
    gsr::runtime::EngineConfig config,
    const std::vector<std::string>& startup_cmds,
    ReplayPlayback* replay = nullptr,
    PlayRecorder* recorder = nullptr
);
#endif

} // namespace gsr::desktop
