#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include "gsr/audio/audio_dsp.hpp"
#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace gsr::runtime {

using namespace engine_detail;

namespace {

void parse_vox_modifier_group(
    std::string_view inner,
    f32& io_pitch,
    f32& io_vol,
    f32& io_start,
    f32& io_end,
    f32& io_tcomp
) noexcept {
    std::size_t i = 0;
    while (i < inner.size()) {
        while (i < inner.size() && (std::isspace(static_cast<unsigned char>(inner[i])) || inner[i] == ',')) ++i;
        if (i >= inner.size()) break;
        const char code = static_cast<char>(std::tolower(static_cast<unsigned char>(inner[i])));
        ++i;
        int val = 0;
        bool has_digits = false;
        while (i < inner.size() && inner[i] >= '0' && inner[i] <= '9') {
            val = val * 10 + (inner[i] - '0');
            has_digits = true;
            ++i;
        }
        if (!has_digits) continue;
        switch (code) {
            case 'p': io_pitch = std::clamp(static_cast<f32>(val) / 100.0f, 0.25f, 3.0f); break;
            case 'v': io_vol   = std::clamp(static_cast<f32>(val) / 100.0f, 0.05f, 1.5f); break;
            case 's': io_start = std::clamp(static_cast<f32>(val) / 100.0f, 0.0f, 0.95f); break;
            case 'e': io_end   = std::clamp(static_cast<f32>(val) / 100.0f, 0.05f, 1.0f); break;
            case 't': io_tcomp = std::clamp(static_cast<f32>(val) / 100.0f, 0.0f, 0.75f); break;
            default: break;
        }
    }
    if (io_end <= io_start + 0.02f) {
        io_end = std::min(1.0f, io_start + 0.05f);
    }
}

std::string strip_motd_html_to_text(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    bool in_tag = false;
    std::string tag_buf;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '\r') continue;
        if (c == '<') {
            in_tag = true;
            tag_buf.clear();
            continue;
        }
        if (in_tag) {
            if (c == '>') {
                in_tag = false;
                std::string tl = formats::to_lower_ascii(tag_buf);
                if (tl.starts_with("br") || tl.starts_with("/p") || tl.starts_with("/div") ||
                    tl.starts_with("/tr") || tl.starts_with("/li") || tl.starts_with("/h")) {
                    out.push_back('\n');
                }
            } else if (tag_buf.size() < 32u) {
                tag_buf.push_back(c);
            }
            continue;
        }
        if (c == '&') {
            const std::string_view rem = raw.substr(i);
            if (rem.starts_with("&nbsp;")) { out.push_back(' '); i += 5u; continue; }
            if (rem.starts_with("&amp;"))  { out.push_back('&'); i += 4u; continue; }
            if (rem.starts_with("&lt;"))   { out.push_back('<'); i += 3u; continue; }
            if (rem.starts_with("&gt;"))   { out.push_back('>'); i += 3u; continue; }
            if (rem.starts_with("&quot;")) { out.push_back('"'); i += 5u; continue; }
        }
        out.push_back(c);
    }
    return out;
}

ui::RtUiCapabilities build_rt_ui_caps(const rhi::Device* device) {
    ui::RtUiCapabilities caps{};
    if (device == nullptr) {
        caps.backend_name = "NONE";
        return caps;
    }
    const rhi::DeviceInfo& info = device->info();
    const rhi::RayTracingStatus st = device->ray_tracing_status();

    caps.hardware_rt_supported      = info.rt_caps.hardware_supported;
    caps.inline_ray_query_supported = info.rt_caps.inline_ray_query_supported;
    caps.rt_pipeline_ready =
        info.rt_caps.inline_ray_query_supported &&
        (st.active ||
         st.status_label == "OFF" ||
         st.status_label.find("ACTIVE") != std::string::npos ||
         st.status_label.find("READY") != std::string::npos);
    caps.dxr_tier                   = info.rt_caps.dxr_tier;
    caps.dlss_rr_available          = info.rt_caps.dlss_rr_available;
    caps.dlss_sr_available          = info.rt_caps.dlss_sr_available;
    caps.dlss_g_available           = info.rt_caps.dlss_g_available;
    caps.dlss_nr_available          = info.rt_caps.dlss_nr_available;
    caps.reflex_available           = info.rt_caps.dlss_g_available ||
                                      info.rt_caps.dlss_sr_available ||
                                      info.rt_caps.dlss_rr_available;
    caps.fsr_upscaler_available     = info.rt_caps.fsr_upscaler_available;
    caps.fsr_fg_available           = info.rt_caps.fsr_fg_available;
    caps.fsr_ray_regen_available    = info.rt_caps.fsr_ray_regen_available;
    caps.apple_metal_rt_available   = (info.backend == rhi::BackendType::Metal) &&
                                      info.rt_caps.inline_ray_query_supported;
    caps.render_width               = st.render_extent.width;
    caps.render_height              = st.render_extent.height;
    caps.display_width              = st.display_extent.width;
    caps.display_height             = st.display_extent.height;
    caps.backend_name               = std::string(rhi::backend_display_name(info.backend));
    caps.adapter_name               = info.adapter_name;
    return caps;
}

} // namespace

// =============================================================================
// 1. Rich GoldSrc `sentences.txt` Parser & Sequential VOX Queue
// =============================================================================

std::vector<Engine::SentenceToken> Engine::parse_goldsrc_sentence_tokens(std::string_view rhs) {
    std::vector<SentenceToken> out;
    std::string folder = "vox";
    f32 sticky_pitch = 1.0f;
    f32 sticky_vol   = 1.0f;
    f32 sticky_start = 0.0f;
    f32 sticky_end   = 1.0f;
    f32 sticky_tcomp = 0.0f;

    std::size_t i = 0;
    while (i < rhs.size()) {
        while (i < rhs.size() && std::isspace(static_cast<unsigned char>(rhs[i]))) ++i;
        if (i >= rhs.size()) break;
        if (i + 1u < rhs.size() && rhs[i] == '/' && rhs[i + 1u] == '/') break;

        if (rhs[i] == ',' || rhs[i] == '.') {
            const f32 pause_s = (rhs[i] == '.') ? 0.50f : 0.25f;
            if (!out.empty()) {
                out.back().pause_after_s += pause_s;
            } else {
                SentenceToken pt{};
                pt.pause_only = true;
                pt.pause_after_s = pause_s;
                out.push_back(std::move(pt));
            }
            ++i;
            continue;
        }

        // Standalone sticky modifier block `(p120 v80)`
        if (rhs[i] == '(') {
            const std::size_t close = rhs.find(')', i + 1u);
            if (close == std::string_view::npos) break;
            parse_vox_modifier_group(
                rhs.substr(i + 1u, close - (i + 1u)),
                sticky_pitch, sticky_vol, sticky_start, sticky_end, sticky_tcomp
            );
            i = close + 1u;
            continue;
        }

        // Read word up to whitespace, standalone punctuation, or attached `(...)`
        std::string raw_word;
        while (i < rhs.size() &&
               !std::isspace(static_cast<unsigned char>(rhs[i])) &&
               rhs[i] != '(' && rhs[i] != ',' && rhs[i] != '.') {
            char ch = rhs[i++];
            if (ch == '\\') ch = '/';
            raw_word.push_back(ch);
        }

        // Check if word is a folder prefix immediately followed by `(modifiers)` like `hgrunt/(p105)`
        if (!raw_word.empty() && raw_word.back() == '/') {
            raw_word.pop_back();
            if (!raw_word.empty()) folder = raw_word;
            if (i < rhs.size() && rhs[i] == '(') {
                const std::size_t close = rhs.find(')', i + 1u);
                if (close != std::string_view::npos) {
                    parse_vox_modifier_group(
                        rhs.substr(i + 1u, close - (i + 1u)),
                        sticky_pitch, sticky_vol, sticky_start, sticky_end, sticky_tcomp
                    );
                    i = close + 1u;
                }
            }
            continue;
        }

        const auto slash = raw_word.rfind('/');
        if (slash != std::string::npos) {
            const std::string fpart = raw_word.substr(0u, slash);
            if (!fpart.empty()) folder = fpart;
            raw_word = raw_word.substr(slash + 1u);
        }

        while (!raw_word.empty() && (raw_word.back() == '!' || raw_word.back() == '?')) {
            raw_word.pop_back();
        }

        f32 word_pitch = sticky_pitch;
        f32 word_vol   = sticky_vol;
        f32 word_start = sticky_start;
        f32 word_end   = sticky_end;
        f32 word_tcomp = sticky_tcomp;

        // Attached per-word modifier(s) `word(p130 v85 s10 e90)`
        while (i < rhs.size() && rhs[i] == '(') {
            const std::size_t close = rhs.find(')', i + 1u);
            if (close == std::string_view::npos) {
                i = rhs.size();
                break;
            }
            parse_vox_modifier_group(
                rhs.substr(i + 1u, close - (i + 1u)),
                word_pitch, word_vol, word_start, word_end, word_tcomp
            );
            i = close + 1u;
        }

        f32 pause_after = 0.0f;
        while (i < rhs.size() && (rhs[i] == ',' || rhs[i] == '.' || rhs[i] == '!')) {
            if (rhs[i] == ',') pause_after += 0.25f;
            else if (rhs[i] == '.') pause_after += 0.50f;
            ++i;
        }

        if (raw_word.empty()) continue;

        SentenceToken tok{};
        tok.clip_path = folder + "/" + raw_word;
        if (!formats::to_lower_ascii(tok.clip_path).ends_with(".wav")) {
            tok.clip_path += ".wav";
        }
        tok.pitch = word_pitch;
        tok.volume = word_vol;
        tok.start_frac = word_start;
        tok.end_frac = word_end;
        tok.time_compress = word_tcomp;
        tok.pause_after_s = pause_after;
        tok.pause_only = false;
        out.push_back(std::move(tok));
    }

    return out;
}

