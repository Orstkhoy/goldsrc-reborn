#include "gsr/world/cs_match.hpp"

#include "cs_match_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <queue>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace gsr::world {

using namespace cs_detail;

// ============================================================================
CsMatchSystem::BotWeaponStats CsMatchSystem::weapon_stats_for(std::string_view classname) noexcept {
    // Half-Life 1 Deathmatch weapons (used when deathmatch_ffa_ is active)
    if (classname == "weapon_crowbar") {
        return {"weapon_crowbar", "Crowbar", "models/w_crowbar.mdl", "weapons/cbar_miss1.wav",
                0, 0, 0, 25.0f, 0.80f, 0.45f, 0.0f, 68.0f, false, true};
    }
    if (classname == "weapon_9mmhandgun") {
        return {"weapon_9mmhandgun", "9mm Handgun", "models/w_9mmhandgun.mdl", "weapons/pl_gun3.wav",
                0, 17, 68, 12.0f, 0.50f, 0.22f, 2.0f, 1600.0f, false, false};
    }
    if (classname == "weapon_9mmar") {
        return {"weapon_9mmar", "MP5", "models/w_9mmar.mdl", "weapons/hks1.wav",
                0, 50, 150, 14.0f, 0.58f, 0.10f, 2.2f, 2100.0f, true, false};
    }
    if (classname == "weapon_shotgun") {
        return {"weapon_shotgun", "Shotgun", "models/w_shotgun.mdl", "weapons/sbarrel1.wav",
                0, 8, 32, 38.0f, 0.65f, 0.78f, 2.6f, 1200.0f, false, false};
    }
    if (classname == "weapon_357") {
        return {"weapon_357", ".357 Magnum", "models/w_357.mdl", "weapons/357_shot1.wav",
                0, 6, 36, 40.0f, 0.85f, 0.75f, 2.5f, 2400.0f, false, false};
    }
    if (classname == "weapon_crossbow") {
        return {"weapon_crossbow", "Crossbow", "models/w_crossbow.mdl", "weapons/xbow_fire1.wav",
                0, 5, 25, 50.0f, 0.90f, 1.10f, 2.8f, 2800.0f, false, false};
    }
    if (classname == "weapon_gauss") {
        return {"weapon_gauss", "Tau Cannon", "models/w_gauss.mdl", "weapons/gauss2.wav",
                0, 40, 100, 24.0f, 0.80f, 0.20f, 2.2f, 2600.0f, true, false};
    }
    if (classname == "weapon_egon") {
        return {"weapon_egon", "Gluon Gun", "models/w_egon.mdl", "weapons/egon_run3.wav",
                0, 40, 100, 16.0f, 0.82f, 0.12f, 2.2f, 2000.0f, true, false};
    }
    if (classname == "weapon_rpg") {
        return {"weapon_rpg", "RPG", "models/w_rpg.mdl", "weapons/rocketfire1.wav",
                0, 1, 5, 90.0f, 0.90f, 1.45f, 2.5f, 2600.0f, true, false};
    }
    if (classname == "weapon_knife") {
        return {"weapon_knife", "Knife", "models/w_knife.mdl", "weapons/knife_slash1.wav",
                0, 0, 0, 35.0f, 0.85f, 0.50f, 0.0f, 68.0f, false, true};
    }
    if (classname == "weapon_ak47") {
        return {"weapon_ak47", "AK-47", "models/w_ak47.mdl", "weapons/ak47-1.wav",
                2500, 30, 90, 34.0f, 0.775f, 0.105f, 2.45f, 2800.0f, true, false};
    }
    if (classname == "weapon_m4a1") {
        return {"weapon_m4a1", "M4A1", "models/w_m4a1.mdl", "weapons/m4a1_unsil-1.wav",
                3100, 30, 90, 31.0f, 0.70f, 0.095f, 3.05f, 2800.0f, true, false};
    }
    if (classname == "weapon_awp") {
        return {"weapon_awp", "AWP", "models/w_awp.mdl", "weapons/awp1.wav",
                4750, 10, 30, 105.0f, 0.975f, 1.45f, 3.60f, 3600.0f, true, false};
    }
    if (classname == "weapon_scout") {
        return {"weapon_scout", "Scout", "models/w_scout.mdl", "weapons/scout_fire-1.wav",
                2750, 10, 90, 75.0f, 0.85f, 1.25f, 2.00f, 3400.0f, true, false};
    }
    if (classname == "weapon_aug") {
        return {"weapon_aug", "AUG", "models/w_aug.mdl", "weapons/aug-1.wav",
                3500, 30, 90, 32.0f, 0.70f, 0.095f, 3.30f, 2900.0f, true, false};
    }
    if (classname == "weapon_sg552") {
        return {"weapon_sg552", "SG 552", "models/w_sg552.mdl", "weapons/sg552-1.wav",
                3500, 30, 90, 33.0f, 0.70f, 0.095f, 3.00f, 2900.0f, true, false};
    }
    if (classname == "weapon_m249") {
        return {"weapon_m249", "M249", "models/w_m249.mdl", "weapons/m249-1.wav",
                5750, 100, 200, 32.0f, 0.80f, 0.10f, 4.70f, 2400.0f, true, false};
    }
    if (classname == "weapon_m3") {
        return {"weapon_m3", "M3 Shotgun", "models/w_m3.mdl", "weapons/m3-1.wav",
                1700, 8, 32, 60.0f, 0.55f, 0.88f, 0.50f, 950.0f, true, false};
    }
    if (classname == "weapon_xm1014") {
        return {"weapon_xm1014", "XM1014", "models/w_xm1014.mdl", "weapons/xm1014-1.wav",
                3000, 7, 32, 48.0f, 0.55f, 0.35f, 0.45f, 950.0f, true, false};
    }
    if (classname == "weapon_mp5navy") {
        return {"weapon_mp5navy", "MP5 Navy", "models/w_mp5.mdl", "weapons/mp5-1.wav",
                1500, 30, 120, 22.0f, 0.55f, 0.085f, 2.63f, 1800.0f, true, false};
    }
    if (classname == "weapon_p90") {
        return {"weapon_p90", "P90", "models/w_p90.mdl", "weapons/p90-1.wav",
                2350, 50, 100, 21.0f, 0.75f, 0.07f, 3.40f, 1750.0f, true, false};
    }
    if (classname == "weapon_ump45") {
        return {"weapon_ump45", "UMP-45", "models/w_ump45.mdl", "weapons/ump45-1.wav",
                1700, 25, 100, 26.0f, 0.55f, 0.11f, 3.50f, 1700.0f, true, false};
    }
    if (classname == "weapon_mac10") {
        return {"weapon_mac10", "MAC-10", "models/w_mac10.mdl", "weapons/mac10-1.wav",
                1400, 30, 100, 22.0f, 0.48f, 0.075f, 3.15f, 1500.0f, true, false};
    }
    if (classname == "weapon_tmp") {
        return {"weapon_tmp", "TMP", "models/w_tmp.mdl", "weapons/tmp-1.wav",
                1250, 30, 120, 19.0f, 0.48f, 0.07f, 2.12f, 1500.0f, true, false};
    }
    if (classname == "weapon_famas") {
        return {"weapon_famas", "FAMAS", "models/w_famas.mdl", "weapons/famas-1.wav",
                2250, 25, 90, 28.0f, 0.70f, 0.095f, 3.30f, 2400.0f, true, false};
    }
    if (classname == "weapon_galil") {
        return {"weapon_galil", "Galil", "models/w_galil.mdl", "weapons/galil-1.wav",
                2000, 35, 90, 29.0f, 0.775f, 0.095f, 2.45f, 2400.0f, true, false};
    }
    if (classname == "weapon_deagle") {
        return {"weapon_deagle", "Desert Eagle", "models/w_deagle.mdl", "weapons/deagle-1.wav",
                650, 7, 35, 48.0f, 0.93f, 0.26f, 2.20f, 2000.0f, false, false};
    }
    if (classname == "weapon_p228") {
        return {"weapon_p228", "P228", "models/w_p228.mdl", "weapons/p228-1.wav",
                600, 13, 52, 28.0f, 0.70f, 0.16f, 2.70f, 1700.0f, false, false};
    }
    if (classname == "weapon_elite") {
        return {"weapon_elite", "Dual Elites", "models/w_elite.mdl", "weapons/elite_fire.wav",
                800, 30, 120, 26.0f, 0.52f, 0.12f, 4.50f, 1650.0f, false, false};
    }
    if (classname == "weapon_fiveseven") {
        return {"weapon_fiveseven", "Five-SeveN", "models/w_fiveseven.mdl", "weapons/fiveseven-1.wav",
                750, 20, 100, 20.0f, 0.75f, 0.15f, 3.20f, 1700.0f, false, false};
    }
    if (classname == "weapon_usp") {
        return {"weapon_usp", "USP .45", "models/w_usp.mdl", "weapons/usp_unsil-1.wav",
                500, 12, 100, 26.0f, 0.52f, 0.16f, 2.70f, 1700.0f, false, false};
    }
    return {"weapon_glock18", "Glock 18", "models/w_glock18.mdl", "weapons/glock18-2.wav",
            400, 20, 120, 21.0f, 0.48f, 0.15f, 2.20f, 1600.0f, false, false};
}

