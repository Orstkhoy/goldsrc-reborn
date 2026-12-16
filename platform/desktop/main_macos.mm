#include "gsr/core/log.hpp"
#include "gsr/runtime/engine.hpp"

#ifndef GSR_VERSION_LABEL
#define GSR_VERSION_LABEL "v0.10.2.3"
#endif

#if __has_feature(modules)
@import Cocoa;
@import QuartzCore;
@import CoreGraphics;
#else
#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>
#import <CoreGraphics/CoreGraphics.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if __has_feature(objc_arc)
#define GSR_BRIDGE_VOID(obj) ((__bridge void*)(obj))
#else
#define GSR_BRIDGE_VOID(obj) ((void*)(obj))
#endif

// ------------------------------------------------------------------------------
// macOS Hardware Virtual Keycodes (ANSI)
// ------------------------------------------------------------------------------
namespace {

constexpr unsigned short kMacKeyA         = 0;
constexpr unsigned short kMacKeyS         = 1;
constexpr unsigned short kMacKeyD         = 2;
constexpr unsigned short kMacKeyF         = 3;
constexpr unsigned short kMacKeyG         = 5;
constexpr unsigned short kMacKeyC         = 8;
constexpr unsigned short kMacKeyV         = 9;
constexpr unsigned short kMacKeyB         = 11;
constexpr unsigned short kMacKeyQ         = 12;
constexpr unsigned short kMacKeyW         = 13;
constexpr unsigned short kMacKeyE         = 14;
constexpr unsigned short kMacKeyR         = 15;
constexpr unsigned short kMacKeyY         = 16;
constexpr unsigned short kMacKey1         = 18;
constexpr unsigned short kMacKey2         = 19;
constexpr unsigned short kMacKey3         = 20;
constexpr unsigned short kMacKey4         = 21;
constexpr unsigned short kMacKey6         = 22;
constexpr unsigned short kMacKey5         = 23;
constexpr unsigned short kMacKey9         = 25;
constexpr unsigned short kMacKey7         = 26;
constexpr unsigned short kMacKey8         = 28;
constexpr unsigned short kMacKey0         = 29;
constexpr unsigned short kMacKeyRBracket  = 30;
constexpr unsigned short kMacKeyU         = 32;
constexpr unsigned short kMacKeyLBracket  = 33;
constexpr unsigned short kMacKeyP         = 35;
constexpr unsigned short kMacKeyReturn    = 36;
constexpr unsigned short kMacKeyK         = 40;
constexpr unsigned short kMacKeyM         = 46;
constexpr unsigned short kMacKeyTab       = 48;
constexpr unsigned short kMacKeySpace     = 49;
constexpr unsigned short kMacKeyGrave     = 50;
constexpr unsigned short kMacKeyBackspace = 51;
constexpr unsigned short kMacKeyEscape    = 53;
constexpr unsigned short kMacKeyKpEnter   = 76;
constexpr unsigned short kMacKeyF6        = 97;
constexpr unsigned short kMacKeyF7        = 98;
constexpr unsigned short kMacKeyF8        = 100;
constexpr unsigned short kMacKeyF9        = 101;
constexpr unsigned short kMacKeyF11       = 103;
constexpr unsigned short kMacKeyF4        = 118;
constexpr unsigned short kMacKeyLeft      = 123;
constexpr unsigned short kMacKeyRight     = 124;
constexpr unsigned short kMacKeyDown      = 125;
constexpr unsigned short kMacKeyUp        = 126;

std::atomic<bool> g_dedicated_stop{false};

void handle_dedicated_signal(int) {
    g_dedicated_stop.store(true, std::memory_order_relaxed);
}

void print_usage() {
    std::cout
        << "GoldSrc Reborn " GSR_VERSION_LABEL " - Native macOS Cocoa & Metal GoldSrc Engine\n"
        << "Usage: goldsrc_reborn [map.bsp] [options]\n"
        << "  --map=<path/to/map.bsp>           Launch directly into a GoldSrc BSP v30 map\n"
        << "  --base=<path>                     Base Half-Life installation path (contains valve/)\n"
        << "  --game=<mod_dir>                  Game/mod directory (default: valve)\n"
        << "  --rhi=<auto|metal|vulkan|null>    Select RHI backend (default: auto -> Metal)\n"
        << "  --backend=<auto|metal|vulkan|null> Alias for --rhi\n"
        << "  --fullscreen                      Start in macOS fullscreen mode\n"
        << "  --width=<pixels>                  Initial window width (default: 1280)\n"
        << "  --height=<pixels>                 Initial window height (default: 720)\n"
        << "  --host                            Host a LAN listen server on startup (UDP 27015)\n"
        << "  --dedicated                       Run a headless 60 Hz dedicated UDP server\n"
        << "  --port=<port>                     UDP port for --host / --dedicated (default: 27015)\n"
        << "  --connect=<ip[:port]>             Connect to a multiplayer server on startup\n"
        << "  --name=<player>                   Set multiplayer player name\n"
        << "  --cmd=\"<console commands>\"        Execute GoldSrc console commands on startup\n"
        << "  --exec=<file.cfg>                 Execute a GoldSrc .cfg file on startup\n"
        << "  --headless                        Run single-frame headless smoke test (no window)\n"
        << "  --no-validation                   Disable GPU validation\n"
        << "  --help                            Show this message\n";
}

void pace_frame_if_capped(const std::chrono::steady_clock::time_point& frame_start, float fps_max) {
    if (fps_max < 10.0f) return;
    const auto target = std::chrono::duration<double>(1.0 / static_cast<double>(fps_max));
    const auto elapsed = std::chrono::steady_clock::now() - frame_start;
    if (elapsed < target) {
        const auto rem = target - elapsed;
        if (rem > std::chrono::milliseconds(2)) {
            std::this_thread::sleep_for(rem - std::chrono::milliseconds(1));
        }
        while (std::chrono::steady_clock::now() - frame_start < target) {
            std::this_thread::yield();
        }
    }
}

struct CameraInputState {
    gsr::f32 yaw = 0.0f;
    gsr::f32 pitch = 0.0f;
};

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

gsr::rhi::BackendType read_saved_backend_from_cfg(const std::filesystem::path& cfg_path = "gsr_settings.cfg") {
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
           engine.is_chat_input_open() || engine.is_ai_debug_studio_open();
}

int team_menu_option_for_index(int idx) noexcept {
    static constexpr int kOptions[4] = {1, 2, 5, 6};
    return kOptions[((idx % 4) + 4) % 4];
}

int digit_for_keycode(unsigned short keycode) noexcept {
    switch (keycode) {
        case kMacKey0: return 0;
        case kMacKey1: return 1;
        case kMacKey2: return 2;
        case kMacKey3: return 3;
        case kMacKey4: return 4;
        case kMacKey5: return 5;
        case kMacKey6: return 6;
        case kMacKey7: return 7;
        case kMacKey8: return 8;
        case kMacKey9: return 9;
        default: return -1;
    }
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

struct MacMenuController {
    enum class Page { Main, Maps, SaveLoad, Settings, Graphics, HostServer, JoinServer };

    bool open = true;
    int selected = 0;
    Page page = Page::Main;
    int map_page = 0;
    std::string status_notice;

    void load_saved_valve_folder(gsr::runtime::Engine& engine) {
        if (!engine.game_folder_path().empty()) return;
        std::ifstream f("gsr_valve_path.txt");
        std::string saved;
        if (std::getline(f, saved) && !saved.empty()) {
            (void)engine.set_game_folder(saved);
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

    bool handle_escape(gsr::runtime::Engine& engine) {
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

    void sync_to_engine(gsr::runtime::Engine& engine) {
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
            } else if (cmd == "OpenOptionsDialog" || choice == "OPTIONS & TOOLS..." || choice == "Options") {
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
};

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

struct MacHostBridge {
    gsr::runtime::Engine* engine = nullptr;
    CAMetalLayer* metal_layer = nil;
    bool running = true;
    bool focused = true;
    bool minimized = false;
    bool is_fullscreen = false;
    bool needs_clear_keys = false;
    gsr::u32 logical_w = 1280u;
    gsr::u32 logical_h = 720u;
    gsr::u32 pixel_w = 1280u;
    gsr::u32 pixel_h = 720u;
};

} // namespace

// ------------------------------------------------------------------------------
// Native Cocoa View & Window Delegate
// ------------------------------------------------------------------------------
@interface GSRMetalView : NSView
@end

@implementation GSRMetalView
- (instancetype)initWithFrame:(NSRect)frameRect {
    self = [super initWithFrame:frameRect];
    if (self != nil) {
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawDuringViewResize;
    }
    return self;
}

- (CALayer*)makeBackingLayer {
    return [CAMetalLayer layer];
}

- (BOOL)wantsUpdateLayer {
    return YES;
}

- (BOOL)acceptsFirstResponder {
    return YES;
}
@end

@interface GSRWindowDelegate : NSObject <NSWindowDelegate, NSApplicationDelegate>
@property (nonatomic, assign) MacHostBridge* bridge;
@end

@implementation GSRWindowDelegate

- (void)syncDrawableSizeForWindow:(NSWindow*)window {
    if (self.bridge == nullptr || window == nil || window.contentView == nil) return;
    const NSRect bounds = window.contentView.bounds;
    CGFloat scale = window.backingScaleFactor;
    if (scale <= 0.0) scale = 1.0;

    const gsr::u32 lw = static_cast<gsr::u32>(std::max(1.0, std::round(bounds.size.width)));
    const gsr::u32 lh = static_cast<gsr::u32>(std::max(1.0, std::round(bounds.size.height)));
    const gsr::u32 pw = static_cast<gsr::u32>(std::max(1.0, std::round(bounds.size.width * scale)));
    const gsr::u32 ph = static_cast<gsr::u32>(std::max(1.0, std::round(bounds.size.height * scale)));

    self.bridge->logical_w = lw;
    self.bridge->logical_h = lh;
    if (self.bridge->metal_layer != nil) {
        self.bridge->metal_layer.contentsScale = scale;
        self.bridge->metal_layer.drawableSize = CGSizeMake(static_cast<CGFloat>(pw), static_cast<CGFloat>(ph));
    }
    if (pw != self.bridge->pixel_w || ph != self.bridge->pixel_h) {
        self.bridge->pixel_w = pw;
        self.bridge->pixel_h = ph;
        if (self.bridge->engine != nullptr) {
            self.bridge->engine->resize(pw, ph);
        }
    }
    if (!self.bridge->is_fullscreen && self.bridge->engine != nullptr) {
        self.bridge->engine->console().set_cvar("r_width", std::to_string(lw));
        self.bridge->engine->console().set_cvar("r_height", std::to_string(lh));
    }
}

- (BOOL)windowShouldClose:(NSWindow*)sender {
    (void)sender;
    if (self.bridge != nullptr) {
        self.bridge->running = false;
    }
    return YES;
}

- (void)windowDidResize:(NSNotification*)notification {
    NSWindow* win = static_cast<NSWindow*>(notification.object);
    [self syncDrawableSizeForWindow:win];
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification {
    NSWindow* win = static_cast<NSWindow*>(notification.object);
    [self syncDrawableSizeForWindow:win];
}

- (void)windowDidBecomeKey:(NSNotification*)notification {
    (void)notification;
    if (self.bridge != nullptr) {
        self.bridge->focused = true;
    }
}

- (void)windowDidResignKey:(NSNotification*)notification {
    (void)notification;
    if (self.bridge != nullptr) {
        self.bridge->focused = false;
        self.bridge->needs_clear_keys = true;
    }
}

- (void)windowDidMiniaturize:(NSNotification*)notification {
    (void)notification;
    if (self.bridge != nullptr) {
        self.bridge->minimized = true;
        self.bridge->focused = false;
        self.bridge->needs_clear_keys = true;
    }
}

- (void)windowDidDeminiaturize:(NSNotification*)notification {
    (void)notification;
    if (self.bridge != nullptr) {
        self.bridge->minimized = false;
    }
}

- (void)windowDidEnterFullScreen:(NSNotification*)notification {
    NSWindow* win = static_cast<NSWindow*>(notification.object);
    if (self.bridge != nullptr) {
        self.bridge->is_fullscreen = true;
        if (self.bridge->engine != nullptr) {
            self.bridge->engine->console().set_cvar("r_fullscreen", "1");
        }
    }
    [self syncDrawableSizeForWindow:win];
}

- (void)windowDidExitFullScreen:(NSNotification*)notification {
    NSWindow* win = static_cast<NSWindow*>(notification.object);
    if (self.bridge != nullptr) {
        self.bridge->is_fullscreen = false;
        if (self.bridge->engine != nullptr) {
            self.bridge->engine->console().set_cvar("r_fullscreen", "0");
        }
    }
    [self syncDrawableSizeForWindow:win];
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
    (void)sender;
    if (self.bridge != nullptr) {
        self.bridge->running = false;
    }
    return NSTerminateCancel;
}
@end

namespace {

int run_macos_windowed(
    gsr::runtime::EngineConfig config,
    const std::vector<std::string>& startup_cmds,
    gsr::u32 init_width,
    gsr::u32 init_height,
    bool init_fullscreen,
    bool cli_width_override,
    bool cli_height_override,
    bool cli_fullscreen_override
) {
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];

        // Minimal macOS application menu so Cmd+Q works cleanly
        NSMenu* menubar = [[NSMenu alloc] init];
        NSMenuItem* app_menu_item = [[NSMenuItem alloc] init];
        [menubar addItem:app_menu_item];
        [app setMainMenu:menubar];
        NSMenu* app_menu = [[NSMenu alloc] init];
        NSMenuItem* quit_item = [[NSMenuItem alloc] initWithTitle:@"Quit GoldSrc Reborn"
                                                           action:@selector(terminate:)
                                                    keyEquivalent:@"q"];
        [app_menu addItem:quit_item];
        [app_menu_item setSubmenu:app_menu];
#if !__has_feature(objc_arc)
        [quit_item release];
        [app_menu release];
        [app_menu_item release];
        [menubar release];
#endif

        const NSRect frame = NSMakeRect(0.0, 0.0, static_cast<CGFloat>(init_width), static_cast<CGFloat>(init_height));
        const NSWindowStyleMask style =
            NSWindowStyleMaskTitled |
            NSWindowStyleMaskClosable |
            NSWindowStyleMaskMiniaturizable |
            NSWindowStyleMaskResizable;

        NSWindow* window = [[NSWindow alloc] initWithContentRect:frame
                                                       styleMask:style
                                                         backing:NSBackingStoreBuffered
                                                           defer:NO];
        if (window == nil) {
            gsr::core::log_error("macOS", "Failed to create Cocoa NSWindow.");
            return 1;
        }
        [window setReleasedWhenClosed:NO];
        [window setTitle:@"GoldSrc Reborn " GSR_VERSION_LABEL " [Metal]"];
        [window setCollectionBehavior:NSWindowCollectionBehaviorFullScreenPrimary];
        [window setAcceptsMouseMovedEvents:YES];
        [window center];

        GSRMetalView* view = [[GSRMetalView alloc] initWithFrame:frame];
        [window setContentView:view];
        [window makeFirstResponder:view];

        CAMetalLayer* metal_layer = static_cast<CAMetalLayer*>(view.layer);
        CGFloat scale = window.backingScaleFactor;
        if (scale <= 0.0) scale = 1.0;
        metal_layer.contentsScale = scale;
        const gsr::u32 init_pw = static_cast<gsr::u32>(std::max(1.0, std::round(static_cast<double>(init_width) * scale)));
        const gsr::u32 init_ph = static_cast<gsr::u32>(std::max(1.0, std::round(static_cast<double>(init_height) * scale)));
        metal_layer.drawableSize = CGSizeMake(static_cast<CGFloat>(init_pw), static_cast<CGFloat>(init_ph));

        MacHostBridge bridge{};
        bridge.metal_layer = metal_layer;
        bridge.logical_w = init_width;
        bridge.logical_h = init_height;
        bridge.pixel_w = init_pw;
        bridge.pixel_h = init_ph;

        GSRWindowDelegate* delegate = [[GSRWindowDelegate alloc] init];
        delegate.bridge = &bridge;
        [window setDelegate:delegate];
        [app setDelegate:delegate];

        [window makeKeyAndOrderFront:nil];
        [app finishLaunching];
        [app activateIgnoringOtherApps:YES];

        config.surface.window_handle = GSR_BRIDGE_VOID(metal_layer);
        config.surface.width = init_pw;
        config.surface.height = init_ph;

        gsr::runtime::Engine engine;
        auto init_res = engine.initialize(config);
        if (!init_res) {
            gsr::core::log_error("macOS", "Failed to initialize engine: " + init_res.error().message);
#if !__has_feature(objc_arc)
            [delegate release];
            [view release];
            [window release];
#endif
            return 1;
        }
        bridge.engine = &engine;

        load_desktop_settings(engine, init_width, init_height, init_fullscreen);
        if (cli_fullscreen_override) {
            engine.console().set_cvar("r_fullscreen", init_fullscreen ? "1" : "0");
        }
        if (cli_width_override) {
            engine.console().set_cvar("r_width", std::to_string(init_width));
        }
        if (cli_height_override) {
            engine.console().set_cvar("r_height", std::to_string(init_height));
        }

        for (const auto& scmd : startup_cmds) {
            engine.execute_command(scmd);
        }

        CameraInputState cam{};
        if (engine.has_loaded_world()) {
            cam.yaw = engine.loaded_world_info().spawn_yaw_radians;
        }

        MacMenuController menu{};
        menu.load_saved_valve_folder(engine);
        menu.open = !engine.has_loaded_world();
        menu.sync_to_engine(engine);

        bool k_w = false, k_s = false, k_a = false, k_d = false;
        bool k_sp = false, k_c_crouch = false, k_ctrl_mod = false, k_sh = false;
        bool k_use = false, k_fire = false, k_alt_fire = false, k_reload = false;
        int team_menu_selected = 0;
        int last_team_choice = 2;
        bool cursor_captured = false;

        auto clear_held_inputs = [&]() {
            k_w = k_s = k_a = k_d = false;
            k_sp = k_c_crouch = k_ctrl_mod = k_sh = false;
            k_use = k_fire = k_alt_fire = k_reload = false;
            engine.set_scoreboard_visible(false);
            engine.set_voice_push_to_talk(false);
        };

        auto set_cursor_capture = [&](bool capture) {
            if (capture == cursor_captured) return;
            cursor_captured = capture;
            if (cursor_captured) {
                CGAssociateMouseAndMouseCursorPosition(false);
                [NSCursor hide];
            } else {
                CGAssociateMouseAndMouseCursorPosition(true);
                [NSCursor unhide];
            }
        };

        auto pick_folder_cb = [&]() -> std::filesystem::path {
            set_cursor_capture(false);
            NSOpenPanel* panel = [NSOpenPanel openPanel];
            [panel setCanChooseFiles:NO];
            [panel setCanChooseDirectories:YES];
            [panel setAllowsMultipleSelection:NO];
            [panel setMessage:@"Select your Half-Life or valve/ folder"];
            if ([panel runModal] == NSModalResponseOK && panel.URL != nil && panel.URL.path != nil) {
                return std::filesystem::path([panel.URL.path UTF8String]);
            }
            return {};
        };

        const auto start_time = std::chrono::steady_clock::now();
        auto last_time = start_time;
        auto last_hud_time = start_time;
        int hud_frames = 0;

        while (bridge.running) {
            @autoreleasepool {
                NSEvent* event = nil;
                while ((event = [app nextEventMatchingMask:NSEventMaskAny
                                                 untilDate:[NSDate distantPast]
                                                    inMode:NSDefaultRunLoopMode
                                                   dequeue:YES]) != nil) {
                    const NSEventType type = event.type;
                    if (type == NSEventTypeKeyDown) {
                        const unsigned short kc = event.keyCode;
                        const bool is_repeat = (event.isARepeat == YES);
                        const NSEventModifierFlags mods = event.modifierFlags;
                        const bool alt_held = (mods & NSEventModifierFlagOption) != 0;
                        const bool cmd_held = (mods & NSEventModifierFlagCommand) != 0;

                        if (cmd_held && kc == kMacKeyQ) {
                            bridge.running = false;
                            break;
                        }

                        const bool is_fs_toggle =
                            (kc == kMacKeyF11) || (alt_held && (kc == kMacKeyReturn || kc == kMacKeyKpEnter));
                        const bool is_console_toggle = (kc == kMacKeyGrave);

                        if (is_fs_toggle) {
                            if (!is_repeat) {
                                const bool fs = !engine.console().get_bool("r_fullscreen", false);
                                engine.console().set_cvar("r_fullscreen", fs ? "1" : "0");
                                (void)save_desktop_settings(engine);
                                if (menu.open) menu.sync_to_engine(engine);
                            }
                        } else if (is_console_toggle) {
                            if (!is_repeat) {
                                engine.toggle_console_overlay();
                                if (engine.is_console_overlay_open()) clear_held_inputs();
                            }
                        } else if (engine.is_console_overlay_open()) {
                            if (kc == kMacKeyEscape && !is_repeat) {
                                engine.toggle_console_overlay();
                            } else if ((kc == kMacKeyReturn || kc == kMacKeyKpEnter) && !is_repeat) {
                                engine.console_submit_input();
                            } else if (kc == kMacKeyBackspace) {
                                engine.console_backspace();
                            } else if (event.characters != nil) {
                                const char* utf8 = [event.characters UTF8String];
                                if (utf8 != nullptr) {
                                    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8); *p != 0; ++p) {
                                        if (*p >= 32u && *p <= 126u && *p != '`' && *p != '~') {
                                            engine.console_append_char(static_cast<char>(*p));
                                        }
                                    }
                                }
                            }
                        } else if (engine.is_buy_menu_open()) {
                            const int dig = digit_for_keycode(kc);
                            if ((kc == kMacKeyEscape || kc == kMacKeyB) && !is_repeat) {
                                engine.buy_menu_close();
                            } else if (kc == kMacKeyUp) {
                                engine.buy_menu_move(-1);
                            } else if (kc == kMacKeyDown) {
                                engine.buy_menu_move(1);
                            } else if ((kc == kMacKeyReturn || kc == kMacKeyKpEnter) && !is_repeat) {
                                (void)engine.buy_menu_confirm();
                            } else if (dig >= 0 && dig <= 8 && !is_repeat) {
                                (void)engine.buy_menu_select_number(dig);
                            }
                        } else if (engine.is_team_menu_open()) {
                            auto apply_team_opt = [&](int opt) {
                                engine.team_menu_select(opt);
                                if (opt == 1 || opt == 2) last_team_choice = opt;
                                else if (opt == 5) last_team_choice = (last_team_choice == 1) ? 2 : 1;
                            };
                            if ((kc == kMacKeyEscape || kc == kMacKeyM) && !is_repeat) {
                                engine.team_menu_close();
                            } else if (kc == kMacKeyUp) {
                                engine.team_menu_move(-1);
                                team_menu_selected = (team_menu_selected + 3) % 4;
                            } else if (kc == kMacKeyDown) {
                                engine.team_menu_move(1);
                                team_menu_selected = (team_menu_selected + 1) % 4;
                            } else if (kc == kMacKey1 && !is_repeat) {
                                apply_team_opt(1);
                            } else if (kc == kMacKey2 && !is_repeat) {
                                apply_team_opt(2);
                            } else if (kc == kMacKey5 && !is_repeat) {
                                apply_team_opt(5);
                            } else if (kc == kMacKey6 && !is_repeat) {
                                apply_team_opt(6);
                            } else if ((kc == kMacKeyReturn || kc == kMacKeyKpEnter) && !is_repeat) {
                                apply_team_opt(team_menu_option_for_index(team_menu_selected));
                            }
                        } else if (engine.is_chat_input_open()) {
                            if (kc == kMacKeyEscape && !is_repeat) {
                                engine.chat_input_cancel();
                            } else if ((kc == kMacKeyReturn || kc == kMacKeyKpEnter) && !is_repeat) {
                                engine.chat_input_submit();
                            } else if (kc == kMacKeyBackspace) {
                                engine.chat_input_backspace();
                            } else if (event.characters != nil) {
                                const char* utf8 = [event.characters UTF8String];
                                if (utf8 != nullptr) {
                                    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8); *p != 0; ++p) {
                                        if (*p >= 32u && *p <= 126u) {
                                            engine.chat_input_append_char(static_cast<char>(*p));
                                        }
                                    }
                                }
                            }
                        } else if (menu.open) {
                            if (kc == kMacKeyEscape && !is_repeat) {
                                (void)menu.handle_escape(engine);
                            } else if (kc == kMacKeyUp) {
                                --menu.selected;
                                menu.sync_to_engine(engine);
                            } else if (kc == kMacKeyDown) {
                                ++menu.selected;
                                menu.sync_to_engine(engine);
                            } else if (kc == kMacKeyLeft) {
                                if (menu.page == MacMenuController::Page::Maps && menu.map_page > 0) {
                                    --menu.map_page;
                                    menu.selected = 0;
                                    menu.sync_to_engine(engine);
                                }
                            } else if (kc == kMacKeyRight) {
                                if (menu.page == MacMenuController::Page::Maps) {
                                    ++menu.map_page;
                                    menu.selected = 0;
                                    menu.sync_to_engine(engine);
                                } else if (menu.page == MacMenuController::Page::Settings ||
                                           menu.page == MacMenuController::Page::Graphics ||
                                           menu.page == MacMenuController::Page::HostServer) {
                                    const auto& items = engine.main_menu_state().items;
                                    if (menu.selected >= 0 && static_cast<std::size_t>(menu.selected) < items.size()) {
                                        const std::string& cur_item = items[static_cast<std::size_t>(menu.selected)];
                                        if (cur_item != "BACK" && cur_item != "START LAN SERVER" &&
                                            cur_item != "SAVE SETTINGS" && cur_item != "GRAPHICS SETTINGS..." &&
                                            cur_item != "DUMP VIEWMODEL INFO (LOG)" && cur_item != "RESET VIEWMODEL DEFAULTS") {
                                            (void)menu.activate_selected(engine, cam, pick_folder_cb);
                                        }
                                    }
                                }
                            } else if ((kc == kMacKeyReturn || kc == kMacKeyKpEnter) && !is_repeat) {
                                if (menu.activate_selected(engine, cam, pick_folder_cb)) {
                                    bridge.running = false;
                                }
                            }
                        } else {
                            if (!is_repeat) {
                                const int dig = digit_for_keycode(kc);
                                if (kc == kMacKeyEscape) {
                                    menu.open = true;
                                    menu.selected = 0;
                                    menu.sync_to_engine(engine);
                                    clear_held_inputs();
                                } else if (kc == kMacKeyB) {
                                    engine.toggle_buy_menu();
                                    clear_held_inputs();
                                } else if (kc == kMacKeyM) {
                                    engine.toggle_team_menu();
                                    team_menu_selected = (last_team_choice == 1) ? 0 : 1;
                                    clear_held_inputs();
                                } else if (kc == kMacKeyY && engine.is_multiplayer_connected()) {
                                    engine.open_chat_input(false);
                                    clear_held_inputs();
                                } else if (kc == kMacKeyU && engine.is_multiplayer_connected()) {
                                    engine.open_chat_input(true);
                                    clear_held_inputs();
                                } else if (kc == kMacKeyF) {
                                    engine.toggle_flashlight();
                                } else if (kc == kMacKeyG) {
                                    if (engine.mod_manifest().kind == gsr::formats::ModKind::CounterStrike) {
                                        engine.execute_command("drop");
                                    } else {
                                        const bool fb = !engine.console().get_bool("r_fullbright", false);
                                        engine.console().set_cvar("r_fullbright", fb ? "1" : "0");
                                    }
                                } else if (kc == kMacKeyF4) {
                                    engine.toggle_ai_debug_studio();
                                } else if (kc == kMacKeyV) {
                                    engine.execute_command("noclip");
                                } else if (kc == kMacKeyP) {
                                    const bool pvs = !engine.console().get_bool("r_pvs", true);
                                    engine.console().set_cvar("r_pvs", pvs ? "1" : "0");
                                } else if (kc == kMacKeyK) {
                                    engine.set_voice_push_to_talk(true);
                                } else if (dig >= 1 && dig <= 5) {
                                    engine.select_weapon_slot(static_cast<gsr::u8>(dig));
                                } else if (dig >= 6 && dig <= 9) {
                                    engine.select_weapon(static_cast<gsr::world::WeaponId>(dig - 1));
                                } else if (dig == 0) {
                                    engine.select_weapon(gsr::world::WeaponId::Egon);
                                } else if (kc == kMacKeyQ) {
                                    engine.execute_command("lastinv");
                                } else if (kc == kMacKeyF6) {
                                    (void)engine.save_game("quicksave");
                                } else if (kc == kMacKeyF7) {
                                    const int rm = (static_cast<int>(engine.console().get_float("vm_rot_mode", 1.0f)) + 1) % 6;
                                    engine.console().set_cvar("vm_rot_mode", std::to_string(rm));
                                    engine.console().set_cvar("vm_debug", "1");
                                } else if (kc == kMacKeyF8) {
                                    engine.console().set_cvar("vm_debug", "1");
                                    engine.execute_command("vm_dump");
                                } else if (kc == kMacKeyF9) {
                                    (void)engine.load_game("quicksave");
                                }
                            }
                            if (kc == kMacKeyLBracket) {
                                const float f = std::clamp(engine.console().get_float("default_fov", 90.0f) - 5.0f, 60.0f, 120.0f);
                                engine.console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                            } else if (kc == kMacKeyRBracket) {
                                const float f = std::clamp(engine.console().get_float("default_fov", 90.0f) + 5.0f, 60.0f, 120.0f);
                                engine.console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                            }
                            if (kc == kMacKeyW || kc == kMacKeyUp) k_w = true;
                            if (kc == kMacKeyS || kc == kMacKeyDown) k_s = true;
                            if (kc == kMacKeyA || kc == kMacKeyLeft) k_a = true;
                            if (kc == kMacKeyD || kc == kMacKeyRight) k_d = true;
                            if (kc == kMacKeySpace) k_sp = true;
                            if (kc == kMacKeyE) k_use = true;
                            if (kc == kMacKeyR) k_reload = true;
                            if (kc == kMacKeyReturn) k_fire = true;
                            if (kc == kMacKeyC) k_c_crouch = true;
                            if (kc == kMacKeyTab) engine.set_scoreboard_visible(true);
                        }
                        continue; // Consumed keyDown (prevents macOS system alert beep)
                    } else if (type == NSEventTypeKeyUp) {
                        const unsigned short kc = event.keyCode;
                        if (kc == kMacKeyW || kc == kMacKeyUp) k_w = false;
                        if (kc == kMacKeyS || kc == kMacKeyDown) k_s = false;
                        if (kc == kMacKeyA || kc == kMacKeyLeft) k_a = false;
                        if (kc == kMacKeyD || kc == kMacKeyRight) k_d = false;
                        if (kc == kMacKeySpace) k_sp = false;
                        if (kc == kMacKeyE) k_use = false;
                        if (kc == kMacKeyR) k_reload = false;
                        if (kc == kMacKeyReturn) k_fire = false;
                        if (kc == kMacKeyC) k_c_crouch = false;
                        if (kc == kMacKeyK) engine.set_voice_push_to_talk(false);
                        if (kc == kMacKeyTab) engine.set_scoreboard_visible(false);
                        continue;
                    } else if (type == NSEventTypeFlagsChanged) {
                        const NSEventModifierFlags mods = event.modifierFlags;
                        k_sh = (mods & NSEventModifierFlagShift) != 0;
                        k_ctrl_mod = (mods & NSEventModifierFlagControl) != 0;
                        continue;
                    } else if (type == NSEventTypeLeftMouseDown) {
                        if (!engine.is_console_overlay_open()) {
                            if (menu.open) {
                                const NSPoint loc = [view convertPoint:event.locationInWindow fromView:nil];
                                const CGFloat sc = window.backingScaleFactor > 0.0 ? window.backingScaleFactor : 1.0;
                                const gsr::f32 px = static_cast<gsr::f32>(loc.x * sc);
                                const gsr::f32 py = static_cast<gsr::f32>((view.bounds.size.height - loc.y) * sc);
                                const int hit = engine.hud().hit_test_main_menu(engine.main_menu_state(), px, py);
                                if (hit >= 0) {
                                    menu.selected = hit;
                                    if (menu.activate_selected(engine, cam, pick_folder_cb)) {
                                        bridge.running = false;
                                    }
                                }
                            } else if (engine.is_ai_debug_studio_open()) {
                                const NSPoint loc = [view convertPoint:event.locationInWindow fromView:nil];
                                const CGFloat sc = window.backingScaleFactor > 0.0 ? window.backingScaleFactor : 1.0;
                                const gsr::f32 px = static_cast<gsr::f32>(loc.x * sc);
                                const gsr::f32 py = static_cast<gsr::f32>((view.bounds.size.height - loc.y) * sc);
                                (void)engine.handle_ai_debug_studio_click(px, py);
                            } else if (!is_gameplay_overlay_open(engine)) {
                                k_fire = true;
                            }
                        }
                    } else if (type == NSEventTypeLeftMouseUp) {
                        k_fire = false;
                    } else if (type == NSEventTypeRightMouseDown) {
                        if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
                            k_alt_fire = true;
                        }
                    } else if (type == NSEventTypeRightMouseUp) {
                        k_alt_fire = false;
                    } else if (type == NSEventTypeScrollWheel) {
                        if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
                            const CGFloat dy = event.scrollingDeltaY;
                            if (dy > 0.1) engine.cycle_weapon(1);
                            else if (dy < -0.1) engine.cycle_weapon(-1);
                        }
                    } else if (type == NSEventTypeMouseMoved ||
                               type == NSEventTypeLeftMouseDragged ||
                               type == NSEventTypeRightMouseDragged) {
                        if (!engine.is_console_overlay_open()) {
                            if (menu.open) {
                                const NSPoint loc = [view convertPoint:event.locationInWindow fromView:nil];
                                const CGFloat sc = window.backingScaleFactor > 0.0 ? window.backingScaleFactor : 1.0;
                                const gsr::f32 px = static_cast<gsr::f32>(loc.x * sc);
                                const gsr::f32 py = static_cast<gsr::f32>((view.bounds.size.height - loc.y) * sc);
                                const int hit = engine.hud().hit_test_main_menu(engine.main_menu_state(), px, py);
                                if (hit >= 0 && hit != menu.selected) {
                                    menu.selected = hit;
                                    menu.sync_to_engine(engine);
                                }
                            } else if (engine.is_ai_debug_studio_open()) {
                                const NSPoint loc = [view convertPoint:event.locationInWindow fromView:nil];
                                const CGFloat sc = window.backingScaleFactor > 0.0 ? window.backingScaleFactor : 1.0;
                                const gsr::f32 px = static_cast<gsr::f32>(loc.x * sc);
                                const gsr::f32 py = static_cast<gsr::f32>((view.bounds.size.height - loc.y) * sc);
                                engine.handle_ai_debug_studio_hover(px, py);
                            } else if (cursor_captured && engine.has_loaded_world() && !is_gameplay_overlay_open(engine)) {
                                const gsr::f32 dx = static_cast<gsr::f32>(event.deltaX);
                                const gsr::f32 dy = static_cast<gsr::f32>(event.deltaY);
                                if (std::abs(dx) <= 400.0f && std::abs(dy) <= 400.0f) {
                                    const gsr::f32 sens = engine.console().get_float("sensitivity", 3.0f);
                                    const gsr::f32 inv_y = engine.console().get_bool("m_invert_y", false) ? -1.0f : 1.0f;
                                    const gsr::f32 mscale = 0.00075f * sens;
                                    cam.yaw += dx * mscale;
                                    cam.pitch = std::clamp(cam.pitch - dy * mscale * inv_y, -1.50f, 1.50f);
                                }
                            }
                        }
                    }

                    [app sendEvent:event];
                }
                [app updateWindows];

                if (!bridge.running) break;

                if (bridge.needs_clear_keys) {
                    clear_held_inputs();
                    bridge.needs_clear_keys = false;
                }

                // Live fullscreen toggle via r_fullscreen cvar
                {
                    const bool want_fs = engine.console().get_bool("r_fullscreen", false);
                    if (want_fs != bridge.is_fullscreen) {
                        [window toggleFullScreen:nil];
                        bridge.is_fullscreen = want_fs;
                    }
                }

                // Live windowed resolution resize via r_width / r_height cvars
                if (!bridge.is_fullscreen) {
                    const gsr::u32 want_w = static_cast<gsr::u32>(
                        std::clamp<int>(static_cast<int>(std::lround(engine.console().get_float("r_width", static_cast<float>(bridge.logical_w)))), 320, 7680)
                    );
                    const gsr::u32 want_h = static_cast<gsr::u32>(
                        std::clamp<int>(static_cast<int>(std::lround(engine.console().get_float("r_height", static_cast<float>(bridge.logical_h)))), 240, 4320)
                    );
                    if (want_w != bridge.logical_w || want_h != bridge.logical_h) {
                        [window setContentSize:NSMakeSize(static_cast<CGFloat>(want_w), static_cast<CGFloat>(want_h))];
                        [delegate syncDrawableSizeForWindow:window];
                    }
                }

                if (bridge.minimized) {
                    set_cursor_capture(false);
                    last_time = std::chrono::steady_clock::now();
                    std::this_thread::sleep_for(std::chrono::milliseconds(16));
                    continue;
                }

                const auto now = std::chrono::steady_clock::now();
                const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
                last_time = now;

                gsr::physics::MoveCommand cmd{};
                cmd.yaw = cam.yaw;
                cmd.pitch = cam.pitch;
                if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
                    cmd.forward = (k_w ? 1.0f : 0.0f) - (k_s ? 1.0f : 0.0f);
                    cmd.right = (k_d ? 1.0f : 0.0f) - (k_a ? 1.0f : 0.0f);
                    const bool crouch_held = k_c_crouch || k_ctrl_mod;
                    cmd.up = (k_sp ? 1.0f : 0.0f) - (crouch_held ? 1.0f : 0.0f);
                    cmd.jump = k_sp;
                    cmd.crouch = crouch_held;
                    cmd.sprint = k_sh;
                    cmd.use = k_use;
                    cmd.fire = k_fire;
                    cmd.alt_fire = k_alt_fire;
                    cmd.reload = k_reload;
                }

                const bool want_capture = bridge.focused &&
                                          !engine.is_console_overlay_open() &&
                                          !menu.open &&
                                          !is_gameplay_overlay_open(engine) &&
                                          engine.has_loaded_world();
                set_cursor_capture(want_capture);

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

                if (!engine.render_frame(frame)) {
                    break;
                }

                pace_frame_if_capped(now, engine.console().get_float("fps_max", 0.0f));

                ++hud_frames;
                const float hud_elapsed = std::chrono::duration<float>(now - last_hud_time).count();
                if (hud_elapsed >= 0.35f) {
                    const int fps = static_cast<int>(std::round(static_cast<float>(hud_frames) / hud_elapsed));
                    const std::string title = build_macos_window_title(engine, fps, cmd.sprint);
                    [window setTitle:[NSString stringWithUTF8String:title.c_str()]];
                    if (menu.open && menu.page == MacMenuController::Page::JoinServer) {
                        menu.sync_to_engine(engine);
                    }
                    hud_frames = 0;
                    last_hud_time = now;
                }
            }
        }

        set_cursor_capture(false);
        bridge.engine = nullptr;
        engine.shutdown();
        [window setDelegate:nil];
        [app setDelegate:nil];
        [window close];