void Engine::load_sentences_from_text(std::string_view text) {
    std::string body(text);
    std::istringstream ss(body);
    std::string line;
    while (std::getline(ss, line)) {
        const auto cpos = line.find("//");
        if (cpos != std::string::npos) line.resize(cpos);
        std::size_t p = 0;
        while (p < line.size() && std::isspace(static_cast<unsigned char>(line[p]))) ++p;
        if (p >= line.size()) continue;
        std::size_t kend = p;
        while (kend < line.size() && !std::isspace(static_cast<unsigned char>(line[kend]))) ++kend;
        const std::string key = formats::to_lower_ascii(std::string_view(line).substr(p, kend - p));
        if (key.empty()) continue;
        auto toks = parse_goldsrc_sentence_tokens(std::string_view(line).substr(kend));
        if (!toks.empty()) {
            sentences_map_[key] = std::move(toks);
        }
    }
    sentences_loaded_ = !sentences_map_.empty();
}

bool Engine::enqueue_sentence_or_vox(
    std::string_view phrase,
    Vec3 pos_yup,
    f32 volume,
    bool spatial,
    i32 entity_id
) {
    while (!phrase.empty() && std::isspace(static_cast<unsigned char>(phrase.front()))) phrase.remove_prefix(1u);
    while (!phrase.empty() && std::isspace(static_cast<unsigned char>(phrase.back()))) phrase.remove_suffix(1u);
    if (phrase.empty()) return false;

    std::string lookup_key;
    if (phrase.front() == '!') {
        lookup_key = formats::to_lower_ascii(phrase.substr(1u));
    } else {
        lookup_key = formats::to_lower_ascii(phrase);
    }

    const auto it = sentences_map_.find(lookup_key);
    const std::vector<SentenceToken> inline_toks =
        (it == sentences_map_.end() && phrase.front() != '!')
            ? parse_goldsrc_sentence_tokens(phrase)
            : std::vector<SentenceToken>{};
    const auto& src_toks = (it != sentences_map_.end()) ? it->second : inline_toks;
    if (src_toks.empty()) return false;

    for (const auto& tk : src_toks) {
        if (sentence_queue_.size() >= 96u) break;
        QueuedVoiceClip q{};
        q.clip_path = tk.clip_path;
        q.position_yup = pos_yup;
        q.volume = std::clamp(volume * tk.volume, 0.0f, 1.5f);
        q.pitch = tk.pitch;
        q.start_frac = tk.start_frac;
        q.end_frac = tk.end_frac;
        q.time_compress = tk.time_compress;
        q.pause_after_s = tk.pause_after_s;
        q.pause_only = tk.pause_only;
        q.spatial = spatial;
        q.entity_id = entity_id;
        sentence_queue_.push_back(std::move(q));
    }
    return true;
}

// =============================================================================
// 2. VGUI2 Options Dialog, MOTD Briefing, CS Class Select & CS Radio Menus
// =============================================================================

void Engine::open_options_dialog(int initial_tab) {
    create_server_dialog_.visible = false;
    server_browser_dialog_.visible = false;
    motd_dialog_.visible = false;

    auto& od = options_dialog_;
    od.visible = true;
    od.is_cstrike = (mod_manifest_.kind == formats::ModKind::CounterStrike);
    od.active_tab = std::clamp(initial_tab, 0, 5);
    od.selected_row = 0;
    od.focused_field = 0;
    od.scroll_offset = 0;
    od.open_dropdown_row = -1;
    od.dragging_slider_row = -1;
    od.capturing_bind_row = -1;

    od.master_volume = std::clamp(console_.get_float("volume", 0.80f), 0.0f, 1.0f);
    od.mp3_volume = std::clamp(console_.get_float("MP3Volume", 0.80f), 0.0f, 1.0f);
    od.room_type = static_cast<u8>(std::clamp(console_.get_int("room_type", 0), 0, 28));
    od.room_type_label = std::string(audio::goldsrc_room_type_name(od.room_type));
    od.footsteps_enabled = console_.get_bool("snd_footsteps", true);
    od.voice_enabled = console_.get_bool("voice_enable", true);
    od.muted = console_.get_bool("snd_mute", false);

    od.rhi_backend = formats::to_lower_ascii(console_.get_string("r_backend", "auto"));
#if defined(_WIN32)
    od.available_rhi_backends = {"auto", "dx12", "vulkan"};
#elif defined(__APPLE__)
    od.available_rhi_backends = {"auto", "metal", "vulkan"};
#else
    od.available_rhi_backends = {"auto", "vulkan"};
#endif
    {
        const auto parsed = rhi::parse_backend_type(od.rhi_backend);
        const bool is_auto = (!parsed.has_value() || *parsed == rhi::BackendType::Auto || *parsed == rhi::BackendType::Null);
        od.rhi_restart_pending = !is_auto && (*parsed != active_graphics_backend());
    }
    od.gamma = std::clamp(console_.get_float("gamma", 2.5f), 1.8f, 3.2f);
    od.brightness = std::clamp(console_.get_float("brightness", 0.0f), 0.0f, 2.0f);
    od.fov_deg = std::clamp(static_cast<int>(std::lround(console_.get_float("default_fov", 90.0f))), 60, 130);
    od.vsync = console_.get_bool("gl_vsync", false);
    od.linear_filter = console_.get_bool("r_texture_filter", true);
    od.dynamic_lights = console_.get_bool("r_dynamic", true);
    od.map_fog = console_.get_bool("gl_fog", true);

    od.sensitivity = std::clamp(console_.get_float("sensitivity", 1.0f), 0.1f, 20.0f);
    od.invert_mouse_y = console_.get_bool("m_invert_y", false);
    od.dynamic_crosshair = console_.get_bool("cl_dynamiccrosshair", true);
    od.crosshair_size = console_.get_string("cl_crosshair_size", "auto");
    od.crosshair_color = console_.get_string("cl_crosshair_color", "50 250 50");
    od.crosshair_translucent = console_.get_bool("cl_crosshair_translucent", true);
    od.hl1_shift_mode = std::clamp(console_.get_int("cl_hl1_shift_mode", 0), 0, 2);

    od.player_name = console_.get_string("name", "Freeman");
    od.right_hand = console_.get_bool("cl_righthand", true);
    od.fast_switch = console_.get_bool("hud_fastswitch", true);
    od.show_fps = console_.get_bool("cl_showfps", false);
    od.net_graph = std::clamp(console_.get_int("net_graph", 0), 0, 3);
    od.max_decals = std::clamp(console_.get_int("r_decals", 256), 0, 512);

    od.rt_options.load_from_console(console_);
    od.rt_caps = build_rt_ui_caps(device_.get());
    sync_options_keybinds();
}

