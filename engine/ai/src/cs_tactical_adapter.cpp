#include "gsr/ai/cs_tactical_adapter.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::ai {

namespace {

inline f32 rand_unit(u32& state) noexcept {
    u32 x = (state == 0u) ? 0x6D2B79F5u : state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return static_cast<f32>(x & 0x00FFFFFFu) / static_cast<f32>(0x01000000u);
}

struct CsWeaponCatalogEntry {
    const char* classname;
    const char* name;
    const char* worldmodel;
    i32 cost;
    i32 ammo_cost;
};

inline constexpr CsWeaponCatalogEntry kWpnAk47   = {"weapon_ak47",    "AK-47",        "models/w_ak47.mdl",   2500, 120};
inline constexpr CsWeaponCatalogEntry kWpnM4a1   = {"weapon_m4a1",    "M4A1",         "models/w_m4a1.mdl",   3100, 120};
inline constexpr CsWeaponCatalogEntry kWpnAwp    = {"weapon_awp",     "AWP",          "models/w_awp.mdl",    4750, 125};
inline constexpr CsWeaponCatalogEntry kWpnMp5    = {"weapon_mp5navy", "MP5 Navy",     "models/w_mp5.mdl",    1500,  60};
inline constexpr CsWeaponCatalogEntry kWpnM3     = {"weapon_m3",      "M3 Shotgun",   "models/w_m3.mdl",     1700,  65};
inline constexpr CsWeaponCatalogEntry kWpnP90    = {"weapon_p90",     "P90",          "models/w_p90.mdl",    2350, 100};
inline constexpr CsWeaponCatalogEntry kWpnFamas  = {"weapon_famas",   "FAMAS",        "models/w_famas.mdl",  2250, 120};
inline constexpr CsWeaponCatalogEntry kWpnGalil  = {"weapon_galil",   "Galil",        "models/w_galil.mdl",  2000, 120};
inline constexpr CsWeaponCatalogEntry kWpnDeagle = {"weapon_deagle",  "Desert Eagle", "models/w_deagle.mdl",  650,  40};

inline constexpr i32 kCostArmorVest   = 650;
inline constexpr i32 kCostArmorHelm   = 1000;
inline constexpr i32 kCostHelmUpgrade = 350;
inline constexpr i32 kCostDefuseKit   = 200;
inline constexpr i32 kCostHeGrenade   = 300;
inline constexpr i32 kCostFlashbang   = 200;
inline constexpr i32 kCostSmoke       = 300;
inline constexpr i32 kCostPrimAmmoDef = 120;
inline constexpr i32 kCostSecAmmo     = 40;

// Utility AI input extractors (zero-allocation function pointers).
f32 in_const_one(const UtilityContext&) noexcept {
    return 1.0f;
}

f32 in_health_norm(const UtilityContext& ctx) noexcept {
    return std::clamp(ctx.health_norm, 0.0f, 1.0f);
}

f32 in_health_and_armor(const UtilityContext& ctx) noexcept {
    return std::clamp(ctx.health_norm * 0.75f + ctx.armor_norm * 0.25f, 0.0f, 1.0f);
}

f32 in_ammo_norm(const UtilityContext& ctx) noexcept {
    return std::clamp(ctx.ammo_norm, 0.0f, 1.0f);
}

f32 in_threat_awareness(const UtilityContext& ctx) noexcept {
    return std::clamp(ctx.threat_awareness, 0.0f, 1.0f);
}

f32 in_threat_distance(const UtilityContext& ctx) noexcept {
    return std::clamp(1.0f - ctx.threat_proximity, 0.0f, 1.0f);
}

f32 in_mid_range_proximity(const UtilityContext& ctx) noexcept {
    // Peaks at mid-range (~0.45 proximity); suppresses self-damage grenade throws at point-blank.
    const f32 p = std::clamp(ctx.threat_proximity, 0.0f, 1.0f);
    if (p >= 0.85f) {
        return 0.0f;
    }
    const f32 delta = std::abs(p - 0.45f);
    return std::clamp(1.0f - delta * 1.8f, 0.0f, 1.0f);
}

f32 in_objective_urgency(const UtilityContext& ctx) noexcept {
    return std::clamp(ctx.objective_urgency, 0.0f, 1.0f);
}

f32 in_pickup_utility(const UtilityContext& ctx) noexcept {
    return std::clamp(ctx.pickup_utility, 0.0f, 1.0f);
}

f32 in_trade_urgency(const UtilityContext& ctx) noexcept {
    return std::clamp(ctx.bounty_urgency, 0.0f, 1.0f);
}

f32 in_aggression(const UtilityContext& ctx) noexcept {
    return std::clamp(ctx.aggression, 0.0f, 1.0f);
}

f32 in_safety_margin(const UtilityContext& ctx) noexcept {
    return std::clamp(1.0f - 0.55f * std::clamp(ctx.threat_proximity, 0.0f, 1.0f), 0.0f, 1.0f);
}

f32 in_sound_curiosity(const UtilityContext& ctx) noexcept {
    // Active when threat awareness is moderate (heard sound/footstep) without close visual lock.
    const f32 a = std::clamp(ctx.threat_awareness, 0.0f, 1.0f);
    if (a < 0.08f || a > 0.72f) {
        return 0.0f;
    }
    const f32 peak = 1.0f - std::abs(a - 0.35f) * 2.1f;
    const f32 not_close = 1.0f - 0.6f * std::clamp(ctx.threat_proximity, 0.0f, 1.0f);
    return std::clamp(peak * not_close, 0.0f, 1.0f);
}

f32 in_retreat_pressure(const UtilityContext& ctx) noexcept {
    constexpr u32 kFlashOrGrenadeMask = InterruptBits::kGrenadeIncoming | InterruptBits::kHazardShelter;
    if ((ctx.interrupts & kFlashOrGrenadeMask) != 0u) {
        return 1.0f;
    }
    const f32 missing_hp = 1.0f - std::clamp(ctx.health_norm, 0.0f, 1.0f);
    const f32 threat = std::max(ctx.threat_proximity, ctx.threat_awareness * 0.75f);
    return std::clamp(missing_hp * std::clamp(threat, 0.0f, 1.0f), 0.0f, 1.0f);
}

f32 in_low_threat(const UtilityContext& ctx) noexcept {
    return std::clamp(1.0f - 0.70f * std::clamp(ctx.threat_awareness, 0.0f, 1.0f), 0.0f, 1.0f);
}

f32 in_objective_or_baseline(const UtilityContext& ctx) noexcept {
    return std::clamp(std::max(0.45f, ctx.objective_urgency), 0.0f, 1.0f);
}

constexpr UtilityActionDef make_action(
    CsActionId id,
    const char* name,
    f32 weight,
    f32 min_commit_s,
    u32 interrupt_mask,
    std::array<UtilityConsideration, UtilityActionDef::kMaxConsiderations> considerations,
    std::size_t count
) noexcept {
    UtilityActionDef def{};
    def.action_id = static_cast<u16>(id);
    def.name = name;
    def.weight = weight;
    def.min_commit_s = min_commit_s;
    def.interrupt_mask = interrupt_mask;
    def.considerations = considerations;
    def.consideration_count = count;
    return def;
}

inline const std::array<UtilityActionDef, 10> kCsTacticalActions = {{
    // 0: Idle (baseline fallback)
    make_action(
        CsActionId::Idle,
        "Idle",
        0.12f,
        0.25f,
        InterruptBits::kGrenadeIncoming | InterruptBits::kLethalDamage | InterruptBits::kMeleeThreat,
        {{
            {in_const_one, {ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}},
            {}, {}, {}, {}, {}
        }},
        1
    ),

    // 1: EngageEnemy (direct firefight)
    make_action(
        CsActionId::EngageEnemy,
        "EngageEnemy",
        0.96f,
        0.30f,
        InterruptBits::kGrenadeIncoming | InterruptBits::kLethalDamage | InterruptBits::kTargetDead | InterruptBits::kHazardShelter,
        {{
            {in_threat_awareness, {ResponseCurveType::Logistic, 8.0f, 1.0f, 0.0f, 0.35f}},
            {in_ammo_norm,        {ResponseCurveType::Linear,   0.85f, 1.0f, 0.15f, 0.0f}},
            {in_health_and_armor, {ResponseCurveType::Linear,   0.55f, 1.0f, 0.45f, 0.0f}},
            {}, {}, {}
        }},
        3
    ),

    // 2: TradeTeammate (swing within 2.0s / 450u trade window)
    make_action(
        CsActionId::TradeTeammate,
        "TradeTeammate",
        0.92f,
        0.45f,
        InterruptBits::kGrenadeIncoming | InterruptBits::kTargetDead | InterruptBits::kHazardShelter,
        {{
            {in_trade_urgency, {ResponseCurveType::Linear, 1.15f, 1.0f, 0.0f, 0.15f}},
            {in_health_norm,   {ResponseCurveType::Linear, 0.70f, 1.0f, 0.30f, 0.0f}},
            {in_ammo_norm,     {ResponseCurveType::Linear, 0.75f, 1.0f, 0.25f, 0.0f}},
            {in_aggression,    {ResponseCurveType::Linear, 0.45f, 1.0f, 0.55f, 0.0f}},
            {}, {}
        }},
        4
    ),

    // 3: FlankEnemy (wide pinch on known mid/long threat)
    make_action(
        CsActionId::FlankEnemy,
        "FlankEnemy",
        0.80f,
        0.80f,
        InterruptBits::kGrenadeIncoming | InterruptBits::kLethalDamage | InterruptBits::kMeleeThreat | InterruptBits::kTargetDead | InterruptBits::kHazardShelter,
        {{
            {in_threat_awareness, {ResponseCurveType::Linear,     1.10f, 1.0f, 0.0f, 0.20f}},
            {in_threat_distance,  {ResponseCurveType::Linear,     0.90f, 1.0f, 0.10f, 0.0f}},
            {in_aggression,       {ResponseCurveType::Polynomial, 0.85f, 1.2f, 0.15f, 0.0f}},
            {in_health_norm,      {ResponseCurveType::Linear,     0.80f, 1.0f, 0.20f, 0.0f}},
            {}, {}
        }},
        4
    ),

    // 4: GrenadeFlush (HE/Flash entrenched mid-range enemy)
    make_action(
        CsActionId::GrenadeFlush,
        "GrenadeFlush",
        0.82f,
        0.60f,
        InterruptBits::kLethalDamage | InterruptBits::kMeleeThreat | InterruptBits::kTargetDead | InterruptBits::kHazardShelter,
        {{
            {in_threat_awareness,    {ResponseCurveType::Logistic, 8.0f, 1.0f, 0.0f, 0.45f}},
            {in_mid_range_proximity, {ResponseCurveType::Linear,   1.0f, 1.0f, 0.0f, 0.0f}},
            {in_health_norm,         {ResponseCurveType::Linear,   0.70f, 1.0f, 0.30f, 0.0f}},
            {}, {}, {}
        }},
        3
    ),

    // 5: ObjectivePlantDefuse (C4 plant or defuse priority)
    make_action(
        CsActionId::ObjectivePlantDefuse,
        "ObjectivePlantDefuse",
        1.00f,
        0.55f,
        InterruptBits::kLethalDamage | InterruptBits::kMeleeThreat | InterruptBits::kHazardShelter,
        {{
            {in_objective_urgency, {ResponseCurveType::Polynomial, 1.0f, 1.35f, 0.0f, 0.0f}},
            {in_safety_margin,     {ResponseCurveType::Linear,     1.0f, 1.0f,  0.0f, 0.0f}},
            {}, {}, {}, {}
        }},
        2
    ),

    // 6: EscortHostage (cs_ map hostage extraction)
    make_action(
        CsActionId::EscortHostage,
        "EscortHostage",
        0.78f,
        0.75f,
        InterruptBits::kGrenadeIncoming | InterruptBits::kLethalDamage | InterruptBits::kMeleeThreat | InterruptBits::kHazardShelter,
        {{
            {in_pickup_utility, {ResponseCurveType::Linear, 1.10f, 1.0f, 0.0f, 0.10f}},
            {in_safety_margin,  {ResponseCurveType::Linear, 0.85f, 1.0f, 0.15f, 0.0f}},
            {in_health_norm,    {ResponseCurveType::Linear, 0.60f, 1.0f, 0.40f, 0.0f}},
            {}, {}, {}
        }},
        3
    ),

    // 7: InvestigateSound (check footsteps, reloads, gunshots)
    make_action(
        CsActionId::InvestigateSound,
        "InvestigateSound",
        0.62f,
        0.50f,
        InterruptBits::kGrenadeIncoming | InterruptBits::kLethalDamage | InterruptBits::kMeleeThreat | InterruptBits::kHazardShelter,
        {{
            {in_sound_curiosity, {ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}},
            {in_health_norm,     {ResponseCurveType::Linear, 0.60f, 1.0f, 0.40f, 0.0f}},
            {}, {}, {}, {}
        }},
        2
    ),

    // 8: RetreatFlashed (evade flashbang / grenade / critical damage)
    make_action(
        CsActionId::RetreatFlashed,
        "RetreatFlashed",
        1.10f,
        0.40f,
        InterruptBits::kNone,
        {{
            {in_retreat_pressure, {ResponseCurveType::Logistic, 9.0f, 1.0f, 0.0f, 0.55f}},
            {}, {}, {}, {}, {}
        }},
        1
    ),

    // 9: AdvanceObjective (default tactical rotation toward site/hostages)
    make_action(
        CsActionId::AdvanceObjective,
        "AdvanceObjective",
        0.52f,
        0.60f,
        InterruptBits::kGrenadeIncoming | InterruptBits::kLethalDamage | InterruptBits::kMeleeThreat | InterruptBits::kHazardShelter,
        {{
            {in_low_threat,            {ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}},
            {in_objective_or_baseline, {ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}},
            {}, {}, {}, {}
        }},
        2
    )
}};

} // namespace

