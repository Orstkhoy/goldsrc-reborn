#pragma once

#include "gsr/core/types.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace gsr::ai {

enum class ResponseCurveType : u8 {
    Linear = 0,
    Polynomial,
    Logistic,
    Step
};

struct ResponseCurve {
    ResponseCurveType type = ResponseCurveType::Linear;
    f32 m = 1.0f;  // Slope / steepness
    f32 k = 1.0f;  // Exponent / ceiling
    f32 b = 0.0f;  // Y-offset
    f32 c = 0.0f;  // X-offset / threshold

    [[nodiscard]] f32 evaluate(f32 x) const noexcept;
};

namespace InterruptBits {
inline constexpr u32 kNone            = 0u;
inline constexpr u32 kGrenadeIncoming = 1u << 0;
inline constexpr u32 kLethalDamage    = 1u << 1;
inline constexpr u32 kMeleeThreat     = 1u << 2;
inline constexpr u32 kTargetDead      = 1u << 3;
inline constexpr u32 kHazardShelter   = 1u << 4;
inline constexpr u32 kBountyActivated = 1u << 5;
} // namespace InterruptBits

struct BotConfidenceBreakdown {
    f32 vitals = 0.0f;         // -0.25..+0.25 (HP + HEV)
    f32 weapon = 0.0f;         // -0.22..+0.25 (weapon tier + ammo reserve)
    f32 allies = 0.0f;         // -0.25..+0.20 (outnumbered vs ally/coalition support)
    f32 terrain = 0.0f;        // -0.15..+0.15 (cover/high-ground vs exposure/danger)
    f32 momentum = 0.0f;       // -0.18..+0.15 (morale + recent damage panic)
    f32 total = 0.50f;         // Final clamped confidence [0.05..0.98]
    bool override_active = false;
};

struct UtilityContext {
    f32 now_s = 0.0f;
    f32 health_norm = 1.0f;
    f32 armor_norm = 0.0f;
    f32 ammo_norm = 1.0f;
    f32 threat_proximity = 0.0f;  // 0 = far/none, 1 = point-blank
    f32 threat_awareness = 0.0f;  // 0..1
    f32 objective_urgency = 0.0f; // 0..1 (C4 ticking, hostage, bunker siren)
    f32 pickup_utility = 0.0f;    // 0..1 (DM item routing score)
    f32 bounty_urgency = 0.0f;    // 0..1 (HL1 DM Bounty Coalition target priority)
    f32 aggression = 0.5f;
    f32 confidence = 0.5f;        // 0..1 (dynamic moment-to-moment tactical confidence)
    f32 weapon_need = 0.0f;       // 0..1 (higher when pistol/melee-only or low reserve ammo)
    u32 interrupts = InterruptBits::kNone;
};

using UtilityInputFn = f32 (*)(const UtilityContext&) noexcept;

struct UtilityConsideration {
    UtilityInputFn input_fn = nullptr;
    ResponseCurve curve{};
};

struct UtilityActionDef {
    static constexpr std::size_t kMaxConsiderations = 6;

    u16 action_id = 0;
    const char* name = "Idle";
    f32 weight = 1.0f;
    f32 min_commit_s = 0.35f;
    u32 interrupt_mask = InterruptBits::kGrenadeIncoming | InterruptBits::kLethalDamage;
    std::array<UtilityConsideration, kMaxConsiderations> considerations{};
    std::size_t consideration_count = 0;
};

struct UtilityDecision {
    u16 action_id = 0;
    const char* action_name = "Idle";
    f32 score = 0.0f;
    bool switched = false;
};

// Zero-allocation IAUS Utility AI engine with Dave Mark's compensation factor & 1.18x inertia.
class UtilityBrain {
public:
    static constexpr f32 kActiveInertia = 1.18f;

    void reset() noexcept;

    [[nodiscard]] UtilityDecision evaluate(
        const UtilityContext& ctx,
        std::span<const UtilityActionDef> actions
    ) noexcept;

    [[nodiscard]] static f32 score_action(
        const UtilityActionDef& action,
        const UtilityContext& ctx,
        f32 prune_floor = 0.0f
    ) noexcept;

    [[nodiscard]] u16 active_action_id() const noexcept { return active_action_id_; }
    [[nodiscard]] const char* active_action_name() const noexcept { return active_action_name_; }
    [[nodiscard]] f32 active_score() const noexcept { return active_score_; }

private:
    u16 active_action_id_ = 0;
    const char* active_action_name_ = "Idle";
    f32 active_score_ = 0.0f;
    f32 commit_until_s_ = -100.0f;
    bool has_active_ = false;
};

// Helper for multi-rate staggered ticking across 16-32 bots.
[[nodiscard]] inline bool is_staggered_tick_due(u32 frame_index, u32 bot_index, u32 stride) noexcept {
    if (stride <= 1u) return true;
    return (frame_index % stride) == (bot_index % stride);
}

} // namespace gsr::ai
