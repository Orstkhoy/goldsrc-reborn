#include "gsr/ui/ai_debug_studio.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace gsr::ui {

namespace {

struct RectF {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 w = 0.0f;
    f32 h = 0.0f;

    [[nodiscard]] bool contains(f32 px, f32 py) const noexcept {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

struct StudioLayout {
    f32 s = 1.0f;
    RectF top_bar{};
    RectF left_dock{};
    RectF right_dock{};
    RectF radar_box{};

    // Top bar controls
    RectF btn_prev_bot{};
    RectF btn_next_bot{};
    RectF btn_cam_player{};
    RectF btn_cam_pov{};
    RectF btn_cam_chase{};
    RectF btn_cam_free{};
    RectF btn_pause{};
    RectF btn_slow{};
    RectF btn_normal{};
    RectF btn_freeze{};
    RectF btn_coalition{};
    RectF btn_ping{};
    RectF btn_3d_paths{};
    RectF btn_3d_nav{};
    RectF btn_3d_items{};
    RectF btn_radar{};
    RectF btn_close{};

    // Left dock confidence override buttons
    RectF btn_conf_auto{};
    RectF btn_conf_0{};
    RectF btn_conf_25{};
    RectF btn_conf_50{};
    RectF btn_conf_75{};
    RectF btn_conf_100{};
};

StudioLayout compute_layout(f32 sw, f32 sh) noexcept {
    StudioLayout l{};
    l.s = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.72f, 1.35f);
    const f32 s = l.s;
    const f32 pad = 8.0f * s;
    const f32 bar_h = 34.0f * s;
    l.top_bar = {pad, pad, std::max(320.0f, sw - pad * 2.0f), bar_h};

    const f32 dock_y = l.top_bar.y + bar_h + 6.0f * s;
    const f32 dock_h = std::max(260.0f, sh - dock_y - pad);
    const f32 left_w = std::min(308.0f * s, sw * 0.27f);
    const f32 right_w = std::min(296.0f * s, sw * 0.26f);
    l.left_dock = {pad, dock_y, left_w, dock_h};
    l.right_dock = {sw - pad - right_w, dock_y, right_w, dock_h};

    // Top bar horizontal layout
    const f32 by = l.top_bar.y + 5.0f * s;
    const f32 bh = 24.0f * s;
    f32 cx = l.top_bar.x + 150.0f * s;
    const f32 gap = 4.0f * s;
    auto take_btn = [&](f32 w) -> RectF {
        RectF r{cx, by, w * s, bh};
        cx += w * s + gap;
        return r;
    };

    l.btn_prev_bot = take_btn(22.0f);
    cx += 108.0f * s; // Bot name badge space
    l.btn_next_bot = take_btn(22.0f);
    cx += 8.0f * s;

    l.btn_cam_player = take_btn(46.0f);
    l.btn_cam_pov    = take_btn(38.0f);
    l.btn_cam_chase  = take_btn(48.0f);
    l.btn_cam_free   = take_btn(40.0f);
    cx += 8.0f * s;

    l.btn_pause  = take_btn(48.0f);
    l.btn_slow   = take_btn(42.0f);
    l.btn_normal = take_btn(38.0f);
    l.btn_freeze = take_btn(52.0f);
    cx += 8.0f * s;

    l.btn_coalition = take_btn(52.0f);
    l.btn_ping      = take_btn(44.0f);
    l.btn_3d_paths  = take_btn(44.0f);
    l.btn_3d_nav    = take_btn(34.0f);
    l.btn_3d_items  = take_btn(44.0f);
    l.btn_radar     = take_btn(46.0f);

    l.btn_close = {l.top_bar.x + l.top_bar.w - 28.0f * s, by, 24.0f * s, bh};

    // Confidence override strip inside Left Dock (aligned with draw_ai_debug_studio)
    const f32 conf_btn_y = l.left_dock.y + 210.0f * s;
    const f32 conf_btn_h = 18.0f * s;
    const f32 inner_x = l.left_dock.x + 8.0f * s;
    const f32 inner_w = l.left_dock.w - 16.0f * s;
    const f32 cw = (inner_w - 5.0f * 3.0f * s) / 6.0f;
    l.btn_conf_auto = {inner_x + 0.0f * (cw + 3.0f * s), conf_btn_y, cw, conf_btn_h};
    l.btn_conf_0    = {inner_x + 1.0f * (cw + 3.0f * s), conf_btn_y, cw, conf_btn_h};
    l.btn_conf_25   = {inner_x + 2.0f * (cw + 3.0f * s), conf_btn_y, cw, conf_btn_h};
    l.btn_conf_50   = {inner_x + 3.0f * (cw + 3.0f * s), conf_btn_y, cw, conf_btn_h};
    l.btn_conf_75   = {inner_x + 4.0f * (cw + 3.0f * s), conf_btn_y, cw, conf_btn_h};
    l.btn_conf_100  = {inner_x + 5.0f * (cw + 3.0f * s), conf_btn_y, cw, conf_btn_h};

    // Radar box at top of Right Dock
    const f32 rad_side = std::min(l.right_dock.w - 16.0f * s, 212.0f * s);
    l.radar_box = {
        l.right_dock.x + (l.right_dock.w - rad_side) * 0.5f,
        l.right_dock.y + 24.0f * s,
        rad_side,
        rad_side
    };
    return l;
}

void draw_pill(
    HudRenderer& hud,
    const RectF& r,
    f32 s,
    std::string_view label,
    bool active,
    bool hovered,
    f32 ar = 0.92f,
    f32 ag = 0.62f,
    f32 ab = 0.14f
) {
    if (active) {
        hud.draw_rect(r.x, r.y, r.w, r.h, ar * 0.36f, ag * 0.36f, ab * 0.36f, 0.92f);
        hud.draw_rect(r.x, r.y, r.w, 1.5f * s, ar, ag, ab, 0.95f);
        hud.draw_rect(r.x, r.y + r.h - 1.5f * s, r.w, 1.5f * s, ar, ag, ab, 0.95f);
    } else if (hovered) {
        hud.draw_rect(r.x, r.y, r.w, r.h, 0.22f, 0.27f, 0.34f, 0.92f);
        hud.draw_rect(r.x, r.y, r.w, 1.0f * s, 0.55f, 0.68f, 0.85f, 0.85f);
    } else {
        hud.draw_rect(r.x, r.y, r.w, r.h, 0.11f, 0.14f, 0.19f, 0.86f);
        hud.draw_rect(r.x, r.y, r.w, 1.0f * s, 0.26f, 0.32f, 0.40f, 0.65f);
    }
    const f32 ts = 1.05f * s;
    const f32 est_w = static_cast<f32>(label.size()) * 6.0f * ts;
    const f32 tx = r.x + std::max(3.0f * s, (r.w - est_w) * 0.5f);
    const f32 ty = r.y + (r.h - 8.0f * ts) * 0.5f;
    hud.draw_text(
        tx, ty, ts, label,
        active ? 1.0f : 0.84f,
        active ? 0.96f : 0.88f,
        active ? 0.85f : 0.92f,
        0.98f
    );
}

void draw_bar(
    HudRenderer& hud,
    f32 x, f32 y, f32 w, f32 h,
    f32 frac,
    f32 r, f32 g, f32 b
) {
    hud.draw_rect(x, y, w, h, 0.08f, 0.10f, 0.14f, 0.92f);
    const f32 clamped = std::clamp(frac, 0.0f, 1.0f);
    if (clamped > 0.005f) {
        hud.draw_rect(x, y, w * clamped, h, r, g, b, 0.94f);
    }
}

void draw_line_approx(
    HudRenderer& hud,
    f32 x0, f32 y0, f32 x1, f32 y1,
    f32 thickness,
    f32 r, f32 g, f32 b, f32 a
) {
    const f32 dx = x1 - x0;
    const f32 dy = y1 - y0;
    const f32 len = std::sqrt(dx * dx + dy * dy);
    if (len < 1.0f) return;
    const int steps = std::clamp(static_cast<int>(len / std::max(2.5f, thickness * 1.4f)), 2, 10);
    for (int i = 0; i <= steps; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(steps);
        const f32 px = x0 + dx * t - thickness * 0.5f;
        const f32 py = y0 + dy * t - thickness * 0.5f;
        hud.draw_rect(px, py, thickness, thickness, r, g, b, a);
    }
}

} // namespace

AiStudioHit hit_test_ai_debug_studio(
    const AiDebugStudioState& state,
    f32 screen_w,
    f32 screen_h,
    f32 mouse_x,
    f32 mouse_y
) noexcept {
    if (!state.visible) {
        return {};
    }
    const StudioLayout l = compute_layout(screen_w, screen_h);
    if (l.btn_close.contains(mouse_x, mouse_y))      return {AiStudioHitKind::Close, 0.0f};
    if (l.btn_prev_bot.contains(mouse_x, mouse_y))   return {AiStudioHitKind::PrevBot, -1.0f};
    if (l.btn_next_bot.contains(mouse_x, mouse_y))   return {AiStudioHitKind::NextBot, 1.0f};
    if (l.btn_cam_player.contains(mouse_x, mouse_y)) return {AiStudioHitKind::CamPlayer, 0.0f};
    if (l.btn_cam_pov.contains(mouse_x, mouse_y))    return {AiStudioHitKind::CamFirstPerson, 1.0f};
    if (l.btn_cam_chase.contains(mouse_x, mouse_y))  return {AiStudioHitKind::CamChase, 2.0f};
    if (l.btn_cam_free.contains(mouse_x, mouse_y))   return {AiStudioHitKind::CamFree, 3.0f};
    if (l.btn_pause.contains(mouse_x, mouse_y))      return {AiStudioHitKind::SimPause, 0.0f};
    if (l.btn_slow.contains(mouse_x, mouse_y))       return {AiStudioHitKind::SimSlow, 0.25f};
    if (l.btn_normal.contains(mouse_x, mouse_y))     return {AiStudioHitKind::SimNormal, 1.0f};
    if (l.btn_freeze.contains(mouse_x, mouse_y))     return {AiStudioHitKind::ToggleFreeze, 0.0f};
    if (l.btn_coalition.contains(mouse_x, mouse_y))  return {AiStudioHitKind::ToggleCoalition, 0.0f};
    if (l.btn_ping.contains(mouse_x, mouse_y))       return {AiStudioHitKind::PingSound, 0.0f};
    if (l.btn_3d_paths.contains(mouse_x, mouse_y))   return {AiStudioHitKind::Toggle3DPaths, 0.0f};
    if (l.btn_3d_nav.contains(mouse_x, mouse_y))     return {AiStudioHitKind::Toggle3DNav, 0.0f};
    if (l.btn_3d_items.contains(mouse_x, mouse_y))   return {AiStudioHitKind::Toggle3DPickups, 0.0f};
    if (l.btn_radar.contains(mouse_x, mouse_y))      return {AiStudioHitKind::ToggleRadar, 0.0f};

    if (l.btn_conf_auto.contains(mouse_x, mouse_y))  return {AiStudioHitKind::ConfAuto, -1.0f};
    if (l.btn_conf_0.contains(mouse_x, mouse_y))     return {AiStudioHitKind::ConfSet0, 0.0f};
    if (l.btn_conf_25.contains(mouse_x, mouse_y))    return {AiStudioHitKind::ConfSet25, 0.25f};
    if (l.btn_conf_50.contains(mouse_x, mouse_y))    return {AiStudioHitKind::ConfSet50, 0.50f};
    if (l.btn_conf_75.contains(mouse_x, mouse_y))    return {AiStudioHitKind::ConfSet75, 0.75f};
    if (l.btn_conf_100.contains(mouse_x, mouse_y))   return {AiStudioHitKind::ConfSet100, 1.0f};
    return {};
}

void draw_ai_debug_studio(HudRenderer& hud, const AiDebugStudioState& state) {
    if (!state.visible) {
        return;
    }
    const f32 sw = std::max(320.0f, hud.screen_width());
    const f32 sh = std::max(240.0f, hud.screen_height());
    const StudioLayout l = compute_layout(sw, sh);
    const f32 s = l.s;
    const f32 mx = state.mouse_x;
    const f32 my = state.mouse_y;

    // ------------------------------------------------------------------------
    // 1. Top Studio Toolbar
    // ------------------------------------------------------------------------
    hud.draw_rect(l.top_bar.x, l.top_bar.y, l.top_bar.w, l.top_bar.h, 0.05f, 0.07f, 0.10f, 0.90f);
    hud.draw_rect(l.top_bar.x, l.top_bar.y, l.top_bar.w, 2.0f * s, 0.95f, 0.64f, 0.15f, 0.95f);
    hud.draw_text(l.top_bar.x + 10.0f * s, l.top_bar.y + 11.0f * s, 1.25f * s,
                  "AI DEBUG STUDIO", 0.98f, 0.76f, 0.26f, 0.98f);

    draw_pill(hud, l.btn_prev_bot, s, "<", false, l.btn_prev_bot.contains(mx, my));
    {
        char badge[64];
        if (state.bot_count > 0 && state.bot_id >= 0) {
            std::snprintf(badge, sizeof(badge), "%d/%d %.11s",
                          state.selected_slot + 1, state.bot_count, state.bot_name.c_str());
        } else {
            std::snprintf(badge, sizeof(badge), "NO BOTS");
        }
        hud.draw_rect(l.btn_prev_bot.x + l.btn_prev_bot.w + 3.0f * s, l.btn_prev_bot.y,
                      102.0f * s, l.btn_prev_bot.h, 0.09f, 0.12f, 0.16f, 0.92f);
        hud.draw_text(l.btn_prev_bot.x + l.btn_prev_bot.w + 7.0f * s, l.btn_prev_bot.y + 7.0f * s,
                      1.05f * s, badge, 0.94f, 0.96f, 1.0f, 0.98f);
    }
    draw_pill(hud, l.btn_next_bot, s, ">", false, l.btn_next_bot.contains(mx, my));

    draw_pill(hud, l.btn_cam_player, s, "PLYR", state.cam_mode == AiStudioCamMode::Player, l.btn_cam_player.contains(mx, my), 0.28f, 0.78f, 0.98f);
    draw_pill(hud, l.btn_cam_pov,    s, "POV",  state.cam_mode == AiStudioCamMode::BotFirstPerson, l.btn_cam_pov.contains(mx, my), 0.28f, 0.78f, 0.98f);
    draw_pill(hud, l.btn_cam_chase,  s, "CHASE",state.cam_mode == AiStudioCamMode::BotChase, l.btn_cam_chase.contains(mx, my), 0.28f, 0.78f, 0.98f);
    draw_pill(hud, l.btn_cam_free,   s, "FREE", state.cam_mode == AiStudioCamMode::FreeCam, l.btn_cam_free.contains(mx, my), 0.28f, 0.78f, 0.98f);

    draw_pill(hud, l.btn_pause,  s, "PAUSE", state.sim_paused, l.btn_pause.contains(mx, my), 0.95f, 0.30f, 0.25f);
    draw_pill(hud, l.btn_slow,   s, "0.25X", !state.sim_paused && state.time_scale < 0.5f, l.btn_slow.contains(mx, my), 0.95f, 0.72f, 0.18f);
    draw_pill(hud, l.btn_normal, s, "1.0X",  !state.sim_paused && state.time_scale >= 0.5f, l.btn_normal.contains(mx, my), 0.24f, 0.85f, 0.48f);
    draw_pill(hud, l.btn_freeze, s, "FREEZE",state.bots_frozen, l.btn_freeze.contains(mx, my), 0.45f, 0.75f, 1.0f);

    draw_pill(hud, l.btn_coalition, s, "COALIT", state.coalition_active, l.btn_coalition.contains(mx, my), 1.0f, 0.58f, 0.12f);
    draw_pill(hud, l.btn_ping,      s, "PING",   false, l.btn_ping.contains(mx, my), 0.95f, 0.80f, 0.20f);
    draw_pill(hud, l.btn_3d_paths,  s, "PATHS",  state.show_3d_paths, l.btn_3d_paths.contains(mx, my), 0.30f, 0.92f, 0.55f);
    draw_pill(hud, l.btn_3d_nav,    s, "NAV",    state.show_3d_nav, l.btn_3d_nav.contains(mx, my), 0.30f, 0.92f, 0.55f);
    draw_pill(hud, l.btn_3d_items,  s, "ITEMS",  state.show_3d_pickups, l.btn_3d_items.contains(mx, my), 0.30f, 0.92f, 0.55f);
    draw_pill(hud, l.btn_radar,     s, "RADAR",  state.show_radar, l.btn_radar.contains(mx, my), 0.30f, 0.92f, 0.55f);
    draw_pill(hud, l.btn_close,     s, "X",      false, l.btn_close.contains(mx, my), 0.95f, 0.25f, 0.25f);

    // ------------------------------------------------------------------------
    // 2. Left Dock: Vitals, Dynamic Confidence, Utility AI Bars & Inventory
    // ------------------------------------------------------------------------
    hud.draw_rect(l.left_dock.x, l.left_dock.y, l.left_dock.w, l.left_dock.h, 0.05f, 0.07f, 0.10f, 0.84f);
    hud.draw_rect(l.left_dock.x, l.left_dock.y, l.left_dock.w, 1.5f * s, 0.25f, 0.34f, 0.46f, 0.90f);

    const f32 lx = l.left_dock.x + 8.0f * s;
    const f32 lw = l.left_dock.w - 16.0f * s;
    f32 y = l.left_dock.y + 8.0f * s;

    if (state.bot_count <= 0 || state.bot_id < 0) {
        hud.draw_text(lx, y, 1.2f * s, "NO ACTIVE BOTS", 0.95f, 0.72f, 0.22f, 0.95f);
        hud.draw_text(lx, y + 20.0f * s, 1.05f * s, "TYPE: bot_quota 4", 0.78f, 0.84f, 0.90f, 0.90f);
    } else {
        // Identity + Vitals
        char hdr[96];
        std::snprintf(hdr, sizeof(hdr), "#%d %s [%s]", state.bot_id, state.bot_name.c_str(), state.team_label.c_str());
        hud.draw_text(lx, y, 1.25f * s, hdr, 0.98f, 0.98f, 1.0f, 0.98f);
        y += 16.0f * s;

        char meta[96];
        std::snprintf(meta, sizeof(meta), "INTENT: %-11s STANCE: %s",
                      state.intent_label.c_str(), state.stance_label.c_str());
        hud.draw_text(lx, y, 1.02f * s, meta, 0.96f, 0.78f, 0.28f, 0.96f);
        y += 15.0f * s;

        char vit_txt[80];
        std::snprintf(vit_txt, sizeof(vit_txt), "HP %.0f   HEV %.0f   SPD %.0f UPS",
                      state.health, state.armor, state.speed_ups);
        hud.draw_text(lx, y, 1.02f * s, vit_txt, 0.85f, 0.92f, 0.96f, 0.95f);
        y += 13.0f * s;
        const f32 half_w = (lw - 6.0f * s) * 0.5f;
        draw_bar(hud, lx, y, half_w, 7.0f * s, state.health / 100.0f, 0.22f, 0.86f, 0.42f);
        draw_bar(hud, lx + half_w + 6.0f * s, y, half_w, 7.0f * s, state.armor / 100.0f, 0.26f, 0.68f, 0.98f);
        y += 15.0f * s;

        // Dynamic Confidence Panel
        hud.draw_rect(lx, y, lw, 1.0f * s, 0.24f, 0.30f, 0.38f, 0.80f);
        y += 6.0f * s;

        const f32 conf = std::clamp(state.conf_total, 0.0f, 1.0f);
        const f32 cr = (conf < 0.35f) ? 0.95f : (conf < 0.65f ? 0.96f : 0.22f);
        const f32 cg = (conf < 0.35f) ? 0.26f : (conf < 0.65f ? 0.72f : 0.88f);
        const f32 cb = (conf < 0.35f) ? 0.22f : (conf < 0.65f ? 0.16f : 0.42f);
        char c_hdr[64];
        std::snprintf(c_hdr, sizeof(c_hdr), "CONFIDENCE: %.0f%%%s",
                      conf * 100.0f, state.conf_override_active ? " [LOCK]" : "");
        hud.draw_text(lx, y, 1.15f * s, c_hdr, cr, cg, cb, 0.98f);
        y += 15.0f * s;
        draw_bar(hud, lx, y, lw, 10.0f * s, conf, cr, cg, cb);
        y += 15.0f * s;

        struct ConfRow { const char* lbl; f32 val; };
        const ConfRow rows[5] = {
            {"VITALS", state.conf_vitals},
            {"WEAPON", state.conf_weapon},
            {"ALLIES", state.conf_allies},
            {"TERRN ", state.conf_terrain},
            {"MOMENT", state.conf_momentum}
        };
        for (const auto& row : rows) {
            char rb[32];
            std::snprintf(rb, sizeof(rb), "%s %3.0f%%", row.lbl, std::clamp(row.val, 0.0f, 1.0f) * 100.0f);
            hud.draw_text(lx, y, 0.98f * s, rb, 0.78f, 0.84f, 0.90f, 0.94f);
            draw_bar(hud, lx + 82.0f * s, y + 2.0f * s, lw - 82.0f * s, 6.0f * s, row.val, 0.42f, 0.76f, 0.96f);
            y += 13.0f * s;
        }

        // Confidence Override Strip (aligned with StudioLayout::btn_conf_*)
        draw_pill(hud, l.btn_conf_auto, s, "AUTO", !state.conf_override_active, l.btn_conf_auto.contains(mx, my));
        draw_pill(hud, l.btn_conf_0,    s, "0%",   state.conf_override_active && conf < 0.12f, l.btn_conf_0.contains(mx, my), 0.95f, 0.26f, 0.22f);
        draw_pill(hud, l.btn_conf_25,   s, "25%",  state.conf_override_active && conf >= 0.12f && conf < 0.37f, l.btn_conf_25.contains(mx, my), 0.95f, 0.48f, 0.20f);
        draw_pill(hud, l.btn_conf_50,   s, "50%",  state.conf_override_active && conf >= 0.37f && conf < 0.62f, l.btn_conf_50.contains(mx, my), 0.96f, 0.76f, 0.18f);
        draw_pill(hud, l.btn_conf_75,   s, "75%",  state.conf_override_active && conf >= 0.62f && conf < 0.87f, l.btn_conf_75.contains(mx, my), 0.45f, 0.86f, 0.36f);
        draw_pill(hud, l.btn_conf_100,  s, "100%", state.conf_override_active && conf >= 0.87f, l.btn_conf_100.contains(mx, my), 0.22f, 0.92f, 0.46f);

        y = l.btn_conf_auto.y + l.btn_conf_auto.h + 10.0f * s;

        // Utility AI Decision Bars
        hud.draw_rect(lx, y, lw, 1.0f * s, 0.24f, 0.30f, 0.38f, 0.80f);
        y += 6.0f * s;
        hud.draw_text(lx, y, 1.10f * s, "UTILITY AI DECISIONS", 0.96f, 0.78f, 0.28f, 0.96f);
        y += 15.0f * s;
        const std::size_t max_u = std::min<std::size_t>(state.utility_bars.size(), 6u);
        for (std::size_t ui = 0; ui < max_u; ++ui) {
            const auto& ub = state.utility_bars[ui];
            char ul[48];
            std::snprintf(ul, sizeof(ul), "%-14.14s %.2f", ub.name.c_str(), ub.score);
            hud.draw_text(lx, y, 0.96f * s, ul,
                          ub.active ? 1.0f : 0.76f,
                          ub.active ? 0.92f : 0.82f,
                          ub.active ? 0.55f : 0.88f, 0.96f);
            draw_bar(hud, lx + 148.0f * s, y + 2.0f * s, lw - 148.0f * s, 6.0f * s,
                     std::clamp(ub.score / 1.5f, 0.0f, 1.0f),
                     ub.active ? 0.98f : 0.34f,
                     ub.active ? 0.72f : 0.62f,
                     ub.active ? 0.16f : 0.84f);
            y += 13.0f * s;
        }

        // Inventory & Scavenging
        y += 4.0f * s;
        hud.draw_rect(lx, y, lw, 1.0f * s, 0.24f, 0.30f, 0.38f, 0.80f);
        y += 6.0f * s;
        char w_hdr[80];
        std::snprintf(w_hdr, sizeof(w_hdr), "WEAPON: %s (%d/%d)",
                      state.active_weapon.c_str(), state.clip, state.reserve);
        hud.draw_text(lx, y, 1.05f * s, w_hdr, 0.42f, 0.94f, 0.62f, 0.98f);
        y += 14.0f * s;
        const std::size_t max_inv = std::min<std::size_t>(state.inventory.size(), 6u);
        for (std::size_t ii = 0; ii < max_inv && y + 12.0f * s < l.left_dock.y + l.left_dock.h; ++ii) {
            const auto& item = state.inventory[ii];
            char il[64];
            std::snprintf(il, sizeof(il), "%s %-13.13s %2d/%-3d",
                          item.active ? ">" : " ", item.label.c_str(), item.clip, item.reserve);
            hud.draw_text(lx, y, 0.96f * s, il,
                          item.active ? 1.0f : 0.74f,
                          item.active ? 0.96f : 0.80f,
                          item.active ? 0.72f : 0.86f, 0.94f);
            y += 12.5f * s;
        }
        if (!state.pickup_goal_summary.empty() && y + 12.0f * s < l.left_dock.y + l.left_dock.h) {
            hud.draw_text(lx, y + 2.0f * s, 0.96f * s, state.pickup_goal_summary, 0.35f, 0.96f, 0.52f, 0.96f);
        }
    }

    // ------------------------------------------------------------------------
    // 3. Right Dock: Top-Down 2D Tactical Radar + Threats/Hearing + Geometry
    // ------------------------------------------------------------------------
    hud.draw_rect(l.right_dock.x, l.right_dock.y, l.right_dock.w, l.right_dock.h, 0.05f, 0.07f, 0.10f, 0.84f);
    hud.draw_rect(l.right_dock.x, l.right_dock.y, l.right_dock.w, 1.5f * s, 0.25f, 0.34f, 0.46f, 0.90f);

    const f32 rx = l.right_dock.x + 8.0f * s;
    const f32 rw = l.right_dock.w - 16.0f * s;
    f32 ry = l.right_dock.y + 8.0f * s;

    if (state.show_radar) {
        hud.draw_text(rx, ry, 1.08f * s, "TACTICAL GEOMETRY RADAR", 0.96f, 0.78f, 0.28f, 0.96f);
        const RectF& rb = l.radar_box;
        hud.draw_rect(rb.x, rb.y, rb.w, rb.h, 0.03f, 0.05f, 0.08f, 0.94f);
        // Subtle radar crosshair grid
        const f32 rcx = rb.x + rb.w * 0.5f;
        const f32 rcy = rb.y + rb.h * 0.5f;
        hud.draw_rect(rcx - 0.5f, rb.y, 1.0f, rb.h, 0.16f, 0.22f, 0.30f, 0.55f);
        hud.draw_rect(rb.x, rcy - 0.5f, rb.w, 1.0f, 0.16f, 0.22f, 0.30f, 0.55f);

        const f32 half_r = rb.w * 0.46f;
        const std::size_t max_edges = std::min<std::size_t>(state.radar_edges.size(), 64u);
        for (std::size_t ei = 0; ei < max_edges; ++ei) {
            const auto& e = state.radar_edges[ei];
            const f32 px0 = rcx + std::clamp(e.x0, -1.0f, 1.0f) * half_r;
            const f32 py0 = rcy - std::clamp(e.y0, -1.0f, 1.0f) * half_r;
            const f32 px1 = rcx + std::clamp(e.x1, -1.0f, 1.0f) * half_r;
            const f32 py1 = rcy - std::clamp(e.y1, -1.0f, 1.0f) * half_r;
            f32 er = 0.22f, eg = 0.65f, eb = 0.78f, ea = 0.55f;
            if (e.kind == 1u) { er = 0.96f; eg = 0.88f; eb = 0.20f; ea = 0.85f; } // Crouch vent
            else if (e.kind == 2u) { er = 0.95f; eg = 0.25f; eb = 0.22f; ea = 0.78f; } // Danger
            else if (e.kind == 3u) { er = 1.00f; eg = 0.76f; eb = 0.18f; ea = 0.95f; } // Active path
            draw_line_approx(hud, px0, py0, px1, py1, (e.kind == 3u ? 2.4f : 1.6f) * s, er, eg, eb, ea);
        }

        // Draw bot forward FOV cone lines from radar center
        if (state.bot_id >= 0) {
            const f32 yaw_r = state.yaw_deg * (3.14159265f / 180.0f);
            const f32 cone = 0.82f; // ~47 deg half-angle
            const f32 ray_len = half_r * 0.62f;
            draw_line_approx(hud, rcx, rcy,
                             rcx + std::cos(yaw_r + cone) * ray_len,
                             rcy - std::sin(yaw_r + cone) * ray_len,
                             1.5f * s, 1.0f, 0.84f, 0.22f, 0.65f);
            draw_line_approx(hud, rcx, rcy,
                             rcx + std::cos(yaw_r - cone) * ray_len,
                             rcy - std::sin(yaw_r - cone) * ray_len,
                             1.5f * s, 1.0f, 0.84f, 0.22f, 0.65f);
        }

        const std::size_t max_blips = std::min<std::size_t>(state.radar_blips.size(), 32u);
        for (std::size_t bi = 0; bi < max_blips; ++bi) {
            const auto& b = state.radar_blips[bi];
            const f32 bx = rcx + std::clamp(b.rel_x, -1.0f, 1.0f) * half_r;
            const f32 by = rcy - std::clamp(b.rel_y, -1.0f, 1.0f) * half_r;
            f32 sz = 5.0f * s;
            f32 br = 0.9f, bg = 0.9f, bb = 0.9f;
            switch (b.kind) {
                case 0u: br = 1.00f; bg = 0.82f; bb = 0.16f; sz = 7.0f * s; break; // Selected bot
                case 1u: br = 0.26f; bg = 0.84f; bb = 0.98f; sz = 5.5f * s; break; // Ally/other bot
                case 2u: br = 0.98f; bg = 0.24f; bb = 0.22f; sz = 6.0f * s; break; // Enemy
                case 3u: br = 0.24f; bg = 0.96f; bb = 0.44f; sz = 4.5f * s; break; // Weapon pickup
                case 4u: br = 0.34f; bg = 0.62f; bb = 1.00f; sz = 4.5f * s; break; // HP/HEV pickup
                case 5u: br = 1.00f; bg = 0.56f; bb = 0.12f; sz = 5.5f * s; break; // LKP / sound
                default: br = 1.00f; bg = 1.00f; bb = 1.00f; sz = 5.5f * s; break; // Player
            }
            hud.draw_rect(bx - sz * 0.5f, by - sz * 0.5f, sz, sz, br, bg, bb, 0.96f);
        }
        ry = rb.y + rb.h + 10.0f * s;
    }

    // Threats, Hearing & Coalition Card
    hud.draw_rect(rx, ry, rw, 1.0f * s, 0.24f, 0.30f, 0.38f, 0.80f);
    ry += 6.0f * s;
    hud.draw_text(rx, ry, 1.08f * s, "PERCEPTION & COALITION", 0.96f, 0.78f, 0.28f, 0.96f);
    ry += 15.0f * s;
    {
        char aware_l[64];
        std::snprintf(aware_l, sizeof(aware_l), "LOS: %-3s   AWARENESS: %.0f%%",
                      state.enemy_visible ? "YES" : "NO", state.awareness_pct);
        hud.draw_text(rx, ry, 0.98f * s, aware_l,
                      state.enemy_visible ? 1.0f : 0.80f,
                      state.enemy_visible ? 0.36f : 0.86f,
                      state.enemy_visible ? 0.32f : 0.92f, 0.96f);
        ry += 13.5f * s;
    }
    hud.draw_text(rx, ry, 0.96f * s, state.threat_summary.empty() ? "THREAT: NONE" : state.threat_summary, 0.92f, 0.84f, 0.78f, 0.94f);
    ry += 13.5f * s;
    hud.draw_text(rx, ry, 0.96f * s, state.hearing_summary.empty() ? "HEARING: QUIET" : state.hearing_summary, 0.76f, 0.88f, 0.96f, 0.94f);
    ry += 13.5f * s;
    hud.draw_text(rx, ry, 0.96f * s, state.coalition_summary.empty() ? "COALITION: OFF" : state.coalition_summary,
                  state.coalition_active ? 1.0f : 0.72f,
                  state.coalition_active ? 0.74f : 0.78f,
                  state.coalition_active ? 0.20f : 0.84f, 0.96f);
    ry += 18.0f * s;

    // Surrounding Geometry & Navigation Card
    hud.draw_rect(rx, ry, rw, 1.0f * s, 0.24f, 0.30f, 0.38f, 0.80f);
    ry += 6.0f * s;
    hud.draw_text(rx, ry, 1.08f * s, "SURROUNDING GEOMETRY", 0.96f, 0.78f, 0.28f, 0.96f);
    ry += 15.0f * s;
    {
        char g1[80], g2[80], g3[80];
        std::snprintf(g1, sizeof(g1), "NAV NODE: %-5d  WP: %d/%d",
                      state.nav_node_id, state.path_wp_idx, state.path_wp_count);
        std::snprintf(g2, sizeof(g2), "EXPOSURE: %3.0f%%   DANGER: %3.0f%%",
                      state.local_exposure * 100.0f, state.local_danger * 100.0f);
        std::snprintf(g3, sizeof(g3), "COVER: %-3s   LOW CEIL: %s",
                      state.near_cover ? "YES" : "NO",
                      state.crouch_ceiling ? "CROUCH" : "CLEAR");
        hud.draw_text(rx, ry, 0.96f * s, g1, 0.82f, 0.90f, 0.96f, 0.95f);
        ry += 13.5f * s;
        hud.draw_text(rx, ry, 0.96f * s, g2, 0.94f, 0.82f, 0.68f, 0.95f);
        ry += 13.5f * s;
        hud.draw_text(rx, ry, 0.96f * s, g3,
                      state.crouch_ceiling ? 0.98f : 0.76f,
                      state.crouch_ceiling ? 0.90f : 0.92f,
                      state.crouch_ceiling ? 0.24f : 0.78f, 0.96f);
    }
}

} // namespace gsr::ui