void CsMatchSystem::set_bot_difficulty(int difficulty) noexcept {
    settings_.bot_difficulty = std::clamp(difficulty, 0, 3);
    const auto tier = static_cast<ai::BotDifficulty>(settings_.bot_difficulty);
    for (auto& b : bots_) {
        const i8 saved_morale = b.ai_agent.personality().morale;
        b.ai_agent.personality() = ai::generate_personality(tier, static_cast<u32>(b.id * 977 + 17));
        b.ai_agent.personality().morale = saved_morale;
        if (settings_.bot_aggression >= 0.0f) b.ai_agent.personality().aggression = settings_.bot_aggression;
        if (settings_.bot_teamwork >= 0.0f) b.ai_agent.personality().teamwork = settings_.bot_teamwork;
    }
}

void CsMatchSystem::set_bot_aggression(f32 value) noexcept {
    if (!std::isfinite(value) || value < 0.0f) {
        settings_.bot_aggression = -1.0f;
        return;
    }
    settings_.bot_aggression = std::clamp(value, 0.0f, 1.0f);
    for (auto& b : bots_) {
        b.ai_agent.personality().aggression = settings_.bot_aggression;
    }
}

void CsMatchSystem::set_bot_teamwork(f32 value) noexcept {
    if (!std::isfinite(value) || value < 0.0f) {
        settings_.bot_teamwork = -1.0f;
        return;
    }
    settings_.bot_teamwork = std::clamp(value, 0.0f, 1.0f);
    for (auto& b : bots_) {
        b.ai_agent.personality().teamwork = settings_.bot_teamwork;
    }
}

void CsMatchSystem::set_bot_confidence_override(i32 bot_id, f32 value) noexcept {
    const f32 clamped = (!std::isfinite(value) || value < 0.0f) ? -1.0f : std::clamp(value, 0.0f, 1.0f);
    for (auto& b : bots_) {
        if (bot_id < 0 || b.id == bot_id) {
            b.confidence_override = clamped;
            if (clamped >= 0.0f) {
                b.confidence.total = clamped;
                b.confidence.override_active = true;
            } else {
                b.confidence.override_active = false;
            }
        }
    }
}

const char* CsMatchSystem::dm_weapon_classname(WeaponId id) noexcept {
    switch (id) {
        case WeaponId::Crowbar:     return "weapon_crowbar";
        case WeaponId::Handgun9mm:  return "weapon_9mmhandgun";
        case WeaponId::Magnum357:   return "weapon_357";
        case WeaponId::Shotgun:     return "weapon_shotgun";
        case WeaponId::Mp5:         return "weapon_9mmar";
        case WeaponId::HandGrenade: return "weapon_handgrenade";
        case WeaponId::Crossbow:    return "weapon_crossbow";
        case WeaponId::Rpg:         return "weapon_rpg";
        case WeaponId::Gauss:       return "weapon_gauss";
        case WeaponId::Egon:        return "weapon_egon";
        case WeaponId::Satchel:     return "weapon_satchel";
        case WeaponId::Hornetgun:   return "weapon_hornetgun";
        case WeaponId::Tripmine:    return "weapon_tripmine";
        case WeaponId::Snark:       return "weapon_snark";
        case WeaponId::Count:       break;
    }
    return "weapon_9mmhandgun";
}

