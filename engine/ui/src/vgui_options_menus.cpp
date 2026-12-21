#include "gsr/ui/vgui_options_menus.hpp"
#include "gsr/ui/ui_widgets.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace gsr::ui {

namespace {

[[nodiscard]] inline f32 snap_px(f32 v) noexcept {
    return std::floor(v + 0.5f);
}

enum class OptionControlKind : u8 {
    Slider = 0,
    Toggle,
    Dropdown,
    TextInput,
    Keybind
};

struct OptionRowSpec {
    std::string label;
    std::string sublabel;
    OptionControlKind kind = OptionControlKind::Toggle;
    bool interactive = true;
    bool checked = false;
    f32 slider_norm = 0.0f;
    std::string value_text;
    std::vector<std::string> dropdown_options;
    int dropdown_selected = 0;
};

struct OptionsLayout {
    f32 s = 1.0f;
    UiRect win{};
    UiRect close_btn{};
    std::array<UiRect, 6> tabs{}; // index matches OptionsHitKind tab mapping via kTabOrder
    UiRect body{};
    UiRect bottom_aux_bar{}; // RT status bar on Tab 4, Live Crosshair Preview on Tab 2
    bool has_aux_bar = false;
    UiRect scrollbar{};
    bool has_scrollbar = false;
    int total_rows = 0;
    int visible_rows = 8;
    int scroll_start = 0;
    std::vector<UiRect> vis_row_boxes;
    std::vector<UiRect> vis_ctrl_boxes;
    std::vector<UiRect> vis_minus_btns;
    std::vector<UiRect> vis_plus_btns;
    std::vector<int> vis_row_indices;
    UiRect reset_btn{};
    UiRect ok_btn{};
    UiRect apply_btn{};
    UiRect cancel_btn{};
};

// Visual tab bar order left-to-right:
// [Audio (0)] [Video (1)] [Mouse (2)] [Multiplayer (3)] [Controls (5)] [Ray Tracing (4)]
// Keeping Ray Tracing on the rightmost tab preserves `x in [800..1050], y = 152` hit-test compatibility!
constexpr std::array<int, 6> kVisualTabToId = {0, 1, 2, 3, 5, 4};
constexpr std::array<std::string_view, 6> kVisualTabLabels = {
    "Audio", "Video", "Mouse", "Multiplayer", "Controls", "Ray Tracing"
};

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
    if (rgb == "50 250 50")   return "Green";
    if (rgb == "250 50 50")   return "Red";
    if (rgb == "50 180 250")  return "Cyan Blue";
    if (rgb == "250 250 50")  return "Amber Yellow";
    if (rgb == "250 250 250") return "Pure White";
    return std::string(rgb);
}

std::string format_rhi_display(std::string_view tok, bool restart_pending) {
    std::string label = "Auto (Recommended)";
    if (tok == "dx12" || tok == "d3d12") label = "DirectX 12";
    else if (tok == "vulkan" || tok == "vk") label = "Vulkan";
    else if (tok == "metal" || tok == "mtl") label = "Metal";
    if (restart_pending) label += " *";
    return label;
}

