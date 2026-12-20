#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/vgui_resources.hpp"
#include "gsr/ui/hud_renderer.hpp"

#include <string_view>
#include <vector>

namespace gsr::ui {

// Parses a GoldSrc `sprites/weapon_<name>.txt` definition file into prefixed
// HudSpriteRect entries (`<weapon_classname>_<entry>`, e.g. `weapon_9mmar_crosshair`,
// `weapon_9mmar_weapon`, `weapon_9mmar_weapon_s`, `weapon_9mmar_ammo`, `weapon_9mmar_ammo2`).
[[nodiscard]] std::vector<formats::HudSpriteRect> parse_weapon_hud_sprite_defs(
    std::string_view weapon_classname,
    std::string_view weapon_txt
);

// Returns true for Half-Life 1 states/weapons that intentionally have NO crosshair
// (empty hands, crowbar, hand grenade, satchel, tripmine, snark).
[[nodiscard]] bool hl1_weapon_intentionally_no_crosshair(
    std::string_view weapon_classname_or_name
) noexcept;

// Draws the authentic Half-Life 1 per-weapon crosshair from `sprites/crosshairs.spr`
// (parsed from `sprites/weapon_*.txt`). Draws nothing for melee/throwables/empty hands.
void draw_hl1_crosshair(
    HudRenderer& hud,
    const HudStatusState& state,
    f32 ui_s,
    f32 amb_r,
    f32 amb_g,
    f32 amb_b
);

// Draws the authentic Half-Life 1 `640hud1..7.spr` 5-bucket weapon selection UI
// (bucket1..5 headers, collapsed bucket0 slot pips, expanded weapon/weapon_s silhouettes,
// additive `selection` corner-bracket frame, and inline green primary/secondary ammo bars).
// Returns the bottom Y coordinate of the rendered weapon bucket UI.
[[nodiscard]] f32 draw_hl1_weapon_buckets(
    HudRenderer& hud,
    const HudStatusState& state,
    f32 ui_s,
    f32 amb_r,
    f32 amb_g,
    f32 amb_b,
    f32 red_r,
    f32 red_g,
    f32 red_b
);

} // namespace gsr::ui