WeaponId CsMatchSystem::dm_weapon_id_from_classname(std::string_view cls) noexcept {
    if (cls == "weapon_crowbar") return WeaponId::Crowbar;
    if (cls == "weapon_9mmhandgun") return WeaponId::Handgun9mm;
    if (cls == "weapon_357") return WeaponId::Magnum357;
    if (cls == "weapon_shotgun") return WeaponId::Shotgun;
    if (cls == "weapon_9mmar") return WeaponId::Mp5;
    if (cls == "weapon_handgrenade") return WeaponId::HandGrenade;
    if (cls == "weapon_crossbow") return WeaponId::Crossbow;
    if (cls == "weapon_rpg") return WeaponId::Rpg;
    if (cls == "weapon_gauss") return WeaponId::Gauss;
    if (cls == "weapon_egon") return WeaponId::Egon;
    if (cls == "weapon_satchel") return WeaponId::Satchel;
    if (cls == "weapon_hornetgun") return WeaponId::Hornetgun;
    if (cls == "weapon_tripmine") return WeaponId::Tripmine;
    if (cls == "weapon_snark" || cls == "weapon_squeak") return WeaponId::Snark;
    return WeaponId::Handgun9mm;
}

f32 CsMatchSystem::dm_weapon_tier_score(WeaponId id) noexcept {
    switch (id) {
        case WeaponId::Crowbar:     return 0.12f;
        case WeaponId::Handgun9mm:  return 0.34f;
        case WeaponId::HandGrenade: return 0.42f;
        case WeaponId::Tripmine:    return 0.40f;
        case WeaponId::Satchel:     return 0.45f;
        case WeaponId::Snark:       return 0.52f;
        case WeaponId::Hornetgun:   return 0.62f;
        case WeaponId::Shotgun:     return 0.64f;
        case WeaponId::Mp5:         return 0.68f;
        case WeaponId::Magnum357:   return 0.78f;
        case WeaponId::Crossbow:    return 0.80f;
        case WeaponId::Rpg:         return 0.90f;
        case WeaponId::Egon:        return 0.94f;
        case WeaponId::Gauss:       return 0.96f;
        case WeaponId::Count:       break;
    }
    return 0.30f;
}

void CsMatchSystem::switch_bot_dm_weapon(CsBot& bot, WeaponId next_id) noexcept {
    const std::size_t idx = static_cast<std::size_t>(next_id);
    if (idx >= bot.dm_inventory.size() || !bot.dm_inventory[idx].owned) {
        return;
    }
    // Save current clip back into active slot before switching
    const std::size_t cur_idx = static_cast<std::size_t>(bot.active_dm_weapon);
    if (cur_idx < bot.dm_inventory.size() && bot.dm_inventory[cur_idx].owned) {
        bot.dm_inventory[cur_idx].clip = std::max(0, bot.clip);
    }

    bot.active_dm_weapon = next_id;
    const BotWeaponStats st = weapon_stats_for(dm_weapon_classname(next_id));
    bot.weapon_classname = st.classname;
    bot.weapon_name = st.display_name;
    bot.weapon_worldmodel = st.worldmodel;
    bot.max_clip = static_cast<i32>(st.clip_size);
    bot.clip = bot.dm_inventory[idx].clip;
    bot.reload_timer = 0.0f;
    bot.shoot_pose_hold_s = 0.0f;
    bot.upper_anim_time_s = 0.0f;
    bot.burst_shots = 0;
    bot.burst_timer = 0.0f;
}

WeaponId CsMatchSystem::select_best_dm_weapon(const CsBot& bot, f32 target_dist) const noexcept {
    if (settings_.bot_knives_only) {
        return WeaponId::Crowbar;
    }
    if (settings_.bot_pistols_only) {
        const auto& p = bot.dm_inventory[static_cast<std::size_t>(WeaponId::Handgun9mm)];
        return (p.owned && (p.clip > 0 || p.reserve > 0)) ? WeaponId::Handgun9mm : WeaponId::Crowbar;
    }

    WeaponId best_id = WeaponId::Crowbar;
    f32 best_score = 0.05f;
    const f32 dist = std::clamp(std::isfinite(target_dist) ? target_dist : 450.0f, 32.0f, 2600.0f);

    for (std::size_t s = 0; s < bot.dm_inventory.size(); ++s) {
        const auto id = static_cast<WeaponId>(s);
        if (id == WeaponId::Satchel || id == WeaponId::HandGrenade || id == WeaponId::Tripmine || id == WeaponId::Snark) {
            continue;
        }
        const auto& slot = bot.dm_inventory[s];
        if (!slot.owned) {
            continue;
        }
        if (id != WeaponId::Crowbar && slot.clip <= 0 && slot.reserve <= 0) {
            continue;
        }
        f32 sc = dm_weapon_tier_score(id);
        // Range-appropriate tactical weighting
        if (id == WeaponId::Shotgun) {
            sc += (dist <= 340.0f) ? 0.24f : (dist > 820.0f ? -0.34f : 0.0f);
        } else if (id == WeaponId::Crossbow || id == WeaponId::Magnum357) {
            sc += (dist >= 560.0f) ? 0.14f : (dist < 180.0f ? -0.10f : 0.0f);
        } else if (id == WeaponId::Rpg) {
            // Never fire RPG point-blank at own feet
            if (dist < 220.0f) sc -= 0.75f;
            else if (dist >= 420.0f) sc += 0.06f;
        } else if (id == WeaponId::Mp5) {
            sc += (dist >= 160.0f && dist <= 900.0f) ? 0.08f : 0.0f;
        } else if (id == WeaponId::Crowbar) {
            sc = (dist <= 78.0f) ? 0.20f : 0.05f;
        }
        // Small hysteresis bonus for currently equipped weapon with rounds in clip
        if (id == bot.active_dm_weapon && slot.clip > 0) {
            sc += 0.05f;
        }
        if (sc > best_score) {
            best_score = sc;
            best_id = id;
        }
    }
    return best_id;
}

