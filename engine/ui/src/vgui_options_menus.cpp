#include "gsr/ui/vgui_options_menus.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace gsr::ui {

namespace {

struct Rect {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 w = 0.0f;
    f32 h = 0.0f;
    [[nodiscard]] bool contains(f32 px, f32 py) const noexcept {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

struct OptionsLayout {
    f32 s = 1.0f;
    Rect win{};
    Rect close_btn{};
    std::array<Rect, 5> tabs{};
    Rect body{};
    Rect rt_status_bar{};
    std::array<Rect, 8> row_boxes{};
    std::array<Rect, 8> minus_btns{};
    std::array<Rect, 8> plus_btns{};
    int row_count = 6;
    Rect ok_btn{};
    Rect apply_btn{};
    Rect cancel_btn{};
};

int options_row_count_for_tab(int tab) noexcept {
    switch (tab) {
        case 0: return 6; // Audio
        case 1: return 8; // Video (incl. Graphics API RHI selector)
        case 2: return 6; // Mouse & Crosshair
        case 3: return 6; // Multiplayer & HUD
        case 4: return 8; // Ray Tracing & Upscaling
        default: return 6;
    }
}

OptionsLayout compute_options_layout(const OptionsDialogState& st, f32 sw, f32 sh) noexcept {
    OptionsLayout lo{};
    lo.s = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.55f, 1.80f);
    const f32 s = lo.s;
    const f32 w = std::min(740.0f * s, sw * 0.92f);
    const f32 h = std::min(516.0f * s, sh * 0.90f);
    const f32 x = (sw - w) * 0.5f;
    const f32 y = (sh - h) * 0.5f;
    lo.win = {x, y, w, h};
    lo.close_btn = {x + w - 28.0f * s, y + 6.0f * s, 22.0f * s, 20.0f * s};

    const f32 tab_y = y + 36.0f * s;
    const f32 tab_h = 28.0f * s;
    const f32 tab_gap = 4.0f * s;
    const f32 tab_w = (w - 32.0f * s - tab_gap * 4.0f) / 5.0f;
    for (int i = 0; i < 5; ++i) {
        lo.tabs[static_cast<std::size_t>(i)] = {
            x + 16.0f * s + static_cast<f32>(i) * (tab_w + tab_gap),
            tab_y, tab_w, tab_h
        };
    }

    lo.body = {x + 16.0f * s, tab_y + tab_h + 6.0f * s, w - 32.0f * s, h - 126.0f * s};
    lo.row_count = options_row_count_for_tab(st.active_tab);

    f32 rows_avail_h = lo.body.h - 18.0f * s;
    if (st.active_tab == 4) {
        const f32 status_h = 40.0f * s;
        lo.rt_status_bar = {
            lo.body.x + 10.0f * s,
            lo.body.y + lo.body.h - status_h - 6.0f * s,
            lo.body.w - 20.0f * s,
            status_h
        };
        rows_avail_h = lo.body.h - status_h - 18.0f * s;
    }

    const f32 max_step = (st.active_tab == 4 || st.active_tab == 1) ? (40.0f * s) : (44.0f * s);
    const f32 row_step = std::min(max_step, rows_avail_h / static_cast<f32>(std::max(1, lo.row_count)));
    const f32 row_h = std::max(22.0f * s, row_step - 4.0f * s);
    const f32 btn_w = 28.0f * s;
    for (int r = 0; r < lo.row_count; ++r) {
        const f32 ry = lo.body.y + 8.0f * s + static_cast<f32>(r) * row_step;
        lo.row_boxes[static_cast<std::size_t>(r)] = {lo.body.x + 10.0f * s, ry, lo.body.w - 20.0f * s, row_h};
        lo.plus_btns[static_cast<std::size_t>(r)] = {
            lo.body.x + lo.body.w - 16.0f * s - btn_w, ry + 3.0f * s, btn_w, row_h - 6.0f * s
        };
        lo.minus_btns[static_cast<std::size_t>(r)] = {
            lo.plus_btns[static_cast<std::size_t>(r)].x - 6.0f * s - btn_w, ry + 3.0f * s, btn_w, row_h - 6.0f * s
        };
    }

    const f32 fb_w = 96.0f * s;
    const f32 fb_h = 30.0f * s;
    const f32 fb_y = y + h - fb_h - 14.0f * s;
    lo.cancel_btn = {x + w - 16.0f * s - fb_w, fb_y, fb_w, fb_h};
    lo.apply_btn  = {lo.cancel_btn.x - 10.0f * s - fb_w, fb_y, fb_w, fb_h};
    lo.ok_btn     = {lo.apply_btn.x - 10.0f * s - fb_w, fb_y, fb_w, fb_h};
    return lo;
}

struct RtFeaturesPreset {
    const char* label;
    bool shadows;
    bool reflections;
    bool ao;
    bool gi;
    bool emissive;
};

constexpr std::array<RtFeaturesPreset, 5> kRtFeaturePresets = {{
    {"ALL EFFECTS",         true,  true,  true,  true,  true},
    {"SHADOWS + REFL + AO", true,  true,  true,  false, true},
    {"SHADOWS + REFL",      true,  true,  false, false, true},
    {"REFLECTIONS ONLY",    false, true,  false, false, false},
    {"SHADOWS ONLY",        true,  false, false, false, false}
}};

int match_rt_features_preset(const RtOptionsState& st) noexcept {
    for (std::size_t i = 0u; i < kRtFeaturePresets.size(); ++i) {
        const auto& p = kRtFeaturePresets[i];
        if (st.rt_shadows == p.shadows &&
            st.rt_reflections == p.reflections &&
            st.rt_ao == p.ao &&
            st.rt_gi == p.gi &&
            st.rt_emissive == p.emissive) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::string clip_ui_text(std::string_view text, std::size_t max_chars) {
    if (text.size() <= max_chars) {
        return std::string(text);
    }
    if (max_chars <= 2u) {
        return std::string(text.substr(0u, max_chars));
    }
    return std::string(text.substr(0u, max_chars - 2u)) + "..";
}

std::string fmt_pct(f32 v) {
    char b[24];
    std::snprintf(b, sizeof(b), "%d%%", static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.5f) * 100.0f)));
    return b;
}

std::string fmt_f2(f32 v) {
    char b[24];
    std::snprintf(b, sizeof(b), "%.2f", v);
    return b;
}

std::string crosshair_color_label(std::string_view rgb) {
    if (rgb == "50 250 50")   return "GREEN (50 250 50)";
    if (rgb == "250 50 50")   return "RED (250 50 50)";
    if (rgb == "50 180 250")  return "LT BLUE (50 180 250)";
    if (rgb == "250 250 50")  return "YELLOW (250 250 50)";
    if (rgb == "250 250 250") return "WHITE (250 250 250)";
    return std::string(rgb);
}

struct MotdLayout {
    f32 s = 1.0f;
    Rect win{};
    Rect close_btn{};
    Rect body{};
    Rect up_btn{};
    Rect down_btn{};
    Rect ok_btn{};
    int max_vis_lines = 14;
};

MotdLayout compute_motd_layout(f32 sw, f32 sh) noexcept {
    MotdLayout lo{};
    lo.s = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.55f, 1.80f);
    const f32 s = lo.s;
    const f32 w = std::min(660.0f * s, sw * 0.88f);
    const f32 h = std::min(440.0f * s, sh * 0.84f);
    const f32 x = (sw - w) * 0.5f;
    const f32 y = (sh - h) * 0.5f;
    lo.win = {x, y, w, h};
    lo.close_btn = {x + w - 28.0f * s, y + 6.0f * s, 22.0f * s, 20.0f * s};
    lo.body = {x + 16.0f * s, y + 42.0f * s, w - 32.0f * s, h - 98.0f * s};
    lo.max_vis_lines = std::max(4, static_cast<int>((lo.body.h - 16.0f * s) / (19.0f * s)));
    const f32 fy = y + h - 42.0f * s;
    lo.ok_btn   = {x + w - 16.0f * s - 108.0f * s, fy, 108.0f * s, 30.0f * s};
    lo.up_btn   = {x + 16.0f * s, fy, 74.0f * s, 30.0f * s};
    lo.down_btn = {x + 98.0f * s, fy, 74.0f * s, 30.0f * s};
    return lo;
}

