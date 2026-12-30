#include "gsr/world/cs_match.hpp"

#include "cs_match_bot_step.hpp"
#include "cs_match_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <vector>

namespace gsr::world {

using namespace cs_detail;

// Always advance death timers for fallen bots so corpse animations/fades progress cleanly
void CsMatchSystem::step_fallen_bots(f32 safe_dt) {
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
                bot.water_level = 0u;
                bot.underwater_time_s = 0.0f;
                bot.drown_damage_timer = 0.0f;
                bot.hazard_damage_timer = 0.0f;
                bot.prev_fall_speed = 0.0f;
                bot.on_ground = true;
                bot.ground_entity_id = -1;
                bot.base_vel_g = {};
                bot.player_move_synced = false;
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
}

// Everyone a bot can see or shoot at: the player and all bots.
std::vector<ai::BotTargetView> CsMatchSystem::collect_bot_targets(Vec3 player_pos_g, u8 player_team, bool player_alive) const {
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
    return ai_targets;
}

// HL1 Deathmatch ONLY: Anti-Snowball Bounty Coalition against a dominant top fragger.
// Strictly disabled in Counter-Strike (!deathmatch_ffa_) and non-HL1 DM modes (#32).
void CsMatchSystem::update_bounty_coalition(BotStepContext& ctx) {
    if (deathmatch_ffa_ && bounty_coalition_enabled_) {
        ai::BountyCoalitionConfig bcfg{};
        if (ai_squads_[0].update_dm_bounty_coalition(ctx.ai_targets, ai_sim_time_s_, bcfg)) {
            const i32 bid = ai_squads_[0].bounty().target_entity_id;
            std::string_view leader_name = player_name_;
            if (bid > 0) {
                if (const CsBot* lb = find_bot(bid)) leader_name = lb->name;
            }
            (void)ai_squads_[0].request_bark(ai::BarkEvent::BountyTarget, -1, bid, ai_sim_time_s_);
            ctx.out_events.hud_messages.push_back(
                ai::format_bounty_callout(leader_name, ai_squads_[0].bounty().target_frags)
            );
        }
        if (ai_squads_[0].bounty().active) {
            ctx.active_bounty_id = ai_squads_[0].bounty().target_entity_id;
            ctx.coalition_truce = bcfg.truce_aggro_scale;
            ctx.bounty_just_activated = (!prev_bounty_active_ || prev_bounty_target_id_ != ctx.active_bounty_id);
        }
    } else {
        ai_squads_[0].clear_bounty();
        ai_squads_[1].clear_bounty();
    }
    prev_bounty_active_ = (ctx.active_bounty_id >= 0);
    prev_bounty_target_id_ = ctx.active_bounty_id;
}

// bot_freeze: freeze movement while allowing human-like spring aim tracking (yaw + torso pitch)!
void CsMatchSystem::step_frozen_bots(const BotStepContext& ctx) {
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
            ctx.ai_world, bot.ai_agent.personality(), bot.id, bot.team, deathmatch_ffa_,
            eye, bot.ai_agent.motor().yaw_deg(), bot.ai_agent.motor().pitch_deg(),
            ctx.ai_targets, ctx.safe_dt, ctx.active_bounty_id, ctx.coalition_truce
        );
        if (const auto* tm = bot.ai_agent.perception().select_primary_target(ai_sim_time_s_)) {
            bool tm_crouched = false;
            for (const auto& tv : ctx.ai_targets) {
                if (tv.entity_id == tm->entity_id) {
                    tm_crouched = tv.crouched;
                    break;
                }
            }
            const f32 aim_z = tm_crouched ? (bot.aim_at_head_roll ? -6.0f : -17.5f) : (bot.aim_at_head_roll ? 25.0f : 12.0f);
            bot.ai_agent.motor().step_aim(
                bot.ai_agent.personality(), eye,
                {tm->last_known_pos_g.x, tm->last_known_pos_g.y, tm->last_known_pos_g.z + aim_z},
                0.0f, 0.0f, ctx.safe_dt, bot.ai_agent.rng_state()
            );
            bot.yaw_rad = bot.ai_agent.motor().yaw_deg() * (math::kPi / 180.0f);
            bot.aim_pitch_rad = std::clamp(-bot.ai_agent.motor().pitch_deg() * (math::kPi / 180.0f), -0.7854f, 0.7854f);
        }
    }
}

// Drain up to 8 deferred A* path solves round-robin before stepping movement
void CsMatchSystem::solve_deferred_paths() {
    if (!bots_.empty()) {
        for (std::size_t k = 0; k < bots_.size() && path_solves_this_tick_ < 8u; ++k) {
            const std::size_t rri = (path_solve_rr_cursor_ + k) % bots_.size();
            if (bots_[rri].alive && bots_[rri].repath_pending) {
                ++path_solves_this_tick_;
                execute_bot_repath(bots_[rri]);
                path_solve_rr_cursor_ = (rri + 1u) % bots_.size();
            }
        }
    }
}

