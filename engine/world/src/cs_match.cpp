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
Vec3 CsMatchSystem::pick_dm_spawn(Vec3 avoid_pos_g, f32& out_yaw) noexcept {
    const auto& pool = !t_spawns_.empty() ? t_spawns_ : ct_spawns_;
    if (pool.empty()) {
        out_yaw = 0.0f;
        const f32 ang = static_cast<f32>(dm_spawn_cursor_++) * 1.1f;
        return {std::cos(ang) * 160.0f, std::sin(ang) * 160.0f, 40.0f};
    }
    const std::size_t n = pool.size();
    std::size_t best_idx = (dm_spawn_cursor_++) % n;
    if (n > 1u) {
        // Prefer a rotating spawnpoint that isn't right on top of avoid_pos_g
        f32 best_dist = -1.0f;
        for (std::size_t k = 0; k < n; ++k) {
            const std::size_t idx = (best_idx + k) % n;
            const f32 d = vec_dist(pool[idx].origin_g, avoid_pos_g);
            if (d > 96.0f) {
                best_idx = idx;
                dm_spawn_cursor_ = (idx + 1u) % n;
                break;
            }
            if (d > best_dist) {
                best_dist = d;
                best_idx = idx;
            }
        }
    }
    out_yaw = pool[best_idx].yaw_rad;
    return pool[best_idx].origin_g;
}

Vec3 CsMatchSystem::pick_spawn_for_team(u8 team, std::size_t index, f32& out_yaw) const noexcept {
    const auto& primary = (deathmatch_ffa_ || team != kCsTeamCT) ? t_spawns_ : ct_spawns_;
    const auto& fallback = (deathmatch_ffa_ || team != kCsTeamCT) ? ct_spawns_ : t_spawns_;
    if (!primary.empty()) {
        const auto& sp = primary[index % primary.size()];
        out_yaw = sp.yaw_rad;
        return sp.origin_g;
    }
    if (!fallback.empty()) {
        const auto& sp = fallback[index % fallback.size()];
        out_yaw = sp.yaw_rad;
        return sp.origin_g;
    }
    out_yaw = 0.0f;
    const f32 angle = static_cast<f32>(index) * 0.8f;
    const f32 side = (team == kCsTeamCT) ? 160.0f : -160.0f;
    return {side + std::cos(angle) * 48.0f, std::sin(angle) * 48.0f, 40.0f};
}