constexpr std::array<CsRadioMenuItem, 6> kRadio1Items = {{
    {"1. Cover Me",           "Cover Me!",                "radio/ct_coverme.wav"},
    {"2. You Take the Point", "You take the point.",      "radio/takepoint.wav"},
    {"3. Hold This Position", "Hold this position.",      "radio/position.wav"},
    {"4. Regroup Team",       "Regroup Team!",            "radio/regroup.wav"},
    {"5. Follow Me",          "Follow Me.",               "radio/followme.wav"},
    {"6. Taking Fire, Need Assistance", "Taking fire... need assistance!", "radio/fireassis.wav"}
}};

constexpr std::array<CsRadioMenuItem, 6> kRadio2Items = {{
    {"1. Go Go Go",           "Go go go!",                "radio/com_go.wav"},
    {"2. Team, Fall Back",    "Team, fall back!",         "radio/fallback.wav"},
    {"3. Stick Together Team","Stick together, team.",    "radio/sticktog.wav"},
    {"4. Get in Position",    "Get in position and wait for my go.", "radio/com_getinpos.wav"},
    {"5. Storm the Front",    "Storm the Front!",         "radio/stormfront.wav"},
    {"6. Report In, Team",    "Report in, team.",         "radio/com_reportin.wav"}
}};

