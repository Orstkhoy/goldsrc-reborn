#include "gsr/ui/hud_renderer.hpp"
#include "gsr/ui/hud_hl1_weapons.hpp"
#include "gsr/ui/vgui_options_menus.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace gsr::ui {
namespace { constexpr u32 kCellSize = 16u; }

void HudRenderer::draw_goldsrc_hud(const HudStatusState& state) {
    const auto& sc = scheme_;
    const f32 kAmbR = sc.hud_primary.r;
    const f32 kAmbG = sc.hud_primary.g;
    const f32 kAmbB = sc.hud_primary.b;
    const f32 kRedR = sc.hud_critical.r;
    const f32 kRedG = sc.hud_critical.g;
    const f32 kRedB = sc.hud_critical.b;

    const f32 ui_s = std::clamp(std::min(screen_w_ / 1280.0f, screen_h_ / 720.0f), 0.50f, 2.0f);
    const bool hide_alive_hud = state.is_dead || state.mp_spectating;

    auto measure_hud_number_w = [&](int value, f32 scale) noexcept -> f32 {
        const std::string digits = std::to_string(std::max(0, value));
        const auto* zero = find_hud_sprite("number_0");
        if (zero && zero->width > 0) {
            f32 total_w = 0.0f;
            for (char c : digits) {
                if (c < '0' || c > '9') continue;
                char sname[16];
                std::snprintf(sname, sizeof(sname), "number_%c", c);
                const auto* d = find_hud_sprite(sname);
                if (d && d->width > 0) {
                    total_w += static_cast<f32>(d->width) * scale;
                }
            }
            return total_w;
        }
        const f32 ts = 1.45f * scale;
        const f32 adv = 11.5f * ts;
        const f32 extra = (static_cast<f32>(kCellSize) - 11.5f) * ts;
        return static_cast<f32>(digits.size()) * adv + extra;
    };

    // Muzzle flash is rendered via 3D dynamic lighting (no 2D HUD square overlay).

    // Authentic Sniper Scope Overlay (AWP / Scout / G3SG1 / Crossbow)
    if (state.is_scoped && !hide_alive_hud) {
        const f32 cx = screen_w_ * 0.5f;
        const f32 cy = screen_h_ * 0.5f;
        const f32 scope_r = std::min(screen_w_, screen_h_) * 0.46f;
        // Black side bars outside the circular scope field
        if (cx > scope_r) {
            draw_rect(0.0f, 0.0f, cx - scope_r, screen_h_, 0.0f, 0.0f, 0.0f, 0.98f);
            draw_rect(cx + scope_r, 0.0f, screen_w_ - (cx + scope_r), screen_h_, 0.0f, 0.0f, 0.0f, 0.98f);
        }
        if (cy > scope_r) {
            draw_rect(0.0f, 0.0f, screen_w_, cy - scope_r, 0.0f, 0.0f, 0.0f, 0.98f);
            draw_rect(0.0f, cy + scope_r, screen_w_, screen_h_ - (cy + scope_r), 0.0f, 0.0f, 0.0f, 0.98f);
        }
        // Thin authentic black sniper crosshair + mil-dots
        const f32 thick = std::max(1.5f, 1.6f * ui_s);
        draw_rect(0.0f, cy - thick * 0.5f, screen_w_, thick, 0.01f, 0.01f, 0.01f, 0.94f);
        draw_rect(cx - thick * 0.5f, 0.0f, thick, screen_h_, 0.01f, 0.01f, 0.01f, 0.94f);
        for (int t = -3; t <= 3; ++t) {
            if (t == 0) continue;
            const f32 off = static_cast<f32>(t) * 28.0f * ui_s;
            draw_rect(cx + off - 1.0f, cy - 5.0f * ui_s, 2.0f, 10.0f * ui_s, 0.01f, 0.01f, 0.01f, 0.90f);
            draw_rect(cx - 5.0f * ui_s, cy + off - 1.0f, 10.0f * ui_s, 2.0f, 0.01f, 0.01f, 0.01f, 0.90f);
        }
        draw_rect(cx - 2.0f, cy - 2.0f, 4.0f, 4.0f, 1.0f, 0.20f, 0.12f, 0.95f);
    } else if (state.show_crosshair && !hide_alive_hud) {
        if (!state.is_cstrike) {
            draw_hl1_crosshair(*this, state, ui_s, kAmbR, kAmbG, kAmbB);
        } else {
            const f32 arm_scale = std::clamp(state.crosshair_arm_scale, 0.45f, 2.25f);
            const f32 ca = std::clamp(state.crosshair_a, 0.15f, 1.0f);
            if (state.has_custom_crosshair_color || state.crosshair_green || state.crosshair_gap_px > 4.5f || std::abs(arm_scale - 1.0f) > 0.05f) {
                const f32 cr = state.has_custom_crosshair_color ? state.crosshair_r : (state.crosshair_green ? 0.25f : kAmbR);
                const f32 cg = state.has_custom_crosshair_color ? state.crosshair_g : (state.crosshair_green ? 0.96f : kAmbG);
                const f32 cb = state.has_custom_crosshair_color ? state.crosshair_b : (state.crosshair_green ? 0.30f : kAmbB);
                const f32 cx = screen_w_ * 0.5f;
                const f32 cy = screen_h_ * 0.5f;
                const f32 gap = std::clamp(state.crosshair_gap_px, 2.0f, 36.0f) * ui_s;
                const f32 len = 8.0f * arm_scale * ui_s;
                const f32 th = std::max(2.0f, 2.0f * ui_s);
                draw_rect(cx - gap - len, cy - th * 0.5f, len, th, cr, cg, cb, ca);
                draw_rect(cx + gap,       cy - th * 0.5f, len, th, cr, cg, cb, ca);
                draw_rect(cx - th * 0.5f, cy - gap - len, th, len, cr, cg, cb, ca);
                draw_rect(cx - th * 0.5f, cy + gap,       th, len, cr, cg, cb, ca);
            } else {
                draw_crosshair(kAmbR, kAmbG, kAmbB, ca);
            }
        }
    }

    // Authentic Counter-Strike 1.6 Top-Left Radar & Left-Edge Objective Icons
    if (!hide_alive_hud) {
        if (state.is_cstrike) {
            draw_cs_radar(state, ui_s);
        }
        draw_cs_objective_icons(state, ui_s);
    }

    // Bottom HUD (Original Half-Life 1 & Counter-Strike 1.6 sprite-driven digits & icons!)
    // Pre-HEV Suit Gate (#62): hide Health, Suit, and empty-handed ammo readout until item_suit is equipped.
    const bool hide_pre_suit_hud = (!state.is_cstrike && !state.has_suit);
    const f32 pad = 22.0f * ui_s;
    const f32 hud_y = screen_h_ - pad - 34.0f * ui_s;
    const f32 spr_s = 1.15f * ui_s;

    if (!hide_alive_hud && !hide_pre_suit_hud) {
        const bool low_hp = state.health <= 25;
        const f32 hp_r = low_hp ? kRedR : kAmbR;
        const f32 hp_g = low_hp ? kRedG : kAmbG;
        const f32 hp_b = low_hp ? kRedB : kAmbB;

        // Health: real `cross` sprite from 640hud7.spr + `number_0..9` sprites!
        if (!draw_hud_sprite("cross", pad, hud_y, spr_s, hp_r, hp_g, hp_b, 0.95f)) {
            draw_text(pad, hud_y + 3.0f * ui_s, 1.45f * ui_s, "+", hp_r, hp_g, hp_b, 0.95f);
        }
        draw_hud_number(state.health, pad + 34.0f * ui_s, hud_y, spr_s, hp_r, hp_g, hp_b, 0.95f);

        // Armor / HEV Suit: real `suit_full` / `suit_empty` / `suithelmet_full` sprite + `number_0..9`!
        const f32 suit_x = pad + 152.0f * ui_s;
        const char* suit_spr = (state.is_cstrike && state.has_helmet)
            ? "suithelmet_full"
            : (state.suit > 0 ? "suit_full" : "suit_empty");
        if (!draw_hud_sprite(suit_spr, suit_x, hud_y, spr_s, kAmbR, kAmbG, kAmbB, 0.92f)) {
            if (!draw_hud_sprite("suit_empty", suit_x, hud_y, spr_s, kAmbR, kAmbG, kAmbB, 0.92f)) {
                draw_text(suit_x, hud_y + 5.0f * ui_s, 1.05f * ui_s,
                          state.is_cstrike ? (state.has_helmet ? "K+H" : "KEV") : "HEV",
                          kAmbR, kAmbG, kAmbB, 0.90f);
            }
        }
        draw_hud_number(state.suit, suit_x + 42.0f * ui_s, hud_y, spr_s, kAmbR, kAmbG, kAmbB, 0.92f);

        // CS 1.6 Bottom-Center Round Timer (`stopwatch` sprite + MM:SS)
        if (state.is_cstrike) {
            const int sec = std::max(0, state.cs_round_time_s);
            char tbuf[16];
            std::snprintf(tbuf, sizeof(tbuf), "%d:%02d", sec / 60, sec % 60);
            const f32 tx = screen_w_ * 0.5f - 48.0f * ui_s;
            const f32 tr = state.cs_bomb_planted ? kRedR : kAmbR;
            const f32 tg = state.cs_bomb_planted ? kRedG : kAmbG;
            const f32 tb = state.cs_bomb_planted ? kRedB : kAmbB;
            if (!draw_hud_sprite(state.cs_bomb_planted ? "c4" : "stopwatch", tx - 28.0f * ui_s, hud_y + 2.0f * ui_s, spr_s, tr, tg, tb, 0.95f)) {
                draw_text(tx - 30.0f * ui_s, hud_y + 6.0f * ui_s, 0.90f * ui_s,
                          state.cs_bomb_planted ? "C4" : "T", tr, tg, tb, 0.95f);
            }
            draw_text(tx + 4.0f * ui_s, hud_y + 4.0f * ui_s, 1.35f * ui_s, tbuf, tr, tg, tb, 0.95f);
        }

        // Bottom-Right Ammo Counter (right-aligned so large reserve/clip digits never clip off-screen)
        const f32 ammo_right = screen_w_ - pad;
        if (!state.is_melee) {
            if (state.is_reloading) {
                const f32 reload_s = 1.00f * ui_s;
                const f32 reload_w = 9.0f * 11.5f * reload_s + (static_cast<f32>(kCellSize) - 11.5f) * reload_s;
                draw_text(ammo_right - reload_w, hud_y + 6.0f * ui_s, reload_s,
                          "RELOADING", kAmbR, kAmbG, kAmbB, 0.92f);
            } else if (!state.has_clip) {
                const bool low = (state.ammo_reserve == 0);
                const f32 res_w = measure_hud_number_w(state.ammo_reserve, spr_s);
                draw_hud_number(state.ammo_reserve, ammo_right - res_w, hud_y, spr_s,
                                low ? kRedR : kAmbR, low ? kRedG : kAmbG, low ? kRedB : kAmbB, 0.95f);
            } else {
                const bool low = (state.ammo_clip == 0);
                const f32 res_w = measure_hud_number_w(state.ammo_reserve, spr_s);
                const f32 res_x = ammo_right - res_w;
                const f32 div_x = res_x - 12.0f * ui_s;
                const f32 clip_w = measure_hud_number_w(state.ammo_clip, spr_s);
                const f32 clip_x = div_x - 10.0f * ui_s - clip_w;
                draw_hud_number(state.ammo_clip, clip_x, hud_y, spr_s,
                                low ? kRedR : kAmbR, low ? kRedG : kAmbG, low ? kRedB : kAmbB, 0.95f);
                draw_rect(div_x, hud_y + 4.0f * ui_s, 2.0f * ui_s, 24.0f * ui_s, kAmbR, kAmbG, kAmbB, 0.55f);
                draw_hud_number(state.ammo_reserve, res_x, hud_y, spr_s, kAmbR, kAmbG, kAmbB, 0.90f);
                if (state.secondary_ammo >= 0) {
                    const std::string g_str = "G:" + std::to_string(state.secondary_ammo);
                    const f32 gs = 0.90f * ui_s;
                    const f32 g_w = static_cast<f32>(g_str.size()) * 11.5f * gs + (static_cast<f32>(kCellSize) - 11.5f) * gs;
                    draw_text(clip_x - 16.0f * ui_s - g_w, hud_y + 8.0f * ui_s, gs,
                              g_str, kAmbR, kAmbG, kAmbB, 0.92f);
                }
            }
        } else {
            const f32 ws = 0.95f * ui_s;
            const f32 ww = static_cast<f32>(state.weapon_name.size()) * 11.5f * ws + (static_cast<f32>(kCellSize) - 11.5f) * ws;
            draw_text(ammo_right - ww, hud_y + 6.0f * ui_s, ws,
                      state.weapon_name, kAmbR, kAmbG, kAmbB, 0.85f);
        }

        // CS 1.6 Green `$` Cash directly above bottom-right ammo (right-aligned so $16000 never clips!)
        if (state.show_money) {
            const f32 my = hud_y - 38.0f * ui_s;
            const auto& mc = sc.hud_money;
            const f32 num_w = measure_hud_number_w(state.money_amount, spr_s);
            const auto* dollar_spr = find_hud_sprite("dollar");
            const f32 sym_w = (dollar_spr && dollar_spr->width > 0)
                ? (static_cast<f32>(dollar_spr->width) * spr_s + 4.0f * ui_s)
                : (20.0f * ui_s);
            const f32 num_x = ammo_right - num_w;
            const f32 mx = num_x - sym_w;
            if (!draw_hud_sprite("dollar", mx, my, spr_s, mc.r, mc.g, mc.b, 0.95f)) {
                draw_text(mx, my + 3.0f * ui_s, 1.35f * ui_s, "$", mc.r, mc.g, mc.b, 0.95f);
            }
            draw_hud_number(state.money_amount, num_x, my, spr_s, mc.r, mc.g, mc.b, 0.95f);
        }

        if (!state.weapon_mode_tag.empty()) {
            const f32 ty = hud_y - (state.show_money ? 68.0f : 32.0f) * ui_s;
            draw_text(ammo_right - 126.0f * ui_s, ty, 0.78f * ui_s, state.weapon_mode_tag, kAmbR, kAmbG, kAmbB, 0.92f);
        }

        if (state.charge_ratio > 0.01f) {
            const f32 cw = 160.0f * ui_s * std::clamp(state.charge_ratio, 0.0f, 1.0f);
            draw_rect(ammo_right - 166.0f * ui_s, hud_y - 12.0f * ui_s, 160.0f * ui_s, 5.0f * ui_s, 0.05f, 0.06f, 0.08f, 0.70f);
            draw_rect(ammo_right - 166.0f * ui_s, hud_y - 12.0f * ui_s, cw, 5.0f * ui_s, 1.0f, 0.85f, 0.20f, 0.95f);
        }
    }

    // Authentic GoldSrc 1..5 Multi-Weapon Bucket Selector (supports multiple weapons per slot key 1..5!)
    f32 weapon_hud_bottom_y = 0.0f;
    bool has_bucket_items = false;
    for (const auto& bk : state.weapon_buckets) {
        if (!bk.empty()) { has_bucket_items = true; break; }
    }
    if (!hide_alive_hud && has_bucket_items && !state.is_cstrike) {
        weapon_hud_bottom_y = draw_hl1_weapon_buckets(*this, state, ui_s, kAmbR, kAmbG, kAmbB, kRedR, kRedG, kRedB);
    } else if (!hide_alive_hud && has_bucket_items) {
        const f32 active_w = 156.0f * ui_s;
        const f32 compact_w = 38.0f * ui_s;
        const f32 gap_w = 6.0f * ui_s;
        f32 total_w = 0.0f;
        const int display_bucket = (state.weapon_bucket_preview_open && state.preview_weapon_bucket >= 0 && state.preview_weapon_bucket < 5)
            ? state.preview_weapon_bucket
            : state.active_weapon_bucket;
        for (std::size_t b = 0; b < 5u; ++b) {
            const bool is_act = (static_cast<int>(b) == display_bucket);
            total_w += (is_act ? active_w : compact_w) + (b + 1u < 5u ? gap_w : 0.0f);
        }
        f32 ix = (screen_w_ - total_w) * 0.5f;
        const f32 sy = state.is_multiplayer ? 46.0f * ui_s : 14.0f * ui_s;
        const f32 hdr_h = 22.0f * ui_s;
        for (std::size_t b = 0; b < 5u; ++b) {
            const auto& items = state.weapon_buckets[b];
            const bool is_act = (static_cast<int>(b) == display_bucket);
            const bool has_any = !items.empty();
            const f32 bw = is_act ? active_w : compact_w;
            const std::string bucket_spr = "bucket" + std::to_string(b + 1u);

            draw_rect(ix, sy, bw, hdr_h, 0.02f, 0.025f, 0.02f, is_act ? 0.72f : (has_any ? 0.44f : 0.22f));
            draw_rect(ix, sy, bw, 1.2f * ui_s, kAmbR, kAmbG, kAmbB, is_act ? 0.94f : (has_any ? 0.48f : 0.18f));
            draw_rect(ix, sy + hdr_h - 1.2f * ui_s, bw, 1.2f * ui_s, kAmbR, kAmbG, kAmbB, is_act ? 0.94f : (has_any ? 0.48f : 0.18f));
            if (const auto* bspr = find_hud_sprite(bucket_spr)) {
                const f32 bsc = (hdr_h - 4.0f * ui_s) / std::max<f32>(1.0f, static_cast<f32>(bspr->height));
                draw_hud_sprite(bucket_spr, ix + 5.0f * ui_s, sy + 2.0f * ui_s, bsc,
                                kAmbR, kAmbG, kAmbB, is_act ? 0.98f : (has_any ? 0.65f : 0.25f));
            } else {
                draw_text(ix + 8.0f * ui_s, sy + 4.5f * ui_s, 0.70f * ui_s,
                          std::to_string(b + 1u), kAmbR, kAmbG, kAmbB, is_act ? 0.98f : (has_any ? 0.72f : 0.28f));
            }
            // Show small item-count pips on buckets holding multiple weapons
            if (items.size() > 1u) {
                const std::string cnt = "x" + std::to_string(items.size());
                draw_text(ix + bw - 18.0f * ui_s, sy + 6.0f * ui_s, 0.50f * ui_s,
                          cnt, kAmbR, kAmbG, kAmbB, is_act ? 0.90f : 0.62f);
            }

            if (is_act && has_any) {
                f32 card_y = sy + hdr_h + 3.0f * ui_s;
                const f32 card_h = 44.0f * ui_s;
                for (std::size_t ii = 0; ii < items.size(); ++ii) {
                    const auto& item = items[ii];
                    const bool hi = state.weapon_bucket_preview_open
                        ? (static_cast<int>(ii) == state.preview_weapon_item)
                        : item.active;
                    const f32 bg_a = hi ? 0.78f : 0.44f;
                    const f32 bd_a = hi ? 0.96f : 0.36f;
                    const f32 fg_a = hi ? 0.99f : 0.58f;
                    draw_rect(ix, card_y, bw, card_h, 0.02f, 0.025f, 0.02f, bg_a);
                    draw_rect(ix, card_y, bw, 1.4f * ui_s, kAmbR, kAmbG, kAmbB, bd_a);
                    draw_rect(ix, card_y + card_h - 1.4f * ui_s, bw, 1.4f * ui_s, kAmbR, kAmbG, kAmbB, bd_a);
                    draw_rect(ix, card_y, 1.4f * ui_s, card_h, kAmbR, kAmbG, kAmbB, bd_a);
                    draw_rect(ix + bw - 1.4f * ui_s, card_y, 1.4f * ui_s, card_h, kAmbR, kAmbG, kAmbB, bd_a);

                    const f32 ammo_r = std::clamp(item.ammo_ratio, 0.0f, 1.0f);
                    draw_rect(ix + 5.0f * ui_s, card_y + 4.0f * ui_s, (bw - 10.0f * ui_s) * ammo_r, 2.8f * ui_s,
                              ammo_r > 0.25f ? 0.22f : kRedR, ammo_r > 0.25f ? 0.86f : kRedG, ammo_r > 0.25f ? 0.30f : kRedB,
                              item.active ? 0.92f : 0.52f);

                    bool drew_sprite = false;
                    if (!item.sprite.empty()) {
                        if (const auto* wspr = find_hud_sprite(item.sprite)) {
                            const f32 max_w = bw - 14.0f * ui_s;
                            const f32 max_h = card_h - 14.0f * ui_s;
                            const f32 scale = std::min(max_w / std::max<f32>(1.0f, static_cast<f32>(wspr->width)),
                                                       max_h / std::max<f32>(1.0f, static_cast<f32>(wspr->height)));
                            const f32 sw = static_cast<f32>(wspr->width) * scale;
                            const f32 sh = static_cast<f32>(wspr->height) * scale;
                            draw_hud_sprite(item.sprite, ix + (bw - sw) * 0.5f, card_y + 8.0f * ui_s + (max_h - sh) * 0.5f,
                                            scale, kAmbR, kAmbG, kAmbB, fg_a);
                            drew_sprite = true;
                        }
                    }
                    if (!drew_sprite) {
                        const f32 ts = 0.58f * ui_s;
                        std::string label = item.label;
                        if (label.size() > 14u) label = label.substr(0, 12u) + "..";
                        draw_text(ix + 7.0f * ui_s, card_y + 17.0f * ui_s, ts, label, kAmbR, kAmbG, kAmbB, fg_a);
                    }
                    card_y += card_h + 3.0f * ui_s;
                }
                if (state.weapon_bucket_preview_open) {
                    draw_text(ix + 6.0f * ui_s, card_y + 2.0f * ui_s, 0.54f * ui_s,
                              "[ATTACK] EQUIP", kAmbR, kAmbG, kAmbB, 0.92f);
                    card_y += 14.0f * ui_s;
                }
                weapon_hud_bottom_y = std::max(weapon_hud_bottom_y, card_y);
            } else {
                weapon_hud_bottom_y = std::max(weapon_hud_bottom_y, sy + hdr_h);
            }
            ix += bw + gap_w;
        }
    } else if (!hide_alive_hud && !state.weapon_slots_bar.empty()) {
        const std::size_t n = std::min<std::size_t>(state.weapon_slots_bar.size(), 5u);
        const f32 active_w = 152.0f * ui_s;
        const f32 compact_w = 34.0f * ui_s;
        const f32 gap_w = 6.0f * ui_s;
        f32 total_w = 0.0f;
        for (std::size_t i = 0; i < n; ++i) {
            const bool active = (static_cast<int>(i) == state.active_slot_bar_index);
            total_w += (active ? active_w : compact_w) + (i + 1 < n ? gap_w : 0.0f);
        }
        f32 ix = (screen_w_ - total_w) * 0.5f;
        const f32 sy = state.is_multiplayer ? 46.0f * ui_s : 14.0f * ui_s;
        const f32 hdr_h = 22.0f * ui_s;
        for (std::size_t i = 0; i < n; ++i) {
            const bool active = (static_cast<int>(i) == state.active_slot_bar_index);
            const f32 bw = active ? active_w : compact_w;
            const std::string bucket_spr = "bucket" + std::to_string(i + 1u);
            // Slot number header box (authentic GoldSrc bucket1..5)
            draw_rect(ix, sy, bw, hdr_h, 0.02f, 0.025f, 0.02f, active ? 0.68f : 0.38f);
            draw_rect(ix, sy, bw, 1.2f * ui_s, kAmbR, kAmbG, kAmbB, active ? 0.92f : 0.35f);
            draw_rect(ix, sy + hdr_h - 1.2f * ui_s, bw, 1.2f * ui_s, kAmbR, kAmbG, kAmbB, active ? 0.92f : 0.35f);
            if (const auto* bspr = find_hud_sprite(bucket_spr)) {
                const f32 bsc = (hdr_h - 4.0f * ui_s) / std::max<f32>(1.0f, static_cast<f32>(bspr->height));
                draw_hud_sprite(bucket_spr, ix + 5.0f * ui_s, sy + 2.0f * ui_s, bsc,
                                kAmbR, kAmbG, kAmbB, active ? 0.98f : 0.55f);
            } else {
                draw_text(ix + 8.0f * ui_s, sy + 4.5f * ui_s, 0.70f * ui_s,
                          std::to_string(i + 1u), kAmbR, kAmbG, kAmbB, active ? 0.98f : 0.60f);
            }

            if (active) {
                const f32 card_y = sy + hdr_h + 3.0f * ui_s;
                const f32 card_h = 46.0f * ui_s;
                draw_rect(ix, card_y, bw, card_h, 0.02f, 0.025f, 0.02f, 0.66f);
                draw_rect(ix, card_y, bw, 1.5f * ui_s, kAmbR, kAmbG, kAmbB, 0.88f);
                draw_rect(ix, card_y + card_h - 1.5f * ui_s, bw, 1.5f * ui_s, kAmbR, kAmbG, kAmbB, 0.88f);
                draw_rect(ix, card_y, 1.5f * ui_s, card_h, kAmbR, kAmbG, kAmbB, 0.88f);
                draw_rect(ix + bw - 1.5f * ui_s, card_y, 1.5f * ui_s, card_h, kAmbR, kAmbG, kAmbB, 0.88f);

                // Ammo bar along top of active weapon bucket
                const f32 ammo_r = (i < state.weapon_slots_ammo_ratio.size())
                    ? std::clamp(state.weapon_slots_ammo_ratio[i], 0.0f, 1.0f) : 1.0f;
                draw_rect(ix + 5.0f * ui_s, card_y + 4.0f * ui_s, (bw - 10.0f * ui_s) * ammo_r, 3.0f * ui_s,
                          ammo_r > 0.25f ? 0.22f : kRedR, ammo_r > 0.25f ? 0.86f : kRedG, ammo_r > 0.25f ? 0.30f : kRedB, 0.90f);

                // Draw authentic original 640hud*.spr weapon sprite if available!
                bool drew_sprite = false;
                if (i < state.weapon_slots_sprites.size() && !state.weapon_slots_sprites[i].empty()) {
                    if (const auto* wspr = find_hud_sprite(state.weapon_slots_sprites[i])) {
                        const f32 max_w = bw - 14.0f * ui_s;
                        const f32 max_h = card_h - 14.0f * ui_s;
                        const f32 scale = std::min(max_w / std::max<f32>(1.0f, static_cast<f32>(wspr->width)),
                                                   max_h / std::max<f32>(1.0f, static_cast<f32>(wspr->height)));
                        const f32 sw = static_cast<f32>(wspr->width) * scale;
                        const f32 sh = static_cast<f32>(wspr->height) * scale;
                        draw_hud_sprite(state.weapon_slots_sprites[i], ix + (bw - sw) * 0.5f, card_y + 8.0f * ui_s + (max_h - sh) * 0.5f,
                                        scale, kAmbR, kAmbG, kAmbB, 0.96f);
                        drew_sprite = true;
                    }
                }
                if (!drew_sprite) {
                    const f32 ts = 0.62f * ui_s;
                    std::string label = state.weapon_slots_bar[i];
                    if (label.size() > 14u) label = label.substr(0, 12u) + "..";
                    draw_text(ix + 7.0f * ui_s, card_y + 18.0f * ui_s, ts, label, kAmbR, kAmbG, kAmbB, 0.98f);
                }
                weapon_hud_bottom_y = std::max(weapon_hud_bottom_y, card_y + card_h + 3.0f * ui_s);
            } else {
                weapon_hud_bottom_y = std::max(weapon_hud_bottom_y, sy + hdr_h);
            }
            ix += bw + gap_w;
        }
    }

    if (state.mp_spectating) {
        const f32 top_h = 46.0f * ui_s;
        const f32 bot_h = 44.0f * ui_s;
        const f32 top_y = state.is_multiplayer ? (pad + 26.0f * ui_s) : 0.0f;
        const f32 bot_y = screen_h_ - bot_h;
        // Authentic CS 1.6 top & bottom black spectator letterbox bars
        draw_rect(0.0f, top_y, screen_w_, top_h, 0.02f, 0.025f, 0.03f, 0.86f);
        draw_rect(0.0f, top_y + top_h - 1.5f * ui_s, screen_w_, 1.5f * ui_s, sc.accent.r, sc.accent.g, sc.accent.b, 0.75f);

        const std::string mode_lbl = state.spectator_mode_label.empty() ? "FREE LOOK" : state.spectator_mode_label;
        const std::string top_left = std::string(state.is_cstrike ? "CS 1.6 SPECTATOR  -  " : "SPECTATOR  -  ") + mode_lbl;
        draw_text(pad, top_y + 14.0f * ui_s, 0.86f * ui_s, top_left, kAmbR, kAmbG, kAmbB, 0.98f);

        if (state.is_cstrike) {
            const std::string score_str = "CT " + std::to_string(state.cs_ct_score) + "  :  " + std::to_string(state.cs_t_score) + " T";
            const f32 sw = static_cast<f32>(score_str.size()) * 11.5f * (0.86f * ui_s);
            draw_text(screen_w_ - pad - sw - 8.0f * ui_s, top_y + 14.0f * ui_s, 0.86f * ui_s, score_str,
                      0.90f, 0.94f, 0.98f, 0.96f);
        }

        draw_rect(0.0f, bot_y, screen_w_, bot_h, 0.02f, 0.025f, 0.03f, 0.86f);
        draw_rect(0.0f, bot_y, screen_w_, 1.5f * ui_s, sc.accent.r, sc.accent.g, sc.accent.b, 0.75f);

        std::string target_line = state.spectator_target_name.empty()
            ? "FREE CAMERA"
            : (state.spectator_target_name + "  (" + std::to_string(state.spectator_target_hp) + " HP)");
        const f32 tr = (state.spectator_target_team == 1u) ? 1.0f : (state.spectator_target_team == 2u ? 0.55f : kAmbR);
        const f32 tg = (state.spectator_target_team == 1u) ? 0.42f : (state.spectator_target_team == 2u ? 0.78f : kAmbG);
        const f32 tb = (state.spectator_target_team == 1u) ? 0.36f : (state.spectator_target_team == 2u ? 1.0f : kAmbB);
        draw_text(pad, bot_y + 7.0f * ui_s, 0.88f * ui_s, target_line, tr, tg, tb, 0.98f);
        draw_text(pad, bot_y + 25.0f * ui_s, 0.64f * ui_s,
                  "[LMB/RMB] NEXT/PREV PLAYER   |   [SPACE] CAMERA MODE   |   [M] JOIN TEAM",
                  0.76f, 0.80f, 0.84f, 0.90f);
    } else if (state.is_dead) {
        const std::string_view dead_msg = state.is_cstrike
            ? "DEAD - WAITING FOR NEXT ROUND"
            : "DEAD - TAP JUMP TO RESPAWN";
        const f32 text_s = 1.05f * ui_s;
        const f32 text_w = static_cast<f32>(dead_msg.size()) * 11.5f * text_s +
                           (static_cast<f32>(kCellSize) - 11.5f) * text_s;
        const f32 dw = std::min(std::max(360.0f * ui_s, text_w + 44.0f * ui_s), screen_w_ * 0.90f);
        const f32 dh = 54.0f * ui_s;
        const f32 dx = (screen_w_ - dw) * 0.5f;
        const f32 dy = screen_h_ * 0.44f;
        draw_rect(dx, dy, dw, dh, 0.16f, 0.02f, 0.02f, 0.80f);
        draw_rect(dx, dy, dw, 2.0f * ui_s, kRedR, kRedG, kRedB, 0.95f);
        draw_text((screen_w_ - text_w) * 0.5f, dy + 16.0f * ui_s, text_s,
                  dead_msg, 1.0f, 0.85f, 0.85f, 0.98f);
    } else if (state.action_progress > 0.005f) {
        draw_action_progress_bar(state, ui_s);
    } else if (state.show_use_prompt) {
        const f32 pw = 132.0f * ui_s;
        const f32 ph = 30.0f * ui_s;
        const f32 px = (screen_w_ - pw) * 0.5f;
        const f32 py = screen_h_ * 0.64f;
        draw_rect(px, py, pw, ph, 0.04f, 0.08f, 0.05f, 0.72f);
        draw_text(px + 18.0f * ui_s, py + 7.0f * ui_s, 1.00f * ui_s, "[E] USE", kAmbR, kAmbG, kAmbB, 0.98f);
    } else if (state.on_ladder) {
        draw_text(screen_w_ * 0.5f - 46.0f * ui_s, screen_h_ * 0.64f, 0.95f * ui_s, "LADDER", kAmbR, kAmbG, kAmbB, 0.85f);
    } else if (state.water_level >= 2) {
        draw_text(screen_w_ * 0.5f - 54.0f * ui_s, screen_h_ * 0.64f, 0.95f * ui_s, "SWIMMING", 0.35f, 0.82f, 1.0f, 0.88f);
    }

    if (state.hitmarker_alpha > 0.02f) {
        const f32 cx = screen_w_ * 0.5f;
        const f32 cy = screen_h_ * 0.5f;
        const f32 a = std::clamp(state.hitmarker_alpha, 0.0f, 1.0f);
        const f32 hr = 1.0f;
        const f32 hg = state.hitmarker_kill ? 0.22f : 0.96f;
        const f32 hb = state.hitmarker_kill ? 0.22f : 0.96f;
        const f32 thick = 2.0f * ui_s;
        const f32 gap = 6.0f * ui_s;
        const f32 seg = 7.0f * ui_s;
        for (int k = 0; k < 4; ++k) {
            const f32 sx = (k & 1) ? 1.0f : -1.0f;
            const f32 sy = (k & 2) ? 1.0f : -1.0f;
            for (int step = 0; step < 3; ++step) {
                const f32 off = gap + static_cast<f32>(step) * (seg * 0.35f);
                draw_rect(cx + sx * off - thick * 0.5f, cy + sy * off - thick * 0.5f, thick, thick, hr, hg, hb, a);
            }
        }
    }

    if (state.is_multiplayer) {
        const int mins = std::max(0, state.mp_time_remaining_s) / 60;
        const int secs = std::max(0, state.mp_time_remaining_s) % 60;
        const std::string time_str = std::to_string(mins) + ":" + (secs < 10 ? "0" : "") + std::to_string(secs);
        std::string hdr = state.mp_mode_label.empty() ? "DM" : state.mp_mode_label;
        hdr += "  " + time_str;
        if (state.mp_mode_label == "TDM") {
            hdr += "  RED " + std::to_string(state.mp_red_score) + " - " + std::to_string(state.mp_blue_score) + " BLU";
        } else if (state.mp_frag_limit > 0 && state.mp_mode_label != "CO-OP") {
            hdr += "  LIM:" + std::to_string(state.mp_frag_limit);
        }
        const f32 top_w = std::min(380.0f * ui_s, screen_w_ * 0.6f);
        const f32 top_x = (screen_w_ - top_w) * 0.5f;
        draw_rect(top_x, pad, top_w, 24.0f * ui_s, 0.04f, 0.05f, 0.06f, 0.68f);
        draw_text(top_x + 12.0f * ui_s, pad + 5.0f * ui_s, 0.84f * ui_s, hdr, 0.96f, 0.94f, 0.88f, 0.98f);

        if (state.mp_intermission) {
            const f32 iw = 440.0f * ui_s;
            const f32 ih = 52.0f * ui_s;
            const f32 ix = (screen_w_ - iw) * 0.5f;
            const f32 iy = screen_h_ * 0.18f;
            draw_vgui_window(ix, iy, iw, ih, ui_s,
                             state.mp_winner_name.empty() ? "MATCH COMPLETE" : ("WINNER: " + state.mp_winner_name));
        }
    }

    // Authentic GoldSrc cl_showfps 1 top-left FPS readout
    if (state.show_fps_counter) {
        f32 fps_val = state.current_fps;
        if (fps_val <= 0.0f && state.net_graph_sample_count > 0u) {
            const u32 n = std::min<u32>(state.net_graph_sample_count, 64u);
            const u32 avg_n = std::min<u32>(n, 16u);
            f32 sum_ms = 0.0f;
            for (u32 i = n - avg_n; i < n; ++i) {
                sum_ms += std::max(0.01f, state.net_graph_frametimes_ms[i]);
            }
            const f32 avg_ms = sum_ms / static_cast<f32>(avg_n);
            if (avg_ms > 0.001f) {
                fps_val = 1000.0f / avg_ms;
            }
        }
        if (fps_val <= 0.0f) {
            fps_val = smoothed_fps_;
        }
        const int fps_int = std::max(0, static_cast<int>(std::lround(fps_val)));
        char fps_buf[32];
        std::snprintf(fps_buf, sizeof(fps_buf), "%d fps", fps_int);

        f32 fr = 1.00f, fg = 0.28f, fb = 0.22f; // red < 30
        if (fps_int >= 60) {
            fr = 0.32f; fg = 1.00f; fb = 0.42f; // green >= 60
        } else if (fps_int >= 30) {
            fr = 1.00f; fg = 0.88f; fb = 0.22f; // yellow 30..59
        }

        // Position cleanly at top-left without colliding with the CS radar or cl_showpos/debug telemetry
        const bool cs_radar_visible = state.is_cstrike && !hide_alive_hud;
        const f32 fx = cs_radar_visible ? (154.0f * ui_s) : (12.0f * ui_s);
        const f32 fy = cs_radar_visible ? (16.0f * ui_s) : (10.0f * ui_s);
        const f32 fs = 0.92f * ui_s;
        draw_text(fx + 1.5f * ui_s, fy + 1.5f * ui_s, fs, fps_buf, 0.0f, 0.0f, 0.0f, 0.85f);
        draw_text(fx, fy, fs, fps_buf, fr, fg, fb, 0.98f);
    }

    // GoldSrc net_graph 1..3 HUD (backwards-compatible with state.show_net_graph)
    {
        int ng_mode = std::clamp(state.net_graph_mode, 0, 3);
        if (ng_mode == 0 && state.show_net_graph) {
            ng_mode = 3;
        }
        if (ng_mode > 0) {
            std::array<f32, 64> samples{};
            u32 sample_count = 0u;
            if (state.net_graph_sample_count > 0u) {
                sample_count = std::min<u32>(state.net_graph_sample_count, 64u);
                for (u32 i = 0u; i < sample_count; ++i) {
                    samples[i] = state.net_graph_frametimes_ms[i];
                }
            } else if (internal_ft_count_ > 0u) {
                sample_count = internal_ft_count_;
                const u32 oldest = (internal_ft_count_ < 64u) ? 0u : internal_ft_cursor_;
                for (u32 i = 0u; i < sample_count; ++i) {
                    samples[i] = internal_frametimes_ms_[(oldest + i) % 64u];
                }
            }

            std::string l1 = state.net_graph_line1;
            const std::string& l2 = state.net_graph_line2;
            const std::string& l3 = state.net_graph_line3;
            if (l1.empty() && (sample_count > 0u || smoothed_fps_ > 0.1f)) {
                const f32 last_ms = (sample_count > 0u) ? samples[sample_count - 1u]
                                                        : (smoothed_fps_ > 0.1f ? 1000.0f / smoothed_fps_ : 0.0f);
                const int fps_i = std::max(0, static_cast<int>(std::lround(
                    state.current_fps > 0.0f ? state.current_fps : (last_ms > 0.01f ? 1000.0f / last_ms : smoothed_fps_)
                )));
                char fb[96];
                std::snprintf(fb, sizeof(fb), "FPS:%d  FRAME:%.2fms", fps_i, last_ms);
                l1 = fb;
            }

            if (!l1.empty() || sample_count > 0u) {
                const f32 ng_bottom = hud_y - (state.show_money ? 74.0f : 44.0f) * ui_s;
                const f32 text_s = 0.68f * ui_s;
                const f32 line_step = 15.0f * ui_s;
                const int num_lines = (!l1.empty() ? 1 : 0) + (!l2.empty() ? 1 : 0) + (!l3.empty() ? 1 : 0);

                auto draw_bars = [&](f32 gx, f32 gy, f32 gw, f32 gh, f32 max_ms) {
                    constexpr u32 kMaxBars = 64u;
                    const f32 slot_w = gw / static_cast<f32>(kMaxBars);
                    const f32 bar_w = std::max(1.0f, slot_w - 0.8f * ui_s);
                    const u32 offset = kMaxBars - sample_count;
                    for (u32 i = 0u; i < sample_count; ++i) {
                        const f32 ms = std::max(0.0f, samples[i]);
                        const f32 norm = std::clamp(ms / max_ms, 0.0f, 1.0f);
                        const f32 bh = std::max(2.0f * ui_s, norm * (gh - 2.0f * ui_s));
                        f32 br = 1.00f, bg = 0.26f, bb = 0.22f; // red >= 16.7ms
                        if (ms < 8.3f) {
                            br = 0.30f; bg = 0.98f; bb = 0.45f; // green < 8.3ms
                        } else if (ms < 16.7f) {
                            br = 1.00f; bg = 0.88f; bb = 0.22f; // yellow < 16.7ms
                        }
                        const f32 bx = gx + static_cast<f32>(offset + i) * slot_w;
                        const f32 by = gy + gh - bh;
                        draw_rect(bx, by, bar_w, bh, br, bg, bb, 0.95f);
                    }
                };

                if (ng_mode == 3) {
                    // Mode 3: Classic GoldSrc compact text-only bottom-right readout
                    const f32 nw = std::min(344.0f * ui_s, screen_w_ - pad * 2.0f);
                    const f32 nh = (10.0f * ui_s) + static_cast<f32>(std::max(1, num_lines)) * line_step;
                    const f32 nx = screen_w_ - pad - nw;
                    const f32 ny = ng_bottom - nh;
                    draw_rect(nx, ny, nw, nh, 0.02f, 0.04f, 0.04f, 0.74f);
                    f32 ty = ny + 5.0f * ui_s;
                    if (!l1.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l1, 0.45f, 1.0f, 0.65f, 0.96f);
                        ty += line_step;
                    }
                    if (!l2.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l2, 0.78f, 0.90f, 0.98f, 0.94f);
                        ty += line_step;
                    }
                    if (!l3.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l3, 0.94f, 0.86f, 0.62f, 0.92f);
                    }
                } else if (ng_mode == 1) {
                    // Mode 1: Text readout + compact live 64-frame bar graph
                    const f32 nw = std::min(344.0f * ui_s, screen_w_ - pad * 2.0f);
                    const f32 graph_h = 34.0f * ui_s;
                    const f32 text_h = static_cast<f32>(std::max(1, num_lines)) * line_step;
                    const f32 nh = graph_h + text_h + 16.0f * ui_s;
                    const f32 nx = screen_w_ - pad - nw;
                    const f32 ny = ng_bottom - nh;
                    draw_rect(nx, ny, nw, nh, 0.02f, 0.04f, 0.04f, 0.76f);
                    draw_rect(nx, ny, nw, 1.5f * ui_s, 0.30f, 0.88f, 0.52f, 0.65f);

                    const f32 gx = nx + 8.0f * ui_s;
                    const f32 gy = ny + 6.0f * ui_s;
                    const f32 gw = nw - 16.0f * ui_s;
                    draw_rect(gx, gy, gw, graph_h, 0.01f, 0.02f, 0.02f, 0.82f);
                    draw_bars(gx, gy, gw, graph_h, 33.33f);

                    f32 ty = gy + graph_h + 5.0f * ui_s;
                    if (!l1.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l1, 0.45f, 1.0f, 0.65f, 0.96f);
                        ty += line_step;
                    }
                    if (!l2.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l2, 0.78f, 0.90f, 0.98f, 0.94f);
                        ty += line_step;
                    }
                    if (!l3.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l3, 0.94f, 0.86f, 0.62f, 0.92f);
                    }
                } else {
                    // Mode 2: Larger detailed live frame-time graph with 60/120 FPS reference lines + 3-line telemetry
                    const f32 nw = std::min(384.0f * ui_s, screen_w_ - pad * 2.0f);
                    const f32 graph_h = 62.0f * ui_s;
                    const f32 text_h = static_cast<f32>(std::max(2, num_lines)) * line_step;
                    const f32 nh = graph_h + text_h + 18.0f * ui_s;
                    const f32 nx = screen_w_ - pad - nw;
                    const f32 ny = ng_bottom - nh;
                    draw_rect(nx, ny, nw, nh, 0.02f, 0.04f, 0.05f, 0.82f);
                    draw_rect(nx, ny, nw, 1.5f * ui_s, 0.42f, 0.82f, 1.00f, 0.75f);

                    const f32 gx = nx + 8.0f * ui_s;
                    const f32 gy = ny + 6.0f * ui_s;
                    const f32 gw = nw - 16.0f * ui_s;
                    draw_rect(gx, gy, gw, graph_h, 0.01f, 0.02f, 0.03f, 0.86f);

                    // 60 FPS (16.67ms) and 120 FPS (8.33ms) reference lines
                    constexpr f32 kMaxMs = 33.33f;
                    const f32 y60 = gy + graph_h - (16.67f / kMaxMs) * graph_h;
                    const f32 y120 = gy + graph_h - (8.33f / kMaxMs) * graph_h;
                    draw_rect(gx, y60, gw, 1.0f, 1.00f, 0.84f, 0.22f, 0.50f);
                    draw_rect(gx, y120, gw, 1.0f, 0.30f, 0.96f, 0.65f, 0.50f);
                    draw_text(gx + 2.0f * ui_s, y60 - 9.0f * ui_s, 0.52f * ui_s, "60", 1.00f, 0.86f, 0.32f, 0.78f);
                    draw_text(gx + 2.0f * ui_s, y120 - 9.0f * ui_s, 0.52f * ui_s, "120", 0.38f, 0.98f, 0.72f, 0.78f);

                    draw_bars(gx, gy, gw, graph_h, kMaxMs);

                    f32 ty = gy + graph_h + 6.0f * ui_s;
                    if (!l1.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l1, 0.45f, 1.0f, 0.65f, 0.96f);
                        ty += line_step;
                    }
                    if (!l2.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l2, 0.78f, 0.90f, 0.98f, 0.94f);
                        ty += line_step;
                    }
                    if (!l3.empty()) {
                        draw_text(nx + 8.0f * ui_s, ty, text_s, l3, 0.94f, 0.86f, 0.62f, 0.94f);
                    }
                }
            }
        }
    }

    // Bottom-right VGUI2 Voice Chat Speaker Indicators
    if (state.voice_transmitting || !state.voice_speakers.empty()) {
        draw_voice_indicators(state, ui_s, hud_y);
    }

    // CS Round Winner / Status Banner (positioned cleanly below the top weapon slot bar)
    if (state.is_cstrike && !state.cs_round_banner.empty()) {
        const f32 banner_s = 0.80f * ui_s;
        const f32 text_w = static_cast<f32>(state.cs_round_banner.size()) * 11.5f * banner_s +
                           (static_cast<f32>(kCellSize) - 11.5f) * banner_s;
        const f32 rx = std::max(pad, (screen_w_ - text_w) * 0.5f);
        const f32 base_ry = (state.is_multiplayer ? 76.0f : 44.0f) * ui_s;
        const f32 ry = (weapon_hud_bottom_y > 0.0f) ? std::max(base_ry, weapon_hud_bottom_y + 10.0f * ui_s) : base_ry;
        draw_text(rx, ry, banner_s, state.cs_round_banner,
                  state.cs_bomb_planted ? kRedR : kAmbR,
                  state.cs_bomb_planted ? kRedG : kAmbG,
                  state.cs_bomb_planted ? kRedB : kAmbB, 0.94f);
    }

    // Live In-Game Chat Input Bar (Y = All Chat, U = Team Chat)
    if (state.chat_input_open) {
        const f32 ci_w = std::min(520.0f * ui_s, screen_w_ * 0.52f);
        const f32 ci_h = 26.0f * ui_s;
        const f32 ci_y = hud_y - ci_h - 16.0f * ui_s;
        draw_rect(pad, ci_y, ci_w, ci_h, 0.04f, 0.05f, 0.06f, 0.84f);
        const std::string prompt = (state.chat_input_team ? "SAY_TEAM: " : "SAY: ") + state.chat_input_text + "_";
        draw_text(pad + 8.0f * ui_s, ci_y + 5.0f * ui_s, 0.82f * ui_s, prompt, kAmbR, kAmbG, kAmbB, 0.98f);
    }

    if (!state.chat_lines.empty()) {
        const f32 line_h = 18.0f * ui_s;
        const std::size_t n = std::min<std::size_t>(state.chat_lines.size(), 5u);
        const f32 ch_h = static_cast<f32>(n) * line_h + 8.0f * ui_s;
        const f32 ch_y = hud_y - ch_h - (state.chat_input_open ? 46.0f : 14.0f) * ui_s;
        const std::size_t start = state.chat_lines.size() - n;
        for (std::size_t i = 0; i < n; ++i) {
            draw_text(pad + 4.0f * ui_s, ch_y + static_cast<f32>(i) * line_h,
                      0.80f * ui_s, state.chat_lines[start + i], 0.96f, 0.92f, 0.72f, 0.95f);
        }
    }

    // Top-right Kill Log (authentic GoldSrc hud.txt d_* weapon sprites + headshot icon,
    // right-aligned inside viewport, team-colored names, smooth fade, zero overlap with spectator bar, #34)
    {
        const f32 spec_bar_bottom = (state.is_multiplayer ? (pad + 26.0f * ui_s) : 0.0f) + 46.0f * ui_s;
        const f32 kf_top_y = state.mp_spectating ? (spec_bar_bottom + 8.0f * ui_s) : (16.0f * ui_s);
        const f32 right_edge = screen_w_ - pad;
        const f32 text_s = 0.76f * ui_s;
        const f32 char_adv = 11.5f * text_s;
        const f32 cell_extra = (static_cast<f32>(kCellSize) - 11.5f) * text_s;
        const f32 line_h = 22.0f * ui_s;
        const f32 row_gap = 4.0f * ui_s;
        const f32 pad_x = 8.0f * ui_s;
        const f32 elem_gap = 7.0f * ui_s;

        auto measure_text_w = [&](std::string_view sv) noexcept -> f32 {
            if (sv.empty()) return 0.0f;
            return static_cast<f32>(sv.size()) * char_adv + cell_extra;
        };
        auto team_rgb = [&](u8 team, bool is_killer) noexcept -> std::array<f32, 3> {
            if (team == 1u) return {1.00f, 0.36f, 0.32f}; // Terrorist red (#FF5C52)
            if (team == 2u) return {0.60f, 0.80f, 1.00f}; // Counter-Terrorist blue (#99CCFF)
            if (is_killer)  return {kAmbR, kAmbG, kAmbB}; // HL1 Deathmatch amber
            return {0.92f, 0.89f, 0.80f};
        };
        auto draw_shadowed = [&](f32 x, f32 y, std::string_view txt, f32 r, f32 g, f32 b, f32 a) {
            draw_text(x + 1.2f * ui_s, y + 1.2f * ui_s, text_s, txt, 0.0f, 0.0f, 0.0f, 0.72f * a);
            draw_text(x, y, text_s, txt, r, g, b, a);
        };
        auto trim_name = [](std::string_view raw, std::size_t max_chars) -> std::string {
            if (raw.size() <= max_chars) return std::string(raw);
            if (max_chars <= 2u) return std::string(raw.substr(0, max_chars));
            return std::string(raw.substr(0, max_chars - 2u)) + "..";
        };

        if (!state.kill_feed_entries.empty()) {
            const std::size_t n = std::min<std::size_t>(state.kill_feed_entries.size(), 5u);
            const std::size_t start = state.kill_feed_entries.size() - n;
            const auto* hs_spr = find_hud_sprite("d_headshot");

            for (std::size_t i = 0; i < n; ++i) {
                const auto& entry = state.kill_feed_entries[start + i];
                const f32 alpha = std::clamp(entry.alpha, 0.0f, 1.0f);
                if (alpha <= 0.01f) continue;

                const std::string killer_txt = trim_name(entry.killer, 16u);
                const std::string victim_txt = trim_name(entry.victim, 16u);
                const bool show_killer = !killer_txt.empty() && (killer_txt != victim_txt);

                const formats::HudSpriteAtlasEntry* w_spr = nullptr;
                if (!entry.weapon_sprite.empty()) {
                    w_spr = find_hud_sprite(entry.weapon_sprite);
                }
                if (!w_spr && !entry.weapon_alt_sprite.empty()) {
                    w_spr = find_hud_sprite(entry.weapon_alt_sprite);
                }
                const bool has_w_spr = (w_spr != nullptr && w_spr->width > 0 && w_spr->height > 0);
                const bool has_hs_spr = entry.headshot && (hs_spr != nullptr && hs_spr->width > 0 && hs_spr->height > 0);

                f32 w_icon_w = 0.0f;
                f32 w_icon_h = 0.0f;
                std::string fallback_tag;
                if (has_w_spr) {
                    const f32 s = std::clamp((line_h * 0.84f) / static_cast<f32>(w_spr->height), 0.65f * ui_s, 1.35f * ui_s);
                    w_icon_w = static_cast<f32>(w_spr->width) * s;
                    w_icon_h = static_cast<f32>(w_spr->height) * s;
                } else {
                    fallback_tag = "[" + (entry.weapon_fallback.empty() ? std::string("KILL") : entry.weapon_fallback) + "]";
                    w_icon_w = measure_text_w(fallback_tag);
                    w_icon_h = 14.0f * ui_s;
                }

                f32 hs_w = 0.0f;
                f32 hs_h = 0.0f;
                if (entry.headshot) {
                    if (has_hs_spr) {
                        const f32 s = std::clamp((line_h * 0.82f) / static_cast<f32>(hs_spr->height), 0.65f * ui_s, 1.30f * ui_s);
                        hs_w = static_cast<f32>(hs_spr->width) * s;
                        hs_h = static_cast<f32>(hs_spr->height) * s;
                    } else {
                        hs_w = measure_text_w("HS");
                        hs_h = 14.0f * ui_s;
                    }
                }

                const f32 killer_w = show_killer ? measure_text_w(killer_txt) : 0.0f;
                const f32 victim_w = measure_text_w(victim_txt);

                f32 content_w = w_icon_w;
                if (show_killer) content_w += killer_w + elem_gap;
                if (entry.headshot) content_w += 4.0f * ui_s + hs_w;
                if (!victim_txt.empty()) content_w += elem_gap + victim_w;

                const f32 pill_w = std::min(content_w + pad_x * 2.0f, screen_w_ * 0.56f);
                const f32 pill_x = std::max(pad, right_edge - pill_w);
                const f32 y = kf_top_y + static_cast<f32>(i) * (line_h + row_gap);
                const f32 text_y = y + (line_h - 14.0f * ui_s) * 0.5f;

                draw_rect(pill_x, y, pill_w, line_h, 0.03f, 0.035f, 0.045f, 0.44f * alpha);

                f32 cx = pill_x + pad_x;
                if (show_killer) {
                    const auto kc = team_rgb(entry.killer_team, true);
                    draw_shadowed(cx, text_y, killer_txt, kc[0], kc[1], kc[2], 0.98f * alpha);
                    cx += killer_w + elem_gap;
                }

                if (has_w_spr) {
                    const f32 iy = y + (line_h - w_icon_h) * 0.5f;
                    draw_textured_rect(
                        HudTexSlot::HudSprites,
                        cx, iy, w_icon_w, w_icon_h,
                        w_spr->u0, w_spr->v0, w_spr->u1, w_spr->v1,
                        1.00f, 0.68f, 0.14f, 0.96f * alpha,
                        w_spr->additive
                    );
                } else {
                    draw_shadowed(cx, text_y, fallback_tag, 0.96f, 0.72f, 0.24f, 0.94f * alpha);
                }
                cx += w_icon_w;

                if (entry.headshot) {
                    cx += 4.0f * ui_s;
                    if (has_hs_spr) {
                        const f32 hy = y + (line_h - hs_h) * 0.5f;
                        draw_textured_rect(
                            HudTexSlot::HudSprites,
                            cx, hy, hs_w, hs_h,
                            hs_spr->u0, hs_spr->v0, hs_spr->u1, hs_spr->v1,
                            1.00f, 0.34f, 0.20f, 0.98f * alpha,
                            hs_spr->additive
                        );
                    } else {
                        draw_shadowed(cx, text_y, "HS", 1.00f, 0.32f, 0.22f, 0.98f * alpha);
                    }
                    cx += hs_w;
                }

                if (!victim_txt.empty()) {
                    cx += elem_gap;
                    const auto vc = team_rgb(entry.victim_team, false);
                    draw_shadowed(cx, text_y, victim_txt, vc[0], vc[1], vc[2], 0.98f * alpha);
                }
            }
        } else if (!state.kill_feed.empty()) {
            // Backwards-compatible fallback when only legacy string kill_feed is populated
            const std::size_t n = std::min<std::size_t>(state.kill_feed.size(), 5u);
            const std::size_t start = state.kill_feed.size() - n;
            for (std::size_t i = 0; i < n; ++i) {
                const std::string& line = state.kill_feed[start + i];
                const f32 tw = measure_text_w(line);
                const f32 pill_w = std::min(tw + pad_x * 2.0f, screen_w_ * 0.56f);
                const f32 pill_x = std::max(pad, right_edge - pill_w);
                const f32 y = kf_top_y + static_cast<f32>(i) * (line_h + row_gap);
                const f32 text_y = y + (line_h - 14.0f * ui_s) * 0.5f;
                draw_rect(pill_x, y, pill_w, line_h, 0.03f, 0.035f, 0.045f, 0.44f);
                draw_shadowed(pill_x + pad_x, text_y, line, kAmbR, kAmbG, kAmbB, 0.96f);
            }
        }
    }

    if (!state.debug_lines.empty()) {
        const f32 line_h = 18.0f * ui_s;
        const f32 dw = std::min(680.0f * ui_s, screen_w_ - pad * 2.0f);
        const f32 dh = static_cast<f32>(state.debug_lines.size()) * line_h + 16.0f * ui_s;
        const f32 dx = pad;
        const f32 dy = state.is_cstrike ? 156.0f * ui_s : (pad + (state.show_fps_counter ? 24.0f : 8.0f) * ui_s);
        draw_rect(dx, dy, dw, dh, 0.03f, 0.05f, 0.08f, 0.80f);
        for (std::size_t i = 0; i < state.debug_lines.size(); ++i) {
            const bool hdr = (i == 0);
            draw_text(dx + 10.0f * ui_s, dy + 8.0f * ui_s + static_cast<f32>(i) * line_h,
                      (hdr ? 0.86f : 0.78f) * ui_s, state.debug_lines[i],
                      hdr ? 0.35f : 0.88f, hdr ? 1.00f : 0.92f, hdr ? 0.68f : 0.96f, 0.96f);
        }
    }

    // Unlock reserved critical vertices for modal VGUI2 overlays & full-screen flashbang whiteout
    const std::size_t prev_limit = current_vert_limit_;
    current_vert_limit_ = kMaxHudVerts;

    // Authentic VGUI2 Overlays (mutually exclusive; priority: Buy / Team / Class / Radio > Scoreboard)
    if (state.buy_menu_open && !state.buy_menu_items.empty()) {
        draw_cs_buy_menu_vgui(state, ui_s);
    } else if (state.team_menu_open) {
        draw_cs_team_menu_vgui(state, ui_s);
    } else if (state.class_menu_open) {
        draw_cs_class_menu_vgui(*this, state.player_team, state.class_menu_selected);
    } else if (state.radio_menu_page >= 1 && state.radio_menu_page <= 3) {
        draw_cs_radio_menu_vgui(*this, state.radio_menu_page, state.radio_menu_selected);
    } else if (state.show_scoreboard && !state.scoreboard.empty()) {
        draw_scoreboard_vgui(state, ui_s);
    }

    // Flashbang / damage screen flash renders AFTER scope, crosshair, radar, weapon bar, killfeed,
    // HUD status panels, and in-game overlays (right before ESC menu / console).
    if (state.flash_a > 0.01f) {
        draw_rect(0.0f, 0.0f, screen_w_, screen_h_, state.flash_r, state.flash_g, state.flash_b, state.flash_a);
    }

    current_vert_limit_ = prev_limit;
}


} // namespace gsr::ui
