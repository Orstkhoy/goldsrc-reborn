#include "gsr/ui/hud_renderer.hpp"
#include "gsr/ui/ui_widgets.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

namespace gsr::ui {

namespace {

struct MenuLayout {
    f32 item_x = 0.0f;
    f32 item_w = 0.0f;
    f32 start_y = 0.0f;
    f32 row_h = 0.0f;
    f32 dlg_x = 0.0f;
    f32 dlg_y = 0.0f;
    f32 dlg_w = 0.0f;
    f32 dlg_h = 0.0f;
    std::size_t first_idx = 0;
    std::size_t vis_count = 0;
};

MenuLayout compute_menu_layout(const MainMenuState& menu, f32 screen_w, f32 screen_h) noexcept {
    MenuLayout lo{};
    const f32 ui_s = std::clamp(std::min(screen_w / 1280.0f, screen_h / 720.0f), 0.50f, 1.85f);

    if (!menu.is_dialog) {
        // Authentic Valve GoldSrc / VGUI2 bottom-left GameMenu.res layout over original TGA background!
        const bool compact = (menu.items.size() > 8u);
        lo.row_h = (compact ? 28.0f : 34.0f) * ui_s;
        lo.item_x = 64.0f * ui_s;
        lo.item_w = std::min(360.0f * ui_s, screen_w * 0.45f);
        const f32 bottom_margin = 76.0f * ui_s;
        const f32 max_list_h = std::max(lo.row_h, screen_h * 0.52f);
        const std::size_t max_vis = std::max<std::size_t>(1u, static_cast<std::size_t>(max_list_h / lo.row_h));
        lo.vis_count = std::min(menu.items.size(), max_vis);
        const f32 list_h = static_cast<f32>(lo.vis_count) * lo.row_h;
        lo.start_y = std::max(140.0f * ui_s, screen_h - bottom_margin - list_h);
    } else {
        // Authentic centered VGUI2 beveled dialog window (Options, New Game, Find Servers, etc.)
        lo.dlg_w = std::min(620.0f * ui_s, screen_w * 0.84f);
        lo.row_h = 32.0f * ui_s;
        const f32 max_body_h = std::max(lo.row_h * 4.0f, screen_h * 0.62f);
        const std::size_t max_vis = std::max<std::size_t>(1u, static_cast<std::size_t>(max_body_h / lo.row_h));
        lo.vis_count = std::min(menu.items.size(), max_vis);
        const f32 list_h = static_cast<f32>(std::max<std::size_t>(lo.vis_count, 3u)) * lo.row_h;
        lo.dlg_h = 84.0f * ui_s + list_h + 46.0f * ui_s;
        lo.dlg_x = (screen_w - lo.dlg_w) * 0.5f;
        lo.dlg_y = (screen_h - lo.dlg_h) * 0.5f;
        lo.item_x = lo.dlg_x + 18.0f * ui_s;
        lo.item_w = lo.dlg_w - 36.0f * ui_s;
        lo.start_y = lo.dlg_y + 74.0f * ui_s;
    }

    if (menu.items.size() > lo.vis_count && lo.vis_count > 0u) {
        const std::size_t sel = static_cast<std::size_t>(
            std::clamp(menu.selected_index, 0, static_cast<int>(menu.items.size() - 1u))
        );
        if (sel >= lo.vis_count) {
            lo.first_idx = sel - lo.vis_count + 1u;
        }
        if (lo.first_idx + lo.vis_count > menu.items.size()) {
            lo.first_idx = menu.items.size() - lo.vis_count;
        }
    }
    return lo;
}

} // namespace

void HudRenderer::draw_main_menu(const MainMenuState& menu) {
    if (!menu.visible) return;
    const std::size_t prev_limit = current_vert_limit_;
    current_vert_limit_ = kMaxHudVerts;

    const auto& sc = scheme_;
    const f32 ui_s = std::clamp(std::min(screen_w_ / 1280.0f, screen_h_ / 720.0f), 0.50f, 1.85f);

    // 1. Original Stitched `resource/background/800_*_loading.tga` full-screen backdrop!
    if (!menu.in_game) {
        if (has_bg_tex_) {
            draw_textured_rect(
                HudTexSlot::Background,
                0.0f, 0.0f, screen_w_, screen_h_,
                0.0f, 0.0f, 1.0f, 1.0f,
                1.0f, 1.0f, 1.0f, 1.0f,
                false
            );
            // Subtle bottom-left gradient scrim so original white GameMenu.res labels stay razor-sharp
            if (!menu.is_dialog) {
                draw_rect(0.0f, screen_h_ * 0.42f, std::min(460.0f * ui_s, screen_w_ * 0.52f),
                          screen_h_ * 0.58f, 0.0f, 0.0f, 0.0f, 0.32f);
            }
        } else {
            // Fallback dark atmospheric backdrop when no game folder is mounted yet
            draw_rect(0.0f, 0.0f, screen_w_, screen_h_,
                      sc.is_cstrike ? 0.09f : 0.05f,
                      sc.is_cstrike ? 0.11f : 0.05f,
                      sc.is_cstrike ? 0.08f : 0.055f, 1.0f);
        }
    } else {
        // In-game pause tint (lets the live 3D Vulkan world remain visible behind the VGUI2 menu!)
        draw_rect(0.0f, 0.0f, screen_w_, screen_h_, 0.0f, 0.0f, 0.0f, 0.48f);
    }

    const MenuLayout lo = compute_menu_layout(menu, screen_w_, screen_h_);

    if (!menu.is_dialog) {
        // Authentic Valve GoldSrc / VGUI2 Bottom-Left Main Menu (driven by resource/GameMenu.res!)
        // Only draw title lockup if no original TGA background is loaded (the TGA already has the iconic logo!)
        if (!has_bg_tex_) {
            draw_text(lo.item_x, 68.0f * ui_s, 2.90f * ui_s, menu.title,
                      sc.accent.r, sc.accent.g, sc.accent.b, 0.98f);
            draw_text(lo.item_x + 4.0f * ui_s, 122.0f * ui_s, 0.95f * ui_s, menu.subtitle,
                      sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.92f);
        }

        // Subtle status pill at top-right (non-intrusive, keeps original menu silhouette 100% authentic)
        if (!menu.folder_status.empty()) {
            const f32 st_w = std::min(520.0f * ui_s, screen_w_ * 0.55f);
            const f32 st_x = screen_w_ - st_w - 20.0f * ui_s;
            draw_rect(st_x, 16.0f * ui_s, st_w, 24.0f * ui_s, sc.window_bg.r, sc.window_bg.g, sc.window_bg.b, 0.72f);
            draw_text(st_x + 10.0f * ui_s, 21.0f * ui_s, 0.72f * ui_s, menu.folder_status,
                      sc.text_normal.r, sc.text_normal.g, sc.text_normal.b, 0.92f);
        }

        // Modern dark-glass bottom-left menu card with subtle left amber accent bar on hovered/selected item
        const auto th = modern_ui_theme();
        const f32 card_pad_x = 18.0f * ui_s;
        const f32 card_pad_y = 12.0f * ui_s;
        const f32 list_h = static_cast<f32>(lo.vis_count) * lo.row_h;
        draw_rect(lo.item_x - card_pad_x, lo.start_y - card_pad_y,
                  lo.item_w + card_pad_x * 2.0f, list_h + card_pad_y * 2.0f,
                  th.win_bg.r, th.win_bg.g, th.win_bg.b, menu.in_game ? 0.88f : 0.72f);
        draw_modern_outline(*this, lo.item_x - card_pad_x, lo.start_y - card_pad_y,
                            lo.item_w + card_pad_x * 2.0f, list_h + card_pad_y * 2.0f,
                            1.0f, th.border_subtle.r, th.border_subtle.g, th.border_subtle.b, 0.78f);

        const f32 text_s = (menu.items.size() > 8u ? 0.96f : 1.08f) * ui_s;
        for (std::size_t row = 0; row < lo.vis_count; ++row) {
            const std::size_t i = lo.first_idx + row;
            const bool sel = (static_cast<int>(i) == menu.selected_index);
            const f32 y = lo.start_y + static_cast<f32>(row) * lo.row_h;
            if (sel) {
                draw_rect(lo.item_x - 10.0f * ui_s, y + 1.0f * ui_s, lo.item_w + 20.0f * ui_s, lo.row_h - 2.0f * ui_s,
                          th.accent.r, th.accent.g, th.accent.b, 0.16f);
                draw_rect(lo.item_x - 10.0f * ui_s, y + 4.0f * ui_s, std::max(2.0f, std::floor(3.0f * ui_s)), lo.row_h - 8.0f * ui_s,
                          th.accent.r, th.accent.g, th.accent.b, 1.0f);
            }
            const f32 ty = std::floor(y + (lo.row_h - line_height(text_s)) * 0.5f + 0.5f);
            draw_text(lo.item_x + 1.5f * ui_s, ty + 1.5f * ui_s, text_s, menu.items[i], 0.0f, 0.0f, 0.0f, 0.75f);
            const auto& tc = sel ? th.accent : th.text_primary;
            draw_text(lo.item_x, ty, text_s, menu.items[i], tc.r, tc.g, tc.b, sel ? 1.0f : 0.92f);
        }

        if (!menu.hint_line.empty()) {
            draw_text(lo.item_x, screen_h_ - 32.0f * ui_s, 0.68f * ui_s, menu.hint_line,
                      sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.80f);
        }
    } else {
        // Centered Authentic VGUI2 Beveled Dialog Window (ClientScheme.res olive-green CS 1.6 or charcoal HL1)
        const std::string& wtitle = menu.dialog_title.empty() ? menu.subtitle : menu.dialog_title;
        draw_vgui_window(lo.dlg_x, lo.dlg_y, lo.dlg_w, lo.dlg_h, ui_s, wtitle);

        if (!menu.folder_status.empty()) {
            draw_text(lo.dlg_x + 18.0f * ui_s, lo.dlg_y + 42.0f * ui_s, 0.74f * ui_s,
                      menu.folder_status, sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.94f);
        }

        const f32 list_h = static_cast<f32>(std::max<std::size_t>(lo.vis_count, 3u)) * lo.row_h + 8.0f * ui_s;
        draw_vgui_panel(lo.item_x - 4.0f * ui_s, lo.start_y - 4.0f * ui_s, lo.item_w + 8.0f * ui_s, list_h, true);

        for (std::size_t row = 0; row < lo.vis_count; ++row) {
            const std::size_t i = lo.first_idx + row;
            const bool sel = (static_cast<int>(i) == menu.selected_index);
            const f32 y = lo.start_y + static_cast<f32>(row) * lo.row_h;
            draw_vgui_button(lo.item_x, y + 2.0f * ui_s, lo.item_w, lo.row_h - 4.0f * ui_s, ui_s, menu.items[i], sel);
        }

        if (!menu.hint_line.empty()) {
            draw_text(lo.dlg_x + 18.0f * ui_s, lo.dlg_y + lo.dlg_h - 28.0f * ui_s, 0.68f * ui_s,
                      menu.hint_line, sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.90f);
        }
    }

    current_vert_limit_ = prev_limit;
}

int HudRenderer::hit_test_main_menu(const MainMenuState& menu, f32 mouse_x, f32 mouse_y) const noexcept {
    if (!menu.visible || menu.items.empty()) return -1;
    const MenuLayout lo = compute_menu_layout(menu, screen_w_, screen_h_);
    if (mouse_x < lo.item_x - 8.0f || mouse_x > lo.item_x + lo.item_w + 8.0f) return -1;
    if (mouse_y < lo.start_y || lo.row_h <= 1e-3f) return -1;
    const int row = static_cast<int>((mouse_y - lo.start_y) / lo.row_h);
    if (row < 0 || static_cast<std::size_t>(row) >= lo.vis_count) return -1;
    return static_cast<int>(lo.first_idx + static_cast<std::size_t>(row));
}

void HudRenderer::draw_console_overlay(
    std::span<const std::string> history,
    std::string_view input_line,
    int scroll_offset,
    std::string_view autocomplete_hint
) {
    const std::size_t prev_limit = current_vert_limit_;
    const auto& sc = scheme_;
    const f32 ui_s = std::clamp(std::min(screen_w_ / 1280.0f, screen_h_ / 720.0f), 0.50f, 1.75f);
    const f32 pad = 24.0f * ui_s;
    const f32 w = screen_w_ - pad * 2.0f;
    const f32 h = screen_h_ * 0.48f;

    constexpr std::size_t kPromptReserveVerts = 800u;
    current_vert_limit_ = kMaxHudVerts;
    const std::string win_title = (scroll_offset > 0)
        ? ("CONSOLE  (" GSR_VERSION_LABEL ")  [SCROLL -" + std::to_string(scroll_offset) + " | PGDN]")
        : ("CONSOLE  (" GSR_VERSION_LABEL ")");
    draw_vgui_window(pad, pad, w, h, ui_s, win_title);
    const f32 panel_x = pad + 10.0f * ui_s;
    const f32 panel_y = pad + 38.0f * ui_s;
    const f32 panel_w = w - 20.0f * ui_s;
    const f32 panel_h = h - 82.0f * ui_s;
    draw_vgui_panel(panel_x, panel_y, panel_w, panel_h, true);

    const auto th = modern_ui_theme();
    current_vert_limit_ = (kMaxHudVerts > kPromptReserveVerts) ? (kMaxHudVerts - kPromptReserveVerts) : kMaxHudVerts;
    const f32 line_h = 18.0f * ui_s;
    const f32 hist_text_s = 0.78f * ui_s;
    const f32 hist_avail_w = std::max(40.0f, panel_w - 26.0f * ui_s);
    const std::size_t max_lines = static_cast<std::size_t>(std::max(1, static_cast<int>((panel_h - 12.0f * ui_s) / line_h)));

    std::vector<std::string_view> visual_lines;
    visual_lines.reserve(history.size());
    for (const auto& entry : history) {
        std::size_t pos = 0;
        while (pos <= entry.size()) {
            const std::size_t nl = entry.find('\n', pos);
            const std::size_t end = (nl == std::string::npos) ? entry.size() : nl;
            std::string_view seg(entry.data() + pos, end - pos);
            if (!seg.empty() && seg.back() == '\r') seg.remove_suffix(1u);
            visual_lines.push_back(seg);
            if (nl == std::string::npos) break;
            pos = nl + 1u;
        }
    }

    const std::size_t max_scroll = (visual_lines.size() > max_lines) ? (visual_lines.size() - max_lines) : 0u;
    const std::size_t clamped_scroll = std::min<std::size_t>(
        static_cast<std::size_t>(std::max(0, scroll_offset)), max_scroll
    );
    const std::size_t start_idx = max_scroll - clamped_scroll;
    const std::size_t end_idx = std::min<std::size_t>(visual_lines.size(), start_idx + max_lines);

    push_clip_rect(panel_x + 2.0f, panel_y + 2.0f, panel_w - 4.0f, panel_h - 4.0f);
    f32 y = panel_y + 6.0f * ui_s;
    for (std::size_t i = start_idx; i < end_idx; ++i) {
        if (vertices_.size() + 6u > current_vert_limit_) break;
        const std::string line_str = clip_text(visual_lines[i], hist_avail_w, hist_text_s);
        const bool is_cmd = !line_str.empty() && line_str[0] == ']';
        const auto& lc = is_cmd ? th.accent : th.text_primary;
        draw_text(panel_x + 10.0f * ui_s, std::floor(y + 0.5f), hist_text_s, line_str,
                  lc.r, lc.g, lc.b, is_cmd ? 0.98f : 0.90f);
        y += line_h;
    }
    pop_clip_rect();

    current_vert_limit_ = kMaxHudVerts;
    const f32 inp_box_x = pad + 10.0f * ui_s;
    const f32 inp_box_y = pad + h - 36.0f * ui_s;
    const f32 inp_box_w = w - 20.0f * ui_s;
    const f32 inp_box_h = 26.0f * ui_s;
    draw_vgui_panel(inp_box_x, inp_box_y, inp_box_w, inp_box_h, true);
    draw_modern_outline(*this, inp_box_x, inp_box_y, inp_box_w, inp_box_h, 1.0f,
                        th.accent.r, th.accent.g, th.accent.b, 0.55f);

    const f32 inp_text_s = 0.82f * ui_s;
    const f32 inp_avail_w = std::max(60.0f, inp_box_w - 20.0f * ui_s);
    std::string prompt_str = "] " + std::string(input_line) + "|";
    while (prompt_str.size() > 5u && measure_text(prompt_str, inp_text_s) > inp_avail_w) {
        prompt_str.erase(2u, 1u);
    }
    const f32 inp_ty = std::floor(inp_box_y + (inp_box_h - line_height(inp_text_s)) * 0.5f + 0.5f);
    draw_text(inp_box_x + 8.0f * ui_s, inp_ty, inp_text_s,
              prompt_str, th.accent.r, th.accent.g, th.accent.b, 1.0f);
    const f32 pw = measure_text(prompt_str, inp_text_s);
    if (!autocomplete_hint.empty() && pw + 24.0f * ui_s < inp_avail_w) {
        const f32 hx = inp_box_x + 16.0f * ui_s + pw;
        const std::string hint_clip = clip_text(autocomplete_hint, inp_avail_w - pw - 12.0f * ui_s, inp_text_s);
        draw_text(hx, inp_ty, inp_text_s, hint_clip, th.text_muted.r, th.text_muted.g, th.text_muted.b, 0.88f);
    }
    if (visual_lines.size() > max_lines) {
        const f32 sb_w = 6.0f * ui_s;
        const f32 sb_x = panel_x + panel_w - sb_w - 3.0f * ui_s;
        const f32 sb_y = panel_y + 3.0f * ui_s;
        const f32 sb_h = std::max(16.0f * ui_s, panel_h - 6.0f * ui_s);
        draw_rect(sb_x, sb_y, sb_w, sb_h, 0.03f, 0.04f, 0.05f, 0.55f);
        const f32 thumb_frac = std::clamp(
            static_cast<f32>(max_lines) / static_cast<f32>(visual_lines.size()), 0.10f, 1.0f
        );
        const f32 thumb_h = std::max(10.0f * ui_s, sb_h * thumb_frac);
        const f32 pos_frac = (max_scroll > 0u)
            ? (static_cast<f32>(start_idx) / static_cast<f32>(max_scroll))
            : 1.0f;
        const f32 thumb_y = sb_y + (sb_h - thumb_h) * pos_frac;
        draw_rect(sb_x, thumb_y, sb_w, thumb_h, sc.accent.r, sc.accent.g, sc.accent.b, 0.85f);
    }

    current_vert_limit_ = prev_limit;
}

} // namespace gsr::ui
