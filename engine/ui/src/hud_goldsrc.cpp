#include "gsr/ui/hud_renderer.hpp"
#include "gsr/ui/hud_hl1_weapons.hpp"
#include "gsr/ui/ui_widgets.hpp"
#include "gsr/ui/vgui_options_menus.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace gsr::ui {

namespace {

[[nodiscard]] inline f32 snap_px(f32 v) noexcept {
    return std::floor(v + 0.5f);
}

[[nodiscard]] std::string to_lower_str(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

[[nodiscard]] const formats::HudSpriteAtlasEntry* find_weapon_aux_sprite(
    const HudRenderer& hud,
    std::string_view weapon_sprite_name,
    std::string_view suffix // e.g. "_ammo", "_ammo2"
) noexcept {
    if (weapon_sprite_name.empty()) return nullptr;
    const std::string base = to_lower_str(weapon_sprite_name);
    if (const auto* s = hud.find_hud_sprite(base + std::string(suffix))) return s;
    if (base.rfind("weapon_", 0) != 0) {
        if (const auto* s = hud.find_hud_sprite("weapon_" + base + std::string(suffix))) return s;
    }
    return nullptr;
}

} // namespace

void HudRenderer::draw_goldsrc_hud(const HudStatusState& state) {
    const auto& sc = scheme_;
    const f32 kAmbR = sc.hud_primary.r;
    const f32 kAmbG = sc.hud_primary.g;
    const f32 kAmbB = sc.hud_primary.b;
    const f32 kRedR = sc.hud_critical.r;
    const f32 kRedG = sc.hud_critical.g;
    const f32 kRedB = sc.hud_critical.b;

    // Canonical 640x480 GoldSrc HUD scale (`hs`) for 1:1 original player HUD sprites,
    // and `ui_s` for non-HUD modal windows (Scoreboard, Buy Menu, Team Menu).
    const f32 hs = compute_goldsrc_hud_scale(screen_w_, screen_h_, state.hud_scale_override);
    const f32 ui_s = std::clamp(std::min(screen_w_ / 1280.0f, screen_h_ / 720.0f), 0.55f, 2.0f);
    const bool hide_alive_hud = state.is_dead || state.mp_spectating;
    const bool hide_pre_suit_hud = (!state.is_cstrike && !state.has_suit);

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
                    total_w += snap_px(static_cast<f32>(d->width) * scale);
                }
            }
            return total_w;
        }
        return measure_text(digits, 1.45f * scale);
    };

    auto draw_hud_digit_char = [&](char c, f32 x, f32 y, f32 scale, f32 r, f32 g, f32 b, f32 a) -> f32 {
        if (c >= '0' && c <= '9') {
            char sname[16];
            std::snprintf(sname, sizeof(sname), "number_%c", c);
            if (const auto* d = find_hud_sprite(sname); d && d->width > 0 && d->height > 0) {
                const f32 dw = snap_px(static_cast<f32>(d->width) * scale);
                const f32 dh = snap_px(static_cast<f32>(d->height) * scale);
                draw_textured_rect(HudTexSlot::HudSprites, snap_px(x), snap_px(y), dw, dh,
                                   d->u0, d->v0, d->u1, d->v1, r, g, b, a, d->additive);
                return dw;
            }
        }
        const std::string sv(1u, c);
        const f32 ts = 1.35f * scale;
        draw_text(x, y + 2.0f * scale, ts, sv, r, g, b, a);
        return measure_text(sv, ts);
    };

    // 1. Authentic Circular Sniper / Crossbow Scope & Reticle
    if (state.is_scoped && !hide_alive_hud) {
        const f32 cx = screen_w_ * 0.5f;
        const f32 cy = screen_h_ * 0.5f;
        // CS 1.6 `scope_arc_*` quadrants span the full screen height, so the lens radius is half of it.
        const f32 scope_r = std::min(screen_w_, screen_h_) * 0.5f;

        // Circular lens mask, resolution independent (2px bands keep the rim smooth at any height)
        if (cy > scope_r) {
            draw_rect(0.0f, 0.0f, screen_w_, cy - scope_r, 0.0f, 0.0f, 0.0f, 1.0f);
            draw_rect(0.0f, cy + scope_r, screen_w_, screen_h_ - (cy + scope_r), 0.0f, 0.0f, 0.0f, 1.0f);
        }
        const int bands = std::clamp(static_cast<int>(std::ceil(scope_r)), 64, 1080);
        const f32 band_h = (scope_r * 2.0f) / static_cast<f32>(bands);
        for (int b = 0; b < bands; ++b) {
            const f32 by = (cy - scope_r) + static_cast<f32>(b) * band_h;
            const f32 norm_y = std::clamp((by + band_h * 0.5f - cy) / scope_r, -1.0f, 1.0f);
            const f32 half_chord = scope_r * std::sqrt(std::max(0.0f, 1.0f - norm_y * norm_y));
            const f32 left_w = std::max(0.0f, cx - half_chord);
            const f32 right_x = cx + half_chord;
            if (left_w > 0.0f) {
                draw_rect(0.0f, by, left_w, band_h, 0.0f, 0.0f, 0.0f, 1.0f);
            }
            if (right_x < screen_w_) {
                draw_rect(right_x, by, screen_w_ - right_x, band_h, 0.0f, 0.0f, 0.0f, 1.0f);
            }
        }
        // Original reticle (#110): the `zoom` entry of `sprites/weapon_*.txt` is one complete mil-dot crosshair
        // (`sniper_scope.spr`, or `ch_sniper.spr` at 320), so draw it once at HUD scale. Its lines do not cross in the
        // middle of the picture, so put the place where they cross on the middle of the screen, where bullets go (#145).
        const f32 line_w = std::max(1.0f, snap_px(hs));
        const f32 line_x = snap_px(cx - line_w * 0.5f);
        const f32 line_y = snap_px(cy - line_w * 0.5f);
        f32 left = line_x, right = line_x, top = line_y, bottom = line_y; // of the reticle
        const auto* reticle = find_weapon_aux_sprite(*this, state.weapon_sprite_name, "_zoom");
        if (reticle == nullptr) reticle = find_hud_sprite("sniper_scope");
        if (reticle != nullptr && reticle->width > 0 && reticle->height > 0) {
            const f32 rw = snap_px(static_cast<f32>(reticle->width) * hs);
            const f32 rh = snap_px(static_cast<f32>(reticle->height) * hs);
            const bool add = reticle->additive;
            left = snap_px(line_x + line_w * 0.5f - reticle->center_x * hs);
            top = snap_px(line_y + line_w * 0.5f - reticle->center_y * hs);
            right = left + rw;
            bottom = top + rh;
            draw_textured_rect(HudTexSlot::HudSprites, left, top, rw, rh,
                               reticle->u0, reticle->v0, reticle->u1, reticle->v1,
                               add ? kAmbR : 1.0f, add ? kAmbG : 1.0f, add ? kAmbB : 1.0f, 1.0f, add);
        }
        // Black crosswires from the reticle to the edges of the screen
        draw_rect(0.0f, line_y, left, line_w, 0.0f, 0.0f, 0.0f, 1.0f);
        draw_rect(right, line_y, screen_w_ - right, line_w, 0.0f, 0.0f, 0.0f, 1.0f);
        draw_rect(line_x, 0.0f, line_w, top, 0.0f, 0.0f, 0.0f, 1.0f);
        draw_rect(line_x, bottom, line_w, screen_h_ - bottom, 0.0f, 0.0f, 0.0f, 1.0f);
    } else if (state.show_crosshair && !hide_alive_hud) {
        if (!state.is_cstrike) {
            draw_hl1_crosshair(*this, state, hs, kAmbR, kAmbG, kAmbB);
        } else {
            const f32 arm_scale = std::clamp(state.crosshair_arm_scale, 0.45f, 2.25f);
            const f32 ca = std::clamp(state.crosshair_a, 0.15f, 1.0f);
            const f32 cr = state.has_custom_crosshair_color ? state.crosshair_r : (state.crosshair_green ? 0.20f : kAmbR);
            const f32 cg = state.has_custom_crosshair_color ? state.crosshair_g : (state.crosshair_green ? 0.98f : kAmbG);
            const f32 cb = state.has_custom_crosshair_color ? state.crosshair_b : (state.crosshair_green ? 0.20f : kAmbB);
            const f32 cx = snap_px(screen_w_ * 0.5f);
            const f32 cy = snap_px(screen_h_ * 0.5f);
            const f32 gap = snap_px(std::clamp(state.crosshair_gap_px, 2.0f, 36.0f) * hs * 0.75f);
            const f32 len = snap_px(5.0f * arm_scale * hs);
            const f32 th  = std::max(1.0f, std::floor(hs));
            draw_rect(cx - gap - len, cy, len, th, cr, cg, cb, ca);
            draw_rect(cx + gap + th,  cy, len, th, cr, cg, cb, ca);
            draw_rect(cx, cy - gap - len, th, len, cr, cg, cb, ca);
            draw_rect(cx, cy + gap + th,  th, len, cr, cg, cb, ca);
        }
    }

    // 2. Counter-Strike 1.6 Top-Left Radar & Left-Edge Objective Icons
    if (!hide_alive_hud) {
        if (state.is_cstrike) {
            draw_cs_radar(state, hs);
        }
        draw_cs_objective_icons(state, hs);
    }

    // 3. Top-Right GoldSrc Flashlight Battery & Beam (`CHudFlashlight::Draw` from 640hud7.spr)
    if (!hide_alive_hud && !hide_pre_suit_hud && state.show_flashlight) {
        const auto* fl_empty = find_hud_sprite("flash_empty");
        const auto* fl_full  = find_hud_sprite("flash_full");
        const auto* fl_beam  = find_hud_sprite("flash_beam");
        const f32 bat_frac = std::clamp(static_cast<f32>(state.flashlight_battery) / 100.0f, 0.0f, 1.0f);
        const bool low_bat = (state.flashlight_battery <= 20);
        const f32 fr = low_bat ? kRedR : kAmbR;
        const f32 fg = low_bat ? kRedG : kAmbG;
        const f32 fb = low_bat ? kRedB : kAmbB;
        const f32 fa = state.flashlight_on ? 0.96f : 0.45f;

        const f32 fw = (fl_empty && fl_empty->width > 0) ? snap_px(static_cast<f32>(fl_empty->width) * hs) : snap_px(32.0f * hs);
        const f32 fh = (fl_empty && fl_empty->height > 0) ? snap_px(static_cast<f32>(fl_empty->height) * hs) : snap_px(32.0f * hs);
        const f32 bw_beam = (fl_beam && fl_beam->width > 0) ? snap_px(static_cast<f32>(fl_beam->width) * hs) : snap_px(16.0f * hs);
        const f32 fx = snap_px(screen_w_ - 16.0f * hs - bw_beam - fw);
        const f32 fy = snap_px(16.0f * hs);

        if (fl_empty && fl_empty->width > 0) {
            draw_textured_rect(HudTexSlot::HudSprites, fx, fy, fw, fh,
                               fl_empty->u0, fl_empty->v0, fl_empty->u1, fl_empty->v1,
                               fr, fg, fb, fa, fl_empty->additive);
            if (fl_full && fl_full->width > 0 && bat_frac > 0.01f) {
                // HLSDK `CHudFlashlight::Draw` fills battery horizontally from right-to-left inside the casing
                const f32 empty_frac = 1.0f - bat_frac;
                const f32 u_left = fl_full->u0 + (fl_full->u1 - fl_full->u0) * empty_frac;
                const f32 dx = snap_px(fx + fw * empty_frac);
                const f32 dw = std::max(0.0f, (fx + fw) - dx);
                if (dw > 0.5f) {
                    draw_textured_rect(HudTexSlot::HudSprites, dx, fy, dw, fh,
                                       u_left, fl_full->v0, fl_full->u1, fl_full->v1,
                                       fr, fg, fb, fa, fl_full->additive);
                }
            }
            if (state.flashlight_on && fl_beam && fl_beam->width > 0) {
                const f32 bmh = snap_px(static_cast<f32>(fl_beam->height) * hs);
                draw_textured_rect(HudTexSlot::HudSprites, fx + fw, fy, bw_beam, bmh,
                                   fl_beam->u0, fl_beam->v0, fl_beam->u1, fl_beam->v1,
                                   fr, fg, fb, 0.96f, fl_beam->additive);
            }
        }
    }

    // 4. Canonical Bottom HUD (1:1 Original Half-Life 1 & Counter-Strike 1.6)
    const f32 margin_x = snap_px(16.0f * hs);
    const auto* zero_spr = find_hud_sprite("number_0");
    const f32 digit_h = (zero_spr && zero_spr->height > 0)
        ? snap_px(static_cast<f32>(zero_spr->height) * hs)
        : snap_px(24.0f * hs);
    const f32 hud_y = snap_px(screen_h_ - 16.0f * hs - digit_h);

    auto draw_amber_divider = [&](f32 dx, f32 dy, f32 alpha) {
        if (const auto* div = find_hud_sprite("divider"); div && div->width > 0 && div->height > 0) {
            draw_textured_rect(HudTexSlot::HudSprites, snap_px(dx), snap_px(dy),
                               snap_px(static_cast<f32>(div->width) * hs),
                               snap_px(static_cast<f32>(div->height) * hs),
                               div->u0, div->v0, div->u1, div->v1,
                               kAmbR, kAmbG, kAmbB, alpha, div->additive);
        } else {
            draw_rect(snap_px(dx), snap_px(dy), std::max(1.0f, snap_px(2.0f * hs)), digit_h,
                      kAmbR, kAmbG, kAmbB, alpha * 0.65f);
        }
    };

    if (!hide_alive_hud && !hide_pre_suit_hud) {
        const bool low_hp = (state.health <= 25);
        const f32 hp_r = low_hp ? kRedR : kAmbR;
        const f32 hp_g = low_hp ? kRedG : kAmbG;
        const f32 hp_b = low_hp ? kRedB : kAmbB;

        // 4a. Bottom-Left Health (`cross` + `number_0..9`)
        f32 cross_w = snap_px(28.0f * hs);
        if (const auto* cspr = find_hud_sprite("cross"); cspr && cspr->width > 0 && cspr->height > 0) {
            cross_w = snap_px(static_cast<f32>(cspr->width) * hs);
            const f32 ch = snap_px(static_cast<f32>(cspr->height) * hs);
            draw_textured_rect(HudTexSlot::HudSprites, margin_x, snap_px(hud_y + (digit_h - ch) * 0.5f),
                               cross_w, ch, cspr->u0, cspr->v0, cspr->u1, cspr->v1,
                               hp_r, hp_g, hp_b, 0.96f, cspr->additive);
        } else {
            draw_text(margin_x, hud_y + 2.0f * hs, 1.35f * hs, "+", hp_r, hp_g, hp_b, 0.95f);
        }
        draw_hud_number(state.health, margin_x + cross_w + snap_px(4.0f * hs), hud_y, hs, hp_r, hp_g, hp_b, 0.96f);

        // Authentic GoldSrc vertical divider between Health and Suit
        const f32 div_left_x = margin_x + snap_px(108.0f * hs);
        draw_amber_divider(div_left_x, hud_y, 0.80f);

        // 4b. Bottom-Left HEV Suit / Kevlar Armor (`suit_empty` + bottom-up vertical fill `suit_full` + `number_0..9`)
        const f32 suit_x = div_left_x + snap_px(12.0f * hs);
        const char* empty_name = (state.is_cstrike && state.has_helmet && find_hud_sprite("suithelmet_empty"))
            ? "suithelmet_empty" : "suit_empty";
        const char* full_name  = (state.is_cstrike && state.has_helmet && find_hud_sprite("suithelmet_full"))
            ? "suithelmet_full"  : "suit_full";
        const auto* s_empty = find_hud_sprite(empty_name);
        const auto* s_full  = find_hud_sprite(full_name);

        f32 suit_icon_w = snap_px(32.0f * hs);
        if (s_empty && s_empty->width > 0 && s_empty->height > 0) {
            suit_icon_w = snap_px(static_cast<f32>(s_empty->width) * hs);
            const f32 sh = snap_px(static_cast<f32>(s_empty->height) * hs);
            const f32 sy_icon = snap_px(hud_y + (digit_h - sh) * 0.5f);
            draw_textured_rect(HudTexSlot::HudSprites, suit_x, sy_icon, suit_icon_w, sh,
                               s_empty->u0, s_empty->v0, s_empty->u1, s_empty->v1,
                               kAmbR, kAmbG, kAmbB, 0.72f, s_empty->additive);
            if (s_full && s_full->width > 0 && state.suit > 0) {
                const f32 frac = std::clamp(static_cast<f32>(state.suit) / 100.0f, 0.0f, 1.0f);
                const f32 empty_top = 1.0f - frac;
                const f32 v_top = s_full->v0 + (s_full->v1 - s_full->v0) * empty_top;
                const f32 fill_y = snap_px(sy_icon + sh * empty_top);
                const f32 fill_h = std::max(0.0f, (sy_icon + sh) - fill_y);
                if (fill_h > 0.5f) {
                    draw_textured_rect(HudTexSlot::HudSprites, suit_x, fill_y, suit_icon_w, fill_h,
                                       s_full->u0, v_top, s_full->u1, s_full->v1,
                                       kAmbR, kAmbG, kAmbB, 0.96f, s_full->additive);
                }
            }
        } else if (s_full && s_full->width > 0 && s_full->height > 0) {
            suit_icon_w = snap_px(static_cast<f32>(s_full->width) * hs);
            const f32 sh = snap_px(static_cast<f32>(s_full->height) * hs);
            draw_textured_rect(HudTexSlot::HudSprites, suit_x, snap_px(hud_y + (digit_h - sh) * 0.5f),
                               suit_icon_w, sh, s_full->u0, s_full->v0, s_full->u1, s_full->v1,
                               kAmbR, kAmbG, kAmbB, state.suit > 0 ? 0.95f : 0.45f, s_full->additive);
        } else {
            draw_text(suit_x, hud_y + 4.0f * hs, 0.95f * hs,
                      state.is_cstrike ? (state.has_helmet ? "K+H" : "KEV") : "HEV",
                      kAmbR, kAmbG, kAmbB, 0.90f);
        }
        draw_hud_number(state.suit, suit_x + suit_icon_w + snap_px(4.0f * hs), hud_y, hs,
                        kAmbR, kAmbG, kAmbB, 0.94f);

        // 4c. CS 1.6 Bottom-Center Round Timer (`stopwatch` / `c4` + `number_0..9` MM:SS)
        if (state.is_cstrike) {
            const int sec = std::max(0, state.cs_round_time_s);
            const int mins = sec / 60;
            const int rem_s = sec % 60;
            const std::string min_s = std::to_string(mins);
            char sec_s[8];
            std::snprintf(sec_s, sizeof(sec_s), "%02d", rem_s);

            const f32 tr = state.cs_bomb_planted ? kRedR : kAmbR;
            const f32 tg = state.cs_bomb_planted ? kRedG : kAmbG;
            const f32 tb = state.cs_bomb_planted ? kRedB : kAmbB;

            const f32 colon_w = snap_px(8.0f * hs);
            const f32 min_w = measure_hud_number_w(mins, hs);
            const f32 d0_w  = measure_hud_number_w(rem_s / 10, hs);
            const f32 d1_w  = measure_hud_number_w(rem_s % 10, hs);
            const f32 icon_gap = snap_px(28.0f * hs);
            const f32 total_tw = icon_gap + min_w + colon_w + d0_w + d1_w;
            f32 tx = snap_px((screen_w_ - total_tw) * 0.5f);

            const char* t_icon = state.cs_bomb_planted ? "c4" : "stopwatch";
            if (const auto* ispr = find_hud_sprite(t_icon); ispr && ispr->width > 0 && ispr->height > 0) {
                const f32 iw = snap_px(static_cast<f32>(ispr->width) * hs);
                const f32 ih = snap_px(static_cast<f32>(ispr->height) * hs);
                draw_textured_rect(HudTexSlot::HudSprites, tx, snap_px(hud_y + (digit_h - ih) * 0.5f),
                                   iw, ih, ispr->u0, ispr->v0, ispr->u1, ispr->v1, tr, tg, tb, 0.96f, ispr->additive);
            }
            tx += icon_gap;
            for (char c : min_s) {
                tx += draw_hud_digit_char(c, tx, hud_y, hs, tr, tg, tb, 0.96f);
            }
            const f32 dot_sz = std::max(2.0f, snap_px(3.0f * hs));
            const f32 dot_x = snap_px(tx + (colon_w - dot_sz) * 0.5f);
            draw_rect(dot_x, snap_px(hud_y + digit_h * 0.26f), dot_sz, dot_sz, tr, tg, tb, 0.92f);
            draw_rect(dot_x, snap_px(hud_y + digit_h * 0.66f), dot_sz, dot_sz, tr, tg, tb, 0.92f);
            tx += colon_w;
            tx += draw_hud_digit_char(sec_s[0], tx, hud_y, hs, tr, tg, tb, 0.96f);
            (void)draw_hud_digit_char(sec_s[1], tx, hud_y, hs, tr, tg, tb, 0.96f);
        }

        // 4d. Bottom-Right Ammo Counter (`clip | reserve + <weapon>_ammo` sprite; hidden on melee/empty hands!)
        const f32 ammo_right = screen_w_ - margin_x;
        const bool has_weapon_held = !(state.weapon_name.empty() && state.weapon_sprite_name.empty());
        if (!state.is_melee && has_weapon_held) {
            const auto* ammo_spr = find_weapon_aux_sprite(*this, state.weapon_sprite_name, "_ammo");
            f32 cur_right = ammo_right;
            if (ammo_spr && ammo_spr->width > 0 && ammo_spr->height > 0) {
                const f32 aw = snap_px(static_cast<f32>(ammo_spr->width) * hs);
                const f32 ah = snap_px(static_cast<f32>(ammo_spr->height) * hs);
                draw_textured_rect(HudTexSlot::HudSprites, snap_px(cur_right - aw),
                                   snap_px(hud_y + (digit_h - ah) * 0.5f), aw, ah,
                                   ammo_spr->u0, ammo_spr->v0, ammo_spr->u1, ammo_spr->v1,
                                   kAmbR, kAmbG, kAmbB, 0.95f, ammo_spr->additive);
                cur_right -= (aw + snap_px(4.0f * hs));
            }

            if (!state.has_clip) {
                const bool low = (state.ammo_reserve == 0);
                const f32 res_w = measure_hud_number_w(state.ammo_reserve, hs);
                draw_hud_number(state.ammo_reserve, cur_right - res_w, hud_y, hs,
                                low ? kRedR : kAmbR, low ? kRedG : kAmbG, low ? kRedB : kAmbB, 0.96f);
            } else {
                const bool low_clip = (state.ammo_clip == 0);
                const f32 res_w = measure_hud_number_w(state.ammo_reserve, hs);
                const f32 res_x = cur_right - res_w;
                const f32 div_x = res_x - snap_px(8.0f * hs);
                const f32 clip_w = measure_hud_number_w(state.ammo_clip, hs);
                const f32 clip_x = div_x - snap_px(8.0f * hs) - clip_w;

                draw_hud_number(state.ammo_clip, clip_x, hud_y, hs,
                                low_clip ? kRedR : kAmbR, low_clip ? kRedG : kAmbG, low_clip ? kRedB : kAmbB, 0.96f);
                draw_amber_divider(div_x, hud_y, 0.80f);
                draw_hud_number(state.ammo_reserve, res_x, hud_y, hs, kAmbR, kAmbG, kAmbB, 0.94f);
            }

            // Secondary Ammo (`<weapon>_ammo2` sprite + `number_0..9` directly above primary ammo, e.g. MP5 AR grenades)
            if (state.secondary_ammo >= 0) {
                const f32 sec_y = hud_y - digit_h - snap_px(6.0f * hs);
                f32 sec_right = ammo_right;
                if (const auto* a2 = find_weapon_aux_sprite(*this, state.weapon_sprite_name, "_ammo2");
                    a2 && a2->width > 0 && a2->height > 0) {
                    const f32 aw = snap_px(static_cast<f32>(a2->width) * hs);
                    const f32 ah = snap_px(static_cast<f32>(a2->height) * hs);
                    draw_textured_rect(HudTexSlot::HudSprites, snap_px(sec_right - aw),
                                       snap_px(sec_y + (digit_h - ah) * 0.5f), aw, ah,
                                       a2->u0, a2->v0, a2->u1, a2->v1,
                                       kAmbR, kAmbG, kAmbB, 0.95f, a2->additive);
                    sec_right -= (aw + snap_px(4.0f * hs));
                }
                const bool low_sec = (state.secondary_ammo == 0);
                const f32 sw = measure_hud_number_w(state.secondary_ammo, hs);
                draw_hud_number(state.secondary_ammo, sec_right - sw, sec_y, hs,
                                low_sec ? kRedR : kAmbR, low_sec ? kRedG : kAmbG, low_sec ? kRedB : kAmbB, 0.95f);
            }
        }

        // 4e. CS 1.6 Green `$` Cash directly above bottom-right ammo
        if (state.show_money) {
            const f32 my = snap_px(hud_y - digit_h - 10.0f * hs);
            const auto& mc = sc.hud_money;
            const f32 num_w = measure_hud_number_w(state.money_amount, hs);
            const auto* dollar_spr = find_hud_sprite("dollar");
            const f32 sym_w = (dollar_spr && dollar_spr->width > 0)
                ? snap_px(static_cast<f32>(dollar_spr->width) * hs + 4.0f * hs)
                : snap_px(18.0f * hs);
            const f32 num_x = ammo_right - num_w;
            const f32 mx = num_x - sym_w;
            if (dollar_spr && dollar_spr->width > 0 && dollar_spr->height > 0) {
                const f32 dw = snap_px(static_cast<f32>(dollar_spr->width) * hs);
                const f32 dh = snap_px(static_cast<f32>(dollar_spr->height) * hs);
                draw_textured_rect(HudTexSlot::HudSprites, mx, snap_px(my + (digit_h - dh) * 0.5f),
                                   dw, dh, dollar_spr->u0, dollar_spr->v0, dollar_spr->u1, dollar_spr->v1,
                                   mc.r, mc.g, mc.b, 0.95f, dollar_spr->additive);
            } else {
                draw_text(mx, my + 2.0f * hs, 1.30f * hs, "$", mc.r, mc.g, mc.b, 0.95f);
            }
            draw_hud_number(state.money_amount, num_x, my, hs, mc.r, mc.g, mc.b, 0.95f);
        }

        // 4f. Right-Edge Pickup History Stack (`HistoryResource::DrawAmmoHistory`)
        if (!state.pickup_history.empty()) {
            f32 py = hud_y - (state.show_money || state.secondary_ammo >= 0 ? (digit_h * 2.0f + 22.0f * hs) : (digit_h + 16.0f * hs));
            const std::size_t max_pk = std::min<std::size_t>(state.pickup_history.size(), 5u);
            for (std::size_t i = 0; i < max_pk; ++i) {
                const auto& pn = state.pickup_history[state.pickup_history.size() - 1u - i];
                const f32 pa = std::clamp(pn.alpha, 0.0f, 1.0f);
                if (pa <= 0.01f) continue;
                const auto* pspr = find_hud_sprite(pn.sprite_name);
                if (!pspr || pspr->width <= 0 || pspr->height <= 0) continue;
                const f32 pw = snap_px(static_cast<f32>(pspr->width) * hs);
                const f32 ph = snap_px(static_cast<f32>(pspr->height) * hs);
                py -= ph;
                if (py < 48.0f * hs) break;
                const f32 px = snap_px(ammo_right - pw);
                draw_textured_rect(HudTexSlot::HudSprites, px, py, pw, ph,
                                   pspr->u0, pspr->v0, pspr->u1, pspr->v1,
                                   kAmbR, kAmbG, kAmbB, 0.92f * pa, pspr->additive);
                if (pn.count > 0) {
                    const std::string cstr = std::to_string(pn.count);
                    const f32 cts = 0.78f * hs;
                    const f32 ctw = measure_text(cstr, cts);
                    draw_text(px - ctw - 6.0f * hs, py + (ph - 15.0f * cts) * 0.5f,
                              cts, cstr, kAmbR, kAmbG, kAmbB, 0.92f * pa);
                }
                py -= snap_px(6.0f * hs);
            }
        }

        // Tau Cannon / Gauss spin-up bar
        if (state.charge_ratio > 0.01f) {
            const f32 full_w = snap_px(120.0f * hs);
            const f32 cw = snap_px(full_w * std::clamp(state.charge_ratio, 0.0f, 1.0f));
            const f32 cy_bar = snap_px(hud_y - 10.0f * hs);
            draw_rect(ammo_right - full_w, cy_bar, full_w, snap_px(4.0f * hs), kAmbR, kAmbG, kAmbB, 0.30f);
            draw_rect(ammo_right - full_w, cy_bar, cw, snap_px(4.0f * hs), 1.0f, 0.85f, 0.20f, 0.95f);
        }
    }

    // 5. Unified 1:1 Original Top-Left (10, 10) GoldSrc 5-Bucket Weapon Selection UI (HL1 & CS 1.6!)
    f32 weapon_hud_bottom_y = 0.0f;
    bool has_bucket_items = false;
    for (const auto& bk : state.weapon_buckets) {
        if (!bk.empty()) { has_bucket_items = true; break; }
    }
    if (!hide_alive_hud && !hide_pre_suit_hud && has_bucket_items && state.show_weapon_buckets) {
        weapon_hud_bottom_y = draw_hl1_weapon_buckets(*this, state, hs, kAmbR, kAmbG, kAmbB, kRedR, kRedG, kRedB);
    }

    // 6. Spectator Letterbox, Death Status, or CS 1.6 C4 Plant/Defuse Progress Bar
    if (state.mp_spectating) {
        const auto th = modern_ui_theme();
        const f32 top_h = 44.0f * ui_s;
        const f32 bot_h = 44.0f * ui_s;
        const f32 top_y = 0.0f;
        const f32 bot_y = screen_h_ - bot_h;

        draw_rect(0.0f, top_y, screen_w_, top_h, 0.03f, 0.04f, 0.055f, 0.88f);
        draw_rect(0.0f, top_y + top_h - 1.5f, screen_w_, 1.5f, th.accent.r, th.accent.g, th.accent.b, 0.85f);

        const std::string mode_lbl = state.spectator_mode_label.empty() ? "Free Look" : state.spectator_mode_label;
        const std::string top_left = std::string(state.is_cstrike ? "Counter-Strike Spectator  -  " : "Spectator  -  ") + mode_lbl;
        draw_text(22.0f * ui_s, top_y + 13.0f * ui_s, 0.88f * ui_s, top_left, kAmbR, kAmbG, kAmbB, 0.98f);

        if (state.is_cstrike) {
            const std::string score_str = "CT " + std::to_string(state.cs_ct_score) + "  :  " + std::to_string(state.cs_t_score) + " T";
            const f32 sw = measure_text(score_str, 0.88f * ui_s);
            draw_text(screen_w_ - 22.0f * ui_s - sw, top_y + 13.0f * ui_s, 0.88f * ui_s, score_str,
                      th.text_primary.r, th.text_primary.g, th.text_primary.b, 0.98f);
        }

        draw_rect(0.0f, bot_y, screen_w_, bot_h, 0.03f, 0.04f, 0.055f, 0.88f);
        draw_rect(0.0f, bot_y, screen_w_, 1.5f, th.accent.r, th.accent.g, th.accent.b, 0.85f);

        const std::string target_line = state.spectator_target_name.empty()
            ? "Free Camera"
            : (state.spectator_target_name + "  (" + std::to_string(state.spectator_target_hp) + " HP)");
        const f32 tr = (state.spectator_target_team == 1u) ? 1.0f : (state.spectator_target_team == 2u ? 0.58f : kAmbR);
        const f32 tg = (state.spectator_target_team == 1u) ? 0.44f : (state.spectator_target_team == 2u ? 0.82f : kAmbG);
        const f32 tb = (state.spectator_target_team == 1u) ? 0.38f : (state.spectator_target_team == 2u ? 1.0f : kAmbB);
        draw_text(22.0f * ui_s, bot_y + 6.0f * ui_s, 0.88f * ui_s, target_line, tr, tg, tb, 0.98f);
        draw_text(22.0f * ui_s, bot_y + 25.0f * ui_s, 0.70f * ui_s,
                  "LMB/RMB: Next/Prev Player   |   Space: Camera Mode   |   M: Join Team",
                  th.text_secondary.r, th.text_secondary.g, th.text_secondary.b, 0.92f);
    } else if (state.is_dead) {
        const std::string_view dead_msg = state.is_cstrike
            ? ""
            : "Press Fire or Jump to Respawn";
        if (!dead_msg.empty()) {
            const f32 ts = 0.92f * hs;
            const f32 tw = measure_text(dead_msg, ts);
            const f32 dx = snap_px((screen_w_ - tw) * 0.5f);
            const f32 dy = snap_px(screen_h_ * 0.62f);
            draw_text(dx + 1.0f, dy + 1.0f, ts, dead_msg, 0.0f, 0.0f, 0.0f, 0.85f);
            draw_text(dx, dy, ts, dead_msg, kAmbR, kAmbG, kAmbB, 0.96f);
        }
    } else if (state.action_progress > 0.005f) {
        draw_action_progress_bar(state, hs);
    }

    // Optional CVar hitmarker (`cl_hitmarker 1`, off by default)
    if (state.hitmarker_alpha > 0.02f) {
        const f32 cx = screen_w_ * 0.5f;
        const f32 cy = screen_h_ * 0.5f;
        const f32 a = std::clamp(state.hitmarker_alpha, 0.0f, 1.0f);
        const f32 hr = 1.0f;
        const f32 hg = state.hitmarker_kill ? 0.22f : 0.96f;
        const f32 hb = state.hitmarker_kill ? 0.22f : 0.96f;
        const f32 thick = std::max(1.5f, 1.5f * hs);
        const f32 gap = 4.0f * hs;
        for (int k = 0; k < 4; ++k) {
            const f32 sx = (k & 1) ? 1.0f : -1.0f;
            const f32 sy = (k & 2) ? 1.0f : -1.0f;
            for (int step = 0; step < 3; ++step) {
                const f32 off = gap + static_cast<f32>(step) * (1.8f * hs);
                draw_rect(cx + sx * off - thick * 0.5f, cy + sy * off - thick * 0.5f, thick, thick, hr, hg, hb, a);
            }
        }
    }

    if (state.is_multiplayer && state.mp_intermission) {
        const f32 iw = 440.0f * ui_s;
        const f32 ih = 52.0f * ui_s;
        const f32 ix = (screen_w_ - iw) * 0.5f;
        const f32 iy = screen_h_ * 0.18f;
        draw_vgui_window(ix, iy, iw, ih, ui_s,
                         state.mp_winner_name.empty() ? "Match Complete" : ("Winner: " + state.mp_winner_name));
    }

    // 7. Authentic GoldSrc `cl_showfps 1` Top-Left FPS Readout (floating shadowed text, no box)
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
            if (avg_ms > 0.001f) fps_val = 1000.0f / avg_ms;
        }
        if (fps_val <= 0.0f) fps_val = smoothed_fps_;
        const int fps_int = std::max(0, static_cast<int>(std::lround(fps_val)));
        char fps_buf[32];
        std::snprintf(fps_buf, sizeof(fps_buf), "%d fps", fps_int);

        const bool cs_radar_visible = state.is_cstrike && !hide_alive_hud;
        const f32 fx = cs_radar_visible ? snap_px(82.0f * hs) : snap_px(8.0f * hs);
        const f32 fy = snap_px(8.0f * hs);
        const f32 fs = 0.72f * hs;
        draw_text(fx + 1.0f, fy + 1.0f, fs, fps_buf, 0.0f, 0.0f, 0.0f, 0.85f);
        draw_text(fx, fy, fs, fps_buf, 1.00f, 0.92f, 0.68f, 0.96f);
    }

    // 8. GoldSrc `net_graph 1..3` Telemetry
    {
        int ng_mode = std::clamp(state.net_graph_mode, 0, 3);
        if (ng_mode == 0 && state.show_net_graph) ng_mode = 3;
        if (ng_mode > 0) {
            std::array<f32, 64> samples{};
            u32 sample_count = 0u;
            if (state.net_graph_sample_count > 0u) {
                sample_count = std::min<u32>(state.net_graph_sample_count, 64u);
                for (u32 i = 0u; i < sample_count; ++i) samples[i] = state.net_graph_frametimes_ms[i];
            } else if (internal_ft_count_ > 0u) {
                sample_count = internal_ft_count_;
                const u32 oldest = (internal_ft_count_ < 64u) ? 0u : internal_ft_cursor_;
                for (u32 i = 0u; i < sample_count; ++i) samples[i] = internal_frametimes_ms_[(oldest + i) % 64u];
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
                std::snprintf(fb, sizeof(fb), "%d fps   %.2f ms", fps_i, last_ms);
                l1 = fb;
            }

            if (!l1.empty() || sample_count > 0u) {
                const f32 pad_ng = 20.0f * ui_s;
                const f32 ng_bottom = hud_y - (state.show_money ? (digit_h + 24.0f * hs) : (12.0f * hs));
                const f32 text_s = 0.72f * ui_s;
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
                        f32 br = 1.00f, bg = 0.26f, bb = 0.22f;
                        if (ms < 8.3f)      { br = 0.30f; bg = 0.98f; bb = 0.45f; }
                        else if (ms < 16.7f){ br = 1.00f; bg = 0.88f; bb = 0.22f; }
                        draw_rect(gx + static_cast<f32>(offset + i) * slot_w, gy + gh - bh, bar_w, bh, br, bg, bb, 0.95f);
                    }
                };

                const f32 nw = std::min((ng_mode == 2 ? 368.0f : 328.0f) * ui_s, screen_w_ - pad_ng * 2.0f);
                const f32 graph_h = (ng_mode == 3) ? 0.0f : ((ng_mode == 2 ? 56.0f : 32.0f) * ui_s);
                const f32 text_h = static_cast<f32>(std::max(1, num_lines)) * line_step;
                const f32 nh = graph_h + text_h + (ng_mode == 3 ? 8.0f : 16.0f) * ui_s;
                const f32 nx = screen_w_ - pad_ng - nw;
                const f32 ny = ng_bottom - nh;

                if (ng_mode != 3) {
                    draw_rect(nx, ny, nw, nh, 0.02f, 0.03f, 0.04f, 0.72f);
                    const f32 gx = nx + 6.0f * ui_s;
                    const f32 gy = ny + 5.0f * ui_s;
                    const f32 gw = nw - 12.0f * ui_s;
                    draw_rect(gx, gy, gw, graph_h, 0.01f, 0.015f, 0.02f, 0.80f);
                    draw_bars(gx, gy, gw, graph_h, 33.33f);
                }

                f32 ty = ny + graph_h + (ng_mode == 3 ? 4.0f : 8.0f) * ui_s;
                auto draw_ng_line = [&](const std::string& s, f32 r, f32 g, f32 b) {
                    if (s.empty()) return;
                    const std::string cl = clip_text(s, nw - 12.0f * ui_s, text_s);
                    draw_text(nx + 6.0f * ui_s + 1.0f, ty + 1.0f, text_s, cl, 0.0f, 0.0f, 0.0f, 0.85f);
                    draw_text(nx + 6.0f * ui_s, ty, text_s, cl, r, g, b, 0.96f);
                    ty += line_step;
                };
                draw_ng_line(l1, 0.88f, 0.84f, 0.64f);
                draw_ng_line(l2, 0.82f, 0.88f, 0.95f);
                draw_ng_line(l3, 0.88f, 0.84f, 0.64f);
            }
        }
    }

    if (state.voice_transmitting || !state.voice_speakers.empty()) {
        draw_voice_indicators(state, ui_s, hud_y);
    }

    // Titles of `titles.txt`: chapter names and the hints of the Hazard Course
    for (const auto& title : state.titles) {
        const f32 ts = 0.92f * hs;
        const f32 line_h = snap_px(19.0f * hs);
        const auto lines = 1 + std::count(title.text.begin(), title.text.end(), '\n');
        const f32 height = static_cast<f32>(lines) * line_h;
        f32 ty = title.y < 0.0f ? (screen_h_ - height) * 0.5f : title.y * screen_h_;
        ty = snap_px(std::clamp(ty, 0.0f, std::max(0.0f, screen_h_ - height)));
        for (std::size_t at = 0; at <= title.text.size();) {
            const std::size_t end = std::min(title.text.find('\n', at), title.text.size());
            const std::string_view line = std::string_view(title.text).substr(at, end - at);
            const f32 text_w = measure_text(line, ts);
            const f32 tx = snap_px(title.x < 0.0f ? (screen_w_ - text_w) * 0.5f : title.x * screen_w_);
            const std::string_view seen = line.substr(0, title.letters > at ? title.letters - at : 0);
            draw_text(tx + 1.0f, ty + 1.0f, ts, seen, 0.0f, 0.0f, 0.0f, 0.85f * title.alpha);
            draw_text(tx, ty, ts, seen, title.r, title.g, title.b, title.alpha);
            ty += line_h;
            at = end + 1;
        }
    }

    // 9. CS 1.6 Center Round Status Message (floating shadowed GoldSrc center print)
    if (state.is_cstrike && !state.cs_round_banner.empty()) {
        const f32 banner_s = 0.78f * hs;
        const f32 text_w = measure_text(state.cs_round_banner, banner_s);
        const f32 rx = std::max(margin_x, snap_px((screen_w_ - text_w) * 0.5f));
        const f32 base_ry = snap_px(screen_h_ * 0.34f);
        const f32 ry = (weapon_hud_bottom_y > 0.0f) ? std::max(base_ry, weapon_hud_bottom_y + 10.0f * hs) : base_ry;
        draw_text(rx + 1.0f, ry + 1.0f, banner_s, state.cs_round_banner, 0.0f, 0.0f, 0.0f, 0.85f);
        draw_text(rx, ry, banner_s, state.cs_round_banner, kAmbR, kAmbG, kAmbB, 0.96f);
    }

    // 10. In-Game Say / Team-Say Prompt & Floating Shadowed Chat Lines
    if (state.chat_input_open) {
        const std::string prompt = (state.chat_input_team ? "Say (TEAM): " : "Say: ") + state.chat_input_text + "_";
        const f32 ts = 0.76f * hs;
        const f32 cy = snap_px(hud_y - 26.0f * hs);
        draw_text(margin_x + 1.0f, cy + 1.0f, ts, prompt, 0.0f, 0.0f, 0.0f, 0.88f);
        draw_text(margin_x, cy, ts, prompt, kAmbR, kAmbG, kAmbB, 0.98f);
    }

    if (!state.chat_lines.empty()) {
        const f32 ts = 0.74f * hs;
        const f32 line_h = snap_px(15.0f * hs);
        const std::size_t n = std::min<std::size_t>(state.chat_lines.size(), 5u);
        const f32 ch_y = snap_px(hud_y - static_cast<f32>(n) * line_h - (state.chat_input_open ? 34.0f : 14.0f) * hs);
        const std::size_t start = state.chat_lines.size() - n;
        for (std::size_t i = 0; i < n; ++i) {
            const f32 ly = ch_y + static_cast<f32>(i) * line_h;
            draw_text(margin_x + 1.0f, ly + 1.0f, ts, state.chat_lines[start + i], 0.0f, 0.0f, 0.0f, 0.85f);
            draw_text(margin_x, ly, ts, state.chat_lines[start + i], 1.00f, 0.78f, 0.28f, 0.96f);
        }
    }

    // 11. Authentic GoldSrc Top-Right Death Notices (`CHudDeathNotice::Draw` — pill-free floating names + d_* sprites!)
    {
        const f32 kf_top_y = state.mp_spectating ? (44.0f * ui_s + 10.0f * hs) : snap_px(14.0f * hs);
        const f32 right_edge = screen_w_ - margin_x;
        const f32 text_s = 0.72f * hs;
        const f32 line_h = snap_px(18.0f * hs);
        const f32 row_gap = snap_px(3.0f * hs);
        const f32 elem_gap = snap_px(6.0f * hs);

        auto team_rgb = [&](u8 team, bool is_killer) noexcept -> std::array<f32, 3> {
            if (team == 1u) return {1.00f, 0.32f, 0.28f}; // Terrorist red (#FF5247)
            if (team == 2u) return {0.60f, 0.80f, 1.00f}; // Counter-Terrorist blue (#99CCFF)
            if (is_killer)  return {kAmbR, kAmbG, kAmbB}; // HL1 Deathmatch amber
            return {0.96f, 0.82f, 0.44f};
        };
        auto draw_shadowed = [&](f32 x, f32 y, std::string_view txt, f32 r, f32 g, f32 b, f32 a) {
            draw_text(x + 1.0f, y + 1.0f, text_s, txt, 0.0f, 0.0f, 0.0f, 0.85f * a);
            draw_text(x, y, text_s, txt, r, g, b, a);
        };

        if (!state.kill_feed_entries.empty()) {
            const std::size_t n = std::min<std::size_t>(state.kill_feed_entries.size(), 5u);
            const std::size_t start = state.kill_feed_entries.size() - n;
            const auto* hs_spr = find_hud_sprite("d_headshot");

            for (std::size_t i = 0; i < n; ++i) {
                const auto& entry = state.kill_feed_entries[start + i];
                const f32 alpha = std::clamp(entry.alpha, 0.0f, 1.0f);
                if (alpha <= 0.01f) continue;

                const std::string killer_txt = clip_text(entry.killer, 136.0f * hs, text_s);
                const std::string victim_txt = clip_text(entry.victim, 136.0f * hs, text_s);
                const bool show_killer = !killer_txt.empty() && (killer_txt != victim_txt);

                const formats::HudSpriteAtlasEntry* w_spr = nullptr;
                if (!entry.weapon_sprite.empty()) w_spr = find_hud_sprite(entry.weapon_sprite);
                if (!w_spr && !entry.weapon_alt_sprite.empty()) w_spr = find_hud_sprite(entry.weapon_alt_sprite);
                const bool has_w_spr = (w_spr != nullptr && w_spr->width > 0 && w_spr->height > 0);
                const bool has_hs_spr = entry.headshot && (hs_spr != nullptr && hs_spr->width > 0 && hs_spr->height > 0);

                f32 w_icon_w = 0.0f, w_icon_h = 0.0f;
                std::string fallback_tag;
                if (has_w_spr) {
                    const f32 max_sh = line_h * 1.05f;
                    const f32 s = std::min(hs, max_sh / static_cast<f32>(w_spr->height));
                    w_icon_w = snap_px(static_cast<f32>(w_spr->width) * s);
                    w_icon_h = snap_px(static_cast<f32>(w_spr->height) * s);
                } else {
                    fallback_tag = "[" + (entry.weapon_fallback.empty() ? std::string("KILL") : entry.weapon_fallback) + "]";
                    w_icon_w = measure_text(fallback_tag, text_s);
                    w_icon_h = 12.0f * hs;
                }

                f32 hs_w = 0.0f, hs_h = 0.0f;
                if (entry.headshot) {
                    if (has_hs_spr) {
                        const f32 s = std::min(hs, (line_h * 1.05f) / static_cast<f32>(hs_spr->height));
                        hs_w = snap_px(static_cast<f32>(hs_spr->width) * s);
                        hs_h = snap_px(static_cast<f32>(hs_spr->height) * s);
                    } else {
                        hs_w = measure_text("HS", text_s);
                        hs_h = 12.0f * hs;
                    }
                }

                const f32 killer_w = show_killer ? measure_text(killer_txt, text_s) : 0.0f;
                const f32 victim_w = measure_text(victim_txt, text_s);

                f32 content_w = w_icon_w;
                if (show_killer) content_w += killer_w + elem_gap;
                if (entry.headshot) content_w += snap_px(3.0f * hs) + hs_w;
                if (!victim_txt.empty()) content_w += elem_gap + victim_w;

                f32 cx = std::max(margin_x, snap_px(right_edge - content_w));
                const f32 y = kf_top_y + static_cast<f32>(i) * (line_h + row_gap);
                const f32 text_y = snap_px(y + (line_h - 15.0f * text_s) * 0.5f);

                if (show_killer) {
                    const auto kc = team_rgb(entry.killer_team, true);
                    draw_shadowed(cx, text_y, killer_txt, kc[0], kc[1], kc[2], 0.98f * alpha);
                    cx += killer_w + elem_gap;
                }

                if (has_w_spr) {
                    const f32 iy = snap_px(y + (line_h - w_icon_h) * 0.5f);
                    draw_textured_rect(
                        HudTexSlot::HudSprites,
                        cx, iy, w_icon_w, w_icon_h,
                        w_spr->u0, w_spr->v0, w_spr->u1, w_spr->v1,
                        1.00f, 0.63f, 0.0f, 0.96f * alpha,
                        w_spr->additive
                    );
                } else {
                    draw_shadowed(cx, text_y, fallback_tag, 1.00f, 0.68f, 0.14f, 0.95f * alpha);
                }
                cx += w_icon_w;

                if (entry.headshot) {
                    cx += snap_px(3.0f * hs);
                    if (has_hs_spr) {
                        const f32 hy = snap_px(y + (line_h - hs_h) * 0.5f);
                        draw_textured_rect(
                            HudTexSlot::HudSprites,
                            cx, hy, hs_w, hs_h,
                            hs_spr->u0, hs_spr->v0, hs_spr->u1, hs_spr->v1,
                            1.00f, 0.63f, 0.0f, 0.96f * alpha,
                            hs_spr->additive
                        );
                    } else {
                        draw_shadowed(cx, text_y, "HS", 1.00f, 0.36f, 0.20f, 0.98f * alpha);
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
            const std::size_t n = std::min<std::size_t>(state.kill_feed.size(), 5u);
            const std::size_t start = state.kill_feed.size() - n;
            for (std::size_t i = 0; i < n; ++i) {
                const std::string line = clip_text(state.kill_feed[start + i], screen_w_ * 0.52f, text_s);
                const f32 tw = measure_text(line, text_s);
                const f32 x = std::max(margin_x, snap_px(right_edge - tw));
                const f32 y = kf_top_y + static_cast<f32>(i) * (line_h + row_gap);
                draw_shadowed(x, y, line, kAmbR, kAmbG, kAmbB, 0.96f);
            }
        }
    }

    // Developer / Bot Debug Telemetry (`bot_debug`, `vm_debug`, `r_speeds`)
    if (!state.debug_lines.empty()) {
        const f32 line_h = 18.0f * ui_s;
        const f32 dw = std::min(680.0f * ui_s, screen_w_ - 44.0f * ui_s);
        const f32 dh = static_cast<f32>(state.debug_lines.size()) * line_h + 16.0f * ui_s;
        const f32 dx = 22.0f * ui_s;
        const f32 dy = state.is_cstrike ? 156.0f * ui_s : (22.0f * ui_s + (state.show_fps_counter ? 24.0f : 8.0f) * ui_s);
        draw_modern_panel(*this, dx, dy, dw, dh, true);
        for (std::size_t i = 0; i < state.debug_lines.size(); ++i) {
            const bool hdr = (i == 0);
            const f32 ts = (hdr ? 0.82f : 0.76f) * ui_s;
            draw_text(dx + 10.0f * ui_s, dy + 8.0f * ui_s + static_cast<f32>(i) * line_h,
                      ts, clip_text(state.debug_lines[i], dw - 20.0f * ui_s, ts),
                      hdr ? 0.35f : 0.88f, hdr ? 1.00f : 0.92f, hdr ? 0.68f : 0.96f, 0.96f);
        }
    }

    // Unlock reserved critical vertices for modal overlays & full-screen flashbang whiteout
    const std::size_t prev_limit = current_vert_limit_;
    current_vert_limit_ = kMaxHudVerts;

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

    if (state.flash_a > 0.01f) {
        draw_rect(0.0f, 0.0f, screen_w_, screen_h_, state.flash_r, state.flash_g, state.flash_b, state.flash_a);
    }

    current_vert_limit_ = prev_limit;
}

} // namespace gsr::ui
