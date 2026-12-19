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

void CsMatchSystem::step_bots(
    const physics::BspCollisionWorld& col,
    Vec3 player_pos_g,
    Vec3 player_eye_g,
    u8 player_team,
    bool player_alive,
    bool frozen,
    f32 dt,
    CsMatchEvents& out_events
) {
    const f32 safe_dt = std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, 0.1f);
    if (safe_dt <= 0.0f || bots_.empty()) {
        return;
    }

    for (f32& cd : radio_cooldown_s_) {
        if (cd > 0.0f) {
            cd = std::max(0.0f, cd - safe_dt);
        }
    }

    // Always advance death timers for fallen bots so corpse animations/fades progress cleanly
    for (auto& bot : bots_) {
        if (!bot.alive) {
            bot.anim_state = CsBotAnimState::Dead;
            bot.death_timer += safe_dt;
            if (deathmatch_ffa_ && bot.death_timer >= 3.0f) {
                bot.alive = true;
                bot.health = 100.0f;
                bot.armor = 0.0f;
                bot.crouching = false;
                bot.anim_state = CsBotAnimState::Idle;
                bot.death_timer = 0.0f;
                bot.vel_g = {};
                bot.fire_cooldown = 0.25f;
                bot.reload_timer = 0.0f;
                bot.reaction_timer = 0.0f;
                bot.burst_timer = 0.0f;
                bot.burst_shots = 0;
                bot.alt_fire_cooldown = 1.2f;
                bot.has_active_target = false;
                bot.cached_enemy_visible = false;
                bot.cached_enemy_is_player = false;
                bot.cached_enemy_bot_id = -1;
                bot.nav_path.clear();
                bot.nav_waypoints.clear();
                bot.nav_path_idx = 0u;
                bot.repath_pending = false;
                bot.force_repath_pending = false;
                bot.coalition_goal_lock_timer = 0.0f;
                bot.active_satchels = 0;
                disarm_bot_satchels(bot.id);
                bot.pos_g = pick_dm_spawn(bot.pos_g, bot.yaw_rad);
                bot.last_pos_g = bot.pos_g;
                {
                    const i8 saved_m = bot.ai_agent.personality().morale;
                    bot.ai_agent.reset(bot.yaw_rad * (180.0f / math::kPi));
                    bot.ai_agent.personality().morale = saved_m;
                    if (settings_.bot_aggression >= 0.0f) bot.ai_agent.personality().aggression = settings_.bot_aggression;
                    if (settings_.bot_teamwork >= 0.0f) bot.ai_agent.personality().teamwork = settings_.bot_teamwork;
                }
                equip_bot_for_round(bot);
                assign_bot_goal(bot, pick_bot_goal(bot), true);
            }
        }
    }

    ai_sim_time_s_ += safe_dt;
    ++ai_tick_frame_;
    ai_nav_graph_.decay_danger(safe_dt);
    ai_nav_graph_.decay_reservations(safe_dt);
    ai_squads_[0].tick_prune(ai_sim_time_s_);
    ai_squads_[1].tick_prune(ai_sim_time_s_);
    if (deathmatch_ffa_ && !dm_pickups_.empty()) {
        dm_item_tracker_.sync_from_pickups(dm_pickups_, ai_sim_time_s_);
    }

    if (settings_.bot_pose_freeze) {
        return;
    }

    if (frozen || settings_.bot_stop) {
        for (auto& bot : bots_) {
            if (bot.alive && !bot.pose_frozen) {
                bot.vel_g = {};
                bot.anim_state = CsBotAnimState::Idle;
            }
        }
        return;
    }

    // Build shared smoke volumes + AI world view + live target list for Perception & DM Bounty Coalition
    std::vector<ai::SmokeVolume> active_smokes;
    for (const auto& g : grenades_) {
        if (g.kind == CsGrenade::Kind::Smoke && g.detonated && g.smoke_life_s > 0.0f) {
            active_smokes.push_back({g.pos_g, kSmokeRadius, std::clamp(g.smoke_life_s / 3.0f, 0.25f, 1.0f)});
        }
    }
    BspAiWorldView ai_world(col, ai_sim_time_s_, active_smokes);

    std::vector<ai::BotTargetView> ai_targets;
    ai_targets.reserve(bots_.size() + 1u);
    {
        ai::BotTargetView pv{};
        pv.entity_id = 0; // Human player sentinel
        pv.team = player_team;
        pv.alive = player_alive;
        pv.crouched = player_crouched_;
        // Normalize crouched PlayerMove Hull-3 center (feet+18u) to canonical CsBot reference (feet+36u)
        pv.origin_g = {
            player_pos_g.x,
            player_pos_g.y,
            player_crouched_ ? (player_pos_g.z + 18.0f) : player_pos_g.z
        };
        pv.velocity_g = player_vel_g_;
        pv.health = player_alive ? std::max(1.0f, player_health_) : 0.0f;
        pv.armor = player_alive ? std::max(0.0f, player_armor_) : 0.0f;
        pv.weapon_threat = std::max(0.25f, player_weapon_threat_);
        pv.light_level = std::clamp(player_light_level_, 0.0f, 1.0f);
        pv.muzzle_flashing = player_muzzle_flashing_;
        pv.frags = player_frags_;
        pv.kill_streak = player_kill_streak_;
        ai_targets.push_back(pv);
    }
    for (const auto& ob : bots_) {
        ai::BotTargetView bv{};
        bv.entity_id = ob.id;
        bv.team = ob.team;
        bv.alive = ob.alive;
        bv.crouched = ob.crouching;
        bv.muzzle_flashing = (ob.shoot_pose_hold_s > 0.12f);
        bv.origin_g = ob.pos_g;
        bv.velocity_g = ob.vel_g;
        bv.health = ob.health;
        bv.armor = ob.armor;
        bv.weapon_threat = (ob.weapon_classname == "weapon_awp" || ob.weapon_classname == "weapon_rpg") ? 1.8f : 1.0f;
        bv.frags = ob.kills;
        bv.kill_streak = ob.kill_streak;
        ai_targets.push_back(bv);
    }

    if (col.valid()) {
        last_nav_col_ = &col;
    }

    // HL1 Deathmatch ONLY: Anti-Snowball Bounty Coalition against a dominant top fragger.
    // Strictly disabled in Counter-Strike (!deathmatch_ffa_) and non-HL1 DM modes (#32).
    i32 active_bounty_id = -1;
    f32 coalition_truce = 1.0f;
    bool bounty_just_activated = false;
    if (deathmatch_ffa_ && bounty_coalition_enabled_) {
        ai::BountyCoalitionConfig bcfg{};
        if (ai_squads_[0].update_dm_bounty_coalition(ai_targets, ai_sim_time_s_, bcfg)) {
            const i32 bid = ai_squads_[0].bounty().target_entity_id;
            std::string_view leader_name = player_name_;
            if (bid > 0) {
                if (const CsBot* lb = find_bot(bid)) leader_name = lb->name;
            }
            (void)ai_squads_[0].request_bark(ai::BarkEvent::BountyTarget, -1, bid, ai_sim_time_s_);
            out_events.hud_messages.push_back(
                ai::format_bounty_callout(leader_name, ai_squads_[0].bounty().target_frags)
            );
        }
        if (ai_squads_[0].bounty().active) {
            active_bounty_id = ai_squads_[0].bounty().target_entity_id;
            coalition_truce = bcfg.truce_aggro_scale;
            bounty_just_activated = (!prev_bounty_active_ || prev_bounty_target_id_ != active_bounty_id);
        }
    } else {
        ai_squads_[0].clear_bounty();
        ai_squads_[1].clear_bounty();
    }
    prev_bounty_active_ = (active_bounty_id >= 0);
    prev_bounty_target_id_ = active_bounty_id;

    // bot_freeze: freeze movement while allowing human-like spring aim tracking (yaw + torso pitch)!
    if (settings_.bot_freeze) {
        for (auto& bot : bots_) {
            if (!bot.alive || bot.pose_frozen) continue;
            bot.vel_g = {};
            if (bot.forced_crouch_active) {
                bot.crouching = bot.forced_crouch_value;
            }
            if (bot.reload_timer <= 0.0f && bot.shoot_pose_hold_s <= 0.0f) {
                bot.anim_state = bot.crouching ? CsBotAnimState::Crouch : CsBotAnimState::Idle;
            }
            const f32 eye_off = bot.crouching ? 12.0f : kEyeHeightOffset;
            const Vec3 eye{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + eye_off};
            bot.ai_agent.perception().update_vision(
                ai_world, bot.ai_agent.personality(), bot.id, bot.team, deathmatch_ffa_,
                eye, bot.ai_agent.motor().yaw_deg(), bot.ai_agent.motor().pitch_deg(),
                ai_targets, safe_dt, active_bounty_id, coalition_truce
            );
            if (const auto* tm = bot.ai_agent.perception().select_primary_target(ai_sim_time_s_)) {
                bool tm_crouched = false;
                for (const auto& tv : ai_targets) {
                    if (tv.entity_id == tm->entity_id) {
                        tm_crouched = tv.crouched;
                        break;
                    }
                }
                const f32 aim_z = tm_crouched ? -5.0f : 22.0f;
                bot.ai_agent.motor().step_aim(
                    bot.ai_agent.personality(), eye,
                    {tm->last_known_pos_g.x, tm->last_known_pos_g.y, tm->last_known_pos_g.z + aim_z},
                    0.0f, 0.0f, safe_dt, bot.ai_agent.rng_state()
                );
                bot.yaw_rad = bot.ai_agent.motor().yaw_deg() * (math::kPi / 180.0f);
                bot.aim_pitch_rad = std::clamp(-bot.ai_agent.motor().pitch_deg() * (math::kPi / 180.0f), -0.7854f, 0.7854f);
            }
        }
        return;
    }

    // Lazily build BSP NavGraph on first active tick if not already built
    if (ai_nav_graph_.empty() && nav_nodes_.empty() && !nav_build_attempted_ && col.valid()) {
        build_nav_graph(col);
        if (!ai_nav_graph_.empty() || !nav_nodes_.empty()) {
            for (auto& bot : bots_) {
                if (bot.alive && bot.nav_path.empty() && vec_dist_xy(bot.pos_g, bot.goal_g) > kNavGoalThreshold) {
                    assign_bot_goal(bot, bot.goal_g);
                }
            }
        }
    }

    // Difficulty parameters: Easy(0), Normal(1), Hard(2), Expert(3)
    constexpr std::array<f32, 4> kReactionTimes = {{0.45f, 0.28f, 0.16f, 0.08f}};
    constexpr std::array<f32, 4> kBaseAccuracy  = {{0.24f, 0.40f, 0.58f, 0.76f}};
    constexpr std::array<f32, 4> kHeadshotRate  = {{0.06f, 0.13f, 0.22f, 0.34f}};
    constexpr std::array<f32, 4> kFireRateScale = {{1.55f, 1.25f, 1.05f, 0.92f}};
    constexpr std::array<f32, 4> kCrouchChance  = {{0.00f, 0.25f, 0.40f, 0.55f}};

    const std::size_t diff_idx = static_cast<std::size_t>(std::clamp(settings_.bot_difficulty, 0, 3));
    const f32 reaction_base = kReactionTimes[diff_idx];
    const f32 base_acc = kBaseAccuracy[diff_idx];
    (void)kHeadshotRate;
    const f32 rof_scale = kFireRateScale[diff_idx];
    const f32 crouch_chance = kCrouchChance[diff_idx];

    struct StepBotsBudgetScope {
        bool& flag;
        u32& solves;
        ~StepBotsBudgetScope() { flag = false; solves = 0u; }
    } budget_scope{in_step_bots_, path_solves_this_tick_};
    in_step_bots_ = true;
    path_solves_this_tick_ = 0u;

    // Drain up to 3 deferred A* path solves round-robin before stepping movement (Top-10 Opt #3)
    if (!bots_.empty()) {
        for (std::size_t k = 0; k < bots_.size() && path_solves_this_tick_ < 3u; ++k) {
            const std::size_t rri = (path_solve_rr_cursor_ + k) % bots_.size();
            if (bots_[rri].alive && bots_[rri].repath_pending) {
                ++path_solves_this_tick_;
                execute_bot_repath(bots_[rri]);
                path_solve_rr_cursor_ = (rri + 1u) % bots_.size();
            }
        }
    }

    for (std::size_t i = 0; i < bots_.size(); ++i) {
        CsBot& bot = bots_[i];
        if (!bot.alive || bot.pose_frozen) {
            continue;
        }
        if (bot.puppeteer_hold_timer > 0.0f) {
            bot.puppeteer_hold_timer = std::max(0.0f, bot.puppeteer_hold_timer - safe_dt);
        }
        if (bot.forced_crouch_active) {
            bot.crouching = bot.forced_crouch_value;
        }
        if (bot.puppeteer_use_once) {
            bot.puppeteer_use_once = false;
            out_events.bot_use_positions_g.push_back(bot.pos_g);
        }

        const auto wstats = weapon_stats_for(bot.weapon_classname);
        bot.weapon_worldmodel = wstats.worldmodel;
        if (bot.max_clip <= 0 && wstats.clip_size > 0) {
            bot.max_clip = static_cast<i32>(wstats.clip_size);
        }

        if (bot.fire_cooldown > 0.0f) {
            bot.fire_cooldown = std::max(0.0f, bot.fire_cooldown - safe_dt);
        }
        if (bot.blind_timer > 0.0f) {
            bot.blind_timer = std::max(0.0f, bot.blind_timer - safe_dt);
        }
        if (bot.detour_timer > 0.0f) {
            bot.detour_timer = std::max(0.0f, bot.detour_timer - safe_dt);
        }
        if (bot.burst_timer > 0.0f) {
            bot.burst_timer = std::max(0.0f, bot.burst_timer - safe_dt);
        }
        if (bot.grenade_cooldown > 0.0f) {
            bot.grenade_cooldown = std::max(0.0f, bot.grenade_cooldown - safe_dt);
        }
        if (bot.alt_fire_cooldown > 0.0f) {
            bot.alt_fire_cooldown = std::max(0.0f, bot.alt_fire_cooldown - safe_dt);
        }
        if (bot.satchel_cooldown > 0.0f) {
            bot.satchel_cooldown = std::max(0.0f, bot.satchel_cooldown - safe_dt);
        }
        if (bot.coalition_clear_timer > 0.0f) {
            bot.coalition_clear_timer = std::max(0.0f, bot.coalition_clear_timer - safe_dt);
        }
        if (bot.coalition_goal_lock_timer > 0.0f) {
            bot.coalition_goal_lock_timer = std::max(0.0f, bot.coalition_goal_lock_timer - safe_dt);
        }
        if (bot.investigate_timer > 0.0f) {
            bot.investigate_timer = std::max(0.0f, bot.investigate_timer - safe_dt);
        }
        if (bot.los_check_timer > 0.0f) {
            bot.los_check_timer = std::max(0.0f, bot.los_check_timer - safe_dt);
        }
        if (bot.path_recalc_timer > 0.0f) {
            bot.path_recalc_timer = std::max(0.0f, bot.path_recalc_timer - safe_dt);
        }
        if (bot.reload_timer > 0.0f) {
            bot.reload_timer -= safe_dt;
            if (bot.reload_timer <= 0.0f) {
                bot.reload_timer = 0.0f;
                const i32 target_clip = (bot.max_clip > 0) ? bot.max_clip : static_cast<i32>(wstats.clip_size);
                if (deathmatch_ffa_) {
                    const std::size_t aidx = static_cast<std::size_t>(bot.active_dm_weapon);
                    if (aidx < bot.dm_inventory.size()) {
                        auto& slot = bot.dm_inventory[aidx];
                        const i32 need = std::max(0, target_clip - std::max(0, bot.clip));
                        const i32 take = std::min(need, std::max(0, slot.reserve));
                        slot.reserve -= take;
                        bot.clip = std::max(0, bot.clip) + take;
                        slot.clip = bot.clip;
                    }
                } else {
                    bot.clip = target_clip;
                }
            }
        }
        if (bot.ambush_timer > 0.0f) {
            bot.ambush_timer = std::max(0.0f, bot.ambush_timer - safe_dt);
        }
        if (bot.ambush_cooldown > 0.0f) {
            bot.ambush_cooldown = std::max(0.0f, bot.ambush_cooldown - safe_dt);
        }
        if (bot.goal_commit_timer > 0.0f) {
            bot.goal_commit_timer = std::max(0.0f, bot.goal_commit_timer - safe_dt);
        }
        if (bot.failed_pickup_cooldown > 0.0f) {
            bot.failed_pickup_cooldown = std::max(0.0f, bot.failed_pickup_cooldown - safe_dt);
            if (bot.failed_pickup_cooldown <= 0.0f) {
                bot.last_failed_pickup_id = -1;
            }
        }
        if (bot.crouch_jump_hold_timer > 0.0f) {
            bot.crouch_jump_hold_timer = std::max(0.0f, bot.crouch_jump_hold_timer - safe_dt);
        }
        bot.upper_anim_time_s = std::min(bot.upper_anim_time_s + safe_dt, 60.0f);
        if (bot.shoot_pose_hold_s > 0.0f) {
            bot.shoot_pose_hold_s = std::max(0.0f, bot.shoot_pose_hold_s - safe_dt);
        }
        bot.stealth_walking = false;
        bot.forced_crouch_ceiling = false;

        // 1. Unified 10 Hz staggered PerceptionSystem vision (strict forward elliptical FOV — fixes #42 rear-vision bug!)
        const f32 eye_z_off = bot.crouching ? 12.0f : kEyeHeightOffset;
        const Vec3 bot_eye{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + eye_z_off};
        bool has_enemy = false;
        bool enemy_is_player = false;
        bool enemy_crouched = false;
        i32 enemy_bot_id = -1;
        Vec3 enemy_pos{};
        const f32 max_sight_range = std::min(wstats.max_range, kBotMaxSightRange);
        f32 best_enemy_dist = max_sight_range;
        const bool coalition_member = (deathmatch_ffa_ && active_bounty_id >= 0 && bot.id != active_bounty_id);
        const u8 sq_slot_early = (bot.team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;

        if (bot.blind_timer > 0.0f) {
            bot.cached_enemy_visible = false;
            bot.cached_enemy_is_player = false;
            bot.cached_enemy_bot_id = -1;
        } else {
            if (bot.los_check_timer <= 0.0f) {
                static constexpr f32 kVisionStepS = 0.095f;
                bot.los_check_timer = kVisionStepS;
                const f32 vis_dt = std::max(safe_dt, kVisionStepS);
                const f32 look_yaw_deg = bot.yaw_rad * (180.0f / math::kPi);
                bot.ai_agent.perception().update_vision(
                    ai_world, bot.ai_agent.personality(), bot.id, bot.team, deathmatch_ffa_,
                    bot_eye, look_yaw_deg, bot.ai_agent.motor().pitch_deg(),
                    ai_targets, vis_dt, active_bounty_id, coalition_truce
                );

                // Ingest shared squad radio / coalition LKP reports into non-visible awareness
                std::array<ai::SquadThreatRecord, ai::SquadBlackboard::kMaxThreats> shared_threats{};
                const std::size_t n_shared = ai_squads_[sq_slot_early].collect_deliverable_threats(ai_sim_time_s_, shared_threats);
                for (std::size_t sti = 0; sti < n_shared; ++sti) {
                    if (shared_threats[sti].reporter_id == bot.id) continue;
                    if (coalition_member && shared_threats[sti].target_entity_id != active_bounty_id) continue;
                    bot.ai_agent.perception().ingest_shared_threat(
                        shared_threats[sti].target_entity_id,
                        0u,
                        shared_threats[sti].pos_g,
                        shared_threats[sti].report_time_s,
                        0.55f
                    );
                }
            }

            // Select primary forward-FOV visible threat (never shootingfellow coalition hunters during active bounty!)
            const ai::ThreatMemory* chosen_tm = nullptr;
            if (const ai::ThreatMemory* prim = bot.ai_agent.perception().select_primary_target(ai_sim_time_s_)) {
                if (!coalition_member || prim->entity_id == active_bounty_id) {
                    chosen_tm = prim;
                }
            }
            if (chosen_tm == nullptr && coalition_member) {
                for (const auto& tm : bot.ai_agent.perception().threats()) {
                    if (tm.entity_id == active_bounty_id && (tm.visible_now || (ai_sim_time_s_ - tm.last_seen_time_s) <= 2.5f)) {
                        chosen_tm = &tm;
                        break;
                    }
                }
            }

            if (chosen_tm != nullptr && chosen_tm->visible_now) {
                if (chosen_tm->entity_id == 0) {
                    if (player_alive && (deathmatch_ffa_ || (player_team != kCsTeamNone && player_team != bot.team))) {
                        const f32 d = vec_dist(bot_eye, player_eye_g);
                        if (d <= max_sight_range) {
                            has_enemy = true;
                            enemy_is_player = true;
                            enemy_bot_id = -1;
                            enemy_pos = player_pos_g;
                            best_enemy_dist = d;
                        }
                    }
                } else if (const CsBot* tb = find_bot(chosen_tm->entity_id); tb != nullptr && tb->alive) {
                    if ((!coalition_member || tb->id == active_bounty_id) &&
                        (deathmatch_ffa_ || tb->team != bot.team)) {
                        const f32 d = vec_dist(bot.pos_g, tb->pos_g);
                        if (d <= max_sight_range) {
                            has_enemy = true;
                            enemy_is_player = false;
                            enemy_crouched = tb->crouching;
                            enemy_bot_id = tb->id;
                            enemy_pos = tb->pos_g;
                            best_enemy_dist = d;
                        }
                    }
                }
            } else if (chosen_tm != nullptr && !chosen_tm->visible_now &&
                       (ai_sim_time_s_ - chosen_tm->last_seen_time_s) <= 3.0f) {
                // Lost sight or received squad callout / back-hit impulse: orient & investigate LKP
                const Vec3 lkp = ai::PerceptionSystem::extrapolate_lkp(*chosen_tm, ai_sim_time_s_);
                bot.investigate_pos_g = lkp;
                bot.investigate_timer = std::max(bot.investigate_timer, 2.0f);
            }

            bot.cached_enemy_visible = has_enemy;
            bot.cached_enemy_is_player = enemy_is_player;
            bot.cached_enemy_bot_id = enemy_bot_id;
            if (has_enemy) {
                bot.cached_enemy_pos_g = enemy_pos;
            }
        }

        const bool had_target = bot.has_active_target;
        bot.has_active_target = has_enemy;
        if (has_enemy) {
            bot.investigate_timer = 0.0f;
            bot.ambush_timer = 0.0f;
            if (!had_target) {
                try_play_radio(bot.team, "radio/enemys.wav", bot.pos_g, out_events);
            }
        }

        // 1b. HL1 DM: Dynamic weapon-range switching & dry-weapon fallback (zero free ammo!)
        if (deathmatch_ffa_ && bot.reload_timer <= 0.0f) {
            const std::size_t cur_idx = static_cast<std::size_t>(bot.active_dm_weapon);
            if (cur_idx < bot.dm_inventory.size() && bot.dm_inventory[cur_idx].owned) {
                bot.dm_inventory[cur_idx].clip = std::max(0, bot.clip);
            }
            const f32 eval_dist = has_enemy ? best_enemy_dist : 450.0f;
            const WeaponId desired_w = select_best_dm_weapon(bot, eval_dist);
            if (desired_w != bot.active_dm_weapon) {
                switch_bot_dm_weapon(bot, desired_w);
            }
        }
        const auto cur_wstats = weapon_stats_for(bot.weapon_classname);
        bot.weapon_worldmodel = cur_wstats.worldmodel;
        if (bot.max_clip <= 0 && cur_wstats.clip_size > 0) {
            bot.max_clip = static_cast<i32>(cur_wstats.clip_size);
        }

        // 1c. Per-tick Dynamic Confidence (0..1) + local NavGraph geometry telemetry
        {
            ai::BotConfidenceBreakdown conf{};
            conf.vitals = std::clamp(
                (std::clamp(bot.health, 0.0f, 100.0f) / 100.0f) * 0.65f +
                (std::clamp(bot.armor, 0.0f, 100.0f) / 100.0f) * 0.35f,
                0.0f, 1.0f
            );

            if (deathmatch_ffa_) {
                const WeaponId best_w = select_best_dm_weapon(bot, has_enemy ? best_enemy_dist : 450.0f);
                const auto& bslot = bot.dm_inventory[static_cast<std::size_t>(best_w)];
                const auto bst = weapon_stats_for(dm_weapon_classname(best_w));
                const f32 ammo_full = (best_w == WeaponId::Crowbar)
                    ? 1.0f
                    : std::clamp(
                          static_cast<f32>(bslot.clip + bslot.reserve) /
                              static_cast<f32>(std::max(1, bst.clip_size + bst.reserve_size / 2)),
                          0.15f, 1.0f
                      );
                conf.weapon = std::clamp(dm_weapon_tier_score(best_w) * (0.55f + 0.45f * ammo_full), 0.08f, 1.0f);
            } else {
                const f32 base_w = cur_wstats.is_melee ? 0.15f : (cur_wstats.is_primary ? 0.85f : 0.45f);
                const f32 clip_f = (bot.max_clip > 0)
                    ? std::clamp(static_cast<f32>(bot.clip) / static_cast<f32>(bot.max_clip), 0.25f, 1.0f)
                    : 1.0f;
                conf.weapon = std::clamp(base_w * (0.65f + 0.35f * clip_f), 0.10f, 1.0f);
            }

            int nearby_allies = 0;
            int nearby_enemies = 0;
            for (const auto& ob : bots_) {
                if (!ob.alive || ob.id == bot.id) continue;
                const f32 d = vec_dist(bot.pos_g, ob.pos_g);
                if (d > 620.0f) continue;
                const bool is_ally = deathmatch_ffa_
                    ? (coalition_member && ob.id != active_bounty_id)
                    : (ob.team == bot.team);
                if (is_ally && d <= 540.0f) {
                    ++nearby_allies;
                } else if (!is_ally) {
                    ++nearby_enemies;
                }
            }
            if (player_alive && vec_dist(bot.pos_g, player_pos_g) <= 620.0f) {
                const bool player_is_ally = (!deathmatch_ffa_ && player_team != kCsTeamNone && player_team == bot.team);
                if (player_is_ally) ++nearby_allies;
                else ++nearby_enemies;
            }
            if (has_enemy && nearby_enemies == 0) nearby_enemies = 1;
            conf.allies = std::clamp(0.50f + 0.18f * static_cast<f32>(nearby_allies - nearby_enemies), 0.10f, 1.0f);

            bot.current_nav_node = -1;
            bot.local_exposure = 0.0f;
            bot.local_danger = 0.0f;
            bot.near_cover = false;
            f32 terrain_val = 0.50f;
            if (!ai_nav_graph_.empty()) {
                const i32 nn = ai_nav_graph_.nearest_node(bot.pos_g, nullptr, 256.0f);
                bot.current_nav_node = nn;
                if (nn >= 0) {
                    const auto& n = ai_nav_graph_.node(nn);
                    bot.local_exposure = std::clamp(ai::compute_lane_exposure_score(n), 0.0f, 1.0f);
                    const u8 d_slot = (bot.team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;
                    bot.local_danger = std::clamp(n.danger[d_slot], 0.0f, 1.0f);
                    bot.near_cover = ((n.flags & ai::NavNodeFlags::kCoverSpot) != 0u);
                    if (bot.near_cover) terrain_val += 0.18f;
                    terrain_val -= bot.local_exposure * 0.24f;
                    terrain_val -= bot.local_danger * 0.28f;
                }
            }
            if (has_enemy) {
                const f32 z_adv = std::clamp((bot.pos_g.z - enemy_pos.z) / 128.0f, -0.20f, 0.20f);
                terrain_val += z_adv;
            }
            conf.terrain = std::clamp(terrain_val, 0.05f, 1.0f);

            const f32 since_hit = ai_sim_time_s_ - bot.last_damage_taken_s;
            const f32 recent_panic = (since_hit >= 0.0f && since_hit < 2.2f)
                ? (0.28f * (1.0f - since_hit / 2.2f))
                : 0.0f;
            const f32 morale_norm = static_cast<f32>(bot.ai_agent.personality().morale) * 0.08f;
            const f32 streak_bonus = static_cast<f32>(std::min(bot.kill_streak, 4)) * 0.06f;
            conf.momentum = std::clamp(0.50f + morale_norm + streak_bonus - recent_panic, 0.05f, 1.0f);

            const f32 blended =
                0.30f * conf.vitals +
                0.25f * conf.weapon +
                0.15f * conf.allies +
                0.15f * conf.terrain +
                0.15f * conf.momentum;
            if (bot.confidence_override >= 0.0f) {
                conf.total = std::clamp(bot.confidence_override, 0.0f, 1.0f);
                conf.override_active = true;
            } else {
                conf.total = std::clamp(blended, 0.0f, 1.0f);
                conf.override_active = false;
            }
            bot.confidence = conf;
        }

        // 2. Objective interactions (Dropped C4 pickup / bomb plant / defuse / hostage escort)
        bool busy_with_objective = false;

        // T bot picking up dropped C4
        if (bot.team == kCsTeamT && !bot.has_c4 && !bomb_.c4_planted && !bomb_.player_has_c4) {
            for (auto dw_it = dropped_weapons_.begin(); dw_it != dropped_weapons_.end(); ++dw_it) {
                if (dw_it->is_c4 && dw_it->pickup_cooldown_s <= 0.0f &&
                    vec_dist(bot.pos_g, dw_it->pos_g) <= kPickupRadius) {
                    bot.has_c4 = true;
                    push_sound(out_events, "items/gunpickup2.wav", dw_it->pos_g, 0.85f, true);
                    dropped_weapons_.erase(dw_it);
                    if (!bomb_sites_.empty()) {
                        assign_bot_goal(bot, pick_bot_goal(bot));
                    }
                    break;
                }
            }
        }

        const bool nearby_threat = has_enemy && (best_enemy_dist < 420.0f);
        if (step_bot_plant(bot, col, nearby_threat, safe_dt, out_events)) {
            busy_with_objective = true;
        }
        if (step_bot_defuse(bot, nearby_threat, safe_dt, out_events)) {
            busy_with_objective = true;
        }

        // CT bot tagging nearby unrescued hostage
        if (bot.team == kCsTeamCT && !hostages_.empty()) {
            for (auto& h : hostages_) {
                if (h.alive && !h.rescued && !h.is_chicken && !h.following_player && h.following_bot_id < 0 &&
                    vec_dist(bot.pos_g, h.origin_g) <= kHostageUseRange) {
                    h.following_bot_id = bot.id;
                    if (!rescue_zones_.empty()) {
                        assign_bot_goal(bot, rescue_zones_[0].center_g);
                    }
                    push_sound(out_events, kHostageSounds[next_rand() % kHostageSounds.size()], h.origin_g, 0.85f, true);
                    break;
                }
            }
        }

        // 3. Combat engagement (reaction delay, grenades, controlled bursts, reloads)
        bool fired_this_tick = false;
        bool want_counter_strafe = false;
        const u8 sq_slot = (bot.team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;
        // Note: 360-degree bounty omniscient override removed (#42) — coalition hunters use PerceptionSystem forward FOV + shared LKP + corner audio!

        if (has_enemy) {
            const i32 target_id = enemy_is_player ? 0 : enemy_bot_id;
            ai_squads_[sq_slot].report_threat(bot.id, target_id, enemy_pos, {}, ai_sim_time_s_, 0.25f);
            const f32 aim_z_off = enemy_crouched ? -5.0f : ((diff_idx >= 2u) ? 23.0f : 16.0f);
            const Vec3 enemy_vel = enemy_is_player
                ? player_vel_g_
                : ((enemy_bot_id >= 0 && find_bot(enemy_bot_id) != nullptr) ? find_bot(enemy_bot_id)->vel_g : Vec3{});
            ai::LeadAimRequest lead_req{};
            lead_req.shooter_eye_g = bot_eye;
            lead_req.target_pos_g = {enemy_pos.x, enemy_pos.y, enemy_pos.z + aim_z_off};
            lead_req.target_vel_g = enemy_vel;
            if (bot.weapon_classname == "weapon_rpg") {
                lead_req.projectile_speed = 1200.0f;
                lead_req.blast_radius = 220.0f;
            } else if (bot.weapon_classname == "weapon_crossbow") {
                lead_req.projectile_speed = 2000.0f;
                lead_req.gravity = 120.0f;
            }
            const Vec3 lead_pt = ai::HumanMotor::compute_lead_aim(lead_req, &ai_world, bot.id).aim_point_g;
            bot.ai_agent.motor().push_target_sample(lead_pt, ai_sim_time_s_, target_id);
            const Vec3 lagged = bot.ai_agent.motor().sample_lagged_target(
                ai_sim_time_s_, bot.ai_agent.personality().tracking_lag_s, lead_pt
            );
            bot.ai_agent.motor().step_aim(
                bot.ai_agent.personality(), bot_eye, lagged,
                0.0f, 0.0f, safe_dt, bot.ai_agent.rng_state()
            );
            bot.yaw_rad = bot.ai_agent.motor().yaw_deg() * (math::kPi / 180.0f);
            bot.aim_pitch_rad = std::clamp(-bot.ai_agent.motor().pitch_deg() * (math::kPi / 180.0f), -0.7854f, 0.7854f);
            bot.reaction_timer += safe_dt;
            const Vec3 to_enemy = math::sub(enemy_pos, bot.pos_g);

            // Update SquadBlackboard Engage1 / Trade slot & shadow peek state
            const bool is_engage1 = ai_squads_[sq_slot].reserve_slot(
                bot.id, target_id, ai::TacticalSlot::Engage1, ai_sim_time_s_, 3.5f
            );
            if (is_engage1) {
                const Vec3 fwd_xy{std::cos(bot.yaw_rad), std::sin(bot.yaw_rad), 0.0f};
                ai_squads_[sq_slot].update_engage1_shadow(
                    bot.id, target_id, bot.pos_g, fwd_xy, enemy_pos, ai_sim_time_s_
                );
                bot.tactical_intent = BotTacticalIntent::Engaging;
            } else if (ai_squads_[sq_slot].reserve_slot(
                           bot.id, target_id, ai::TacticalSlot::Trade, ai_sim_time_s_, 3.5f)) {
                bot.tactical_intent = BotTacticalIntent::Trading;
            }

            // v0.10.2 CS 1.6 Utility Lineup Planner (Pop-flash punished/LKP corners, Smoke sniper lanes, HE-flush)
            if (bot.reaction_timer >= reaction_base &&
                bot.reload_timer <= 0.0f &&
                bot.grenade_cooldown <= 0.0f &&
                (bot.has_he || bot.has_flash || bot.has_smoke)) {
                const f32 look_yaw_deg = bot.yaw_rad * (180.0f / math::kPi);
                const bool angle_punished = ai_squads_[sq_slot].is_angle_recently_punished(
                    bot.pos_g, look_yaw_deg, ai_sim_time_s_
                );
                f32 lane_exposure = 0.0f;
                if (!ai_nav_graph_.empty()) {
                    const i32 e_node = ai_nav_graph_.nearest_node(enemy_pos, nullptr, 256.0f);
                    if (e_node >= 0) {
                        lane_exposure = ai::compute_lane_exposure_score(ai_nav_graph_.node(e_node));
                    }
                }
                const bool stationary_or_lkp = ai_squads_[sq_slot].is_grenade_flush_ready(target_id, ai_sim_time_s_) ||
                                               (best_enemy_dist >= 320.0f);
                const Vec3 rough_dir = math::normalize({to_enemy.x, to_enemy.y, to_enemy.z + best_enemy_dist * 0.16f});
                bool throw_clear = true;
                if (col.valid()) {
                    const Vec3 probe_end = vec_add(bot_eye, vec_scale(rough_dir, 150.0f));
                    const physics::TraceResult gtr = col.trace_hull(bot_eye, probe_end, 0u);
                    throw_clear = (!gtr.all_solid && !gtr.start_solid && gtr.fraction >= 0.99f);
                }
                const ai::CsUtilityDecision udec = ai::plan_cs_utility_throw(
                    bot_eye,
                    enemy_pos,
                    best_enemy_dist,
                    bot.has_he,
                    bot.has_flash,
                    bot.has_smoke,
                    angle_punished,
                    lane_exposure,
                    stationary_or_lkp,
                    throw_clear
                );
                if (udec.should_throw) {
                    CsGrenade::Kind kind = CsGrenade::Kind::HE;
                    ai::BarkEvent bark_evt = ai::BarkEvent::ThrowingGrenade;
                    if (udec.kind == ai::CsUtilityKind::PopFlash) {
                        bot.has_flash = false;
                        kind = CsGrenade::Kind::Flashbang;
                        bark_evt = ai::BarkEvent::Flashing;
                        bot.tactical_intent = BotTacticalIntent::Flashing;
                    } else if (udec.kind == ai::CsUtilityKind::SmokeLane) {
                        bot.has_smoke = false;
                        kind = CsGrenade::Kind::Smoke;
                        bark_evt = ai::BarkEvent::Smoking;
                        bot.tactical_intent = BotTacticalIntent::Smoking;
                    } else {
                        bot.has_he = false;
                        kind = CsGrenade::Kind::HE;
                    }
                    throw_grenade(kind, bot_eye, udec.aim_dir_g, bot.team, bot.id, &col);
                    bot.grenade_cooldown = 8.0f;
                    bot.fire_cooldown = 0.65f;
                    (void)ai_squads_[sq_slot].request_bark(bark_evt, bot.id, target_id, ai_sim_time_s_);
                    push_sound(out_events, "radio/fireinhole.wav", bot.pos_g, 0.9f, true);
                    const std::size_t r_idx = (bot.team < radio_cooldown_s_.size())
                                                  ? static_cast<std::size_t>(bot.team)
                                                  : 0u;
                    radio_cooldown_s_[r_idx] = kRadioCooldownS;
                }
            }

            if (bot.reaction_timer >= reaction_base &&
                bot.reload_timer <= 0.0f &&
                bot.fire_cooldown <= 0.0f &&
                bot.burst_timer <= 0.0f) {
                if (cur_wstats.is_melee) {
                    if (best_enemy_dist <= cur_wstats.max_range) {
                        bot.fire_cooldown = cur_wstats.fire_interval * rof_scale;
                        fired_this_tick = true;
                        push_sound(out_events, resolve_bot_sound(cur_wstats.fire_sound), bot.pos_g, 0.8f, true);
                        if (enemy_is_player) {
                            out_events.player_damaged = true;
                            out_events.player_damage += cur_wstats.damage;
                            out_events.player_armor_penetration = cur_wstats.armor_pen;
                            out_events.last_damage_source_g = bot.pos_g;
                            out_events.player_attacker_bot_id = bot.id;
                            out_events.player_attacker_team = bot.team;
                            out_events.player_attacker_headshot = false;
                            out_events.player_attacker_name = bot.name;
                            out_events.player_attacker_weapon = cur_wstats.display_name;
                            out_events.player_attacker_weapon_classname = bot.weapon_classname;
                        } else if (enemy_bot_id >= 0) {
                            if (damage_bot(enemy_bot_id, cur_wstats.damage, false, bot.name, cur_wstats.display_name, out_events, cur_wstats.armor_pen, bot.team, &col, bot.weapon_classname, bot.id, bot.pos_g)) {
                                bot.kills += 1;
                                bot.kill_streak += 1;
                                ai::adjust_morale(bot.ai_agent.personality(), 1);
                                bot.money = std::min(16000, bot.money + 300);
                            }
                        }
                    }
                } else {
                    const auto start_reload_or_fallback = [&]() {
                        if (deathmatch_ffa_) {
                            const std::size_t aidx = static_cast<std::size_t>(bot.active_dm_weapon);
                            if (aidx < bot.dm_inventory.size()) {
                                bot.dm_inventory[aidx].clip = std::max(0, bot.clip);
                                if (bot.dm_inventory[aidx].reserve <= 0) {
                                    const WeaponId fallback_w = select_best_dm_weapon(bot, best_enemy_dist);
                                    if (fallback_w != bot.active_dm_weapon) {
                                        switch_bot_dm_weapon(bot, fallback_w);
                                        return;
                                    }
                                    switch_bot_dm_weapon(bot, WeaponId::Crowbar);
                                    return;
                                }
                            }
                        }
                        bot.reload_timer = kBotReloadDurationS;
                        bot.upper_anim_time_s = 0.0f;
                        bot.shoot_pose_hold_s = 0.0f;
                        bot.anim_state = CsBotAnimState::Reload;
                        push_sound(out_events, resolve_bot_sound("items/9mmclip1.wav"), bot.pos_g, 0.75f, true);
                        emit_ai_sound(&col, ai::SoundEvent{bot.pos_g, bot.id, bot.team, ai::SoundKind::Reload, 620.0f, ai_sim_time_s_});
                    };

                    if (bot.clip <= 0) {
                        start_reload_or_fallback();
                    } else {
                        // Split HL1 arena combat vs CS 1.6 fire discipline:
                        // Half-Life 1 weapons have zero movement-inaccuracy penalty, so HL1 DM bots run/strafe & fire
                        // continuously without CS counter-strafe stops or AK/M4 tap pauses!
                        ai::CsFireDecision cs_fd{};
                        if (deathmatch_ffa_) {
                            const f32 max_hl_err = (best_enemy_dist < 260.0f) ? 22.0f : (best_enemy_dist < 750.0f ? 13.0f : 8.5f);
                            cs_fd.should_fire = (bot.blind_timer <= 0.15f) &&
                                                (bot.reaction_timer >= reaction_base) &&
                                                (bot.ai_agent.motor().aim_error_deg() <= max_hl_err);
                            cs_fd.should_counter_strafe = false;
                            cs_fd.burst_pause = false;
                            cs_fd.recommended_burst_rounds = 999;
                        } else {
                            cs_fd = ai::evaluate_cs_fire_discipline(
                                best_enemy_dist,
                                bot.ai_agent.motor().aim_error_deg(),
                                bot.vel_g,
                                weapon_class_for(bot.weapon_classname),
                                bot.ai_agent.personality(),
                                bot.reaction_timer >= reaction_base,
                                true,
                                bot.blind_timer,
                                bot.burst_shots
                            );
                        }
                        want_counter_strafe = !deathmatch_ffa_ && cs_fd.should_counter_strafe;
                        if (!deathmatch_ffa_ && cs_fd.burst_pause) {
                            bot.burst_shots = 0;
                            bot.burst_timer = (cs_fd.fire_mode == ai::CsFireMode::Tap) ? 0.34f : 0.24f;
                        }
                        if (cs_fd.should_fire) {
                        // v0.10.0.1 (#27): Tactical Bot ALT-Fire (Shotgun double-blast, MP5 M203 grenade, Gauss charged shot, Crossbow zoom, CS burst)
                        bool used_alt_fire = false;
                        f32 alt_dmg_scale = 1.0f;
                        f32 alt_acc_scale = 1.0f;
                        std::string_view fire_snd = cur_wstats.fire_sound;

                        if (bot.alt_fire_cooldown <= 0.0f) {
                            if (bot.weapon_classname == "weapon_9mmar" &&
                                (!deathmatch_ffa_ || bot.mp5_grenades > 0) &&
                                best_enemy_dist >= 240.0f && best_enemy_dist <= 780.0f) {
                                const Vec3 throw_dir = math::normalize({
                                    to_enemy.x, to_enemy.y, to_enemy.z + best_enemy_dist * 0.14f
                                });
                                bool clear = true;
                                if (col.valid()) {
                                    const auto gtr = col.trace_hull(bot_eye, vec_add(bot_eye, vec_scale(throw_dir, 140.0f)), 0u);
                                    clear = (!gtr.all_solid && !gtr.start_solid && gtr.fraction >= 0.98f);
                                }
                                if (clear) {
                                    if (deathmatch_ffa_) {
                                        bot.mp5_grenades = std::max(0, bot.mp5_grenades - 1);
                                    }
                                    throw_grenade(CsGrenade::Kind::HE, bot_eye, throw_dir, bot.team, bot.id, &col);
                                    bot.alt_fire_cooldown = 6.5f;
                                    bot.fire_cooldown = 0.75f;
                                    fired_this_tick = true;
                                    push_sound(out_events, resolve_bot_sound("weapons/glauncher.wav"), bot.pos_g, 0.92f, true);
                                    emit_ai_sound(&col, ai::SoundEvent{bot.pos_g, bot.id, bot.team, ai::SoundKind::GunshotRifle, 1300.0f, ai_sim_time_s_});
                                    used_alt_fire = true;
                                }
                            } else if (bot.weapon_classname == "weapon_shotgun" &&
                                       best_enemy_dist <= 280.0f && bot.clip >= 2) {
                                bot.clip -= 2;
                                bot.fire_cooldown = 1.25f * rof_scale;
                                bot.alt_fire_cooldown = 2.0f;
                                alt_dmg_scale = 1.85f;
                                fire_snd = "weapons/dbarrel1.wav";
                                used_alt_fire = true;
                            } else if (bot.weapon_classname == "weapon_gauss" &&
                                       best_enemy_dist >= 260.0f && best_enemy_dist <= 1300.0f && bot.clip >= 4) {
                                bot.clip -= 4;
                                bot.fire_cooldown = 0.95f * rof_scale;
                                bot.alt_fire_cooldown = 3.5f;
                                alt_dmg_scale = 2.25f;
                                alt_acc_scale = 1.25f;
                                fire_snd = "weapons/electro4.wav";
                                used_alt_fire = true;
                            } else if (bot.weapon_classname == "weapon_crossbow" && best_enemy_dist > 450.0f) {
                                bot.clip -= 1;
                                bot.fire_cooldown = cur_wstats.fire_interval * rof_scale;
                                bot.alt_fire_cooldown = 1.4f;
                                alt_acc_scale = 1.35f;
                                used_alt_fire = true;
                            } else if ((bot.weapon_classname == "weapon_glock18" || bot.weapon_classname == "weapon_famas") &&
                                       best_enemy_dist <= 520.0f && bot.clip >= 3) {
                                bot.clip -= 3;
                                bot.fire_cooldown = 0.55f * rof_scale;
                                bot.alt_fire_cooldown = 1.6f;
                                alt_dmg_scale = 1.85f;
                                used_alt_fire = true;
                            }
                        }

                        if (!used_alt_fire) {
                            bot.clip -= 1;
                            bot.fire_cooldown = cur_wstats.fire_interval * rof_scale;
                        }
                        if (deathmatch_ffa_) {
                            const std::size_t aidx = static_cast<std::size_t>(bot.active_dm_weapon);
                            if (aidx < bot.dm_inventory.size()) {
                                bot.dm_inventory[aidx].clip = std::max(0, bot.clip);
                            }
                        }
                        if (!(used_alt_fire && bot.weapon_classname == "weapon_9mmar")) {
                            fired_this_tick = true;
                            push_sound(out_events, resolve_bot_sound(fire_snd), bot.pos_g, 0.88f, true);
                            emit_ai_sound(&col, ai::SoundEvent{bot.pos_g, bot.id, bot.team, ai::SoundKind::GunshotRifle, 1150.0f, ai_sim_time_s_});

                        if (!deathmatch_ffa_ && cur_wstats.is_primary && bot.weapon_classname != "weapon_awp") {
                            bot.burst_shots += 1;
                            const int burst_limit = std::max(1, cs_fd.recommended_burst_rounds);
                            if (bot.burst_shots >= burst_limit) {
                                bot.burst_shots = 0;
                                bot.burst_timer = (cs_fd.fire_mode == ai::CsFireMode::Tap) ? 0.34f : 0.24f;
                            }
                        }

                        fire_bot_ballistic_shot(
                            bot,
                            bot_eye,
                            cur_wstats,
                            col,
                            player_pos_g,
                            player_team,
                            player_alive,
                            base_acc,
                            alt_dmg_scale,
                            alt_acc_scale,
                            used_alt_fire,
                            out_events
                        );

                        if (bot.clip <= 0) {
                            start_reload_or_fallback();
                        }
                        }
                        }
                    }
                }
            }
        } else {
            // Coalition cooperative search: report cleared sectors so teammates sweep other areas (#30)
            if (deathmatch_ffa_ && active_bounty_id >= 0 && bot.id != active_bounty_id &&
                bot.coalition_clear_timer <= 0.0f) {
                ai_squads_[0].report_cleared_sector(bot.id, bot.pos_g, ai_sim_time_s_);
                bot.coalition_clear_timer = 1.5f;
            }
            // Reset reaction timer when target is lost so bots never instant-snap on frame 0
            bot.reaction_timer = 0.0f;
            bot.burst_shots = 0;
            bot.burst_timer = 0.0f;
            bot.aim_pitch_rad *= std::max(0.0f, 1.0f - safe_dt * 6.0f);
            if (!busy_with_objective) {
                bot.crouching = false;
            }
        }

        // 3b. Per-bot Utility AI evaluation (populates Confidence, Weapon Need, Pickup Utility & top-6 scores)
        i32 best_scavenge_idx = -1;
        f32 best_scavenge_score = 0.0f;
        u16 chosen_utility_action_id = static_cast<u16>(ai::DmActionId::RoamArena);
        {
            ai::UtilityContext uctx{};
            uctx.now_s = ai_sim_time_s_;
            uctx.health_norm = std::clamp(bot.health / 100.0f, 0.0f, 1.0f);
            uctx.armor_norm = std::clamp(bot.armor / 100.0f, 0.0f, 1.0f);
            uctx.ammo_norm = (bot.max_clip > 0) ? std::clamp(static_cast<f32>(bot.clip) / static_cast<f32>(bot.max_clip), 0.0f, 1.0f) : 1.0f;
            uctx.threat_awareness = has_enemy ? 1.0f : (bot.investigate_timer > 0.0f ? 0.45f : 0.0f);
            uctx.threat_proximity = has_enemy ? std::clamp(1.0f - best_enemy_dist / 1400.0f, 0.0f, 1.0f) : 0.0f;
            uctx.objective_urgency = bomb_.c4_planted ? std::clamp(1.0f - (bomb_.c4_timer_s / 45.0f), 0.35f, 1.0f) : (bot.has_c4 ? 0.85f : 0.40f);
            uctx.aggression = bot.ai_agent.personality().aggression;
            uctx.confidence = bot.confidence.total;
            if (deathmatch_ffa_) {
                const f32 best_tier = dm_weapon_tier_score(select_best_dm_weapon(bot, 450.0f));
                uctx.weapon_need = std::clamp(1.0f - best_tier, 0.0f, 1.0f);
                best_scavenge_idx = select_best_dm_pickup_index(bot, 1100.0f, best_scavenge_score);
                uctx.pickup_utility = std::clamp(best_scavenge_score, 0.0f, 1.0f);
            }
            if (bot.blind_timer > 0.0f) uctx.interrupts |= ai::InterruptBits::kGrenadeIncoming;
            if (deathmatch_ffa_ && dm_hazard_monitor_.is_siren_active(dm_hazards_, ai_sim_time_s_)) {
                uctx.interrupts |= ai::InterruptBits::kHazardShelter;
            }
            if (deathmatch_ffa_ && active_bounty_id >= 0 && bot.id != active_bounty_id) {
                if (bounty_just_activated) {
                    uctx.interrupts |= ai::InterruptBits::kBountyActivated;
                }
                uctx.bounty_urgency = 0.95f;
            }
            const auto actions = deathmatch_ffa_ ? ai::dm_arena_actions() : ai::cs_tactical_actions();
            chosen_utility_action_id = bot.ai_agent.brain().evaluate(uctx, actions).action_id;
            bot.last_awareness_pct = uctx.threat_awareness * 100.0f;

            std::array<BotUtilityTop3Entry, 6> top6{};
            for (const auto& act : actions) {
                const f32 sc = ai::UtilityBrain::score_action(act, uctx, 0.0f);
                for (std::size_t k = 0; k < top6.size(); ++k) {
                    if (sc > top6[k].score) {
                        for (std::size_t s = top6.size() - 1u; s > k; --s) {
                            top6[s] = top6[s - 1u];
                        }
                        top6[k] = {act.name, sc};
                        break;
                    }
                }
            }
            bot.utility_scores = top6;
            bot.top3_utility = {top6[0], top6[1], top6[2]};

            // Sync winning UtilityBrain action into live bot tactical_intent & steering
            if (!busy_with_objective && bot.puppeteer_hold_timer <= 0.0f && !bot.saving_weapon) {
                if (!deathmatch_ffa_) {
                    const auto cs_act = static_cast<ai::CsActionId>(chosen_utility_action_id);
                    if (cs_act == ai::CsActionId::RetreatFlashed) {
                        bot.tactical_intent = BotTacticalIntent::Retreating;
                    } else if (cs_act == ai::CsActionId::EngageEnemy) {
                        bot.tactical_intent = BotTacticalIntent::Engaging;
                    } else if (cs_act == ai::CsActionId::TradeTeammate) {
                        bot.tactical_intent = BotTacticalIntent::Trading;
                    } else if (cs_act == ai::CsActionId::FlankEnemy) {
                        bot.tactical_intent = BotTacticalIntent::Flanking;
                    } else if (cs_act == ai::CsActionId::InvestigateSound) {
                        bot.tactical_intent = BotTacticalIntent::Rotating;
                        if (const auto* hs = bot.ai_agent.perception().strongest_recent_sound(ai_sim_time_s_, 3.0f);
                            hs != nullptr && vec_dist_xy(bot.goal_g, hs->estimated_pos_g) > 64.0f) {
                            bot.investigate_pos_g = hs->estimated_pos_g;
                            bot.investigate_timer = std::max(bot.investigate_timer, 2.0f);
                            assign_bot_goal(bot, hs->estimated_pos_g, false);
                        }
                    } else if (cs_act == ai::CsActionId::ObjectivePlantDefuse && bomb_.c4_planted) {
                        bot.tactical_intent = (bot.team == kCsTeamCT) ? BotTacticalIntent::Defusing : BotTacticalIntent::Planting;
                    }
                } else {
                    const auto dm_act = static_cast<ai::DmActionId>(chosen_utility_action_id);
                    if (dm_act == ai::DmActionId::FightingRetreat) {
                        bot.tactical_intent = BotTacticalIntent::Retreating;
                    } else if (dm_act == ai::DmActionId::EngageTarget) {
                        bot.tactical_intent = BotTacticalIntent::Engaging;
                    } else if (dm_act == ai::DmActionId::HuntBountyLeader) {
                        bot.tactical_intent = BotTacticalIntent::HuntingBounty;
                    } else if (dm_act == ai::DmActionId::ShelterFromHazard) {
                        bot.tactical_intent = BotTacticalIntent::BunkerRush;
                    } else if (dm_act == ai::DmActionId::SeekHealthArmor || dm_act == ai::DmActionId::SeekPowerWeapon) {
                        bot.tactical_intent = BotTacticalIntent::Scavenging;
                    }
                }
            }
        }

        // 3c. CS 1.6 Save-Weapon evaluation when retake is unwinnable
        if (!deathmatch_ffa_ && bot.team == kCsTeamCT && bomb_.c4_planted && !busy_with_objective) {
            const f32 dist_to_c4 = vec_dist(bot.pos_g, bomb_.c4_pos_g);
            const i32 alive_t = alive_t_bots();
            const i32 alive_ct = alive_ct_bots();
            const bool valuable = is_primary_classname(bot.weapon_classname);
            if (ai::should_save_weapon(bot.team, bomb_.c4_planted, bomb_.c4_timer_s, bot.has_defuse_kit,
                                       dist_to_c4, alive_ct, alive_t, valuable, bot.ai_agent.personality())) {
                if (!bot.saving_weapon) {
                    bot.saving_weapon = true;
                    (void)ai_squads_[1].request_bark(ai::BarkEvent::Saving, bot.id, -1, ai_sim_time_s_);
                    if (!ct_spawns_.empty()) {
                        assign_bot_goal(bot, ct_spawns_[0].origin_g, true);
                    }
                }
                bot.tactical_intent = BotTacticalIntent::Saving;
            }
        }

        // 3d. True Trade double-peek shadow coordination & Anti-Pattern Death Memory avoidance
        if (!deathmatch_ffa_ && !has_enemy && !bot.saving_weapon && !busy_with_objective) {
            Vec3 shadow_goal{};
            bool swing_now = false;
            Vec3 swing_target{};
            if (ai_squads_[sq_slot].compute_trade_shadow_goal(
                    bot.id, bot.pos_g, ai_sim_time_s_, shadow_goal, swing_now, swing_target)) {
                bot.tactical_intent = BotTacticalIntent::Trading;
                if (vec_dist_xy(bot.goal_g, shadow_goal) > 48.0f) {
                    assign_bot_goal(bot, shadow_goal, swing_now);
                }
                if (swing_now) {
                    (void)ai_squads_[sq_slot].request_bark(ai::BarkEvent::TradeSwing, bot.id, -1, ai_sim_time_s_);
                    bot.investigate_pos_g = swing_target;
                    bot.investigate_timer = 1.5f;
                }
            } else {
                const f32 look_yaw_deg = bot.yaw_rad * (180.0f / math::kPi);
                if (ai_squads_[sq_slot].is_angle_recently_punished(bot.pos_g, look_yaw_deg, ai_sim_time_s_)) {
                    if (bot.has_flash && bot.grenade_cooldown <= 0.0f) {
                        const Vec3 flash_dir = math::normalize({std::cos(bot.yaw_rad), std::sin(bot.yaw_rad), 0.22f});
                        throw_grenade(CsGrenade::Kind::Flashbang, bot_eye, flash_dir, bot.team, bot.id, &col);
                        bot.has_flash = false;
                        bot.grenade_cooldown = 8.0f;
                        bot.tactical_intent = BotTacticalIntent::Flashing;
                        (void)ai_squads_[sq_slot].request_bark(ai::BarkEvent::Flashing, bot.id, -1, ai_sim_time_s_);
                    } else if (bot.detour_timer <= 0.0f) {
                        bot.detour_timer = 2.5f;
                        bot.tactical_intent = BotTacticalIntent::Rotating;
                        (void)ai_squads_[sq_slot].request_bark(ai::BarkEvent::Rotating, bot.id, -1, ai_sim_time_s_);
                        assign_bot_goal(bot, pick_bot_goal(bot), true);
                    }
                }
            }
        }

        // 3e. HL1 DM: Crossfire Bunker Rush & Blast-Door Button Priority, Item Timing & Satchel Traps
        if (deathmatch_ffa_) {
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
                    push_sound(out_events, "buttons/button3.wav", br.target_pos_g, 0.9f, true);
                }
            } else {
                // Live HL1 DM scavenging: actively route to needed ground weapons, ammo, medkits & HEV batteries
                if (!has_enemy && best_scavenge_idx >= 0 && best_scavenge_score >= 0.28f &&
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

        // 4-5. Navigation, waypoint locomotion, obstacle steering & animation state
        if (bot.puppeteer_fire_once) {
            bot.puppeteer_fire_once = false;
            fired_this_tick = true;
            push_sound(out_events, resolve_bot_sound(wstats.fire_sound), bot.pos_g, 0.92f, true);
            fire_bot_ballistic_shot(
                bot, bot_eye, cur_wstats, col, player_pos_g, player_team, player_alive,
                base_acc, 1.0f, 1.0f, false, out_events
            );
        }
        if (bot.puppeteer_altfire_once) {
            bot.puppeteer_altfire_once = false;
            fired_this_tick = true;
        }
        step_bot_locomotion(
            bot, col, safe_dt, out_events, busy_with_objective,
            has_enemy, cur_wstats.is_melee, diff_idx, crouch_chance,
            best_enemy_dist, enemy_pos, bot_eye, want_counter_strafe,
            coalition_member, bounty_just_activated, fired_this_tick
        );
    }
}

} // namespace gsr::world