std::vector<OptionRowSpec> build_options_rows(const OptionsDialogState& st) {
    std::vector<OptionRowSpec> rows;
    if (st.active_tab == 0) {
        rows.reserve(6);
        rows.push_back({"Sound Effects Volume", "Master gameplay & weapon audio", OptionControlKind::Slider, true, false,
                        std::clamp(st.master_volume, 0.0f, 1.0f), fmt_pct(st.master_volume), {}, 0});
        rows.push_back({"Music Volume", "Campaign MP3 & menu soundtrack", OptionControlKind::Slider, true, false,
                        std::clamp(st.mp3_volume, 0.0f, 1.0f), fmt_pct(st.mp3_volume), {}, 0});
        static constexpr std::array<const char*, 29> kDspNames = {
            "0 - Off", "1 - Generic", "2 - Metal Small", "3 - Metal Medium", "4 - Metal Large",
            "5 - Tunnel Small", "6 - Tunnel Medium", "7 - Tunnel Large", "8 - Chamber Small",
            "9 - Chamber Medium", "10 - Chamber Large", "11 - Bright Small", "12 - Bright Medium",
            "13 - Bright Large", "14 - Water 1", "15 - Water 2", "16 - Water 3",
            "17 - Concrete Small", "18 - Concrete Medium", "19 - Concrete Large", "20 - Big 1",
            "21 - Big 2", "22 - Big 3", "23 - Cavern Small", "24 - Cavern Medium",
            "25 - Cavern Large", "26 - Weirdo 1", "27 - Weirdo 2", "28 - Weirdo 3"
        };
        // Compact 8-entry curated DSP list in popover, while preserving full 0..28 display
        std::vector<std::string> dsp_opts = {
            "0 - Off", "2 - Metal Small", "5 - Tunnel Small", "8 - Chamber Small",
            "14 - Underwater", "17 - Concrete", "20 - Large Hall", "23 - Cavern"
        };
        std::string cur_dsp = std::to_string(st.room_type) + " - " + st.room_type_label;
        if (st.room_type < kDspNames.size() && st.room_type_label.empty()) {
            cur_dsp = kDspNames[st.room_type];
        }
        int dsp_sel = 0;
        static constexpr std::array<u8, 8> kPresetRoomIds = {0, 2, 5, 8, 14, 17, 20, 23};
        for (int i = 0; i < 8; ++i) {
            if (st.room_type == kPresetRoomIds[static_cast<std::size_t>(i)]) { dsp_sel = i; break; }
        }
        rows.push_back({"Environmental Reverb (DSP)", "GoldSrc room_type acoustic reflections", OptionControlKind::Dropdown, true, false,
                        0.0f, cur_dsp, std::move(dsp_opts), dsp_sel});
        rows.push_back({"Material Footstep Audio", "Surface-specific footsteps from materials.txt", OptionControlKind::Toggle, true, st.footsteps_enabled, 0.0f, "", {}, 0});
        rows.push_back({"Voice Chat Playback", "Receive incoming multiplayer voice audio", OptionControlKind::Toggle, true, st.voice_enabled, 0.0f, "", {}, 0});
        rows.push_back({"Mute All Audio", "Silence master audio output", OptionControlKind::Toggle, true, st.muted, 0.0f, "", {}, 0});
    } else if (st.active_tab == 1) {
        rows.reserve(8);
        std::vector<std::string> rhi_opts;
        int rhi_sel = 0;
        const std::vector<std::string> avail = st.available_rhi_backends.empty()
            ? std::vector<std::string>{"auto", "vulkan"}
            : st.available_rhi_backends;
        for (std::size_t i = 0; i < avail.size(); ++i) {
            if (avail[i] == st.rhi_backend) rhi_sel = static_cast<int>(i);
            rhi_opts.push_back(format_rhi_display(avail[i], false));
        }
        rows.push_back({"Graphics API", st.rhi_restart_pending ? "Takes effect on next launch" : "Active hardware RHI backend",
                        OptionControlKind::Dropdown, true, false, 0.0f,
                        format_rhi_display(st.rhi_backend, st.rhi_restart_pending), std::move(rhi_opts), rhi_sel});
        rows.push_back({"Display Gamma", "GoldSrc lightmap gamma curve (1.8 - 3.2)", OptionControlKind::Slider, true, false,
                        std::clamp((st.gamma - 1.8f) / (3.2f - 1.8f), 0.0f, 1.0f), fmt_f2(st.gamma), {}, 0});
        rows.push_back({"Brightness Boost", "Shadow floor lift (0.0 - 2.0)", OptionControlKind::Slider, true, false,
                        std::clamp(st.brightness / 2.0f, 0.0f, 1.0f), fmt_f2(st.brightness), {}, 0});
        rows.push_back({"Field of View", "Horizontal camera FOV (60 - 130 deg)", OptionControlKind::Slider, true, false,
                        std::clamp(static_cast<f32>(st.fov_deg - 60) / 70.0f, 0.0f, 1.0f),
                        std::to_string(st.fov_deg) + " deg", {}, 0});
        rows.push_back({"Vertical Sync (VSync)", "Lock swapchain presentation to display refresh", OptionControlKind::Toggle, true, st.vsync, 0.0f, "", {}, 0});
        rows.push_back({"Anisotropic Texture Filtering", "Off uses crisp retro nearest-neighbor texels", OptionControlKind::Toggle, true, st.linear_filter, 0.0f, "", {}, 0});
        rows.push_back({"Dynamic Lights", "Muzzle flashes, explosions, and flashlight dlights", OptionControlKind::Toggle, true, st.dynamic_lights, 0.0f, "", {}, 0});
        rows.push_back({"Atmospheric Map Fog", "Render BSP distance fog volumes", OptionControlKind::Toggle, true, st.map_fog, 0.0f, "", {}, 0});
    } else if (st.active_tab == 2) {
        rows.reserve(7);
        rows.push_back({"Mouse Sensitivity", "Raw look multiplier (0.10 - 20.00)", OptionControlKind::Slider, true, false,
                        std::clamp((st.sensitivity - 0.1f) / 19.9f, 0.0f, 1.0f), fmt_f2(st.sensitivity), {}, 0});
        rows.push_back({"Invert Mouse Pitch", "Reverse vertical mouse look axis", OptionControlKind::Toggle, true, st.invert_mouse_y, 0.0f, "", {}, 0});
        rows.push_back({"Dynamic Crosshair", "Expand reticle dynamically with movement & recoil", OptionControlKind::Toggle, true, st.dynamic_crosshair, 0.0f, "", {}, 0});

        std::vector<std::string> sz_opts = {"Auto", "Small", "Medium", "Large"};
        int sz_sel = 0;
        if (st.crosshair_size == "small") sz_sel = 1;
        else if (st.crosshair_size == "medium") sz_sel = 2;
        else if (st.crosshair_size == "large") sz_sel = 3;
        rows.push_back({"Crosshair Size", "CS 1.6 reticle arm scale", OptionControlKind::Dropdown, true, false, 0.0f,
                        sz_opts[static_cast<std::size_t>(sz_sel)], std::move(sz_opts), sz_sel});

        std::vector<std::string> col_opts = {"Green", "Red", "Cyan Blue", "Amber Yellow", "Pure White"};
        int col_sel = 0;
        if (st.crosshair_color == "250 50 50") col_sel = 1;
        else if (st.crosshair_color == "50 180 250") col_sel = 2;
        else if (st.crosshair_color == "250 250 50") col_sel = 3;
        else if (st.crosshair_color == "250 250 250") col_sel = 4;
        rows.push_back({"Crosshair Color", "Reticle RGB tint", OptionControlKind::Dropdown, true, false, 0.0f,
                        crosshair_color_label(st.crosshair_color), std::move(col_opts), col_sel});

        rows.push_back({"Translucent Crosshair", "Blend reticle smoothly over bright surfaces", OptionControlKind::Toggle, true, st.crosshair_translucent, 0.0f, "", {}, 0});

        std::vector<std::string> shift_opts = {"Off (Vanilla HL1)", "Hold Shift to Walk", "Hold Shift to Sprint"};
        const int sh_sel = std::clamp(st.hl1_shift_mode, 0, 2);
        rows.push_back({"HL1 Shift Key Mode", "Optional walk/sprint behavior in Half-Life 1", OptionControlKind::Dropdown, true, false, 0.0f,
                        shift_opts[static_cast<std::size_t>(sh_sel)], std::move(shift_opts), sh_sel});
    } else if (st.active_tab == 3) {
        rows.reserve(6);
        rows.push_back({"Player Name", "Scoreboard & multiplayer callsign", OptionControlKind::TextInput, true, false, 0.0f,
                        st.player_name + (st.focused_field == 1 ? "|" : ""), {}, 0});
        rows.push_back({"Right-Handed Viewmodel", "Disable for classic CS left-handed weapon viewmodel", OptionControlKind::Toggle, true, st.right_hand, 0.0f, "", {}, 0});
        rows.push_back({"Fast Weapon Switch", "Instant slot equip (shows bucket HUD on multi-weapon slots)", OptionControlKind::Toggle, true, st.fast_switch, 0.0f, "", {}, 0});
        rows.push_back({"Show FPS Counter", "Top-left framerate counter (cl_showfps)", OptionControlKind::Toggle, true, st.show_fps, 0.0f, "", {}, 0});
        std::vector<std::string> ng_opts = {"Off", "Mode 1 (Compact Graph)", "Mode 2 (Detailed Graph)", "Mode 3 (Classic Text)"};
        const int ng_sel = std::clamp(st.net_graph, 0, 3);
        rows.push_back({"Network & Frame Graph", "Live frametime & packet telemetry (net_graph)", OptionControlKind::Dropdown, true, false, 0.0f,
                        ng_opts[static_cast<std::size_t>(ng_sel)], std::move(ng_opts), ng_sel});
        rows.push_back({"Max Surface Decals", "Bullet impact & scorch mark pool (0 - 512)", OptionControlKind::Slider, true, false,
                        std::clamp(static_cast<f32>(st.max_decals) / 512.0f, 0.0f, 1.0f), std::to_string(st.max_decals), {}, 0});
    } else if (st.active_tab == 4) {
        rows.reserve(8);
        auto push_rt_row = [&](RtOptionRowId id, std::string_view label, std::string_view sub) {
            const RtOptionRowView rv = st.rt_options.row_view(id, st.rt_caps);
            std::string val = rv.value_label;
            if (id == RtOptionRowId::RtDenoiser && rv.interactive) {
                const std::string_view eff = resolve_effective_denoiser_token(st.rt_options.state(), st.rt_caps);
                if (eff == "dlss_rr" || eff == "fsr_rr") val += " [SVGF Bypassed]";
                else if (rv.value_token == "auto") val = "Auto (SVGF)";
                else if (eff != rv.value_token) val += " [Fallback: SVGF]";
            } else if (id == RtOptionRowId::Reflex && rv.interactive &&
                       resolve_effective_frame_gen_token(st.rt_options.state(), st.rt_caps) == "dlss_g") {
                val += " [DLSS-G]";
            }
            rows.push_back({std::string(label), std::string(sub), OptionControlKind::Dropdown, rv.interactive, false, 0.0f, std::move(val), {}, 0});
        };
        push_rt_row(RtOptionRowId::RtMode,          "Ray Tracing Mode", "Classic raster, hybrid RT, or full path relight");
        push_rt_row(RtOptionRowId::RtDenoiser,      "RT Denoiser", "SVGF, DLSS Ray Reconstruction, or FSR Ray Regen");
        push_rt_row(RtOptionRowId::Upscaler,        "Temporal Upscaler", "Native TAAU, NVIDIA DLSS, AMD FSR, or Intel XeSS");
        push_rt_row(RtOptionRowId::UpscalerQuality, "Upscaler Quality", "Internal render resolution target");
        push_rt_row(RtOptionRowId::FrameGen,        "Frame Generation", "Optical-flow / motion-vector interpolated frames");
        push_rt_row(RtOptionRowId::Reflex,          "NVIDIA Reflex Low Latency", "Minimize render queue input latency");

        const bool rt_fx_on = rt_caps_can_trace(st.rt_caps) && st.rt_options.state().rt_mode > 0;
        std::vector<std::string> fx_opts;
        for (const auto& p : kRtFeaturePresets) fx_opts.emplace_back(p.label);
        const int fx_sel = std::max(0, match_rt_features_preset(st.rt_options.state()));
        rows.push_back({"RT Effects Bundle", "Shadows, reflections, ambient occlusion & GI",
                        OptionControlKind::Dropdown, rt_fx_on, false, 0.0f,
                        format_rt_features_preset_label(st.rt_options.state()), std::move(fx_opts), fx_sel});
        push_rt_row(RtOptionRowId::RtDebugView,     "RT Diagnostic View", "Inspect normals, roughness, motion vectors, or lighting");
    } else if (st.active_tab == 5) {
        rows.reserve(st.keybinds.size());
        for (std::size_t i = 0; i < st.keybinds.size(); ++i) {
            const auto& kb = st.keybinds[i];
            rows.push_back({kb.action_label, kb.command, OptionControlKind::Keybind, true, false, 0.0f,
                            kb.bound_key.empty() ? "Unbound" : kb.bound_key, {}, 0});
        }
    }
    return rows;
}