bool CsMatchSystem::bot_needs_dm_pickup(std::size_t bot_index, PickupKind kind, WeaponId weapon) const noexcept {
    if (!deathmatch_ffa_ || bot_index >= bots_.size()) {
        return false;
    }
    const CsBot& bot = bots_[bot_index];
    if (!bot.alive) {
        return false;
    }
    if (kind == PickupKind::Health) {
        return bot.health < 99.0f;
    }
    if (kind == PickupKind::Battery) {
        return bot.armor < 99.0f;
    }
    if (kind == PickupKind::Mp5GrenadeAmmo) {
        return !settings_.bot_knives_only && !settings_.bot_pistols_only &&
               bot.dm_inventory[static_cast<std::size_t>(WeaponId::Mp5)].owned &&
               bot.mp5_grenades < 10;
    }
    if (kind == PickupKind::Weapon) {
        if (settings_.bot_knives_only && weapon != WeaponId::Crowbar) return false;
        if (settings_.bot_pistols_only && weapon != WeaponId::Handgun9mm && weapon != WeaponId::Crowbar) return false;
        if (weapon == WeaponId::Satchel) {
            return !bot.has_satchel;
        }
        const std::size_t idx = static_cast<std::size_t>(weapon);
        if (idx >= bot.dm_inventory.size()) return false;
        const auto& slot = bot.dm_inventory[idx];
        const BotWeaponStats st = weapon_stats_for(dm_weapon_classname(weapon));
        if (!slot.owned) return true;
        return st.reserve_size > 0 && slot.reserve < st.reserve_size;
    }
    if (kind == PickupKind::Ammo) {
        if (settings_.bot_knives_only) return false;
        if (settings_.bot_pistols_only && weapon != WeaponId::Handgun9mm) return false;
        const std::size_t idx = static_cast<std::size_t>(weapon);
        if (idx >= bot.dm_inventory.size()) return false;
        const auto& slot = bot.dm_inventory[idx];
        const BotWeaponStats st = weapon_stats_for(dm_weapon_classname(weapon));
        // HL1 allows picking up ammo for owned or standard reserve pools
        return st.reserve_size > 0 && slot.reserve < st.reserve_size;
    }
    return false;
}

bool CsMatchSystem::apply_dm_pickup_to_bot(std::size_t bot_index, PickupKind kind, WeaponId weapon, int amount) {
    if (!deathmatch_ffa_ || bot_index >= bots_.size()) {
        return false;
    }
    CsBot& bot = bots_[bot_index];
    if (!bot.alive) {
        return false;
    }
    if (kind == PickupKind::Health) {
        if (bot.health >= 100.0f) return false;
        bot.health = std::min(100.0f, bot.health + static_cast<f32>(std::max(1, amount)));
        return true;
    }
    if (kind == PickupKind::Battery) {
        if (bot.armor >= 100.0f) return false;
        bot.armor = std::min(100.0f, bot.armor + static_cast<f32>(std::max(1, amount)));
        return true;
    }
    if (kind == PickupKind::Mp5GrenadeAmmo) {
        const i32 prev = bot.mp5_grenades;
        bot.mp5_grenades = std::min(10, bot.mp5_grenades + std::max(1, amount));
        return bot.mp5_grenades > prev;
    }
    if (kind == PickupKind::Weapon) {
        if (weapon == WeaponId::Satchel) {
            bot.has_satchel = true;
            bot.dm_inventory[static_cast<std::size_t>(WeaponId::Satchel)].owned = true;
            bot.dm_inventory[static_cast<std::size_t>(WeaponId::Satchel)].reserve =
                std::min(5, bot.dm_inventory[static_cast<std::size_t>(WeaponId::Satchel)].reserve + std::max(1, amount));
            return true;
        }
        const std::size_t idx = static_cast<std::size_t>(weapon);
        if (idx >= bot.dm_inventory.size()) return false;
        const BotWeaponStats st = weapon_stats_for(dm_weapon_classname(weapon));
        auto& slot = bot.dm_inventory[idx];
        const bool was_owned = slot.owned;
        const i32 grant = (amount > 0) ? amount : std::max(st.clip_size, 10);
        if (!was_owned) {
            slot.owned = true;
            slot.clip = std::min<i32>(st.clip_size, grant);
            const i32 leftover = std::max(0, grant - slot.clip);
            slot.reserve = std::min<i32>(st.reserve_size, slot.reserve + leftover + st.clip_size);
            // Auto-upgrade active weapon if newly picked up weapon is stronger
            if (dm_weapon_tier_score(weapon) > dm_weapon_tier_score(bot.active_dm_weapon) ||
                (bot.clip <= 0 && bot.dm_inventory[static_cast<std::size_t>(bot.active_dm_weapon)].reserve <= 0)) {
                switch_bot_dm_weapon(bot, weapon);
            }
            return true;
        }
        if (st.reserve_size > 0 && slot.reserve < st.reserve_size) {
            slot.reserve = std::min<i32>(st.reserve_size, slot.reserve + grant);
            return true;
        }
        return false;
    }
    if (kind == PickupKind::Ammo) {
        const std::size_t idx = static_cast<std::size_t>(weapon);
        if (idx >= bot.dm_inventory.size()) return false;
        const BotWeaponStats st = weapon_stats_for(dm_weapon_classname(weapon));
        auto& slot = bot.dm_inventory[idx];
        if (st.reserve_size <= 0 || slot.reserve >= st.reserve_size) {
            return false;
        }
        slot.reserve = std::min<i32>(st.reserve_size, slot.reserve + std::max(1, amount));
        // Also replenish 9mm reserve for MP5 <-> Handgun9mm shared 9mm ammo pool in HL1!
        if (weapon == WeaponId::Handgun9mm && bot.dm_inventory[static_cast<std::size_t>(WeaponId::Mp5)].owned) {
            auto& mp5 = bot.dm_inventory[static_cast<std::size_t>(WeaponId::Mp5)];
            mp5.reserve = std::min(150, mp5.reserve + std::max(1, amount));
        }
        return true;
    }
    return false;
}