void CsMatchSystem::equip_bot_for_round(CsBot& bot) {
    const auto apply_weapon = [&](const BotWeaponStats& st) {
        bot.weapon_classname = st.classname;
        bot.weapon_name = st.display_name;
        bot.weapon_worldmodel = st.worldmodel;
        bot.clip = static_cast<i32>(st.clip_size);
        bot.max_clip = static_cast<i32>(st.clip_size);
        bot.reserve_ammo = static_cast<i32>(st.reserve_size);
    };

    bot.secondary_classname = (bot.team == kCsTeamCT) ? "weapon_usp" : "weapon_glock18";
    {
        const auto sec_st = weapon_stats_for(bot.secondary_classname);
        bot.secondary_clip = static_cast<i32>(sec_st.clip_size);
        bot.secondary_reserve = static_cast<i32>(sec_st.reserve_size);
    }
    bot.on_ground = true;

    bot.saving_weapon = false;
    bot.fake_defuse_timer = 0.0f;
    bot.last_fake_defuse_s = -100.0f;
    bot.tactical_intent = BotTacticalIntent::None;
    if (deathmatch_ffa_) {
        bot.has_he = false;
        bot.has_flash = false;
        bot.has_smoke = false;
        bot.has_defuse_kit = false;
        // Authentic HL1 Deathmatch spawn (#50): Crowbar + 9mm Handgun ONLY — zero free Tau Cannon or Satchels!
        // Bots must physically scavenge power weapons, ammo, and satchels from real world pickups.
        bot.dm_inventory.fill(BotWeaponSlot{});
        bot.mp5_grenades = 0;
        bot.has_satchel = false;
        bot.active_satchels = 0;
        bot.satchel_cooldown = 0.0f;
        bot.claimed_pickup_id = -1;
        bot.stealth_walking = false;
        bot.ambush_timer = 0.0f;
        bot.dm_inventory[static_cast<std::size_t>(WeaponId::Crowbar)] = {true, 0, 0};
        if (settings_.bot_knives_only) {
            bot.active_dm_weapon = WeaponId::Crowbar;
            apply_weapon(weapon_stats_for("weapon_crowbar"));
            return;
        }
        bot.dm_inventory[static_cast<std::size_t>(WeaponId::Handgun9mm)] = {true, 17, 68};
        bot.active_dm_weapon = WeaponId::Handgun9mm;
        apply_weapon(weapon_stats_for("weapon_9mmhandgun"));
        return;
    }

    // v0.10.0 Phase 3: Team-aware CS 1.6 economy planner (FullBuy / Eco / ForceBuy)
    i32 team_money_sum = 0;
    i32 team_count = 0;
    i32 team_kits = 0;
    for (const auto& mate : bots_) {
        if (mate.team == bot.team) {
            team_money_sum += mate.money;
            ++team_count;
            if (mate.has_defuse_kit) ++team_kits;
        }
    }
    const i32 team_avg_money = (team_count > 0) ? (team_money_sum / team_count) : bot.money;
    const i32 loss_streak = (bot.team == kCsTeamT) ? t_loss_streak_ : ct_loss_streak_;
    u32 buy_rng = next_rand();
    const bool map_has_bomb_sites = has_bomb_sites();
    const ai::CsBuyPlan plan = ai::plan_cs_buy(
        bot.team,
        bot.money,
        team_avg_money,
        loss_streak,
        is_primary_classname(bot.weapon_classname),
        bot.armor >= 80.0f,
        bot.has_helmet,
        bot.has_defuse_kit || !map_has_bomb_sites,
        map_has_bomb_sites ? team_kits : 99,
        settings_.bot_knives_only,
        settings_.bot_pistols_only,
        bot.ai_agent.personality(),
        buy_rng,
        bot.has_he,
        bot.has_flash,
        bot.has_smoke
    );
    bot.money = std::max(0, bot.money - plan.total_cost);
    if (plan.buy_armor) bot.armor = 100.0f;
    if (plan.buy_helmet) bot.has_helmet = true;
    if (plan.buy_defuse_kit && has_bomb_sites()) bot.has_defuse_kit = true;
    if (plan.buy_he) bot.has_he = true;
    if (plan.buy_flash) bot.has_flash = true;
    if (plan.buy_smoke) bot.has_smoke = true;
    if (plan.weapon_classname != nullptr) {
        apply_weapon(weapon_stats_for(plan.weapon_classname));
    } else if (bot.weapon_classname.empty()) {
        apply_weapon(weapon_stats_for(bot.team == kCsTeamCT ? "weapon_usp" : "weapon_glock18"));
    } else {
        apply_weapon(weapon_stats_for(bot.weapon_classname));
    }
    if (settings_.bot_knives_only) {
        bot.has_he = false;
        bot.has_flash = false;
        bot.has_smoke = false;
    }
}

i32 CsMatchSystem::add_bot(u8 team, u8 player_team, bool spawn_alive) {
    if (static_cast<int>(bots_.size()) >= kMaxBots) {
        return -1;
    }

    u8 assigned_team = kCsTeamNone;
    if (!deathmatch_ffa_) {
        assigned_team = team;
        if (assigned_team != kCsTeamT && assigned_team != kCsTeamCT) {
            int t_count = (player_team == kCsTeamT) ? 1 : 0;
            int ct_count = (player_team == kCsTeamCT) ? 1 : 0;
            for (const auto& b : bots_) {
                if (b.team == kCsTeamT) ++t_count;
                else if (b.team == kCsTeamCT) ++ct_count;
            }
            assigned_team = (t_count <= ct_count) ? kCsTeamT : kCsTeamCT;
        }
    }

    CsBot bot{};
    bot.id = next_bot_id_++;
    bot.team = assigned_team;

    if (!custom_bot_names_.empty()) {
        const std::size_t cidx = static_cast<std::size_t>(bot.id - 1) % custom_bot_names_.size();
        bot.name = custom_bot_names_[cidx];
    } else if (deathmatch_ffa_) {
        const std::size_t name_idx = static_cast<std::size_t>(bot.id - 1) % kHlDmBotRosterNames.size();
        bot.name = std::string(kHlDmBotRosterNames[name_idx]);
    } else {
        const std::size_t name_idx = static_cast<std::size_t>(bot.id - 1) % kBotRosterNames.size();
        bot.name = std::string(kBotRosterNames[name_idx]);
    }
    bot.health = spawn_alive ? 100.0f : 0.0f;
    bot.armor = 0.0f;
    bot.alive = spawn_alive;
    bot.crouching = false;
    bot.anim_state = spawn_alive ? CsBotAnimState::Idle : CsBotAnimState::Dead;
    bot.death_timer = 0.0f;
    bot.money = deathmatch_ffa_ ? 0 : 800;

    std::size_t team_idx = 0;
    for (const auto& b : bots_) {
        if (b.team == assigned_team) {
            ++team_idx;
        }
    }
    bot.model_variant = deathmatch_ffa_
        ? static_cast<u8>(static_cast<std::size_t>(bot.id - 1) % 7u)
        : static_cast<u8>(team_idx % 4u);
    bot.pos_g = deathmatch_ffa_ ? pick_dm_spawn({}, bot.yaw_rad) : pick_spawn_for_team(assigned_team, team_idx, bot.yaw_rad);
    bot.ai_agent.init(
        bot.id,
        static_cast<ai::BotDifficulty>(std::clamp(settings_.bot_difficulty, 0, 3)),
        next_rand(),
        bot.yaw_rad * (180.0f / math::kPi)
    );
    if (settings_.bot_aggression >= 0.0f) bot.ai_agent.personality().aggression = settings_.bot_aggression;
    if (settings_.bot_teamwork >= 0.0f) bot.ai_agent.personality().teamwork = settings_.bot_teamwork;
    bot.last_pos_g = bot.pos_g;
    equip_bot_for_round(bot);
    assign_bot_goal(bot, pick_bot_goal(bot));
    bot.strafe_dir = ((bot.id & 1) == 0) ? 1.0f : -1.0f;
    bot.steer_dir = ((bot.id & 1) == 0) ? 1.0f : -1.0f;
    bot.detour_timer = 0.0f;
    bot.strafe_timer = rand_range(0.4f, 1.1f);
    bot.burst_timer = 0.0f;
    bot.burst_shots = 0;
    bot.alt_fire_cooldown = 1.2f;
    bot.grenade_cooldown = 8.0f;
    bot.investigate_timer = 0.0f;
    bot.has_active_target = false;
    bot.los_check_timer = static_cast<f32>(bot.id % 5) * 0.016f;
    bot.path_recalc_timer = static_cast<f32>(bot.id % 6) * 0.075f;
    bot.cached_enemy_visible = false;
    bot.cached_enemy_is_player = false;
    bot.cached_enemy_bot_id = -1;
    bot.cached_enemy_pos_g = {};

    bots_.push_back(std::move(bot));
    settings_.bot_quota = static_cast<int>(bots_.size());
    return bots_.back().id;
}

