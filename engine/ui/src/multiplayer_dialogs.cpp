#include "gsr/ui/multiplayer_dialogs.hpp"
#include "gsr/ui/ui_widgets.hpp"

#include <algorithm>
#include <cctype>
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

f32 compute_ui_scale(f32 screen_w, f32 screen_h) noexcept {
    const f32 s = std::min(screen_w / 1280.0f, screen_h / 720.0f);
    return std::clamp(s, 0.72f, 1.85f);
}

bool contains_ci(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) return true;
    if (needle.size() > haystack.size()) return false;
    for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool ok = true;
        for (std::size_t j = 0; j < needle.size(); ++j) {
            if (std::tolower(static_cast<unsigned char>(haystack[i + j])) !=
                std::tolower(static_cast<unsigned char>(needle[j]))) {
                ok = false;
                break;
            }
        }
        if (ok) return true;
    }
    return false;
}

std::string truncate_str(std::string_view s, std::size_t max_chars) {
    if (s.size() <= max_chars) return std::string(s);
    if (max_chars <= 3) return std::string(s.substr(0, max_chars));
    return std::string(s.substr(0, max_chars - 2)) + "..";
}

// =============================================================================
// Shared VGUI2 Primitive Widgets (Classic CS 1.6 ClientScheme.res Styling)
// =============================================================================

void draw_close_x(HudRenderer& hud, const Rect& r, f32 ui_s) {
    hud.draw_vgui_button(r.x, r.y, r.w, r.h, ui_s, "X", false);
}

void draw_vgui_tab(HudRenderer& hud, const Rect& r, f32 ui_s, std::string_view label, bool active) {
    draw_modern_tab(hud, r.x, r.y, r.w, r.h, ui_s, label, active, false);
}

void draw_vgui_checkbox(HudRenderer& hud, const Rect& box, f32 ui_s, std::string_view label, bool checked, bool enabled = true) {
    const auto th = modern_ui_theme();
    hud.draw_rect(box.x, box.y, box.w, box.h,
                  checked ? th.accent_soft.r : th.surface_sunken.r,
                  checked ? th.accent_soft.g : th.surface_sunken.g,
                  checked ? th.accent_soft.b : th.surface_sunken.b, 0.98f);
    const auto& bc = checked ? th.accent : th.border_outer;
    draw_modern_outline(hud, box.x, box.y, box.w, box.h, 1.0f, bc.r, bc.g, bc.b, enabled ? 0.95f : 0.45f);
    if (checked) {
        const f32 pad = std::max(3.0f, std::floor(3.5f * ui_s));
        hud.draw_rect(box.x + pad, box.y + pad, box.w - pad * 2.0f, box.h - pad * 2.0f,
                      th.accent.r, th.accent.g, th.accent.b, enabled ? 1.0f : 0.45f);
    }
    const auto& tc = enabled ? th.text_primary : th.text_muted;
    hud.draw_text(box.x + box.w + 9.0f * ui_s, std::floor(box.y + 1.0f * ui_s + 0.5f), 0.74f * ui_s, label,
                  tc.r, tc.g, tc.b, enabled ? 1.0f : 0.60f);
}

void draw_vgui_radio(HudRenderer& hud, const Rect& dot, f32 ui_s, std::string_view label, bool selected, bool enabled = true) {
    const auto th = modern_ui_theme();
    hud.draw_rect(dot.x, dot.y, dot.w, dot.h, th.surface_sunken.r, th.surface_sunken.g, th.surface_sunken.b, 0.98f);
    const auto& bc = selected ? th.accent : th.border_outer;
    draw_modern_outline(hud, dot.x, dot.y, dot.w, dot.h, 1.0f, bc.r, bc.g, bc.b, enabled ? 0.95f : 0.45f);
    if (selected) {
        const f32 pad = std::max(3.0f, std::floor(3.5f * ui_s));
        hud.draw_rect(dot.x + pad, dot.y + pad, dot.w - pad * 2.0f, dot.h - pad * 2.0f,
                      th.accent.r, th.accent.g, th.accent.b, enabled ? 1.0f : 0.45f);
    }
    const auto& tc = enabled ? (selected ? th.accent : th.text_primary) : th.text_muted;
    hud.draw_text(dot.x + dot.w + 9.0f * ui_s, std::floor(dot.y + 0.5f), 0.74f * ui_s, label,
                  tc.r, tc.g, tc.b, enabled ? 1.0f : 0.60f);
}

void draw_vgui_textbox(HudRenderer& hud, const Rect& r, f32 ui_s, std::string_view value, bool focused, bool masked = false) {
    const auto th = modern_ui_theme();
    hud.draw_rect(r.x, r.y, r.w, r.h, th.surface_sunken.r, th.surface_sunken.g, th.surface_sunken.b, 0.98f);
    const auto& bc = focused ? th.accent : th.border_subtle;
    draw_modern_outline(hud, r.x, r.y, r.w, r.h, 1.0f, bc.r, bc.g, bc.b, 0.96f);
    std::string disp = masked ? std::string(value.size(), '*') : std::string(value);
    if (focused) disp.push_back('|');
    const f32 ts = 0.74f * ui_s;
    const f32 ty = std::floor(r.y + (r.h - hud.line_height(ts)) * 0.5f + 0.5f);
    hud.draw_text(r.x + 8.0f * ui_s, ty, ts,
                  hud.clip_text(disp, std::max(24.0f, r.w - 16.0f * ui_s), ts),
                  th.text_primary.r, th.text_primary.g, th.text_primary.b, 1.0f);
}

// =============================================================================
// 1. Create Server Dialog Layout & Implementation
// =============================================================================

struct CreateServerLayout {
    f32 ui_s = 1.0f;
    Rect win{};
    Rect close_btn{};
    Rect tab_server{};
    Rect tab_game{};
    Rect tab_cpu{};
    Rect body{};

    // Server tab
    Rect map_dropdown{};
    Rect map_list{};
    Rect chk_bots{};
    Rect bot_minus{};
    Rect bot_box{};
    Rect bot_plus{};
    Rect rad_diff[4]{};

    // Game tab
    Rect hostname_box{};
    Rect maxp_minus{};
    Rect maxp_plus{};
    Rect password_box{};
    Rect gamemode_btn{};
    Rect timelimit_minus{}, timelimit_plus{};
    Rect winlimit_minus{}, winlimit_plus{};
    Rect roundtime_minus{}, roundtime_plus{};
    Rect freezetime_minus{}, freezetime_plus{};
    Rect startmoney_btn{};
    Rect chk_ff{};
    Rect chk_lan{};
    Rect chk_allow_sprint{};

    // CPU Options tab
    Rect rad_wep[3]{};
    Rect chk_autobal{};
    Rect chk_chatter{};
    Rect chk_joinafter{};
    Rect chk_botstop{};
    Rect chk_botfreeze{};

    // Bottom buttons
    Rect btn_start{};
    Rect btn_cancel{};
};