// Navigation, waypoint locomotion, obstacle steering & animation state
void CsMatchSystem::step_bot_movement(CsBot& bot, const BotStepContext& ctx, BotTick& tick) {
    if (bot.puppeteer_fire_once) {
        bot.puppeteer_fire_once = false;
        tick.fired_this_tick = true;
        push_sound(ctx.out_events, resolve_bot_sound(tick.wstats.fire_sound), bot.pos_g, 0.92f, true);
        fire_bot_ballistic_shot(
            bot, tick.bot_eye, tick.cur_wstats, ctx.col, ctx.player_pos_g, ctx.player_team, ctx.player_alive,
            ctx.base_acc, 1.0f, 1.0f, false, ctx.out_events
        );
    }
    if (bot.puppeteer_altfire_once) {
        bot.puppeteer_altfire_once = false;
        tick.fired_this_tick = true;
    }
    step_bot_mover_carry(bot, ctx.col, ctx.active_world_sim);
    step_bot_water_and_hazards(bot, ctx.col, ctx.active_world_sim, ctx.safe_dt, ctx.out_events);
    if (!bot.alive) {
        return;
    }
    step_bot_locomotion(
        bot, ctx.col, ctx.safe_dt, ctx.out_events, tick.busy_with_objective,
        tick.has_enemy, tick.cur_wstats.is_melee, static_cast<u32>(ctx.diff_idx), ctx.crouch_chance,
        tick.best_enemy_dist, tick.enemy_pos, tick.bot_eye, tick.want_counter_strafe,
        tick.coalition_member, ctx.bounty_just_activated, tick.fired_this_tick, ctx.active_world_sim
    );
}

void CsMatchSystem::step_bots(
    const physics::BspCollisionWorld& col,
    Vec3 player_pos_g,
    Vec3 player_eye_g,
    u8 player_team,
    bool player_alive,
    bool frozen,
    f32 dt,
    CsMatchEvents& out_events,
    const WorldSimulation* world_sim
) {
    player_team_ = player_team;
    player_alive_ = player_alive;

    const f32 safe_dt = std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, 0.1f);
    if (safe_dt <= 0.0f) {
        return;
    }
    step_dm_beams(safe_dt);
    step_dm_projectiles(col, player_pos_g, player_alive, safe_dt, out_events);
    if (bots_.empty()) {
        return;
    }
    const WorldSimulation* active_world_sim = (world_sim != nullptr) ? world_sim : world_sim_;

    for (f32& cd : radio_cooldown_s_) {
        if (cd > 0.0f) {
            cd = std::max(0.0f, cd - safe_dt);
        }
    }

    step_fallen_bots(safe_dt);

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
    const std::vector<ai::BotTargetView> ai_targets = collect_bot_targets(player_pos_g, player_team, player_alive);
    BotStepContext ctx{
        col, player_pos_g, player_eye_g, player_team, player_alive, safe_dt, out_events, active_world_sim, ai_world, ai_targets
    };

    if (col.valid()) {
        last_nav_col_ = &col;
    }

    update_bounty_coalition(ctx);

    if (settings_.bot_freeze) {
        step_frozen_bots(ctx);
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

    // Condition-Zero calibrated difficulty curves: Easy(0), Normal(1), Hard(2), Expert(3)
    constexpr std::array<f32, 4> kReactionTimes = {{0.85f, 0.48f, 0.26f, 0.16f}};
    constexpr std::array<f32, 4> kBaseAccuracy  = {{0.11f, 0.36f, 0.60f, 0.80f}};
    constexpr std::array<f32, 4> kFireRateScale = {{1.85f, 1.35f, 1.08f, 0.94f}};
    constexpr std::array<f32, 4> kCrouchChance  = {{0.00f, 0.18f, 0.38f, 0.55f}};

    ctx.diff_idx = static_cast<std::size_t>(std::clamp(settings_.bot_difficulty, 0, 3));
    ctx.reaction_floor = kReactionTimes[ctx.diff_idx];
    ctx.base_acc = kBaseAccuracy[ctx.diff_idx];
    ctx.rof_scale = kFireRateScale[ctx.diff_idx];
    ctx.crouch_chance = kCrouchChance[ctx.diff_idx];

    struct StepBotsBudgetScope {
        bool& flag;
        u32& solves;
        ~StepBotsBudgetScope() { flag = false; solves = 0u; }
    } budget_scope{in_step_bots_, path_solves_this_tick_};
    in_step_bots_ = true;
    path_solves_this_tick_ = 0u;
    solve_deferred_paths();

    for (auto& bot : bots_) {
        if (!bot.alive || bot.pose_frozen) {
            continue;
        }
        BotTick tick{};
        step_bot_timers(bot, ctx, tick);
        step_bot_senses(bot, ctx, tick);
        step_bot_weapon_choice(bot, tick);
        step_bot_confidence(bot, ctx, tick);
        step_bot_objectives(bot, ctx, tick);
        step_bot_combat(bot, ctx, tick);
        step_bot_utility(bot, ctx, tick);
        sync_bot_intent(bot, tick);
        step_bot_save_weapon(bot, tick);
        step_bot_trade(bot, ctx, tick);
        // HL1 DM: Crossfire Bunker Rush & Blast-Door Button Priority, Item Timing & Satchel Traps
        if (deathmatch_ffa_) {
            step_bot_dm_tactics(
                bot, tick.busy_with_objective, ctx.safe_dt, tick.has_enemy, tick.coalition_member,
                tick.best_scavenge_idx, tick.best_scavenge_score,
                tick.chosen_utility_action_id, ctx.ai_targets, ctx.player_pos_g, ctx.player_alive, ctx.col, ctx.out_events
            );
        }
        step_bot_movement(bot, ctx, tick);
    }

    resolve_actor_collisions(col, player_pos_g, player_alive);
}

} // namespace gsr::world