constexpr std::array<CsRadioMenuItem, 9> kRadio3Items = {{
    {"1. Affirmative / Roger","Affirmative.",             "radio/ct_affirm.wav"},
    {"2. Enemy Spotted",      "Enemy spotted.",           "radio/ct_enemys.wav"},
    {"3. Need Backup",        "Need backup!",             "radio/ct_backup.wav"},
    {"4. Sector Clear",       "Sector clear.",            "radio/clear.wav"},
    {"5. I'm in Position",    "I'm in position.",         "radio/ct_inpos.wav"},
    {"6. Reporting In",       "Reporting in.",            "radio/ct_reportingin.wav"},
    {"7. She's Gonna Blow!",  "Get out of there, it's gonna blow!", "radio/blow.wav"},
    {"8. Negative",           "Negative.",                "radio/negative.wav"},
    {"9. Enemy Down",         "Enemy down.",              "radio/enemydown.wav"}
}};

} // namespace

std::string format_rt_features_preset_label(const RtOptionsState& state) {
    const int idx = match_rt_features_preset(state);
    if (idx >= 0) {
        return kRtFeaturePresets[static_cast<std::size_t>(idx)].label;
    }
    std::string tags;
    auto push_tag = [&](const char* t) {
        if (!tags.empty()) tags += "/";
        tags += t;
    };
    if (state.rt_shadows)     push_tag("SHD");
    if (state.rt_reflections) push_tag("RFL");
    if (state.rt_ao)          push_tag("AO");
    if (state.rt_gi)          push_tag("GI");
    if (state.rt_emissive)    push_tag("EM");
    if (tags.empty()) return "NONE";
    return "CUSTOM (" + tags + ")";
}

bool cycle_rt_features_preset(RtOptionsState& state, i32 delta, const RtUiCapabilities& caps) noexcept {
    if (delta == 0 || !rt_caps_can_trace(caps) || state.rt_mode <= 0) {
        return false;
    }
    const int count = static_cast<int>(kRtFeaturePresets.size());
    const int cur = match_rt_features_preset(state);
    int next = 0;
    if (cur < 0) {
        next = (delta > 0) ? 0 : (count - 1);
    } else {
        const int rem = (cur + delta) % count;
        next = (rem < 0) ? (rem + count) : rem;
    }
    const auto& p = kRtFeaturePresets[static_cast<std::size_t>(next)];
    state.rt_shadows     = p.shadows;
    state.rt_reflections = p.reflections;
    state.rt_ao          = p.ao;
    state.rt_gi          = p.gi;
    state.rt_emissive    = p.emissive;
    return true;
}