CreateServerLayout compute_create_server_layout(f32 screen_w, f32 screen_h) noexcept {
    CreateServerLayout L{};
    L.ui_s = compute_ui_scale(screen_w, screen_h);
    const f32 s = L.ui_s;

    L.win.w = std::min(screen_w - 40.0f, 520.0f * s);
    L.win.h = std::min(screen_h - 40.0f, 520.0f * s);
    L.win.x = (screen_w - L.win.w) * 0.5f;
    L.win.y = (screen_h - L.win.h) * 0.5f;

    L.close_btn = {L.win.x + L.win.w - 28.0f * s, L.win.y + 5.0f * s, 22.0f * s, 22.0f * s};

    const f32 tab_y = L.win.y + 38.0f * s;
    const f32 tab_h = 26.0f * s;
    L.tab_server = {L.win.x + 14.0f * s, tab_y, 82.0f * s, tab_h};
    L.tab_game   = {L.tab_server.x + L.tab_server.w + 2.0f * s, tab_y, 76.0f * s, tab_h};
    L.tab_cpu    = {L.tab_game.x + L.tab_game.w + 2.0f * s, tab_y, 178.0f * s, tab_h};

    L.body = {L.win.x + 14.0f * s, tab_y + tab_h, L.win.w - 28.0f * s, L.win.h - 116.0f * s};

    // Server tab controls (matching CS 1.6 Create Server screenshots)
    const f32 bx = L.body.x + 18.0f * s;
    const f32 by = L.body.y + 22.0f * s;
    L.map_dropdown = {bx + 86.0f * s, by, L.body.w - 122.0f * s, 26.0f * s};
    L.map_list     = {L.map_dropdown.x, L.map_dropdown.y + L.map_dropdown.h, L.map_dropdown.w, 168.0f * s};

    L.chk_bots = {bx, by + 62.0f * s, 16.0f * s, 16.0f * s};
    L.bot_minus = {bx + 210.0f * s, by + 98.0f * s, 24.0f * s, 24.0f * s};
    L.bot_box   = {L.bot_minus.x + 28.0f * s, by + 98.0f * s, 54.0f * s, 24.0f * s};
    L.bot_plus  = {L.bot_box.x + 58.0f * s, by + 98.0f * s, 24.0f * s, 24.0f * s};

    for (int i = 0; i < 4; ++i) {
        L.rad_diff[i] = {bx + 54.0f * s, by + 162.0f * s + static_cast<f32>(i) * 26.0f * s, 15.0f * s, 15.0f * s};
    }

    // Game tab controls
    const f32 gx = L.body.x + 16.0f * s;
    const f32 gy = L.body.y + 16.0f * s;
    const f32 val_x = gx + 184.0f * s;
    const f32 row_h = 30.0f * s;
    L.hostname_box = {val_x, gy + row_h * 0, L.body.w - 216.0f * s, 24.0f * s};
    L.password_box = {val_x, gy + row_h * 1, L.body.w - 216.0f * s, 24.0f * s};
    L.gamemode_btn = {val_x, gy + row_h * 2, L.body.w - 216.0f * s, 24.0f * s};

    L.maxp_minus      = {val_x, gy + row_h * 3, 24.0f * s, 24.0f * s};
    L.maxp_plus       = {val_x + 88.0f * s, gy + row_h * 3, 24.0f * s, 24.0f * s};
    L.timelimit_minus = {val_x, gy + row_h * 4, 24.0f * s, 24.0f * s};
    L.timelimit_plus  = {val_x + 88.0f * s, gy + row_h * 4, 24.0f * s, 24.0f * s};
    L.winlimit_minus  = {val_x, gy + row_h * 5, 24.0f * s, 24.0f * s};
    L.winlimit_plus   = {val_x + 88.0f * s, gy + row_h * 5, 24.0f * s, 24.0f * s};
    L.roundtime_minus = {val_x, gy + row_h * 6, 24.0f * s, 24.0f * s};
    L.roundtime_plus  = {val_x + 88.0f * s, gy + row_h * 6, 24.0f * s, 24.0f * s};
    L.freezetime_minus= {val_x, gy + row_h * 7, 24.0f * s, 24.0f * s};
    L.freezetime_plus = {val_x + 88.0f * s, gy + row_h * 7, 24.0f * s, 24.0f * s};
    L.startmoney_btn  = {val_x, gy + row_h * 8, 112.0f * s, 24.0f * s};
    L.chk_ff          = {gx, gy + row_h * 9 + 6.0f * s, 16.0f * s, 16.0f * s};
    L.chk_lan         = {gx + 190.0f * s, gy + row_h * 9 + 6.0f * s, 16.0f * s, 16.0f * s};
    L.chk_allow_sprint= {gx, gy + row_h * 10 + 6.0f * s, 16.0f * s, 16.0f * s};

    // CPU Player Options tab controls
    for (int i = 0; i < 3; ++i) {
        L.rad_wep[i] = {bx + 18.0f * s, by + 26.0f * s + static_cast<f32>(i) * 26.0f * s, 15.0f * s, 15.0f * s};
    }
    L.chk_autobal   = {bx, by + 126.0f * s, 16.0f * s, 16.0f * s};
    L.chk_chatter   = {bx, by + 156.0f * s, 16.0f * s, 16.0f * s};
    L.chk_joinafter = {bx, by + 186.0f * s, 16.0f * s, 16.0f * s};
    L.chk_botstop   = {bx, by + 226.0f * s, 16.0f * s, 16.0f * s};
    L.chk_botfreeze = {bx, by + 256.0f * s, 16.0f * s, 16.0f * s};

    // Bottom Start / Cancel buttons
    const f32 btn_w = 96.0f * s;
    const f32 btn_h = 28.0f * s;
    const f32 btn_y = L.win.y + L.win.h - 40.0f * s;
    L.btn_cancel = {L.win.x + L.win.w - 14.0f * s - btn_w, btn_y, btn_w, btn_h};
    L.btn_start  = {L.btn_cancel.x - 10.0f * s - btn_w, btn_y, btn_w, btn_h};

    return L;
}

void draw_stepper_val(HudRenderer& hud, const Rect& minus_r, const Rect& plus_r, f32 ui_s, std::string_view val) {
    const auto& sc = hud.vgui_scheme();
    hud.draw_vgui_button(minus_r.x, minus_r.y, minus_r.w, minus_r.h, ui_s, "-", false);
    hud.draw_vgui_panel(minus_r.x + minus_r.w + 4.0f * ui_s, minus_r.y,
                        plus_r.x - (minus_r.x + minus_r.w + 8.0f * ui_s), minus_r.h, true);
    hud.draw_text(minus_r.x + minus_r.w + 12.0f * ui_s, minus_r.y + 5.0f * ui_s, 0.78f * ui_s,
                  val, sc.text_bright.r, sc.text_bright.g, sc.text_bright.b, 1.0f);
    hud.draw_vgui_button(plus_r.x, plus_r.y, plus_r.w, plus_r.h, ui_s, "+", false);
}

} // namespace