void CsMatchSystem::set_bot_quota(int n, u8 local_team) {
    const int target = std::clamp(n, 0, kMaxBots);
    settings_.bot_quota = target;

    while (static_cast<int>(bots_.size()) > target) {
        disarm_bot_satchels(bots_.back().id);
        if (bots_.back().has_c4 && !bomb_.c4_planted) {
            drop_bot_gear(bots_.back());
        }
        bots_.pop_back();
    }

    while (static_cast<int>(bots_.size()) < target) {
        if (deathmatch_ffa_) {
            (void)add_bot(kCsTeamNone, kCsTeamNone, true);
        } else {
            int t_total = (local_team == kCsTeamT) ? 1 : 0;
            int ct_total = (local_team == kCsTeamCT) ? 1 : 0;
            for (const auto& b : bots_) {
                if (b.team == kCsTeamT) ++t_total;
                else if (b.team == kCsTeamCT) ++ct_total;
            }
            const u8 pick_team = (t_total <= ct_total) ? kCsTeamT : kCsTeamCT;
            (void)add_bot(pick_team, local_team, true);
        }
    }
    settings_.bot_quota = static_cast<int>(bots_.size());
}

int CsMatchSystem::kick_bots(std::string_view filter) {
    const std::string low = to_lower_ascii(filter);
    int kicked = 0;

    if (low.empty() || low == "all") {
        for (auto& b : bots_) {
            if (b.has_c4 && !bomb_.c4_planted) {
                drop_bot_gear(b);
            }
        }
        kicked = static_cast<int>(bots_.size());
        bots_.clear();
        dm_satchel_traps_.clear();
        settings_.bot_quota = 0;
        ai_squads_[0].reset();
        ai_squads_[1].reset();
        return kicked;
    }

    for (auto it = bots_.begin(); it != bots_.end();) {
        bool match = false;
        if (low == "t" || low == "terrorist" || low == "terrorists") {
            match = (it->team == kCsTeamT);
        } else if (low == "ct" || low == "counter-terrorist" || low == "counter-terrorists") {
            match = (it->team == kCsTeamCT);
        } else {
            const std::string bname = to_lower_ascii(it->name);
            match = (bname.find(low) != std::string::npos);
        }

        if (match) {
            disarm_bot_satchels(it->id);
            if (it->has_c4 && !bomb_.c4_planted) {
                drop_bot_gear(*it);
            }
            it = bots_.erase(it);
            ++kicked;
        } else {
            ++it;
        }
    }

    settings_.bot_quota = static_cast<int>(bots_.size());
    return kicked;
}

