#pragma once

#include "gsr/core/types.hpp"

#include <string_view>

namespace gsr::world {

// How far bullets of the Counter-Strike 1.6 guns fly off the crosshair. The numbers are those of the original game.
// A spread of 0.01 means at most 0.01 units to the side per unit of distance, half a degree.

// `fixed + scaled * inaccuracy`
struct StanceSpread {
    f32 fixed = 0.0f;
    f32 scaled = 0.0f;
};

struct CsSpreadStances {
    StanceSpread stand, duck, move, air;
};

struct CsSpreadRule {
    std::string_view classname;
    CsSpreadStances normal;
    CsSpreadStances special;       // Silencer on, or burst fire. Only read if `has_special`
    bool has_special = false;
    f32 move_speed = 0.0f;         // Faster than this counts as moving
    f32 creep_speed = 0.0f;        // AWP: even slow steps count...
    f32 creep_spread = 0.0f;       // ...with this spread
    StanceSpread unscoped{};       // Added without the scope

    // The inaccuracy of automatic guns grows with the shots of a spray: `shots ^ power / divisor + offset`
    f32 first_shot = 1.0f;
    f32 power = 0.0f;              // 0: does not grow with a spray
    f32 divisor = 1.0f;
    f32 offset = 0.0f;
    f32 worst = 1.0f;

    // Pistols and automatic sniper rifles lose accuracy when they shoot faster than `pause`, and regain it after that
    f32 pause = 0.0f;
    f32 per_second = 0.0f;         // 0: does not depend on the pause
    f32 best = 0.0f;               // Inaccuracy after a long pause. `worst` is the other end
    f32 after_shot = -1.0f;        // At least 0: every shot starts again from here, the last value does not count
};

[[nodiscard]] const CsSpreadRule* find_cs_spread_rule(std::string_view classname) noexcept;

// What the shots before did to the accuracy of the gun in the hand.
class CsAccuracy {
public:
    void reset(const CsSpreadRule* rule) noexcept;
    void step(bool trigger_held, f32 dt) noexcept;
    void shot(const CsSpreadRule& rule) noexcept;
    [[nodiscard]] f32 inaccuracy(const CsSpreadRule& rule) const noexcept;

private:
    [[nodiscard]] f32 after_pause(const CsSpreadRule& rule) const noexcept;

    int spray_shots_ = 0;
    f32 released_s_ = 0.0f;
    f32 since_shot_s_ = 1000.0f;
    f32 pistol_inaccuracy_ = 0.0f;
};

struct CsStance {
    f32 speed_ups = 0.0f;
    bool on_ground = true;
    bool crouching = false;
    bool special = false; // Silencer on, or burst fire
    bool scoped = false;
};

[[nodiscard]] f32 cs_spread(const CsSpreadRule& rule, const CsStance& stance, f32 inaccuracy) noexcept;

// Where one bullet goes, in units of the spread. Like in both original games, most bullets go near the middle.
[[nodiscard]] Vec2 next_bullet_offset(u32& rng) noexcept;

} // namespace gsr::world
