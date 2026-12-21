#include "gsr/ui/hud_hl1_weapons.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

namespace gsr::ui {

namespace {

[[nodiscard]] inline f32 snap_px(f32 v) noexcept {
    return std::floor(v + 0.5f);
}

[[nodiscard]] std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

[[nodiscard]] bool weapon_has_no_ammo_bar(std::string_view spr_lower) noexcept {
    return spr_lower.empty() ||
           spr_lower == "weapon_crowbar" || spr_lower == "crowbar" ||
           spr_lower == "weapon_knife"   || spr_lower == "knife" ||
           spr_lower == "weapon_c4"      || spr_lower == "c4";
}

[[nodiscard]] const formats::HudSpriteAtlasEntry* lookup_weapon_card_sprite(
    const HudRenderer& hud,
    std::string_view raw_sprite,
    bool highlighted
) noexcept {
    if (raw_sprite.empty()) return nullptr;
    const std::string base = to_lower_ascii(raw_sprite);
    const std::string prefixed = (base.rfind("weapon_", 0) == 0) ? base : ("weapon_" + base);

    auto try_base = [&](const std::string& b) -> const formats::HudSpriteAtlasEntry* {
        if (highlighted) {
            if (const auto* s = hud.find_hud_sprite(b + "_weapon_s")) return s;
            if (const auto* s = hud.find_hud_sprite(b + "_weapon"))   return s;
        } else {
            if (const auto* s = hud.find_hud_sprite(b + "_weapon"))   return s;
            if (const auto* s = hud.find_hud_sprite(b + "_weapon_s")) return s;
        }
        return nullptr;
    };

    if (const auto* s = try_base(base)) return s;
    if (prefixed != base) {
        if (const auto* s = try_base(prefixed)) return s;
    }
    return hud.find_hud_sprite(base);
}

void draw_goldsrc_ammo_bar(
    HudRenderer& hud,
    f32 x,
    f32 y,
    f32 w,
    f32 h,
    f32 ratio,
    f32 amb_r,
    f32 amb_g,
    f32 amb_b,
    f32 alpha_scale
) {
    // Exact HLSDK `HistoryResource::DrawAmmoBar` / `DrawBar`:
    // Left filled segment = bright green (0, 255, 0); right unfilled segment = translucent HUD amber.
    const f32 rx = snap_px(x);
    const f32 ry = snap_px(y);
    const f32 rw = std::max(2.0f, snap_px(w));
    const f32 rh = std::max(2.0f, snap_px(h));
    const f32 clamped = std::clamp(ratio, 0.0f, 1.0f);
    const f32 fill_w = snap_px(rw * clamped);

    if (fill_w > 0.5f) {
        hud.draw_rect(rx, ry, fill_w, rh, 0.05f, 1.00f, 0.12f, 0.90f * alpha_scale);
    }
    const f32 rem_w = rw - fill_w;
    if (rem_w > 0.5f) {
        hud.draw_rect(rx + fill_w, ry, rem_w, rh, amb_r, amb_g, amb_b, 0.45f * alpha_scale);
    }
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
    f32 hs,
    f32 amb_r,
    f32 amb_g,
    f32 amb_b
) {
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

    const formats::HudSpriteAtlasEntry* xhair = nullptr;
    if (!state.weapon_sprite_name.empty()) {
        const std::string base = to_lower_ascii(state.weapon_sprite_name);
        xhair = hud.find_hud_sprite(base + "_crosshair");
        if (!xhair && base.rfind("weapon_", 0) != 0) {
            xhair = hud.find_hud_sprite("weapon_" + base + "_crosshair");
        }
    }
    if (!xhair) {
        xhair = hud.find_hud_sprite("crosshair");
    }

    if (xhair && xhair->width > 0 && xhair->height > 0) {
        const f32 dw = snap_px(static_cast<f32>(xhair->width) * hs);
        const f32 dh = snap_px(static_cast<f32>(xhair->height) * hs);
        hud.draw_textured_rect(
            HudTexSlot::HudSprites,
            snap_px(cx - dw * 0.5f), snap_px(cy - dh * 0.5f), dw, dh,
            xhair->u0, xhair->v0, xhair->u1, xhair->v1,
            cr, cg, cb, ca,
            xhair->additive
        );
        return;
    }

    // Synthetic fallback when `crosshairs.spr` is absent
    const f32 dot = std::max(2.0f, snap_px(2.0f * hs));
    const f32 gap = snap_px(4.0f * hs);
    const f32 len = snap_px(4.0f * hs);
    const f32 th  = std::max(1.0f, std::floor(hs));
    hud.draw_rect(snap_px(cx - dot * 0.5f), snap_px(cy - dot * 0.5f), dot, dot, cr, cg, cb, ca);
    hud.draw_rect(snap_px(cx - gap - len),  snap_px(cy - th * 0.5f),  len, th,  cr, cg, cb, ca * 0.85f);
    hud.draw_rect(snap_px(cx + gap),        snap_px(cy - th * 0.5f),  len, th,  cr, cg, cb, ca * 0.85f);
    hud.draw_rect(snap_px(cx - th * 0.5f),  snap_px(cy - gap - len),  th,  len, cr, cg, cb, ca * 0.85f);
    hud.draw_rect(snap_px(cx - th * 0.5f),  snap_px(cy + gap),        th,  len, cr, cg, cb, ca * 0.85f);
}

f32 draw_hl1_weapon_buckets(
    HudRenderer& hud,
    const HudStatusState& state,
    f32 hs,
    f32 amb_r,
    f32 amb_g,
    f32 amb_b,
    f32 red_r,
    f32 red_g,
    f32 red_b
) {
    if (!state.show_weapon_buckets) {
        return 0.0f;
    }
    const f32 fade_a = std::clamp(state.weapon_buckets_alpha, 0.0f, 1.0f);
    if (fade_a <= 0.01f) {
        return 0.0f;
    }

    const int display_bucket =
        (state.weapon_bucket_preview_open && state.preview_weapon_bucket >= 0 && state.preview_weapon_bucket < 5)
            ? state.preview_weapon_bucket
            : state.active_weapon_bucket;

    // Canonical HLSDK `CHudAmmo::DrawWList` 640x480 geometry:
    // Top-left anchored at (10, 10), 20x20 bucket headers & pips, 170x45 weapon cards, 5px gaps,
    // zero dark backing boxes (letting 640hud*.spr scanlines blend additively over the 3D world).
    const f32 gap = snap_px(5.0f * hs);
    const f32 default_bucket_sz = snap_px(20.0f * hs);
    const f32 default_card_w    = snap_px(170.0f * hs);
    const f32 default_card_h    = snap_px(45.0f * hs);

    f32 ix = snap_px(10.0f * hs);
    const f32 sy = snap_px(10.0f * hs);
    f32 bottom_y = sy + default_bucket_sz;

    const formats::HudSpriteAtlasEntry* bucket0_spr   = hud.find_hud_sprite("bucket0");
    const formats::HudSpriteAtlasEntry* selection_spr = hud.find_hud_sprite("selection");

    for (std::size_t b = 0; b < 5u; ++b) {
        const auto& items = state.weapon_buckets[b];
        const bool is_act = (static_cast<int>(b) == display_bucket);
        const bool has_any = !items.empty();

        const std::string bucket_spr_name = "bucket" + std::to_string(b + 1u);
        const formats::HudSpriteAtlasEntry* bspr = hud.find_hud_sprite(bucket_spr_name);
        const f32 hdr_w = (bspr && bspr->width > 0)  ? snap_px(static_cast<f32>(bspr->width) * hs)  : default_bucket_sz;
        const f32 hdr_h = (bspr && bspr->height > 0) ? snap_px(static_cast<f32>(bspr->height) * hs) : default_bucket_sz;

        // 1. Bucket Header Square (`bucket1..5` at native 20x20, always left-aligned at `ix`)
        const f32 hdr_alpha = (is_act ? 0.98f : 0.78f) * fade_a;
        if (bspr && bspr->width > 0 && bspr->height > 0) {
            hud.draw_textured_rect(
                HudTexSlot::HudSprites,
                ix, sy, hdr_w, hdr_h,
                bspr->u0, bspr->v0, bspr->u1, bspr->v1,
                amb_r, amb_g, amb_b, hdr_alpha,
                bspr->additive
            );
        } else {
            hud.draw_rect(ix, sy, hdr_w, hdr_h, amb_r, amb_g, amb_b, (is_act ? 0.38f : 0.26f) * fade_a);
            const std::string num_s = std::to_string(b + 1u);
            const f32 nts = 0.62f * hs;
            const f32 ntw = hud.measure_text(num_s, nts);
            hud.draw_text(ix + hdr_w - ntw - 2.0f * hs, sy + hdr_h - 14.0f * nts - 1.0f * hs,
                          nts, num_s, amb_r, amb_g, amb_b, hdr_alpha);
        }

        f32 col_w = hdr_w;

        if (!is_act) {
            // 2a. Collapsed column: stack native 20x20 `bucket0` amber slot squares directly under header.
            f32 py = sy + hdr_h + gap;
            const f32 pip_w = (bucket0_spr && bucket0_spr->width > 0)
                ? snap_px(static_cast<f32>(bucket0_spr->width) * hs) : hdr_w;
            const f32 pip_h = (bucket0_spr && bucket0_spr->height > 0)
                ? snap_px(static_cast<f32>(bucket0_spr->height) * hs) : hdr_h;

            for (const auto& item : items) {
                const f32 pr = item.out_of_ammo ? red_r : amb_r;
                const f32 pg = item.out_of_ammo ? red_g : amb_g;
                const f32 pb = item.out_of_ammo ? red_b : amb_b;
                if (bucket0_spr && bucket0_spr->width > 0 && bucket0_spr->height > 0) {
                    hud.draw_textured_rect(
                        HudTexSlot::HudSprites,
                        ix, py, pip_w, pip_h,
                        bucket0_spr->u0, bucket0_spr->v0, bucket0_spr->u1, bucket0_spr->v1,
                        pr, pg, pb, 0.78f * fade_a,
                        bucket0_spr->additive
                    );
                } else {
                    hud.draw_rect(ix, py, pip_w, pip_h, pr, pg, pb, 0.34f * fade_a);
                }
                py += pip_h + gap;
            }
            bottom_y = std::max(bottom_y, py);
        } else if (has_any) {
            // 2b. Expanded column: stack native 170x45 weapon silhouettes with additive `selection` brackets
            // and HLSDK two-part green + translucent-amber top-left ammo reserve bars.
            col_w = default_card_w;
            f32 card_y = sy + hdr_h + gap;

            for (std::size_t ii = 0; ii < items.size(); ++ii) {
                const auto& item = items[ii];
                const bool hi = state.weapon_bucket_preview_open
                    ? (static_cast<int>(ii) == state.preview_weapon_item)
                    : item.active;

                const bool empty = item.out_of_ammo;
                const f32 wr = empty ? red_r : amb_r;
                const f32 wg = empty ? red_g : amb_g;
                const f32 wb = empty ? red_b : amb_b;
                const f32 wa = (hi ? 1.00f : 0.54f) * fade_a;

                const formats::HudSpriteAtlasEntry* wspr = lookup_weapon_card_sprite(hud, item.sprite, hi);
                const f32 card_w = (wspr && wspr->width > 0)
                    ? snap_px(static_cast<f32>(wspr->width) * hs) : default_card_w;
                const f32 card_h = (wspr && wspr->height > 0)
                    ? snap_px(static_cast<f32>(wspr->height) * hs) : default_card_h;
                col_w = std::max(col_w, card_w);

                if (wspr && wspr->width > 0 && wspr->height > 0) {
                    hud.draw_textured_rect(
                        HudTexSlot::HudSprites,
                        ix, card_y, card_w, card_h,
                        wspr->u0, wspr->v0, wspr->u1, wspr->v1,
                        wr, wg, wb, wa,
                        wspr->additive
                    );
                } else {
                    // Synthetic fallback when no .spr files are mounted
                    hud.draw_rect(ix, card_y, card_w, card_h, wr, wg, wb, (hi ? 0.24f : 0.14f) * fade_a);
                    const f32 ts = 0.68f * hs;
                    const std::string lbl = hud.clip_text(item.label, card_w - 16.0f * hs, ts);
                    const f32 lw = hud.measure_text(lbl, ts);
                    hud.draw_text(ix + (card_w - lw) * 0.5f, card_y + (card_h - 15.0f * ts) * 0.5f,
                                  ts, lbl, wr, wg, wb, wa);
                }

                // Overlay `selection` corner-bracket frame 1:1 on highlighted weapon
                if (hi) {
                    if (selection_spr && selection_spr->width > 0 && selection_spr->height > 0) {
                        hud.draw_textured_rect(
                            HudTexSlot::HudSprites,
                            ix, card_y, card_w, card_h,
                            selection_spr->u0, selection_spr->v0, selection_spr->u1, selection_spr->v1,
                            amb_r, amb_g, amb_b, 0.98f * fade_a,
                            selection_spr->additive
                        );
                    } else if (!hud.has_hud_sprites()) {
                        const f32 brk = snap_px(6.0f * hs);
                        const f32 thk = std::max(1.0f, snap_px(1.5f * hs));
                        hud.draw_rect(ix, card_y, brk, thk, amb_r, amb_g, amb_b, 0.96f * fade_a);
                        hud.draw_rect(ix, card_y, thk, brk, amb_r, amb_g, amb_b, 0.96f * fade_a);
                        hud.draw_rect(ix + card_w - brk, card_y, brk, thk, amb_r, amb_g, amb_b, 0.96f * fade_a);
                        hud.draw_rect(ix + card_w - thk, card_y, thk, brk, amb_r, amb_g, amb_b, 0.96f * fade_a);
                        hud.draw_rect(ix, card_y + card_h - thk, brk, thk, amb_r, amb_g, amb_b, 0.96f * fade_a);
                        hud.draw_rect(ix, card_y + card_h - brk, thk, brk, amb_r, amb_g, amb_b, 0.96f * fade_a);
                        hud.draw_rect(ix + card_w - brk, card_y + card_h - thk, brk, thk, amb_r, amb_g, amb_b, 0.96f * fade_a);
                        hud.draw_rect(ix + card_w - thk, card_y + card_h - brk, thk, brk, amb_r, amb_g, amb_b, 0.96f * fade_a);
                    }
                }

                // Inline HLSDK `DrawAmmoBar` at (x + 10, y + 2), 20x4 (primary + optional secondary at x + 35)
                const std::string spr_low = to_lower_ascii(item.sprite);
                if (item.ammo_ratio >= 0.0f && !weapon_has_no_ammo_bar(spr_low)) {
                    const f32 bar_w = 20.0f * hs;
                    const f32 bar_h = 4.0f * hs;
                    const f32 bar_x = ix + 10.0f * hs;
                    const f32 bar_y = card_y + 2.0f * hs;
                    const f32 bar_a = (hi ? 1.0f : 0.78f) * fade_a;
                    draw_goldsrc_ammo_bar(hud, bar_x, bar_y, bar_w, bar_h, item.ammo_ratio,
                                          amb_r, amb_g, amb_b, bar_a);
                    if (item.secondary_ammo_ratio >= 0.0f) {
                        draw_goldsrc_ammo_bar(hud, bar_x + bar_w + 5.0f * hs, bar_y, bar_w, bar_h,
                                              item.secondary_ammo_ratio, amb_r, amb_g, amb_b, bar_a);
                    }
                }

                card_y += card_h + gap;
            }
            bottom_y = std::max(bottom_y, card_y);
        }

        ix += col_w + gap;
    }

    return bottom_y;
}

} // namespace gsr::ui