OptionsLayout compute_options_layout(const OptionsDialogState& st, f32 sw, f32 sh) noexcept {
    OptionsLayout lo{};
    lo.s = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.55f, 1.80f);
    const f32 s = lo.s;
    const f32 w = std::min(760.0f * s, sw * 0.92f);
    const f32 h = std::min(516.0f * s, sh * 0.90f);
    const f32 x = snap_px((sw - w) * 0.5f);
    const f32 y = snap_px((sh - h) * 0.5f);
    lo.win = {x, y, w, h};
    lo.close_btn = {x + w - 34.0f * s, y + 6.0f * s, 26.0f * s, 22.0f * s};

    // Header is 34*s; tab bar at y + 36*s with height 28*s -> spans [138..166] at 720p (`y = 152` hit-test!)
    const f32 tab_y = y + 36.0f * s;
    const f32 tab_h = 28.0f * s;
    const f32 tab_gap = 4.0f * s;
    const f32 tab_w = (w - 32.0f * s - tab_gap * 5.0f) / 6.0f;
    for (int vi = 0; vi < 6; ++vi) {
        lo.tabs[static_cast<std::size_t>(vi)] = {
            x + 16.0f * s + static_cast<f32>(vi) * (tab_w + tab_gap),
            tab_y, tab_w, tab_h
        };
    }

    // Body starts at tab_y + tab_h + 6*s (= 172 at 720p) -> Row 0 spans [180..216] (`y = 196` hit-test!)
    lo.body = {x + 16.0f * s, tab_y + tab_h + 6.0f * s, w - 32.0f * s, h - 126.0f * s};
    lo.total_rows = options_tab_row_count(st, st.active_tab);

    f32 rows_avail_h = lo.body.h - 14.0f * s;
    if (st.active_tab == 4 || st.active_tab == 2) {
        const f32 aux_h = (st.active_tab == 2) ? (48.0f * s) : (42.0f * s);
        lo.has_aux_bar = true;
        lo.bottom_aux_bar = {
            lo.body.x + 10.0f * s,
            lo.body.y + lo.body.h - aux_h - 6.0f * s,
            lo.body.w - 20.0f * s,
            aux_h
        };
        rows_avail_h = lo.body.h - aux_h - 18.0f * s;
    }

    const int max_vis = (st.active_tab == 2) ? 7 : 8;
    lo.visible_rows = std::min(std::max(1, lo.total_rows), max_vis);
    lo.has_scrollbar = (lo.total_rows > lo.visible_rows);
    const int max_scroll = std::max(0, lo.total_rows - lo.visible_rows);
    lo.scroll_start = std::clamp(st.scroll_offset, 0, max_scroll);

    const f32 right_pad = lo.has_scrollbar ? (22.0f * s) : (10.0f * s);
    if (lo.has_scrollbar) {
        lo.scrollbar = {
            lo.body.x + lo.body.w - 12.0f * s,
            lo.body.y + 8.0f * s,
            6.0f * s,
            rows_avail_h
        };
    }

    const f32 max_step = (st.active_tab == 4 || st.active_tab == 1 || st.active_tab == 5)
                             ? (40.5f * s)
                             : ((st.active_tab == 2) ? (39.0f * s) : (45.0f * s));
    const f32 row_step = std::min(max_step, rows_avail_h / static_cast<f32>(std::max(1, lo.visible_rows)));
    const f32 row_h = std::max(24.0f * s, row_step - 4.0f * s);
    const f32 ctrl_w = 248.0f * s;
    const f32 step_btn_w = 24.0f * s;

    for (int vis_i = 0; vis_i < lo.visible_rows; ++vis_i) {
        const int logical_r = lo.scroll_start + vis_i;
        if (logical_r >= lo.total_rows) break;
        const f32 ry = lo.body.y + 7.0f * s + static_cast<f32>(vis_i) * row_step;
        const UiRect rb{lo.body.x + 10.0f * s, ry, lo.body.w - 10.0f * s - right_pad, row_h};
        const UiRect cb{rb.x + rb.w - ctrl_w - 6.0f * s, ry + 3.0f * s, ctrl_w, row_h - 6.0f * s};
        const UiRect pb{cb.x + cb.w - step_btn_w, cb.y, step_btn_w, cb.h};
        const UiRect mb{cb.x, cb.y, step_btn_w, cb.h};

        lo.vis_row_boxes.push_back(rb);
        lo.vis_ctrl_boxes.push_back(cb);
        lo.vis_minus_btns.push_back(mb);
        lo.vis_plus_btns.push_back(pb);
        lo.vis_row_indices.push_back(logical_r);
    }

    const f32 fb_w = 96.0f * s;
    const f32 fb_h = 30.0f * s;
    const f32 fb_y = y + h - fb_h - 12.0f * s;
    lo.cancel_btn = {x + w - 16.0f * s - fb_w, fb_y, fb_w, fb_h};
    lo.apply_btn  = {lo.cancel_btn.x - 10.0f * s - fb_w, fb_y, fb_w, fb_h};
    lo.ok_btn     = {lo.apply_btn.x - 10.0f * s - fb_w, fb_y, fb_w, fb_h};
    lo.reset_btn  = {x + 16.0f * s, fb_y, 134.0f * s, fb_h};
    return lo;
}

