#include "gsr/world/cs_match.hpp"

#include "cs_match_bot_step.hpp"
#include "cs_match_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::world {

using namespace cs_detail;

// Runs down every timer of the bot, reloads its weapon and forgets the poses of the last step.
void CsMatchSystem::step_bot_timers(CsBot& bot, const BotStepContext& ctx, BotTick& tick) {
    if (bot.puppeteer_hold_timer > 0.0f) {
        bot.puppeteer_hold_timer = std::max(0.0f, bot.puppeteer_hold_timer - ctx.safe_dt);
    }
    if (bot.forced_crouch_active) {
        bot.crouching = bot.forced_crouch_value;
    }
    if (bot.puppeteer_use_once) {
        bot.puppeteer_use_once = false;
        ctx.out_events.bot_use_positions_g.push_back(bot.pos_g);
    }

    tick.wstats = weapon_stats_for(bot.weapon_classname);
    bot.weapon_worldmodel = tick.wstats.worldmodel;
    if (bot.max_clip <= 0 && tick.wstats.clip_size > 0) {
        bot.max_clip = static_cast<i32>(tick.wstats.clip_size);
    }

    if (bot.fire_cooldown > 0.0f) {
        bot.fire_cooldown = std::max(0.0f, bot.fire_cooldown - ctx.safe_dt);
    }
    if (bot.blind_timer > 0.0f) {
        bot.blind_timer = std::max(0.0f, bot.blind_timer - ctx.safe_dt);
    }
    if (bot.detour_timer > 0.0f) {
        bot.detour_timer = std::max(0.0f, bot.detour_timer - ctx.safe_dt);
    }
    if (bot.burst_timer > 0.0f) {
        bot.burst_timer = std::max(0.0f, bot.burst_timer - ctx.safe_dt);
    }
    if (bot.grenade_cooldown > 0.0f) {
        bot.grenade_cooldown = std::max(0.0f, bot.grenade_cooldown - ctx.safe_dt);
    }
    if (bot.alt_fire_cooldown > 0.0f) {
        bot.alt_fire_cooldown = std::max(0.0f, bot.alt_fire_cooldown - ctx.safe_dt);
    }
    if (bot.satchel_cooldown > 0.0f) {
        bot.satchel_cooldown = std::max(0.0f, bot.satchel_cooldown - ctx.safe_dt);
    }
    if (bot.coalition_clear_timer > 0.0f) {
        bot.coalition_clear_timer = std::max(0.0f, bot.coalition_clear_timer - ctx.safe_dt);
    }
    if (bot.coalition_goal_lock_timer > 0.0f) {
        bot.coalition_goal_lock_timer = std::max(0.0f, bot.coalition_goal_lock_timer - ctx.safe_dt);
    }
    if (bot.investigate_timer > 0.0f) {
        bot.investigate_timer = std::max(0.0f, bot.investigate_timer - ctx.safe_dt);
    }
    if (bot.los_check_timer > 0.0f) {
        bot.los_check_timer = std::max(0.0f, bot.los_check_timer - ctx.safe_dt);
    }
    if (bot.path_recalc_timer > 0.0f) {
        bot.path_recalc_timer = std::max(0.0f, bot.path_recalc_timer - ctx.safe_dt);
    }
    if (bot.reload_timer > 0.0f) {
        bot.reload_timer -= ctx.safe_dt;
        if (bot.reload_timer <= 0.0f) {
            bot.reload_timer = 0.0f;
            const i32 target_clip = (bot.max_clip > 0) ? bot.max_clip : static_cast<i32>(tick.wstats.clip_size);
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
            } else if (is_cs_shotgun_classname(bot.weapon_classname)) {
                if (bot.clip < target_clip && bot.reserve_ammo > 0) {
                    bot.clip += 1;
                    bot.reserve_ammo -= 1;
                    if (bot.clip < target_clip && bot.reserve_ammo > 0) {
                        bot.reload_timer = cs_weapon_reload_duration(bot.weapon_classname);
                    }
                }
            } else {
                const i32 need = std::max(0, target_clip - std::max(0, bot.clip));
                const i32 take = std::min(need, std::max(0, bot.reserve_ammo));
                bot.reserve_ammo -= take;
                bot.clip = std::max(0, bot.clip) + take;
            }
        }
    }
    if (bot.ambush_timer > 0.0f) {
        bot.ambush_timer = std::max(0.0f, bot.ambush_timer - ctx.safe_dt);
    }
    if (bot.ambush_cooldown > 0.0f) {
        bot.ambush_cooldown = std::max(0.0f, bot.ambush_cooldown - ctx.safe_dt);
    }
    if (bot.goal_commit_timer > 0.0f) {
        bot.goal_commit_timer = std::max(0.0f, bot.goal_commit_timer - ctx.safe_dt);
    }
    if (bot.failed_pickup_cooldown > 0.0f) {
        bot.failed_pickup_cooldown = std::max(0.0f, bot.failed_pickup_cooldown - ctx.safe_dt);
        if (bot.failed_pickup_cooldown <= 0.0f) {
            bot.last_failed_pickup_id = -1;
        }
    }
    if (bot.crouch_jump_hold_timer > 0.0f) {
        bot.crouch_jump_hold_timer = std::max(0.0f, bot.crouch_jump_hold_timer - ctx.safe_dt);
    }
    bot.upper_anim_time_s = std::min(bot.upper_anim_time_s + ctx.safe_dt, 60.0f);
    if (bot.shoot_pose_hold_s > 0.0f) {
        bot.shoot_pose_hold_s = std::max(0.0f, bot.shoot_pose_hold_s - ctx.safe_dt);
    }
    bot.stealth_walking = false;
    bot.forced_crouch_ceiling = false;
}