f32 CsMatchSystem::score_dm_pickup_for_bot(const CsBot& bot, const ai::PickupView& pk) const noexcept {
    if (!pk.available) {
        return 0.0f;
    }
    if (bot.failed_pickup_cooldown > 0.0f && pk.entity_id >= 0 && pk.entity_id == bot.last_failed_pickup_id) {
        return 0.0f;
    }
    f32 desirability = 0.0f;
    if (pk.health_value > 0.0f) {
        if (bot.health >= 92.0f) return 0.0f;
        desirability = ((100.0f - bot.health) / 100.0f) * 1.45f;
    } else if (pk.armor_value > 0.0f) {
        if (bot.armor >= 85.0f) return 0.0f;
        desirability = ((100.0f - bot.armor) / 100.0f) * 0.95f;
    } else if (pk.weapon_slot < static_cast<u8>(WeaponId::Count)) {
        const auto wid = static_cast<WeaponId>(pk.weapon_slot);
        if (settings_.bot_knives_only) return 0.0f;
        if (settings_.bot_pistols_only && wid != WeaponId::Handgun9mm) return 0.0f;
        const auto& slot = bot.dm_inventory[static_cast<std::size_t>(wid)];
        const BotWeaponStats st = weapon_stats_for(dm_weapon_classname(wid));
        const f32 cur_best = dm_weapon_tier_score(select_best_dm_weapon(bot, 450.0f));
        if (!pk.is_ammo && wid != WeaponId::Satchel) {
            const f32 tier = dm_weapon_tier_score(wid);
            if (!slot.owned) {
                desirability = (tier > cur_best) ? (0.85f + (tier - cur_best) * 1.6f) : (0.35f * tier);
            } else if (st.reserve_size > 0 && slot.reserve < st.reserve_size / 2) {
                desirability = 0.55f * (1.0f - static_cast<f32>(slot.reserve) / static_cast<f32>(st.reserve_size));
            }
        } else if (!pk.is_ammo && wid == WeaponId::Satchel) {
            desirability = bot.has_satchel ? 0.0f : 0.48f;
        } else {
            // Ammo box
            if (slot.owned && st.reserve_size > 0 && slot.reserve < (st.reserve_size * 3) / 4) {
                const f32 deficit = 1.0f - static_cast<f32>(slot.reserve) / static_cast<f32>(st.reserve_size);
                desirability = (0.35f + 0.75f * deficit) * std::max(0.45f, dm_weapon_tier_score(wid));
            }
        }
    } else if (pk.weapon_value > 0.0f) {
        desirability = 0.75f;
    }

    if (desirability <= 0.02f) {
        return 0.0f;
    }
    const f32 dist = vec_dist(bot.pos_g, pk.origin_g);
    const f32 dist_factor = 1.0f / (1.0f + dist / 420.0f);
    // Avoid multiple bots piling on the exact same claimed pickup
    f32 contest_scale = 1.0f;
    for (const auto& ob : bots_) {
        if (ob.alive && ob.id != bot.id && ob.claimed_pickup_id == pk.entity_id) {
            contest_scale = 0.45f;
            break;
        }
    }
    const f32 hysteresis = (bot.claimed_pickup_id >= 0 && bot.claimed_pickup_id == pk.entity_id) ? 1.24f : 1.0f;
    return desirability * dist_factor * contest_scale * hysteresis;
}

i32 CsMatchSystem::select_best_dm_pickup_index(const CsBot& bot, f32 max_dist, f32& out_best_score) const noexcept {
    i32 best_idx = -1;
    f32 best_sc = 0.0f;
    for (std::size_t pi = 0; pi < dm_pickups_.size(); ++pi) {
        const auto& pk = dm_pickups_[pi];
        if (!pk.available) continue;
        if (vec_dist(bot.pos_g, pk.origin_g) > max_dist) continue;
        const f32 sc = score_dm_pickup_for_bot(bot, pk);
        if (sc > best_sc) {
            best_sc = sc;
            best_idx = static_cast<i32>(pi);
        }
    }
    out_best_score = best_sc;
    return best_idx;
}

void CsMatchSystem::set_deathmatch_mode(bool enabled) noexcept {
    const bool changed = (deathmatch_ffa_ != enabled);
    deathmatch_ffa_ = enabled;
    if (!deathmatch_ffa_) {
        ai_squads_[0].clear_bounty();
        ai_squads_[1].clear_bounty();
        if (changed) {
            int t_cnt = 0;
            int ct_cnt = 0;
            for (auto& b : bots_) {
                if (b.team != kCsTeamT && b.team != kCsTeamCT) {
                    b.team = (t_cnt <= ct_cnt) ? kCsTeamT : kCsTeamCT;
                }
                if (b.team == kCsTeamT) ++t_cnt;
                else ++ct_cnt;
            }
        }
    } else if (changed) {
        for (auto& b : bots_) {
            b.team = kCsTeamNone;
            b.money = 0;
            b.has_c4 = false;
            b.has_defuse_kit = false;
            b.model_variant = static_cast<u8>(std::max(0, b.id - 1) % 7);
        }
    }
}

void CsMatchSystem::set_custom_bot_names(std::string_view csv) {
    custom_bot_names_.clear();
    std::size_t pos = 0;
    while (pos < csv.size() && custom_bot_names_.size() < 32u) {
        const std::size_t comma = csv.find(',', pos);
        std::string_view item = (comma == std::string_view::npos) ? csv.substr(pos) : csv.substr(pos, comma - pos);
        while (!item.empty() && std::isspace(static_cast<unsigned char>(item.front()))) item.remove_prefix(1);
        while (!item.empty() && std::isspace(static_cast<unsigned char>(item.back()))) item.remove_suffix(1);
        if (!item.empty()) {
            std::string clean;
            clean.reserve(std::min<std::size_t>(item.size(), 24u));
            for (char ch : item) {
                if (clean.size() >= 24u) break;
                const auto uc = static_cast<unsigned char>(ch);
                if (uc >= 32u && uc < 127u && ch != '"' && ch != ';') {
                    clean.push_back(ch);
                }
            }
            if (!clean.empty()) {
                custom_bot_names_.push_back(std::move(clean));
            }
        }
        if (comma == std::string_view::npos) break;
        pos = comma + 1u;
    }
}

void CsMatchSystem::disarm_bot_satchels(i32 bot_id) noexcept {
    dm_satchel_traps_.erase(
        std::remove_if(
            dm_satchel_traps_.begin(),
            dm_satchel_traps_.end(),
            [bot_id](const ai::DmSatchelTrap& t) noexcept { return t.owner_bot_id == bot_id; }
        ),
        dm_satchel_traps_.end()
    );
}