void draw_create_server_dialog(HudRenderer& hud, const CreateServerDialogState& state) {
    if (!state.visible) return;
    const auto L = compute_create_server_layout(hud.screen_width(), hud.screen_height());
    const f32 s = L.ui_s;
    const auto& sc = hud.vgui_scheme();

    // Dim backdrop
    hud.draw_rect(0.0f, 0.0f, hud.screen_width(), hud.screen_height(), 0.0f, 0.0f, 0.0f, 0.45f);

    hud.draw_vgui_window(L.win.x, L.win.y, L.win.w, L.win.h, s, "Create Server");
    draw_close_x(hud, L.close_btn, s);

    // Body frame first, then tabs on top so active tab seamlessly connects
    hud.draw_vgui_panel(L.body.x, L.body.y, L.body.w, L.body.h, false);
    draw_vgui_tab(hud, L.tab_server, s, "Server", state.active_tab == 0);
    draw_vgui_tab(hud, L.tab_game, s, "Game", state.active_tab == 1);
    draw_vgui_tab(hud, L.tab_cpu, s, "CPU Player Options", state.active_tab == 2);

    if (state.active_tab == 0) {
        const f32 bx = L.body.x + 18.0f * s;
        const f32 by = L.body.y + 22.0f * s;
        hud.draw_text(bx, by + 5.0f * s, 0.80f * s, "Map", sc.accent.r, sc.accent.g, sc.accent.b, 1.0f);

        // Map dropdown box
        hud.draw_vgui_panel(L.map_dropdown.x, L.map_dropdown.y, L.map_dropdown.w, L.map_dropdown.h, true);
        std::string cur_map = "< Random Map >";
        if (state.selected_map_index >= 0 &&
            state.selected_map_index < static_cast<int>(state.maps.size())) {
            cur_map = state.maps[static_cast<std::size_t>(state.selected_map_index)];
        }
        hud.draw_text(L.map_dropdown.x + 8.0f * s, L.map_dropdown.y + 6.0f * s, 0.78f * s,
                      truncate_str(cur_map, 30), sc.accent.r, sc.accent.g, sc.accent.b, 1.0f);
        hud.draw_vgui_button(L.map_dropdown.x + L.map_dropdown.w - 22.0f * s, L.map_dropdown.y + 1.0f,
                             21.0f * s, L.map_dropdown.h - 2.0f, s, "v", state.map_dropdown_open);

        // Classic horizontal divider
        hud.draw_rect(bx, by + 44.0f * s, L.body.w - 36.0f * s, 1.0f, sc.border_dark.r, sc.border_dark.g, sc.border_dark.b, 0.9f);
        hud.draw_rect(bx, by + 45.0f * s, L.body.w - 36.0f * s, 1.0f, sc.border_bright.r, sc.border_bright.g, sc.border_bright.b, 0.35f);

        draw_vgui_checkbox(hud, L.chk_bots, s, "Include CPU players (Bots) in this game", state.include_bots, true);

        const auto& bot_tc = state.include_bots ? sc.text_bright : sc.text_dim;
        hud.draw_text(bx + 22.0f * s, by + 102.0f * s, 0.76f * s, "Number of CPU players",
                      bot_tc.r, bot_tc.g, bot_tc.b, state.include_bots ? 1.0f : 0.6f);
        hud.draw_vgui_button(L.bot_minus.x, L.bot_minus.y, L.bot_minus.w, L.bot_minus.h, s, "-", false);
        draw_vgui_textbox(hud, L.bot_box, s, std::to_string(state.bot_count), state.focused_field == 3, false);
        hud.draw_vgui_button(L.bot_plus.x, L.bot_plus.y, L.bot_plus.w, L.bot_plus.h, s, "+", false);

        hud.draw_text(bx + 22.0f * s, by + 136.0f * s, 0.76f * s, "Difficulty",
                      bot_tc.r, bot_tc.g, bot_tc.b, state.include_bots ? 1.0f : 0.6f);
        static constexpr const char* kDiffNames[4] = {"Easy", "Normal", "Hard", "Expert"};
        for (int i = 0; i < 4; ++i) {
            draw_vgui_radio(hud, L.rad_diff[i], s, kDiffNames[i], state.bot_difficulty == i, state.include_bots);
        }

        // Open dropdown list overlay (drawn last so it sits above checkboxes)
        if (state.map_dropdown_open && !state.maps.empty()) {
            hud.draw_vgui_panel(L.map_list.x, L.map_list.y, L.map_list.w, L.map_list.h, true);
            const int visible_rows = 7;
            const f32 item_h = L.map_list.h / static_cast<f32>(visible_rows);
            const int base_scroll = std::max(0, state.map_scroll_offset);
            for (int r = 0; r < visible_rows; ++r) {
                const int idx = base_scroll + r;
                if (idx < 0 || idx >= static_cast<int>(state.maps.size())) break;
                const f32 iy = L.map_list.y + static_cast<f32>(r) * item_h;
                if (idx == state.selected_map_index) {
                    hud.draw_rect(L.map_list.x + 2.0f, iy + 1.0f, L.map_list.w - 4.0f, item_h - 2.0f,
                                  sc.button_hover.r, sc.button_hover.g, sc.button_hover.b, 0.95f);
                }
                const auto& tc = (idx == state.selected_map_index) ? sc.accent : sc.text_bright;
                hud.draw_text(L.map_list.x + 8.0f * s, iy + 4.0f * s, 0.74f * s,
                              truncate_str(state.maps[static_cast<std::size_t>(idx)], 32),
                              tc.r, tc.g, tc.b, 1.0f);
            }
        }
    } else if (state.active_tab == 1) {
        const f32 gx = L.body.x + 16.0f * s;
        const f32 gy = L.body.y + 16.0f * s;
        const f32 row_h = 30.0f * s;
        auto lbl = [&](int row, std::string_view text) {
            hud.draw_text(gx, gy + row_h * static_cast<f32>(row) + 5.0f * s, 0.74f * s,
                          text, sc.text_bright.r, sc.text_bright.g, sc.text_bright.b, 1.0f);
        };
        lbl(0, "Server Name:");
        draw_vgui_textbox(hud, L.hostname_box, s, state.hostname, state.focused_field == 1, false);

        lbl(1, "Server Password:");
        draw_vgui_textbox(hud, L.password_box, s, state.password, state.focused_field == 2, true);

        lbl(2, "Game Mode:");
        static constexpr const char* kModeNames[4] = {"Classic CS (Bomb/Hostage)", "Deathmatch (FFA)", "Team Deathmatch", "Campaign Co-op"};
        hud.draw_vgui_button(L.gamemode_btn.x, L.gamemode_btn.y, L.gamemode_btn.w, L.gamemode_btn.h,
                             s, kModeNames[std::clamp(state.game_mode, 0, 3)], false);

        lbl(3, "Max Players:");
        draw_stepper_val(hud, L.maxp_minus, L.maxp_plus, s, std::to_string(state.max_players));

        lbl(4, "Time Limit (min):");
        draw_stepper_val(hud, L.timelimit_minus, L.timelimit_plus, s, std::to_string(state.time_limit_min));

        lbl(5, "Win / Frag Limit:");
        draw_stepper_val(hud, L.winlimit_minus, L.winlimit_plus, s, std::to_string(state.win_limit));

        lbl(6, "Round Time (min):");
        char rt_buf[16];
        std::snprintf(rt_buf, sizeof(rt_buf), "%.1f", state.round_time_min);
        draw_stepper_val(hud, L.roundtime_minus, L.roundtime_plus, s, rt_buf);

        lbl(7, "Freeze Time (sec):");
        draw_stepper_val(hud, L.freezetime_minus, L.freezetime_plus, s, std::to_string(state.freeze_time_sec));

        lbl(8, "Start Money ($):");
        hud.draw_vgui_button(L.startmoney_btn.x, L.startmoney_btn.y, L.startmoney_btn.w, L.startmoney_btn.h,
                             s, "$" + std::to_string(state.start_money), false);

        draw_vgui_checkbox(hud, L.chk_ff, s, "Friendly Fire", state.friendly_fire);
        draw_vgui_checkbox(hud, L.chk_lan, s, "LAN Only (sv_lan)", state.lan_only);
        draw_vgui_checkbox(hud, L.chk_allow_sprint, s, "Allow Shift Sprint (sv_allow_sprint)", state.allow_sprint);
    } else {
        const f32 bx = L.body.x + 18.0f * s;
        const f32 by = L.body.y + 22.0f * s;
        hud.draw_text(bx, by, 0.80f * s, "Bot Weapon Restrictions", sc.accent.r, sc.accent.g, sc.accent.b, 1.0f);
        static constexpr const char* kWepModes[3] = {"All Weapons Allowed", "Knives Only (bot_knives_only)", "Pistols Only (bot_pistols_only)"};
        for (int i = 0; i < 3; ++i) {
            draw_vgui_radio(hud, L.rad_wep[i], s, kWepModes[i], state.bot_weapon_mode == i, true);
        }
        draw_vgui_checkbox(hud, L.chk_autobal, s, "Auto-Balance Bot Teams", state.bot_auto_balance);
        draw_vgui_checkbox(hud, L.chk_chatter, s, "Enable Bot Radio Chatter", state.bot_chatter);
        draw_vgui_checkbox(hud, L.chk_joinafter, s, "Bots Join After Player", state.bot_join_after_player);
        draw_vgui_checkbox(hud, L.chk_botstop, s, "Bot Stop (bot_stop)", state.bot_stop);
        draw_vgui_checkbox(hud, L.chk_botfreeze, s, "Bot Freeze (bot_freeze)", state.bot_freeze);
    }

    hud.draw_vgui_button(L.btn_start.x, L.btn_start.y, L.btn_start.w, L.btn_start.h, s, "Start", true);
    hud.draw_vgui_button(L.btn_cancel.x, L.btn_cancel.y, L.btn_cancel.w, L.btn_cancel.h, s, "Cancel", false);
}