void Engine::sync_options_keybinds() {
    struct ActionDef { const char* label; const char* cmd; };
    static constexpr std::array<ActionDef, 22> kActions = {{
        {"Move Forward",            "+forward"},
        {"Move Backward",           "+back"},
        {"Strafe Left",             "+moveleft"},
        {"Strafe Right",            "+moveright"},
        {"Jump",                    "+jump"},
        {"Crouch / Duck",           "+duck"},
        {"Walk / Sprint Modifier",  "+speed"},
        {"Primary Fire",            "+attack"},
        {"Secondary Fire / Zoom",   "+attack2"},
        {"Reload Weapon",           "+reload"},
        {"Use / Interact",          "+use"},
        {"Flashlight",              "impulse 100"},
        {"Spraypaint Logo",         "impulse 201"},
        {"Push-to-Talk Voice",      "+voicerecord"},
        {"Previous Weapon",         "invprev"},
        {"Next Weapon",             "invnext"},
        {"Last Used Weapon",        "lastinv"},
        {"Drop Active Weapon",      "drop"},
        {"Buy Menu (CS 1.6)",       "buy"},
        {"Choose Team (CS 1.6)",    "chooseteam"},
        {"Scoreboard",              "+showscores"},
        {"Console",                 "toggleconsole"}
    }};
    auto format_key_cap = [](std::string_view k) -> std::string {
        if (k.empty()) return "Unbound";
        if (k == "`") return "^ / ~";
        if (k == "mouse1") return "Mouse 1";
        if (k == "mouse2") return "Mouse 2";
        if (k == "mouse3") return "Mouse 3";
        if (k == "mouse4") return "Mouse 4";
        if (k == "mouse5") return "Mouse 5";
        if (k == "mwheelup") return "Wheel Up";
        if (k == "mwheeldown") return "Wheel Down";
        if (k == "space") return "Space";
        if (k == "ctrl") return "Ctrl";
        if (k == "shift") return "Shift";
        if (k == "alt") return "Alt";
        if (k == "tab") return "Tab";
        if (k == "enter") return "Enter";
        if (k == "uparrow") return "Up Arrow";
        if (k == "downarrow") return "Down Arrow";
        if (k == "leftarrow") return "Left Arrow";
        if (k == "rightarrow") return "Right Arrow";
        std::string up(k);
        for (char& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return up;
    };

    auto& out = options_dialog_.keybinds;
    out.clear();
    out.reserve(kActions.size());
    for (const auto& act : kActions) {
        std::string best_key;
        for (const auto& [k, cmd] : key_binds_) {
            if (cmd == act.cmd) {
                // Prefer primary WASD/Mouse1 over secondary arrow/Enter aliases
                if (best_key.empty() ||
                    (best_key.find("arrow") != std::string::npos && k.find("arrow") == std::string::npos) ||
                    (best_key == "enter" && k == "mouse1") ||
                    (best_key == "c" && k == "ctrl")) {
                    best_key = k;
                }
            }
        }
        out.push_back(ui::KeybindEntry{act.label, act.cmd, format_key_cap(best_key)});
    }
}

void Engine::set_options_dialog_slider(int row_idx, f32 norm) noexcept {
    auto& od = options_dialog_;
    const f32 t = std::clamp(norm, 0.0f, 1.0f);
    od.selected_row = row_idx;
    od.focused_field = 0;
    if (od.active_tab == 0) {
        if (row_idx == 0) od.master_volume = std::round(t * 100.0f) * 0.01f;
        else if (row_idx == 1) od.mp3_volume = std::round(t * 100.0f) * 0.01f;
    } else if (od.active_tab == 1) {
        if (row_idx == 1) od.gamma = std::round((1.8f + t * 1.4f) * 20.0f) / 20.0f;
        else if (row_idx == 2) od.brightness = std::round((t * 2.0f) * 20.0f) / 20.0f;
        else if (row_idx == 3) od.fov_deg = std::clamp(static_cast<int>(std::lround(60.0f + t * 70.0f)), 60, 130);
    } else if (od.active_tab == 2) {
        if (row_idx == 0) od.sensitivity = std::round((0.1f + t * 19.9f) * 20.0f) / 20.0f;
    } else if (od.active_tab == 3) {
        if (row_idx == 5) od.max_decals = std::clamp(static_cast<int>(std::lround(t * 512.0f / 16.0f)) * 16, 0, 512);
    }
}

void Engine::select_options_dialog_dropdown_item(int row_idx, int option_idx) {
    auto& od = options_dialog_;
    if (option_idx < 0) return;
    od.selected_row = row_idx;
    if (od.active_tab == 0 && row_idx == 2) {
        static constexpr std::array<u8, 8> kPresetRoomIds = {0, 2, 5, 8, 14, 17, 20, 23};
        if (static_cast<std::size_t>(option_idx) < kPresetRoomIds.size()) {
            od.room_type = kPresetRoomIds[static_cast<std::size_t>(option_idx)];
            od.room_type_label = std::string(audio::goldsrc_room_type_name(od.room_type));
        }
    } else if (od.active_tab == 1 && row_idx == 0) {
        if (static_cast<std::size_t>(option_idx) < od.available_rhi_backends.size()) {
            od.rhi_backend = od.available_rhi_backends[static_cast<std::size_t>(option_idx)];
            const auto parsed = rhi::parse_backend_type(od.rhi_backend);
            const bool is_auto = (!parsed.has_value() || *parsed == rhi::BackendType::Auto || *parsed == rhi::BackendType::Null);
            od.rhi_restart_pending = !is_auto && (*parsed != active_graphics_backend());
        }
    } else if (od.active_tab == 2) {
        if (row_idx == 3) {
            static constexpr std::array<const char*, 4> kSizes = {"auto", "small", "medium", "large"};
            if (option_idx < 4) od.crosshair_size = kSizes[static_cast<std::size_t>(option_idx)];
        } else if (row_idx == 4) {
            static constexpr std::array<const char*, 5> kColors = {
                "50 250 50", "250 50 50", "50 180 250", "250 250 50", "250 250 250"
            };
            if (option_idx < 5) od.crosshair_color = kColors[static_cast<std::size_t>(option_idx)];
        } else if (row_idx == 6 && option_idx < 3) {
            od.hl1_shift_mode = option_idx;
        }
    } else if (od.active_tab == 3 && row_idx == 4 && option_idx < 4) {
        od.net_graph = option_idx;
    } else if (od.active_tab == 4 && row_idx == 6) {
        // Select RT effects bundle preset directly
        if (rt_caps_can_trace(od.rt_caps) && od.rt_options.state().rt_mode > 0 && option_idx < 5) {
            auto& st = od.rt_options.mutable_state();
            // Reset to preset 0 then step to option_idx
            st.rt_shadows = st.rt_reflections = st.rt_ao = st.rt_gi = st.rt_emissive = true;
            if (option_idx > 0) {
                (void)ui::cycle_rt_features_preset(st, option_idx, od.rt_caps);
            }
        }
    }
    play_ui_sound(true);
}

void Engine::apply_options_dialog_to_cvars() {
    auto& od = options_dialog_;
    auto set_f2 = [&](std::string_view name, f32 v) {
        char b[32];
        std::snprintf(b, sizeof(b), "%.2f", v);
        console_.set_cvar(name, b);
    };

    set_f2("volume", od.master_volume);
    set_f2("MP3Volume", od.mp3_volume);
    console_.set_cvar("room_type", std::to_string(od.room_type));
    console_.set_cvar("snd_footsteps", od.footsteps_enabled ? "1" : "0");
    console_.set_cvar("voice_enable", od.voice_enabled ? "1" : "0");
    console_.set_cvar("snd_mute", od.muted ? "1" : "0");

    if (!od.rhi_backend.empty()) {
        console_.set_cvar("r_backend", od.rhi_backend);
        const auto parsed = rhi::parse_backend_type(od.rhi_backend);
        const bool is_auto = (!parsed.has_value() || *parsed == rhi::BackendType::Auto || *parsed == rhi::BackendType::Null);
        od.rhi_restart_pending = !is_auto && (*parsed != active_graphics_backend());
    }
    set_f2("gamma", od.gamma);
    set_f2("brightness", od.brightness);
    console_.set_cvar("default_fov", std::to_string(od.fov_deg));
    console_.set_cvar("gl_vsync", od.vsync ? "1" : "0");
    console_.set_cvar("r_texture_filter", od.linear_filter ? "1" : "0");
    console_.set_cvar("r_dynamic", od.dynamic_lights ? "1" : "0");
    console_.set_cvar("gl_fog", od.map_fog ? "1" : "0");

    set_f2("sensitivity", od.sensitivity);
    console_.set_cvar("m_invert_y", od.invert_mouse_y ? "1" : "0");
    console_.set_cvar("cl_dynamiccrosshair", od.dynamic_crosshair ? "1" : "0");
    console_.set_cvar("cl_crosshair_size", od.crosshair_size);
    console_.set_cvar("cl_crosshair_color", od.crosshair_color);
    console_.set_cvar("cl_crosshair_translucent", od.crosshair_translucent ? "1" : "0");
    console_.set_cvar("cl_hl1_shift_mode", std::to_string(std::clamp(od.hl1_shift_mode, 0, 2)));

    if (!od.player_name.empty()) {
        console_.set_cvar("name", od.player_name);
    }
    console_.set_cvar("cl_righthand", od.right_hand ? "1" : "0");
    console_.set_cvar("hud_fastswitch", od.fast_switch ? "1" : "0");
    if (od.fast_switch) cancel_fastswitch_preview();
    console_.set_cvar("cl_showfps", od.show_fps ? "1" : "0");
    console_.set_cvar("net_graph", std::to_string(od.net_graph));
    console_.set_cvar("r_decals", std::to_string(od.max_decals));

    (void)od.rt_options.apply_to_console(console_);
    if (device_) {
        const auto& rs = od.rt_options.state();
        rhi::RayTracingConfig rt_cfg{};
        rt_cfg.mode             = static_cast<rhi::RayTracingMode>(std::clamp(rs.rt_mode, 0, 2));
        rt_cfg.debug_view       = static_cast<rhi::RayTracingDebugView>(std::clamp(rs.rt_debug, 0, 10));
        rt_cfg.shadows          = rs.rt_shadows;
        rt_cfg.reflections      = rs.rt_reflections;
        rt_cfg.ao               = rs.rt_ao;
        rt_cfg.gi               = rs.rt_gi;
        rt_cfg.emissive         = rs.rt_emissive;
        rt_cfg.denoiser         = rhi::parse_rt_denoiser_backend(rs.rt_denoiser);
        rt_cfg.upscaler         = rhi::parse_upscaler_backend(rs.upscaler);
        rt_cfg.upscaler_quality = rhi::parse_upscaler_quality(rs.upscaler_quality);
        rt_cfg.frame_gen        = rhi::parse_frame_gen_mode(rs.frame_gen);
        rt_cfg.low_latency      = rhi::parse_low_latency_mode(rs.reflex);
        device_->set_ray_tracing_config(rt_cfg);
        od.rt_caps = build_rt_ui_caps(device_.get());
    }
}

void Engine::adjust_options_dialog_row(int row_idx, int delta) {
    if (delta == 0) return;
    auto& od = options_dialog_;
    od.selected_row = row_idx;
    od.focused_field = 0;

    if (od.active_tab == 0) {
        switch (row_idx) {
            case 0: od.master_volume = std::clamp(od.master_volume + 0.05f * static_cast<f32>(delta), 0.0f, 1.0f); break;
            case 1: od.mp3_volume = std::clamp(od.mp3_volume + 0.05f * static_cast<f32>(delta), 0.0f, 1.0f); break;
            case 2: {
                const int next = (static_cast<int>(od.room_type) + delta + 29) % 29;
                od.room_type = static_cast<u8>(next);
                od.room_type_label = std::string(audio::goldsrc_room_type_name(od.room_type));
                break;
            }
            case 3: od.footsteps_enabled = !od.footsteps_enabled; break;
            case 4: od.voice_enabled = !od.voice_enabled; break;
            case 5: od.muted = !od.muted; break;
            default: break;
        }
    } else if (od.active_tab == 1) {
        switch (row_idx) {
            case 0: {
                if (!od.available_rhi_backends.empty()) {
                    const int count = static_cast<int>(od.available_rhi_backends.size());
                    int cur = 0;
                    for (int i = 0; i < count; ++i) {
                        if (od.available_rhi_backends[static_cast<std::size_t>(i)] == od.rhi_backend) {
                            cur = i;
                            break;
                        }
                    }
                    const int next = ((cur + delta) % count + count) % count;
                    od.rhi_backend = od.available_rhi_backends[static_cast<std::size_t>(next)];
                    const auto parsed = rhi::parse_backend_type(od.rhi_backend);
                    const bool is_auto = (!parsed.has_value() || *parsed == rhi::BackendType::Auto || *parsed == rhi::BackendType::Null);
                    od.rhi_restart_pending = !is_auto && (*parsed != active_graphics_backend());
                }
                break;
            }
            case 1: od.gamma = std::clamp(od.gamma + 0.10f * static_cast<f32>(delta), 1.8f, 3.2f); break;
            case 2: od.brightness = std::clamp(od.brightness + 0.10f * static_cast<f32>(delta), 0.0f, 2.0f); break;
            case 3: od.fov_deg = std::clamp(od.fov_deg + 5 * delta, 60, 130); break;
            case 4: od.vsync = !od.vsync; break;
            case 5: od.linear_filter = !od.linear_filter; break;
            case 6: od.dynamic_lights = !od.dynamic_lights; break;
            case 7: od.map_fog = !od.map_fog; break;
            default: break;
        }
    } else if (od.active_tab == 2) {
        switch (row_idx) {
            case 0: od.sensitivity = std::clamp(od.sensitivity + 0.15f * static_cast<f32>(delta), 0.1f, 20.0f); break;
            case 1: od.invert_mouse_y = !od.invert_mouse_y; break;
            case 2: od.dynamic_crosshair = !od.dynamic_crosshair; break;
            case 3: {
                static constexpr std::array<const char*, 4> kSizes = {"auto", "small", "medium", "large"};
                int cur = 0;
                const std::string cur_l = formats::to_lower_ascii(od.crosshair_size);
                for (int i = 0; i < 4; ++i) {
                    if (cur_l == kSizes[static_cast<std::size_t>(i)]) { cur = i; break; }
                }
                od.crosshair_size = kSizes[static_cast<std::size_t>((cur + delta + 4) % 4)];
                break;
            }
            case 4: {
                static constexpr std::array<const char*, 5> kColors = {
                    "50 250 50", "250 50 50", "50 180 250", "250 250 50", "250 250 250"
                };
                int cur = 0;
                for (int i = 0; i < 5; ++i) {
                    if (od.crosshair_color == kColors[static_cast<std::size_t>(i)]) { cur = i; break; }
                }
                od.crosshair_color = kColors[static_cast<std::size_t>((cur + delta + 5) % 5)];
                break;
            }
            case 5: od.crosshair_translucent = !od.crosshair_translucent; break;
            case 6: od.hl1_shift_mode = (od.hl1_shift_mode + delta + 3) % 3; break;
            default: break;
        }
    } else if (od.active_tab == 3) {
        switch (row_idx) {
            case 0: od.focused_field = 1; break;
            case 1: od.right_hand = !od.right_hand; break;
            case 2: od.fast_switch = !od.fast_switch; break;
            case 3: od.show_fps = !od.show_fps; break;
            case 4: od.net_graph = (od.net_graph + delta + 4) % 4; break;
            case 5: od.max_decals = std::clamp(od.max_decals + 32 * delta, 0, 512); break;
            default: break;
        }
    } else if (od.active_tab == 4) {
        bool changed = false;
        switch (row_idx) {
            case 0: changed = od.rt_options.cycle_rt_option_row(ui::RtOptionRowId::RtMode, delta, od.rt_caps); break;
            case 1: changed = od.rt_options.cycle_rt_option_row(ui::RtOptionRowId::RtDenoiser, delta, od.rt_caps); break;
            case 2: changed = od.rt_options.cycle_rt_option_row(ui::RtOptionRowId::Upscaler, delta, od.rt_caps); break;
            case 3: changed = od.rt_options.cycle_rt_option_row(ui::RtOptionRowId::UpscalerQuality, delta, od.rt_caps); break;
            case 4: changed = od.rt_options.cycle_rt_option_row(ui::RtOptionRowId::FrameGen, delta, od.rt_caps); break;
            case 5: changed = od.rt_options.cycle_rt_option_row(ui::RtOptionRowId::Reflex, delta, od.rt_caps); break;
            case 6: changed = ui::cycle_rt_features_preset(od.rt_options.mutable_state(), delta, od.rt_caps); break;
            case 7: changed = od.rt_options.cycle_rt_option_row(ui::RtOptionRowId::RtDebugView, delta, od.rt_caps); break;
            default: break;
        }
        play_ui_sound(changed);
        return;
    }
    play_ui_sound(true);
}

void Engine::load_map_motd(std::string_view map_stem) {
    motd_dialog_.lines.clear();
    motd_dialog_.scroll_offset = 0;
    motd_dialog_.visible = false;

    std::string stem = formats::to_lower_ascii(map_stem);
    if (stem.ends_with(".bsp")) stem.erase(stem.size() - 4u);

    std::vector<u8> raw;
    std::string source_title;
    if (!stem.empty()) {
        const std::string map_txt = "maps/" + stem + ".txt";
        if (auto mb = read_registered_asset(map_txt); mb && !mb->empty()) {
            raw = std::move(*mb);
            source_title = "MAP BRIEFING - " + formats::to_lower_ascii(stem);
        }
    }
    if (raw.empty()) {
        const std::string motd_file = console_.get_string("motdfile", "motd.txt");
        if (auto mb = read_registered_asset(motd_file); mb && !mb->empty()) {
            raw = std::move(*mb);
            source_title = console_.get_string("hostname", "SERVER BRIEFING");
        }
    }

    if (raw.empty()) {
        motd_dialog_.title = console_.get_string("hostname", "GOLDSRC REBORN");
        return;
    }

    motd_dialog_.title = source_title;
    const std::string plain = strip_motd_html_to_text(
        std::string_view(reinterpret_cast<const char*>(raw.data()), raw.size())
    );
    std::istringstream ss(plain);
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // Skip excessive leading blank lines
        if (motd_dialog_.lines.empty() && line.empty()) continue;
        motd_dialog_.lines.push_back(std::move(line));
        if (motd_dialog_.lines.size() >= 256u) break;
    }
}

