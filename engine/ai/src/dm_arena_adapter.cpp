#include "gsr/ai/dm_arena_adapter.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace gsr::ai {

namespace {

inline constexpr f32 kChargerChannelTimeS = 3.0f;
inline constexpr f32 kMinTravelTimeS = 0.5f;
inline constexpr f32 kOpportunisticNbgMaxDist = 240.0f;
inline constexpr f32 kArmorBreakpoint = 20.0f;
inline constexpr f32 kHealthSpikeThreshold = 45.0f;
inline constexpr f32 kFightingRetreatEffectiveHp = 40.0f;
inline constexpr f32 kStrafeReverseMinS = 0.4f;
inline constexpr f32 kStrafeReverseMaxS = 1.2f;
inline constexpr f32 kWallProbeDist = 48.0f;
inline constexpr f32 kLedgeProbeUpOffset = 8.0f;
inline constexpr f32 kMaxSafeDropHeight = 96.0f;

inline f32 dist3d(Vec3 a, Vec3 b) noexcept {
    const f32 dx = a.x - b.x;
    const f32 dy = a.y - b.y;
    const f32 dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

inline f32 dist3d_sq(Vec3 a, Vec3 b) noexcept {
    const f32 dx = a.x - b.x;
    const f32 dy = a.y - b.y;
    const f32 dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

inline f32 rand_unit(u32& state) noexcept {
    u32 x = (state == 0u) ? 0x6D2B79F5u : state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return static_cast<f32>(x & 0x00FFFFFFu) / static_cast<f32>(0x00FFFFFFu);
}

inline bool is_avoided_entity(i32 entity_id, std::span<const i32> avoid_entity_ids) noexcept {
    for (const i32 id : avoid_entity_ids) {
        if (id == entity_id) {
            return true;
        }
    }
    return false;
}

struct RangeBand {
    f32 min_u = 0.0f;
    f32 max_u = 64.0f;
};

inline RangeBand weapon_range_band(WeaponClass wclass) noexcept {
    switch (wclass) {
        case WeaponClass::Melee:
            return {0.0f, 64.0f};
        case WeaponClass::Shotgun:
            return {80.0f, 280.0f};
        case WeaponClass::SmgRifle:
            return {250.0f, 650.0f};
        case WeaponClass::Explosive:
            return {400.0f, 1100.0f};
        case WeaponClass::Sniper:
        case WeaponClass::Pistol:
            return {500.0f, 1600.0f};
    }
    return {250.0f, 650.0f};
}

inline bool is_direction_safe(
    const IAIWorldView& world,
    Vec3 self_pos_g,
    Vec3 dir_xy,
    f32 probe_dist,
    bool check_ledge
) noexcept {
    const Vec3 probe_end = {
        self_pos_g.x + dir_xy.x * probe_dist,
        self_pos_g.y + dir_xy.y * probe_dist,
        self_pos_g.z
    };

    const RayTraceResult wall = world.trace_hull(self_pos_g, probe_end, false);
    if (wall.start_solid || (wall.hit && wall.fraction < 0.75f)) {
        return false;
    }

    if (check_ledge) {
        const Vec3 ledge_start = {probe_end.x, probe_end.y, self_pos_g.z + kLedgeProbeUpOffset};
        const Vec3 ledge_end = {probe_end.x, probe_end.y, self_pos_g.z - kMaxSafeDropHeight};
        const RayTraceResult ground = world.trace_line(ledge_start, ledge_end, -1);
        if (!ground.hit) {
            return false;
        }
    }

    return true;
}

// Utility AI input functions (zero allocation, noexcept).
f32 input_constant_one(const UtilityContext&) noexcept {
    return 1.0f;
}

f32 input_low_threat(const UtilityContext& ctx) noexcept {
    return std::clamp(1.0f - ctx.threat_awareness, 0.0f, 1.0f);
}

f32 input_threat_awareness(const UtilityContext& ctx) noexcept {
    return std::clamp(ctx.threat_awareness, 0.0f, 1.0f);
}

f32 input_active_threat(const UtilityContext& ctx) noexcept {
    return std::clamp(std::max(ctx.threat_awareness, ctx.threat_proximity), 0.0f, 1.0f);
}

f32 input_hazard_shelter(const UtilityContext& ctx) noexcept {
    if ((ctx.interrupts & InterruptBits::kHazardShelter) != 0u) {
        return 1.0f;
    }
    return std::clamp(ctx.objective_urgency, 0.0f, 1.0f);
}

f32 input_bounty_urgency(const UtilityContext& ctx) noexcept {
    if ((ctx.interrupts & InterruptBits::kBountyActivated) != 0u) {
        return std::max(std::clamp(ctx.bounty_urgency, 0.0f, 1.0f), 0.95f);
    }
    return std::clamp(ctx.bounty_urgency, 0.0f, 1.0f);
}

f32 input_combat_readiness(const UtilityContext& ctx) noexcept {
    const f32 ehp = (ctx.health_norm * 100.0f) + (1.5f * ctx.armor_norm * 100.0f);
    return std::clamp(ehp / 100.0f, 0.0f, 1.0f);
}

f32 input_low_effective_hp(const UtilityContext& ctx) noexcept {
    const f32 ehp = (ctx.health_norm * 100.0f) + (1.5f * ctx.armor_norm * 100.0f);
    if (ehp < kFightingRetreatEffectiveHp) {
        return std::clamp(0.75f + ((kFightingRetreatEffectiveHp - ehp) / kFightingRetreatEffectiveHp) * 0.25f, 0.0f, 1.0f);
    }
    if (ehp < 55.0f) {
        return std::clamp(((55.0f - ehp) / 15.0f) * 0.35f, 0.0f, 0.35f);
    }
    return 0.0f;
}

f32 input_health_armor_need(const UtilityContext& ctx) noexcept {
    const f32 hp_need = (ctx.health_norm < 0.45f)
        ? std::clamp(0.75f + ((0.45f - ctx.health_norm) / 0.45f) * 0.25f, 0.0f, 1.0f)
        : std::clamp(1.0f - ctx.health_norm, 0.0f, 1.0f);
    const f32 armor_need = (ctx.armor_norm < 0.20f)
        ? std::clamp(0.80f + ((0.20f - ctx.armor_norm) / 0.20f) * 0.20f, 0.0f, 1.0f)
        : std::clamp((1.0f - ctx.armor_norm) * 0.6f, 0.0f, 1.0f);
    return std::max(hp_need, armor_need);
}

f32 input_pickup_utility(const UtilityContext& ctx) noexcept {
    return std::clamp(ctx.pickup_utility, 0.0f, 1.0f);
}

f32 input_health_norm(const UtilityContext& ctx) noexcept {
    return std::clamp(ctx.health_norm, 0.0f, 1.0f);
}

f32 input_aggression(const UtilityContext& ctx) noexcept {
    return std::clamp(ctx.aggression, 0.0f, 1.0f);
}

f32 input_safe_distance(const UtilityContext& ctx) noexcept {
    return std::clamp(1.0f - ctx.threat_proximity, 0.0f, 1.0f);
}

} // namespace

DmPickupChoice select_dm_pickup(
    Vec3 self_pos_g,
    f32 health,
    f32 armor,
    bool under_fire,
    std::span<const PickupView> pickups,
    std::span<const i32> avoid_entity_ids,
    f32 bot_speed
) noexcept {
    DmPickupChoice best{};
    const f32 safe_speed = std::max(1.0f, bot_speed);
    const f32 clamped_hp = std::clamp(health, 0.0f, 100.0f);
    const f32 clamped_armor = std::clamp(armor, 0.0f, 100.0f);

    for (const auto& p : pickups) {
        if (!p.available || p.entity_id < 0) {
            continue;
        }
        if (is_avoided_entity(p.entity_id, avoid_entity_ids)) {
            continue;
        }
        // Wall chargers (func_healthcharger / func_recharge) are gated to 0.0 utility under fire.
        if (p.is_charger && under_fire) {
            continue;
        }

        f32 w_need = 0.0f;

        if (p.health_value > 0.0f && clamped_hp < 100.0f) {
            const f32 gain_hp = std::min(p.health_value, 100.0f - clamped_hp);
            const f32 hp_urgency = (clamped_hp < kHealthSpikeThreshold)
                ? (2.8f + ((kHealthSpikeThreshold - clamped_hp) / kHealthSpikeThreshold) * 2.2f)
                : (0.6f + ((100.0f - clamped_hp) / 100.0f) * 0.8f);
            w_need += (gain_hp / 25.0f) * hp_urgency;
        }

        if (p.armor_value > 0.0f && clamped_armor < 100.0f) {
            const f32 gain_armor = std::min(p.armor_value, 100.0f - clamped_armor);
            // Sharp HEV armor priority spike below 20 armor (crossbow / explosive breakpoint).
            const f32 armor_urgency = (clamped_armor < kArmorBreakpoint)
                ? (3.2f + ((kArmorBreakpoint - clamped_armor) / kArmorBreakpoint) * 2.0f)
                : (0.55f + ((100.0f - clamped_armor) / 100.0f) * 0.75f);
            w_need += (gain_armor / 15.0f) * armor_urgency;
        }

        if (p.weapon_value > 0.0f) {
            w_need += p.weapon_value * (under_fire ? 0.65f : 1.5f);
        }

        if (p.ammo_value > 0.0f) {
            w_need += p.ammo_value * (under_fire ? 0.25f : 0.65f);
        }

        if (w_need <= 0.0f) {
            continue;
        }

        const f32 dist = dist3d(self_pos_g, p.origin_g);
        const bool is_nbg = (!p.is_charger) && (dist <= kOpportunisticNbgMaxDist);

        // Map/strategic multiplier M_map: reward opportunistic nearby grabs and power weapons.
        f32 m_map = 1.0f;
        if (is_nbg) {
            m_map *= 1.35f;
        }
        if (p.weapon_value >= 1.5f) {
            m_map *= 1.25f;
        }
        if (under_fire && p.health_value <= 0.0f && p.armor_value <= 0.0f) {
            m_map *= 0.5f;
        }

        const f32 t_travel = dist / safe_speed;
        const f32 t_channel = p.is_charger ? kChargerChannelTimeS : 0.0f;
        const f32 utility = (w_need * m_map) / (std::max(t_travel, kMinTravelTimeS) + t_channel);

        if (utility > best.utility_score) {
            best.entity_id = p.entity_id;
            best.origin_g = p.origin_g;
            best.utility_score = utility;
            best.is_opportunistic_nbg = is_nbg;
        }
    }

    return best;
}

DmCombatMoveOutput compute_dm_combat_move(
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
    bool incoming_projectile_near,
    Vec3 incoming_proj_vel_g
) noexcept {
    DmCombatMoveOutput out{};

    const f32 dt = std::max(0.0f, dt_s);
    const f32 yaw_rad = self_yaw_deg * (math::kPi / 180.0f);
    const Vec3 forward = {std::cos(yaw_rad), std::sin(yaw_rad), 0.0f};
    const Vec3 right = {std::sin(yaw_rad), -std::cos(yaw_rad), 0.0f};

    // Determine whether ledge probes should be enforced (active whenever standing on geometry).
    const Vec3 center_ground_start = {self_pos_g.x, self_pos_g.y, self_pos_g.z + kLedgeProbeUpOffset};
    const Vec3 center_ground_end = {self_pos_g.x, self_pos_g.y, self_pos_g.z - kMaxSafeDropHeight};
    const bool has_ground_below = world.trace_line(center_ground_start, center_ground_end, -1).hit;

    // Horizontal vector toward target.
    const f32 dx = target_pos_g.x - self_pos_g.x;
    const f32 dy = target_pos_g.y - self_pos_g.y;
    const f32 dist_xy = std::sqrt(dx * dx + dy * dy);
    const Vec3 to_target = (dist_xy > 1e-4f)
        ? Vec3{dx / dist_xy, dy / dist_xy, 0.0f}
        : forward;
    const Vec3 tangent_right = {to_target.y, -to_target.x, 0.0f};

    // Effective HP fighting retreat gate (health + 1.5 * armor < 40).
    const f32 effective_hp = health + 1.5f * armor;
    out.retreating = (effective_hp < kFightingRetreatEffectiveHp);

    // Randomized 0.4-1.2s circle-strafe reversals.
    if (std::abs(strafe_dir) < 0.5f) {
        strafe_dir = (rand_unit(rng_state) >= 0.5f) ? 1.0f : -1.0f;
        strafe_timer_s = kStrafeReverseMinS + rand_unit(rng_state) * (kStrafeReverseMaxS - kStrafeReverseMinS);
    } else {
        strafe_timer_s -= dt;
        if (strafe_timer_s <= 0.0f) {
            strafe_dir = (strafe_dir >= 0.0f) ? -1.0f : 1.0f;
            strafe_timer_s = kStrafeReverseMinS + rand_unit(rng_state) * (kStrafeReverseMaxS - kStrafeReverseMinS);
        }
    }

    // Reactive perpendicular projectile dodge (within 600u).
    if (incoming_projectile_near) {
        const f32 p_speed_xy = std::sqrt(
            incoming_proj_vel_g.x * incoming_proj_vel_g.x +
            incoming_proj_vel_g.y * incoming_proj_vel_g.y
        );
        Vec3 perp_primary = (p_speed_xy > 1e-3f)
            ? Vec3{-incoming_proj_vel_g.y / p_speed_xy, incoming_proj_vel_g.x / p_speed_xy, 0.0f}
            : tangent_right;
        if (strafe_dir < 0.0f) {
            perp_primary = {-perp_primary.x, -perp_primary.y, 0.0f};
        }
        const Vec3 perp_alt = {-perp_primary.x, -perp_primary.y, 0.0f};

        Vec3 dodge_dir{};
        bool found_dodge = false;
        if (is_direction_safe(world, self_pos_g, perp_primary, kWallProbeDist, has_ground_below)) {
            dodge_dir = perp_primary;
            found_dodge = true;
        } else if (is_direction_safe(world, self_pos_g, perp_alt, kWallProbeDist, has_ground_below)) {
            dodge_dir = perp_alt;
            strafe_dir = -strafe_dir;
            found_dodge = true;
        }

        if (found_dodge) {
            out.forward_move = std::clamp(dodge_dir.x * forward.x + dodge_dir.y * forward.y, -1.0f, 1.0f);
            out.side_move = std::clamp(dodge_dir.x * right.x + dodge_dir.y * right.y, -1.0f, 1.0f);
            out.jump = true;
            return out;
        }
    }

    // Radial range-band control.
    const RangeBand band = weapon_range_band(weapon_class);
    f32 radial_sign = 0.0f;
    if (out.retreating) {
        radial_sign = -1.0f;
    } else if (dist_xy > band.max_u) {
        radial_sign = 1.0f;
    } else if (dist_xy < band.min_u) {
        radial_sign = -1.0f;
    }

    // 3-ray wall & downward ledge probes:
    // Ray 1: primary circle-strafe direction
    // Ray 2: opposite circle-strafe direction (fallback reversal)
    // Ray 3: radial advance / retreat direction
    const Vec3 primary_strafe = {tangent_right.x * strafe_dir, tangent_right.y * strafe_dir, 0.0f};
    const Vec3 opposite_strafe = {-primary_strafe.x, -primary_strafe.y, 0.0f};

    f32 lateral_mag = 0.85f;
    Vec3 chosen_strafe = primary_strafe;
    if (!is_direction_safe(world, self_pos_g, primary_strafe, kWallProbeDist, has_ground_below)) {
        if (is_direction_safe(world, self_pos_g, opposite_strafe, kWallProbeDist, has_ground_below)) {
            strafe_dir = -strafe_dir;
            strafe_timer_s = kStrafeReverseMinS + rand_unit(rng_state) * (kStrafeReverseMaxS - kStrafeReverseMinS);
            chosen_strafe = opposite_strafe;
        } else {
            // Narrow catwalk or tight corridor: suppress lateral strafe rather than falling or scraping wall.
            lateral_mag = 0.0f;
        }
    }

    if (std::abs(radial_sign) > 0.1f) {
        const Vec3 radial_dir = {to_target.x * radial_sign, to_target.y * radial_sign, 0.0f};
        if (!is_direction_safe(world, self_pos_g, radial_dir, kWallProbeDist, has_ground_below)) {
            radial_sign = 0.0f;
        }
    }

    Vec3 wish = {
        to_target.x * radial_sign + chosen_strafe.x * lateral_mag,
        to_target.y * radial_sign + chosen_strafe.y * lateral_mag,
        0.0f
    };
    const f32 wish_len = std::sqrt(wish.x * wish.x + wish.y * wish.y);
    if (wish_len > 1.0f) {
        wish.x /= wish_len;
        wish.y /= wish_len;
    }

    out.forward_move = std::clamp(wish.x * forward.x + wish.y * forward.y, -1.0f, 1.0f);
    out.side_move = std::clamp(wish.x * right.x + wish.y * right.y, -1.0f, 1.0f);
    out.jump = false;
    return out;
}

std::span<const UtilityActionDef> dm_arena_actions() noexcept {
    static const std::array<UtilityActionDef, 8> kActions = {{
        // 0: Idle (fallback floor)
        UtilityActionDef{
            static_cast<u16>(DmActionId::Idle),
            "Idle",
            0.08f,
            0.15f,
            InterruptBits::kGrenadeIncoming | InterruptBits::kLethalDamage |
                InterruptBits::kMeleeThreat | InterruptBits::kHazardShelter |
                InterruptBits::kBountyActivated,
            {{
                {&input_constant_one, ResponseCurve{ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}},
                {}, {}, {}, {}, {}
            }},
            1
        },
        // 1: HuntBountyLeader (anti-snowball coalition against dominant top fragger)
        UtilityActionDef{
            static_cast<u16>(DmActionId::HuntBountyLeader),
            "HuntBountyLeader",
            1.25f,
            0.65f,
            InterruptBits::kHazardShelter | InterruptBits::kLethalDamage |
                InterruptBits::kGrenadeIncoming,
            {{
                {&input_bounty_urgency, ResponseCurve{ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}},
                {&input_combat_readiness, ResponseCurve{ResponseCurveType::Linear, 0.60f, 1.0f, 0.40f, 0.0f}},
                {}, {}, {}, {}
            }},
            2
        },
        // 2: EngageTarget (standard arena duel)
        UtilityActionDef{
            static_cast<u16>(DmActionId::EngageTarget),
            "EngageTarget",
            1.00f,
            0.40f,
            InterruptBits::kHazardShelter | InterruptBits::kBountyActivated |
                InterruptBits::kGrenadeIncoming | InterruptBits::kLethalDamage |
                InterruptBits::kTargetDead,
            {{
                {&input_threat_awareness, ResponseCurve{ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}},
                {&input_combat_readiness, ResponseCurve{ResponseCurveType::Linear, 0.65f, 1.0f, 0.35f, 0.0f}},
                {&input_aggression, ResponseCurve{ResponseCurveType::Linear, 0.35f, 1.0f, 0.65f, 0.0f}},
                {}, {}, {}
            }},
            3
        },
        // 3: SeekHealthArmor (medkits, HEV batteries, wall chargers)
        UtilityActionDef{
            static_cast<u16>(DmActionId::SeekHealthArmor),
            "SeekHealthArmor",
            1.05f,
            0.60f,
            InterruptBits::kHazardShelter | InterruptBits::kBountyActivated |
                InterruptBits::kGrenadeIncoming | InterruptBits::kLethalDamage |
                InterruptBits::kMeleeThreat,
            {{
                {&input_health_armor_need, ResponseCurve{ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}},
                {&input_pickup_utility, ResponseCurve{ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}},
                {}, {}, {}, {}
            }},
            2
        },
        // 4: SeekPowerWeapon (Gauss, Egon, RPG, Crossbow, Shotgun)
        UtilityActionDef{
            static_cast<u16>(DmActionId::SeekPowerWeapon),
            "SeekPowerWeapon",
            0.85f,
            0.75f,
            InterruptBits::kHazardShelter | InterruptBits::kBountyActivated |
                InterruptBits::kGrenadeIncoming | InterruptBits::kLethalDamage |
                InterruptBits::kMeleeThreat,
            {{
                {&input_pickup_utility, ResponseCurve{ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}},
                {&input_health_norm, ResponseCurve{ResponseCurveType::Linear, 0.70f, 1.0f, 0.30f, 0.0f}},
                {&input_safe_distance, ResponseCurve{ResponseCurveType::Linear, 0.75f, 1.0f, 0.25f, 0.0f}},
                {}, {}, {}
            }},
            3
        },
        // 5: ShelterFromHazard (crossfire airstrike bunker siren override)
        UtilityActionDef{
            static_cast<u16>(DmActionId::ShelterFromHazard),
            "ShelterFromHazard",
            1.65f,
            1.00f,
            InterruptBits::kLethalDamage,
            {{
                {&input_hazard_shelter, ResponseCurve{ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}},
                {}, {}, {}, {}, {}
            }},
            1
        },
        // 6: FightingRetreat (effective HP < 40 while under threat)
        UtilityActionDef{
            static_cast<u16>(DmActionId::FightingRetreat),
            "FightingRetreat",
            1.20f,
            0.55f,
            InterruptBits::kHazardShelter | InterruptBits::kTargetDead,
            {{
                {&input_low_effective_hp, ResponseCurve{ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}},
                {&input_active_threat, ResponseCurve{ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}},
                {}, {}, {}, {}
            }},
            2
        },
        // 7: RoamArena (active arena patrol when no immediate target or item)
        UtilityActionDef{
            static_cast<u16>(DmActionId::RoamArena),
            "RoamArena",
            0.35f,
            0.80f,
            InterruptBits::kHazardShelter | InterruptBits::kBountyActivated |
                InterruptBits::kGrenadeIncoming | InterruptBits::kLethalDamage |
                InterruptBits::kMeleeThreat,
            {{
                {&input_low_threat, ResponseCurve{ResponseCurveType::Linear, 0.80f, 1.0f, 0.20f, 0.0f}},
                {}, {}, {}, {}, {}
            }},
            1
        }
    }};

    return kActions;
}

bool find_active_shelter_goal(
    std::span<const HazardVolume> hazards,
    Vec3 self_pos_g,
    Vec3& out_shelter_pos_g
) noexcept {
    bool found = false;
    f32 best_dist_sq = std::numeric_limits<f32>::max();
    Vec3 best_center{};

    for (const auto& h : hazards) {
        if (!h.is_shelter || h.severity <= 0.0f) {
            continue;
        }
        const Vec3 center = {
            (h.mins_g.x + h.maxs_g.x) * 0.5f,
            (h.mins_g.y + h.maxs_g.y) * 0.5f,
            (h.mins_g.z + h.maxs_g.z) * 0.5f
        };
        const f32 d_sq = dist3d_sq(self_pos_g, center);
        if (!found || d_sq < best_dist_sq) {
            best_dist_sq = d_sq;
            best_center = center;
            found = true;
        }
    }

    if (found) {
        out_shelter_pos_g = best_center;
    }
    return found;
}

std::string format_bounty_callout(
    std::string_view leader_name,
    i32 frags
) {
    const std::string_view name = leader_name.empty() ? std::string_view{"Leader"} : leader_name;
    std::string out;
    out.reserve(name.size() + 32u);
    out.append("BOUNTY: Focus ");
    out.append(name);
    out.append(" (");
    out.append(std::to_string(frags));
    out.append(" frags)!");
    return out;
}

} // namespace gsr::ai