CreateServerHit hit_test_create_server_dialog(
    f32 screen_w, f32 screen_h, const CreateServerDialogState& state, f32 mx, f32 my) noexcept {
    if (!state.visible) return {};
    const auto L = compute_create_server_layout(screen_w, screen_h);

    if (L.close_btn.contains(mx, my)) return {CreateServerHitKind::CloseButton};
    if (L.btn_start.contains(mx, my)) return {CreateServerHitKind::StartButton};
    if (L.btn_cancel.contains(mx, my)) return {CreateServerHitKind::CancelButton};

    if (L.tab_server.contains(mx, my)) return {CreateServerHitKind::TabServer};
    if (L.tab_game.contains(mx, my)) return {CreateServerHitKind::TabGame};
    if (L.tab_cpu.contains(mx, my)) return {CreateServerHitKind::TabCpuOptions};

    if (state.active_tab == 0) {
        if (state.map_dropdown_open && L.map_list.contains(mx, my)) {
            if (!state.maps.empty()) {
                const int visible_rows = 7;
                const f32 item_h = L.map_list.h / static_cast<f32>(visible_rows);
                const int r = static_cast<int>((my - L.map_list.y) / item_h);
                const int idx = std::max(0, state.map_scroll_offset) + std::clamp(r, 0, visible_rows - 1);
                if (idx >= 0 && idx < static_cast<int>(state.maps.size())) {
                    return {CreateServerHitKind::MapDropdownItem, idx};
                }
            }
            return {};
        }
        if (L.map_dropdown.contains(mx, my)) return {CreateServerHitKind::MapDropdownToggle};
        Rect chk_row = {L.chk_bots.x, L.chk_bots.y - 2.0f, 340.0f * L.ui_s, L.chk_bots.h + 4.0f};
        if (chk_row.contains(mx, my)) return {CreateServerHitKind::IncludeBotsCheckbox};
        if (state.include_bots) {
            if (L.bot_minus.contains(mx, my)) return {CreateServerHitKind::BotCountMinus};
            if (L.bot_plus.contains(mx, my)) return {CreateServerHitKind::BotCountPlus};
            if (L.bot_box.contains(mx, my)) return {CreateServerHitKind::BotCountField};
            for (int i = 0; i < 4; ++i) {
                Rect rr = {L.rad_diff[i].x, L.rad_diff[i].y - 2.0f, 160.0f * L.ui_s, L.rad_diff[i].h + 6.0f};
                if (rr.contains(mx, my)) {
                    return {static_cast<CreateServerHitKind>(static_cast<u8>(CreateServerHitKind::DifficultyEasy) + i)};
                }
            }
        }
    } else if (state.active_tab == 1) {
        if (L.hostname_box.contains(mx, my)) return {CreateServerHitKind::HostnameField};
        if (L.password_box.contains(mx, my)) return {CreateServerHitKind::PasswordField};
        if (L.gamemode_btn.contains(mx, my)) return {CreateServerHitKind::GameModeCycle};
        if (L.maxp_minus.contains(mx, my)) return {CreateServerHitKind::MaxPlayersMinus};
        if (L.maxp_plus.contains(mx, my)) return {CreateServerHitKind::MaxPlayersPlus};
        if (L.timelimit_minus.contains(mx, my)) return {CreateServerHitKind::TimeLimitMinus};
        if (L.timelimit_plus.contains(mx, my)) return {CreateServerHitKind::TimeLimitPlus};
        if (L.winlimit_minus.contains(mx, my)) return {CreateServerHitKind::WinLimitMinus};
        if (L.winlimit_plus.contains(mx, my)) return {CreateServerHitKind::WinLimitPlus};
        if (L.roundtime_minus.contains(mx, my)) return {CreateServerHitKind::RoundTimeMinus};
        if (L.roundtime_plus.contains(mx, my)) return {CreateServerHitKind::RoundTimePlus};
        if (L.freezetime_minus.contains(mx, my)) return {CreateServerHitKind::FreezeTimeMinus};
        if (L.freezetime_plus.contains(mx, my)) return {CreateServerHitKind::FreezeTimePlus};
        if (L.startmoney_btn.contains(mx, my)) return {CreateServerHitKind::StartMoneyCycle};
        Rect ff_row = {L.chk_ff.x, L.chk_ff.y - 2.0f, 170.0f * L.ui_s, L.chk_ff.h + 6.0f};
        if (ff_row.contains(mx, my)) return {CreateServerHitKind::FriendlyFireCheckbox};
        Rect lan_row = {L.chk_lan.x, L.chk_lan.y - 2.0f, 200.0f * L.ui_s, L.chk_lan.h + 6.0f};
        if (lan_row.contains(mx, my)) return {CreateServerHitKind::LanOnlyCheckbox};
        Rect sprint_row = {L.chk_allow_sprint.x, L.chk_allow_sprint.y - 2.0f, 320.0f * L.ui_s, L.chk_allow_sprint.h + 6.0f};
        if (sprint_row.contains(mx, my)) return {CreateServerHitKind::AllowSprintCheckbox};
    } else {
        for (int i = 0; i < 3; ++i) {
            Rect rr = {L.rad_wep[i].x, L.rad_wep[i].y - 2.0f, 260.0f * L.ui_s, L.rad_wep[i].h + 6.0f};
            if (rr.contains(mx, my)) {
                return {static_cast<CreateServerHitKind>(static_cast<u8>(CreateServerHitKind::BotWeaponsAll) + i)};
            }
        }
        auto chk_hit = [&](const Rect& r) {
            Rect wide = {r.x, r.y - 2.0f, 280.0f * L.ui_s, r.h + 6.0f};
            return wide.contains(mx, my);
        };
        if (chk_hit(L.chk_autobal)) return {CreateServerHitKind::BotAutoBalanceCheckbox};
        if (chk_hit(L.chk_chatter)) return {CreateServerHitKind::BotChatterCheckbox};
        if (chk_hit(L.chk_joinafter)) return {CreateServerHitKind::BotJoinAfterPlayerCheckbox};
        if (chk_hit(L.chk_botstop)) return {CreateServerHitKind::BotStopCheckbox};
        if (chk_hit(L.chk_botfreeze)) return {CreateServerHitKind::BotFreezeCheckbox};
    }
    return {};
}

// =============================================================================
// 2. Classic CS 1.6 Tabbed "Find Servers" Server Browser
// =============================================================================

void filter_and_sort_server_rows(const ServerBrowserDialogState& state,
                                 std::vector<ServerBrowserRow>& out_rows) {
    out_rows.clear();
    for (const auto& r : state.rows) {
        if (state.filter_not_full && r.max_players > 0 && r.players >= r.max_players) continue;
        if (state.filter_has_players && r.players == 0) continue;
        if (state.filter_no_password && r.password_protected) continue;
        if (state.max_latency_ms > 0 && r.ping_ms > static_cast<u16>(state.max_latency_ms)) continue;
        if (!state.map_filter.empty() && !contains_ci(r.map_name, state.map_filter)) continue;
        out_rows.push_back(r);
    }

    auto cmp = [&](const ServerBrowserRow& a, const ServerBrowserRow& b) {
        int d = 0;
        switch (state.sort_column) {
            case ServerSortColumn::Lock:
                d = static_cast<int>(a.password_protected) - static_cast<int>(b.password_protected);
                break;
            case ServerSortColumn::Hostname:
                d = a.hostname.compare(b.hostname);
                break;
            case ServerSortColumn::Game:
                d = a.game_dir.compare(b.game_dir);
                break;
            case ServerSortColumn::Players:
                d = static_cast<int>(a.players) - static_cast<int>(b.players);
                break;
            case ServerSortColumn::Map:
                d = a.map_name.compare(b.map_name);
                break;
            case ServerSortColumn::Latency:
                d = static_cast<int>(a.ping_ms) - static_cast<int>(b.ping_ms);
                break;
        }
        return state.sort_ascending ? (d < 0) : (d > 0);
    };
    std::stable_sort(out_rows.begin(), out_rows.end(), cmp);
}

namespace {

struct ServerBrowserLayout {
    f32 ui_s = 1.0f;
    Rect win{};
    Rect close_btn{};
    Rect tabs[5]{};
    Rect body{};
    Rect col_hdr[6]{};
    Rect table_area{};
    f32 row_h = 22.0f;
    int max_visible_rows = 12;

    // Filters
    Rect filter_map{};
    Rect filter_lat{};
    Rect chk_not_full{};
    Rect chk_has_players{};
    Rect chk_no_pw{};

    // Bottom actions
    Rect btn_refresh_all{};
    Rect btn_quick_refresh{};
    Rect btn_add_server{};
    Rect btn_favorite{};
    Rect btn_connect{};

