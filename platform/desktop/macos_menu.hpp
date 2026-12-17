#pragma once

#include "desktop_common.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace gsr::macos_desktop {

struct CameraInputState {
    gsr::f32 yaw = 0.0f;
    gsr::f32 pitch = 0.0f;
};

std::vector<gsr::rhi::BackendType> available_macos_backends();
gsr::rhi::BackendType read_saved_backend_from_cfg(const std::filesystem::path& cfg_path = "gsr_settings.cfg");
void ensure_desktop_graphics_cvars(gsr::runtime::Engine& engine, gsr::u32 init_w, gsr::u32 init_h, bool init_fs);
bool save_desktop_settings(const gsr::runtime::Engine& engine);
void load_desktop_settings(gsr::runtime::Engine& engine, gsr::u32 init_w, gsr::u32 init_h, bool init_fs);
bool is_gameplay_overlay_open(const gsr::runtime::Engine& engine) noexcept;
int team_menu_option_for_index(int idx) noexcept;
std::string backend_label(const gsr::runtime::Engine& engine);
std::string build_macos_window_title(gsr::runtime::Engine& engine, int fps, bool shift_held);

struct MacMenuController {
    enum class Page { Main, Maps, SaveLoad, Settings, Graphics, HostServer, JoinServer };

    bool open = true;
    int selected = 0;
    Page page = Page::Main;
    int map_page = 0;
    std::string status_notice;

    void load_saved_valve_folder(gsr::runtime::Engine& engine);
    static void save_valve_folder(const std::filesystem::path& path);
    static std::string fmt_num(gsr::f32 v);
    bool handle_escape(gsr::runtime::Engine& engine);
    void sync_to_engine(gsr::runtime::Engine& engine);
    bool activate_selected(
        gsr::runtime::Engine& engine,
        CameraInputState& cam,
        const std::function<std::filesystem::path()>& pick_folder_cb
    );
};

} // namespace gsr::macos_desktop