void Engine::open_motd_dialog() {
    create_server_dialog_.visible = false;
    server_browser_dialog_.visible = false;
    options_dialog_.visible = false;

    if (motd_dialog_.lines.empty() && has_world_) {
        load_map_motd(world_info_.map_name);
    }
    if (motd_dialog_.lines.empty()) {
        motd_dialog_.title = console_.get_string("hostname", "GOLDSRC REBORN");
        motd_dialog_.lines = {
            "Welcome to " + motd_dialog_.title,
            "Map: " + (world_info_.map_name.empty() ? std::string("(none)") : world_info_.map_name),
            "Mod: " + mod_manifest_.game_title + " (" + mod_manifest_.mod_dir_name + ")"
        };
    }
    motd_dialog_.scroll_offset = 0;
    motd_dialog_.visible = true;
}

void Engine::open_class_menu() noexcept {
    if (mod_manifest_.kind != formats::ModKind::CounterStrike || cs_spectating_) {
        class_menu_open_ = false;
        return;
    }
    buy_menu_open_ = false;
    team_menu_open_ = false;
    radio_menu_page_ = 0;
    class_menu_open_ = true;
    class_menu_selected_ = 0;
}

void Engine::class_menu_move(int delta) noexcept {
    if (!class_menu_open_) return;
    class_menu_selected_ = (class_menu_selected_ + delta + 5) % 5;
}