int CsMatchSystem::kill_all_bots() {
    int killed = 0;
    for (auto& b : bots_) {
        if (b.alive) {
            b.alive = false;
            b.health = 0.0f;
            b.crouching = false;
            b.anim_state = CsBotAnimState::Dead;
            b.death_timer = 0.0f;
            b.has_active_target = false;
            b.cached_enemy_visible = false;
            b.cached_enemy_is_player = false;
            b.cached_enemy_bot_id = -1;
            b.investigate_timer = 0.0f;
            b.nav_path.clear();
            b.nav_waypoints.clear();
            b.nav_path_idx = 0u;
            b.active_satchels = 0;
            disarm_bot_satchels(b.id);
            if (b.has_c4 && !bomb_.c4_planted) {
                drop_bot_gear(b);
            }
            b.has_c4 = false;
            ++killed;
        }
    }
    return killed;
}

void CsMatchSystem::reset_bots_for_new_round(
    bool reset_scores,
    int start_money,
    u8 winning_team,
    int t_loss_streak,
    int ct_loss_streak,
    std::size_t reserved_ct_slot,
    std::size_t reserved_t_slot
) {
    t_loss_streak_ = std::max(0, t_loss_streak);
    ct_loss_streak_ = std::max(0, ct_loss_streak);
    dropped_weapons_.clear();
    grenades_.clear();
    dm_satchel_traps_.clear();
    ai_squads_[0].reset();
    ai_squads_[1].reset();
    prev_bounty_active_ = false;
    prev_bounty_target_id_ = -1;
    radio_cooldown_s_ = {{0.0f, 0.0f, 0.0f}};

    // Reset hostages back to their home positions, calm fear, and force PlayerMove re-sync
    for (auto& h : hostages_) {
        h.origin_g = h.home_origin_g;
        h.vel_g = {};
        h.health = h.is_chicken ? 15.0f : 100.0f;
        h.alive = true;
        h.rescued = false;
        h.following_player = false;
        h.following_bot_id = -1;
        h.anim_phase = 0.0f;
        h.vel_z = 0.0f;
        h.crouching = false;
        h.moving = false;
        h.player_move_synced = false;
        h.state = CsHostageState::Idle;
        h.fear = 0.0f;
        h.fear_quiet_timer = 0.0f;
        h.stuck_timer = 0.0f;
        h.door_use_cooldown = 0.0f;
        h.nav_path.clear();
        h.nav_path_idx = 0u;
    }

    const bool keep_player_c4 = bomb_.player_has_c4;
    reset_bomb_state(keep_player_c4);

    // Reserve the exact spawn slot chosen for the local player on each team so bots never overlap you (#89)
    std::size_t t_cursor = 0u;
    std::size_t ct_cursor = 0u;
    auto next_team_spawn_slot = [&](u8 team) -> std::size_t {
        if (team == kCsTeamCT) {
            const std::size_t n = ct_spawns_.size();
            if (n <= 1u) return 0u;
            std::size_t slot = ct_cursor++ % n;
            if (slot == (reserved_ct_slot % n)) {
                slot = ct_cursor++ % n;
            }
            return slot;
        }
        const std::size_t n = t_spawns_.size();
        if (n <= 1u) return 0u;
        std::size_t slot = t_cursor++ % n;
        if (slot == (reserved_t_slot % n)) {
            slot = t_cursor++ % n;
        }
        return slot;
    };
    std::vector<std::size_t> t_bot_indices;

    for (std::size_t i = 0; i < bots_.size(); ++i) {
        auto& b = bots_[i];
        if (reset_scores) {
            b.kills = 0;
            b.deaths = 0;
            b.money = std::clamp(start_money, 0, 16000);
            b.weapon_classname = (b.team == kCsTeamCT) ? "weapon_usp" : "weapon_glock18";
            b.armor = 0.0f;
            b.has_helmet = false;
            b.has_defuse_kit = false;
            b.has_he = false;
            b.has_flash = false;
            b.has_smoke = false;
        } else {
            if (!b.alive) {
                // Dead bots lose primary and gear
                b.weapon_classname = (b.team == kCsTeamCT) ? "weapon_usp" : "weapon_glock18";
                b.armor = 0.0f;
                b.has_helmet = false;
                b.has_defuse_kit = false;
                b.has_he = false;
                b.has_flash = false;
                b.has_smoke = false;
            }
            int round_bonus = b.alive ? 2400 : 1400;
            if (winning_team == kCsTeamT || winning_team == kCsTeamCT) {
                if (b.team == winning_team) {
                    round_bonus = 3250;
                } else {
                    const int streak = std::clamp(
                        (b.team == kCsTeamT) ? t_loss_streak : ct_loss_streak, 0, 4
                    );
                    round_bonus = 1400 + 500 * streak;
                }
            }
            b.money = std::min(16000, b.money + round_bonus);
        }

        b.alive = true;
        b.health = 100.0f;
        b.crouching = false;
        b.pose_frozen = false;
        b.forced_crouch_active = false;
        b.forced_mdl_sequence = -1;
        b.forced_mdl_freeze_frame = false;
        b.puppeteer_hold_timer = 0.0f;
        b.puppeteer_fire_once = false;
        b.puppeteer_altfire_once = false;
        b.puppeteer_use_once = false;
        b.anim_state = CsBotAnimState::Idle;
        b.upper_anim_time_s = 0.0f;
        b.shoot_pose_hold_s = 0.0f;
        b.aim_pitch_rad = 0.0f;
        b.recoil_pitch_deg = 0.0f;
        b.recoil_yaw_deg = 0.0f;
        b.aim_at_head_roll = false;
        b.walking_gait = false;
        b.death_timer = 0.0f;
        b.has_c4 = false;
        b.vel_g = {};
        b.base_vel_g = {};
        b.water_level = 0u;
        b.underwater_time_s = 0.0f;
        b.drown_damage_timer = 0.0f;
        b.hazard_damage_timer = 0.0f;
        b.prev_fall_speed = 0.0f;
        b.on_ground = true;
        b.ground_entity_id = -1;
        b.player_move_synced = false;
        disarm_bot_satchels(b.id);
        b.fire_cooldown = 0.0f;
        b.reload_timer = 0.0f;
        b.reaction_timer = 0.0f;
        b.burst_timer = 0.0f;
        b.burst_shots = 0;
        b.grenade_cooldown = 8.0f;
        b.investigate_pos_g = {};
        b.investigate_timer = 0.0f;
        b.nav_path.clear();
        b.nav_waypoints.clear();
        b.nav_path_idx = 0u;
        b.repath_pending = false;
        b.force_repath_pending = false;
        b.coalition_goal_lock_timer = 0.0f;
        b.active_satchels = 0;
        b.last_damage_taken_s = -100.0f;
        b.last_attacker_entity_id = -1;
        b.stuck_timer = 0.0f;
        b.stuck_skipped_wp = false;
        b.ambush_timer = 0.0f;
        b.ambush_cooldown = 0.0f;
        b.last_ambush_sound_ts = -100.0f;
        b.goal_commit_timer = 0.0f;
        b.last_failed_pickup_id = -1;
        b.failed_pickup_cooldown = 0.0f;
        b.plant_timer = 0.0f;
        b.defuse_timer = 0.0f;
        b.blind_timer = 0.0f;
        b.detour_timer = 0.0f;
        b.has_active_target = false;
        b.roam_timer = rand_range(2.0f, 5.0f);

        if (deathmatch_ffa_) {
            b.pos_g = pick_dm_spawn(b.pos_g, b.yaw_rad);
        } else {
            const std::size_t sp_idx = next_team_spawn_slot(b.team);
            b.pos_g = pick_spawn_for_team(b.team, sp_idx, b.yaw_rad);
            // Offset gently in a small ring if map has fewer spawn entities than team members
            const std::size_t pool_sz = (b.team == kCsTeamCT) ? ct_spawns_.size() : t_spawns_.size();
            if (pool_sz > 0u && ((b.team == kCsTeamCT ? ct_cursor : t_cursor) > pool_sz)) {
                const f32 ring_ang = static_cast<f32>(i) * 1.0471975f;
                b.pos_g.x += std::cos(ring_ang) * 38.0f;
                b.pos_g.y += std::sin(ring_ang) * 38.0f;
            }
        }
        b.last_pos_g = b.pos_g;
        {
            const i8 saved_morale = b.ai_agent.personality().morale;
            b.ai_agent.reset(b.yaw_rad * (180.0f / math::kPi));
            if (!reset_scores) {
                b.ai_agent.personality().morale = saved_morale;
            }
            if (settings_.bot_aggression >= 0.0f) b.ai_agent.personality().aggression = settings_.bot_aggression;
            if (settings_.bot_teamwork >= 0.0f) b.ai_agent.personality().teamwork = settings_.bot_teamwork;
        }
        equip_bot_for_round(b);

        if (b.team == kCsTeamT) {
            t_bot_indices.push_back(i);
        }
    }

    // Give C4 to one Terrorist bot if map has bomb sites and player does not carry C4
    if (has_bomb_sites() && !bomb_.player_has_c4 && !t_bot_indices.empty()) {
        const std::size_t carrier = t_bot_indices[next_rand() % t_bot_indices.size()];
        bots_[carrier].has_c4 = true;
    }

    for (auto& b : bots_) {
        b.cached_enemy_visible = false;
        b.cached_enemy_is_player = false;
        b.cached_enemy_bot_id = -1;
        b.cached_enemy_pos_g = {};
        assign_bot_goal(b, pick_bot_goal(b), true);
        b.los_check_timer = static_cast<f32>(b.id % 5) * 0.016f;
        b.path_recalc_timer = static_cast<f32>(b.id % 6) * 0.075f;
    }
}