void draw_live_crosshair_preview(HudRenderer& hud, const OptionsDialogState& st, const UiRect& bar, f32 s) {
    const auto th = modern_ui_theme();
    draw_modern_panel(hud, bar.x, bar.y, bar.w, bar.h, true);

    // Mini dark viewport swatch on the right half, label on the left
    hud.draw_text(bar.x + 12.0f * s, bar.y + 8.0f * s, 0.72f * s, "Live Crosshair Preview",
                  th.text_primary.r, th.text_primary.g, th.text_primary.b, 0.98f);
    const std::string desc = "Size: " + st.crosshair_size + "  |  Color: " + crosshair_color_label(st.crosshair_color) +
                             (st.crosshair_translucent ? " (Translucent)" : " (Opaque)");
    hud.draw_text(bar.x + 12.0f * s, bar.y + 25.0f * s, 0.62f * s, desc,
                  th.text_secondary.r, th.text_secondary.g, th.text_secondary.b, 0.92f);

    const f32 sw_w = std::min(190.0f * s, bar.w * 0.34f);
    const f32 sw_h = bar.h - 8.0f * s;
    const f32 sw_x = bar.x + bar.w - sw_w - 6.0f * s;
    const f32 sw_y = bar.y + 4.0f * s;
    hud.draw_rect(sw_x, sw_y, sw_w, sw_h, 0.09f, 0.11f, 0.13f, 0.98f);
    // Subtle checkerboard contrast tile so translucent crosshairs are clearly visible
    hud.draw_rect(sw_x + sw_w * 0.5f, sw_y, sw_w * 0.5f, sw_h, 0.16f, 0.18f, 0.21f, 0.98f);
    draw_modern_outline(hud, sw_x, sw_y, sw_w, sw_h, 1.0f,
                        th.border_subtle.r, th.border_subtle.g, th.border_subtle.b, 0.9f);

    int r = 50, g = 250, b = 50;
    {
        std::istringstream iss(st.crosshair_color);
        (void)(iss >> r >> g >> b);
    }
    const f32 cr = std::clamp(static_cast<f32>(r) / 255.0f, 0.0f, 1.0f);
    const f32 cg = std::clamp(static_cast<f32>(g) / 255.0f, 0.0f, 1.0f);
    const f32 cb = std::clamp(static_cast<f32>(b) / 255.0f, 0.0f, 1.0f);
    const f32 ca = st.crosshair_translucent ? 0.72f : 0.98f;

    f32 arm_scale = 1.0f;
    if (st.crosshair_size == "small") arm_scale = 0.65f;
    else if (st.crosshair_size == "large") arm_scale = 1.45f;

    const f32 cx = snap_px(sw_x + sw_w * 0.5f);
    const f32 cy = snap_px(sw_y + sw_h * 0.5f);
    const f32 gap = snap_px((st.dynamic_crosshair ? 5.0f : 3.5f) * s);
    const f32 len = snap_px(6.0f * arm_scale * s);
    const f32 thick = std::max(1.0f, std::floor(1.5f * s));
    hud.draw_rect(cx - gap - len, cy, len, thick, cr, cg, cb, ca);
    hud.draw_rect(cx + gap + thick, cy, len, thick, cr, cg, cb, ca);
    hud.draw_rect(cx, cy - gap - len, thick, len, cr, cg, cb, ca);
    hud.draw_rect(cx, cy + gap + thick, thick, len, cr, cg, cb, ca);
}

struct MotdLayout {
    f32 s = 1.0f;
    UiRect win{};
    UiRect close_btn{};
    UiRect body{};
    UiRect up_btn{};
    UiRect down_btn{};
    UiRect ok_btn{};
    int max_vis_lines = 14;
};

MotdLayout compute_motd_layout(f32 sw, f32 sh) noexcept {
    MotdLayout lo{};
    lo.s = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.55f, 1.80f);
    const f32 s = lo.s;
    const f32 w = std::min(660.0f * s, sw * 0.88f);
    const f32 h = std::min(440.0f * s, sh * 0.84f);
    const f32 x = snap_px((sw - w) * 0.5f);
    const f32 y = snap_px((sh - h) * 0.5f);
    lo.win = {x, y, w, h};
    lo.close_btn = {x + w - 34.0f * s, y + 6.0f * s, 26.0f * s, 22.0f * s};
    lo.body = {x + 16.0f * s, y + 44.0f * s, w - 32.0f * s, h - 98.0f * s};
    lo.max_vis_lines = std::max(4, static_cast<int>((lo.body.h - 16.0f * s) / (20.0f * s)));
    const f32 fy = y + h - 42.0f * s;
    lo.ok_btn   = {x + w - 16.0f * s - 108.0f * s, fy, 108.0f * s, 30.0f * s};
    lo.up_btn   = {x + 16.0f * s, fy, 80.0f * s, 30.0f * s};
    lo.down_btn = {x + 104.0f * s, fy, 80.0f * s, 30.0f * s};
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

