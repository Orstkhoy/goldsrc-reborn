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
            p.fov_deg = 84.0f;
            p.base_reaction_min_s = 0.85f;
            p.base_reaction_max_s = 1.20f;
            p.max_turn_speed_min_dps = 125.0f;
            p.max_turn_speed_max_dps = 165.0f;
            p.tracking_lag_min_s = 0.230f;
            p.tracking_lag_max_s = 0.300f;
            p.micro_sway_min_deg = 2.50f;
            p.micro_sway_max_deg = 3.30f;
            p.burst_min = 2;
            p.burst_max = 4;
            p.head_aim_prob = 0.03f;
            p.counter_strafe_prob = 0.10f;
            p.spring_omega = 4.8f;
            p.spring_zeta = 0.82f;
            p.hearing_multiplier = 0.65f;
            p.recoil_comp_gain = 0.12f;
            break;
        case BotDifficulty::Normal:
            p.fov_deg = 100.0f;
            p.base_reaction_min_s = 0.48f;
            p.base_reaction_max_s = 0.68f;
            p.max_turn_speed_min_dps = 215.0f;
            p.max_turn_speed_max_dps = 270.0f;
            p.tracking_lag_min_s = 0.145f;
            p.tracking_lag_max_s = 0.195f;
            p.micro_sway_min_deg = 1.35f;
            p.micro_sway_max_deg = 1.85f;
            p.burst_min = 3;
            p.burst_max = 6;
            p.head_aim_prob = 0.14f;
            p.counter_strafe_prob = 0.42f;
            p.spring_omega = 8.2f;
            p.spring_zeta = 0.87f;
            p.hearing_multiplier = 0.95f;
            p.recoil_comp_gain = 0.42f;
            break;
        case BotDifficulty::Hard:
            p.fov_deg = 114.0f;
            p.base_reaction_min_s = 0.26f;
            p.base_reaction_max_s = 0.38f;
            p.max_turn_speed_min_dps = 335.0f;
            p.max_turn_speed_max_dps = 405.0f;
            p.tracking_lag_min_s = 0.085f;
            p.tracking_lag_max_s = 0.125f;
            p.micro_sway_min_deg = 0.62f;
            p.micro_sway_max_deg = 0.92f;
            p.burst_min = 3;
            p.burst_max = 5;
            p.head_aim_prob = 0.34f;
            p.counter_strafe_prob = 0.75f;
            p.spring_omega = 12.8f;
            p.spring_zeta = 0.93f;
            p.hearing_multiplier = 1.12f;
            p.recoil_comp_gain = 0.70f;
            break;
        case BotDifficulty::Expert:
            p.fov_deg = 125.0f;
            p.base_reaction_min_s = 0.16f;
            p.base_reaction_max_s = 0.23f;
            p.max_turn_speed_min_dps = 470.0f;
            p.max_turn_speed_max_dps = 540.0f;
            p.tracking_lag_min_s = 0.055f;
            p.tracking_lag_max_s = 0.085f;
            p.micro_sway_min_deg = 0.25f;
            p.micro_sway_max_deg = 0.42f;
            p.burst_min = 2;
            p.burst_max = 4;
            p.head_aim_prob = 0.58f;
            p.counter_strafe_prob = 0.95f;
            p.spring_omega = 17.2f;
            p.spring_zeta = 0.96f;
            p.hearing_multiplier = 1.22f;
            p.recoil_comp_gain = 0.88f;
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