void Engine::class_menu_select(int option) {
    if (!class_menu_open_ && mod_manifest_.kind != formats::ModKind::CounterStrike) return;
    class_menu_open_ = false;
    int pick = option;
    if (pick == 0 || pick == 5) {
        spread_rng_ = spread_rng_ * 1664525u + 1013904223u;
        pick = 1 + static_cast<int>((spread_rng_ >> 16) & 3u);
    }
    if (pick < 1 || pick > 4) return;
    cs_player_class_ = static_cast<u8>(pick);
    const std::string_view mdl = ui::cs_class_model_name(cs_player_team_, pick);
    console_.set_cvar("cl_model", mdl);
    remote_player_mdl_dirty_ = true;
    play_ui_sound(true);
}

void Engine::toggle_radio_menu(int page) noexcept {
    if (mod_manifest_.kind != formats::ModKind::CounterStrike || player_dead_ || cs_spectating_) {
        radio_menu_page_ = 0;
        return;
    }
    if (page < 1 || page > 3) {
        radio_menu_page_ = 0;
        return;
    }
    buy_menu_open_ = false;
    team_menu_open_ = false;
    class_menu_open_ = false;
    if (radio_menu_page_ == page) {
        radio_menu_page_ = 0;
    } else {
        radio_menu_page_ = page;
        radio_menu_selected_ = 0;
    }
}

void Engine::radio_menu_move(int delta) noexcept {
    const auto items = ui::cs_radio_menu_items(radio_menu_page_);
    if (items.empty()) return;
    const int n = static_cast<int>(items.size());
    radio_menu_selected_ = (radio_menu_selected_ + delta + n) % n;
}