    // Popup modal
    Rect popup{};
    Rect popup_input{};
    Rect popup_ok{};
    Rect popup_cancel{};
};

ServerBrowserLayout compute_server_browser_layout(f32 screen_w, f32 screen_h) noexcept {
    ServerBrowserLayout L{};
    L.ui_s = compute_ui_scale(screen_w, screen_h);
    const f32 s = L.ui_s;

    L.win.w = std::min(screen_w - 36.0f, 840.0f * s);
    L.win.h = std::min(screen_h - 36.0f, 560.0f * s);
    L.win.x = (screen_w - L.win.w) * 0.5f;
    L.win.y = (screen_h - L.win.h) * 0.5f;

    L.close_btn = {L.win.x + L.win.w - 28.0f * s, L.win.y + 5.0f * s, 22.0f * s, 22.0f * s};

    const f32 tab_y = L.win.y + 38.0f * s;
    const f32 tab_h = 26.0f * s;
    static constexpr f32 kTabWidths[5] = {88.0f, 94.0f, 84.0f, 64.0f, 84.0f};
    f32 tx = L.win.x + 14.0f * s;
    for (int i = 0; i < 5; ++i) {
        L.tabs[i] = {tx, tab_y, kTabWidths[i] * s, tab_h};
        tx += L.tabs[i].w + 2.0f * s;
    }

    L.body = {L.win.x + 14.0f * s, tab_y + tab_h, L.win.w - 28.0f * s, L.win.h - 122.0f * s};

    // 6 columns: Lock, Servers, Game, Players, Map, Latency
    const f32 inner_x = L.body.x + 8.0f * s;
    const f32 inner_w = L.body.w - 16.0f * s;
    const f32 hdr_y = L.body.y + 8.0f * s;
    const f32 hdr_h = 24.0f * s;
    const f32 col_fracs[6] = {0.06f, 0.38f, 0.13f, 0.14f, 0.18f, 0.11f};
    f32 cx = inner_x;
    for (int i = 0; i < 6; ++i) {
        const f32 cw = inner_w * col_fracs[i];
        L.col_hdr[i] = {cx, hdr_y, cw, hdr_h};
        cx += cw;
    }

    const f32 filter_h = 64.0f * s;
    L.table_area = {inner_x, hdr_y + hdr_h + 2.0f, inner_w, L.body.h - hdr_h - filter_h - 18.0f * s};
    L.row_h = 23.0f * s;
    L.max_visible_rows = std::max(1, static_cast<int>(L.table_area.h / L.row_h));

    const f32 fy = L.table_area.y + L.table_area.h + 8.0f * s;
    L.filter_map      = {inner_x + 42.0f * s, fy, 140.0f * s, 22.0f * s};
    L.filter_lat      = {L.filter_map.x + L.filter_map.w + 68.0f * s, fy, 92.0f * s, 22.0f * s};
    L.chk_not_full    = {inner_x, fy + 30.0f * s, 15.0f * s, 15.0f * s};
    L.chk_has_players = {inner_x + 150.0f * s, fy + 30.0f * s, 15.0f * s, 15.0f * s};
    L.chk_no_pw       = {inner_x + 320.0f * s, fy + 30.0f * s, 15.0f * s, 15.0f * s};

    const f32 by = L.win.y + L.win.h - 40.0f * s;
    const f32 bh = 28.0f * s;
    L.btn_refresh_all   = {L.win.x + 14.0f * s, by, 108.0f * s, bh};
    L.btn_quick_refresh = {L.btn_refresh_all.x + 114.0f * s, by, 118.0f * s, bh};
    L.btn_add_server    = {L.btn_quick_refresh.x + 124.0f * s, by, 104.0f * s, bh};
    L.btn_favorite      = {L.btn_add_server.x + 110.0f * s, by, 96.0f * s, bh};
    L.btn_connect       = {L.win.x + L.win.w - 14.0f * s - 108.0f * s, by, 108.0f * s, bh};

    L.popup.w = 380.0f * s;
    L.popup.h = 148.0f * s;
    L.popup.x = (screen_w - L.popup.w) * 0.5f;
    L.popup.y = (screen_h - L.popup.h) * 0.5f;
    L.popup_input  = {L.popup.x + 16.0f * s, L.popup.y + 62.0f * s, L.popup.w - 32.0f * s, 26.0f * s};
    L.popup_cancel = {L.popup.x + L.popup.w - 16.0f * s - 88.0f * s, L.popup.y + L.popup.h - 38.0f * s, 88.0f * s, 26.0f * s};
    L.popup_ok     = {L.popup_cancel.x - 10.0f * s - 88.0f * s, L.popup_cancel.y, 88.0f * s, 26.0f * s};

    return L;
}

} // namespace

void draw_server_browser_dialog(HudRenderer& hud, const ServerBrowserDialogState& state) {
    if (!state.visible) return;
    const auto L = compute_server_browser_layout(hud.screen_width(), hud.screen_height());
    const f32 s = L.ui_s;
    const auto& sc = hud.vgui_scheme();

    hud.draw_rect(0.0f, 0.0f, hud.screen_width(), hud.screen_height(), 0.0f, 0.0f, 0.0f, 0.45f);

    hud.draw_vgui_window(L.win.x, L.win.y, L.win.w, L.win.h, s, "Servers");
    draw_close_x(hud, L.close_btn, s);

    hud.draw_vgui_panel(L.body.x, L.body.y, L.body.w, L.body.h, false);
    static constexpr const char* kTabNames[5] = {"Internet", "Favorites", "History", "LAN", "Friends"};
    for (int i = 0; i < 5; ++i) {
        draw_vgui_tab(hud, L.tabs[i], s, kTabNames[i], state.active_tab == i);
    }

    // Column headers
    static constexpr const char* kColNames[6] = {"PW", "Servers", "Game", "Players", "Map", "Latency"};
    for (int i = 0; i < 6; ++i) {
        const bool is_sorted = (static_cast<int>(state.sort_column) == i);
        std::string hdr = kColNames[i];
        if (is_sorted) hdr += state.sort_ascending ? " ^" : " v";
        hud.draw_vgui_button(L.col_hdr[i].x, L.col_hdr[i].y, L.col_hdr[i].w, L.col_hdr[i].h, s, hdr, is_sorted);
    }

    // Sunken server table
    hud.draw_vgui_panel(L.table_area.x, L.table_area.y, L.table_area.w, L.table_area.h, true);

    struct CachedServerView {
        int active_tab = -1;
        ServerSortColumn sort_col = ServerSortColumn::Latency;
        bool sort_asc = true;
        std::string map_filter;
        int max_latency_ms = -1;
        bool filter_not_full = false;
        bool filter_has_players = false;
        bool filter_no_password = false;
        std::vector<ServerBrowserRow> source_snapshot;
        std::vector<ServerBrowserRow> sorted;
    };
    auto rows_equal = [](const std::vector<ServerBrowserRow>& a, const std::vector<ServerBrowserRow>& b) noexcept {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (a[i].address != b[i].address || a[i].players != b[i].players ||
                a[i].max_players != b[i].max_players || a[i].bot_count != b[i].bot_count ||
                a[i].ping_ms != b[i].ping_ms || a[i].password_protected != b[i].password_protected ||
                a[i].is_favorite != b[i].is_favorite || a[i].map_name != b[i].map_name ||
                a[i].hostname != b[i].hostname || a[i].game_dir != b[i].game_dir ||
                a[i].friend_name != b[i].friend_name) {
                return false;
            }
        }
        return true;
    };
    thread_local CachedServerView s_cache;
    if (s_cache.active_tab != state.active_tab ||
        s_cache.sort_col != state.sort_column ||
        s_cache.sort_asc != state.sort_ascending ||
        s_cache.map_filter != state.map_filter ||
        s_cache.max_latency_ms != state.max_latency_ms ||
        s_cache.filter_not_full != state.filter_not_full ||
        s_cache.filter_has_players != state.filter_has_players ||
        s_cache.filter_no_password != state.filter_no_password ||
        !rows_equal(s_cache.source_snapshot, state.rows)) {
        s_cache.active_tab = state.active_tab;
        s_cache.sort_col = state.sort_column;
        s_cache.sort_asc = state.sort_ascending;
        s_cache.map_filter = state.map_filter;
        s_cache.max_latency_ms = state.max_latency_ms;
        s_cache.filter_not_full = state.filter_not_full;
        s_cache.filter_has_players = state.filter_has_players;
        s_cache.filter_no_password = state.filter_no_password;
        s_cache.source_snapshot = state.rows;
        filter_and_sort_server_rows(state, s_cache.sorted);
    }
    const auto& filtered = s_cache.sorted;

    if (filtered.empty()) {
        std::string empty_msg = state.refreshing
            ? "Scanning for servers..."
            : (state.active_tab == 0
                ? "No Internet servers found. Configure sv_master or host gsr_relay."
                : (state.active_tab == 3
                    ? "There are no servers running on your local network."
                    : (state.active_tab == 4
                        ? "None of your friends are currently playing on a server."
                        : "No servers in this list. Click 'Add Server' to add one by IP:Port.")));
        hud.draw_text(L.table_area.x + 14.0f * s, L.table_area.y + 18.0f * s, 0.78f * s,
                      empty_msg, sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.95f);
    } else {
        hud.push_clip_rect(L.table_area.x + 1.0f, L.table_area.y + 1.0f, L.table_area.w - 2.0f, L.table_area.h - 2.0f);
        const int base_scroll = std::max(0, state.scroll_offset);
        for (int r = 0; r < L.max_visible_rows; ++r) {
            const int idx = base_scroll + r;
            if (idx < 0 || idx >= static_cast<int>(filtered.size())) break;
            const auto& row = filtered[static_cast<std::size_t>(idx)];
            const f32 ry = L.table_area.y + 2.0f + static_cast<f32>(r) * L.row_h;
            const bool sel = (idx == state.selected_row);
            if (sel) {
                hud.draw_rect(L.table_area.x + 2.0f, ry, L.table_area.w - 4.0f, L.row_h - 1.0f,
                              sc.button_hover.r, sc.button_hover.g, sc.button_hover.b, 0.92f);
            } else if ((r & 1) == 1) {
                hud.draw_rect(L.table_area.x + 2.0f, ry, L.table_area.w - 4.0f, L.row_h - 1.0f,
                              0.0f, 0.0f, 0.0f, 0.14f);
            }
            const auto& tc = sel ? sc.accent : sc.text_bright;
            const f32 ty = ry + 4.0f * s;
            const f32 ts = 0.72f * s;

            if (row.password_protected) {
                hud.draw_text(L.col_hdr[0].x + 8.0f * s, ty, ts, "LOCK", 0.95f, 0.75f, 0.25f, 1.0f);
            }
            std::string name_col = row.hostname.empty() ? row.address : row.hostname;
            if (!row.friend_name.empty()) name_col = "[" + row.friend_name + "] " + name_col;
            hud.draw_text(L.col_hdr[1].x + 6.0f * s, ty, ts, truncate_str(name_col, 34), tc.r, tc.g, tc.b, 1.0f);
            hud.draw_text(L.col_hdr[2].x + 6.0f * s, ty, ts, truncate_str(row.game_dir, 10), tc.r, tc.g, tc.b, 1.0f);

            std::string pl_str = std::to_string(row.players) + "/" + std::to_string(row.max_players);
            if (row.bot_count > 0) pl_str += " (" + std::to_string(row.bot_count) + "b)";
            hud.draw_text(L.col_hdr[3].x + 6.0f * s, ty, ts, pl_str, tc.r, tc.g, tc.b, 1.0f);
            hud.draw_text(L.col_hdr[4].x + 6.0f * s, ty, ts, truncate_str(row.map_name, 16), tc.r, tc.g, tc.b, 1.0f);

            // Ping color-coded (green < 60, yellow < 130, red >= 130)
            f32 pr = 0.35f, pg = 0.92f, pb = 0.42f;
            if (row.ping_ms >= 130) { pr = 0.96f; pg = 0.35f; pb = 0.28f; }
            else if (row.ping_ms >= 60) { pr = 0.96f; pg = 0.80f; pb = 0.24f; }
            hud.draw_text(L.col_hdr[5].x + 8.0f * s, ty, ts, std::to_string(row.ping_ms), pr, pg, pb, 1.0f);
        }
        hud.pop_clip_rect();
    }

    // Filter strip
    const f32 fy = L.table_area.y + L.table_area.h + 8.0f * s;
    hud.draw_text(L.table_area.x, fy + 4.0f * s, 0.72f * s, "Map:", sc.text_bright.r, sc.text_bright.g, sc.text_bright.b, 1.0f);
    draw_vgui_textbox(hud, L.filter_map, s, state.map_filter, state.focused_field == 1, false);

    hud.draw_text(L.filter_map.x + L.filter_map.w + 10.0f * s, fy + 4.0f * s, 0.72f * s,
                  "Latency:", sc.text_bright.r, sc.text_bright.g, sc.text_bright.b, 1.0f);
    const std::string lat_lbl = state.max_latency_ms <= 0 ? "All" : ("< " + std::to_string(state.max_latency_ms) + "ms");
    hud.draw_vgui_button(L.filter_lat.x, L.filter_lat.y, L.filter_lat.w, L.filter_lat.h, s, lat_lbl, false);

    draw_vgui_checkbox(hud, L.chk_not_full, s, "Not Full", state.filter_not_full);
    draw_vgui_checkbox(hud, L.chk_has_players, s, "Has Players", state.filter_has_players);
    draw_vgui_checkbox(hud, L.chk_no_pw, s, "No Password", state.filter_no_password);

    if (!state.status_text.empty()) {
        hud.draw_text(L.filter_lat.x + L.filter_lat.w + 14.0f * s, fy + 4.0f * s, 0.70f * s,
                      truncate_str(state.status_text, 40), sc.accent.r, sc.accent.g, sc.accent.b, 0.95f);
    }

    // Bottom buttons
    hud.draw_vgui_button(L.btn_refresh_all.x, L.btn_refresh_all.y, L.btn_refresh_all.w, L.btn_refresh_all.h, s, "Refresh All", false);
    hud.draw_vgui_button(L.btn_quick_refresh.x, L.btn_quick_refresh.y, L.btn_quick_refresh.w, L.btn_quick_refresh.h, s, "Quick Refresh", false);
    hud.draw_vgui_button(L.btn_add_server.x, L.btn_add_server.y, L.btn_add_server.w, L.btn_add_server.h, s, "Add Server", false);
    hud.draw_vgui_button(L.btn_favorite.x, L.btn_favorite.y, L.btn_favorite.w, L.btn_favorite.h, s, "Favorite", false);
    hud.draw_vgui_button(L.btn_connect.x, L.btn_connect.y, L.btn_connect.w, L.btn_connect.h, s, "Connect", true);

    // Optional modal popups (Add Server by IP or Enter Password)
    if (state.add_ip_popup_open || state.password_popup_open) {
        hud.draw_rect(0.0f, 0.0f, hud.screen_width(), hud.screen_height(), 0.0f, 0.0f, 0.0f, 0.35f);
        const std::string title = state.add_ip_popup_open ? "Add Server by IP" : "Server Password Required";
        const std::string prompt = state.add_ip_popup_open
            ? "Enter IP:Port (e.g. 192.168.1.50:27015):"
            : ("Password for " + state.pending_connect_address + ":");
        hud.draw_vgui_window(L.popup.x, L.popup.y, L.popup.w, L.popup.h, s, title);
        hud.draw_text(L.popup.x + 16.0f * s, L.popup.y + 40.0f * s, 0.72f * s, prompt,
                      sc.text_bright.r, sc.text_bright.g, sc.text_bright.b, 1.0f);
        if (state.add_ip_popup_open) {
            draw_vgui_textbox(hud, L.popup_input, s, state.add_ip_input, true, false);
        } else {
            draw_vgui_textbox(hud, L.popup_input, s, state.password_input, true, true);
        }
        hud.draw_vgui_button(L.popup_ok.x, L.popup_ok.y, L.popup_ok.w, L.popup_ok.h, s,
                             state.add_ip_popup_open ? "Add" : "Connect", true);
        hud.draw_vgui_button(L.popup_cancel.x, L.popup_cancel.y, L.popup_cancel.w, L.popup_cancel.h, s, "Cancel", false);
    }
}

