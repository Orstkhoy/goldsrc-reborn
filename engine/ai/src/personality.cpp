#include "gsr/ai/personality.hpp"

#include <algorithm>

namespace gsr::ai {

namespace {

inline u32 xorshift32(u32& state) noexcept {
    u32 x = (state == 0u) ? 0x9E3779B9u : state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
}

inline f32 rand_unit(u32& state) noexcept {
    return static_cast<f32>(xorshift32(state) & 0x00FFFFFFu) / static_cast<f32>(0x01000000u);
}

inline f32 lerp_range(f32 lo, f32 hi, u32& state) noexcept {
    return lo + (hi - lo) * rand_unit(state);
}

} // namespace

DifficultyProfile build_difficulty_profile(BotDifficulty tier) noexcept {
    DifficultyProfile p{};
    p.tier = tier;
    switch (tier) {
        case BotDifficulty::Easy:
            p.fov_deg = 90.0f;
            p.base_reaction_min_s = 0.42f;
            p.base_reaction_max_s = 0.58f;
            p.max_turn_speed_min_dps = 220.0f;
            p.max_turn_speed_max_dps = 260.0f;
            p.tracking_lag_min_s = 0.130f;
            p.tracking_lag_max_s = 0.160f;
            p.micro_sway_min_deg = 1.30f;
            p.micro_sway_max_deg = 1.60f;
            p.burst_min = 6;
            p.burst_max = 10;
            p.head_aim_prob = 0.10f;
            p.counter_strafe_prob = 0.20f;
            p.spring_omega = 7.0f;
            p.spring_zeta = 0.84f;
            p.hearing_multiplier = 0.82f;
            p.recoil_comp_gain = 0.25f;
            break;
        case BotDifficulty::Normal:
            p.fov_deg = 102.0f;
            p.base_reaction_min_s = 0.32f;
            p.base_reaction_max_s = 0.42f;
            p.max_turn_speed_min_dps = 300.0f;
            p.max_turn_speed_max_dps = 350.0f;
            p.tracking_lag_min_s = 0.105f;
            p.tracking_lag_max_s = 0.130f;
            p.micro_sway_min_deg = 0.80f;
            p.micro_sway_max_deg = 1.10f;
            p.burst_min = 4;
            p.burst_max = 7;
            p.head_aim_prob = 0.28f;
            p.counter_strafe_prob = 0.45f;
            p.spring_omega = 10.5f;
            p.spring_zeta = 0.88f;
            p.hearing_multiplier = 1.00f;
            p.recoil_comp_gain = 0.52f;
            break;
        case BotDifficulty::Hard:
            p.fov_deg = 114.0f;
            p.base_reaction_min_s = 0.24f;
            p.base_reaction_max_s = 0.31f;
            p.max_turn_speed_min_dps = 390.0f;
            p.max_turn_speed_max_dps = 440.0f;
            p.tracking_lag_min_s = 0.080f;
            p.tracking_lag_max_s = 0.105f;
            p.micro_sway_min_deg = 0.45f;
            p.micro_sway_max_deg = 0.65f;
            p.burst_min = 3;
            p.burst_max = 5;
            p.head_aim_prob = 0.52f;
            p.counter_strafe_prob = 0.75f;
            p.spring_omega = 14.0f;
            p.spring_zeta = 0.93f;
            p.hearing_multiplier = 1.12f;
            p.recoil_comp_gain = 0.74f;
            break;
        case BotDifficulty::Expert:
            p.fov_deg = 125.0f;
            p.base_reaction_min_s = 0.18f;
            p.base_reaction_max_s = 0.23f;
            p.max_turn_speed_min_dps = 480.0f;
            p.max_turn_speed_max_dps = 540.0f;
            p.tracking_lag_min_s = 0.060f;
            p.tracking_lag_max_s = 0.085f;
            p.micro_sway_min_deg = 0.25f;
            p.micro_sway_max_deg = 0.38f;
            p.burst_min = 2;
            p.burst_max = 4;
            p.head_aim_prob = 0.75f;
            p.counter_strafe_prob = 0.95f;
            p.spring_omega = 17.5f;
            p.spring_zeta = 0.96f;
            p.hearing_multiplier = 1.22f;
            p.recoil_comp_gain = 0.90f;
            break;
    }
    return p;
}

BotPersonality generate_personality(BotDifficulty tier, u32 seed) noexcept {
    const DifficultyProfile prof = build_difficulty_profile(tier);
    u32 rng = seed ^ 0xA5A55A5Au;

    BotPersonality out{};
    out.difficulty = tier;
    out.aggression = lerp_range(0.20f, 0.88f, rng);
    out.teamwork = lerp_range(0.35f, 0.92f, rng);
    // ~25% personality eco-disrespect (YAPB/PODBot feel)
    out.eco_discipline = lerp_range(0.55f, 0.95f, rng);
    out.reaction_s = lerp_range(prof.base_reaction_min_s, prof.base_reaction_max_s, rng);
    out.max_turn_dps = lerp_range(prof.max_turn_speed_min_dps, prof.max_turn_speed_max_dps, rng);
    out.tracking_lag_s = lerp_range(prof.tracking_lag_min_s, prof.tracking_lag_max_s, rng);
    out.micro_sway_deg = lerp_range(prof.micro_sway_min_deg, prof.micro_sway_max_deg, rng);
    out.head_aim_prob = prof.head_aim_prob;
    out.counter_strafe_prob = prof.counter_strafe_prob;
    out.spring_omega = prof.spring_omega;
    out.spring_zeta = prof.spring_zeta;
    out.hearing_multiplier = prof.hearing_multiplier;
    out.recoil_comp_gain = prof.recoil_comp_gain;

    const i32 span = std::max(1, prof.burst_max - prof.burst_min + 1);
    out.burst_rounds = prof.burst_min + static_cast<i32>(xorshift32(rng) % static_cast<u32>(span));

    const f32 wroll = rand_unit(rng);
    if (wroll < 0.60f) {
        out.preferred_weapon = WeaponClass::SmgRifle;
    } else if (wroll < 0.80f) {
        out.preferred_weapon = WeaponClass::Sniper;
    } else if (wroll < 0.92f) {
        out.preferred_weapon = WeaponClass::Shotgun;
    } else {
        out.preferred_weapon = WeaponClass::Pistol;
    }
    out.morale = 0;
    return out;
}

void adjust_morale(BotPersonality& p, i32 delta) noexcept {
    const i32 next = std::clamp(static_cast<i32>(p.morale) + delta, -3, 3);
    p.morale = static_cast<i8>(next);
}

f32 effective_aggression(const BotPersonality& p) noexcept {
    return std::clamp(p.aggression + static_cast<f32>(p.morale) * 0.08f, 0.05f, 0.98f);
}

} // namespace gsr::ai