int options_tab_row_count(const OptionsDialogState& st, int tab) noexcept {
    switch (tab) {
        case 0: return 6; // Audio
        case 1: return 8; // Video
        case 2: return 7; // Mouse & Crosshair (all 7 rows including HL1 Shift Mode!)
        case 3: return 6; // Multiplayer & HUD
        case 4: return 8; // Ray Tracing & Upscaling
        case 5: return std::max(1, static_cast<int>(st.keybinds.size())); // Controls
        default: return 6;
    }
}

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
    const auto th = modern_ui_theme();
    const OptionsLayout lo = compute_options_layout(st, hud.screen_width(), hud.screen_height());
    const f32 s = lo.s;

    // Subtle backdrop dim when opened in-game or over launcher
    hud.draw_rect(0.0f, 0.0f, hud.screen_width(), hud.screen_height(), 0.02f, 0.03f, 0.05f, 0.42f);

    draw_modern_window(hud, lo.win.x, lo.win.y, lo.win.w, lo.win.h, s,
                       "Settings", st.is_cstrike ? "Counter-Strike 1.6" : "Half-Life");
    draw_modern_button(hud, lo.close_btn.x, lo.close_btn.y, lo.close_btn.w, lo.close_btn.h, s,
                       "X", false, lo.close_btn.contains(st.hover_mx, st.hover_my));

    for (int vi = 0; vi < 6; ++vi) {
        const auto& tr = lo.tabs[static_cast<std::size_t>(vi)];
        const int tab_id = kVisualTabToId[static_cast<std::size_t>(vi)];
        draw_modern_tab(hud, tr.x, tr.y, tr.w, tr.h, s,
                        kVisualTabLabels[static_cast<std::size_t>(vi)],
                        st.active_tab == tab_id,
                        tr.contains(st.hover_mx, st.hover_my));
    }

    draw_modern_panel(hud, lo.body.x, lo.body.y, lo.body.w, lo.body.h, true);

    const std::vector<OptionRowSpec> rows = build_options_rows(st);

    // Clip scrollable row list cleanly inside `lo.body` using hardware 2D scissor rect!
    const f32 clip_h = lo.has_aux_bar
                           ? std::max(10.0f, lo.bottom_aux_bar.y - lo.body.y - 4.0f * s)
                           : (lo.body.h - 4.0f * s);
    hud.push_clip_rect(lo.body.x + 2.0f, lo.body.y + 2.0f, lo.body.w - 4.0f, clip_h);

    UiRect open_dd_anchor{};
    const OptionRowSpec* open_dd_spec = nullptr;

    for (std::size_t vi = 0; vi < lo.vis_row_indices.size(); ++vi) {
        const int r = lo.vis_row_indices[vi];
        if (r < 0 || static_cast<std::size_t>(r) >= rows.size()) continue;
        const auto& rb = lo.vis_row_boxes[vi];
        const auto& cb = lo.vis_ctrl_boxes[vi];
        const auto& rd = rows[static_cast<std::size_t>(r)];

        const bool sel = (st.selected_row == r);
        const bool hov = (st.open_dropdown_row < 0) && rb.contains(st.hover_mx, st.hover_my);

        if (sel || hov) {
            hud.draw_rect(rb.x, rb.y, rb.w, rb.h,
                          sel ? th.accent.r : th.row_hover.r,
                          sel ? th.accent.g : th.row_hover.g,
                          sel ? th.accent.b : th.row_hover.b,
                          sel ? 0.12f : 0.65f);
            if (sel) {
                hud.draw_rect(rb.x, rb.y + 3.0f * s, std::max(2.0f, snap_px(2.5f * s)), rb.h - 6.0f * s,
                              th.accent.r, th.accent.g, th.accent.b, 0.96f);
            }
        } else if ((vi % 2u) == 1u) {
            hud.draw_rect(rb.x, rb.y, rb.w, rb.h, th.row_even.r, th.row_even.g, th.row_even.b, 0.35f);
        }

        const f32 max_lbl_w = std::max(80.0f * s, cb.x - rb.x - 20.0f * s);
        const f32 lbl_s = 0.74f * s;
        const f32 sub_s = 0.61f * s;
        const auto& lc = !rd.interactive ? th.text_muted : (sel ? th.text_primary : th.text_primary);
        const f32 la = rd.interactive ? 0.98f : 0.55f;

        if (!rd.sublabel.empty() && rb.h >= 31.0f * s) {
            hud.draw_text(rb.x + 12.0f * s, snap_px(rb.y + 4.0f * s), lbl_s,
                          hud.clip_text(rd.label, max_lbl_w, lbl_s), lc.r, lc.g, lc.b, la);
            hud.draw_text(rb.x + 12.0f * s, snap_px(rb.y + 19.5f * s), sub_s,
                          hud.clip_text(rd.sublabel, max_lbl_w, sub_s),
                          th.text_muted.r, th.text_muted.g, th.text_muted.b, rd.interactive ? 0.90f : 0.50f);
        } else {
            const f32 ty = snap_px(rb.y + (rb.h - hud.line_height(lbl_s)) * 0.5f);
            hud.draw_text(rb.x + 12.0f * s, ty, lbl_s,
                          hud.clip_text(rd.label, max_lbl_w, lbl_s), lc.r, lc.g, lc.b, la);
        }

        const bool ctrl_hov = (st.open_dropdown_row < 0) && cb.contains(st.hover_mx, st.hover_my);
        switch (rd.kind) {
            case OptionControlKind::Slider:
                draw_modern_slider(hud, cb, s, rd.slider_norm, rd.value_text,
                                   ctrl_hov || st.dragging_slider_row == r, rd.interactive);
                break;
            case OptionControlKind::Toggle: {
                const UiRect tog_box{cb.x + cb.w - 104.0f * s, cb.y, 104.0f * s, cb.h};
                draw_modern_toggle(hud, tog_box, s, rd.checked,
                                   (st.open_dropdown_row < 0) && tog_box.contains(st.hover_mx, st.hover_my),
                                   rd.interactive);
                break;
            }
            case OptionControlKind::Dropdown: {
                const bool is_open = (st.open_dropdown_row == r) && !rd.dropdown_options.empty();
                if (!rd.dropdown_options.empty()) {
                    draw_modern_dropdown(hud, cb, s, rd.value_text, is_open, ctrl_hov, rd.interactive);
                    if (is_open) {
                        open_dd_anchor = cb;
                        open_dd_spec = &rd;
                    }
                } else {
                    // Stepper fallback for multi-state RT rows whose valid tokens depend on live GPU caps
                    const auto& mb = lo.vis_minus_btns[vi];
                    const auto& pb = lo.vis_plus_btns[vi];
                    draw_modern_panel(hud, cb.x, cb.y, cb.w, cb.h, false);
                    draw_modern_button(hud, mb.x, mb.y, mb.w, mb.h, s, "<", false, ctrl_hov && mb.contains(st.hover_mx, st.hover_my));
                    draw_modern_button(hud, pb.x, pb.y, pb.w, pb.h, s, ">", false, ctrl_hov && pb.contains(st.hover_mx, st.hover_my));
                    const f32 vs = 0.68f * s;
                    const f32 mid_w = std::max(40.0f, pb.x - (mb.x + mb.w) - 10.0f * s);
                    const std::string clipped = hud.clip_text(rd.value_text, mid_w, vs);
                    const f32 tw = hud.measure_text(clipped, vs);
                    const f32 tx = snap_px(mb.x + mb.w + (pb.x - (mb.x + mb.w) - tw) * 0.5f);
                    const f32 ty = snap_px(cb.y + (cb.h - hud.line_height(vs)) * 0.5f);
                    const auto& vc = rd.interactive ? th.accent : th.text_muted;
                    hud.draw_text(tx, ty, vs, clipped, vc.r, vc.g, vc.b, rd.interactive ? 0.98f : 0.60f);
                }
                break;
            }
            case OptionControlKind::TextInput: {
                const bool focused = (st.focused_field == 1);
                hud.draw_rect(cb.x, cb.y, cb.w, cb.h,
                              th.surface_sunken.r, th.surface_sunken.g, th.surface_sunken.b, 0.98f);
                const auto& bc = focused ? th.accent : (ctrl_hov ? th.border_outer : th.border_subtle);
                draw_modern_outline(hud, cb.x, cb.y, cb.w, cb.h, 1.0f, bc.r, bc.g, bc.b, bc.a);
                const f32 ts = 0.74f * s;
                const f32 ty = snap_px(cb.y + (cb.h - hud.line_height(ts)) * 0.5f);
                hud.draw_text(cb.x + 10.0f * s, ty, ts,
                              hud.clip_text(rd.value_text, cb.w - 20.0f * s, ts),
                              th.text_primary.r, th.text_primary.g, th.text_primary.b, 1.0f);
                break;
            }
            case OptionControlKind::Keybind: {
                const UiRect kb_box{cb.x + cb.w - 156.0f * s, cb.y, 156.0f * s, cb.h};
                draw_modern_keybind_badge(hud, kb_box, s, rd.value_text,
                                          st.capturing_bind_row == r,
                                          (st.open_dropdown_row < 0) && kb_box.contains(st.hover_mx, st.hover_my));
                break;
            }
        }
    }

    hud.pop_clip_rect();

    if (lo.has_scrollbar) {
        draw_modern_scrollbar(hud, lo.scrollbar, s, lo.scroll_start, lo.visible_rows, lo.total_rows);
    }

    // Auxiliary bottom bar (Live Crosshair Preview on Tab 2, RT Status Badge on Tab 4)
    if (st.active_tab == 2 && lo.has_aux_bar) {
        draw_live_crosshair_preview(hud, st, lo.bottom_aux_bar, s);
    } else if (st.active_tab == 4 && lo.has_aux_bar) {
        const RtStatusBadge badge = st.rt_options.format_rt_status_badge(st.rt_caps);
        const auto& sb = lo.bottom_aux_bar;
        draw_modern_panel(hud, sb.x, sb.y, sb.w, sb.h, true);
        UiModernColor bc = th.text_secondary;
        if (badge.severity == RtBadgeSeverity::Active) bc = th.success;
        else if (badge.severity == RtBadgeSeverity::Warning) bc = th.warning;
        else if (badge.severity == RtBadgeSeverity::Unavailable) bc = th.danger;

        hud.draw_rect(sb.x, sb.y, std::max(2.0f, snap_px(3.0f * s)), sb.h, bc.r, bc.g, bc.b, 0.96f);
        const f32 head_s = 0.68f * s;
        const f32 det_s  = 0.58f * s;
        hud.draw_text(sb.x + 12.0f * s, snap_px(sb.y + 5.0f * s), head_s,
                      hud.clip_text(badge.headline, sb.w - 22.0f * s, head_s), bc.r, bc.g, bc.b, 0.98f);
        hud.draw_text(sb.x + 12.0f * s, snap_px(sb.y + 22.0f * s), det_s,
                      hud.clip_text(badge.detail, sb.w - 22.0f * s, det_s),
                      th.text_secondary.r, th.text_secondary.g, th.text_secondary.b, 0.94f);
    }

    // Footer buttons & contextual hint
    if (st.active_tab == 5) {
        draw_modern_button(hud, lo.reset_btn.x, lo.reset_btn.y, lo.reset_btn.w, lo.reset_btn.h, s,
                           "Reset Defaults", false, lo.reset_btn.contains(st.hover_mx, st.hover_my));
        const char* hint = (st.capturing_bind_row >= 0)
            ? "Press any key or mouse button to bind  |  Esc cancels"
            : "Click a keycap to rebind  |  Mouse wheel scrolls";
        hud.draw_text(lo.reset_btn.x + lo.reset_btn.w + 12.0f * s, snap_px(lo.ok_btn.y + 8.0f * s), 0.62f * s,
                      hint, th.text_muted.r, th.text_muted.g, th.text_muted.b, 0.94f);
    } else {
        hud.draw_text(lo.win.x + 18.0f * s, snap_px(lo.ok_btn.y + 8.0f * s), 0.64f * s,
                      "Drag sliders, click toggles & dropdowns, or use Arrow keys",
                      th.text_muted.r, th.text_muted.g, th.text_muted.b, 0.92f);
    }

    draw_modern_button(hud, lo.ok_btn.x, lo.ok_btn.y, lo.ok_btn.w, lo.ok_btn.h, s,
                       "OK", true, lo.ok_btn.contains(st.hover_mx, st.hover_my));
    draw_modern_button(hud, lo.apply_btn.x, lo.apply_btn.y, lo.apply_btn.w, lo.apply_btn.h, s,
                       "Apply", false, lo.apply_btn.contains(st.hover_mx, st.hover_my));
    draw_modern_button(hud, lo.cancel_btn.x, lo.cancel_btn.y, lo.cancel_btn.w, lo.cancel_btn.h, s,
                       "Cancel", false, lo.cancel_btn.contains(st.hover_mx, st.hover_my));

    // Top-Z floating dropdown menu rendered LAST so it draws cleanly over rows below!
    if (open_dd_spec != nullptr && !open_dd_spec->dropdown_options.empty()) {
        draw_modern_dropdown_menu(hud, open_dd_anchor, s, open_dd_spec->dropdown_options,
                                  open_dd_spec->dropdown_selected, st.hover_mx, st.hover_my);
    }
}