CsBuyPlan plan_cs_buy(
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
    bool existing_has_he,
    bool existing_has_flash,
    bool existing_has_smoke
) noexcept {
    CsBuyPlan plan{};
    if (knives_only) {
        plan.mode = CsBuyMode::Eco;
        plan.weapon_classname = "weapon_knife";
        plan.weapon_name = "Knife";
        plan.weapon_worldmodel = "models/w_knife.mdl";
        return plan;
    }
    if (money <= 0) {
        plan.mode = CsBuyMode::Eco;
        return plan;
    }

    const bool is_ct = (team == kCsTeamCounterTerrorist);
    i32 remaining = money;

    auto try_spend = [&](i32 cost) noexcept -> bool {
        if (cost <= 0 || remaining < cost) {
            return false;
        }
        remaining -= cost;
        plan.total_cost += cost;
        return true;
    };

    auto apply_weapon = [&](const CsWeaponCatalogEntry& w) noexcept -> bool {
        if (!try_spend(w.cost)) {
            return false;
        }
        plan.weapon_classname = w.classname;
        plan.weapon_name = w.name;
        plan.weapon_worldmodel = w.worldmodel;
        return true;
    };

    // Determine buy mode (FullBuy / Eco / ForceBuy).
    if (pistols_only) {
        if (money >= 1300) {
            plan.mode = CsBuyMode::FullBuy;
        } else if (money >= kCostArmorVest) {
            plan.mode = CsBuyMode::ForceBuy;
        } else {
            plan.mode = CsBuyMode::Eco;
        }
    } else {
        const i32 full_buy_threshold = is_ct ? 4100 : 3500;
        const bool team_can_full_buy =
            (team_avg_money >= full_buy_threshold) ||
            (money >= full_buy_threshold + 400 && team_avg_money >= full_buy_threshold - 600) ||
            (existing_has_primary && money >= 1500 && team_avg_money >= full_buy_threshold - 800);

        if (team_can_full_buy) {
            plan.mode = CsBuyMode::FullBuy;
        } else {
            // ~25% default personality eco-disrespect (1.0f - personality.eco_discipline).
            const f32 eco_disrespect = std::clamp(1.0f - personality.eco_discipline, 0.0f, 1.0f);
            const f32 streak_boost = (round_loss_streak >= 3 && team_avg_money >= 2400) ? 0.25f : 0.0f;
            const f32 force_chance = std::clamp(eco_disrespect + streak_boost, 0.0f, 0.90f);

            if (money >= kCostArmorVest && rand_unit(rng_state) < force_chance) {
                plan.mode = CsBuyMode::ForceBuy;
            } else {
                plan.mode = CsBuyMode::Eco;
            }
        }
    }

    // Eco discipline: conserve cash for next full buy; only buy essential ammo or surplus utility.
    if (plan.mode == CsBuyMode::Eco) {
        if (existing_has_primary && try_spend(kCostPrimAmmoDef)) {
            plan.buy_prim_ammo = true;
        }
        constexpr i32 kEcoFloor = 2000;
        if (is_ct && !existing_has_defuse_kit && team_defuse_kit_count < 2 &&
            remaining - kCostDefuseKit >= kEcoFloor && try_spend(kCostDefuseKit)) {
            plan.buy_defuse_kit = true;
        }
        if (!existing_has_primary && remaining - kWpnDeagle.cost >= kEcoFloor && apply_weapon(kWpnDeagle)) {
            if (remaining - kCostSecAmmo >= kEcoFloor && try_spend(kCostSecAmmo)) {
                plan.buy_sec_ammo = true;
            }
        }
        return plan;
    }

    // Priority 1: Vest / Helmet.
    if (!existing_has_armor && !existing_has_helmet) {
        const bool want_helmet = (plan.mode == CsBuyMode::FullBuy) || existing_has_primary || (remaining >= 2500);
        if (want_helmet && try_spend(kCostArmorHelm)) {
            plan.buy_armor = true;
            plan.buy_helmet = true;
        } else if (try_spend(kCostArmorVest)) {
            plan.buy_armor = true;
        }
    } else if (existing_has_armor && !existing_has_helmet) {
        if ((plan.mode == CsBuyMode::FullBuy || existing_has_primary || remaining >= 2000) &&
            try_spend(kCostHelmUpgrade)) {
            plan.buy_helmet = true;
        }
    }

    // Priority 2: Primary weapon (or Deagle in pistols_only mode), respecting team & preferred_weapon.
    bool bought_primary = false;
    bool bought_secondary = false;
    i32 prim_ammo_cost = kCostPrimAmmoDef;

    if (pistols_only) {
        if (apply_weapon(kWpnDeagle)) {
            bought_secondary = true;
        }
    } else if (!existing_has_primary) {
        const f32 roll = rand_unit(rng_state);
        const auto pick_primary = [&](const CsWeaponCatalogEntry& w) noexcept -> bool {
            if (apply_weapon(w)) {
                bought_primary = true;
                prim_ammo_cost = w.ammo_cost;
                return true;
            }
            return false;
        };

        if (personality.preferred_weapon == WeaponClass::Sniper &&
            remaining >= kWpnAwp.cost &&
            (plan.mode == CsBuyMode::FullBuy || remaining >= kWpnAwp.cost + kWpnAwp.ammo_cost)) {
            pick_primary(kWpnAwp);
        } else if (personality.preferred_weapon == WeaponClass::Shotgun &&
                   remaining >= kWpnM3.cost) {
            pick_primary(kWpnM3);
        }

        if (!bought_primary) {
            if (is_ct) {
                if (remaining >= kWpnM4a1.cost) {
                    if (personality.aggression > 0.72f && roll < 0.20f) {
                        pick_primary(kWpnP90);
                    } else {
                        pick_primary(kWpnM4a1);
                    }
                } else if (remaining >= kWpnP90.cost && roll < 0.35f) {
                    pick_primary(kWpnP90);
                } else if (remaining >= kWpnFamas.cost) {
                    pick_primary(kWpnFamas);
                } else if (remaining >= kWpnM3.cost && roll < 0.25f) {
                    pick_primary(kWpnM3);
                } else if (remaining >= kWpnMp5.cost) {
                    pick_primary(kWpnMp5);
                }
            } else {
                if (remaining >= kWpnAk47.cost) {
                    if (personality.aggression > 0.72f && roll < 0.25f) {
                        pick_primary(kWpnP90);
                    } else {
                        pick_primary(kWpnAk47);
                    }
                } else if (remaining >= kWpnP90.cost && roll < 0.35f) {
                    pick_primary(kWpnP90);
                } else if (remaining >= kWpnGalil.cost) {
                    pick_primary(kWpnGalil);
                } else if (remaining >= kWpnM3.cost && roll < 0.25f) {
                    pick_primary(kWpnM3);
                } else if (remaining >= kWpnMp5.cost) {
                    pick_primary(kWpnMp5);
                }
            }
        }
    }

    // Priority 3: Primary Ammo.
    if (!pistols_only && (existing_has_primary || bought_primary)) {
        if (try_spend(prim_ammo_cost)) {
            plan.buy_prim_ammo = true;
        }
    }

    // Priority 4: 2-3 CT Defuse Kits per team.
    if (is_ct && !existing_has_defuse_kit) {
        const bool need_kit =
            (team_defuse_kit_count < 2) ||
            (team_defuse_kit_count == 2 && (remaining >= 500 || personality.teamwork >= 0.50f));
        if (need_kit && try_spend(kCostDefuseKit)) {
            plan.buy_defuse_kit = true;
        }
    }

    // Priority 5: HE / Flash / Smoke grenades.
    if (plan.mode == CsBuyMode::FullBuy || remaining >= 500) {
        if (!existing_has_he && try_spend(kCostHeGrenade)) {
            plan.buy_he = true;
        }
        if (!existing_has_flash && try_spend(kCostFlashbang)) {
            plan.buy_flash = true;
        }
        if (!existing_has_smoke && (plan.mode == CsBuyMode::FullBuy || personality.teamwork >= 0.55f) && try_spend(kCostSmoke)) {
            plan.buy_smoke = true;
        }
    }

    // Priority 6: Secondary (Deagle) + Secondary Ammo.
    if (!bought_primary && !bought_secondary) {
        const bool want_deagle =
            !existing_has_primary ||
            (plan.mode == CsBuyMode::FullBuy && remaining >= kWpnDeagle.cost + 800);
        if (want_deagle && apply_weapon(kWpnDeagle)) {
            bought_secondary = true;
        }
    }

    if (bought_secondary || pistols_only || (!existing_has_primary && !bought_primary) || remaining >= kCostSecAmmo) {
        if (try_spend(kCostSecAmmo)) {
            plan.buy_sec_ammo = true;
        }
    }

    return plan;
}

