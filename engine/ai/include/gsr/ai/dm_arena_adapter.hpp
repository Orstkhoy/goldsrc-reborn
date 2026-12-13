#pragma once

#include "gsr/ai/personality.hpp"
#include "gsr/ai/squad_blackboard.hpp"
#include "gsr/ai/utility_ai.hpp"
#include "gsr/ai/world_view.hpp"
#include "gsr/core/types.hpp"

#include <span>
#include <string>
#include <string_view>

namespace gsr::ai {

// HL1 Deathmatch arena utility action IDs.
enum class DmActionId : u16 {
    Idle = 0,
    HuntBountyLeader = 1,
    EngageTarget = 2,
    SeekHealthArmor = 3,
    SeekPowerWeapon = 4,
    ShelterFromHazard = 5,
    FightingRetreat = 6,
    RoamArena = 7
};

// Output of the two-tier (LTG / opportunistic NBG) HL1 DM item router.
struct DmPickupChoice {
    i32 entity_id = -1;
    Vec3 origin_g{};
    f32 utility_score = 0.0f;
    bool is_opportunistic_nbg = false;
};

// Output of the decoupled HL1 DM arena combat movement solver.
struct DmCombatMoveOutput {
    f32 forward_move = 0.0f; // -1..+1
    f32 side_move = 0.0f;    // -1..+1
    bool jump = false;
    bool retreating = false;
};

// Two-tier utility item router:
// U(i) = (W_need * M_map) / (max(T_travel, 0.5f) + T_channel)
// Applies sharp HEV armor (< 20) and HP (< 45) priority spikes, a 3.0s channeling
// penalty for wall chargers (func_healthcharger / func_recharge), and gates wall
// chargers to 0.0 utility while under fire.
[[nodiscard]] DmPickupChoice select_dm_pickup(
    Vec3 self_pos_g,
    f32 health,
    f32 armor,
    bool under_fire,
    std::span<const PickupView> pickups,
    std::span<const i32> avoid_entity_ids = {},
    f32 bot_speed = 270.0f
) noexcept;

// Decoupled arena combat mover with per-weapon ideal range bands, randomized
// 0.4-1.2s circle-strafe reversals, 3-ray wall & downward ledge probes,
// reactive perpendicular projectile dodging within 600u, and fighting retreat
// when effective HP (health + 1.5 * armor) drops below 40.
[[nodiscard]] DmCombatMoveOutput compute_dm_combat_move(
    const IAIWorldView& world,
    Vec3 self_pos_g,
    f32 self_yaw_deg,
    Vec3 target_pos_g,
    f32 health,
    f32 armor,
    WeaponClass weapon_class,
    f32& strafe_dir,
    f32& strafe_timer_s,
    f32 dt_s,
    u32& rng_state,
    bool incoming_projectile_near = false,
    Vec3 incoming_proj_vel_g = {}
) noexcept;

// Static HL1 DM utility action table including crossfire bunker shelter override
// (InterruptBits::kHazardShelter) and anti-snowball bounty coalition focus
// (InterruptBits::kBountyActivated).
[[nodiscard]] std::span<const UtilityActionDef> dm_arena_actions() noexcept;

// Finds the nearest active shelter volume center (e.g., crossfire airstrike bunker).
// Returns false if no active shelter volume is present.
[[nodiscard]] bool find_active_shelter_goal(
    std::span<const HazardVolume> hazards,
    Vec3 self_pos_g,
    Vec3& out_shelter_pos_g
) noexcept;

// Formats a concise HL1 DM arena bounty coalition callout for the dominant leader.
[[nodiscard]] std::string format_bounty_callout(
    std::string_view leader_name,
    i32 frags
);

} // namespace gsr::ai