ServerBrowserHit hit_test_server_browser_dialog(
    f32 screen_w, f32 screen_h, const ServerBrowserDialogState& state, f32 mx, f32 my) noexcept {
    if (!state.visible) return {};
    const auto L = compute_server_browser_layout(screen_w, screen_h);

    if (state.add_ip_popup_open || state.password_popup_open) {
        if (L.popup_ok.contains(mx, my)) return {ServerBrowserHitKind::PopupOkButton};
        if (L.popup_cancel.contains(mx, my)) return {ServerBrowserHitKind::PopupCancelButton};
        if (L.popup_input.contains(mx, my)) return {ServerBrowserHitKind::PopupInputField};
        return {};
    }

    if (L.close_btn.contains(mx, my)) return {ServerBrowserHitKind::CloseButton};
    for (int i = 0; i < 5; ++i) {
        if (L.tabs[i].contains(mx, my)) {
            return {static_cast<ServerBrowserHitKind>(static_cast<u8>(ServerBrowserHitKind::TabInternet) + i)};
        }
    }
    for (int i = 0; i < 6; ++i) {
        if (L.col_hdr[i].contains(mx, my)) {
            return {static_cast<ServerBrowserHitKind>(static_cast<u8>(ServerBrowserHitKind::SortColLock) + i)};
        }
    }
    if (L.table_area.contains(mx, my)) {
        const int r = static_cast<int>((my - L.table_area.y - 2.0f) / L.row_h);
        if (r >= 0 && r < L.max_visible_rows) {
            int filtered_count = 0;
            for (const auto& row : state.rows) {
                if (state.filter_not_full && row.max_players > 0 && row.players >= row.max_players) continue;
                if (state.filter_has_players && row.players == 0) continue;
                if (state.filter_no_password && row.password_protected) continue;
                if (state.max_latency_ms > 0 && row.ping_ms > static_cast<u16>(state.max_latency_ms)) continue;
                if (!state.map_filter.empty() && !contains_ci(row.map_name, state.map_filter)) continue;
                ++filtered_count;
            }
            const int idx = state.scroll_offset + r;
            if (idx >= 0 && idx < filtered_count) {
                return {ServerBrowserHitKind::ServerRow, idx};
            }
        }
    }
    if (L.filter_map.contains(mx, my)) return {ServerBrowserHitKind::FilterMapField};
    if (L.filter_lat.contains(mx, my)) return {ServerBrowserHitKind::FilterLatencyCycle};
    Rect r_nf = {L.chk_not_full.x, L.chk_not_full.y - 2.0f, 120.0f * L.ui_s, L.chk_not_full.h + 6.0f};
    if (r_nf.contains(mx, my)) return {ServerBrowserHitKind::FilterNotFullCheckbox};
    Rect r_hp = {L.chk_has_players.x, L.chk_has_players.y - 2.0f, 140.0f * L.ui_s, L.chk_has_players.h + 6.0f};
    if (r_hp.contains(mx, my)) return {ServerBrowserHitKind::FilterHasPlayersCheckbox};
    Rect r_np = {L.chk_no_pw.x, L.chk_no_pw.y - 2.0f, 140.0f * L.ui_s, L.chk_no_pw.h + 6.0f};
    if (r_np.contains(mx, my)) return {ServerBrowserHitKind::FilterNoPasswordCheckbox};

    if (L.btn_refresh_all.contains(mx, my)) return {ServerBrowserHitKind::RefreshAllButton};
    if (L.btn_quick_refresh.contains(mx, my)) return {ServerBrowserHitKind::QuickRefreshButton};
    if (L.btn_add_server.contains(mx, my)) return {ServerBrowserHitKind::AddServerButton};
    if (L.btn_favorite.contains(mx, my)) return {ServerBrowserHitKind::ToggleFavoriteButton};
    if (L.btn_connect.contains(mx, my)) return {ServerBrowserHitKind::ConnectButton};
    return {};
}

