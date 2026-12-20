#include "gsr/ui/hud_hl1_weapons.hpp"

#include <algorithm>
#include <cctype>
#include <string>

namespace gsr::ui {

namespace {

[[nodiscard]] std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

[[nodiscard]] bool draw_scaled_sprite_centered(
    HudRenderer& hud,
    const formats::HudSpriteAtlasEntry& spr,
    f32 box_x,
    f32 box_y,
    f32 box_w,
    f32 box_h,
    f32 max_scale,
    f32 r,
    f32 g,
    f32 b,
    f32 a
) {
    if (spr.width <= 0 || spr.height <= 0) return false;
    const f32 sw_raw = static_cast<f32>(spr.width);
    const f32 sh_raw = static_cast<f32>(spr.height);
    const f32 fit = std::min(box_w / sw_raw, box_h / sh_raw);
    const f32 sc = (max_scale > 0.0f) ? std::min(fit, max_scale) : fit;
    const f32 dw = sw_raw * sc;
    const f32 dh = sh_raw * sc;
    const f32 dx = box_x + (box_w - dw) * 0.5f;
    const f32 dy = box_y + (box_h - dh) * 0.5f;
    hud.draw_textured_rect(
        HudTexSlot::HudSprites,
        dx, dy, dw, dh,
        spr.u0, spr.v0, spr.u1, spr.v1,
        r, g, b, a,
        spr.additive
    );
    return true;
}

} // namespace

std::vector<formats::HudSpriteRect> parse_weapon_hud_sprite_defs(
    std::string_view weapon_classname,
    std::string_view weapon_txt
) {
    if (weapon_classname.empty() || weapon_txt.empty()) {
        return {};
    }

    const std::string prefix = to_lower_ascii(weapon_classname) + "_";
    std::vector<formats::HudSpriteRect> raw = formats::parse_hud_sprite_defs(weapon_txt);
    std::vector<formats::HudSpriteRect> out;
    out.reserve(raw.size());

    for (auto& def : raw) {
        const std::string entry_lower = to_lower_ascii(def.name);
        if (entry_lower == "weapon" ||
            entry_lower == "weapon_s" ||
            entry_lower == "ammo" ||
            entry_lower == "ammo2" ||
            entry_lower == "crosshair" ||
            entry_lower == "autoaim" ||
            entry_lower == "zoom" ||
            entry_lower == "zoom_autoaim") {
            def.name = prefix + entry_lower;
            out.push_back(std::move(def));
        }
    }
    return out;
}

bool hl1_weapon_intentionally_no_crosshair(std::string_view weapon_classname_or_name) noexcept {
    if (weapon_classname_or_name.empty()) {
        return true;
    }
    const std::string s = to_lower_ascii(weapon_classname_or_name);
    return s == "empty" ||
           s == "none" ||
           s == "weapon_crowbar" || s == "crowbar" ||
           s == "weapon_handgrenade" || s == "hand grenade" || s == "grenade" ||
           s == "weapon_satchel" || s == "satchel charge" || s == "satchel" ||
           s == "weapon_tripmine" || s == "tripmine" || s == "laser mine" ||
           s == "weapon_snark" || s == "snark";
}

void draw_hl1_crosshair(
    HudRenderer& hud,
    const HudStatusState& state,
    f32 ui_s,
    f32 amb_r,
    f32 amb_g,
    f32 amb_b
) {
    // Empty hands and HL1 melee/throwable weapons intentionally show NO crosshair.
    if (state.weapon_name.empty() && state.weapon_sprite_name.empty()) {
        return;
    }
    if (hl1_weapon_intentionally_no_crosshair(state.weapon_sprite_name) ||
        hl1_weapon_intentionally_no_crosshair(state.weapon_name)) {
        return;
    }

    const f32 cr = state.has_custom_crosshair_color ? state.crosshair_r : amb_r;
    const f32 cg = state.has_custom_crosshair_color ? state.crosshair_g : amb_g;
    const f32 cb = state.has_custom_crosshair_color ? state.crosshair_b : amb_b;
    const f32 ca = std::clamp(state.crosshair_a, 0.25f, 1.0f);
    const f32 cx = hud.screen_width() * 0.5f;
    const f32 cy = hud.screen_height() * 0.5f;

    // Try the weapon's own `sprites/weapon_*.txt` crosshair entry from `crosshairs.spr`.
    const formats::HudSpriteAtlasEntry* xhair = nullptr;
    if (!state.weapon_sprite_name.empty()) {
        const std::string key = to_lower_ascii(state.weapon_sprite_name) + "_crosshair";
        xhair = hud.find_hud_sprite(key);
    }
    if (!xhair) {
        xhair = hud.find_hud_sprite("crosshair");
    }

    if (xhair && xhair->width > 0 && xhair->height > 0) {
        const f32 scale = std::clamp(ui_s, 0.75f, 1.50f);
        const f32 dw = static_cast<f32>(xhair->width) * scale;
        const f32 dh = static_cast<f32>(xhair->height) * scale;
        hud.draw_textured_rect(
            HudTexSlot::HudSprites,
            cx - dw * 0.5f, cy - dh * 0.5f, dw, dh,
            xhair->u0, xhair->v0, xhair->u1, xhair->v1,
            cr, cg, cb, ca,
            xhair->additive
        );
        return;
    }

    // Headless/synthetic fallback when `crosshairs.spr` is unavailable:
    // draw a subtle GoldSrc amber firearm reticle (never on crowbar/grenades/satchel).
    const f32 dot = std::max(2.0f, 2.0f * ui_s);
    const f32 gap = 5.0f * ui_s;
    const f32 len = 5.0f * ui_s;
    const f32 th = std::max(1.5f, 1.5f * ui_s);
    hud.draw_rect(cx - dot * 0.5f, cy - dot * 0.5f, dot, dot, cr, cg, cb, ca);
    hud.draw_rect(cx - gap - len, cy - th * 0.5f, len, th, cr, cg, cb, ca * 0.85f);
    hud.draw_rect(cx + gap,       cy - th * 0.5f, len, th, cr, cg, cb, ca * 0.85f);
    hud.draw_rect(cx - th * 0.5f, cy - gap - len, th, len, cr, cg, cb, ca * 0.85f);
    hud.draw_rect(cx - th * 0.5f, cy + gap,       th, len, cr, cg, cb, ca * 0.85f);
}

f32 draw_hl1_weapon_buckets(
    HudRenderer& hud,
    const HudStatusState& state,
    f32 ui_s,
    f32 amb_r,
    f32 amb_g,
    f32 amb_b,
    f32 red_r,
    f32 red_g,
    f32 red_b
) {
    const int display_bucket =
        (state.weapon_bucket_preview_open && state.preview_weapon_bucket >= 0 && state.preview_weapon_bucket < 5)
            ? state.preview_weapon_bucket
            : state.active_weapon_bucket;

    const f32 active_w = 170.0f * ui_s;
    const f32 compact_w = 28.0f * ui_s;
    const f32 gap_w = 4.0f * ui_s;
    const f32 hdr_h = 22.0f * ui_s;
    const f32 card_h = 46.0f * ui_s;
    const f32 card_step = 49.0f * ui_s;
    const f32 pip_h = 18.0f * ui_s;
    const f32 pip_gap = 3.0f * ui_s;

    f32 total_w = 0.0f;
    for (std::size_t b = 0; b < 5u; ++b) {
        const bool is_act = (static_cast<int>(b) == display_bucket);
        total_w += (is_act ? active_w : compact_w) + (b + 1u < 5u ? gap_w : 0.0f);
    }

    f32 ix = (hud.screen_width() - total_w) * 0.5f;
    const f32 sy = state.is_multiplayer ? 46.0f * ui_s : 14.0f * ui_s;
    f32 bottom_y = sy + hdr_h;

    const formats::HudSpriteAtlasEntry* bucket0_spr = hud.find_hud_sprite("bucket0");
    const formats::HudSpriteAtlasEntry* selection_spr = hud.find_hud_sprite("selection");

    for (std::size_t b = 0; b < 5u; ++b) {
        const auto& items = state.weapon_buckets[b];
        const bool is_act = (static_cast<int>(b) == display_bucket);
        const bool has_any = !items.empty();
        const f32 bw = is_act ? active_w : compact_w;
        const std::string bucket_spr_name = "bucket" + std::to_string(b + 1u);
        const formats::HudSpriteAtlasEntry* bspr = hud.find_hud_sprite(bucket_spr_name);

        // Bucket header (1..5): prefer original `640hud7.spr` bucket1..5 sprite.
        if (bspr && bspr->width > 0 && bspr->height > 0) {
            const f32 hdr_alpha = is_act ? 0.98f : (has_any ? 0.78f : 0.28f);
            hud.draw_rect(ix, sy, compact_w, hdr_h, 0.02f, 0.02f, 0.015f, is_act ? 0.56f : (has_any ? 0.36f : 0.16f));
            const f32 bsc = (hdr_h - 2.0f * ui_s) / static_cast<f32>(bspr->height);
            const f32 dw = static_cast<f32>(bspr->width) * bsc;
            const f32 dh = static_cast<f32>(bspr->height) * bsc;
            hud.draw_textured_rect(
                HudTexSlot::HudSprites,
                ix + (compact_w - dw) * 0.5f, sy + (hdr_h - dh) * 0.5f, dw, dh,
                bspr->u0, bspr->v0, bspr->u1, bspr->v1,
                amb_r, amb_g, amb_b, hdr_alpha,
                bspr->additive
            );
        } else {
            hud.draw_rect(ix, sy, bw, hdr_h, 0.02f, 0.025f, 0.02f, is_act ? 0.72f : (has_any ? 0.44f : 0.20f));
            hud.draw_rect(ix, sy, bw, 1.2f * ui_s, amb_r, amb_g, amb_b, is_act ? 0.94f : (has_any ? 0.48f : 0.18f));
            hud.draw_rect(ix, sy + hdr_h - 1.2f * ui_s, bw, 1.2f * ui_s, amb_r, amb_g, amb_b, is_act ? 0.94f : (has_any ? 0.48f : 0.18f));
            hud.draw_text(ix + 8.0f * ui_s, sy + 4.5f * ui_s, 0.70f * ui_s,
                          std::to_string(b + 1u), amb_r, amb_g, amb_b, is_act ? 0.98f : (has_any ? 0.72f : 0.28f));
        }

        if (!is_act) {
            // Collapsed column: stack compact `bucket0` amber slot indicators for owned weapons.
            f32 py = sy + hdr_h + 3.0f * ui_s;
            for (const auto& item : items) {
                const f32 pa = item.out_of_ammo ? 0.75f : 0.68f;
                const f32 pr = item.out_of_ammo ? red_r : amb_r;
                const f32 pg = item.out_of_ammo ? red_g : amb_g;
                const f32 pb = item.out_of_ammo ? red_b : amb_b;
                if (bucket0_spr && bucket0_spr->width > 0 && bucket0_spr->height > 0) {
                    const f32 psc = pip_h / static_cast<f32>(bucket0_spr->height);
                    const f32 dw = static_cast<f32>(bucket0_spr->width) * psc;
                    const f32 dh = static_cast<f32>(bucket0_spr->height) * psc;
                    hud.draw_textured_rect(
                        HudTexSlot::HudSprites,
                        ix + (compact_w - dw) * 0.5f, py, dw, dh,
                        bucket0_spr->u0, bucket0_spr->v0, bucket0_spr->u1, bucket0_spr->v1,
                        pr, pg, pb, pa,
                        bucket0_spr->additive
                    );
                } else {
                    hud.draw_rect(ix, py, compact_w, pip_h, pr, pg, pb, pa * 0.52f);
                }
                py += pip_h + pip_gap;
            }
            bottom_y = std::max(bottom_y, py);
        } else if (has_any) {
            // Expanded column: stack full weapon silhouette cards with inline green ammo bars.
            f32 card_y = sy + hdr_h + 3.0f * ui_s;
            for (std::size_t ii = 0; ii < items.size(); ++ii) {
                const auto& item = items[ii];
                const bool hi = state.weapon_bucket_preview_open
                    ? (static_cast<int>(ii) == state.preview_weapon_item)
                    : item.active;

                const bool empty = item.out_of_ammo;
                const f32 wr = empty ? 1.0f : amb_r;
                const f32 wg = empty ? 0.18f : amb_g;
                const f32 wb = empty ? 0.12f : amb_b;
                const f32 wa = hi ? 1.0f : 0.72f;

                // Subtle dark translucent backing box matching original HL1 contrast.
                hud.draw_rect(ix, card_y, bw, card_h, 0.02f, 0.02f, 0.015f, hi ? 0.52f : 0.34f);

                // Authentic HL1 `selection` corner-bracket frame on highlighted item.
                bool drew_frame = false;
                if (hi && selection_spr && selection_spr->width > 0 && selection_spr->height > 0) {
                    hud.draw_textured_rect(
                        HudTexSlot::HudSprites,
                        ix, card_y, bw, card_h,
                        selection_spr->u0, selection_spr->v0, selection_spr->u1, selection_spr->v1,
                        amb_r, amb_g, amb_b, 0.98f,
                        selection_spr->additive
                    );
                    drew_frame = true;
                }
                if (!drew_frame && !hud.has_hud_sprites()) {
                    const f32 bd_a = hi ? 0.96f : 0.36f;
                    hud.draw_rect(ix, card_y, bw, 1.4f * ui_s, wr, wg, wb, bd_a);
                    hud.draw_rect(ix, card_y + card_h - 1.4f * ui_s, bw, 1.4f * ui_s, wr, wg, wb, bd_a);
                    hud.draw_rect(ix, card_y, 1.4f * ui_s, card_h, wr, wg, wb, bd_a);
                    hud.draw_rect(ix + bw - 1.4f * ui_s, card_y, 1.4f * ui_s, card_h, wr, wg, wb, bd_a);
                }

                // Authentic inline green ammo reserve bar(s) at top-left inside each weapon box.
                const f32 bar_w = 20.0f * ui_s;
                const f32 bar_h = 4.5f * ui_s;
                const f32 bar_x = ix + 4.0f * ui_s;
                const f32 bar_y = card_y + 4.0f * ui_s;
                const f32 ammo_r = std::clamp(item.ammo_ratio, 0.0f, 1.0f);
                if (ammo_r >= 0.0f && !item.sprite.empty() && item.sprite != "weapon_crowbar") {
                    hud.draw_rect(bar_x, bar_y, bar_w, bar_h, 0.02f, 0.02f, 0.02f, 0.72f);
                    if (ammo_r > 0.001f) {
                        hud.draw_rect(
                            bar_x, bar_y, bar_w * ammo_r, bar_h,
                            empty ? red_r : 0.15f,
                            empty ? red_g : 0.95f,
                            empty ? red_b : 0.25f,
                            hi ? 0.98f : 0.80f
                        );
                    }
                    if (item.secondary_ammo_ratio >= 0.0f) {
                        const f32 sec_r = std::clamp(item.secondary_ammo_ratio, 0.0f, 1.0f);
                        const f32 sx2 = bar_x + bar_w + 4.0f * ui_s;
                        hud.draw_rect(sx2, bar_y, bar_w, bar_h, 0.02f, 0.02f, 0.02f, 0.72f);
                        if (sec_r > 0.001f) {
                            hud.draw_rect(sx2, bar_y, bar_w * sec_r, bar_h, 0.15f, 0.95f, 0.25f, hi ? 0.98f : 0.80f);
                        }
                    }
                }

                // Weapon silhouette sprite (`<weapon>_weapon_s` / `<weapon>_weapon` from `640hud1..6.spr`).
                bool drew_sprite = false;
                if (!item.sprite.empty()) {
                    const std::string base = to_lower_ascii(item.sprite);
                    const formats::HudSpriteAtlasEntry* wspr = nullptr;
                    if (hi) {
                        wspr = hud.find_hud_sprite(base + "_weapon_s");
                    }
                    if (!wspr) {
                        wspr = hud.find_hud_sprite(base + "_weapon");
                    }
                    if (!wspr) {
                        wspr = hud.find_hud_sprite(item.sprite);
                    }
                    if (wspr) {
                        drew_sprite = draw_scaled_sprite_centered(
                            hud, *wspr,
                            ix + 2.0f * ui_s, card_y + 2.0f * ui_s,
                            bw - 4.0f * ui_s, card_h - 4.0f * ui_s,
                            ui_s * 1.05f,
                            wr, wg, wb, wa
                        );
                    }
                }
                if (!drew_sprite) {
                    const f32 ts = 0.58f * ui_s;
                    std::string label = item.label;
                    if (label.size() > 14u) label = label.substr(0, 12u) + "..";
                    hud.draw_text(ix + 7.0f * ui_s, card_y + 18.0f * ui_s, ts, label, wr, wg, wb, wa);
                }

                card_y += card_step;
            }
            if (state.weapon_bucket_preview_open) {
                hud.draw_text(ix + 6.0f * ui_s, card_y + 1.0f * ui_s, 0.54f * ui_s,
                              "[ATTACK] EQUIP", amb_r, amb_g, amb_b, 0.92f);
                card_y += 14.0f * ui_s;
            }
            bottom_y = std::max(bottom_y, card_y);
        }

        ix += bw + gap_w;
    }

    return bottom_y;
}

} // namespace gsr::ui