Vec3 CsMatchSystem::pick_bot_goal(const CsBot& bot) {
    // HL1 DM Bounty Coalition cooperative search (#30) + Coalition Pinching & Quick Scavenge (v0.10.3)
    if (deathmatch_ffa_ && bounty_coalition_enabled_ && ai_squads_[0].bounty().active &&
        ai_squads_[0].bounty().target_entity_id != bot.id) {
        // If pistol-only / dry, grab an immediately nearby weapon or ammo pickup on the way to the hunt!
        if (!dm_pickups_.empty() && dm_weapon_tier_score(select_best_dm_weapon(bot, 450.0f)) <= 0.36f) {
            f32 quick_sc = 0.0f;
            const i32 quick_idx = select_best_dm_pickup_index(bot, 450.0f, quick_sc);
            if (quick_idx >= 0 && quick_sc >= 0.42f) {
                return dm_pickups_[static_cast<std::size_t>(quick_idx)].origin_g;
            }
        }
        const i32 bid = ai_squads_[0].bounty().target_entity_id;
        std::array<ai::SquadThreatRecord, ai::SquadBlackboard::kMaxThreats> threats{};
        const std::size_t n_threats = ai_squads_[0].collect_deliverable_threats(ai_sim_time_s_, threats);
        for (std::size_t ti = 0; ti < n_threats; ++ti) {
            if (threats[ti].target_entity_id == bid &&
                (ai_sim_time_s_ - threats[ti].report_time_s) <= 6.0f &&
                !ai_squads_[0].is_sector_recently_cleared(threats[ti].pos_g, ai_sim_time_s_, 180.0f, 4.0f)) {
                // Coalition Pinching: confident hunters push LKP directly; lower-confidence hunters flank from an offset angle!
                if (bot.confidence.total < 0.55f && !ai_nav_graph_.empty()) {
                    const Vec3 lkp = threats[ti].pos_g;
                    const std::size_t n_graph = ai_nav_graph_.node_count();
                    const std::size_t start = static_cast<std::size_t>((bot.id * 29 + next_rand()) % n_graph);
                    for (std::size_t probe = 0; probe < std::min<std::size_t>(n_graph, 36u); ++probe) {
                        const Vec3 cand = ai_nav_graph_.node(static_cast<i32>((start + probe * 5u) % n_graph)).origin_g;
                        const f32 d_lkp = vec_dist_xy(cand, lkp);
                        if (d_lkp >= 220.0f && d_lkp <= 560.0f && std::abs(cand.z - lkp.z) <= 128.0f &&
                            !ai_squads_[0].is_sector_recently_cleared(cand, ai_sim_time_s_, 180.0f, 6.0f)) {
                            return cand;
                        }
                    }
                }
                return threats[ti].pos_g;
            }
        }
        // Pick an uncleared nav node (or spawnpoint) spread away from other coalition teammates' goals
        const std::size_t n_graph = !ai_nav_graph_.empty() ? ai_nav_graph_.node_count() : nav_nodes_.size();
        if (n_graph > 0u) {
            const std::size_t start = static_cast<std::size_t>((bot.id * 37 + next_rand()) % n_graph);
            for (std::size_t probe = 0; probe < std::min<std::size_t>(n_graph, 48u); ++probe) {
                const std::size_t idx = (start + probe * 7u) % n_graph;
                const Vec3 cand = !ai_nav_graph_.empty()
                    ? ai_nav_graph_.node(static_cast<i32>(idx)).origin_g
                    : nav_nodes_[idx].pos_g;
                if (vec_dist_xy(bot.pos_g, cand) < 220.0f) continue;
                if (ai_squads_[0].is_sector_recently_cleared(cand, ai_sim_time_s_, 260.0f, 12.0f)) continue;
                bool claimed = false;
                for (const auto& ob : bots_) {
                    if (ob.alive && ob.id != bot.id && ob.id != bid &&
                        vec_dist_xy(ob.goal_g, cand) < 220.0f) {
                        claimed = true;
                        break;
                    }
                }
                if (!claimed) return cand;
            }
        }
        if (!t_spawns_.empty()) {
            const std::size_t n = t_spawns_.size();
            for (std::size_t k = 0; k < n; ++k) {
                const Vec3 cand = t_spawns_[(static_cast<std::size_t>(bot.id) + k + next_rand()) % n].origin_g;
                if (!ai_squads_[0].is_sector_recently_cleared(cand, ai_sim_time_s_, 240.0f, 12.0f)) {
                    return cand;
                }
            }
        }
    }

    // Normal HL1 DM scavenging & full-arena FFA patrol (strictly isolated from CS T/CT bomb/hostage logic!)
    if (deathmatch_ffa_) {
        if (bot.detour_timer <= 0.0f && !dm_pickups_.empty()) {
            f32 pk_score = 0.0f;
            const i32 pk_idx = select_best_dm_pickup_index(bot, 1600.0f, pk_score);
            if (pk_idx >= 0 && pk_score >= 0.22f) {
                return dm_pickups_[static_cast<std::size_t>(pk_idx)].origin_g;
            }
        }
        // Full-arena HL1 DM patrol: choose a distant reachable NavGraph node (>= 300u away, uncrowded)
        const std::size_t n_graph = !ai_nav_graph_.empty() ? ai_nav_graph_.node_count() : nav_nodes_.size();
        if (n_graph > 0u) {
            const std::size_t start = static_cast<std::size_t>((bot.id * 41 + next_rand()) % n_graph);
            Vec3 fallback_cand{};
            bool has_fb = false;
            for (std::size_t probe = 0; probe < std::min<std::size_t>(n_graph, 48u); ++probe) {
                const std::size_t idx = (start + probe * 7u) % n_graph;
                const Vec3 cand = !ai_nav_graph_.empty()
                    ? ai_nav_graph_.node(static_cast<i32>(idx)).origin_g
                    : nav_nodes_[idx].pos_g;
                const f32 d = vec_dist_xy(bot.pos_g, cand);
                if (d < 180.0f) continue;
                if (!has_fb) {
                    fallback_cand = cand;
                    has_fb = true;
                }
                if (d < 320.0f) continue;
                bool crowded = false;
                for (const auto& ob : bots_) {
                    if (ob.alive && ob.id != bot.id && vec_dist_xy(ob.goal_g, cand) < 180.0f) {
                        crowded = true;
                        break;
                    }
                }
                if (!crowded) {
                    return cand;
                }
            }
            if (has_fb) {
                return fallback_cand;
            }
        }
        // Secondary HL1 DM fallback: cycle across distant info_player_deathmatch / info_player_start spawnpoints
        const std::size_t total_sp = t_spawns_.size() + ct_spawns_.size();
        if (total_sp > 0u) {
            const std::size_t base = static_cast<std::size_t>(bot.id * 3 + next_rand()) % total_sp;
            for (std::size_t k = 0; k < total_sp; ++k) {
                const std::size_t si = (base + k) % total_sp;
                const Vec3 sp = (si < t_spawns_.size())
                    ? t_spawns_[si].origin_g
                    : ct_spawns_[si - t_spawns_.size()].origin_g;
                if (vec_dist_xy(bot.pos_g, sp) >= 240.0f) {
                    return sp;
                }
            }
        }
    }

    // When detouring around an obstacle, prefer a reachable nav node over a blind point inside a wall (#31)
    if (bot.detour_timer > 0.0f) {
        const std::size_t n_graph = !ai_nav_graph_.empty() ? ai_nav_graph_.node_count() : nav_nodes_.size();
        if (n_graph > 0u) {
            const std::size_t start = static_cast<std::size_t>(next_rand() % n_graph);
            for (std::size_t k = 0; k < std::min<std::size_t>(n_graph, 24u); ++k) {
                const std::size_t idx = (start + k * 5u) % n_graph;
                const Vec3 cand = !ai_nav_graph_.empty()
                    ? ai_nav_graph_.node(static_cast<i32>(idx)).origin_g
                    : nav_nodes_[idx].pos_g;
                const f32 d = vec_dist_xy(bot.pos_g, cand);
                if (d >= 160.0f && d <= 520.0f && std::abs(cand.z - bot.pos_g.z) <= 96.0f) {
                    return cand;
                }
            }
        }
        const f32 ang = bot.yaw_rad + bot.steer_dir * rand_range(1.1f, 2.2f);
        const f32 dist = rand_range(200.0f, 340.0f);
        return {
            bot.pos_g.x + std::cos(ang) * dist,
            bot.pos_g.y + std::sin(ang) * dist,
            bot.pos_g.z
        };
    }

    if (bot.team == kCsTeamT) {
        if (bomb_.c4_planted) {
            // Guard planted C4 from slight offset
            return {
                bomb_.c4_pos_g.x + rand_range(-120.0f, 120.0f),
                bomb_.c4_pos_g.y + rand_range(-120.0f, 120.0f),
                bomb_.c4_pos_g.z + 28.0f
            };
        }
        // Steer T bots toward dropped C4 if nobody is carrying it
        if (!bomb_.player_has_c4) {
            bool any_bot_has_c4 = false;
            for (const auto& other : bots_) {
                if (other.alive && other.has_c4) {
                    any_bot_has_c4 = true;
                    break;
                }
            }
            if (!any_bot_has_c4) {
                for (const auto& dw : dropped_weapons_) {
                    if (dw.is_c4) {
                        return dw.pos_g;
                    }
                }
            }
        }
        if (!bomb_sites_.empty()) {
            const auto& site = bomb_sites_[next_rand() % bomb_sites_.size()];
            return site.center_g;
        }
        if (!hostages_.empty()) {
            std::vector<const CsHostage*> valid_h;
            for (const auto& h : hostages_) {
                if (!h.is_chicken) valid_h.push_back(&h);
            }
            if (!valid_h.empty()) {
                return valid_h[next_rand() % valid_h.size()]->origin_g;
            }
        }
        if (!ct_spawns_.empty()) {
            return ct_spawns_[next_rand() % ct_spawns_.size()].origin_g;
        }
    } else {
        if (bomb_.c4_planted) {
            return {bomb_.c4_pos_g.x, bomb_.c4_pos_g.y, bomb_.c4_pos_g.z + 28.0f};
        }
        if (!hostages_.empty()) {
            // Head toward an unrescued alive hostage, or rescue zone if escorting one
            for (const auto& h : hostages_) {
                if (h.alive && !h.rescued && !h.is_chicken && h.following_bot_id == bot.id && !rescue_zones_.empty()) {
                    return rescue_zones_[0].center_g;
                }
            }
            for (const auto& h : hostages_) {
                if (h.alive && !h.rescued && !h.is_chicken && !h.following_player && h.following_bot_id < 0) {
                    return h.origin_g;
                }
            }
        }
        if (!bomb_sites_.empty()) {
            const auto& site = bomb_sites_[next_rand() % bomb_sites_.size()];
            return site.center_g;
        }
        if (!t_spawns_.empty()) {
            return t_spawns_[next_rand() % t_spawns_.size()].origin_g;
        }
    }

    return {
        bot.pos_g.x + rand_range(-320.0f, 320.0f),
        bot.pos_g.y + rand_range(-320.0f, 320.0f),
        bot.pos_g.z
    };
}