std::span<const UtilityActionDef> cs_tactical_actions() noexcept {
    return kCsTacticalActions;
}

CsFireDecision evaluate_cs_fire_discipline(
    f32 dist_to_target,
    f32 aim_error_deg,
    Vec3 self_vel_g,
    WeaponClass weapon_class,
    const BotPersonality& personality,
    bool reaction_ready,
    bool in_fovea,
    f32 blind_timer,
    i32 burst_shots_fired
) noexcept {
    CsFireDecision out{};

    // Flashed / blinded: always retreat and occasionally fire suppressive bursts, never freeze.
    if (blind_timer > 0.0f) {
        out.blind_retreat = true;
        out.should_counter_strafe = false;
        const bool can_suppress =
            (weapon_class != WeaponClass::Melee && weapon_class != WeaponClass::Sniper) &&
            in_fovea &&
            dist_to_target < 650.0f &&
            aim_error_deg <= 28.0f &&
            burst_shots_fired < 2;
        if (can_suppress) {
            out.should_fire = true;
            out.recommended_burst_rounds = 2;
            out.fire_mode = CsFireMode::BlindSuppress;
        } else {
            out.should_fire = false;
            out.burst_pause = (burst_shots_fired >= 2);
            out.recommended_burst_rounds = 2;
            out.fire_mode = CsFireMode::Hold;
        }
        return out;
    }

    // Must pass human reaction-time and foveal vision gates before pulling trigger.
    if (!reaction_ready || !in_fovea) {
        out.should_fire = false;
        out.fire_mode = CsFireMode::Hold;
        return out;
    }

    // Enforce CS 1.6 counter-strafing accuracy gate for rifles and snipers.
    const bool needs_counter_strafe =
        (weapon_class == WeaponClass::Sniper) ||
        (weapon_class == WeaponClass::SmgRifle && personality.counter_strafe_prob >= 0.5f);
    if (needs_counter_strafe && !HumanMotor::counter_strafe_ready(self_vel_g, weapon_class)) {
        out.should_counter_strafe = true;
        out.should_fire = false;
        out.fire_mode = CsFireMode::Hold;
        return out;
    }

    const f32 dist = std::max(0.0f, dist_to_target);
    const f32 abs_err = std::abs(aim_error_deg);

    // Band 1: Close range (< 350u) -> Spray.
    if (dist < 350.0f) {
        const f32 max_err = (weapon_class == WeaponClass::Sniper) ? 6.0f : 14.0f;
        out.fire_mode = (weapon_class == WeaponClass::Sniper) ? CsFireMode::Tap : CsFireMode::Spray;
        out.recommended_burst_rounds = (weapon_class == WeaponClass::Sniper)
            ? 1
            : std::max(8, personality.burst_rounds * 2);
        out.should_fire = (abs_err <= max_err);
        return out;
    }

    // Band 2: Mid range (350-900u) -> 3-5 round bursts scaled by personality.burst_rounds.
    if (dist <= 900.0f) {
        if (weapon_class == WeaponClass::Sniper) {
            out.fire_mode = CsFireMode::Tap;
            out.recommended_burst_rounds = 1;
            out.burst_pause = (burst_shots_fired >= 1);
            out.should_fire = !out.burst_pause && (abs_err <= 3.5f);
            return out;
        }

        const f32 t = std::clamp((static_cast<f32>(personality.burst_rounds) - 3.0f) / 5.0f, 0.0f, 1.0f);
        const i32 mid_burst = std::clamp(static_cast<i32>(std::lround(3.0f + 2.0f * t)), 3, 5);
        out.fire_mode = CsFireMode::Burst;
        out.recommended_burst_rounds = mid_burst;
        out.burst_pause = (burst_shots_fired >= mid_burst);
        out.should_fire = !out.burst_pause && (abs_err <= 7.5f);
        return out;
    }

    // Band 3: Long range (> 900u) -> 1-2 round taps.
    const i32 long_taps = (weapon_class == WeaponClass::Sniper || personality.burst_rounds <= 4) ? 1 : 2;
    const f32 max_err = (weapon_class == WeaponClass::Sniper) ? 2.2f : 4.2f;
    out.fire_mode = CsFireMode::Tap;
    out.recommended_burst_rounds = std::clamp(long_taps, 1, 2);
    out.burst_pause = (burst_shots_fired >= out.recommended_burst_rounds);
    out.should_fire = !out.burst_pause && (abs_err <= max_err);
    return out;
}

