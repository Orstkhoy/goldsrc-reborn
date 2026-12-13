#pragma once

#include "gsr/core/types.hpp"

#include <cstdint>

namespace gsr::ai {

enum class BotDifficulty : u8 {
    Easy = 0,
    Normal = 1,
    Hard = 2,
    Expert = 3
};

enum class WeaponClass : u8 {
    Melee = 0,
    Pistol,
    Shotgun,
    SmgRifle,
    Sniper,
    Explosive
};

struct DifficultyProfile {
    BotDifficulty tier = BotDifficulty::Normal;
    f32 fov_deg = 102.0f;
    f32 base_reaction_min_s = 0.32f;
    f32 base_reaction_max_s = 0.42f;
    f32 max_turn_speed_min_dps = 300.0f;
    f32 max_turn_speed_max_dps = 350.0f;
    f32 tracking_lag_min_s = 0.105f;
    f32 tracking_lag_max_s = 0.130f;
    f32 micro_sway_min_deg = 0.8f;
    f32 micro_sway_max_deg = 1.1f;
    i32 burst_min = 4;
    i32 burst_max = 7;
    f32 head_aim_prob = 0.28f;
    f32 counter_strafe_prob = 0.45f;
    f32 spring_omega = 11.5f;   // rad/s
    f32 spring_zeta = 0.90f;    // damping ratio
    f32 hearing_multiplier = 1.0f;
    f32 recoil_comp_gain = 0.55f;
};

struct BotPersonality {
    BotDifficulty difficulty = BotDifficulty::Normal;
    f32 aggression = 0.5f;       // 0..1 (higher = pushes danger, flanks)
    f32 teamwork = 0.6f;         // 0..1 (higher = obeys squad slots & trades)
    f32 eco_discipline = 0.75f;  // 0..1 (~25% chance to force-buy on eco)
    f32 reaction_s = 0.35f;
    f32 max_turn_dps = 325.0f;
    f32 tracking_lag_s = 0.115f;
    f32 micro_sway_deg = 0.95f;
    f32 head_aim_prob = 0.28f;
    f32 counter_strafe_prob = 0.45f;
    f32 spring_omega = 11.5f;
    f32 spring_zeta = 0.90f;
    f32 hearing_multiplier = 1.0f;
    f32 recoil_comp_gain = 0.55f;
    i32 burst_rounds = 5;
    WeaponClass preferred_weapon = WeaponClass::SmgRifle;
    i8 morale = 0;               // -3..+3 (ZBot morale scale)
};

[[nodiscard]] DifficultyProfile build_difficulty_profile(BotDifficulty tier) noexcept;
[[nodiscard]] BotPersonality generate_personality(BotDifficulty tier, u32 seed) noexcept;
void adjust_morale(BotPersonality& p, i32 delta) noexcept;
[[nodiscard]] f32 effective_aggression(const BotPersonality& p) noexcept;

} // namespace gsr::ai