bool Engine::radio_menu_select(int num) {
    if (radio_menu_page_ < 1 || radio_menu_page_ > 3) return false;
    const int page = radio_menu_page_;
    if (num == 0) {
        radio_menu_page_ = 0;
        return true;
    }
    const auto items = ui::cs_radio_menu_items(page);
    if (num < 1 || static_cast<std::size_t>(num) > items.size()) {
        return false;
    }
    radio_menu_page_ = 0;
    if (player_dead_ || cs_spectating_) return false;

    const auto& item = items[static_cast<std::size_t>(num - 1)];
    audio::SoundPlayDesc rdesc{};
    rdesc.clip_name = std::string(item.wav_path);
    rdesc.spatial = false;
    rdesc.volume = 0.82f;
    rdesc.pitch = 1.0f;
    rdesc.entity_id = 1;
    rdesc.channel = audio::kChanVoice;
    if (play_sound_auto(rdesc) == 0u) {
        play_ui_sound(true);
    }

    const std::string pname = console_.get_string("name", "Player");
    const std::string line = "[RADIO] " + pname + ": " + std::string(item.chat_text);
    chat_lines_.push_back(line);
    if (chat_lines_.size() > 32u) chat_lines_.erase(chat_lines_.begin());
    console_.print(line);

    if (net_client_.is_connected()) {
        send_chat_message(std::string("(RADIO) ") + std::string(item.chat_text), true);
    } else if (!cs_match_.bots().empty()) {
        const std::string bot_reply = cs_match_.apply_player_radio_command(
            cs_player_team_, player_.origin_goldsrc(), page, num
        );
        if (!bot_reply.empty()) {
            const std::string ack = "[RADIO] " + bot_reply + ": Affirmative.";
            chat_lines_.push_back(ack);
            if (chat_lines_.size() > 32u) chat_lines_.erase(chat_lines_.begin());
        }
    }
    return true;
}

// =============================================================================
// 3. `hud_fastswitch 0/1` Weapon Bucket Preview & Crosshair CVars
// =============================================================================

std::vector<u32> Engine::collect_bucket_entries(u8 slot_1_to_5) const {
    std::vector<u32> out;
    if (slot_1_to_5 < 1u || slot_1_to_5 > 5u) return out;
    if (mod_arsenal_.is_active()) {
        for (u32 idx : mod_arsenal_.owned_weapons()) {
            if (idx < mod_arsenal_.catalog().size() &&
                mod_arsenal_.catalog()[idx].hud_slot == slot_1_to_5) {
                out.push_back(idx);
            }
        }
    } else {
        for (u32 wi = 0; wi < static_cast<u32>(world::WeaponId::Count); ++wi) {
            const auto wid = static_cast<world::WeaponId>(wi);
            if (weapons_.slot(wid).owned && world::weapon_spec(wid).hud_slot == slot_1_to_5) {
                out.push_back(wi);
            }
        }
    }
    return out;
}

void Engine::handle_fastswitch_slot_key(u8 slot_num) {
    if (slot_num < 1u || slot_num > 5u) return;
    const auto entries = collect_bucket_entries(slot_num);
    if (console_.get_bool("hud_fastswitch", true)) {
        cancel_fastswitch_preview();
        // Original GoldSrc hud_fastswitch 1: single-item bucket switches immediately with no HUD popup;
        // multi-weapon bucket (e.g. HL1 slot 3 MP5/Shotgun/Crossbow or CS multiple grenades) cycles & flashes HUD.
        if (entries.size() > 1u) {
            weapon_hud_flash_timer_ = 1.65f;
        } else {
            weapon_hud_flash_timer_ = 0.0f;
        }
        select_weapon_slot(slot_num);
        return;
    }

    if (entries.empty()) return;

    const int b = static_cast<int>(slot_num - 1u);
    if (fastswitch_preview_open_ && fastswitch_bucket_ == b) {
        fastswitch_item_ = (fastswitch_item_ + 1) % static_cast<int>(entries.size());
    } else {
        fastswitch_preview_open_ = true;
        fastswitch_bucket_ = b;
        fastswitch_item_ = 0;
    }
    fastswitch_timer_ = 3.5f;
    if (play_sound_auto({"common/wpn_moveselect.wav", {}, false, 0.65f, 1.0f}) == 0u) {
        play_ui_sound(false);
    }
}

void Engine::cycle_fastswitch_preview(int direction) {
    if (direction == 0) return;
    if (console_.get_bool("hud_fastswitch", true)) {
        cancel_fastswitch_preview();
        weapon_hud_flash_timer_ = 1.45f;
        cycle_weapon(direction);
        return;
    }

    struct Pair { int b; int i; };
    std::vector<Pair> flat;
    int cur_flat = -1;
    for (u8 s = 1; s <= 5; ++s) {
        const auto entries = collect_bucket_entries(s);
        for (std::size_t ii = 0; ii < entries.size(); ++ii) {
            const int b = static_cast<int>(s - 1u);
            if (fastswitch_preview_open_) {
                if (b == fastswitch_bucket_ && static_cast<int>(ii) == fastswitch_item_) {
                    cur_flat = static_cast<int>(flat.size());
                }
            } else if (mod_arsenal_.is_active()) {
                if (entries[ii] == mod_arsenal_.active_index()) cur_flat = static_cast<int>(flat.size());
            } else {
                if (entries[ii] == static_cast<u32>(weapons_.active_weapon())) cur_flat = static_cast<int>(flat.size());
            }
            flat.push_back({b, static_cast<int>(ii)});
        }
    }
    if (flat.empty()) return;
    const int n = static_cast<int>(flat.size());
    const int step = (direction > 0) ? 1 : -1;
    const int next = (cur_flat < 0) ? 0 : ((cur_flat + step + n) % n);
    fastswitch_preview_open_ = true;
    fastswitch_bucket_ = flat[static_cast<std::size_t>(next)].b;
    fastswitch_item_   = flat[static_cast<std::size_t>(next)].i;
    fastswitch_timer_  = 3.5f;
    if (play_sound_auto({"common/wpn_moveselect.wav", {}, false, 0.65f, 1.0f}) == 0u) {
        play_ui_sound(false);
    }
}

bool Engine::confirm_fastswitch_preview() {
    if (!fastswitch_preview_open_ || fastswitch_bucket_ < 0 || fastswitch_bucket_ >= 5) {
        return false;
    }
    const u8 slot_num = static_cast<u8>(fastswitch_bucket_ + 1);
    const auto entries = collect_bucket_entries(slot_num);
    fastswitch_preview_open_ = false;
    fastswitch_timer_ = 0.0f;
    if (entries.empty()) return false;

    const std::size_t pick_idx = static_cast<std::size_t>(
        std::clamp(fastswitch_item_, 0, static_cast<int>(entries.size()) - 1)
    );
    const u32 target = entries[pick_idx];
    stop_weapon_loop_sounds(false);
    if (mod_arsenal_.is_active()) {
        (void)mod_arsenal_.select_by_index(target);
    } else {
        weapons_.select_weapon(static_cast<world::WeaponId>(target));
    }
    upload_active_viewmodel();
    if (play_sound_auto({"common/wpn_hudon.wav", {}, false, 0.68f, 1.0f}) == 0u) {
        play_ui_sound(true);
    }
    return true;
}

void Engine::cancel_fastswitch_preview() noexcept {
    fastswitch_preview_open_ = false;
    fastswitch_bucket_ = -1;
    fastswitch_item_ = -1;
    fastswitch_timer_ = 0.0f;
}