#if !__has_feature(objc_arc)
        [delegate release];
        [view release];
        [window release];
#endif
        return 0;
    }
}

} // namespace

int main(int argc, char** argv) {
    gsr::runtime::EngineConfig config{};
    std::vector<std::string> startup_cmds;
    bool headless = false;
    bool dedicated = false;
    bool cli_backend_override = false;
    bool cli_fullscreen_override = false;
    bool cli_width_override = false;
    bool cli_height_override = false;
    bool fullscreen = false;
    gsr::u32 width = 1280u;
    gsr::u32 height = 720u;
    gsr::u16 listen_port = gsr::net::kDefaultPort;

    auto parse_rhi_value = [&](std::string_view val) {
        if (val == "metal") {
            config.graphics_backend = gsr::rhi::BackendType::Metal;
        } else if (val == "vulkan") {
            config.graphics_backend = gsr::rhi::BackendType::Vulkan;
        } else if (val == "null") {
            config.graphics_backend = gsr::rhi::BackendType::Null;
            headless = true;
        } else if (val == "auto") {
            config.graphics_backend = gsr::rhi::BackendType::Auto;
        } else {
            gsr::core::log_warn("macOS", "Ignoring unknown RHI backend: " + std::string(val));
        }
    };

    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        } else if (arg.starts_with("--rhi=")) {
            parse_rhi_value(arg.substr(6));
            cli_backend_override = true;
        } else if (arg.starts_with("--backend=")) {
            parse_rhi_value(arg.substr(10));
            cli_backend_override = true;
        } else if (arg == "--fullscreen") {
            fullscreen = true;
            cli_fullscreen_override = true;
        } else if (arg.starts_with("--width=")) {
            try {
                const int parsed = std::stoi(std::string(arg.substr(8)));
                if (parsed >= 320 && parsed <= 7680) {
                    width = static_cast<gsr::u32>(parsed);
                    cli_width_override = true;
                }
            } catch (...) {
                gsr::core::log_warn("macOS", "Ignoring invalid --width value");
            }
        } else if (arg.starts_with("--height=")) {
            try {
                const int parsed = std::stoi(std::string(arg.substr(9)));
                if (parsed >= 240 && parsed <= 4320) {
                    height = static_cast<gsr::u32>(parsed);
                    cli_height_override = true;
                }
            } catch (...) {
                gsr::core::log_warn("macOS", "Ignoring invalid --height value");
            }
        } else if (arg == "--headless") {
            headless = true;
        } else if (arg == "--dedicated") {
            dedicated = true;
            headless = true;
            config.graphics_backend = gsr::rhi::BackendType::Null;
            config.enable_audio = false;
        } else if (arg == "--host") {
            startup_cmds.emplace_back("host");
        } else if (arg.starts_with("--port=")) {
            try {
                const int parsed = std::stoi(std::string(arg.substr(7)));
                if (parsed >= 1 && parsed <= 65535) {
                    listen_port = static_cast<gsr::u16>(parsed);
                }
            } catch (...) {
                gsr::core::log_warn("macOS", "Ignoring invalid --port value");
            }
            startup_cmds.push_back("port " + std::to_string(listen_port));
        } else if (arg.starts_with("--connect=")) {
            const std::string_view val = arg.substr(10);
            bool safe = !val.empty() && val.size() <= 128u;
            for (char c : val) {
                if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == ':' || c == '-' || c == '_')) {
                    safe = false;
                    break;
                }
            }
            if (safe) {
                startup_cmds.push_back("connect " + std::string(val));
            } else {
                gsr::core::log_warn("macOS", "Ignoring unsafe --connect value");
            }
        } else if (arg.starts_with("--name=")) {
            std::string safe_name;
            for (char c : arg.substr(7)) {
                if (c >= 32 && c <= 126 && c != '"' && c != ';' && c != '\r' && c != '\n' && safe_name.size() < 32u) {
                    safe_name.push_back(c);
                }
            }
            if (!safe_name.empty()) {
                startup_cmds.push_back("name \"" + safe_name + "\"");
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
            bool safe = !val.empty() && val.size() <= 128u && val.find("..") == std::string_view::npos;
            for (char c : val) {
                if (c == ';' || c == '"' || c == '\r' || c == '\n') {
                    safe = false;
                    break;
                }
            }
            if (safe) {
                startup_cmds.push_back("exec \"" + std::string(val) + "\"");
            } else {
                gsr::core::log_warn("macOS", "Ignoring unsafe --exec value");
            }
        } else if (arg.starts_with("--game=")) {
            config.game_dir = std::string(arg.substr(7));
        } else if (arg.starts_with("--base=")) {
            config.base_path = std::string(arg.substr(7));
        } else if (arg == "--no-validation") {
            config.enable_gpu_validation = false;
        } else if (!arg.starts_with("-") && config.initial_map_path.empty()) {
            config.initial_map_path = std::string(arg);
        } else {
            gsr::core::log_warn("macOS", "Ignoring unknown argument: " + std::string(arg));
        }
    }

    if (!headless && !cli_backend_override) {
        const auto saved_be = read_saved_backend_from_cfg();
        if (saved_be != gsr::rhi::BackendType::Null) {
            config.graphics_backend = saved_be;
        }
    }

    if (!headless) {
        return run_macos_windowed(
            std::move(config),
            startup_cmds,
            width,
            height,
            fullscreen,
            cli_width_override,
            cli_height_override,
            cli_fullscreen_override
        );
    }

    if (dedicated && config.initial_map_path.empty()) {
        config.load_default_testchamber = true;
    }

    gsr::runtime::Engine engine;
    auto init_res = engine.initialize(config);
    if (!init_res) {
        gsr::core::log_error("macOS", "Failed to initialize engine: " + init_res.error().message);
        return 1;
    }
    for (const auto& scmd : startup_cmds) {
        engine.execute_command(scmd);
    }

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
        scfg.frag_limit = static_cast<gsr::i16>(
            std::clamp<int>(static_cast<int>(std::lround(engine.console().get_float("mp_fraglimit", 20.0f))), 0, 1000)
        );
        scfg.time_limit_seconds = std::max(0.0f, engine.console().get_float("mp_timelimit", 10.0f)) * 60.0f;
        scfg.friendly_fire = engine.console().get_bool("mp_friendlyfire", false);
        scfg.max_players = static_cast<gsr::u32>(
            std::clamp<int>(static_cast<int>(std::lround(engine.console().get_float("maxplayers", 8.0f))), 1, static_cast<int>(gsr::net::kMaxPlayers))
        );
        auto sres = engine.net_server().start(scfg);
        if (!sres) {
            gsr::core::log_error("Dedicated", sres.error().message);
            engine.shutdown();
            return 1;
        }
        g_dedicated_stop.store(false, std::memory_order_relaxed);
        std::signal(SIGINT, handle_dedicated_signal);
        std::signal(SIGTERM, handle_dedicated_signal);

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
            engine.net_server().tick(engine.collision(), now_s, dt);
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