// =============================================================================
// 3. Friends, Presence & Invite VGUI2 Dialog + Live Invite Toast
// =============================================================================

namespace {

struct FriendsLayout {
    f32 ui_s = 1.0f;
    Rect win{};
    Rect close_btn{};
    Rect copy_code_btn{};
    Rect tabs[3]{};
    Rect body{};
    Rect list_area{};
    f32 row_h = 30.0f;

    // Friends tab actions
    Rect add_field{};
    Rect add_btn{};
    Rect btn_invite{};
    Rect btn_join{};
    Rect btn_remove{};

    // Join code tab
    Rect code_field{};
    Rect code_join_btn{};
};

FriendsLayout compute_friends_layout(f32 screen_w, f32 screen_h) noexcept {
    FriendsLayout L{};
    L.ui_s = compute_ui_scale(screen_w, screen_h);
    const f32 s = L.ui_s;

    L.win.w = std::min(screen_w - 40.0f, 560.0f * s);
    L.win.h = std::min(screen_h - 40.0f, 470.0f * s);
    L.win.x = (screen_w - L.win.w) * 0.5f;
    L.win.y = (screen_h - L.win.h) * 0.5f;

    L.close_btn = {L.win.x + L.win.w - 28.0f * s, L.win.y + 5.0f * s, 22.0f * s, 22.0f * s};
    L.copy_code_btn = {L.win.x + L.win.w - 160.0f * s, L.win.y + 38.0f * s, 146.0f * s, 24.0f * s};

    const f32 tab_y = L.win.y + 72.0f * s;
    const f32 tab_h = 26.0f * s;
    L.tabs[0] = {L.win.x + 14.0f * s, tab_y, 92.0f * s, tab_h};
    L.tabs[1] = {L.tabs[0].x + L.tabs[0].w + 2.0f * s, tab_y, 118.0f * s, tab_h};
    L.tabs[2] = {L.tabs[1].x + L.tabs[1].w + 2.0f * s, tab_y, 110.0f * s, tab_h};

    L.body = {L.win.x + 14.0f * s, tab_y + tab_h, L.win.w - 28.0f * s, L.win.h - 114.0f * s};
    L.list_area = {L.body.x + 10.0f * s, L.body.y + 10.0f * s, L.body.w - 20.0f * s, L.body.h - 92.0f * s};
    L.row_h = 30.0f * s;

    const f32 add_y = L.list_area.y + L.list_area.h + 10.0f * s;
    L.add_field = {L.list_area.x, add_y, L.list_area.w - 112.0f * s, 26.0f * s};
    L.add_btn   = {L.add_field.x + L.add_field.w + 8.0f * s, add_y, 104.0f * s, 26.0f * s};

    const f32 act_y = add_y + 34.0f * s;
    L.btn_invite = {L.list_area.x, act_y, 118.0f * s, 26.0f * s};
    L.btn_join   = {L.btn_invite.x + 126.0f * s, act_y, 118.0f * s, 26.0f * s};
    L.btn_remove = {L.list_area.x + L.list_area.w - 94.0f * s, act_y, 94.0f * s, 26.0f * s};

    L.code_field    = {L.body.x + 16.0f * s, L.body.y + 68.0f * s, L.body.w - 32.0f * s, 28.0f * s};
    L.code_join_btn = {L.body.x + 16.0f * s, L.body.y + 108.0f * s, 148.0f * s, 28.0f * s};

    return L;
}

const char* presence_label(net::FriendPresence p) noexcept {
    switch (p) {
        case net::FriendPresence::Offline: return "Offline";
        case net::FriendPresence::Online:  return "Online";
        case net::FriendPresence::InMenu:  return "In Menu";
        case net::FriendPresence::InMatch: return "In Match";
        case net::FriendPresence::InCoop:  return "In Co-op";
    }
    return "Offline";
}

} // namespace

void draw_friends_dialog(HudRenderer& hud, const FriendsDialogState& state) {
    if (!state.visible) return;
    const auto L = compute_friends_layout(hud.screen_width(), hud.screen_height());
    const f32 s = L.ui_s;
    const auto& sc = hud.vgui_scheme();

    hud.draw_rect(0.0f, 0.0f, hud.screen_width(), hud.screen_height(), 0.0f, 0.0f, 0.0f, 0.45f);
    hud.draw_vgui_window(L.win.x, L.win.y, L.win.w, L.win.h, s, "Friends");
    draw_close_x(hud, L.close_btn, s);

    // Local identity header bar
    hud.draw_text(L.win.x + 16.0f * s, L.win.y + 42.0f * s, 0.78f * s,
                  "You: " + state.local_handle, sc.accent.r, sc.accent.g, sc.accent.b, 1.0f);
    hud.draw_text(L.win.x + 225.0f * s, L.win.y + 43.0f * s, 0.68f * s,
                  state.relay_connected ? "[RELAY ONLINE]" : "[LAN / DIRECT]",
                  state.relay_connected ? 0.35f : 0.78f,
                  state.relay_connected ? 0.92f : 0.78f,
                  state.relay_connected ? 0.42f : 0.72f, 1.0f);
    if (!state.active_invite_code.empty()) {
        hud.draw_vgui_button(L.copy_code_btn.x, L.copy_code_btn.y, L.copy_code_btn.w, L.copy_code_btn.h,
                             s, "Copy Invite Code", true);
    }

    hud.draw_vgui_panel(L.body.x, L.body.y, L.body.w, L.body.h, false);
    const std::string req_tab = "Requests (" + std::to_string(state.incoming_requests.size()) + ")";
    draw_vgui_tab(hud, L.tabs[0], s, "Friends", state.active_tab == 0);
    draw_vgui_tab(hud, L.tabs[1], s, req_tab, state.active_tab == 1);
    draw_vgui_tab(hud, L.tabs[2], s, "Join Code", state.active_tab == 2);

    if (state.active_tab == 0) {
        hud.draw_vgui_panel(L.list_area.x, L.list_area.y, L.list_area.w, L.list_area.h, true);
        if (state.friends.empty()) {
            hud.draw_text(L.list_area.x + 12.0f * s, L.list_area.y + 14.0f * s, 0.74f * s,
                          "No friends yet. Add a friend by handle (e.g. Player#1234) below.",
                          sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.95f);
        } else {
            const int max_rows = std::max(1, static_cast<int>(L.list_area.h / L.row_h));
            for (int i = 0; i < std::min<int>(static_cast<int>(state.friends.size()), max_rows); ++i) {
                const auto& fr = state.friends[static_cast<std::size_t>(i)];
                const f32 ry = L.list_area.y + 2.0f + static_cast<f32>(i) * L.row_h;
                const bool sel = (i == state.selected_index);
                if (sel) {
                    hud.draw_rect(L.list_area.x + 2.0f, ry, L.list_area.w - 4.0f, L.row_h - 2.0f,
                                  sc.button_hover.r, sc.button_hover.g, sc.button_hover.b, 0.92f);
                }
                // Presence dot
                f32 dr = 0.50f, dg = 0.50f, db = 0.50f;
                if (fr.presence == net::FriendPresence::InMatch || fr.presence == net::FriendPresence::InCoop) {
                    dr = 0.30f; dg = 0.92f; db = 0.40f;
                } else if (fr.presence != net::FriendPresence::Offline) {
                    dr = 0.96f; dg = 0.80f; db = 0.24f;
                }
                hud.draw_rect(L.list_area.x + 10.0f * s, ry + 10.0f * s, 8.0f * s, 8.0f * s, dr, dg, db, 1.0f);
                hud.draw_text(L.list_area.x + 26.0f * s, ry + 7.0f * s, 0.76f * s,
                              truncate_str(fr.account_id, 24), sc.text_bright.r, sc.text_bright.g, sc.text_bright.b, 1.0f);
                std::string st = presence_label(fr.presence);
                if (!fr.current_map.empty()) st += " - " + fr.current_map;
                hud.draw_text(L.list_area.x + 240.0f * s, ry + 7.0f * s, 0.72f * s,
                              truncate_str(st, 28), dr, dg, db, 1.0f);
            }
        }
        draw_vgui_textbox(hud, L.add_field, s, state.add_friend_input.empty() && state.focused_field != 1
                                                   ? "Enter Name#1234..."
                                                   : state.add_friend_input,
                          state.focused_field == 1, false);
        hud.draw_vgui_button(L.add_btn.x, L.add_btn.y, L.add_btn.w, L.add_btn.h, s, "Add Friend", false);
        hud.draw_vgui_button(L.btn_invite.x, L.btn_invite.y, L.btn_invite.w, L.btn_invite.h, s, "Invite to Game", true);
        hud.draw_vgui_button(L.btn_join.x, L.btn_join.y, L.btn_join.w, L.btn_join.h, s, "Join Game", false);
        hud.draw_vgui_button(L.btn_remove.x, L.btn_remove.y, L.btn_remove.w, L.btn_remove.h, s, "Remove", false);
    } else if (state.active_tab == 1) {
        hud.draw_vgui_panel(L.list_area.x, L.list_area.y, L.list_area.w, L.list_area.h, true);
        if (state.incoming_requests.empty()) {
            hud.draw_text(L.list_area.x + 12.0f * s, L.list_area.y + 14.0f * s, 0.74f * s,
                          "No pending friend requests.", sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 0.95f);
        } else {
            for (int i = 0; i < std::min<int>(static_cast<int>(state.incoming_requests.size()), 7); ++i) {
                const auto& req = state.incoming_requests[static_cast<std::size_t>(i)];
                const f32 ry = L.list_area.y + 4.0f + static_cast<f32>(i) * (L.row_h + 4.0f);
                hud.draw_text(L.list_area.x + 10.0f * s, ry + 6.0f * s, 0.76f * s,
                              req.from_account_id, sc.text_bright.r, sc.text_bright.g, sc.text_bright.b, 1.0f);
                hud.draw_vgui_button(L.list_area.x + L.list_area.w - 178.0f * s, ry + 2.0f, 82.0f * s, 24.0f * s, s, "Accept", true);
                hud.draw_vgui_button(L.list_area.x + L.list_area.w - 88.0f * s, ry + 2.0f, 82.0f * s, 24.0f * s, s, "Decline", false);
            }
        }
    } else {
        hud.draw_text(L.body.x + 16.0f * s, L.body.y + 22.0f * s, 0.78f * s,
                      "Join a Friend's Lobby via Invite Code", sc.accent.r, sc.accent.g, sc.accent.b, 1.0f);
        hud.draw_text(L.body.x + 16.0f * s, L.body.y + 44.0f * s, 0.70f * s,
                      "Paste GSR-XXXX-XXXX-XXXXX or goldsrc-reborn://join/GSR-...",
                      sc.text_dim.r, sc.text_dim.g, sc.text_dim.b, 1.0f);
        draw_vgui_textbox(hud, L.code_field, s, state.join_code_input, state.focused_field == 2, false);
        hud.draw_vgui_button(L.code_join_btn.x, L.code_join_btn.y, L.code_join_btn.w, L.code_join_btn.h,
                             s, "Join Lobby", true);
        if (!state.active_invite_code.empty()) {
            hud.draw_text(L.body.x + 16.0f * s, L.body.y + 158.0f * s, 0.74f * s,
                          "Your Active Lobby Code: " + state.active_invite_code,
                          sc.accent.r, sc.accent.g, sc.accent.b, 1.0f);
        }
    }

    if (!state.status_text.empty()) {
        hud.draw_text(L.win.x + 16.0f * s, L.win.y + L.win.h - 14.0f * s, 0.68f * s,
                      truncate_str(state.status_text, 64), sc.accent.r, sc.accent.g, sc.accent.b, 0.95f);
    }
}

