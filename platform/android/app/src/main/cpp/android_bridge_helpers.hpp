#pragma once

#include "gsr/core/log.hpp"
#include "gsr/formats/goldsrc_aux.hpp"
#include "gsr/formats/mod_manifest.hpp"
#include "gsr/runtime/engine.hpp"

#include <jni.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::android_bridge {

struct PendingPointerEvent {
    int action = 0; // 0 = DOWN, 1 = MOVE, 2 = UP
    gsr::f32 norm_x = 0.0f;
    gsr::f32 norm_y = 0.0f;
};

struct PendingKeyEvent {
    std::string key;
    bool down = false;
};

inline std::string jstring_to_std(JNIEnv* env, jstring jstr) {
    if (jstr == nullptr) return {};
    const char* chars = env->GetStringUTFChars(jstr, nullptr);
    std::string out(chars ? chars : "");
    if (chars != nullptr) env->ReleaseStringUTFChars(jstr, chars);
    return out;
}

// Sanitize arbitrary bytes into valid Modified UTF-8 (BMP only, no raw NUL or 4-byte codepoints)
// so JNI env->NewStringUTF never aborts under ART CheckJNI.
inline std::string sanitize_modified_utf8(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        const unsigned char b0 = static_cast<unsigned char>(input[i]);
        if (b0 >= 0x01u && b0 <= 0x7Fu) {
            out.push_back(static_cast<char>(b0));
            ++i;
        } else if (b0 >= 0xC2u && b0 <= 0xDFu && i + 1u < input.size()) {
            const unsigned char b1 = static_cast<unsigned char>(input[i + 1u]);
            if ((b1 & 0xC0u) == 0x80u) {
                out.push_back(static_cast<char>(b0));
                out.push_back(static_cast<char>(b1));
                i += 2u;
            } else {
                out.push_back('?');
                ++i;
            }
        } else if (b0 >= 0xE0u && b0 <= 0xEFu && i + 2u < input.size()) {
            const unsigned char b1 = static_cast<unsigned char>(input[i + 1u]);
            const unsigned char b2 = static_cast<unsigned char>(input[i + 2u]);
            const bool valid_cont = ((b1 & 0xC0u) == 0x80u) && ((b2 & 0xC0u) == 0x80u);
            const bool non_overlong = (b0 != 0xE0u || b1 >= 0xA0u);
            const bool non_surrogate = (b0 != 0xEDu || b1 <= 0x9Fu);
            if (valid_cont && non_overlong && non_surrogate) {
                out.push_back(static_cast<char>(b0));
                out.push_back(static_cast<char>(b1));
                out.push_back(static_cast<char>(b2));
                i += 3u;
            } else {
                out.push_back('?');
                ++i;
            }
        } else if (b0 >= 0xF0u && b0 <= 0xF4u && i + 3u < input.size()) {
            const unsigned char b1 = static_cast<unsigned char>(input[i + 1u]);
            const unsigned char b2 = static_cast<unsigned char>(input[i + 2u]);
            const unsigned char b3 = static_cast<unsigned char>(input[i + 3u]);
            if (((b1 & 0xC0u) == 0x80u) && ((b2 & 0xC0u) == 0x80u) && ((b3 & 0xC0u) == 0x80u)) {
                out.push_back('?');
                i += 4u;
            } else {
                out.push_back('?');
                ++i;
            }
        } else {
            if (b0 != 0x00u) {
                out.push_back('?');
            }
            ++i;
        }
    }
    return out;
}

inline std::string normalize_rel_key(std::string_view path) {
    std::string out = gsr::formats::to_lower_ascii(path);
    std::replace(out.begin(), out.end(), '\\', '/');
    while (!out.empty() && out.front() == '/') {
        out.erase(out.begin());
    }
    return out;
}