f32 compute_lane_exposure_score(const NavNode& node) noexcept {
    f32 score = 0.0f;
    if ((node.flags & NavNodeFlags::kSniperSpot) != 0u) {
        score += 0.55f;
    }
    if ((node.flags & NavNodeFlags::kChokepoint) != 0u) {
        score += 0.25f;
    }
    if ((node.flags & NavNodeFlags::kCoverSpot) != 0u) {
        score -= 0.15f;
    }
    const f32 traffic_norm = std::clamp(static_cast<f32>(node.traffic_count) / 60.0f, 0.0f, 0.30f);
    const f32 danger_norm = std::clamp(std::max(node.danger[0], node.danger[1]) * 0.25f, 0.0f, 0.30f);
    score += traffic_norm + danger_norm;
    return std::clamp(score, 0.0f, 1.0f);
}

CsUtilityDecision plan_cs_utility_throw(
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
) noexcept {
    CsUtilityDecision out{};
    if (!path_clear || dist_to_target < 220.0f || dist_to_target > 1250.0f) {
        return out;
    }

    const Vec3 delta = {
        target_pos_g.x - self_eye_g.x,
        target_pos_g.y - self_eye_g.y,
        target_pos_g.z - self_eye_g.z
    };

    // 1. Pop-flash before peeking a recently punished angle or LKP/chokepoint corner.
    if (has_flash && (angle_punished || (enemy_stationary_or_lkp && dist_to_target <= 850.0f)) &&
        dist_to_target <= 900.0f) {
        out.kind = CsUtilityKind::PopFlash;
        out.target_pos_g = target_pos_g;
        out.aim_dir_g = math::normalize({delta.x, delta.y, delta.z + dist_to_target * 0.19f});
        out.should_throw = true;
        return out;
    }

    // 2. Smoke high-exposure sniper lanes / dangerous chokepoints before crossing.
    if (has_smoke && lane_exposure_score >= 0.55f && dist_to_target >= 280.0f) {
        out.kind = CsUtilityKind::SmokeLane;
        out.target_pos_g = target_pos_g;
        out.aim_dir_g = math::normalize({delta.x, delta.y, delta.z + dist_to_target * 0.16f});
        out.should_throw = true;
        return out;
    }

    // 3. HE-flush LKP / stationary corner campers.
    if (has_he && enemy_stationary_or_lkp && dist_to_target >= 280.0f && dist_to_target <= 880.0f) {
        out.kind = CsUtilityKind::HeFlush;
        out.target_pos_g = target_pos_g;
        out.aim_dir_g = math::normalize({delta.x, delta.y, delta.z + dist_to_target * 0.14f});
        out.should_throw = true;
        return out;
    }

    return out;
}