std::string CsMatchSystem::resolve_bot_sound(std::string_view cs_sound) const {
    if (!deathmatch_ffa_) {
        return std::string(cs_sound);
    }
    // Remap CS-only weapon sounds to HL1 equivalents, while preserving authentic HL1 weapon sounds!
    if (cs_sound == "weapons/knife_slash1.wav") return "weapons/cbar_miss1.wav";
    if (cs_sound == "weapons/glock18-2.wav" || cs_sound == "weapons/usp_unsil-1.wav" ||
        cs_sound == "weapons/usp1.wav") return "weapons/pl_gun3.wav";
    if (cs_sound == "weapons/awp1.wav" || cs_sound == "weapons/deagle-1.wav") return "weapons/357_shot1.wav";
    if (cs_sound == "items/9mmclip1.wav") return "weapons/reload1.wav";
    if (cs_sound == "weapons/ak47-1.wav" || cs_sound == "weapons/m4a1_unsil-1.wav" ||
        cs_sound == "weapons/m4a1-1.wav" || cs_sound == "weapons/mp5-1.wav" ||
        cs_sound == "weapons/famas-1.wav" || cs_sound == "weapons/galil-1.wav") {
        return "weapons/hks1.wav";
    }
    if (cs_sound.rfind("player/die", 0) == 0 || cs_sound.rfind("player/death", 0) == 0) {
        static constexpr std::array<const char*, 4> kHl1Pain = {
            "player/pl_pain2.wav", "player/pl_pain4.wav", "player/pl_pain5.wav", "player/pl_pain6.wav"
        };
        return kHl1Pain[static_cast<std::size_t>(rng_state_) % kHl1Pain.size()];
    }
    return std::string(cs_sound);
}

MapLearningStats CsMatchSystem::map_learning_stats() const noexcept {
    MapLearningStats stats{};
    stats.nav_nodes = ai_nav_graph_.node_count();
    stats.nav_edges = ai_nav_graph_.edge_count();
    for (std::size_t i = 0; i < ai_nav_graph_.node_count(); ++i) {
        const auto& n = ai_nav_graph_.node(static_cast<i32>(i));
        if ((n.flags & ai::NavNodeFlags::kChokepoint) != 0u) ++stats.choke_nodes;
        if ((n.flags & ai::NavNodeFlags::kSniperSpot) != 0u) ++stats.sniper_nodes;
        if ((n.flags & ai::NavNodeFlags::kCoverSpot) != 0u) ++stats.cover_nodes;
        if ((n.flags & ai::NavNodeFlags::kShelter) != 0u) ++stats.bunker_nodes;
        stats.total_danger += std::max(n.danger[0], n.danger[1]);
    }
    stats.death_memories = ai_squads_[0].active_death_memory_count(ai_sim_time_s_) +
                           ai_squads_[1].active_death_memory_count(ai_sim_time_s_);
    return stats;
}

std::vector<SectorCallout> CsMatchSystem::sector_callouts(std::size_t max_count) const {
    std::vector<SectorCallout> out;
    for (std::size_t i = 0; i < ai_nav_graph_.node_count(); ++i) {
        const auto& n = ai_nav_graph_.node(static_cast<i32>(i));
        if ((n.flags & ai::NavNodeFlags::kShelter) != 0u) {
            out.push_back({SectorCalloutKind::Bunker, n.origin_g, 1.0f, "BUNKER"});
        } else if ((n.flags & ai::NavNodeFlags::kSniperSpot) != 0u) {
            out.push_back({SectorCalloutKind::Sniper, n.origin_g, ai::compute_lane_exposure_score(n), "SNIPER"});
        } else if ((n.flags & ai::NavNodeFlags::kChokepoint) != 0u) {
            out.push_back({SectorCalloutKind::Choke, n.origin_g, static_cast<f32>(n.traffic_count), "CHOKE"});
        } else if ((n.flags & ai::NavNodeFlags::kCoverSpot) != 0u) {
            out.push_back({SectorCalloutKind::Cover, n.origin_g, 0.5f, "COVER"});
        }
    }
    for (const auto& pk : dm_pickups_) {
        if (pk.weapon_value >= 1.5f || pk.armor_value >= 50.0f || pk.health_value >= 25.0f) {
            out.push_back({SectorCalloutKind::Item, pk.origin_g, pk.weapon_value + pk.armor_value * 0.02f, "ITEM"});
        }
    }
    std::sort(out.begin(), out.end(), [](const SectorCallout& a, const SectorCallout& b) {
        return a.score > b.score;
    });
    if (out.size() > max_count) {
        out.resize(max_count);
    }
    return out;
}

std::vector<BotDebugColorEdge> CsMatchSystem::collect_bot_debug_edges(Vec3 center_g, f32 radius) const {
    std::vector<BotDebugColorEdge> out;
    if (ai_nav_graph_.empty()) return out;
    std::vector<ai::NavDebugEdge> raw;
    ai_nav_graph_.collect_debug_edges(center_g, radius, raw);
    out.reserve(raw.size());
    for (const auto& e : raw) {
        BotDebugColorEdge ce{};
        ce.a_g = e.a_g;
        ce.b_g = e.b_g;
        ce.flags = e.flags;
        ce.danger = e.max_danger;
        if ((e.flags & ai::NavEdgeFlags::kLadder) != 0u) {
            ce.rgb = {0.95f, 0.25f, 0.95f};
            ce.kind_label = "LADDER";
        } else if ((e.flags & ai::NavEdgeFlags::kDoor) != 0u) {
            ce.rgb = {1.0f, 0.55f, 0.15f};
            ce.kind_label = "DOOR";
        } else if ((e.flags & ai::NavEdgeFlags::kBreakable) != 0u) {
            ce.rgb = {0.95f, 0.35f, 0.35f};
            ce.kind_label = "BREAKABLE";
        } else if ((e.flags & ai::NavEdgeFlags::kCrouchJump) != 0u) {
            ce.rgb = {0.15f, 1.0f, 0.55f};
            ce.kind_label = "LONGJUMP";
        } else if ((e.flags & ai::NavEdgeFlags::kJump) != 0u) {
            ce.rgb = {0.25f, 0.95f, 0.25f};
            ce.kind_label = "JUMP";
        } else if ((e.flags & ai::NavEdgeFlags::kCrouch) != 0u) {
            ce.rgb = {0.95f, 0.90f, 0.20f};
            ce.kind_label = "CROUCH";
        } else {
            const f32 d = std::clamp(e.max_danger * 0.5f, 0.0f, 1.0f);
            ce.rgb = {0.15f + 0.85f * d, 0.85f * (1.0f - d), 0.90f * (1.0f - d)};
            ce.kind_label = "WALK";
        }
        out.push_back(ce);
    }
    return out;
}

