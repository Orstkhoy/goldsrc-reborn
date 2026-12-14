#pragma once

#include "gsr/ai/personality.hpp"
#include "gsr/ai/squad_blackboard.hpp"
#include "gsr/ai/utility_ai.hpp"
#include "gsr/ai/world_view.hpp"
#include "gsr/core/types.hpp"

#include <array>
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

// HL1 DM item respawn timer tracking (Gauss, Gluon, RPG, 100-armor, Medkit).
enum class DmItemCategory : u8 {
    Medkit = 0,
    Armor100,
    Gauss,
    Gluon,
    Rpg,
    OtherPowerWeapon
};

struct DmTrackedItem {
    i32 entity_id = -1;
    DmItemCategory category = DmItemCategory::Medkit;
    Vec3 origin_g{};
    f32 respawn_duration_s = 20.0f;
    f32 next_available_s = 0.0f;
    bool available = true;
    bool active = false;
};

class DmItemTimerTracker {
public:
    static constexpr std::size_t kMaxTrackedItems = 32;

    void reset() noexcept;

    void record_pickup_taken(
        i32 entity_id,
        DmItemCategory category,
        Vec3 origin_g,
        f32 now_s,
        f32 respawn_s = -1.0f
    ) noexcept;

    void sync_from_pickups(std::span<const PickupView> pickups, f32 now_s) noexcept;

    [[nodiscard]] bool find_imminent_power_item(
        Vec3 self_pos_g,
        f32 now_s,
        f32 lookahead_s,
        DmTrackedItem& out_item
    ) const noexcept;

    [[nodiscard]] std::size_t tracked_count() const noexcept;

private:
    std::array<DmTrackedItem, kMaxTrackedItems> items_{};
};

// Crossfire airstrike HazardMonitor & bunker/blast-door button rush directive.
struct BunkerRushDirective {
    bool siren_active = false;
    bool should_rush_bunker = false;
    bool should_press_button = false;
    Vec3 target_pos_g{};
};

class HazardMonitor {
public:
    void reset() noexcept;

    void trigger_crossfire_siren(Vec3 bunker_pos_g, Vec3 blast_button_pos_g, f32 now_s, f32 duration_s = 14.0f) noexcept;
    void clear_siren() noexcept;

    [[nodiscard]] BunkerRushDirective evaluate_bunker_rush(
        std::span<const HazardVolume> hazards,
        Vec3 self_pos_g,
        bool inside_bunker,
        bool door_closed,
        f32 now_s
    ) const noexcept;

    [[nodiscard]] bool is_siren_active(std::span<const HazardVolume> hazards, f32 now_s) const noexcept;

private:
    bool siren_active_ = false;
    f32 siren_expire_s_ = -100.0f;
    Vec3 bunker_pos_g_{};
    Vec3 blast_button_pos_g_{};
};

// HL1 DM weapon_satchel chokepoint trap state & evaluation.
struct DmSatchelTrap {
    i32 owner_bot_id = -1;
    Vec3 pos_g{};
    i32 choke_node = -1;
    f32 placed_time_s = 0.0f;
    bool armed = false;
};

enum class DmSatchelAction : u8 {
    None = 0,
    PlaceTrap,
    DetonateTrap
};

[[nodiscard]] DmSatchelAction evaluate_satchel_trap(
    i32 bot_id,
    Vec3 bot_pos_g,
    bool has_satchel_weapon,
    i32 active_satchel_count,
    f32 dist_to_choke,
    std::span<const DmSatchelTrap> traps,
    std::span<const BotTargetView> enemies,
    f32 now_s
) noexcept;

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