void draw_options_dialog(HudRenderer& hud, const OptionsDialogState& st) {
    if (!st.visible) return;
    const auto& sc = hud.vgui_scheme();
    const OptionsLayout lo = compute_options_layout(st, hud.screen_width(), hud.screen_height());
    const f32 s = lo.s;

    hud.draw_vgui_window(lo.win.x, lo.win.y, lo.win.w, lo.win.h, s, "OPTIONS");
    hud.draw_vgui_button(lo.close_btn.x, lo.close_btn.y, lo.close_btn.w, lo.close_btn.h, s, "X", false);

    constexpr std::array<std::string_view, 5> kTabLabels = {
        "AUDIO", "VIDEO", "MOUSE", "MULTIPLAYER", "RAY TRACING"
    };
    for (int i = 0; i < 5; ++i) {
        const auto& tr = lo.tabs[static_cast<std::size_t>(i)];
        hud.draw_vgui_button(tr.x, tr.y, tr.w, tr.h, s, kTabLabels[static_cast<std::size_t>(i)], st.active_tab == i);
    }

    hud.draw_vgui_panel(lo.body.x, lo.body.y, lo.body.w, lo.body.h, true);

    struct RowDesc {
        std::string label;
        std::string value;
        bool is_text_input = false;
        bool interactive = true;
    };
    std::vector<RowDesc> rows;
    rows.reserve(8);

    if (st.active_tab == 0) {
        rows.push_back({"SOUND EFFECTS VOLUME", fmt_pct(st.master_volume), false, true});
        rows.push_back({"MP3 MUSIC VOLUME", fmt_pct(st.mp3_volume), false, true});
        rows.push_back({"ENVIRONMENTAL DSP (ROOM_TYPE)", std::to_string(st.room_type) + " - " + st.room_type_label, false, true});
        rows.push_back({"MATERIAL FOOTSTEP AUDIO", st.footsteps_enabled ? "ENABLED" : "DISABLED", false, true});
        rows.push_back({"VOICE CHAT PLAYBACK", st.voice_enabled ? "ENABLED" : "DISABLED", false, true});
        rows.push_back({"MUTE ALL AUDIO", st.muted ? "MUTED" : "UNMUTED", false, true});
    } else if (st.active_tab == 1) {
        auto format_rhi_label = [&](std::string_view tok) -> std::string {
            std::string label = "AUTO";
            if (tok == "dx12" || tok == "d3d12") label = "DIRECTX 12";
            else if (tok == "vulkan" || tok == "vk") label = "VULKAN";
            else if (tok == "metal" || tok == "mtl") label = "METAL";
            if (st.rhi_restart_pending) label += " (RESTART)";
            return label;
        };
        rows.push_back({"GRAPHICS API (RHI)", format_rhi_label(st.rhi_backend), false, true});
        rows.push_back({"GAMMA", fmt_f2(st.gamma), false, true});
        rows.push_back({"BRIGHTNESS", fmt_f2(st.brightness), false, true});
        rows.push_back({"FIELD OF VIEW (DEFAULT_FOV)", std::to_string(st.fov_deg) + " DEG", false, true});
        rows.push_back({"VERTICAL SYNC (GL_VSYNC)", st.vsync ? "ON" : "OFF (UNCAPPED)", false, true});
        rows.push_back({"TEXTURE FILTERING", st.linear_filter ? "BILINEAR + ANISO" : "RETRO NEAREST", false, true});
        rows.push_back({"DYNAMIC LIGHTS (R_DYNAMIC)", st.dynamic_lights ? "ON" : "OFF", false, true});
        rows.push_back({"ATMOSPHERIC FOG (GL_FOG)", st.map_fog ? "ON" : "OFF", false, true});
    } else if (st.active_tab == 2) {
        rows.push_back({"MOUSE SENSITIVITY", fmt_f2(st.sensitivity), false, true});
        rows.push_back({"INVERT MOUSE PITCH", st.invert_mouse_y ? "INVERTED" : "NORMAL", false, true});
        rows.push_back({"DYNAMIC CROSSHAIR", st.dynamic_crosshair ? "ON" : "OFF", false, true});
        rows.push_back({"CROSSHAIR SIZE", st.crosshair_size, false, true});
        rows.push_back({"CROSSHAIR COLOR", crosshair_color_label(st.crosshair_color), false, true});
        rows.push_back({"TRANSLUCENT CROSSHAIR", st.crosshair_translucent ? "TRANSLUCENT" : "SOLID", false, true});
        const char* shift_lbl = (st.hl1_shift_mode == 1) ? "SHIFT TO WALK"
                              : (st.hl1_shift_mode == 2) ? "SHIFT TO SPRINT"
                              : "OFF (VANILLA)";
        rows.push_back({"HL1 SHIFT KEY MODE", shift_lbl, false, true});
    } else if (st.active_tab == 3) {
        rows.push_back({"PLAYER NAME", st.player_name + (st.focused_field == 1 ? "_" : ""), true, true});
        rows.push_back({"WEAPON ALIGNMENT", st.right_hand ? "RIGHT-HANDED" : "LEFT-HANDED", false, true});
        rows.push_back({"FAST WEAPON SWITCH", st.fast_switch ? "ON (INSTANT)" : "OFF (BUCKET PREVIEW)", false, true});
        rows.push_back({"SHOW FPS COUNTER", st.show_fps ? "ON" : "OFF", false, true});
        rows.push_back({"NET_GRAPH TELEMETRY", st.net_graph == 0 ? "OFF" : ("MODE " + std::to_string(st.net_graph)), false, true});
        rows.push_back({"MAX SURFACE DECALS", std::to_string(st.max_decals), false, true});
    } else {
        auto push_rt_row = [&](RtOptionRowId id, std::string_view label_override = {}) {
            const RtOptionRowView rv = st.rt_options.row_view(id, st.rt_caps);
            std::string val = rv.value_label;
            if (id == RtOptionRowId::RtDenoiser && rv.interactive) {
                const std::string_view eff = resolve_effective_denoiser_token(st.rt_options.state(), st.rt_caps);
                if (eff == "dlss_rr" || eff == "fsr_rr") {
                    val += " [SVGF BYPASSED]";
                } else if (rv.value_token == "auto") {
                    val = "AUTO (SVGF)";
                } else if (eff != rv.value_token) {
                    val += " [FALLBACK: SVGF]";
                }
            } else if (id == RtOptionRowId::Reflex && rv.interactive &&
                       resolve_effective_frame_gen_token(st.rt_options.state(), st.rt_caps) == "dlss_g") {
                val += " [DLSS-G]";
            }
            rows.push_back({
                label_override.empty() ? std::string(rv.label) : std::string(label_override),
                std::move(val),
                false,
                rv.interactive
            });
        };

        push_rt_row(RtOptionRowId::RtMode,          "RAY TRACING MODE");
        push_rt_row(RtOptionRowId::RtDenoiser,      "RT DENOISER");
        push_rt_row(RtOptionRowId::Upscaler,        "UPSCALER");
        push_rt_row(RtOptionRowId::UpscalerQuality, "UPSCALER QUALITY");
        push_rt_row(RtOptionRowId::FrameGen,        "FRAME GENERATION");
        push_rt_row(RtOptionRowId::Reflex,          "LOW LATENCY (REFLEX)");

        const bool rt_fx_on = rt_caps_can_trace(st.rt_caps) && st.rt_options.state().rt_mode > 0;
        rows.push_back({
            "RT FEATURES (SHD/RFL/AO/GI)",
            format_rt_features_preset_label(st.rt_options.state()),
            false,
            rt_fx_on
        });
        push_rt_row(RtOptionRowId::RtDebugView,     "RT DEBUG VIEW");
    }

    for (int i = 0; i < lo.row_count && static_cast<std::size_t>(i) < rows.size(); ++i) {
        const auto& rb = lo.row_boxes[static_cast<std::size_t>(i)];
        const auto& rd = rows[static_cast<std::size_t>(i)];
        const bool sel = (st.selected_row == i);
        if (sel) {
            hud.draw_rect(rb.x, rb.y, rb.w, rb.h, sc.accent.r, sc.accent.g, sc.accent.b, 0.16f);
            hud.draw_rect(rb.x, rb.y, 3.0f * s, rb.h, sc.accent.r, sc.accent.g, sc.accent.b, 0.95f);
        }
        const f32 label_scale = (st.active_tab == 4) ? (0.70f * s) : (0.74f * s);
        const f32 ty = rb.y + (rb.h - 13.0f * s) * 0.5f;
        const f32 lr = !rd.interactive ? sc.text_dim.r : (sel ? sc.text_bright.r : sc.text_normal.r);
        const f32 lg = !rd.interactive ? sc.text_dim.g : (sel ? sc.text_bright.g : sc.text_normal.g);
        const f32 lb = !rd.interactive ? sc.text_dim.b : (sel ? sc.text_bright.b : sc.text_normal.b);
        hud.draw_text(rb.x + 10.0f * s, ty, label_scale, rd.label, lr, lg, lb, rd.interactive ? 0.98f : 0.72f);

        if (rd.is_text_input) {
            const f32 bx = lo.minus_btns[static_cast<std::size_t>(i)].x - 160.0f * s;
            const f32 bw = (lo.plus_btns[static_cast<std::size_t>(i)].x + lo.plus_btns[static_cast<std::size_t>(i)].w) - bx;
            hud.draw_vgui_panel(bx, rb.y + 3.0f * s, bw, rb.h - 6.0f * s, true);
            hud.draw_text(bx + 8.0f * s, ty, 0.76f * s, rd.value,
                          sc.accent.r, sc.accent.g, sc.accent.b, 1.0f);
        } else {
            const auto& mb = lo.minus_btns[static_cast<std::size_t>(i)];
            const auto& pb = lo.plus_btns[static_cast<std::size_t>(i)];
            const f32 vs = (st.active_tab == 4) ? (0.68f * s) : (0.74f * s);
            const f32 max_val_w = std::max(60.0f * s, mb.x - (rb.x + 258.0f * s));
            const std::size_t max_val_chars = std::max<std::size_t>(
                8u, static_cast<std::size_t>(max_val_w / (11.2f * vs))
            );
            const std::string val_text = clip_ui_text(rd.value, max_val_chars);
            const f32 vw = static_cast<f32>(val_text.size()) * 11.2f * vs;
            const f32 vr = rd.interactive ? sc.accent.r : sc.text_dim.r;
            const f32 vg = rd.interactive ? sc.accent.g : sc.text_dim.g;
            const f32 vb = rd.interactive ? sc.accent.b : sc.text_dim.b;
            hud.draw_text(mb.x - vw - 10.0f * s, ty, vs, val_text,
                          vr, vg, vb, rd.interactive ? 0.98f : 0.70f);
            hud.draw_vgui_button(mb.x, mb.y, mb.w, mb.h, s, "<", false);
            hud.draw_vgui_button(pb.x, pb.y, pb.w, pb.h, s, ">", false);
        }
    }

    if (st.active_tab == 4) {
        const RtStatusBadge badge = st.rt_options.format_rt_status_badge(st.rt_caps);
        const auto& sb = lo.rt_status_bar;
        hud.draw_vgui_panel(sb.x, sb.y, sb.w, sb.h, true);
        f32 br = sc.text_dim.r, bg = sc.text_dim.g, bb = sc.text_dim.b;
        if (badge.severity == RtBadgeSeverity::Active) {
            br = 0.28f; bg = 0.92f; bb = 0.56f;
        } else if (badge.severity == RtBadgeSeverity::Warning) {
            br = 0.98f; bg = 0.74f; bb = 0.22f;
        } else if (badge.severity == RtBadgeSeverity::Unavailable) {
            br = 0.92f; bg = 0.36f; bb = 0.30f;
        }
        hud.draw_rect(sb.x, sb.y, 4.0f * s, sb.h, br, bg, bb, 0.95f);

        const f32 head_s = 0.64f * s;
        const f32 det_s  = 0.56f * s;
        const std::size_t max_head = std::max<std::size_t>(
            16u, static_cast<std::size_t>((sb.w - 20.0f * s) / (11.2f * head_s))
        );
        const std::size_t max_det = std::max<std::size_t>(
            20u, static_cast<std::size_t>((sb.w - 20.0f * s) / (11.2f * det_s))
        );
        hud.draw_text(sb.x + 10.0f * s, sb.y + 5.0f * s, head_s,
                      clip_ui_text(badge.headline, max_head), br, bg, bb, 0.98f);
        hud.draw_text(sb.x + 10.0f * s, sb.y + 21.0f * s, det_s,
                      clip_ui_text(badge.detail, max_det),
                      sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.94f);
    }

    hud.draw_text(lo.win.x + 18.0f * s, lo.ok_btn.y + 8.0f * s, 0.66f * s,
                  "CLICK < / > OR USE ARROWS  |  ESC CLOSE",
                  sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.92f);
    hud.draw_vgui_button(lo.ok_btn.x, lo.ok_btn.y, lo.ok_btn.w, lo.ok_btn.h, s, "OK", true);
    hud.draw_vgui_button(lo.apply_btn.x, lo.apply_btn.y, lo.apply_btn.w, lo.apply_btn.h, s, "APPLY", false);
    hud.draw_vgui_button(lo.cancel_btn.x, lo.cancel_btn.y, lo.cancel_btn.w, lo.cancel_btn.h, s, "CANCEL", false);
}