std::vector<BotBrainInspector> CsMatchSystem::collect_bot_brain_inspectors() const {
    std::vector<BotBrainInspector> out;
    out.reserve(bots_.size());
    for (const auto& b : bots_) {
        if (!b.alive) continue;
        const u8 sq_slot = (b.team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;
        BotBrainInspector ins{};
        ins.bot_id = b.id;
        ins.top3 = b.top3_utility;
        ins.utility_scores = b.utility_scores;
        ins.slot = ai_squads_[sq_slot].bot_slot(b.id, ai_sim_time_s_);
        ins.awareness_pct = b.last_awareness_pct;
        ins.intent = b.tactical_intent;
        ins.confidence = b.confidence;
        out.push_back(ins);
    }
    return out;
}

std::vector<std::string> CsMatchSystem::build_bot_debug_lines(int debug_level) const {
    std::vector<std::string> lines;
    if (debug_level <= 0) return lines;

    const MapLearningStats ml = map_learning_stats();
    char hdr[208];
    std::snprintf(
        hdr, sizeof(hdr),
        "%s BOT_DEBUG %d | NAV:%zu EDGES:%zu CHOKE:%zu SNIPER:%zu COVER:%zu BUNKER:%zu DEATH_MEM:%zu DANGER:%.1f",
        deathmatch_ffa_ ? "HL1_DM" : "CS_16",
        debug_level, ml.nav_nodes, ml.nav_edges, ml.choke_nodes, ml.sniper_nodes,
        ml.cover_nodes, ml.bunker_nodes, ml.death_memories, ml.total_danger
    );
    lines.emplace_back(hdr);

    if (debug_level >= 2) {
        const auto callouts = sector_callouts(12u);
        for (const auto& c : callouts) {
            char cl[128];
            std::snprintf(cl, sizeof(cl), "SECTOR [%s] (%.0f, %.0f, %.0f) score=%.2f",
                          c.label, c.pos_g.x, c.pos_g.y, c.pos_g.z, c.score);
            lines.emplace_back(cl);
        }
    }

    if (debug_level >= 3) {
        const auto inspectors = collect_bot_brain_inspectors();
        for (const auto& ins : inspectors) {
            char bl[256];
            std::snprintf(
                bl, sizeof(bl),
                "BRAIN #%d INTENT:%s CONF:%.0f%% SLOT:%d AWARE:%.0f%% TOP3:[%s:%.2f, %s:%.2f, %s:%.2f]",
                ins.bot_id,
                bot_tactical_intent_name(ins.intent),
                ins.confidence.total * 100.0f,
                static_cast<int>(ins.slot),
                ins.awareness_pct,
                ins.top3[0].action_name ? ins.top3[0].action_name : "-", ins.top3[0].score,
                ins.top3[1].action_name ? ins.top3[1].action_name : "-", ins.top3[1].score,
                ins.top3[2].action_name ? ins.top3[2].action_name : "-", ins.top3[2].score
            );
            lines.emplace_back(bl);
        }
    }
    return lines;
}



void CsMatchSystem::step_bot_dm_tactics(
    CsBot& bot,
    bool& busy_with_objective,
    f32 safe_dt,
    bool has_enemy,
    bool coalition_member,
    i32 best_scavenge_idx,
    f32 best_scavenge_score,
    u16 chosen_utility_action_id,
    std::span<const ai::BotTargetView> ai_targets,
    Vec3 player_pos_g,
    bool player_alive,
    const physics::BspCollisionWorld& col,
    CsMatchEvents& out_events
) {
    bool inside_bunker = false;
    for (const auto& hv : dm_hazards_) {
        if (hv.is_shelter && point_in_aabb(bot.pos_g, hv.mins_g, hv.maxs_g)) {
            inside_bunker = true;
            break;
        }
    }
    const ai::BunkerRushDirective br = dm_hazard_monitor_.evaluate_bunker_rush(
        dm_hazards_, bot.pos_g, inside_bunker, dm_bunker_door_closed_, ai_sim_time_s_
    );
    if (br.siren_active && (br.should_rush_bunker || br.should_press_button)) {
        bot.tactical_intent = BotTacticalIntent::BunkerRush;
        (void)ai_squads_[0].request_bark(ai::BarkEvent::BunkerRush, bot.id, -1, ai_sim_time_s_);
        if (vec_dist_xy(bot.goal_g, br.target_pos_g) > 40.0f) {
            assign_bot_goal(bot, br.target_pos_g, true);
        }
        if (br.should_press_button && vec_dist(bot.pos_g, br.target_pos_g) <= 84.0f) {
            dm_bunker_door_closed_ = true;
            out_events.bot_use_positions_g.push_back(br.target_pos_g);
            push_sound(out_events, "buttons/button3.wav", br.target_pos_g, 0.9f, true);
        }
    } else {
        // HL1 DM Wall Charger routing & +use channeling (func_healthcharger / func_recharge)
        const i32 near_charger_idx = !has_enemy ? select_best_dm_charger_index(bot, 72.0f) : -1;
        const i32 seek_charger_idx = (!has_enemy && near_charger_idx < 0)
            ? select_best_dm_charger_index(bot, 768.0f)
            : -1;
        if (near_charger_idx >= 0 && step_bot_charger_use(bot, safe_dt, out_events)) {
            bot.tactical_intent = BotTacticalIntent::Scavenging;
            busy_with_objective = true;
        } else if (seek_charger_idx >= 0 && !coalition_member) {
            const auto& cst = dm_chargers_[static_cast<std::size_t>(seek_charger_idx)];
            bot.tactical_intent = BotTacticalIntent::Scavenging;
            if (vec_dist_xy(bot.goal_g, cst.use_pos_g) > 40.0f) {
                assign_bot_goal(bot, cst.use_pos_g, false);
                bot.goal_commit_timer = 2.0f;
            }
        } else {
            bot.active_charger_entity_id = -1;
        }
        // Live HL1 DM scavenging: actively route to needed ground weapons, ammo, medkits & HEV batteries
        if (!has_enemy && !busy_with_objective && seek_charger_idx < 0 && best_scavenge_idx >= 0 && best_scavenge_score >= 0.28f &&
            (!coalition_member ||
             (dm_weapon_tier_score(select_best_dm_weapon(bot, 450.0f)) <= 0.36f &&
              vec_dist(bot.pos_g, dm_pickups_[static_cast<std::size_t>(best_scavenge_idx)].origin_g) <= 450.0f)) &&
            (chosen_utility_action_id == static_cast<u16>(ai::DmActionId::SeekPowerWeapon) ||
             chosen_utility_action_id == static_cast<u16>(ai::DmActionId::SeekHealthArmor) ||
             dm_weapon_tier_score(select_best_dm_weapon(bot, 450.0f)) <= 0.36f)) {
            const auto& pk = dm_pickups_[static_cast<std::size_t>(best_scavenge_idx)];
            bool allow_switch = (bot.claimed_pickup_id < 0 || bot.claimed_pickup_id == pk.entity_id || bot.goal_commit_timer <= 0.0f);
            if (!allow_switch && bot.claimed_pickup_id >= 0) {
                f32 cur_claimed_sc = 0.0f;
                bool claimed_still_up = false;
                for (const auto& cpk : dm_pickups_) {
                    if (cpk.entity_id == bot.claimed_pickup_id && cpk.available) {
                        cur_claimed_sc = score_dm_pickup_for_bot(bot, cpk);
                        claimed_still_up = true;
                        break;
                    }
                }
                allow_switch = !claimed_still_up || (best_scavenge_score > cur_claimed_sc * 1.20f + 0.06f);
            }
            if (allow_switch) {
                bot.claimed_pickup_id = pk.entity_id;
                bot.tactical_intent = BotTacticalIntent::Scavenging;
                if (vec_dist_xy(bot.goal_g, pk.origin_g) > 44.0f) {
                    assign_bot_goal(bot, pk.origin_g, false);
                    bot.goal_commit_timer = 2.0f;
                }
            }
        } else {
            bot.claimed_pickup_id = -1;
        }

        // Item respawn timing: pre-position for Gauss/Gluon/RPG/100-armor (never distract active coalition sweep #42!)
        ai::DmTrackedItem imminent{};
        if (!has_enemy && !coalition_member && bot.claimed_pickup_id < 0 &&
            dm_item_tracker_.find_imminent_power_item(bot.pos_g, ai_sim_time_s_, 4.5f, imminent)) {
            if (vec_dist_xy(bot.goal_g, imminent.origin_g) > 56.0f) {
                assign_bot_goal(bot, imminent.origin_g, false);
            }
        }

        // weapon_satchel chokepoint trap placement & remote detonation
        i32 nearest_choke = -1;
        f32 choke_dist = 9999.0f;
        if (!ai_nav_graph_.empty()) {
            const i32 bn = ai_nav_graph_.nearest_node(bot.pos_g, nullptr, 384.0f);
            if (bn >= 0 && (ai_nav_graph_.node(bn).flags & ai::NavNodeFlags::kChokepoint) != 0u) {
                nearest_choke = bn;
                choke_dist = vec_dist(bot.pos_g, ai_nav_graph_.node(bn).origin_g);
            }
        }
        const ai::DmSatchelAction sact = ai::evaluate_satchel_trap(
            bot.id, bot.pos_g, bot.has_satchel, bot.active_satchels, choke_dist,
            dm_satchel_traps_, ai_targets, ai_sim_time_s_
        );
        if (sact == ai::DmSatchelAction::PlaceTrap && bot.satchel_cooldown <= 0.0f) {
            dm_satchel_traps_.push_back({bot.id, bot.pos_g, nearest_choke, ai_sim_time_s_, true});
            bot.active_satchels += 1;
            bot.satchel_cooldown = 4.0f;
            push_sound(out_events, "weapons/g_bounce1.wav", bot.pos_g, 0.7f, true);
        } else if (sact == ai::DmSatchelAction::DetonateTrap) {
            for (auto it = dm_satchel_traps_.begin(); it != dm_satchel_traps_.end();) {
                if (it->armed && it->owner_bot_id == bot.id) {
                    const Vec3 tpos = it->pos_g;
                    push_sound(out_events, "weapons/explode3.wav", tpos, 1.0f, true);
                    out_events.he_explosion_positions_g.push_back(tpos);
                    const f32 pdist = vec_dist(player_pos_g, tpos);
                    if (player_alive && pdist < 240.0f) {
                        out_events.player_damaged = true;
                        out_events.player_damage += 135.0f * (1.0f - pdist / 240.0f);
                        out_events.last_damage_source_g = tpos;
                        out_events.player_attacker_bot_id = bot.id;
                        out_events.player_attacker_team = bot.team;
                        out_events.player_attacker_headshot = false;
                        out_events.player_attacker_name = bot.name;
                        out_events.player_attacker_weapon = "Satchel Charge";
                        out_events.player_attacker_weapon_classname = "weapon_satchel";
                    }
                    for (auto& ob : bots_) {
                        if (!ob.alive || ob.id == bot.id) continue;
                        const f32 bdist = vec_dist(ob.pos_g, tpos);
                        if (bdist < 240.0f) {
                            const f32 sdmg = 135.0f * (1.0f - bdist / 240.0f);
                            if (damage_bot(ob.id, sdmg, false, bot.name, "Satchel Charge", out_events, 0.75f, bot.team, &col, "weapon_satchel", bot.id, tpos)) {
                                bot.kills += 1;
                                bot.kill_streak += 1;
                            }
                        }
                    }
                    it = dm_satchel_traps_.erase(it);
                } else {
                    ++it;
                }
            }
            bot.active_satchels = 0;
            bot.satchel_cooldown = 3.0f;
        }
    }
}

} // namespace gsr::world