std::string CsMatchSystem::apply_player_radio_command(
    u8 player_team,
    Vec3 player_pos_g,
    int radio_page,
    int radio_slot
) {
    if (deathmatch_ffa_ || (player_team != kCsTeamT && player_team != kCsTeamCT)) {
        return {};
    }
    std::string responder;
    f32 best_d2 = 1e30f;
    for (auto& b : bots_) {
        if (!b.alive || b.team != player_team) continue;
        const f32 dx = b.pos_g.x - player_pos_g.x;
        const f32 dy = b.pos_g.y - player_pos_g.y;
        const f32 dz = b.pos_g.z - player_pos_g.z;
        const f32 d2 = dx * dx + dy * dy + dz * dz;
        // Follow Me (1,5), Cover Me (1,1), Regroup (1,4), Stick Together (2,3), Need Backup (3,3), Taking Fire (1,6)
        if ((radio_page == 1 && (radio_slot == 1 || radio_slot == 4 || radio_slot == 5 || radio_slot == 6)) ||
            (radio_page == 2 && radio_slot == 3) ||
            (radio_page == 3 && radio_slot == 3)) {
            if (d2 <= 2200.0f * 2200.0f) {
                b.investigate_pos_g = player_pos_g;
                b.investigate_timer = 7.0f;
                b.goal_g = player_pos_g;
                b.force_repath_pending = true;
                if (d2 < best_d2) { best_d2 = d2; responder = b.name; }
            }
        } else if (radio_page == 1 && radio_slot == 3) {
            // Hold This Position
            if (d2 <= 1600.0f * 1600.0f) {
                b.investigate_pos_g = b.pos_g;
                b.investigate_timer = 8.0f;
                b.nav_path.clear();
                b.nav_waypoints.clear();
                if (d2 < best_d2) { best_d2 = d2; responder = b.name; }
            }
        } else if (radio_page == 2 && (radio_slot == 1 || radio_slot == 5)) {
            // Go Go Go / Storm the Front: release holds and push immediately
            b.investigate_timer = 0.0f;
            b.force_repath_pending = true;
            if (d2 < best_d2) { best_d2 = d2; responder = b.name; }
        }
    }
    return responder;
}

} // namespace gsr::world