OptionsDialogHit hit_test_options_dialog(
    f32 screen_w, f32 screen_h, const OptionsDialogState& st, f32 mx, f32 my
) noexcept {
    if (!st.visible) return {};
    const OptionsLayout lo = compute_options_layout(st, screen_w, screen_h);
    if (lo.close_btn.contains(mx, my))  return {OptionsHitKind::CloseButton, -1};
    if (lo.cancel_btn.contains(mx, my)) return {OptionsHitKind::CancelButton, -1};
    if (lo.apply_btn.contains(mx, my))  return {OptionsHitKind::ApplyButton, -1};
    if (lo.ok_btn.contains(mx, my))     return {OptionsHitKind::OkButton, -1};

    if (lo.tabs[0].contains(mx, my)) return {OptionsHitKind::TabAudio, -1};
    if (lo.tabs[1].contains(mx, my)) return {OptionsHitKind::TabVideo, -1};
    if (lo.tabs[2].contains(mx, my)) return {OptionsHitKind::TabMouse, -1};
    if (lo.tabs[3].contains(mx, my)) return {OptionsHitKind::TabMultiplayer, -1};
    if (lo.tabs[4].contains(mx, my)) return {OptionsHitKind::TabRayTracing, -1};

    for (int i = 0; i < lo.row_count; ++i) {
        const bool is_name_row = (st.active_tab == 3 && i == 0);
        if (!is_name_row) {
            if (lo.minus_btns[static_cast<std::size_t>(i)].contains(mx, my)) return {OptionsHitKind::RowMinus, i};
            if (lo.plus_btns[static_cast<std::size_t>(i)].contains(mx, my))  return {OptionsHitKind::RowPlus, i};
        }
        if (lo.row_boxes[static_cast<std::size_t>(i)].contains(mx, my)) {
            return {OptionsHitKind::RowSelect, i};
        }
    }
    return {};
}