f32 compute_options_slider_drag_norm(
    f32 screen_w, f32 screen_h, const OptionsDialogState& st, int row_index, f32 mx
) noexcept {
    const OptionsLayout lo = compute_options_layout(st, screen_w, screen_h);
    for (std::size_t vi = 0; vi < lo.vis_row_indices.size(); ++vi) {
        if (lo.vis_row_indices[vi] == row_index) {
            return slider_norm_from_mouse_x(lo.vis_ctrl_boxes[vi], lo.s, mx);
        }
    }
    return 0.0f;
}

OptionsDialogHit hit_test_options_dialog(
    f32 screen_w, f32 screen_h, const OptionsDialogState& st, f32 mx, f32 my
) noexcept {
    if (!st.visible) return {};
    const OptionsLayout lo = compute_options_layout(st, screen_w, screen_h);
    const std::vector<OptionRowSpec> rows = build_options_rows(st);

    // 1. Top-Z open dropdown popover gets first priority on hit-testing!
    if (st.open_dropdown_row >= 0 && static_cast<std::size_t>(st.open_dropdown_row) < rows.size()) {
        const auto& rd = rows[static_cast<std::size_t>(st.open_dropdown_row)];
        if (!rd.dropdown_options.empty()) {
            for (std::size_t vi = 0; vi < lo.vis_row_indices.size(); ++vi) {
                if (lo.vis_row_indices[vi] == st.open_dropdown_row) {
                    const auto& anchor = lo.vis_ctrl_boxes[vi];
                    const int item = hit_test_modern_dropdown_menu(
                        anchor, screen_h, lo.s, rd.dropdown_options.size(), mx, my);
                    if (item >= 0) {
                        return {OptionsHitKind::DropdownItem, st.open_dropdown_row, item, 0.0f};
                    }
                    if (anchor.contains(mx, my)) {
                        return {OptionsHitKind::DropdownDismiss, st.open_dropdown_row, -1, 0.0f};
                    }
                    return {OptionsHitKind::DropdownDismiss, -1, -1, 0.0f};
                }
            }
        }
    }

    if (lo.close_btn.contains(mx, my))  return {OptionsHitKind::CloseButton, -1, -1, 0.0f};
    if (lo.cancel_btn.contains(mx, my)) return {OptionsHitKind::CancelButton, -1, -1, 0.0f};
    if (lo.apply_btn.contains(mx, my))  return {OptionsHitKind::ApplyButton, -1, -1, 0.0f};
    if (lo.ok_btn.contains(mx, my))     return {OptionsHitKind::OkButton, -1, -1, 0.0f};
    if (st.active_tab == 5 && lo.reset_btn.contains(mx, my)) {
        return {OptionsHitKind::ResetDefaultsButton, -1, -1, 0.0f};
    }

    // Tabs (mapped from visual order back to semantic OptionsHitKind)
    static constexpr std::array<OptionsHitKind, 6> kVisualTabHits = {
        OptionsHitKind::TabAudio,
        OptionsHitKind::TabVideo,
        OptionsHitKind::TabMouse,
        OptionsHitKind::TabMultiplayer,
        OptionsHitKind::TabControls,
        OptionsHitKind::TabRayTracing
    };
    for (int vi = 0; vi < 6; ++vi) {
        if (lo.tabs[static_cast<std::size_t>(vi)].contains(mx, my)) {
            return {kVisualTabHits[static_cast<std::size_t>(vi)], -1, -1, 0.0f};
        }
    }

    // Rows & interactive right-side controls
    for (std::size_t vi = 0; vi < lo.vis_row_indices.size(); ++vi) {
        const int r = lo.vis_row_indices[vi];
        if (r < 0 || static_cast<std::size_t>(r) >= rows.size()) continue;
        const auto& rb = lo.vis_row_boxes[vi];
        const auto& cb = lo.vis_ctrl_boxes[vi];
        const auto& rd = rows[static_cast<std::size_t>(r)];

        if (cb.contains(mx, my) && rd.interactive) {
            switch (rd.kind) {
                case OptionControlKind::Slider:
                    return {OptionsHitKind::RowSlider, r, -1, slider_norm_from_mouse_x(cb, lo.s, mx)};
                case OptionControlKind::Toggle: {
                    const UiRect tog_box{cb.x + cb.w - 104.0f * lo.s, cb.y, 104.0f * lo.s, cb.h};
                    if (tog_box.contains(mx, my)) {
                        return {OptionsHitKind::RowToggle, r, -1, 0.0f};
                    }
                    break;
                }
                case OptionControlKind::Dropdown:
                    if (!rd.dropdown_options.empty()) {
                        return {OptionsHitKind::RowDropdown, r, -1, 0.0f};
                    } else {
                        if (lo.vis_minus_btns[vi].contains(mx, my)) return {OptionsHitKind::RowMinus, r, -1, 0.0f};
                        if (lo.vis_plus_btns[vi].contains(mx, my))  return {OptionsHitKind::RowPlus, r, -1, 0.0f};
                        return {OptionsHitKind::RowPlus, r, -1, 0.0f};
                    }
                case OptionControlKind::TextInput:
                    return {OptionsHitKind::RowSelect, r, -1, 0.0f};
                case OptionControlKind::Keybind: {
                    const UiRect kb_box{cb.x + cb.w - 156.0f * lo.s, cb.y, 156.0f * lo.s, cb.h};
                    if (kb_box.contains(mx, my)) {
                        return {OptionsHitKind::RowKeybind, r, -1, 0.0f};
                    }
                    break;
                }
            }
        }
        if (rb.contains(mx, my)) {
            return {OptionsHitKind::RowSelect, r, -1, 0.0f};
        }
    }
    return {};
}