// Unified 10 Hz staggered PerceptionSystem vision (strict forward elliptical FOV — fixes #42 rear-vision bug!)
void CsMatchSystem::step_bot_senses(CsBot& bot, const BotStepContext& ctx, BotTick& tick) {
    const f32 eye_z_off = bot.crouching ? 12.0f : kEyeHeightOffset;
    tick.bot_eye = {bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + eye_z_off};
    const f32 max_sight_range = std::min(tick.wstats.max_range, kBotMaxSightRange);
    tick.best_enemy_dist = max_sight_range;
    tick.coalition_member = (deathmatch_ffa_ && ctx.active_bounty_id >= 0 && bot.id != ctx.active_bounty_id);
    tick.sq_slot = (bot.team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;

    f32 seen_for = 0.0f;
    if (bot.blind_timer > 0.0f) {
        bot.cached_enemy_visible = false;
        bot.cached_enemy_is_player = false;
        bot.cached_enemy_bot_id = -1;
    } else {
        if (bot.los_check_timer <= 0.0f) {
            static constexpr f32 kVisionStepS = 0.095f;
            bot.los_check_timer = kVisionStepS;
            const f32 vis_dt = std::max(ctx.safe_dt, kVisionStepS);
            const f32 look_yaw_deg = bot.yaw_rad * (180.0f / math::kPi);
            bot.ai_agent.perception().update_vision(
                ctx.ai_world, bot.ai_agent.personality(), bot.id, bot.team, deathmatch_ffa_,
                tick.bot_eye, look_yaw_deg, bot.ai_agent.motor().pitch_deg(),
                ctx.ai_targets, vis_dt, ctx.active_bounty_id, ctx.coalition_truce
            );

            // Ingest shared squad radio / coalition LKP reports into non-visible awareness
            std::array<ai::SquadThreatRecord, ai::SquadBlackboard::kMaxThreats> shared_threats{};
            const std::size_t n_shared = ai_squads_[tick.sq_slot].collect_deliverable_threats(ai_sim_time_s_, shared_threats);
            for (std::size_t sti = 0; sti < n_shared; ++sti) {
                if (shared_threats[sti].reporter_id == bot.id || shared_threats[sti].target_entity_id == bot.id) continue;
                if (deathmatch_ffa_ && !tick.coalition_member) continue; // The others are rivals, and tell nothing
                const auto target = std::find_if(ctx.ai_targets.begin(), ctx.ai_targets.end(), [&](const ai::BotTargetView& t) {
                    return t.entity_id == shared_threats[sti].target_entity_id;
                });
                if (target == ctx.ai_targets.end() || !target->alive) {
                    ai_squads_[tick.sq_slot].forget_threat(shared_threats[sti].target_entity_id);
                    continue;
                }
                if (tick.coalition_member && shared_threats[sti].target_entity_id != ctx.active_bounty_id) continue;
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
            if (!tick.coalition_member || prim->entity_id == ctx.active_bounty_id) {
                chosen_tm = prim;
            }
        }
        if (chosen_tm == nullptr && tick.coalition_member) {
            for (const auto& tm : bot.ai_agent.perception().threats()) {
                if (tm.entity_id == ctx.active_bounty_id && (tm.visible_now || (ai_sim_time_s_ - tm.last_seen_time_s) <= 2.5f)) {
                    chosen_tm = &tm;
                    break;
                }
            }
        }

        // Far away, in the dark or at the edge of the view it takes longer to notice somebody
        const bool noticed = chosen_tm != nullptr && chosen_tm->visible_now && (bot.has_active_target || chosen_tm->awareness >= 1.0f);
        if (noticed) {
            seen_for = ai_sim_time_s_ - chosen_tm->visible_since_s;
            if (chosen_tm->entity_id == 0) {
                if (ctx.player_alive && (deathmatch_ffa_ || (ctx.player_team != kCsTeamNone && ctx.player_team != bot.team))) {
                    const f32 d = vec_dist(tick.bot_eye, ctx.player_eye_g);
                    if (d <= max_sight_range) {
                        tick.has_enemy = true;
                        tick.enemy_is_player = true;
                        tick.enemy_crouched = player_crouched_;
                        tick.enemy_bot_id = -1;
                        // Normalize crouched PlayerMove Hull-3 center (feet+18u) to canonical feet+36u reference
                        tick.enemy_pos = {
                            ctx.player_pos_g.x,
                            ctx.player_pos_g.y,
                            player_crouched_ ? (ctx.player_pos_g.z + 18.0f) : ctx.player_pos_g.z
                        };
                        tick.best_enemy_dist = d;
                    }
                }
            } else if (const CsBot* tb = find_bot(chosen_tm->entity_id); tb != nullptr && tb->alive) {
                if ((!tick.coalition_member || tb->id == ctx.active_bounty_id) &&
                    (deathmatch_ffa_ || tb->team != bot.team)) {
                    const f32 d = vec_dist(bot.pos_g, tb->pos_g);
                    if (d <= max_sight_range) {
                        tick.has_enemy = true;
                        tick.enemy_is_player = false;
                        tick.enemy_crouched = tb->crouching;
                        tick.enemy_bot_id = tb->id;
                        tick.enemy_pos = tb->pos_g;
                        tick.best_enemy_dist = d;
                    }
                }
            }
        } else if (chosen_tm != nullptr && (!chosen_tm->visible_now || chosen_tm->awareness >= 0.45f) &&
                   (ai_sim_time_s_ - chosen_tm->last_seen_time_s) <= 3.0f) {
            // Lost sight or received squad callout / back-hit impulse: orient & investigate LKP
            const Vec3 lkp = ai::PerceptionSystem::extrapolate_lkp(*chosen_tm, ai_sim_time_s_);
            bot.investigate_pos_g = lkp;
            bot.investigate_timer = std::max(bot.investigate_timer, 2.0f);
        }

        bot.cached_enemy_visible = tick.has_enemy;
        bot.cached_enemy_is_player = tick.enemy_is_player;
        bot.cached_enemy_bot_id = tick.enemy_bot_id;
        if (tick.has_enemy) {
            bot.cached_enemy_pos_g = tick.enemy_pos;
        }
    }

    const bool had_target = bot.has_active_target;
    bot.has_active_target = tick.has_enemy;
    tick.reaction_base = std::max(ctx.reaction_floor, bot.ai_agent.personality().reaction_s);
    bot.recoil_pitch_deg = std::max(0.0f, bot.recoil_pitch_deg - 15.0f * ctx.safe_dt);
    bot.recoil_yaw_deg *= std::max(0.0f, 1.0f - 10.0f * ctx.safe_dt);
    if (tick.has_enemy) {
        bot.investigate_timer = 0.0f;
        bot.ambush_timer = 0.0f;
        if (!had_target) {
            bot.reaction_timer = std::clamp(seen_for, 0.0f, tick.reaction_base); // The time until it noticed counts
            const f32 hs_roll = static_cast<f32>(next_rand() % 1000u) / 1000.0f;
            bot.aim_at_head_roll = (hs_roll < bot.ai_agent.personality().head_aim_prob);
            try_play_radio(bot.team, "radio/ct_enemys.wav", bot.pos_g, ctx.out_events);
        }
    }
}

// HL1 DM: Dynamic weapon-range switching & dry-weapon fallback (zero free ammo!)
void CsMatchSystem::step_bot_weapon_choice(CsBot& bot, BotTick& tick) {
    if (deathmatch_ffa_ && bot.reload_timer <= 0.0f) {
        const std::size_t cur_idx = static_cast<std::size_t>(bot.active_dm_weapon);
        if (cur_idx < bot.dm_inventory.size() && bot.dm_inventory[cur_idx].owned) {
            bot.dm_inventory[cur_idx].clip = std::max(0, bot.clip);
        }
        const f32 eval_dist = tick.has_enemy ? tick.best_enemy_dist : 450.0f;
        const WeaponId desired_w = select_best_dm_weapon(bot, eval_dist);
        if (desired_w != bot.active_dm_weapon) {
            switch_bot_dm_weapon(bot, desired_w);
        }
    }
    tick.cur_wstats = weapon_stats_for(bot.weapon_classname);
    bot.weapon_worldmodel = tick.cur_wstats.worldmodel;
    if (bot.max_clip <= 0 && tick.cur_wstats.clip_size > 0) {
        bot.max_clip = static_cast<i32>(tick.cur_wstats.clip_size);
    }
}

// Per-tick Dynamic Confidence (0..1) + local NavGraph geometry telemetry
void CsMatchSystem::step_bot_confidence(CsBot& bot, const BotStepContext& ctx, const BotTick& tick) {
    ai::BotConfidenceBreakdown conf{};
    conf.vitals = std::clamp(
        (std::clamp(bot.health, 0.0f, 100.0f) / 100.0f) * 0.65f +
        (std::clamp(bot.armor, 0.0f, 100.0f) / 100.0f) * 0.35f,
        0.0f, 1.0f
    );

    if (deathmatch_ffa_) {
        const WeaponId best_w = select_best_dm_weapon(bot, tick.has_enemy ? tick.best_enemy_dist : 450.0f);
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
        const f32 base_w = tick.cur_wstats.is_melee ? 0.15f : (tick.cur_wstats.is_primary ? 0.85f : 0.45f);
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
            ? (tick.coalition_member && ob.id != ctx.active_bounty_id)
            : (ob.team == bot.team);
        if (is_ally && d <= 540.0f) {
            ++nearby_allies;
        } else if (!is_ally) {
            ++nearby_enemies;
        }
    }
    if (ctx.player_alive && vec_dist(bot.pos_g, ctx.player_pos_g) <= 620.0f) {
        const bool player_is_ally = (!deathmatch_ffa_ && ctx.player_team != kCsTeamNone && ctx.player_team == bot.team);
        if (player_is_ally) ++nearby_allies;
        else ++nearby_enemies;
    }
    if (tick.has_enemy && nearby_enemies == 0) nearby_enemies = 1;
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
    if (tick.has_enemy) {
        const f32 z_adv = std::clamp((bot.pos_g.z - tick.enemy_pos.z) / 128.0f, -0.20f, 0.20f);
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

} // namespace gsr::world