void draw_motd_dialog(HudRenderer& hud, const MotdDialogState& st) {
    if (!st.visible) return;
    const auto& sc = hud.vgui_scheme();
    const MotdLayout lo = compute_motd_layout(hud.screen_width(), hud.screen_height());
    const f32 s = lo.s;

    hud.draw_vgui_window(lo.win.x, lo.win.y, lo.win.w, lo.win.h, s,
                         st.title.empty() ? "MESSAGE OF THE DAY" : st.title);
    hud.draw_vgui_button(lo.close_btn.x, lo.close_btn.y, lo.close_btn.w, lo.close_btn.h, s, "X", false);
    hud.draw_vgui_panel(lo.body.x, lo.body.y, lo.body.w, lo.body.h, true);

    const f32 ts = 0.76f * s;
    const f32 lh = 19.0f * s;
    const f32 max_w = lo.body.w - 24.0f * s;
    const std::size_t max_chars = std::max<std::size_t>(8u, static_cast<std::size_t>(max_w / (11.5f * ts)));
    const int total = static_cast<int>(st.lines.size());
    const int max_scroll = std::max(0, total - lo.max_vis_lines);
    const int start = std::clamp(st.scroll_offset, 0, max_scroll);

    f32 ty = lo.body.y + 10.0f * s;
    for (int i = 0; i < lo.max_vis_lines && (start + i) < total; ++i) {
        std::string line = st.lines[static_cast<std::size_t>(start + i)];
        if (line.size() > max_chars) {
            line = line.substr(0, max_chars - 2u) + "..";
        }
        hud.draw_text(lo.body.x + 10.0f * s, ty, ts, line,
                      sc.text_normal.r, sc.text_normal.g, sc.text_normal.b, 0.96f);
        ty += lh;
    }

    if (total > lo.max_vis_lines) {
        hud.draw_vgui_button(lo.up_btn.x, lo.up_btn.y, lo.up_btn.w, lo.up_btn.h, s, "UP", false);
        hud.draw_vgui_button(lo.down_btn.x, lo.down_btn.y, lo.down_btn.w, lo.down_btn.h, s, "DOWN", false);
    }
    hud.draw_vgui_button(lo.ok_btn.x, lo.ok_btn.y, lo.ok_btn.w, lo.ok_btn.h, s, "OK", true);
}