CsDefuseDecision evaluate_cs_defuse_mindgame(
    f32 c4_timer_s,
    bool has_defuse_kit,
    i32 alive_enemies,
    i32 alive_teammates,
    bool enemy_nearby,
    f32 time_since_fake_s,
    u32& rng_state
) noexcept {
    CsDefuseDecision out{};
    const f32 needed = has_defuse_kit ? 5.0f : 10.0f;

    if (c4_timer_s < needed + 0.15f) {
        out.plan = CsDefusePlan::AbortNoTime;
        return out;
    }

    // No enemies alive or tight timer -> stick the defuse!
    if (alive_enemies <= 0 || c4_timer_s <= (needed + 2.5f)) {
        out.plan = CsDefusePlan::StickDefuse;
        return out;
    }

    // Clutch / enemy nearby with ample time -> tap-fake to bait the T out.
    const bool clutch_pressure = (alive_teammates <= 1 && alive_enemies >= 1);
    if ((enemy_nearby || clutch_pressure) && c4_timer_s >= (needed + 4.0f) && time_since_fake_s >= 6.0f) {
        const f32 roll = rand_unit(rng_state);
        if (roll < 0.72f) {
            out.plan = CsDefusePlan::FakeDefuse;
            out.fake_duration_s = 0.85f + 0.40f * rand_unit(rng_state);
            out.should_tap_and_hold = true;
            return out;
        }
    }

    out.plan = CsDefusePlan::StickDefuse;
    return out;
}

