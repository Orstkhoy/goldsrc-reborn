#include "gsr/ui/ui_widgets.hpp"

#include <algorithm>
#include <cmath>

namespace gsr::ui {

namespace {

[[nodiscard]] inline f32 snap_px(f32 v) noexcept {
    return std::floor(v + 0.5f);
}

[[nodiscard]] inline f32 slider_value_box_w(f32 s) noexcept {
    return snap_px(68.0f * s);
}

[[nodiscard]] inline UiRect slider_track_hit_rect(const UiRect& box, f32 s) noexcept {
    const f32 val_w = slider_value_box_w(s);
    const f32 pad = snap_px(8.0f * s);
    const f32 tw = std::max(32.0f * s, box.w - val_w - pad);
    return UiRect{box.x, box.y, tw, box.h};
}

} // namespace

void draw_modern_outline(
    HudRenderer& hud,
    f32 x, f32 y, f32 w, f32 h,
    f32 thickness,
    f32 r, f32 g, f32 b, f32 a
) {
    const f32 rx = snap_px(x);
    const f32 ry = snap_px(y);
    const f32 rw = std::max(1.0f, snap_px(w));
    const f32 rh = std::max(1.0f, snap_px(h));
    const f32 t  = std::max(1.0f, snap_px(thickness));
    hud.draw_rect(rx, ry, rw, t, r, g, b, a);
    hud.draw_rect(rx, ry + rh - t, rw, t, r, g, b, a);
    hud.draw_rect(rx, ry + t, t, std::max(0.0f, rh - t * 2.0f), r, g, b, a);
    hud.draw_rect(rx + rw - t, ry + t, t, std::max(0.0f, rh - t * 2.0f), r, g, b, a);
}

void draw_modern_window(
    HudRenderer& hud,
    f32 x, f32 y, f32 w, f32 h,
    f32 s,
    std::string_view title,
    std::string_view subtitle
) {
    const auto th = modern_ui_theme();
    const f32 rx = snap_px(x);
    const f32 ry = snap_px(y);
    const f32 rw = snap_px(w);
    const f32 rh = snap_px(h);
    const f32 hdr_h = snap_px(34.0f * s);

    // Subtle soft drop shadow
    const f32 sh_off = snap_px(5.0f * s);
    hud.draw_rect(rx + sh_off, ry + sh_off, rw, rh, 0.0f, 0.0f, 0.0f, 0.42f);

    // Main dark-glass body & elevated header
    hud.draw_rect(rx, ry, rw, rh, th.win_bg.r, th.win_bg.g, th.win_bg.b, th.win_bg.a);
    hud.draw_rect(rx + 1.0f, ry + 1.0f, rw - 2.0f, hdr_h,
                  th.win_header.r, th.win_header.g, th.win_header.b, th.win_header.a);

    // Warm GoldSrc amber top accent line + crisp 1px outer frame + header divider
    hud.draw_rect(rx, ry, rw, std::max(2.0f, snap_px(2.0f * s)),
                  th.accent.r, th.accent.g, th.accent.b, 0.96f);
    draw_modern_outline(hud, rx, ry, rw, rh, 1.0f,
                        th.border_outer.r, th.border_outer.g, th.border_outer.b, th.border_outer.a);
    hud.draw_rect(rx + 1.0f, ry + hdr_h, rw - 2.0f, 1.0f,
                  th.border_subtle.r, th.border_subtle.g, th.border_subtle.b, 0.92f);

    if (!title.empty()) {
        const f32 ts = 0.94f * s;
        const f32 ty = ry + snap_px((hdr_h - 15.0f * ts) * 0.5f) + 1.0f;
        hud.draw_text(rx + snap_px(14.0f * s), ty, ts, title,
                      th.text_primary.r, th.text_primary.g, th.text_primary.b, 1.0f);
        if (!subtitle.empty()) {
            const f32 tw = hud.measure_text(title, ts);
            const f32 ss = 0.76f * s;
            hud.draw_text(rx + snap_px(24.0f * s) + tw, ry + snap_px((hdr_h - 14.0f * ss) * 0.5f) + 1.0f,
                          ss, subtitle, th.text_muted.r, th.text_muted.g, th.text_muted.b, 0.95f);
        }
    }
}

void draw_modern_panel(
    HudRenderer& hud,
    f32 x, f32 y, f32 w, f32 h,
    bool sunken
) {
    const auto th = modern_ui_theme();
    const f32 rx = snap_px(x);
    const f32 ry = snap_px(y);
    const f32 rw = snap_px(w);
    const f32 rh = snap_px(h);
    const auto& bg = sunken ? th.surface_sunken : th.control_bg;
    const auto& bd = sunken ? th.border_subtle : th.border_outer;
    hud.draw_rect(rx, ry, rw, rh, bg.r, bg.g, bg.b, bg.a);
    draw_modern_outline(hud, rx, ry, rw, rh, 1.0f, bd.r, bd.g, bd.b, bd.a);
}

void draw_modern_button(
    HudRenderer& hud,
    f32 x, f32 y, f32 w, f32 h,
    f32 s,
    std::string_view label,
    bool primary_or_selected,
    bool hovered
) {
    const auto th = modern_ui_theme();
    const f32 rx = snap_px(x);
    const f32 ry = snap_px(y);
    const f32 rw = snap_px(w);
    const f32 rh = snap_px(h);

    if (primary_or_selected) {
        const f32 fill_a = hovered ? 0.28f : 0.20f;
        hud.draw_rect(rx, ry, rw, rh, th.accent.r, th.accent.g, th.accent.b, fill_a);
        draw_modern_outline(hud, rx, ry, rw, rh, 1.0f,
                            th.accent.r, th.accent.g, th.accent.b, hovered ? 1.0f : 0.88f);
    } else {
        const auto& bg = hovered ? th.control_hover : th.control_bg;
        const auto& bd = hovered ? th.border_outer : th.border_subtle;
        hud.draw_rect(rx, ry, rw, rh, bg.r, bg.g, bg.b, bg.a);
        draw_modern_outline(hud, rx, ry, rw, rh, 1.0f, bd.r, bd.g, bd.b, bd.a);
    }

    const f32 ts = 0.84f * s;
    const std::string clipped = hud.clip_text(label, std::max(12.0f, rw - 14.0f * s), ts);
    const f32 tw = hud.measure_text(clipped, ts);
    const f32 tx = rx + std::max(5.0f * s, snap_px((rw - tw) * 0.5f));
    const f32 ty = ry + snap_px((rh - 15.0f * ts) * 0.5f);
    const auto& tc = primary_or_selected ? th.accent : (hovered ? th.text_primary : th.text_secondary);
    hud.draw_text(tx, ty, ts, clipped, tc.r, tc.g, tc.b, 1.0f);
}

void draw_modern_tab(
    HudRenderer& hud,
    f32 x, f32 y, f32 w, f32 h,
    f32 s,
    std::string_view label,
    bool active,
    bool hovered
) {
    const auto th = modern_ui_theme();
    const f32 rx = snap_px(x);
    const f32 ry = snap_px(y);
    const f32 rw = snap_px(w);
    const f32 rh = snap_px(h);

    if (active) {
        hud.draw_rect(rx, ry, rw, rh, th.accent.r, th.accent.g, th.accent.b, 0.16f);
        draw_modern_outline(hud, rx, ry, rw, rh, 1.0f, th.border_outer.r, th.border_outer.g, th.border_outer.b, 0.90f);
        hud.draw_rect(rx, ry + rh - std::max(2.0f, snap_px(2.5f * s)), rw, std::max(2.0f, snap_px(2.5f * s)),
                      th.accent.r, th.accent.g, th.accent.b, 1.0f);
    } else {
        const auto& bg = hovered ? th.control_hover : th.surface_sunken;
        hud.draw_rect(rx, ry, rw, rh, bg.r, bg.g, bg.b, hovered ? 0.95f : 0.78f);
        draw_modern_outline(hud, rx, ry, rw, rh, 1.0f, th.border_subtle.r, th.border_subtle.g, th.border_subtle.b, 0.80f);
    }

    const f32 ts = 0.80f * s;
    const std::string clipped = hud.clip_text(label, std::max(12.0f, rw - 10.0f * s), ts);
    const f32 tw = hud.measure_text(clipped, ts);
    const f32 tx = rx + std::max(4.0f * s, snap_px((rw - tw) * 0.5f));
    const f32 ty = ry + snap_px((rh - 15.0f * ts) * 0.5f);
    const auto& tc = active ? th.accent : (hovered ? th.text_primary : th.text_secondary);
    hud.draw_text(tx, ty, ts, clipped, tc.r, tc.g, tc.b, 1.0f);
}

f32 slider_norm_from_mouse_x(const UiRect& box, f32 s, f32 mouse_x) noexcept {
    const UiRect tr = slider_track_hit_rect(box, s);
    const f32 pad = 6.0f * s;
    const f32 x0 = tr.x + pad;
    const f32 span = std::max(1.0f, tr.w - pad * 2.0f);
    return std::clamp((mouse_x - x0) / span, 0.0f, 1.0f);
}

void draw_modern_slider(
    HudRenderer& hud,
    const UiRect& box,
    f32 s,
    f32 norm_0_to_1,
    std::string_view value_label,
    bool active_or_hovered,
    bool enabled
) {
    const auto th = modern_ui_theme();
    const f32 frac = std::clamp(norm_0_to_1, 0.0f, 1.0f);
    const UiRect tr = slider_track_hit_rect(box, s);
    const f32 pad = snap_px(6.0f * s);
    const f32 track_x = snap_px(tr.x + pad);
    const f32 track_w = std::max(16.0f, snap_px(tr.w - pad * 2.0f));
    const f32 track_h = std::max(4.0f, snap_px(6.0f * s));
    const f32 track_y = snap_px(box.y + (box.h - track_h) * 0.5f);

    // Sunken rail
    hud.draw_rect(track_x, track_y, track_w, track_h,
                  th.surface_sunken.r, th.surface_sunken.g, th.surface_sunken.b, 0.98f);
    draw_modern_outline(hud, track_x, track_y, track_w, track_h, 1.0f,
                        th.border_subtle.r, th.border_subtle.g, th.border_subtle.b, 0.90f);

    // Filled progress bar
    const f32 fill_w = snap_px(track_w * frac);
    if (fill_w > 1.0f) {
        const auto& fc = enabled ? th.accent : th.text_muted;
        hud.draw_rect(track_x + 1.0f, track_y + 1.0f, std::max(1.0f, fill_w - 1.0f), std::max(1.0f, track_h - 2.0f),
                      fc.r, fc.g, fc.b, enabled ? 0.95f : 0.45f);
    }

    // Crisp draggable thumb
    const f32 thumb_w = std::max(6.0f, snap_px(10.0f * s));
    const f32 thumb_h = std::max(12.0f, snap_px(18.0f * s));
    const f32 thumb_x = snap_px(track_x + track_w * frac - thumb_w * 0.5f);
    const f32 thumb_y = snap_px(box.y + (box.h - thumb_h) * 0.5f);
    const auto& tcol = !enabled ? th.text_muted : (active_or_hovered ? th.text_primary : th.accent);
    hud.draw_rect(thumb_x, thumb_y, thumb_w, thumb_h, tcol.r, tcol.g, tcol.b, enabled ? 1.0f : 0.55f);
    draw_modern_outline(hud, thumb_x, thumb_y, thumb_w, thumb_h, 1.0f, 0.04f, 0.05f, 0.07f, 0.90f);

    // Right-aligned tabular readout pill
    const f32 val_w = slider_value_box_w(s);
    const f32 val_x = snap_px(box.x + box.w - val_w);
    const f32 val_h = std::max(18.0f, snap_px(box.h - 4.0f * s));
    const f32 val_y = snap_px(box.y + (box.h - val_h) * 0.5f);
    draw_modern_panel(hud, val_x, val_y, val_w, val_h, true);

    const f32 ts = 0.78f * s;
    const std::string clipped = hud.clip_text(value_label, val_w - 8.0f * s, ts);
    const f32 tw = hud.measure_text(clipped, ts);
    const auto& vc = enabled ? th.text_primary : th.text_muted;
    hud.draw_text(val_x + snap_px((val_w - tw) * 0.5f), val_y + snap_px((val_h - 15.0f * ts) * 0.5f),
                  ts, clipped, vc.r, vc.g, vc.b, enabled ? 1.0f : 0.65f);
}

void draw_modern_toggle(
    HudRenderer& hud,
    const UiRect& box,
    f32 s,
    bool checked,
    bool hovered,
    bool enabled
) {
    const auto th = modern_ui_theme();
    const f32 sw_w = snap_px(44.0f * s);
    const f32 sw_h = snap_px(22.0f * s);
    const f32 sw_x = snap_px(box.x + box.w - sw_w);
    const f32 sw_y = snap_px(box.y + (box.h - sw_h) * 0.5f);

    if (checked && enabled) {
        hud.draw_rect(sw_x, sw_y, sw_w, sw_h, th.accent.r, th.accent.g, th.accent.b, hovered ? 0.36f : 0.26f);
        draw_modern_outline(hud, sw_x, sw_y, sw_w, sw_h, 1.0f, th.accent.r, th.accent.g, th.accent.b, 0.95f);
    } else {
        const auto& bg = hovered ? th.control_hover : th.surface_sunken;
        hud.draw_rect(sw_x, sw_y, sw_w, sw_h, bg.r, bg.g, bg.b, 0.96f);
        draw_modern_outline(hud, sw_x, sw_y, sw_w, sw_h, 1.0f,
                            th.border_outer.r, th.border_outer.g, th.border_outer.b, enabled ? 0.88f : 0.45f);
    }

    const f32 pad = snap_px(3.0f * s);
    const f32 knob_sz = std::max(8.0f, sw_h - pad * 2.0f);
    const f32 knob_x = checked ? (sw_x + sw_w - pad - knob_sz) : (sw_x + pad);
    const f32 knob_y = sw_y + pad;
    const auto& kc = !enabled ? th.text_muted : (checked ? th.accent : th.text_secondary);
    hud.draw_rect(knob_x, knob_y, knob_sz, knob_sz, kc.r, kc.g, kc.b, enabled ? 1.0f : 0.55f);

    const std::string_view state_txt = checked ? "Enabled" : "Off";
    const f32 ts = 0.78f * s;
    const f32 tw = hud.measure_text(state_txt, ts);
    const auto& tc = !enabled ? th.text_muted : (checked ? th.text_primary : th.text_muted);
    hud.draw_text(sw_x - tw - snap_px(10.0f * s), box.y + snap_px((box.h - 15.0f * ts) * 0.5f),
                  ts, state_txt, tc.r, tc.g, tc.b, enabled ? 0.96f : 0.60f);
}

void draw_modern_dropdown(
    HudRenderer& hud,
    const UiRect& box,
    f32 s,
    std::string_view selected_label,
    bool is_open,
    bool hovered,
    bool enabled
) {
    const auto th = modern_ui_theme();
    const f32 rx = snap_px(box.x);
    const f32 ry = snap_px(box.y);
    const f32 rw = snap_px(box.w);
    const f32 rh = snap_px(box.h);

    const auto& bg = !enabled ? th.surface_sunken : ((is_open || hovered) ? th.control_hover : th.control_bg);
    const auto& bd = !enabled ? th.border_subtle : (is_open ? th.accent : (hovered ? th.border_outer : th.border_subtle));
    hud.draw_rect(rx, ry, rw, rh, bg.r, bg.g, bg.b, bg.a);
    draw_modern_outline(hud, rx, ry, rw, rh, 1.0f, bd.r, bd.g, bd.b, enabled ? 0.95f : 0.50f);

    // Right chevron divider + indicator
    const f32 chev_w = snap_px(24.0f * s);
    hud.draw_rect(rx + rw - chev_w, ry + 3.0f, 1.0f, std::max(1.0f, rh - 6.0f),
                  th.border_subtle.r, th.border_subtle.g, th.border_subtle.b, 0.75f);
    const f32 cts = 0.72f * s;
    const std::string_view chev = is_open ? "^" : "v";
    const f32 ctw = hud.measure_text(chev, cts);
    const auto& cc = !enabled ? th.text_muted : (is_open ? th.accent : th.text_secondary);
    hud.draw_text(rx + rw - chev_w + snap_px((chev_w - ctw) * 0.5f),
                  ry + snap_px((rh - 15.0f * cts) * 0.5f), cts, chev, cc.r, cc.g, cc.b, enabled ? 1.0f : 0.55f);

    const f32 ts = 0.80f * s;
    const std::string clipped = hud.clip_text(selected_label, std::max(24.0f, rw - chev_w - 18.0f * s), ts);
    const auto& tc = !enabled ? th.text_muted : th.text_primary;
    hud.draw_text(rx + snap_px(10.0f * s), ry + snap_px((rh - 15.0f * ts) * 0.5f),
                  ts, clipped, tc.r, tc.g, tc.b, enabled ? 1.0f : 0.60f);
}

UiRect compute_modern_dropdown_menu_rect(
    const UiRect& anchor_box,
    f32 screen_h,
    f32 s,
    std::size_t option_count
) noexcept {
    const f32 item_h = snap_px(28.0f * s);
    const std::size_t vis_n = std::clamp<std::size_t>(option_count, 1u, 10u);
    const f32 menu_h = static_cast<f32>(vis_n) * item_h + 4.0f;
    f32 menu_y = snap_px(anchor_box.y + anchor_box.h + 2.0f);
    if (menu_y + menu_h > screen_h - 12.0f && anchor_box.y - menu_h - 2.0f >= 8.0f) {
        menu_y = snap_px(anchor_box.y - menu_h - 2.0f);
    }
    return UiRect{snap_px(anchor_box.x), menu_y, snap_px(anchor_box.w), menu_h};
}

void draw_modern_dropdown_menu(
    HudRenderer& hud,
    const UiRect& anchor_box,
    f32 s,
    std::span<const std::string> options,
    int selected_index,
    f32 mouse_x,
    f32 mouse_y
) {
    if (options.empty()) return;
    const auto th = modern_ui_theme();
    const UiRect mr = compute_modern_dropdown_menu_rect(anchor_box, hud.screen_height(), s, options.size());
    const f32 item_h = snap_px(28.0f * s);
    const std::size_t vis_n = std::min<std::size_t>(options.size(), 10u);

    // Floating drop shadow & solid popover backing
    hud.draw_rect(mr.x + 4.0f * s, mr.y + 4.0f * s, mr.w, mr.h, 0.0f, 0.0f, 0.0f, 0.55f);
    hud.draw_rect(mr.x, mr.y, mr.w, mr.h, 0.055f, 0.070f, 0.092f, 0.99f);
    draw_modern_outline(hud, mr.x, mr.y, mr.w, mr.h, 1.0f, th.accent.r, th.accent.g, th.accent.b, 0.92f);

    const f32 ts = 0.78f * s;
    for (std::size_t i = 0; i < vis_n; ++i) {
        const UiRect ir{mr.x + 2.0f, mr.y + 2.0f + static_cast<f32>(i) * item_h, mr.w - 4.0f, item_h};
        const bool is_sel = (static_cast<int>(i) == selected_index);
        const bool is_hov = ir.contains(mouse_x, mouse_y);
        if (is_hov) {
            hud.draw_rect(ir.x, ir.y, ir.w, ir.h, th.control_hover.r, th.control_hover.g, th.control_hover.b, 0.98f);
        } else if (is_sel) {
            hud.draw_rect(ir.x, ir.y, ir.w, ir.h, th.accent.r, th.accent.g, th.accent.b, 0.18f);
        }
        if (is_sel) {
            hud.draw_rect(ir.x, ir.y + 3.0f, 3.0f * s, ir.h - 6.0f, th.accent.r, th.accent.g, th.accent.b, 1.0f);
        }
        const std::string clipped = hud.clip_text(options[i], ir.w - 18.0f * s, ts);
        const auto& tc = is_sel ? th.accent : (is_hov ? th.text_primary : th.text_secondary);
        hud.draw_text(ir.x + snap_px(10.0f * s), ir.y + snap_px((ir.h - 15.0f * ts) * 0.5f),
                      ts, clipped, tc.r, tc.g, tc.b, 1.0f);
    }
}

int hit_test_modern_dropdown_menu(
    const UiRect& anchor_box,
    f32 screen_h,
    f32 s,
    std::size_t option_count,
    f32 mx,
    f32 my
) noexcept {
    if (option_count == 0u) return -1;
    const UiRect mr = compute_modern_dropdown_menu_rect(anchor_box, screen_h, s, option_count);
    if (!mr.contains(mx, my)) return -1;
    const f32 item_h = snap_px(28.0f * s);
    const std::size_t vis_n = std::min<std::size_t>(option_count, 10u);
    const int idx = static_cast<int>((my - (mr.y + 2.0f)) / std::max(1.0f, item_h));
    if (idx >= 0 && static_cast<std::size_t>(idx) < vis_n) {
        return idx;
    }
    return -2;
}

void draw_modern_keybind_badge(
    HudRenderer& hud,
    const UiRect& box,
    f32 s,
    std::string_view key_label,
    bool capturing,
    bool hovered
) {
    const auto th = modern_ui_theme();
    const f32 rx = snap_px(box.x);
    const f32 ry = snap_px(box.y);
    const f32 rw = snap_px(box.w);
    const f32 rh = snap_px(box.h);

    if (capturing) {
        hud.draw_rect(rx, ry, rw, rh, th.accent.r, th.accent.g, th.accent.b, 0.25f);
        draw_modern_outline(hud, rx, ry, rw, rh, 1.0f, th.accent.r, th.accent.g, th.accent.b, 1.0f);
    } else {
        const auto& bg = hovered ? th.control_hover : th.surface_sunken;
        const auto& bd = hovered ? th.accent : th.border_outer;
        hud.draw_rect(rx, ry, rw, rh, bg.r, bg.g, bg.b, 0.96f);
        draw_modern_outline(hud, rx, ry, rw, rh, 1.0f, bd.r, bd.g, bd.b, hovered ? 0.95f : 0.78f);
    }

    const std::string_view disp = capturing
        ? "Press any key..."
        : (key_label.empty() ? "Unbound" : key_label);
    const f32 ts = 0.78f * s;
    const std::string clipped = hud.clip_text(disp, rw - 14.0f * s, ts);
    const f32 tw = hud.measure_text(clipped, ts);
    const auto& tc = capturing ? th.accent : (key_label.empty() ? th.text_muted : th.text_primary);
    hud.draw_text(rx + snap_px((rw - tw) * 0.5f), ry + snap_px((rh - 15.0f * ts) * 0.5f),
                  ts, clipped, tc.r, tc.g, tc.b, 1.0f);
}

void draw_modern_scrollbar(
    HudRenderer& hud,
    const UiRect& track,
    f32 s,
    int scroll_offset,
    int visible_rows,
    int total_rows
) {
    if (total_rows <= visible_rows || visible_rows <= 0) return;
    const auto th = modern_ui_theme();
    const f32 tx = snap_px(track.x);
    const f32 ty = snap_px(track.y);
    const f32 tw = std::max(4.0f, snap_px(track.w));
    const f32 th_px = std::max(16.0f, snap_px(track.h));

    hud.draw_rect(tx, ty, tw, th_px, 0.03f, 0.04f, 0.055f, 0.75f);
    const f32 frac = std::clamp(static_cast<f32>(visible_rows) / static_cast<f32>(total_rows), 0.12f, 1.0f);
    const f32 thumb_h = std::max(snap_px(18.0f * s), snap_px(th_px * frac));
    const int max_scroll = std::max(1, total_rows - visible_rows);
    const f32 pos = std::clamp(static_cast<f32>(scroll_offset) / static_cast<f32>(max_scroll), 0.0f, 1.0f);
    const f32 thumb_y = snap_px(ty + (th_px - thumb_h) * pos);
    hud.draw_rect(tx, thumb_y, tw, thumb_h, th.accent.r, th.accent.g, th.accent.b, 0.85f);
}

} // namespace gsr::ui
