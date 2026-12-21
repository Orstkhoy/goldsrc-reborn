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

    // 0. Neutral GoldSrc Reborn Launcher UI (clean dark-slate game selector, not CS/HL1 themed)
    if (menu.is_launcher) {
        draw_rect(0.0f, 0.0f, screen_w_, screen_h_, 0.07f, 0.085f, 0.11f, 1.0f);
        draw_rect(0.0f, 0.0f, screen_w_, 64.0f * ui_s, 0.045f, 0.055f, 0.075f, 1.0f);
        draw_rect(0.0f, 64.0f * ui_s, screen_w_, 2.0f * ui_s, 0.24f, 0.56f, 0.92f, 0.92f);
        draw_text(28.0f * ui_s, 14.0f * ui_s, 1.25f * ui_s, "GOLDSRC REBORN", 0.95f, 0.97f, 1.0f, 1.0f);
        draw_text(28.0f * ui_s, 42.0f * ui_s, 0.68f * ui_s, menu.subtitle, 0.55f, 0.72f, 0.92f, 0.95f);

        const MenuLayout lo = compute_menu_layout(menu, screen_w_, screen_h_);
        const f32 card_pad = 20.0f * ui_s;
        const f32 px = lo.item_x - card_pad;
        const f32 py = lo.start_y - 44.0f * ui_s;
        const f32 pw = lo.item_w + card_pad * 2.0f;
        const f32 ph = static_cast<f32>(lo.vis_count) * lo.row_h + 76.0f * ui_s;
        draw_rect(px, py, pw, ph, 0.10f, 0.12f, 0.155f, 0.96f);
        draw_rect(px, py, pw, 2.0f * ui_s, 0.24f, 0.56f, 0.92f, 0.85f);
        draw_text(px + card_pad, py + 14.0f * ui_s, 0.85f * ui_s,
                  menu.dialog_title.empty() ? "SELECT GAME" : menu.dialog_title,
                  0.88f, 0.93f, 0.98f, 0.98f);

        for (std::size_t row = 0; row < lo.vis_count; ++row) {
            const std::size_t idx = lo.first_idx + row;
            const bool sel = (static_cast<int>(idx) == menu.selected_index);
            const f32 ry = lo.start_y + static_cast<f32>(row) * lo.row_h;
            const f32 rh = lo.row_h - 6.0f * ui_s;
            draw_rect(lo.item_x, ry, lo.item_w, rh,
                      sel ? 0.17f : 0.125f, sel ? 0.30f : 0.145f, sel ? 0.46f : 0.185f, 0.95f);
            if (sel) {
                draw_rect(lo.item_x, ry, 4.0f * ui_s, rh, 0.32f, 0.68f, 1.0f, 1.0f);
            }
            draw_text(lo.item_x + 16.0f * ui_s, ry + (rh - 14.0f * ui_s) * 0.5f, 0.88f * ui_s,
                      menu.items[idx], sel ? 1.0f : 0.86f, sel ? 1.0f : 0.90f, sel ? 1.0f : 0.94f, 1.0f);
        }

        if (!menu.folder_status.empty()) {
            draw_text(28.0f * ui_s, screen_h_ - 46.0f * ui_s, 0.70f * ui_s, menu.folder_status, 0.68f, 0.78f, 0.88f, 0.92f);
        }
        if (!menu.hint_line.empty()) {
            draw_text(28.0f * ui_s, screen_h_ - 24.0f * ui_s, 0.62f * ui_s, menu.hint_line, 0.50f, 0.58f, 0.68f, 0.88f);
        }
        current_vert_limit_ = prev_limit;
        return;
    }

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