MotdHitKind hit_test_motd_dialog(
    f32 screen_w, f32 screen_h, const MotdDialogState& st, f32 mx, f32 my
) noexcept {
    if (!st.visible) return MotdHitKind::None;
    const MotdLayout lo = compute_motd_layout(screen_w, screen_h);
    if (lo.close_btn.contains(mx, my)) return MotdHitKind::CloseButton;
    if (lo.ok_btn.contains(mx, my))    return MotdHitKind::OkButton;
    if (static_cast<int>(st.lines.size()) > lo.max_vis_lines) {
        if (lo.up_btn.contains(mx, my))   return MotdHitKind::ScrollUp;
        if (lo.down_btn.contains(mx, my)) return MotdHitKind::ScrollDown;
    }
    return MotdHitKind::None;
}

std::span<const CsRadioMenuItem> cs_radio_menu_items(int radio_page) noexcept {
    switch (radio_page) {
        case 1: return kRadio1Items;
        case 2: return kRadio2Items;
        case 3: return kRadio3Items;
        default: return {};
    }
}

std::string_view cs_radio_menu_title(int radio_page) noexcept {
    switch (radio_page) {
        case 1: return "RADIO COMMANDS";
        case 2: return "GROUP RADIO COMMANDS";
        case 3: return "REPORT RADIO COMMANDS";
        default: return "RADIO";
    }
}

std::string_view cs_class_model_name(u8 team, int slot_1_to_4) noexcept {
    static constexpr std::array<std::string_view, 4> kTerrorModels = {
        "terror", "leet", "arctic", "guerilla"
    };
    static constexpr std::array<std::string_view, 4> kCtModels = {
        "urban", "gsg9", "sas", "gign"
    };
    const std::size_t idx = static_cast<std::size_t>(std::clamp(slot_1_to_4 - 1, 0, 3));
    return (team == 1u) ? kTerrorModels[idx] : kCtModels[idx];
}