inline bool is_cstrike_map_label(std::string_view label) {
    const std::string lower = gsr::formats::to_lower_ascii(label);
    if (lower.find("cstrike/") != std::string::npos || lower.find("cstrike\\") != std::string::npos) {
        return true;
    }
    std::string stem = lower;
    if (const auto slash = stem.find_last_of("/\\"); slash != std::string::npos) {
        stem = stem.substr(slash + 1u);
    }
    return stem.rfind("de_", 0) == 0 ||
           stem.rfind("cs_", 0) == 0 ||
           stem.rfind("as_", 0) == 0 ||
           stem.rfind("es_", 0) == 0 ||
           stem.rfind("fy_", 0) == 0 ||
           stem.rfind("aim_", 0) == 0 ||
           stem.rfind("awp_", 0) == 0;
}

inline void ensure_android_extra_cvars(gsr::runtime::Engine& engine) {
    auto& con = engine.console();
    auto ensure = [&](const char* name, const char* def, const char* help) {
        if (!con.find_cvar(name)) {
            con.register_cvar(name, def, help);
        }
    };
    ensure("r_texture_filter", "1", "Texture filtering mode (1 = Linear, 0 = Nearest retro)");
    ensure("r_anisotropy", "4", "Anisotropic texture filtering level (1/2/4/8/16)");
    ensure("r_dynamic", "1", "Enable dynamic lighting (0/1)");
    ensure("cl_showfps", "0", "Show top-left GoldSrc FPS counter (0/1)");
    ensure("net_graph", "0", "Show live NetGraph HUD (0=off, 1=bar, 2=detailed, 3=compact)");
    ensure("r_speeds", "0", "Show live renderer performance stats (0/1)");
}

inline void exec_cfg_file_if_present(gsr::runtime::Engine& engine, const std::filesystem::path& path) {
    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec)) return;
    std::ifstream f(path);
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        std::size_t start = 0u;
        while (start < line.size() && std::isspace(static_cast<unsigned char>(line[start]))) {
            ++start;
        }
        if (start >= line.size()) continue;
        if (line[start] == '#' || (line[start] == '/' && start + 1u < line.size() && line[start + 1u] == '/')) {
            continue;
        }
        engine.execute_command(line.substr(start));
    }
}

inline void load_android_engine_settings(
    gsr::runtime::Engine& engine,
    const std::filesystem::path& base_path,
    std::string_view game_dir
) {
    ensure_android_extra_cvars(engine);
    if (base_path.empty()) return;
    engine.load_multiplayer_stores(base_path);
    exec_cfg_file_if_present(engine, base_path / "gsr_engine.cfg");
    const std::string mod_sub = game_dir.empty() ? std::string("valve") : std::string(game_dir);
    exec_cfg_file_if_present(engine, base_path / mod_sub / "gsr_config.cfg");
}