void draw_motd_dialog(HudRenderer& hud, const MotdDialogState& st) {
    if (!st.visible) return;
    const auto th = modern_ui_theme();
    const MotdLayout lo = compute_motd_layout(hud.screen_width(), hud.screen_height());
    const f32 s = lo.s;

    hud.draw_rect(0.0f, 0.0f, hud.screen_width(), hud.screen_height(), 0.02f, 0.03f, 0.05f, 0.45f);
    draw_modern_window(hud, lo.win.x, lo.win.y, lo.win.w, lo.win.h, s,
                       st.title.empty() ? "Server Briefing" : st.title);
    draw_modern_button(hud, lo.close_btn.x, lo.close_btn.y, lo.close_btn.w, lo.close_btn.h, s, "X", false);
    draw_modern_panel(hud, lo.body.x, lo.body.y, lo.body.w, lo.body.h, true);

    const f32 ts = 0.76f * s;
    const f32 lh = 20.0f * s;
    const f32 max_w = lo.body.w - 28.0f * s;
    const int total = static_cast<int>(st.lines.size());
    const int max_scroll = std::max(0, total - lo.max_vis_lines);
    const int start = std::clamp(st.scroll_offset, 0, max_scroll);

    hud.push_clip_rect(lo.body.x + 2.0f, lo.body.y + 2.0f, lo.body.w - 4.0f, lo.body.h - 4.0f);
    f32 ty = lo.body.y + 10.0f * s;
    for (int i = 0; i < lo.max_vis_lines && (start + i) < total; ++i) {
        const std::string line = hud.clip_text(st.lines[static_cast<std::size_t>(start + i)], max_w, ts);
        hud.draw_text(lo.body.x + 12.0f * s, snap_px(ty), ts, line,
                      th.text_primary.r, th.text_primary.g, th.text_primary.b, 0.96f);
        ty += lh;
    }
    hud.pop_clip_rect();

    if (total > lo.max_vis_lines) {
        const UiRect sb{lo.body.x + lo.body.w - 10.0f * s, lo.body.y + 6.0f * s, 5.0f * s, lo.body.h - 12.0f * s};
        draw_modern_scrollbar(hud, sb, s, start, lo.max_vis_lines, total);
        draw_modern_button(hud, lo.up_btn.x, lo.up_btn.y, lo.up_btn.w, lo.up_btn.h, s, "Page Up", false);
        draw_modern_button(hud, lo.down_btn.x, lo.down_btn.y, lo.down_btn.w, lo.down_btn.h, s, "Page Down", false);
    }
    draw_modern_button(hud, lo.ok_btn.x, lo.ok_btn.y, lo.ok_btn.w, lo.ok_btn.h, s, "Continue", true);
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
        case 1: return "Radio Commands";
        case 2: return "Group Radio Commands";
        case 3: return "Report Radio Commands";
        default: return "Radio";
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
        "1. Phoenix Connexion",
        "2. Elite Crew",
        "3. Arctic Avengers",
        "4. Guerilla Warfare",
        "5. Auto-Select"
    };
    static constexpr std::array<std::string_view, 5> kCtLabels = {
        "1. SEAL Team 6 (DEVGRU)",
        "2. GSG-9",
        "3. SAS",
        "4. GIGN",
        "5. Auto-Select"
    };
    const std::size_t idx = static_cast<std::size_t>(std::clamp(index_0_to_4, 0, 4));
    return (team == 1u) ? kTerrorLabels[idx] : kCtLabels[idx];
}