FriendsHit hit_test_friends_dialog(
    f32 screen_w, f32 screen_h, const FriendsDialogState& state, f32 mx, f32 my) noexcept {
    if (!state.visible) return {};
    const auto L = compute_friends_layout(screen_w, screen_h);

    if (L.close_btn.contains(mx, my)) return {FriendsHitKind::CloseButton};
    if (!state.active_invite_code.empty() && L.copy_code_btn.contains(mx, my)) {
        return {FriendsHitKind::CopyInviteCodeButton};
    }
    for (int i = 0; i < 3; ++i) {
        if (L.tabs[i].contains(mx, my)) {
            return {static_cast<FriendsHitKind>(static_cast<u8>(FriendsHitKind::TabFriends) + i)};
        }
    }

    if (state.active_tab == 0) {
        if (L.list_area.contains(mx, my)) {
            const int r = static_cast<int>((my - L.list_area.y - 2.0f) / L.row_h);
            if (r >= 0 && r < static_cast<int>(state.friends.size())) {
                return {FriendsHitKind::FriendRow, r};
            }
        }
        if (L.add_field.contains(mx, my)) return {FriendsHitKind::AddFriendField};
        if (L.add_btn.contains(mx, my)) return {FriendsHitKind::AddFriendButton};
        if (L.btn_invite.contains(mx, my)) return {FriendsHitKind::InviteFriendButton};
        if (L.btn_join.contains(mx, my)) return {FriendsHitKind::JoinFriendButton};
        if (L.btn_remove.contains(mx, my)) return {FriendsHitKind::RemoveFriendButton};
    } else if (state.active_tab == 1) {
        const f32 s = L.ui_s;
        for (int i = 0; i < std::min<int>(static_cast<int>(state.incoming_requests.size()), 7); ++i) {
            const f32 ry = L.list_area.y + 4.0f + static_cast<f32>(i) * (L.row_h + 4.0f);
            Rect acc = {L.list_area.x + L.list_area.w - 178.0f * s, ry + 2.0f, 82.0f * s, 24.0f * s};
            Rect dec = {L.list_area.x + L.list_area.w - 88.0f * s, ry + 2.0f, 82.0f * s, 24.0f * s};
            if (acc.contains(mx, my)) return {FriendsHitKind::AcceptRequestButton, i};
            if (dec.contains(mx, my)) return {FriendsHitKind::DeclineRequestButton, i};
        }
    } else {
        if (L.code_field.contains(mx, my)) return {FriendsHitKind::JoinCodeField};
        if (L.code_join_btn.contains(mx, my)) return {FriendsHitKind::JoinByCodeButton};
    }
    return {};
}

// =============================================================================
// 4. Incoming Friend Invite Toast Banner
// =============================================================================

namespace {

void compute_toast_rects(f32 screen_w, f32 screen_h, Rect& box, Rect& btn_acc, Rect& btn_dec, f32& ui_s) noexcept {
    ui_s = compute_ui_scale(screen_w, screen_h);
    const f32 s = ui_s;
    box.w = 340.0f * s;
    box.h = 84.0f * s;
    box.x = screen_w - box.w - 18.0f * s;
    box.y = 18.0f * s;
    btn_acc = {box.x + 12.0f * s, box.y + box.h - 32.0f * s, 148.0f * s, 24.0f * s};
    btn_dec = {btn_acc.x + btn_acc.w + 14.0f * s, btn_acc.y, 148.0f * s, 24.0f * s};
}

} // namespace

void draw_invite_toast(HudRenderer& hud, const InviteToastState& toast) {
    if (!toast.visible) return;
    Rect box{}, btn_acc{}, btn_dec{};
    f32 s = 1.0f;
    compute_toast_rects(hud.screen_width(), hud.screen_height(), box, btn_acc, btn_dec, s);
    const auto& sc = hud.vgui_scheme();

    hud.draw_vgui_window(box.x, box.y, box.w, box.h, s, "Lobby Invite");
    const std::string line = toast.from_name + " invited you (" + toast.map_name + ")";
    hud.draw_text(box.x + 12.0f * s, box.y + 34.0f * s, 0.72f * s,
                  truncate_str(line, 40), sc.accent.r, sc.accent.g, sc.accent.b, 1.0f);
    hud.draw_vgui_button(btn_acc.x, btn_acc.y, btn_acc.w, btn_acc.h, s, "[F1] Accept", true);
    hud.draw_vgui_button(btn_dec.x, btn_dec.y, btn_dec.w, btn_dec.h, s, "[F2] Decline", false);
}

InviteToastHit hit_test_invite_toast(
    f32 screen_w, f32 screen_h, const InviteToastState& toast, f32 mx, f32 my) noexcept {
    if (!toast.visible) return InviteToastHit::None;
    Rect box{}, btn_acc{}, btn_dec{};
    f32 s = 1.0f;
    compute_toast_rects(screen_w, screen_h, box, btn_acc, btn_dec, s);
    if (btn_acc.contains(mx, my)) return InviteToastHit::Accept;
    if (btn_dec.contains(mx, my)) return InviteToastHit::Decline;
    return InviteToastHit::None;
}

} // namespace gsr::ui