inline void save_android_engine_settings(
    const gsr::runtime::Engine& engine,
    const std::filesystem::path& base_path,
    std::string_view game_dir
) {
    if (base_path.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(base_path, ec);

    const auto& con = engine.console();
    {
        std::ofstream f(base_path / "gsr_engine.cfg", std::ios::trunc);
        if (f) {
            const int ng = std::clamp(static_cast<int>(std::lround(con.get_float("net_graph", 0.0f))), 0, 3);
            const int rt_mode = std::clamp(static_cast<int>(std::lround(con.get_float("r_rt_mode", 0.0f))), 0, 2);
            f << "// GoldSrc Reborn Android Global Engine & Ray Tracing Settings\n";
            f << "cl_showfps " << (con.get_bool("cl_showfps", false) ? 1 : 0) << "\n";
            f << "net_graph " << ng << "\n";
            f << "r_speeds " << (con.get_bool("r_speeds", false) ? 1 : 0) << "\n";
            f << "gl_vsync " << (con.get_bool("gl_vsync", false) ? 1 : 0) << "\n";
            f << "fps_max " << static_cast<int>(std::round(con.get_float("fps_max", 0.0f))) << "\n";
            f << "r_texture_filter " << (con.get_bool("r_texture_filter", true) ? 1 : 0) << "\n";
            f << "r_anisotropy " << static_cast<int>(std::round(con.get_float("r_anisotropy", 4.0f))) << "\n";
            f << "r_hd_textures " << (con.get_bool("r_hd_textures", true) ? 1 : 0) << "\n";
            f << "r_detailtextures " << (con.get_bool("r_detailtextures", true) ? 1 : 0) << "\n";
            f << "r_overbright " << con.get_string("r_overbright", "1.85") << "\n";
            f << "gamma " << con.get_string("gamma", "2.2") << "\n";
            f << "brightness " << con.get_string("brightness", "0.0") << "\n";
            f << "r_dynamic " << (con.get_bool("r_dynamic", true) ? 1 : 0) << "\n";
            f << "r_fullbright " << (con.get_bool("r_fullbright", false) ? 1 : 0) << "\n";
            f << "r_rt_mode " << rt_mode << "\n";
            f << "r_rt_shadows " << (con.get_bool("r_rt_shadows", true) ? 1 : 0) << "\n";
            f << "r_rt_reflections " << (con.get_bool("r_rt_reflections", true) ? 1 : 0) << "\n";
            f << "r_rt_ao " << (con.get_bool("r_rt_ao", true) ? 1 : 0) << "\n";
            f << "r_rt_gi " << (con.get_bool("r_rt_gi", true) ? 1 : 0) << "\n";
            f << "r_rt_emissive " << (con.get_bool("r_rt_emissive", true) ? 1 : 0) << "\n";
            f << "r_rt_denoiser " << con.get_string("r_rt_denoiser", "auto") << "\n";
            f << "r_upscaler_quality " << con.get_string("r_upscaler_quality", "balanced") << "\n";
            f << "hud_scale " << con.get_string("hud_scale", "0.0") << "\n";
            f << "cl_crosshair_color " << con.get_string("cl_crosshair_color", "green") << "\n";
            f << "cl_crosshair_size " << con.get_string("cl_crosshair_size", "auto") << "\n";
            f << "cl_crosshair_translucent " << (con.get_bool("cl_crosshair_translucent", true) ? 1 : 0) << "\n";
            f << "cl_dynamiccrosshair " << (con.get_bool("cl_dynamiccrosshair", true) ? 1 : 0) << "\n";
            f << "hud_fastswitch " << (con.get_bool("hud_fastswitch", true) ? 1 : 0) << "\n";
            f << "volume " << con.get_string("volume", "0.80") << "\n";
            f << "MP3Volume " << con.get_string("MP3Volume", "0.80") << "\n";
            f << "room_off " << (con.get_bool("room_off", false) ? 1 : 0) << "\n";
        }
    }

    const std::string mod_sub = game_dir.empty() ? std::string("valve") : std::string(game_dir);
    const std::filesystem::path mod_cfg_dir = base_path / mod_sub;
    std::filesystem::create_directories(mod_cfg_dir, ec);
    {
        std::ofstream gf(mod_cfg_dir / "gsr_config.cfg", std::ios::trunc);
        if (gf) {
            gf << "// GoldSrc Reborn Android Per-Mod Settings (" << mod_sub << ")\n";
            gf << "name \"" << con.get_string("name", "Freeman") << "\"\n";
            gf << "sensitivity " << con.get_string("sensitivity", "1.0") << "\n";
            gf << "m_invert_y " << (con.get_bool("m_invert_y", false) ? 1 : 0) << "\n";
            gf << "default_fov " << static_cast<int>(std::round(con.get_float("default_fov", 90.0f))) << "\n";
            gf << "cl_righthand " << (con.get_bool("cl_righthand", true) ? 1 : 0) << "\n";
            gf << "vm_fov " << con.get_string("vm_fov", "74.0") << "\n";
            gf << "r_drawviewmodel " << (con.get_bool("r_drawviewmodel", true) ? 1 : 0) << "\n";
            gf << "sv_autobunnyhopping " << (con.get_bool("sv_autobunnyhopping", false) ? 1 : 0) << "\n";
            gf << engine.serialize_key_bindings();
        }
    }
    engine.save_multiplayer_stores(base_path);
}

inline void dispatch_pointer_events(
    gsr::runtime::Engine& engine,
    std::span<const PendingPointerEvent> events
) {
    if (events.empty()) return;
    const gsr::f32 scr_w = static_cast<gsr::f32>(std::max<gsr::u32>(engine.hud().screen_width(), 1u));
    const gsr::f32 scr_h = static_cast<gsr::f32>(std::max<gsr::u32>(engine.hud().screen_height(), 1u));
    for (const auto& pev : events) {
        const gsr::f32 mx = std::clamp(pev.norm_x, 0.0f, 1.0f) * scr_w;
        const gsr::f32 my = std::clamp(pev.norm_y, 0.0f, 1.0f) * scr_h;
        if (pev.action == 0) {
            if (engine.is_any_vgui_dialog_open()) {
                (void)engine.handle_vgui_dialog_mouse_move(mx, my);
                bool started = false;
                std::string clip;
                (void)engine.handle_vgui_dialog_click(mx, my, started, clip);
            } else if (engine.is_gameplay_overlay_open()) {
                (void)engine.handle_cs_overlay_mouse_move(mx, my);
                (void)engine.handle_cs_overlay_click(mx, my);
            }
        } else if (pev.action == 1) {
            if (engine.is_any_vgui_dialog_open()) {
                (void)engine.handle_vgui_dialog_mouse_move(mx, my);
            } else if (engine.is_gameplay_overlay_open()) {
                (void)engine.handle_cs_overlay_mouse_move(mx, my);
            }
        } else if (pev.action == 2) {
            (void)engine.handle_vgui_dialog_mouse_up();
        }
    }
}

inline void dispatch_wheel_delta(gsr::runtime::Engine& engine, int wheel_delta) {
    if (wheel_delta == 0) return;
    if (engine.is_any_vgui_dialog_open()) {
        (void)engine.handle_vgui_dialog_wheel(wheel_delta);
    } else if (engine.is_console_overlay_open()) {
        engine.console_scroll(wheel_delta);
    } else {
        (void)engine.handle_mouse_wheel(wheel_delta);
    }
}

inline void dispatch_key_events(
    gsr::runtime::Engine& engine,
    std::span<const PendingKeyEvent> events
) {
    for (const auto& kev : events) {
        if (kev.key.empty()) continue;
        if (kev.down && kev.key == "ESCAPE") {
            if (engine.is_any_vgui_dialog_open()) {
                bool started = false;
                (void)engine.handle_vgui_dialog_key(true, false, false, false, false, started);
                continue;
            }
            if (engine.is_buy_menu_open()) {
                engine.buy_menu_close();
                continue;
            }
            if (engine.is_team_menu_open()) {
                engine.team_menu_close();
                continue;
            }
            if (engine.is_class_menu_open()) {
                engine.class_menu_close();
                continue;
            }
            if (engine.is_radio_menu_open()) {
                engine.radio_menu_close();
                continue;
            }
            if (engine.is_console_overlay_open()) {
                engine.toggle_console_overlay();
                continue;
            }
        }
        (void)engine.handle_key_event(kev.key, kev.down);
    }
}

inline std::string format_lan_servers_rows(const gsr::runtime::Engine& engine) {
    auto sanitize_field = [](std::string_view sv) {
        std::string out;
        out.reserve(sv.size());
        for (char c : sv) {
            out.push_back((c == '\r' || c == '\n' || c == '|' || c == ';') ? ' ' : c);
        }
        return out;
    };
    std::string rows;
    for (const auto& s : engine.lan_servers()) {
        if (!rows.empty()) rows += '\n';
        rows += sanitize_field(s.address.to_string()) + "|" +
                sanitize_field(s.hostname) + "|" +
                sanitize_field(s.map_name) + "|" +
                std::to_string(s.players) + "/" + std::to_string(s.max_players) + "|" +
                std::to_string(s.ping_ms) + "ms";
    }
    return rows;
}

} // namespace gsr::android_bridge