void draw_cs_class_menu_vgui(HudRenderer& hud, u8 player_team, int selected_index) {
    const auto th = modern_ui_theme();
    const f32 sw = hud.screen_width();
    const f32 sh = hud.screen_height();
    const f32 ui_s = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.50f, 2.0f);

    const f32 win_w = std::min(520.0f * ui_s, sw * 0.80f);
    const f32 win_h = 334.0f * ui_s;
    const f32 wx = snap_px((sw - win_w) * 0.5f);
    const f32 wy = snap_px((sh - win_h) * 0.5f);

    draw_modern_window(
        hud, wx, wy, win_w, win_h, ui_s,
        (player_team == 1u) ? "Select Terrorist Appearance" : "Select Counter-Terrorist Appearance"
    );

    for (int i = 0; i < 5; ++i) {
        const bool sel = (i == selected_index);
        draw_modern_button(
            hud,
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
        wx + 20.0f * ui_s, snap_px(wy + win_h - 28.0f * ui_s), 0.68f * ui_s,
        "Press 1-5 or Enter  |  0 / Esc Auto-Select",
        th.text_muted.r, th.text_muted.g, th.text_muted.b, 0.95f
    );
}

void draw_cs_radio_menu_vgui(HudRenderer& hud, int radio_page, int selected_index) {
    const auto items = cs_radio_menu_items(radio_page);
    if (items.empty()) return;

    const auto th = modern_ui_theme();
    const f32 sw = hud.screen_width();
    const f32 sh = hud.screen_height();
    const f32 ui_s = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.50f, 2.0f);

    const f32 row_h = 23.0f * ui_s;
    const f32 box_w = std::min(320.0f * ui_s, sw * 0.46f);
    const f32 box_h = 44.0f * ui_s + static_cast<f32>(items.size() + 1u) * row_h + 12.0f * ui_s;
    const f32 bx = snap_px(20.0f * ui_s);
    const f32 by = snap_px(std::max(150.0f * ui_s, (sh - box_h) * 0.46f));

    hud.draw_rect(bx, by, box_w, box_h, th.win_bg.r, th.win_bg.g, th.win_bg.b, 0.92f);
    draw_modern_outline(hud, bx, by, box_w, box_h, 1.0f, th.border_outer.r, th.border_outer.g, th.border_outer.b, 0.9f);
    hud.draw_rect(bx, by, box_w, 2.0f * ui_s, th.accent.r, th.accent.g, th.accent.b, 0.96f);
    hud.draw_text(bx + 14.0f * ui_s, snap_px(by + 10.0f * ui_s), 0.78f * ui_s,
                  cs_radio_menu_title(radio_page),
                  th.accent.r, th.accent.g, th.accent.b, 0.98f);

    f32 ry = by + 36.0f * ui_s;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const bool sel = (static_cast<int>(i) == selected_index);
        if (sel) {
            hud.draw_rect(bx + 6.0f * ui_s, ry - 2.0f * ui_s, box_w - 12.0f * ui_s, row_h - 2.0f * ui_s,
                          th.accent.r, th.accent.g, th.accent.b, 0.16f);
        }
        const auto& tc = sel ? th.text_primary : th.text_secondary;
        hud.draw_text(bx + 14.0f * ui_s, snap_px(ry), 0.72f * ui_s, items[i].label,
                      tc.r, tc.g, tc.b, 0.98f);
        ry += row_h;
    }
    ry += 4.0f * ui_s;
    hud.draw_text(bx + 14.0f * ui_s, snap_px(ry), 0.70f * ui_s, "0. Exit",
                  th.text_muted.r, th.text_muted.g, th.text_muted.b, 0.92f);
}


int hit_test_cs_class_menu(f32 sw, f32 sh, f32 mx, f32 my) noexcept {
    if (sw <= 0.0f || sh <= 0.0f) return -1;
    const f32 ui_s = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.50f, 2.0f);
    const f32 win_w = std::min(520.0f * ui_s, sw * 0.80f);
    const f32 win_h = 334.0f * ui_s;
    const f32 wx = snap_px((sw - win_w) * 0.5f);
    const f32 wy = snap_px((sh - win_h) * 0.5f);
    const f32 bx = wx + 20.0f * ui_s;
    const f32 bw = win_w - 40.0f * ui_s;
    const f32 bh = 36.0f * ui_s;
    if (mx < bx || mx > bx + bw) return -1;
    for (int i = 0; i < 5; ++i) {
        const f32 by = wy + 50.0f * ui_s + static_cast<f32>(i) * 44.0f * ui_s;
        if (my >= by && my <= by + bh) return i;
    }
    return -1;
}

int hit_test_cs_radio_menu(f32 sw, f32 sh, int radio_page, f32 mx, f32 my) noexcept {
    const auto items = cs_radio_menu_items(radio_page);
    if (items.empty() || sw <= 0.0f || sh <= 0.0f) return -1;
    const f32 ui_s = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.50f, 2.0f);
    const f32 row_h = 23.0f * ui_s;
    const f32 box_w = std::min(320.0f * ui_s, sw * 0.46f);
    const f32 box_h = 44.0f * ui_s + static_cast<f32>(items.size() + 1u) * row_h + 12.0f * ui_s;
    const f32 bx = snap_px(20.0f * ui_s);
    const f32 by = snap_px(std::max(150.0f * ui_s, (sh - box_h) * 0.46f));
    if (mx < bx || mx > bx + box_w) return -1;
    f32 ry = by + 36.0f * ui_s;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (my >= ry - 2.0f * ui_s && my <= ry + row_h - 2.0f * ui_s) {
            return static_cast<int>(i + 1u);
        }
        ry += row_h;
    }
    ry += 4.0f * ui_s;
    if (my >= ry - 2.0f * ui_s && my <= ry + row_h) {
        return 0; // 0. Exit
    }
    return -1;
}

} // namespace gsr::ui