bool should_save_weapon(
    u8 team,
    bool c4_planted,
    f32 c4_timer_s,
    bool has_defuse_kit,
    f32 dist_to_c4,
    i32 alive_teammates,
    i32 alive_enemies,
    bool has_valuable_weapon,
    const BotPersonality& personality
) noexcept {
    if (!c4_planted || team != kCsTeamCounterTerrorist) {
        return false;
    }

    const f32 defuse_time = has_defuse_kit ? 5.0f : 10.0f;
    const f32 travel_time = std::max(0.0f, dist_to_c4 - 96.0f) / 210.0f;

    // Mathematically unwinnable retake on timer: save weapon & armor!
    if (c4_timer_s < (travel_time + defuse_time - 0.35f)) {
        return true;
    }

    // Outnumbered clutch (e.g. 1v3+) with a valuable rifle/AWP and eco_discipline >= 0.45 -> save.
    if (has_valuable_weapon && alive_teammates <= 1 && alive_enemies >= 3 &&
        personality.eco_discipline >= 0.45f) {
        return true;
    }

    return false;
}

const char* map_cs_bark_text(BarkEvent evt) noexcept {
    switch (evt) {
        case BarkEvent::None:             return "";
        case BarkEvent::Contact:          return "Enemy spotted!";
        case BarkEvent::Flanking:         return "Taking the flank, cover me.";
        case BarkEvent::ThrowingGrenade:  return "Fire in the hole!";
        case BarkEvent::ManDown:          return "Teammate down! Moving to trade.";
        case BarkEvent::CoveringFire:     return "Cover me!";
        case BarkEvent::NeedBackup:       return "Need backup!";
        case BarkEvent::ObjectiveSecured: return "Sector clear. Objective secured!";
        case BarkEvent::BountyTarget:     return "Priority target — focus fire!";
        case BarkEvent::Flashing:         return "Throwing flashbang — look away!";
        case BarkEvent::Smoking:          return "Smoke out — blocking sightline!";
        case BarkEvent::Rotating:         return "Angle hot — rotating!";
        case BarkEvent::Saving:           return "Retake unwinnable — saving weapon.";
        case BarkEvent::BunkerRush:       return "Siren active — rushing the bunker!";
        case BarkEvent::TradeSwing:       return "Trading teammate — swinging now!";
    }
    return "";
}

} // namespace gsr::ai