void Engine::populate_crosshair_and_menu_hud(ui::HudStatusState& st) const {
    st.class_menu_open = class_menu_open_;
    st.class_menu_selected = class_menu_selected_;
    st.radio_menu_page = radio_menu_page_;
    st.radio_menu_selected = radio_menu_selected_;
    st.weapon_bucket_preview_open = fastswitch_preview_open_;
    st.preview_weapon_bucket = fastswitch_bucket_;
    st.preview_weapon_item = fastswitch_item_;
    st.show_weapon_buckets = fastswitch_preview_open_ || (weapon_hud_flash_timer_ > 0.0f);
    if (fastswitch_preview_open_) {
        st.weapon_buckets_alpha = std::clamp(fastswitch_timer_ / 0.45f, 0.0f, 1.0f);
    } else if (weapon_hud_flash_timer_ > 0.0f) {
        st.weapon_buckets_alpha = std::clamp(weapon_hud_flash_timer_ / 0.40f, 0.0f, 1.0f);
    } else {
        st.weapon_buckets_alpha = 0.0f;
    }
    st.hud_scale_override = console_.get_float("hud_scale", 0.0f);

    st.crosshair_a = console_.get_bool("cl_crosshair_translucent", true) ? 0.72f : 0.98f;
    const std::string sz = formats::to_lower_ascii(console_.get_string("cl_crosshair_size", "auto"));
    if (sz == "small" || sz == "1") st.crosshair_arm_scale = 0.65f;
    else if (sz == "medium" || sz == "2") st.crosshair_arm_scale = 1.00f;
    else if (sz == "large" || sz == "3") st.crosshair_arm_scale = 1.45f;
    else st.crosshair_arm_scale = 1.00f;

    const std::string col_str = console_.get_string("cl_crosshair_color", "");
    if (!col_str.empty()) {
        int r = -1, g = -1, b = -1;
        std::istringstream css(col_str);
        if ((css >> r >> g >> b) && (st.is_cstrike || col_str != "50 250 50")) {
            st.has_custom_crosshair_color = true;
            st.crosshair_r = std::clamp(static_cast<f32>(r) / 255.0f, 0.0f, 1.0f);
            st.crosshair_g = std::clamp(static_cast<f32>(g) / 255.0f, 0.0f, 1.0f);
            st.crosshair_b = std::clamp(static_cast<f32>(b) / 255.0f, 0.0f, 1.0f);
        }
    }
}

// =============================================================================
// 4. Console Scrollback, Argument Tab-Completion & Batch 5 Commands
// =============================================================================

void Engine::console_scroll(int delta_lines) noexcept {
    const auto hist = console_.history();
    const int max_s = static_cast<int>(hist.size());
    console_scroll_offset_ = std::clamp(console_scroll_offset_ + delta_lines, 0, std::max(0, max_s - 1));
}

std::vector<std::string> Engine::collect_console_argument_candidates(
    std::string_view cmd_lower,
    std::string_view arg_prefix
) const {
    std::vector<std::string> cands;
    const std::string pref_l = formats::to_lower_ascii(arg_prefix);

    auto push_if_match = [&](std::string item) {
        const std::string il = formats::to_lower_ascii(item);
        if (il.starts_with(pref_l)) {
            if (std::find(cands.begin(), cands.end(), il) == cands.end()) {
                cands.push_back(il);
            }
        }
    };

    if (cmd_lower == "map" || cmd_lower == "changelevel") {
        for (const auto& mp : discovered_maps_) {
            push_if_match(mp.stem().string());
        }
        for (const auto& vp : vfs_.list_files("maps", ".bsp", false)) {
            std::string stem = vp;
            if (stem.starts_with("maps/")) stem.erase(0, 5);
            if (stem.ends_with(".bsp")) stem.erase(stem.size() - 4);
            push_if_match(std::move(stem));
        }
    } else if (cmd_lower == "exec") {
        for (const auto& vp : vfs_.list_files("", ".cfg", false)) {
            push_if_match(vp);
        }
    } else if (cmd_lower == "mp3") {
        for (const char* sub : {"play", "loop", "stop", "pause", "resume"}) {
            push_if_match(sub);
        }
    } else if (cmd_lower == "mp3_file") {
        for (const auto& vp : vfs_.list_files("media", ".mp3", true)) {
            push_if_match(vp);
        }
        for (const auto& vp : vfs_.list_files("sound", ".mp3", true)) {
            push_if_match(vp);
        }
    }

    std::sort(cands.begin(), cands.end());
    return cands;
}

std::string Engine::compute_console_autocomplete_hint() const {
    if (console_input_.empty()) return {};
    std::size_t first = 0;
    while (first < console_input_.size() && std::isspace(static_cast<unsigned char>(console_input_[first]))) ++first;
    if (first >= console_input_.size()) return {};

    const std::size_t sp = console_input_.find(' ', first);
    if (sp == std::string::npos) {
        const std::string prefix = console_input_.substr(first);
        const auto matches = console_.autocomplete(prefix);
        if (matches.empty()) return {};
        if (matches.size() == 1u) return "-> " + matches.front();
        return "-> " + matches.front() + " (+" + std::to_string(matches.size() - 1u) + ")";
    }

    const std::string cmd_l = formats::to_lower_ascii(std::string_view(console_input_).substr(first, sp - first));
    std::size_t arg_start = sp + 1u;
    while (arg_start < console_input_.size() && console_input_[arg_start] == ' ') ++arg_start;
    const std::string arg_pref = console_input_.substr(arg_start);
    const auto cands = collect_console_argument_candidates(cmd_l, arg_pref);
    if (cands.empty()) return {};
    if (cands.size() == 1u) return "-> " + cmd_l + " " + cands.front();
    return "-> " + cands.front() + " (+" + std::to_string(cands.size() - 1u) + ")";
}