std::string_view cs_class_display_label(u8 team, int index_0_to_4) noexcept {
    static constexpr std::array<std::string_view, 5> kTerrorLabels = {
        "1. PHOENIX CONNEXION",
        "2. ELITE CREW",
        "3. ARCTIC AVENGERS",
        "4. GUERILLA WARFARE",
        "5. AUTO-SELECT"
    };
    static constexpr std::array<std::string_view, 5> kCtLabels = {
        "1. SEAL TEAM 6 (DEVGRU)",
        "2. GSG-9",
        "3. SAS",
        "4. GIGN",
        "5. AUTO-SELECT"
    };
    const std::size_t idx = static_cast<std::size_t>(std::clamp(index_0_to_4, 0, 4));
    return (team == 1u) ? kTerrorLabels[idx] : kCtLabels[idx];
}

void draw_cs_class_menu_vgui(HudRenderer& hud, u8 player_team, int selected_index) {
    const auto& sc = hud.vgui_scheme();
    const f32 sw = hud.screen_width();
    const f32 sh = hud.screen_height();
    const f32 ui_s = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.50f, 2.0f);

    const f32 win_w = std::min(540.0f * ui_s, sw * 0.80f);
    const f32 win_h = 334.0f * ui_s;
    const f32 wx = (sw - win_w) * 0.5f;
    const f32 wy = (sh - win_h) * 0.5f;

    hud.draw_vgui_window(
        wx, wy, win_w, win_h, ui_s,
        (player_team == 1u) ? "TERRORIST APPEARANCE" : "COUNTER-TERRORIST APPEARANCE"
    );

    for (int i = 0; i < 5; ++i) {
        const bool sel = (i == selected_index);
        hud.draw_vgui_button(
            wx + 20.0f * ui_s,
            wy + 50.0f * ui_s + static_cast<f32>(i) * 44.0f * ui_s,
            win_w - 40.0f * ui_s,
            36.0f * ui_s,
            ui_s,
            cs_class_display_label(player_team, i),
            sel
        );
    }

    hud.draw_text(
        wx + 20.0f * ui_s, wy + win_h - 30.0f * ui_s, 0.72f * ui_s,
        "PRESS 1-5 OR ENTER  |  0 / ESC AUTO-SELECT",
        sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.95f
    );
}

void draw_cs_radio_menu_vgui(HudRenderer& hud, int radio_page, int selected_index) {
    const auto items = cs_radio_menu_items(radio_page);
    if (items.empty()) return;

    const auto& sc = hud.vgui_scheme();
    const f32 sw = hud.screen_width();
    const f32 sh = hud.screen_height();
    const f32 ui_s = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.50f, 2.0f);

    const f32 row_h = 22.0f * ui_s;
    const f32 box_w = std::min(336.0f * ui_s, sw * 0.48f);
    const f32 box_h = 46.0f * ui_s + static_cast<f32>(items.size() + 1u) * row_h + 14.0f * ui_s;
    const f32 bx = 22.0f * ui_s;
    const f32 by = std::max(156.0f * ui_s, (sh - box_h) * 0.46f);

    hud.draw_rect(bx, by, box_w, box_h, 0.03f, 0.045f, 0.035f, 0.84f);
    hud.draw_rect(bx, by, box_w, 2.0f * ui_s, sc.hud_primary.r, sc.hud_primary.g, sc.hud_primary.b, 0.92f);
    hud.draw_text(bx + 12.0f * ui_s, by + 10.0f * ui_s, 0.82f * ui_s,
                  cs_radio_menu_title(radio_page),
                  sc.hud_primary.r, sc.hud_primary.g, sc.hud_primary.b, 0.98f);

    f32 ry = by + 36.0f * ui_s;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const bool sel = (static_cast<int>(i) == selected_index);
        if (sel) {
            hud.draw_rect(bx + 6.0f * ui_s, ry - 2.0f * ui_s, box_w - 12.0f * ui_s, row_h - 2.0f * ui_s,
                          sc.hud_primary.r, sc.hud_primary.g, sc.hud_primary.b, 0.18f);
        }
        hud.draw_text(bx + 14.0f * ui_s, ry, 0.74f * ui_s, items[i].label,
                      sel ? 1.0f : 0.94f, sel ? 0.96f : 0.92f, sel ? 0.74f : 0.86f, 0.98f);
        ry += row_h;
    }
    ry += 4.0f * ui_s;
    hud.draw_text(bx + 14.0f * ui_s, ry, 0.74f * ui_s, "0. Exit",
                  sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.92f);
}

} // namespace gsr::ui
