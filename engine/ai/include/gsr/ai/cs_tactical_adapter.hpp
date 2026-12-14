#pragma once

#include "gsr/ai/human_motor.hpp"
#include "gsr/ai/nav_graph.hpp"
#include "gsr/ai/personality.hpp"
#include "gsr/ai/squad_blackboard.hpp"
#include "gsr/ai/utility_ai.hpp"
#include "gsr/ai/world_view.hpp"
#include "gsr/core/types.hpp"

#include <cstdint>
#include <span>

namespace gsr::ai {

// CS 1.6 team identifiers matching GoldSrc Reborn match rules.
inline constexpr u8 kCsTeamTerrorist = 1u;
inline constexpr u8 kCsTeamCounterTerrorist = 2u;

enum class CsBuyMode : u8 {
    FullBuy = 0,
    Eco,
    ForceBuy
};

struct CsBuyPlan {
    const char* weapon_classname = nullptr;
    const char* weapon_name = nullptr;
    const char* weapon_worldmodel = nullptr;
    i32 total_cost = 0;
    bool buy_armor = false;
    bool buy_helmet = false;
    bool buy_defuse_kit = false;
    bool buy_he = false;
    bool buy_flash = false;
    bool buy_smoke = false;
    bool buy_prim_ammo = false;
    bool buy_sec_ammo = false;
    CsBuyMode mode = CsBuyMode::Eco;
};

// Team-aware CS 1.6 economy planner (zero heap allocations).
// Priority order: Vest/Helm -> Primary Weapon -> Primary Ammo -> 2-3 CT Defuse Kits
// -> HE/Flash/Smoke -> Secondary (Deagle) + Secondary Ammo.
[[nodiscard]] CsBuyPlan plan_cs_buy(
    u8 team,
    i32 money,
    i32 team_avg_money,
    i32 round_loss_streak,
    bool existing_has_primary,
    bool existing_has_armor,
    bool existing_has_helmet,
    bool existing_has_defuse_kit,
    i32 team_defuse_kit_count,
    bool knives_only,
    bool pistols_only,
    const BotPersonality& personality,
    u32& rng_state,
    bool existing_has_he = false,
    bool existing_has_flash = false,
    bool existing_has_smoke = false
) noexcept;

// CS 1.6 tactical Utility AI action identifiers.
enum class CsActionId : u16 {
    Idle = 0,
    EngageEnemy,
    TradeTeammate,
    FlankEnemy,
    GrenadeFlush,
    ObjectivePlantDefuse,
    EscortHostage,
    InvestigateSound,
    RetreatFlashed,
    AdvanceObjective
};

// Returns the static, zero-allocation CS 1.6 Utility AI action table.
// UtilityContext field conventions for CS 1.6:
//   - threat_awareness:  spotted/heard enemy certainty (0..1)
//   - threat_proximity:  closeness to primary threat (0 = far, 1 = point-blank)
//   - objective_urgency: C4 plant/defuse urgency (0..1)
//   - pickup_utility:    hostage escort / dropped C4 opportunity (0..1)
//   - bounty_urgency:    teammate trade-window urgency (0..1)
//   - interrupts:        kGrenadeIncoming / kHazardShelter trigger RetreatFlashed
[[nodiscard]] std::span<const UtilityActionDef> cs_tactical_actions() noexcept;

enum class CsFireMode : u8 {
    Hold = 0,
    Tap,
    Burst,
    Spray,
    BlindSuppress
};

struct CsFireDecision {
    bool should_fire = false;
    bool should_counter_strafe = false;
    bool blind_retreat = false;
    bool burst_pause = false;
    i32 recommended_burst_rounds = 1;
    CsFireMode fire_mode = CsFireMode::Hold;
};

// Distance-banded CS 1.6 fire discipline:
//   - Close (< 350u):    spray
//   - Mid (350-900u):    3-5 round bursts (scaled by personality.burst_rounds)
//   - Long (> 900u):     1-2 round taps
// Enforces HumanMotor::counter_strafe_ready() for rifles/snipers and retreat+suppress when flashed.
[[nodiscard]] CsFireDecision evaluate_cs_fire_discipline(
    f32 dist_to_target,
    f32 aim_error_deg,
    Vec3 self_vel_g,
    WeaponClass weapon_class,
    const BotPersonality& personality,
    bool reaction_ready,
    bool in_fovea,
    f32 blind_timer,
    i32 burst_shots_fired
) noexcept;

// CS 1.6 utility lineup & throw planner (Pop-flash LKP/choke, Smoke high-exposure sniper lanes, HE-flush LKP).
enum class CsUtilityKind : u8 {
    None = 0,
    PopFlash,
    SmokeLane,
    HeFlush
};

struct CsUtilityDecision {
    CsUtilityKind kind = CsUtilityKind::None;
    Vec3 aim_dir_g{};
    Vec3 target_pos_g{};
    bool should_throw = false;
};

[[nodiscard]] f32 compute_lane_exposure_score(const NavNode& node) noexcept;

[[nodiscard]] CsUtilityDecision plan_cs_utility_throw(
    Vec3 self_eye_g,
    Vec3 target_pos_g,
    f32 dist_to_target,
    bool has_he,
    bool has_flash,
    bool has_smoke,
    bool angle_punished,
    f32 lane_exposure_score,
    bool enemy_stationary_or_lkp,
    bool path_clear
) noexcept;

// CS 1.6 clutch mindgame: fake-defuse vs. stick-defuse vs. abort/save.
enum class CsDefusePlan : u8 {
    AbortNoTime = 0,
    StickDefuse,
    FakeDefuse
};

struct CsDefuseDecision {
    CsDefusePlan plan = CsDefusePlan::StickDefuse;
    f32 fake_duration_s = 0.0f;
    bool should_tap_and_hold = false;
};

[[nodiscard]] CsDefuseDecision evaluate_cs_defuse_mindgame(
    f32 c4_timer_s,
    bool has_defuse_kit,
    i32 alive_enemies,
    i32 alive_teammates,
    bool enemy_nearby,
    f32 time_since_fake_s,
    u32& rng_state
) noexcept;

// Returns true when eco_discipline deems retake/clutch unwinnable and bot should save weapon.
[[nodiscard]] bool should_save_weapon(
    u8 team,
    bool c4_planted,
    f32 c4_timer_s,
    bool has_defuse_kit,
    f32 dist_to_c4,
    i32 alive_teammates,
    i32 alive_enemies,
    bool has_valuable_weapon,
    const BotPersonality& personality
) noexcept;

// Maps squad BarkEvent values to authentic CS 1.6 tactical radio callouts.
[[nodiscard]] const char* map_cs_bark_text(BarkEvent evt) noexcept;

} // namespace gsr::ai