namespace {

struct Rect2D {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 w = 0.0f;
    f32 h = 0.0f;
    [[nodiscard]] bool contains(f32 px, f32 py) const noexcept {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

struct LauncherLayoutMetrics {
    f32 s = 1.0f;
    f32 sidebar_w = 248.0f;
    f32 status_h = 34.0f;
    f32 content_x = 248.0f;
    f32 content_w = 1000.0f;
    f32 content_h = 686.0f;

    Rect2D tab_rects[4]{};
    Rect2D browse_btn{};
    Rect2D quit_btn{};

    // Library tab
    Rect2D hero_card{};
    Rect2D play_btn{};
    Rect2D steam_btn{};
    std::vector<Rect2D> game_cards;

    // Friends tab
    Rect2D profile_card{};
    f32 friends_hdr_y = 0.0f;
    Rect2D copy_tag_btn{};
    Rect2D edit_name_btn{};
    Rect2D add_friend_btn{};
    Rect2D add_input_box{};
    Rect2D add_submit_btn{};
    Rect2D add_cancel_btn{};
    std::vector<Rect2D> req_accept_btns;
    std::vector<Rect2D> req_decline_btns;
    std::vector<Rect2D> friend_cards;
    std::vector<Rect2D> friend_join_btns;
    std::vector<Rect2D> friend_invite_btns;
    std::vector<Rect2D> friend_remove_btns;

    // Graphics tab
    Rect2D gfx_left_card{};
    Rect2D gfx_right_card{};
    std::vector<Rect2D> gfx_left_rows;
    std::vector<Rect2D> gfx_right_rows;
    Rect2D gfx_reset_btn{};

    // Bug Report tab
    Rect2D bug_info_card{};
    Rect2D bug_save_btn{};
    Rect2D bug_github_btn{};
    Rect2D bug_copy_btn{};
};

LauncherLayoutMetrics compute_launcher_layout(const LauncherState& st, f32 sw, f32 sh) {
    LauncherLayoutMetrics m{};
    m.s = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.78f, 1.55f);
    const f32 s = m.s;

    const f32 max_sidebar_w = std::max(120.0f, sw * 0.28f);
    m.sidebar_w = std::clamp(246.0f * s, std::min(210.0f, max_sidebar_w), max_sidebar_w);
    m.status_h = 34.0f * s;
    m.content_x = m.sidebar_w;
    m.content_w = std::max(320.0f, sw - m.sidebar_w);
    m.content_h = std::max(240.0f, sh - m.status_h);

    // Sidebar tabs
    const f32 tab_x = 14.0f * s;
    const f32 tab_w = m.sidebar_w - 28.0f * s;
    const f32 tab_h = 42.0f * s;
    const f32 tab_y0 = 112.0f * s;
    for (int i = 0; i < 4; ++i) {
        m.tab_rects[i] = {tab_x, tab_y0 + static_cast<f32>(i) * (tab_h + 6.0f * s), tab_w, tab_h};
    }

    // Sidebar footer actions
    const f32 foot_h = 36.0f * s;
    m.quit_btn = {tab_x, m.content_h - foot_h - 14.0f * s, tab_w, foot_h};
    m.browse_btn = {tab_x, m.quit_btn.y - foot_h - 8.0f * s, tab_w, foot_h};

    const f32 pad = 28.0f * s;
    const f32 cx = m.content_x + pad;
    const f32 cw = std::max(260.0f, m.content_w - pad * 2.0f);

    if (st.active_tab == LauncherTab::Library) {
        const f32 max_hero_h = std::max(96.0f, m.content_h * 0.42f);
        const f32 hero_h = std::clamp(232.0f * s, std::min(185.0f, max_hero_h), max_hero_h);
        m.hero_card = {cx, pad, cw, hero_h};
        const f32 btn_h = 44.0f * s;
        const f32 play_w = std::min(220.0f * s, cw * 0.36f);
        const f32 steam_w = std::min(210.0f * s, cw * 0.36f);
        const f32 btn_y = m.hero_card.y + m.hero_card.h - btn_h - 22.0f * s;
        m.play_btn = {cx + 26.0f * s, btn_y, play_w, btn_h};
        m.steam_btn = {m.play_btn.x + m.play_btn.w + 14.0f * s, btn_y, steam_w, btn_h};

        const f32 grid_y = m.hero_card.y + m.hero_card.h + 44.0f * s;
        const int cols = (cw >= 780.0f * s) ? 3 : ((cw >= 460.0f * s) ? 2 : 1);
        const f32 gap = 16.0f * s;
        const f32 card_w = (cw - gap * static_cast<f32>(cols - 1)) / static_cast<f32>(cols);
        const f32 card_h = 112.0f * s;
        const std::size_t max_cards = std::min<std::size_t>(st.games.size(), 9u);
        m.game_cards.reserve(max_cards);
        for (std::size_t i = 0; i < max_cards; ++i) {
            const int col = static_cast<int>(i) % cols;
            const int row = static_cast<int>(i) / cols;
            const f32 gx = cx + static_cast<f32>(col) * (card_w + gap);
            const f32 gy = grid_y + static_cast<f32>(row) * (card_h + gap);
            if (gy + card_h > m.content_h - 12.0f * s) break;
            m.game_cards.push_back({gx, gy, card_w, card_h});
        }
    } else if (st.active_tab == LauncherTab::Friends) {
        const bool narrow_profile = (cw < 740.0f * s);
        m.profile_card = {cx, pad, cw, narrow_profile ? 128.0f * s : 88.0f * s};
        const f32 pbtn_h = 34.0f * s;
        const f32 pbtn_y = narrow_profile
            ? (m.profile_card.y + 82.0f * s)
            : (m.profile_card.y + (m.profile_card.h - pbtn_h) * 0.5f);
        const f32 gap_b = 8.0f * s;
        const f32 avail_w = narrow_profile ? (cw - 32.0f * s) : std::max(180.0f * s, cw - 300.0f * s);
        const f32 raw_total_w = (184.0f + 122.0f + 122.0f) * s + gap_b * 2.0f;
        const f32 bscale = std::min(1.0f, avail_w / raw_total_w);
        const f32 add_w = 184.0f * s * bscale;
        const f32 copy_w = 122.0f * s * bscale;
        const f32 edit_w = 122.0f * s * bscale;
        m.add_friend_btn = {cx + cw - add_w - 16.0f * s, pbtn_y, add_w, pbtn_h};
        m.copy_tag_btn = {m.add_friend_btn.x - copy_w - gap_b, pbtn_y, copy_w, pbtn_h};
        m.edit_name_btn = {m.copy_tag_btn.x - edit_w - gap_b, pbtn_y, edit_w, pbtn_h};

        f32 cur_y = m.profile_card.y + m.profile_card.h + 16.0f * s;
        if (st.add_friend_input_active || st.edit_name_input_active) {
            const f32 bar_h = 46.0f * s;
            const f32 sub_w = 108.0f * s;
            const f32 can_w = 96.0f * s;
            m.add_cancel_btn = {cx + cw - can_w, cur_y + 4.0f * s, can_w, bar_h - 8.0f * s};
            m.add_submit_btn = {m.add_cancel_btn.x - sub_w - 8.0f * s, cur_y + 4.0f * s, sub_w, bar_h - 8.0f * s};
            m.add_input_box = {cx, cur_y, std::max(140.0f, m.add_submit_btn.x - cx - 10.0f * s), bar_h};
            cur_y += bar_h + 16.0f * s;
        }

        if (!st.incoming_requests.empty()) {
            cur_y += 24.0f * s;
            const f32 rh = 52.0f * s;
            for (std::size_t i = 0; i < std::min<std::size_t>(st.incoming_requests.size(), 3u); ++i) {
                const f32 bw = 96.0f * s;
                const f32 bh = 32.0f * s;
                const f32 by = cur_y + (rh - bh) * 0.5f;
                m.req_decline_btns.push_back({cx + cw - bw - 14.0f * s, by, bw, bh});
                m.req_accept_btns.push_back({cx + cw - bw * 2.0f - 24.0f * s, by, bw, bh});
                cur_y += rh + 8.0f * s;
            }
            cur_y += 10.0f * s;
        }

        m.friends_hdr_y = cur_y;
        cur_y += 26.0f * s; // "FRIENDS" section title
        const f32 card_h = 64.0f * s;
        const f32 f_avail = std::max(140.0f * s, cw - 190.0f * s);
        const f32 f_scale = std::min(1.0f, f_avail / ((88.0f + 88.0f + 84.0f + 16.0f) * s));
        for (std::size_t i = 0; i < st.friends.size(); ++i) {
            if (cur_y + card_h > m.content_h - 14.0f * s) break;
            m.friend_cards.push_back({cx, cur_y, cw, card_h});
            const f32 bh = 32.0f * s;
            const f32 by = cur_y + (card_h - bh) * 0.5f;
            const f32 rem_w = 88.0f * s * f_scale;
            const f32 inv_w = 88.0f * s * f_scale;
            const f32 join_w = 84.0f * s * f_scale;
            const Rect2D rem_r{cx + cw - rem_w - 16.0f * s, by, rem_w, bh};
            const Rect2D inv_r{rem_r.x - inv_w - 8.0f * s, by, inv_w, bh};
            const Rect2D join_r{inv_r.x - join_w - 8.0f * s, by, join_w, bh};
            m.friend_remove_btns.push_back(rem_r);
            m.friend_invite_btns.push_back(inv_r);
            m.friend_join_btns.push_back(join_r);
            cur_y += card_h + 10.0f * s;
        }
    } else if (st.active_tab == LauncherTab::Graphics) {
        const f32 top_y = pad + 40.0f * s;
        const f32 foot_h_g = 46.0f * s;
        const f32 card_h = std::max(200.0f, m.content_h - top_y - foot_h_g - 22.0f * s);
        const f32 gap = 18.0f * s;
        const f32 col_w = (cw - gap) * 0.5f;
        m.gfx_left_card = {cx, top_y, col_w, card_h};
        m.gfx_right_card = {cx + col_w + gap, top_y, col_w, card_h};

        auto fill_rows = [&](const Rect2D& card, std::size_t count, std::vector<Rect2D>& out) {
            const f32 ry0 = card.y + 46.0f * s;
            const f32 avail = std::max(80.0f, card.h - 58.0f * s);
            const f32 row_h = std::min(44.0f * s, avail / std::max<f32>(1.0f, static_cast<f32>(count)));
            for (std::size_t i = 0; i < count; ++i) {
                out.push_back({card.x + 14.0f * s, ry0 + static_cast<f32>(i) * row_h, card.w - 28.0f * s, row_h - 6.0f * s});
            }
        };
        fill_rows(m.gfx_left_card, st.gfx_left.size(), m.gfx_left_rows);
        fill_rows(m.gfx_right_card, st.gfx_right.size(), m.gfx_right_rows);

        m.gfx_reset_btn = {cx, m.content_h - foot_h_g - 6.0f * s, 236.0f * s, 38.0f * s};
    } else if (st.active_tab == LauncherTab::BugReport) {
        const f32 top_y = pad + 40.0f * s;
        const f32 info_h = std::min(264.0f * s, m.content_h * 0.50f);
        m.bug_info_card = {cx, top_y, cw, info_h};
        const f32 btn_y = m.bug_info_card.y + m.bug_info_card.h + 22.0f * s;
        const f32 gap = 14.0f * s;
        const f32 bw = (cw - gap * 2.0f) / 3.0f;
        const f32 bh = 54.0f * s;
        m.bug_save_btn = {cx, btn_y, bw, bh};
        m.bug_github_btn = {cx + bw + gap, btn_y, bw, bh};
        m.bug_copy_btn = {cx + (bw + gap) * 2.0f, btn_y, bw, bh};
    }

    return m;
}



} // namespace

void HudRenderer::draw_launcher(const LauncherState& st) {
    if (!st.visible) return;
    const std::size_t prev_limit = current_vert_limit_;
    current_vert_limit_ = kMaxHudVerts;

    const LauncherLayoutMetrics lo = compute_launcher_layout(st, screen_w_, screen_h_);
    const f32 s = lo.s;

    auto draw_card_border = [&](const Rect2D& r, f32 br, f32 bg, f32 bb, f32 ba) {
        const f32 t = std::max(1.0f, 1.2f * s);
        draw_rect(r.x, r.y, r.w, t, br, bg, bb, ba);
        draw_rect(r.x, r.y + r.h - t, r.w, t, br, bg, bb, ba);
        draw_rect(r.x, r.y, t, r.h, br, bg, bb, ba);
        draw_rect(r.x + r.w - t, r.y, t, r.h, br, bg, bb, ba);
    };

    auto draw_pill_btn = [&](const Rect2D& r, std::string_view label, bool primary, bool hovered,
                             f32 ar = 0.23f, f32 ag = 0.51f, f32 ab = 0.96f) {
        if (primary) {
            const f32 boost = hovered ? 0.08f : 0.0f;
            draw_rect(r.x, r.y, r.w, r.h, std::min(1.0f, ar + boost), std::min(1.0f, ag + boost), std::min(1.0f, ab + boost), 1.0f);
            draw_card_border(r, std::min(1.0f, ar + 0.22f), std::min(1.0f, ag + 0.22f), std::min(1.0f, ab + 0.22f), 0.90f);
        } else {
            draw_rect(r.x, r.y, r.w, r.h, hovered ? 0.16f : 0.11f, hovered ? 0.21f : 0.15f, hovered ? 0.29f : 0.21f, 1.0f);
            draw_card_border(r, hovered ? 0.34f : 0.20f, hovered ? 0.44f : 0.27f, hovered ? 0.60f : 0.38f, 0.95f);
        }
        const f32 ts = 0.78f * s;
        const std::string lbl = clip_text(label, r.w - 16.0f * s, ts);
        const f32 tw = measure_text(lbl, ts);
        const f32 tx = std::floor(r.x + std::max(8.0f * s, (r.w - tw) * 0.5f) + 0.5f);
        const f32 ty = std::floor(r.y + (r.h - line_height(ts)) * 0.5f + 0.5f);
        draw_text(tx, ty, ts, lbl, primary ? 1.0f : 0.92f, primary ? 1.0f : 0.94f, primary ? 1.0f : 0.98f, 1.0f);
    };

    // 1. Full-window modern dark-slate canvas (#0D1117) + subtle top glow
    draw_rect(0.0f, 0.0f, screen_w_, screen_h_, 0.051f, 0.067f, 0.090f, 1.0f);
    draw_rect(lo.content_x, 0.0f, lo.content_w, 180.0f * s, 0.09f, 0.14f, 0.24f, 0.22f);

    // 2. Left Sidebar (#121822) + subtle right divider
    draw_rect(0.0f, 0.0f, lo.sidebar_w, lo.content_h, 0.075f, 0.098f, 0.137f, 1.0f);
    draw_rect(lo.sidebar_w - 1.0f, 0.0f, 1.0f, lo.content_h, 0.17f, 0.22f, 0.31f, 0.95f);

    // Brand header
    draw_rect(14.0f * s, 20.0f * s, 4.0f * s, 46.0f * s, 0.96f, 0.62f, 0.12f, 1.0f);
    draw_text(28.0f * s, 22.0f * s, 1.06f * s, "GOLDSRC", 0.96f, 0.97f, 1.0f, 1.0f);
    draw_text(28.0f * s, 44.0f * s, 0.88f * s, "REBORN", 0.96f, 0.65f, 0.18f, 1.0f);
    // Version + live backend badge
    const std::string badge = st.version_label + "  |  " + st.backend_name;
    draw_rect(14.0f * s, 74.0f * s, lo.sidebar_w - 28.0f * s, 22.0f * s, 0.10f, 0.14f, 0.21f, 1.0f);
    draw_text(22.0f * s, 78.0f * s, 0.62f * s, clip_text(badge, lo.sidebar_w - 40.0f * s, 0.62f * s),
              0.56f, 0.78f, 0.98f, 0.95f);

    // 4 Navigation Tabs
    const char* tab_names[4] = {"LIBRARY", "FRIENDS", "GRAPHICS", "BUG REPORT"};
    for (int i = 0; i < 4; ++i) {
        const Rect2D& r = lo.tab_rects[i];
        const bool active = (static_cast<int>(st.active_tab) == i);
        const bool hover = r.contains(st.mouse_x, st.mouse_y);
        if (active) {
            draw_rect(r.x, r.y, r.w, r.h, 0.13f, 0.21f, 0.34f, 1.0f);
            draw_rect(r.x, r.y + 6.0f * s, 3.5f * s, r.h - 12.0f * s, 0.29f, 0.62f, 1.0f, 1.0f);
        } else if (hover) {
            draw_rect(r.x, r.y, r.w, r.h, 0.11f, 0.15f, 0.22f, 0.95f);
        }
        std::string label = tab_names[i];
        if (i == 1 && (!st.friends.empty() || !st.incoming_requests.empty())) {
            label += " (" + std::to_string(st.friends.size()) + ")";
        }
        draw_text(r.x + 16.0f * s, r.y + (r.h - 13.0f * s) * 0.5f, 0.80f * s, label,
                  active ? 1.0f : (hover ? 0.94f : 0.74f),
                  active ? 1.0f : (hover ? 0.96f : 0.79f),
                  active ? 1.0f : (hover ? 1.0f : 0.87f), 1.0f);
    }

    // Sidebar footer buttons
    draw_pill_btn(lo.browse_btn, "GAME FOLDER...", false, lo.browse_btn.contains(st.mouse_x, st.mouse_y));
    draw_pill_btn(lo.quit_btn, "QUIT", false, lo.quit_btn.contains(st.mouse_x, st.mouse_y));

    // 3. Active Tab Content
    const f32 pad = 28.0f * s;
    const f32 cx = lo.content_x + pad;

    if (st.active_tab == LauncherTab::Library) {
        // Hero Banner Card
        const Rect2D& hc = lo.hero_card;
        draw_rect(hc.x, hc.y, hc.w, hc.h, 0.095f, 0.125f, 0.180f, 1.0f);
        if (has_bg_tex_ && !st.games.empty()) {
            draw_textured_rect(HudTexSlot::Background, hc.x, hc.y, hc.w, hc.h, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.34f, false);
            draw_rect(hc.x, hc.y, hc.w, hc.h, 0.05f, 0.07f, 0.11f, 0.55f);
        }
        draw_rect(hc.x, hc.y, hc.w, 3.0f * s, 0.96f, 0.62f, 0.12f, 0.95f);
        draw_card_border(hc, 0.19f, 0.25f, 0.35f, 0.95f);

        if (!st.games.empty()) {
            const int sel = std::clamp(st.selected_game, 0, static_cast<int>(st.games.size()) - 1);
            const auto& g = st.games[static_cast<std::size_t>(sel)];
            draw_text(hc.x + 26.0f * s, hc.y + 22.0f * s, 0.66f * s, "READY TO LAUNCH", 0.96f, 0.68f, 0.22f, 0.95f);
            draw_text(hc.x + 26.0f * s, hc.y + 46.0f * s, 1.65f * s,
                      clip_text(g.display_name, hc.w - 52.0f * s, 1.65f * s), 0.98f, 0.99f, 1.0f, 1.0f);
            const std::string meta = "MOD: " + g.dir_name + "   |   " + std::to_string(g.map_count) + " MAPS   |   NATIVE GAME UI";
            draw_text(hc.x + 26.0f * s, hc.y + 94.0f * s, 0.74f * s,
                      clip_text(meta, hc.w - 52.0f * s, 0.74f * s), 0.68f, 0.78f, 0.90f, 0.95f);
            draw_text(hc.x + 26.0f * s, hc.y + 118.0f * s, 0.62f * s,
                      clip_text(g.folder_path, hc.w - 52.0f * s, 0.62f * s), 0.48f, 0.57f, 0.68f, 0.92f);

            draw_pill_btn(lo.play_btn, "PLAY " + g.display_name, true,
                          lo.play_btn.contains(st.mouse_x, st.mouse_y), 0.14f, 0.58f, 0.32f);
            draw_pill_btn(lo.steam_btn, "AUTO-DETECT STEAM", false,
                          lo.steam_btn.contains(st.mouse_x, st.mouse_y));
        } else {
            draw_text(hc.x + 26.0f * s, hc.y + 26.0f * s, 0.68f * s, "WELCOME TO GOLDSRC REBORN", 0.96f, 0.68f, 0.22f, 0.95f);
            draw_text(hc.x + 26.0f * s, hc.y + 54.0f * s, 1.32f * s, "SELECT YOUR HALF-LIFE FOLDER", 0.98f, 0.99f, 1.0f, 1.0f);
            draw_text(hc.x + 26.0f * s, hc.y + 92.0f * s, 0.72f * s,
                      "POINT TO YOUR HALF-LIFE INSTALL TO DISCOVER VALVE, CSTRIKE & MODS.", 0.68f, 0.76f, 0.86f, 0.95f);
            draw_pill_btn(lo.play_btn, "BROWSE FOLDER...", true, lo.play_btn.contains(st.mouse_x, st.mouse_y));
            draw_pill_btn(lo.steam_btn, "AUTO-DETECT STEAM", false, lo.steam_btn.contains(st.mouse_x, st.mouse_y));
        }

        // Installed Games Grid
        const f32 grid_hdr_y = hc.y + hc.h + 18.0f * s;
        draw_text(cx, grid_hdr_y, 0.74f * s,
                  "INSTALLED GAMES & MODS (" + std::to_string(st.games.size()) + ")", 0.72f, 0.80f, 0.90f, 0.95f);

        for (std::size_t i = 0; i < lo.game_cards.size(); ++i) {
            const Rect2D& r = lo.game_cards[i];
            const auto& g = st.games[i];
            const bool sel = (static_cast<int>(i) == st.selected_game);
            const bool hov = r.contains(st.mouse_x, st.mouse_y);

            draw_rect(r.x, r.y, r.w, r.h,
                      sel ? 0.135f : (hov ? 0.115f : 0.090f),
                      sel ? 0.185f : (hov ? 0.150f : 0.118f),
                      sel ? 0.275f : (hov ? 0.215f : 0.168f), 1.0f);

            // Distinct accent bar per classic game
            f32 ar = 0.56f, ag = 0.42f, ab = 0.96f;
            if (g.dir_name == "valve") { ar = 0.96f; ag = 0.62f; ab = 0.12f; }
            else if (g.dir_name == "cstrike" || g.dir_name == "czero") { ar = 0.22f; ag = 0.68f; ab = 0.96f; }
            else if (g.dir_name == "gearbox") { ar = 0.18f; ag = 0.78f; ab = 0.42f; }
            else if (g.dir_name == "bshift") { ar = 0.36f; ag = 0.48f; ab = 0.96f; }
            draw_rect(r.x, r.y, r.w, 3.5f * s, ar, ag, ab, 1.0f);
            draw_card_border(r, sel ? ar : 0.18f, sel ? ag : 0.24f, sel ? ab : 0.34f, sel ? 0.95f : 0.85f);

            draw_text(r.x + 16.0f * s, r.y + 18.0f * s, 0.92f * s,
                      clip_text(g.display_name, r.w - 32.0f * s, 0.92f * s), 0.98f, 0.99f, 1.0f, 1.0f);
            draw_text(r.x + 16.0f * s, r.y + 48.0f * s, 0.68f * s,
                      "MOD: " + g.dir_name, 0.62f, 0.72f, 0.84f, 0.92f);
            draw_text(r.x + 16.0f * s, r.y + 74.0f * s, 0.66f * s,
                      std::to_string(g.map_count) + " MAPS  |  " + (sel ? "SELECTED" : "CLICK TO SELECT"),
                      sel ? ar : 0.50f, sel ? ag : 0.60f, sel ? ab : 0.72f, 0.95f);
        }
    } else if (st.active_tab == LauncherTab::Friends) {
        // Profile Header Card
        const Rect2D& pc = lo.profile_card;
        draw_rect(pc.x, pc.y, pc.w, pc.h, 0.095f, 0.125f, 0.180f, 1.0f);
        draw_card_border(pc, 0.19f, 0.25f, 0.35f, 0.95f);

        // Avatar badge
        const f32 av = 50.0f * s;
        const f32 av_x = pc.x + 18.0f * s;
        const f32 av_y = pc.y + 19.0f * s;
        draw_rect(av_x, av_y, av, av, 0.18f, 0.36f, 0.68f, 1.0f);
        draw_card_border({av_x, av_y, av, av}, 0.38f, 0.62f, 0.98f, 0.95f);
        std::string init = st.local_display_name.empty() ? "P" : st.local_display_name.substr(0, 2);
        draw_text(av_x + 12.0f * s, av_y + 15.0f * s, 1.15f * s, init, 1.0f, 1.0f, 1.0f, 1.0f);

        // Presence dot + name + relay status
        draw_rect(av_x + av + 16.0f * s, pc.y + 24.0f * s, 9.0f * s, 9.0f * s, 0.20f, 0.82f, 0.48f, 1.0f);
        draw_text(av_x + av + 32.0f * s, pc.y + 20.0f * s, 0.96f * s, st.local_account_id, 0.98f, 0.99f, 1.0f, 1.0f);
        draw_text(av_x + av + 16.0f * s, pc.y + 50.0f * s, 0.66f * s,
                  st.relay_connected ? "ONLINE  |  RELAY CONNECTED" : "ONLINE  |  LOCAL & LAN FRIENDS",
                  0.56f, 0.72f, 0.86f, 0.92f);

        draw_pill_btn(lo.edit_name_btn, "EDIT NAME", st.edit_name_input_active, lo.edit_name_btn.contains(st.mouse_x, st.mouse_y));
        draw_pill_btn(lo.copy_tag_btn, "COPY TAG", false, lo.copy_tag_btn.contains(st.mouse_x, st.mouse_y));
        draw_pill_btn(lo.add_friend_btn, "+ ADD FRIEND / CODE", true, lo.add_friend_btn.contains(st.mouse_x, st.mouse_y));

        // Inline Add Friend / Join Code bar
        if (st.add_friend_input_active || st.edit_name_input_active) {
            draw_rect(lo.add_input_box.x, lo.add_input_box.y, lo.add_input_box.w, lo.add_input_box.h, 0.06f, 0.08f, 0.12f, 1.0f);
            draw_card_border(lo.add_input_box, 0.28f, 0.56f, 0.96f, 1.0f);
            const std::string prompt = st.add_friend_input.empty()
                ? (st.edit_name_input_active
                    ? "TYPE NEW NICKNAME AND PRESS ENTER..."
                    : "TYPE NAME#1234 OR GSR-XXXX-XXXX-XXXXX INVITE CODE...")
                : (st.add_friend_input + "_");
            draw_text(lo.add_input_box.x + 14.0f * s, lo.add_input_box.y + 15.0f * s, 0.78f * s,
                      clip_text(prompt, lo.add_input_box.w - 24.0f * s, 0.78f * s),
                      st.add_friend_input.empty() ? 0.45f : 0.98f,
                      st.add_friend_input.empty() ? 0.54f : 0.99f,
                      st.add_friend_input.empty() ? 0.66f : 1.0f, 1.0f);
            draw_pill_btn(lo.add_submit_btn, "ADD / JOIN", true, lo.add_submit_btn.contains(st.mouse_x, st.mouse_y), 0.14f, 0.58f, 0.32f);
            draw_pill_btn(lo.add_cancel_btn, "CANCEL", false, lo.add_cancel_btn.contains(st.mouse_x, st.mouse_y));
        }

        // Incoming Friend Requests
        if (!st.incoming_requests.empty() && !lo.req_accept_btns.empty()) {
            const f32 ry_hdr = lo.req_accept_btns[0].y - 30.0f * s;
            draw_text(cx, ry_hdr, 0.72f * s, "INCOMING REQUESTS", 0.96f, 0.72f, 0.24f, 0.95f);
            for (std::size_t i = 0; i < lo.req_accept_btns.size(); ++i) {
                const auto& req = st.incoming_requests[i];
                const f32 row_y = lo.req_accept_btns[i].y - 10.0f * s;
                const Rect2D row_r{cx, row_y, pc.w, 52.0f * s};
                draw_rect(row_r.x, row_r.y, row_r.w, row_r.h, 0.11f, 0.14f, 0.20f, 1.0f);
                draw_card_border(row_r, 0.36f, 0.30f, 0.18f, 0.90f);
                draw_text(row_r.x + 16.0f * s, row_r.y + 18.0f * s, 0.80f * s,
                          req.from_name + " (" + req.from_account_id + ")", 0.96f, 0.97f, 1.0f, 1.0f);
                draw_pill_btn(lo.req_accept_btns[i], "ACCEPT", true, lo.req_accept_btns[i].contains(st.mouse_x, st.mouse_y), 0.14f, 0.58f, 0.32f);
                draw_pill_btn(lo.req_decline_btns[i], "DECLINE", false, lo.req_decline_btns[i].contains(st.mouse_x, st.mouse_y));
            }
        }

        // Friends List Cards
        const f32 list_hdr_y = lo.friends_hdr_y;
        draw_text(cx, list_hdr_y, 0.74f * s,
                  "FRIENDS (" + std::to_string(st.friends.size()) + ")", 0.72f, 0.80f, 0.90f, 0.95f);

        if (st.friends.empty()) {
            const Rect2D emp{cx, list_hdr_y + 26.0f * s, pc.w, 120.0f * s};
            draw_rect(emp.x, emp.y, emp.w, emp.h, 0.085f, 0.112f, 0.160f, 1.0f);
            draw_card_border(emp, 0.17f, 0.23f, 0.32f, 0.90f);
            draw_text(emp.x + 24.0f * s, emp.y + 30.0f * s, 0.88f * s, "NO FRIENDS ADDED YET", 0.90f, 0.93f, 0.98f, 1.0f);
            draw_text(emp.x + 24.0f * s, emp.y + 62.0f * s, 0.68f * s,
                      "CLICK + ADD FRIEND / CODE TO ADD A PLAYER#XXXX OR JOIN VIA GSR- INVITE CODE.",
                      0.56f, 0.66f, 0.78f, 0.95f);
        } else {
            for (std::size_t i = 0; i < lo.friend_cards.size(); ++i) {
                const Rect2D& r = lo.friend_cards[i];
                const auto& fr = st.friends[i];
                const bool hov = r.contains(st.mouse_x, st.mouse_y);
                draw_rect(r.x, r.y, r.w, r.h, hov ? 0.115f : 0.090f, hov ? 0.150f : 0.118f, hov ? 0.215f : 0.168f, 1.0f);
                draw_card_border(r, hov ? 0.28f : 0.17f, hov ? 0.37f : 0.23f, hov ? 0.52f : 0.33f, 0.95f);

                // Presence dot color
                f32 dr = 0.45f, dg = 0.52f, db = 0.62f;
                if (fr.presence == 3u || fr.presence == 4u) { dr = 0.20f; dg = 0.84f; db = 0.48f; }
                else if (fr.presence == 1u) { dr = 0.28f; dg = 0.74f; db = 0.98f; }
                else if (fr.presence == 2u) { dr = 0.96f; dg = 0.70f; db = 0.20f; }

                draw_rect(r.x + 18.0f * s, r.y + (r.h - 10.0f * s) * 0.5f, 10.0f * s, 10.0f * s, dr, dg, db, 1.0f);
                const f32 text_max_w = std::max(120.0f, lo.friend_join_btns[i].x - (r.x + 42.0f * s) - 12.0f * s);
                draw_text(r.x + 40.0f * s, r.y + 13.0f * s, 0.84f * s,
                          clip_text(fr.display_name + "  [" + fr.account_id + "]", text_max_w, 0.84f * s),
                          0.97f, 0.98f, 1.0f, 1.0f);
                draw_text(r.x + 40.0f * s, r.y + 37.0f * s, 0.64f * s,
                          clip_text(fr.status_text, text_max_w, 0.64f * s), dr, dg, db, 0.95f);

                if (!fr.join_address.empty()) {
                    draw_pill_btn(lo.friend_join_btns[i], "JOIN", true, lo.friend_join_btns[i].contains(st.mouse_x, st.mouse_y), 0.14f, 0.58f, 0.32f);
                }
                draw_pill_btn(lo.friend_invite_btns[i], "INVITE", false, lo.friend_invite_btns[i].contains(st.mouse_x, st.mouse_y));
                draw_pill_btn(lo.friend_remove_btns[i], "REMOVE", false, lo.friend_remove_btns[i].contains(st.mouse_x, st.mouse_y));
            }
        }
    } else if (st.active_tab == LauncherTab::Graphics) {
        draw_text(cx, pad, 1.12f * s, "ENGINE GRAPHICS & DISPLAY", 0.98f, 0.99f, 1.0f, 1.0f);

        auto draw_gfx_card = [&](const Rect2D& card, std::string_view hdr,
                                 const std::vector<LauncherGraphicRow>& rows,
                                 const std::vector<Rect2D>& rects) {
            draw_rect(card.x, card.y, card.w, card.h, 0.090f, 0.118f, 0.168f, 1.0f);
            draw_rect(card.x, card.y, card.w, 3.0f * s, 0.24f, 0.54f, 0.96f, 0.95f);
            draw_card_border(card, 0.18f, 0.24f, 0.34f, 0.95f);
            draw_text(card.x + 16.0f * s, card.y + 16.0f * s, 0.74f * s, hdr, 0.66f, 0.80f, 0.98f, 0.95f);

            for (std::size_t i = 0; i < rects.size() && i < rows.size(); ++i) {
                const Rect2D& r = rects[i];
                const bool hov = r.contains(st.mouse_x, st.mouse_y);
                draw_rect(r.x, r.y, r.w, r.h, hov ? 0.145f : 0.112f, hov ? 0.195f : 0.145f, hov ? 0.280f : 0.205f, 1.0f);
                draw_card_border(r, hov ? 0.30f : 0.19f, hov ? 0.54f : 0.26f, hov ? 0.92f : 0.36f, 0.90f);
                const f32 ty = r.y + (r.h - 13.0f * s) * 0.5f;
                draw_text(r.x + 12.0f * s, ty, 0.72f * s, rows[i].label, 0.76f, 0.83f, 0.92f, 1.0f);
                const f32 vs = 0.74f * s;
                const std::string val = clip_text(rows[i].value, r.w * 0.48f, vs);
                const f32 vw = measure_text(val, vs);
                draw_text(std::floor(r.x + r.w - vw - 12.0f * s + 0.5f), ty, vs, val,
                          rows[i].highlight ? 0.98f : 0.42f,
                          rows[i].highlight ? 0.72f : 0.84f,
                          rows[i].highlight ? 0.22f : 1.0f, 1.0f);
            }
        };

        draw_gfx_card(lo.gfx_left_card, "DISPLAY & RENDERER", st.gfx_left, lo.gfx_left_rows);
        draw_gfx_card(lo.gfx_right_card, "VISUALS & TELEMETRY", st.gfx_right, lo.gfx_right_rows);

        draw_pill_btn(lo.gfx_reset_btn, "RESET ENGINE GRAPHICS", false, lo.gfx_reset_btn.contains(st.mouse_x, st.mouse_y));
        draw_text(lo.gfx_reset_btn.x + lo.gfx_reset_btn.w + 18.0f * s,
                  lo.gfx_reset_btn.y + 12.0f * s, 0.66f * s,
                  "SAVED AUTOMATICALLY TO GSR_ENGINE.CFG (PER-GAME BINDS STAY IN <MOD>/GSR_CONFIG.CFG)",
                  0.52f, 0.62f, 0.74f, 0.92f);
    } else if (st.active_tab == LauncherTab::BugReport) {
        draw_text(cx, pad, 1.12f * s, "BUG REPORT & DIAGNOSTICS", 0.98f, 0.99f, 1.0f, 1.0f);

        const Rect2D& ic = lo.bug_info_card;
        draw_rect(ic.x, ic.y, ic.w, ic.h, 0.090f, 0.118f, 0.168f, 1.0f);
        draw_rect(ic.x, ic.y, ic.w, 3.0f * s, 0.96f, 0.48f, 0.22f, 0.95f);
        draw_card_border(ic, 0.18f, 0.24f, 0.34f, 0.95f);
        draw_text(ic.x + 20.0f * s, ic.y + 18.0f * s, 0.74f * s, "SESSION & SYSTEM DIAGNOSTICS", 0.96f, 0.68f, 0.28f, 0.95f);

        const std::pair<const char*, std::string> rows[] = {
            {"VERSION", st.version_label + " (" + st.platform_label + ")"},
            {"ACTIVE BACKEND", st.backend_name},
            {"DISPLAY", st.resolution_label + "  |  " + st.display_mode_label},
            {"GAME FOLDER", st.root_folder_label.empty() ? "(NOT SET)" : st.root_folder_label},
            {"LAST MAP / POS", st.last_map_label.empty() ? "NONE (IN LAUNCHER)" : (st.last_map_label + "  " + st.last_pos_label)},
        };
        f32 ry = ic.y + 52.0f * s;
        for (const auto& [k, v] : rows) {
            draw_text(ic.x + 20.0f * s, ry, 0.72f * s, k, 0.56f, 0.66f, 0.78f, 0.95f);
            draw_text(ic.x + 190.0f * s, ry, 0.74f * s,
                      clip_text(v, ic.w - 210.0f * s, 0.74f * s), 0.94f, 0.96f, 1.0f, 1.0f);
            ry += 34.0f * s;
        }

        draw_pill_btn(lo.bug_save_btn, "SAVE DIAGNOSTIC FILE", true, lo.bug_save_btn.contains(st.mouse_x, st.mouse_y), 0.14f, 0.58f, 0.32f);
        draw_pill_btn(lo.bug_github_btn, "OPEN GITHUB ISSUE", true, lo.bug_github_btn.contains(st.mouse_x, st.mouse_y), 0.23f, 0.51f, 0.96f);
        draw_pill_btn(lo.bug_copy_btn, "COPY SYSTEM INFO", false, lo.bug_copy_btn.contains(st.mouse_x, st.mouse_y));

        draw_text(cx, lo.bug_save_btn.y + lo.bug_save_btn.h + 22.0f * s, 0.68f * s,
                  "TIP: PRESS F10 ANYTIME IN-GAME TO CAPTURE YOUR EXACT MAP, COORDINATES & CONSOLE LOG.",
                  0.60f, 0.72f, 0.86f, 0.92f);
    }

    // 4. Bottom Status Bar
    const f32 sb_y = screen_h_ - lo.status_h;
    draw_rect(0.0f, sb_y, screen_w_, lo.status_h, 0.062f, 0.082f, 0.115f, 1.0f);
    draw_rect(0.0f, sb_y, screen_w_, 1.0f, 0.17f, 0.22f, 0.31f, 0.95f);
    const std::string left_st = !st.status_notice.empty()
        ? st.status_notice
        : (st.backend_name + "  |  " + st.resolution_label + "  |  " + st.display_mode_label);
    draw_text(16.0f * s, sb_y + 10.0f * s, 0.64f * s,
              clip_text(left_st, screen_w_ * 0.62f, 0.64f * s),
              !st.status_notice.empty() ? 0.42f : 0.64f,
              !st.status_notice.empty() ? 0.92f : 0.74f,
              !st.status_notice.empty() ? 0.62f : 0.86f, 0.98f);
    const std::string right_st = "F10: Quick Bug Report";
    const f32 rw = measure_text(right_st, 0.62f * s);
    draw_text(screen_w_ - rw - 16.0f * s, sb_y + 10.0f * s, 0.62f * s, right_st, 0.50f, 0.60f, 0.74f, 0.90f);

    current_vert_limit_ = prev_limit;
}

LauncherHit HudRenderer::hit_test_launcher(const LauncherState& st, f32 mouse_x, f32 mouse_y) const {
    if (!st.visible) return {};
    const LauncherLayoutMetrics lo = compute_launcher_layout(st, screen_w_, screen_h_);

    if (lo.tab_rects[0].contains(mouse_x, mouse_y)) return {LauncherHitKind::TabLibrary, 0};
    if (lo.tab_rects[1].contains(mouse_x, mouse_y)) return {LauncherHitKind::TabFriends, 1};
    if (lo.tab_rects[2].contains(mouse_x, mouse_y)) return {LauncherHitKind::TabGraphics, 2};
    if (lo.tab_rects[3].contains(mouse_x, mouse_y)) return {LauncherHitKind::TabBugReport, 3};
    if (lo.browse_btn.contains(mouse_x, mouse_y)) return {LauncherHitKind::SidebarBrowseFolder, 0};
    if (lo.quit_btn.contains(mouse_x, mouse_y)) return {LauncherHitKind::SidebarQuit, 0};

    if (st.active_tab == LauncherTab::Library) {
        if (lo.play_btn.contains(mouse_x, mouse_y)) {
            return st.games.empty()
                ? LauncherHit{LauncherHitKind::SidebarBrowseFolder, 0}
                : LauncherHit{LauncherHitKind::PlaySelectedGame, st.selected_game};
        }
        if (lo.steam_btn.contains(mouse_x, mouse_y)) return {LauncherHitKind::AutoDetectSteam, 0};
        for (std::size_t i = 0; i < lo.game_cards.size(); ++i) {
            if (lo.game_cards[i].contains(mouse_x, mouse_y)) {
                return {LauncherHitKind::SelectGameCard, static_cast<int>(i)};
            }
        }
    } else if (st.active_tab == LauncherTab::Friends) {
        if (lo.edit_name_btn.contains(mouse_x, mouse_y)) return {LauncherHitKind::ToggleEditName, 0};
        if (lo.copy_tag_btn.contains(mouse_x, mouse_y)) return {LauncherHitKind::CopyFriendTag, 0};
        if (lo.add_friend_btn.contains(mouse_x, mouse_y)) return {LauncherHitKind::ToggleAddFriend, 0};
        if (st.add_friend_input_active || st.edit_name_input_active) {
            if (lo.add_submit_btn.contains(mouse_x, mouse_y)) return {LauncherHitKind::SubmitAddFriend, 0};
            if (lo.add_cancel_btn.contains(mouse_x, mouse_y)) return {LauncherHitKind::CancelAddFriend, 0};
        }
        for (std::size_t i = 0; i < lo.req_accept_btns.size(); ++i) {
            if (lo.req_accept_btns[i].contains(mouse_x, mouse_y)) return {LauncherHitKind::AcceptFriendRequest, static_cast<int>(i)};
            if (lo.req_decline_btns[i].contains(mouse_x, mouse_y)) return {LauncherHitKind::DeclineFriendRequest, static_cast<int>(i)};
        }
        for (std::size_t i = 0; i < lo.friend_cards.size(); ++i) {
            if (i < st.friends.size() && !st.friends[i].join_address.empty() && lo.friend_join_btns[i].contains(mouse_x, mouse_y)) {
                return {LauncherHitKind::FriendJoin, static_cast<int>(i)};
            }
            if (lo.friend_invite_btns[i].contains(mouse_x, mouse_y)) return {LauncherHitKind::FriendInvite, static_cast<int>(i)};
            if (lo.friend_remove_btns[i].contains(mouse_x, mouse_y)) return {LauncherHitKind::FriendRemove, static_cast<int>(i)};
        }
    } else if (st.active_tab == LauncherTab::Graphics) {
        if (lo.gfx_reset_btn.contains(mouse_x, mouse_y)) return {LauncherHitKind::GfxResetEngine, 0};
        for (std::size_t i = 0; i < lo.gfx_left_rows.size(); ++i) {
            if (lo.gfx_left_rows[i].contains(mouse_x, mouse_y)) return {LauncherHitKind::GfxLeftRow, static_cast<int>(i)};
        }
        for (std::size_t i = 0; i < lo.gfx_right_rows.size(); ++i) {
            if (lo.gfx_right_rows[i].contains(mouse_x, mouse_y)) return {LauncherHitKind::GfxRightRow, static_cast<int>(i)};
        }
    } else if (st.active_tab == LauncherTab::BugReport) {
        if (lo.bug_save_btn.contains(mouse_x, mouse_y)) return {LauncherHitKind::BugSaveReport, 0};
        if (lo.bug_github_btn.contains(mouse_x, mouse_y)) return {LauncherHitKind::BugOpenGitHub, 0};
        if (lo.bug_copy_btn.contains(mouse_x, mouse_y)) return {LauncherHitKind::BugCopySysInfo, 0};
    }
    return {};
}


} // namespace gsr::ui