void Engine::register_music_and_menu_commands() {
    using core::FCVAR_ARCHIVE;
    using core::FCVAR_SERVER;

    console_.register_cvar_bounded("room_type", "0", 0.0f, 28.0f, "GoldSrc environmental DSP reverb preset (0..28)");
    console_.register_cvar_bounded("MP3Volume", "0.80", 0.0f, 1.0f, "MP3 / background music playback volume (0.0-1.0)", FCVAR_ARCHIVE);
    console_.register_cvar_bounded("bgmvolume", "1.0", 0.0f, 1.0f, "CD / background music toggle multiplier (0/1)", FCVAR_ARCHIVE);
    console_.register_cvar("motdfile", "motd.txt", "Server MOTD text filename", FCVAR_SERVER);

    console_.set_cvar_change_callback("room_type", [this](const core::CVar& cv, std::string_view) {
        audio_.set_room_type(static_cast<u8>(std::clamp(cv.int_value, 0, 28)));
    });
    console_.set_cvar_change_callback("MP3Volume", [this](const core::CVar& cv, std::string_view) {
        const f32 bgm = console_.get_bool("bgmvolume", true) ? 1.0f : 0.0f;
        audio_.set_music_volume(cv.float_value * bgm);
    });
    console_.set_cvar_change_callback("bgmvolume", [this](const core::CVar& cv, std::string_view) {
        const f32 bgm = (cv.float_value > 0.01f) ? cv.float_value : 0.0f;
        audio_.set_music_volume(console_.get_float("MP3Volume", 0.80f) * bgm);
    });

    auto play_music_track = [this](std::string_view raw_path, bool loop) -> bool {
        std::string clean = normalize_rel_key(raw_path);
        if (clean.empty()) return false;
        std::vector<std::string> cands;
        cands.push_back(clean);
        if (!clean.ends_with(".mp3") && !clean.ends_with(".wav")) {
            cands.push_back(clean + ".mp3");
            cands.push_back(clean + ".wav");
        }
        if (!clean.starts_with("media/") && !clean.starts_with("sound/")) {
            cands.push_back("media/" + clean);
            if (!clean.ends_with(".mp3")) cands.push_back("media/" + clean + ".mp3");
            cands.push_back("sound/" + clean);
            if (!clean.ends_with(".mp3")) cands.push_back("sound/" + clean + ".mp3");
            if (!clean.ends_with(".wav")) cands.push_back("sound/" + clean + ".wav");
        }
        for (const auto& c : cands) {
            if (auto bytes = read_registered_asset(c); bytes && !bytes->empty()) {
                if (audio_.play_music_bytes(*bytes, loop)) {
                    console_.print(std::string(loop ? "Looping track: " : "Playing track: ") + c);
                    return true;
                }
            }
            if (auto hb = read_host_file(c); hb && !hb.value().empty()) {
                if (audio_.play_music_bytes(hb.value(), loop)) {
                    console_.print(std::string(loop ? "Looping track: " : "Playing track: ") + c);
                    return true;
                }
            }
        }
        console_.print("Could not load music track: " + std::string(raw_path));
        return false;
    };

    console_.register_command("mp3", [this, play_music_track](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: mp3 <play|loop|stop|pause|resume> [track.mp3]");
            return;
        }
        const std::string sub = formats::to_lower_ascii(args[1]);
        if (sub == "stop") {
            audio_.stop_music();
        } else if (sub == "pause") {
            audio_.set_music_paused(true);
        } else if (sub == "resume") {
            audio_.set_music_paused(false);
        } else if ((sub == "play" || sub == "loop") && args.size() >= 3) {
            (void)play_music_track(args[2], sub == "loop");
        } else {
            console_.print("Usage: mp3 <play|loop|stop|pause|resume> [track.mp3]");
        }
    }, "Control GoldSrc MP3 soundtrack playback");

    console_.register_command("cd", [this, play_music_track](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: cd <on|off|play|loop|stop|pause|resume> [track#]");
            return;
        }
        const std::string sub = formats::to_lower_ascii(args[1]);
        if (sub == "stop" || sub == "off") {
            audio_.stop_music();
        } else if (sub == "pause") {
            audio_.set_music_paused(true);
        } else if (sub == "resume" || sub == "on") {
            audio_.set_music_paused(false);
        } else if ((sub == "play" || sub == "loop") && args.size() >= 3) {
            const int trk = std::atoi(args[2].c_str());
            // The files of the Steam version, in the order of the tracks on the CD. Track 1 held the game itself.
            static constexpr const char* kTracks[] = {
                "Half-Life01", "Prospero01", "Half-Life12", "Half-Life07", "Half-Life10", "Suspense01", "Suspense03",
                "Half-Life09", "Half-Life02", "Half-Life13", "Half-Life04", "Half-Life15", "Half-Life14", "Half-Life16",
                "Suspense02", "Half-Life03", "Half-Life08", "Prospero02", "Half-Life05", "Prospero04", "Half-Life11",
                "Half-Life06", "Prospero03", "Half-Life17", "Prospero05", "Suspense05", "Suspense07"
            };
            if (trk >= 2 && trk < 2 + static_cast<int>(std::size(kTracks))) {
                (void)play_music_track(std::string("media/") + kTracks[trk - 2] + ".mp3", sub == "loop");
            } else {
                (void)play_music_track(args[2], sub == "loop");
            }
        }
    }, "Emulate Half-Life CD soundtrack playback via media/Half-Life*.mp3");

    auto speak_cb = [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: speak <sentence_or_vox_phrase>");
            return;
        }
        std::string phrase;
        for (std::size_t i = 1; i < args.size(); ++i) {
            if (i > 1) phrase.push_back(' ');
            phrase += args[i];
        }
        (void)enqueue_sentence_or_vox(phrase, player_.eye_position_yup(), 0.90f, false, 1);
    };
    console_.register_command("speak", speak_cb, "Speak a GoldSrc sentences.txt entry or VOX phrase");
    console_.register_command("spk", speak_cb, "Speak a GoldSrc sentences.txt entry or VOX phrase");

    console_.register_command("stopsound", [this](const std::vector<std::string>&) {
        stop_weapon_loop_sounds(false);
        sentence_queue_.clear();
        sentence_wait_timer_ = 0.0f;
        audio_.stop_all();
    }, "Stop all currently playing sound effects");

    console_.register_command("clear", [this](const std::vector<std::string>&) {
        console_.clear_output();
        console_scroll_offset_ = 0;
    }, "Clear the console output log");

    console_.register_command("condump", [this](const std::vector<std::string>& args) {
        std::string fname;
        if (args.size() >= 2 && !args[1].empty()) {
            fname = args[1];
            if (fname.find('.') == std::string::npos) fname += ".txt";
        } else {
            for (int idx = 0; idx < 1000; ++idx) {
                char buf[32];
                std::snprintf(buf, sizeof(buf), "condump%03d.txt", idx);
                if (!vfs_.exists(buf)) {
                    fname = buf;
                    break;
                }
            }
            if (fname.empty()) fname = "condump999.txt";
        }
        std::string dump;
        for (const auto& line : console_.history()) {
            dump += line;
            if (dump.empty() || dump.back() != '\n') dump.push_back('\n');
        }
        const std::span<const u8> bytes(reinterpret_cast<const u8*>(dump.data()), dump.size());
        if (auto wres = vfs_.write_file(fname, bytes); wres) {
            console_.print("Dumped console text to " + fname + ".");
            return;
        }
        std::ofstream ofs(base_path_ / fname, std::ios::binary);
        if (ofs) {
            ofs.write(dump.data(), static_cast<std::streamsize>(dump.size()));
            console_.print("Dumped console text to " + fname + ".");
        } else {
            console_.print("Failed writing console dump: " + fname);
        }
    }, "Dump console history to condumpXXX.txt");

    console_.register_command("motd", [this](const std::vector<std::string>&) {
        open_motd_dialog();
    }, "Open the server / map MOTD briefing window");

    console_.register_command("openoptions", [this](const std::vector<std::string>& args) {
        const int tab = (args.size() >= 2) ? std::atoi(args[1].c_str()) : 0;
        open_options_dialog(tab);
    }, "Open the VGUI2 Multi-Tab Options dialog");

    console_.register_command("joinclass", [this](const std::vector<std::string>& args) {
        if (mod_manifest_.kind != formats::ModKind::CounterStrike) {
            console_.print("joinclass is only available in Counter-Strike.");
            return;
        }
        if (args.size() < 2) {
            open_class_menu();
            return;
        }
        class_menu_select(std::atoi(args[1].c_str()));
    }, "Select Counter-Strike player class appearance (1..4, 5=Auto)");

    console_.register_command("radio1", [this](const std::vector<std::string>&) {
        toggle_radio_menu(1);
    }, "Open Counter-Strike Radio Commands menu (Z)");
    console_.register_command("radio2", [this](const std::vector<std::string>&) {
        toggle_radio_menu(2);
    }, "Open Counter-Strike Group Radio Commands menu (X)");
    console_.register_command("radio3", [this](const std::vector<std::string>&) {
        toggle_radio_menu(3);
    }, "Open Counter-Strike Report Radio Commands menu (C)");

    console_.register_command("menuselect", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) return;
        const int raw = std::atoi(args[1].c_str());
        const int num = (raw == 10) ? 0 : raw;
        if (buy_menu_open_)   { (void)buy_menu_select_number(num); return; }
        if (team_menu_open_)  { team_menu_select(num); return; }
        if (class_menu_open_) { class_menu_select(num); return; }
        if (is_radio_menu_open()) { (void)radio_menu_select(num); return; }
    }, "Select numbered item (1..9, 10=Exit) in the active VGUI/HUD menu");
}

} // namespace gsr::runtime
