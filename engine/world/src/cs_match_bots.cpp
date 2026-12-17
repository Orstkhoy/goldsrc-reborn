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

void CsMatchSystem::move_actor_with_collision(
    Vec3& pos_g,
    Vec3& vel_g,
    Vec3 wish_dir_xy,
    f32 speed,
    const physics::BspCollisionWorld& col,
    f32 dt,
    bool use_crouch_hull,
    bool on_ladder,
    f32 ladder_vel_z
) const noexcept {
    vel_g.x = wish_dir_xy.x * speed;
    vel_g.y = wish_dir_xy.y * speed;
    if (on_ladder) {
        vel_g.z = ladder_vel_z;
    } else {
        vel_g.z -= kGravityGoldSrc * dt;
    }

    if (!col.valid()) {
        pos_g.x += vel_g.x * dt;
        pos_g.y += vel_g.y * dt;
        if (on_ladder) {
            pos_g.z += vel_g.z * dt;
        } else {
            vel_g.z = 0.0f;
        }
        return;
    }

    // pos_g stores Hull-1 center (feet + 36u). When crouching through Hull-3 (-18..+18) vents,
    // shift physical hull center down by 18u during BSP traces and restore +18u afterward!
    const u32 hull = use_crouch_hull ? 3u : 1u;
    const f32 z_shift = use_crouch_hull ? -18.0f : 0.0f;
    Vec3 phys_p{pos_g.x, pos_g.y, pos_g.z + z_shift};

    if (on_ladder) {
        const Vec3 climb_end{phys_p.x + vel_g.x * dt, phys_p.y + vel_g.y * dt, phys_p.z + vel_g.z * dt};
        const physics::TraceResult ltr = col.trace_hull(phys_p, climb_end, hull);
        if (!ltr.all_solid) {
            phys_p = ltr.end_pos;
        }
        pos_g = {phys_p.x, phys_p.y, phys_p.z - z_shift};
        return;
    }

    // Horizontal move with step-up (18u) and wall slide
    const Vec3 horiz_end{phys_p.x + vel_g.x * dt, phys_p.y + vel_g.y * dt, phys_p.z};
    const physics::TraceResult tr = col.trace_hull(phys_p, horiz_end, hull);
    if (tr.fraction >= 0.99f && !tr.all_solid) {
        phys_p = tr.end_pos;
    } else {
        const Vec3 up_pos{phys_p.x, phys_p.y, phys_p.z + kStepHeight};
        const physics::TraceResult up_tr = col.trace_hull(phys_p, up_pos, hull);
        const Vec3 step_end{up_tr.end_pos.x + vel_g.x * dt, up_tr.end_pos.y + vel_g.y * dt, up_tr.end_pos.z};
        const physics::TraceResult step_tr = col.trace_hull(up_tr.end_pos, step_end, hull);
        if (step_tr.fraction > tr.fraction + 0.05f && !step_tr.all_solid) {
            const Vec3 down_end{step_tr.end_pos.x, step_tr.end_pos.y, step_tr.end_pos.z - kStepHeight - 2.0f};
            const physics::TraceResult down_tr = col.trace_hull(step_tr.end_pos, down_end, hull);
            phys_p = down_tr.end_pos;
        } else {
            phys_p = tr.end_pos;
            f32 remain = (1.0f - tr.fraction) * dt;
            Vec3 cur_vel{vel_g.x, vel_g.y, 0.0f};
            Vec3 hit_n = tr.plane_normal;
            for (int pass = 0; pass < 2 && remain > 1e-4f; ++pass) {
                const f32 vn = cur_vel.x * hit_n.x + cur_vel.y * hit_n.y;
                cur_vel.x -= hit_n.x * vn;
                cur_vel.y -= hit_n.y * vn;
                const Vec3 slide_end{phys_p.x + cur_vel.x * remain, phys_p.y + cur_vel.y * remain, phys_p.z};
                const physics::TraceResult slide_tr = col.trace_hull(phys_p, slide_end, hull);
                if (!slide_tr.all_solid) {
                    phys_p = slide_tr.end_pos;
                }
                if (slide_tr.fraction >= 0.99f || slide_tr.all_solid) {
                    break;
                }
                remain *= (1.0f - slide_tr.fraction);
                hit_n = slide_tr.plane_normal;
            }
        }
    }

    const f32 snap_down = (vel_g.z > 10.0f) ? 0.0f : 2.0f;
    const Vec3 vert_end{phys_p.x, phys_p.y, phys_p.z + vel_g.z * dt - snap_down};
    const physics::TraceResult floor_tr = col.trace_hull(phys_p, vert_end, hull);
    if (!floor_tr.all_solid) {
        phys_p = floor_tr.end_pos;
        if (floor_tr.fraction < 1.0f) {
            if (vel_g.z <= 0.0f && floor_tr.plane_normal.z > 0.7f) {
                vel_g.z = 0.0f;
            } else if (vel_g.z > 0.0f && floor_tr.plane_normal.z < -0.5f) {
                vel_g.z = 0.0f;
            }
        }
    }
    pos_g = {phys_p.x, phys_p.y, phys_p.z - z_shift};
}

void CsMatchSystem::drop_bot_gear(CsBot& bot, const physics::BspCollisionWorld* col) {
    const auto st = weapon_stats_for(bot.weapon_classname);
    if (st.is_primary) {
        (void)drop_weapon(
            st.classname,
            st.display_name,
            st.worldmodel,
            {bot.pos_g.x, bot.pos_g.y, bot.pos_g.z - 24.0f},
            static_cast<int>(bot.clip),
            st.reserve_size / 2,
            false,
            0.35f,
            col
        );
    }
    if (bot.has_c4 && !bomb_.c4_planted) {
        bot.has_c4 = false;
        (void)drop_weapon(
            "weapon_c4",
            "C4 Explosive",
            "models/w_backpack.mdl",
            {bot.pos_g.x + 8.0f, bot.pos_g.y, bot.pos_g.z - 24.0f},
            0,
            0,
            true,
            0.35f,
            col
        );
    }
}


bool CsMatchSystem::step_bot_plant(
    CsBot& bot,
    const physics::BspCollisionWorld& col,
    bool nearby_threat,
    f32 dt,
    CsMatchEvents& out_events
) {
    bool in_or_near_site = is_in_bomb_site(bot.pos_g);
    if (!in_or_near_site) {
        for (const auto& site : bomb_sites_) {
            if (bot.pos_g.x >= site.mins_g.x - 32.0f && bot.pos_g.x <= site.maxs_g.x + 32.0f &&
                bot.pos_g.y >= site.mins_g.y - 32.0f && bot.pos_g.y <= site.maxs_g.y + 32.0f &&
                bot.pos_g.z >= site.mins_g.z - 48.0f && bot.pos_g.z <= site.maxs_g.z + 64.0f) {
                in_or_near_site = true;
                break;
            }
        }
    }
    if (bot.team == kCsTeamT && bot.has_c4 && !bomb_.c4_planted && !nearby_threat && in_or_near_site) {
        bot.weapon_worldmodel = "models/w_c4.mdl";
        bot.crouching = true;
        bot.anim_state = CsBotAnimState::Plant;
        if (bot.plant_timer <= 0.0f) {
            push_sound(out_events, "weapons/c4_plant.wav", bot.pos_g, 0.9f, true);
        }
        bot.plant_timer += dt;
        if (bot.plant_timer >= kC4PlantDurationS) {
            bot.plant_timer = 0.0f;
            bot.has_c4 = false;
            bot.crouching = false;
            bot.weapon_worldmodel = weapon_stats_for(bot.weapon_classname).worldmodel;
            bomb_.c4_planted = true;
            Vec3 c4_floor{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z - 34.0f};
            if (col.valid()) {
                const auto ftr = col.trace_hull(bot.pos_g, {bot.pos_g.x, bot.pos_g.y, bot.pos_g.z - 128.0f}, 0u);
                if (ftr.fraction < 1.0f) {
                    c4_floor = {ftr.end_pos.x, ftr.end_pos.y, ftr.end_pos.z + 1.5f};
                }
            }
            bomb_.c4_pos_g = c4_floor;
            bomb_.c4_timer_s = c4_duration_s_;
            bomb_.c4_beep_timer_s = 1.0f;
            out_events.bomb_planted = true;
            push_sound(out_events, "radio/bombpl.wav", bot.pos_g, 1.0f, false);
            out_events.hud_messages.push_back("The bomb has been planted!");
        }
        return true;
    }
    bot.plant_timer = 0.0f;
    return false;
}

bool CsMatchSystem::step_bot_defuse(
    CsBot& bot,
    bool nearby_threat,
    f32 dt,
    CsMatchEvents& out_events
) {
    if (bot.team == kCsTeamCT && bomb_.c4_planted && !nearby_threat &&
        vec_dist(bot.pos_g, bomb_.c4_pos_g) <= (kC4DefuseRange + 24.0f)) {
        if (bot.fake_defuse_timer > 0.0f) {
            bot.fake_defuse_timer -= dt;
            if (bot.fake_defuse_timer <= 0.0f) {
                bot.fake_defuse_timer = 0.0f;
                bot.defuse_timer = 0.0f;
                bot.crouching = false;
                return false;
            }
            bot.crouching = true;
            bot.anim_state = CsBotAnimState::Defuse;
            bot.tactical_intent = BotTacticalIntent::Defusing;
            return true;
        }

        if (bot.defuse_timer <= 0.0f) {
            const i32 alive_t = alive_t_bots();
            const i32 alive_ct = alive_ct_bots();
            const ai::CsDefuseDecision dplan = ai::evaluate_cs_defuse_mindgame(
                bomb_.c4_timer_s,
                bot.has_defuse_kit,
                alive_t,
                alive_ct,
                bot.has_active_target || bot.investigate_timer > 0.0f,
                ai_sim_time_s_ - bot.last_fake_defuse_s,
                bot.ai_agent.rng_state()
            );
            if (dplan.plan == ai::CsDefusePlan::AbortNoTime) {
                bot.saving_weapon = true;
                bot.tactical_intent = BotTacticalIntent::Saving;
                return false;
            }
            push_sound(out_events, "weapons/c4_disarm.wav", bomb_.c4_pos_g, 0.9f, true);
            if (dplan.plan == ai::CsDefusePlan::FakeDefuse) {
                bot.fake_defuse_timer = dplan.fake_duration_s;
                bot.last_fake_defuse_s = ai_sim_time_s_;
                bot.crouching = true;
                bot.anim_state = CsBotAnimState::Defuse;
                bot.tactical_intent = BotTacticalIntent::Defusing;
                return true;
            }
        }

        bot.crouching = true;
        bot.anim_state = CsBotAnimState::Defuse;
        bot.tactical_intent = BotTacticalIntent::Defusing;
        bot.defuse_timer += dt;
        const f32 needed = bot.has_defuse_kit ? kC4DefuseKitS : kC4DefuseNoKitS;
        if (bot.defuse_timer >= needed) {
            bot.defuse_timer = 0.0f;
            bot.crouching = false;
            bomb_.c4_planted = false;
            bomb_.defusing_active = false;
            bomb_.defuse_progress = 0.0f;
            out_events.bomb_defused = true;
            push_sound(out_events, "radio/bombdef.wav", bomb_.c4_pos_g, 1.0f, false);
            out_events.hud_messages.push_back("The bomb has been defused!");
        }
        return true;
    }
    bot.defuse_timer = 0.0f;
    bot.fake_defuse_timer = 0.0f;
    return false;
}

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

    if (frozen || settings_.bot_stop) {
        for (auto& bot : bots_) {
            if (bot.alive) {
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
        pv.origin_g = player_pos_g;
        pv.health = player_alive ? 100.0f : 0.0f;
        pv.weapon_threat = 1.25f;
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

    // bot_freeze: freeze movement while allowing human-like spring aim tracking!
    if (settings_.bot_freeze) {
        for (auto& bot : bots_) {
            if (!bot.alive) continue;
            bot.vel_g = {};
            bot.anim_state = CsBotAnimState::Idle;
            const Vec3 eye{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + kEyeHeightOffset};
            bot.ai_agent.perception().update_vision(
                ai_world, bot.ai_agent.personality(), bot.id, bot.team, deathmatch_ffa_,
                eye, bot.ai_agent.motor().yaw_deg(), bot.ai_agent.motor().pitch_deg(),
                ai_targets, safe_dt, active_bounty_id, coalition_truce
            );
            if (const auto* tm = bot.ai_agent.perception().select_primary_target(ai_sim_time_s_)) {
                bot.ai_agent.motor().step_aim(
                    bot.ai_agent.personality(), eye,
                    {tm->last_known_pos_g.x, tm->last_known_pos_g.y, tm->last_known_pos_g.z + 14.0f},
                    0.0f, 0.0f, safe_dt, bot.ai_agent.rng_state()
                );
                bot.yaw_rad = bot.ai_agent.motor().yaw_deg() * (math::kPi / 180.0f);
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
    const f32 hs_rate = kHeadshotRate[diff_idx];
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
        if (!bot.alive) {
            continue;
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
            const f32 aim_z_off = enemy_crouched ? 6.0f : 14.0f;
            bot.ai_agent.motor().push_target_sample(
                {enemy_pos.x, enemy_pos.y, enemy_pos.z + aim_z_off}, ai_sim_time_s_, target_id
            );
            const Vec3 lagged = bot.ai_agent.motor().sample_lagged_target(
                ai_sim_time_s_, bot.ai_agent.personality().tracking_lag_s,
                {enemy_pos.x, enemy_pos.y, enemy_pos.z + aim_z_off}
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

                        const f32 dist_factor = std::clamp(1.0f - (best_enemy_dist / (cur_wstats.max_range * 1.15f)), 0.15f, 1.0f);
                        const f32 crouch_bonus = bot.crouching ? 1.18f : 1.0f;
                        const f32 hit_prob = std::clamp(base_acc * dist_factor * crouch_bonus * alt_acc_scale, 0.06f, 0.94f);
                        if (rand_unit() < hit_prob) {
                            const bool is_hs = (rand_unit() < hs_rate);
                            const f32 raw_dmg = cur_wstats.damage * alt_dmg_scale * (is_hs ? 2.5f : 1.0f);
                            if (enemy_is_player) {
                                out_events.player_damaged = true;
                                out_events.player_damage += raw_dmg;
                                out_events.player_armor_penetration = cur_wstats.armor_pen;
                                out_events.last_damage_source_g = bot.pos_g;
                                out_events.player_attacker_bot_id = bot.id;
                                out_events.player_attacker_team = bot.team;
                                out_events.player_attacker_headshot = is_hs;
                                out_events.player_attacker_name = bot.name;
                                out_events.player_attacker_weapon = cur_wstats.display_name;
                                out_events.player_attacker_weapon_classname = bot.weapon_classname;
                            } else if (enemy_bot_id >= 0) {
                                if (damage_bot(enemy_bot_id, raw_dmg, is_hs, bot.name, cur_wstats.display_name, out_events, cur_wstats.armor_pen, bot.team, &col, bot.weapon_classname, bot.id, bot.pos_g)) {
                                    bot.kills += 1;
                                    bot.kill_streak += 1;
                                    ai::adjust_morale(bot.ai_agent.personality(), 1);
                                    bot.money = std::min(16000, bot.money + 300);
                                }
                            }
                        }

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

        // 4. Navigation, A* waypoint following & tactical combat movement
        if (busy_with_objective) {
            bot.vel_g.x = 0.0f;
            bot.vel_g.y = 0.0f;
            continue;
        }

        bot.strafe_timer -= safe_dt;
        if (bot.strafe_timer <= 0.0f) {
            bot.strafe_dir = -bot.strafe_dir;
            bot.strafe_timer = rand_range(0.55f, 1.35f);
            if (has_enemy && !cur_wstats.is_melee && diff_idx >= 1u && best_enemy_dist > 200.0f) {
                bot.crouching = (rand_unit() < crouch_chance);
            } else {
                bot.crouching = false;
            }
        }

        // Clear sound investigation once reached
        if (bot.investigate_timer > 0.0f && vec_dist_xy(bot.pos_g, bot.investigate_pos_g) < 64.0f) {
            bot.investigate_timer = 0.0f;
        }

        bot.roam_timer -= safe_dt;
        const bool nav_finished = (bot.nav_path_idx >= bot.nav_waypoints.size() && bot.nav_path_idx >= bot.nav_path.size());
        const bool reached_goal = (vec_dist_xy(bot.pos_g, bot.goal_g) < 72.0f && nav_finished);
        if (coalition_member && bounty_just_activated) {
            bot.coalition_goal_lock_timer = 0.0f;
        }
        const bool can_pick_new_roam =
            bot.investigate_timer <= 0.0f &&
            (reached_goal || (bot.roam_timer <= 0.0f && (!coalition_member || bot.coalition_goal_lock_timer <= 0.0f)));
        if (can_pick_new_roam) {
            if (coalition_member && reached_goal) {
                ai_squads_[0].report_cleared_sector(bot.id, bot.pos_g, ai_sim_time_s_);
            }
            if (bot.team == kCsTeamCT && is_in_bomb_site(bot.pos_g)) {
                try_play_radio(kCsTeamCT, "radio/ct_inpos.wav", bot.pos_g, out_events);
            }
            assign_bot_goal(bot, pick_bot_goal(bot), true);
            bot.goal_commit_timer = 2.0f;
            if (coalition_member) {
                bot.coalition_goal_lock_timer = 5.0f;
                bot.tactical_intent = BotTacticalIntent::HuntingBounty;
            }
            if (bot.team == kCsTeamT) {
                try_play_radio(kCsTeamT, "radio/stormfront.wav", bot.pos_g, out_events);
            }
            bot.roam_timer = coalition_member ? 5.5f : rand_range(4.0f, 8.5f);
        }

        // Re-check planted C4 urgency for CT bots (respect detour_timer & saving_weapon)
        if (bot.team == kCsTeamCT && bomb_.c4_planted && bot.detour_timer <= 0.0f && !bot.saving_weapon) {
            const Vec3 c4_goal{bomb_.c4_pos_g.x, bomb_.c4_pos_g.y, bomb_.c4_pos_g.z + 28.0f};
            if (vec_dist_xy(bot.goal_g, c4_goal) > 48.0f) {
                bot.investigate_timer = 0.0f;
                assign_bot_goal(bot, c4_goal);
            }
        }

        // Refresh stale A* path once path_recalc_timer expires
        if ((!ai_nav_graph_.empty() || !nav_nodes_.empty()) && !bot.repath_pending && bot.path_recalc_timer <= 0.0f &&
            vec_dist_xy(bot.pos_g, bot.goal_g) > kNavGoalThreshold &&
            (bot.nav_waypoints.empty() || vec_dist_xy(bot.nav_waypoints.back().pos_g, bot.goal_g) > 48.0f)) {
            assign_bot_goal(bot, bot.goal_g, true);
        }

        Vec3 wish_xy{};
        f32 move_speed = 210.0f;
        bool nav_use_crouch_hull = (bot.crouch_jump_hold_timer > 0.0f);
        if (nav_use_crouch_hull) {
            bot.crouching = true;
        }
        bool nav_on_ladder = false;
        f32 nav_ladder_vel_z = 0.0f;
        if (has_enemy && !cur_wstats.is_melee) {
            const bool combat_crouch_hull = bot.crouching || nav_use_crouch_hull;
            const u32 side_hull = combat_crouch_hull ? 3u : 1u;
            const f32 side_z = bot.pos_g.z + (combat_crouch_hull ? -18.0f : 0.0f);
            const bool reload_cover_retreat = (bot.reload_timer > 0.0f && bot.confidence.total < 0.45f);
            const bool low_conf_retreat = (bot.confidence.total < 0.32f && best_enemy_dist < 680.0f);
            if (reload_cover_retreat || low_conf_retreat) {
                // Fighting retreat / reload-to-cover: backpedal away from threat toward nearest cover node
                bot.tactical_intent = BotTacticalIntent::Retreating;
                Vec3 away = math::sub(bot.pos_g, enemy_pos);
                if (!ai_nav_graph_.empty()) {
                    f32 best_cov_d = 420.0f;
                    Vec3 best_cov_p{};
                    bool found_cov = false;
                    for (std::size_t ni = 0; ni < ai_nav_graph_.node_count(); ++ni) {
                        const auto& n = ai_nav_graph_.node(static_cast<i32>(ni));
                        if ((n.flags & ai::NavNodeFlags::kCoverSpot) == 0u) continue;
                        const f32 dn = vec_dist(bot.pos_g, n.origin_g);
                        if (dn > 40.0f && dn < best_cov_d &&
                            vec_dist(n.origin_g, enemy_pos) > best_enemy_dist - 48.0f) {
                            best_cov_d = dn;
                            best_cov_p = n.origin_g;
                            found_cov = true;
                        }
                    }
                    if (found_cov) {
                        away = math::sub(best_cov_p, bot.pos_g);
                    }
                }
                const f32 alen = std::sqrt(away.x * away.x + away.y * away.y);
                if (alen > 1e-3f) {
                    wish_xy = {away.x / alen, away.y / alen, 0.0f};
                    move_speed = bot.crouching ? 85.0f : 190.0f;
                }
            } else if (want_counter_strafe) {
                wish_xy = {};
                move_speed = 0.0f;
            } else {
            // Tactical combat strafe perpendicular to enemy with side clearance check
            const Vec3 to_e = math::sub(enemy_pos, bot.pos_g);
            const f32 len_xy = std::sqrt(to_e.x * to_e.x + to_e.y * to_e.y);
            if (len_xy > 1e-3f) {
                const f32 nx = to_e.x / len_xy;
                const f32 ny = to_e.y / len_xy;
                wish_xy = {-ny * bot.strafe_dir, nx * bot.strafe_dir, 0.0f};
                move_speed = bot.crouching ? 65.0f : 135.0f;

                if (col.valid()) {
                    const Vec3 side_start{bot.pos_g.x, bot.pos_g.y, side_z};
                    const Vec3 side_probe{
                        bot.pos_g.x + wish_xy.x * 42.0f,
                        bot.pos_g.y + wish_xy.y * 42.0f,
                        side_z
                    };
                    if (col.trace_hull(side_start, side_probe, side_hull).fraction < 0.75f) {
                        bot.strafe_dir = -bot.strafe_dir;
                        wish_xy = {-ny * bot.strafe_dir, nx * bot.strafe_dir, 0.0f};
                        const Vec3 opp_probe{
                            bot.pos_g.x + wish_xy.x * 42.0f,
                            bot.pos_g.y + wish_xy.y * 42.0f,
                            side_z
                        };
                        if (col.trace_hull(side_start, opp_probe, side_hull).fraction < 0.75f) {
                            wish_xy = {};
                            move_speed = 0.0f;
                        }
                    }
                }
            }
            }
            if (bot.crouching) {
                nav_use_crouch_hull = true;
            }
        } else {
            // Advance along A* nav_waypoints preserving NavEdgeFlags (Rule 2)
            while (bot.nav_path_idx < bot.nav_waypoints.size()) {
                const auto& cur_wp = bot.nav_waypoints[bot.nav_path_idx];
                const bool is_vertical_edge =
                    (cur_wp.edge_flags & (ai::NavEdgeFlags::kLadder | ai::NavEdgeFlags::kPlatform)) != 0u;
                const f32 reach_xy = is_vertical_edge ? 40.0f : kNavWaypointReach;
                const f32 reach_z  = is_vertical_edge ? 26.0f : 64.0f;
                if (vec_dist_xy(bot.pos_g, cur_wp.pos_g) <= reach_xy &&
                    std::abs(bot.pos_g.z - cur_wp.pos_g.z) <= reach_z) {
                    bot.nav_path_idx += 1u;
                } else {
                    break;
                }
            }
            if (bot.nav_path_idx >= bot.nav_waypoints.size() && !bot.nav_waypoints.empty()) {
                bot.nav_waypoints.clear();
                bot.nav_path.clear();
                bot.nav_path_idx = 0u;
            }

            Vec3 target_pt = bot.goal_g;
            u16 active_edge_flags = 0u;
            Vec3 active_ladder_norm{};
            if (has_enemy && cur_wstats.is_melee) {
                target_pt = enemy_pos;
            } else if (bot.nav_path_idx < bot.nav_waypoints.size()) {
                target_pt = bot.nav_waypoints[bot.nav_path_idx].pos_g;
                active_edge_flags = bot.nav_waypoints[bot.nav_path_idx].edge_flags;
                active_ladder_norm = bot.nav_waypoints[bot.nav_path_idx].ladder_normal_g;
            } else if (bot.investigate_timer > 0.0f) {
                target_pt = bot.investigate_pos_g;
            }

            const Vec3 to_g = math::sub(target_pt, bot.pos_g);
            const f32 len_xy = std::sqrt(to_g.x * to_g.x + to_g.y * to_g.y);
            const f32 dz_target = target_pt.z - bot.pos_g.z;
            if (len_xy > 1e-3f) {
                wish_xy = {to_g.x / len_xy, to_g.y / len_xy, 0.0f};
            }

            // Execute NavEdgeFlags: Proactive Hull-3 crouch lookahead into vents/ducts, ladders, +use doors, breakables
            bool lookahead_crouch = ((active_edge_flags & ai::NavEdgeFlags::kCrouch) != 0u);
            if (!lookahead_crouch && bot.nav_path_idx + 1u < bot.nav_waypoints.size()) {
                const auto& next_wp = bot.nav_waypoints[bot.nav_path_idx + 1u];
                if ((next_wp.edge_flags & ai::NavEdgeFlags::kCrouch) != 0u &&
                    vec_dist_xy(bot.pos_g, target_pt) <= 88.0f) {
                    lookahead_crouch = true;
                }
            }
            if (!lookahead_crouch && col.valid() && (std::abs(wish_xy.x) > 1e-3f || std::abs(wish_xy.y) > 1e-3f)) {
                // Proactive overhang detection: if standing Hull-1 is blocked ahead but crouched Hull-3 fits, duck!
                const Vec3 h1_end{bot.pos_g.x + wish_xy.x * 42.0f, bot.pos_g.y + wish_xy.y * 42.0f, bot.pos_g.z + 2.0f};
                const auto tr_h1 = col.trace_hull({bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + 2.0f}, h1_end, 1u);
                if (tr_h1.fraction < 0.85f && tr_h1.hit_entity_id < 0) {
                    const Vec3 h3_start{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z - 16.0f};
                    const Vec3 h3_end{bot.pos_g.x + wish_xy.x * 42.0f, bot.pos_g.y + wish_xy.y * 42.0f, bot.pos_g.z - 16.0f};
                    const auto tr_h3 = col.trace_hull(h3_start, h3_end, 3u);
                    if (!tr_h3.start_solid && !tr_h3.all_solid && tr_h3.fraction >= 0.90f) {
                        lookahead_crouch = true;
                    }
                }
            }
            if (lookahead_crouch) {
                bot.crouching = true;
                nav_use_crouch_hull = true;
                move_speed = 115.0f;
            }

            const bool touching_lad = col.valid() && col.is_touching_ladder(bot.pos_g, 1u);
            if (((active_edge_flags & ai::NavEdgeFlags::kLadder) != 0u && std::abs(dz_target) > 12.0f) ||
                (touching_lad && std::abs(dz_target) > 22.0f && len_xy < 96.0f)) {
                nav_on_ladder = true;
                nav_ladder_vel_z = (dz_target >= 0.0f) ? 185.0f : -185.0f;
                move_speed = (std::abs(dz_target) > 28.0f) ? 70.0f : 155.0f;
                if (std::abs(active_ladder_norm.x) + std::abs(active_ladder_norm.y) > 0.2f && dz_target > 16.0f) {
                    // Press gently into ladder face while ascending, step onto floor at top
                    wish_xy.x = wish_xy.x * 0.65f - active_ladder_norm.x * 0.35f;
                    wish_xy.y = wish_xy.y * 0.65f - active_ladder_norm.y * 0.35f;
                }
            }

            if ((active_edge_flags & (ai::NavEdgeFlags::kDoor | ai::NavEdgeFlags::kPlatform)) != 0u &&
                vec_dist(bot.pos_g, target_pt) <= 112.0f) {
                out_events.bot_use_positions_g.push_back(bot.pos_g);
            }
            if ((active_edge_flags & ai::NavEdgeFlags::kBreakable) != 0u &&
                vec_dist(bot.pos_g, target_pt) <= 128.0f) {
                out_events.bot_breakable_rays_g.push_back({bot_eye, target_pt});
            }

            // Smooth corner-audio / LKP pre-aim, Corner Audio Ambush & Low-Confidence Stealth Walk
            if (!has_enemy) {
                const auto* heard = (bot.blind_timer <= 0.0f)
                    ? bot.ai_agent.perception().strongest_recent_sound(ai_sim_time_s_, 3.0f)
                    : nullptr;
                const f32 heard_dist = (heard != nullptr) ? vec_dist(bot.pos_g, heard->estimated_pos_g) : 9999.0f;
                // Trigger brief corner ambush when confident near cover and hearing a NEW close-range footstep/gunshot
                // (10s cooldown + sound timestamp consumption prevents infinite 1.6s freeze loops near cover!)
                if (heard != nullptr && heard_dist <= 320.0f && bot.near_cover &&
                    bot.confidence.total >= 0.50f && bot.ambush_timer <= 0.0f &&
                    bot.ambush_cooldown <= 0.0f && heard->timestamp_s > bot.last_ambush_sound_ts + 0.05f &&
                    !nav_on_ladder) {
                    bot.ambush_timer = 1.25f;
                    bot.ambush_cooldown = 10.0f;
                    bot.last_ambush_sound_ts = heard->timestamp_s;
                    bot.ambush_look_pos_g = heard->estimated_pos_g;
                }
                if (bot.ambush_timer > 0.0f && !nav_on_ladder) {
                    wish_xy = {};
                    move_speed = 0.0f;
                    bot.tactical_intent = BotTacticalIntent::Ambushing;
                    bot.ai_agent.motor().step_aim(
                        bot.ai_agent.personality(), bot_eye,
                        {bot.ambush_look_pos_g.x, bot.ambush_look_pos_g.y, bot.ambush_look_pos_g.z + 14.0f},
                        0.0f, 0.0f, safe_dt, bot.ai_agent.rng_state()
                    );
                    bot.yaw_rad = bot.ai_agent.motor().yaw_deg() * (math::kPi / 180.0f);
                } else {
                    if (bot.confidence.total < 0.40f && !nav_on_ladder && !nav_use_crouch_hull &&
                        (bot.investigate_timer > 0.0f || heard_dist <= 440.0f)) {
                        bot.stealth_walking = true;
                        move_speed = std::min(move_speed, 115.0f);
                        bot.tactical_intent = BotTacticalIntent::Stealth;
                    }
                    if (heard != nullptr) {
                        bot.ai_agent.motor().step_aim(
                            bot.ai_agent.personality(), bot_eye,
                            {heard->estimated_pos_g.x, heard->estimated_pos_g.y, heard->estimated_pos_g.z + 14.0f},
                            0.0f, 0.0f, safe_dt, bot.ai_agent.rng_state()
                        );
                        bot.yaw_rad = bot.ai_agent.motor().yaw_deg() * (math::kPi / 180.0f);
                    } else if (bot.investigate_timer > 0.0f && vec_dist_xy(bot.pos_g, bot.investigate_pos_g) > 24.0f) {
                        bot.ai_agent.motor().step_aim(
                            bot.ai_agent.personality(), bot_eye,
                            {bot.investigate_pos_g.x, bot.investigate_pos_g.y, bot.investigate_pos_g.z + 14.0f},
                            0.0f, 0.0f, safe_dt, bot.ai_agent.rng_state()
                        );
                        bot.yaw_rad = bot.ai_agent.motor().yaw_deg() * (math::kPi / 180.0f);
                    } else if (len_xy > 1e-3f) {
                        const Vec3 look_pt{target_pt.x, target_pt.y, bot_eye.z};
                        bot.ai_agent.motor().step_aim(
                            bot.ai_agent.personality(), bot_eye, look_pt,
                            0.0f, 0.0f, safe_dt, bot.ai_agent.rng_state()
                        );
                        bot.yaw_rad = bot.ai_agent.motor().yaw_deg() * (math::kPi / 180.0f);
                    }
                }
            }

            // Jump / crouch-jump / long-jump over ledges & into raised wall vents when next waypoint is higher (#31)
            if (!nav_on_ladder &&
                ((dz_target > 18.0f && dz_target <= 56.0f && len_xy < 120.0f) ||
                 ((active_edge_flags & (ai::NavEdgeFlags::kJump | ai::NavEdgeFlags::kCrouchJump | ai::NavEdgeFlags::kLongJump)) != 0u && len_xy < 180.0f)) &&
                std::abs(bot.vel_g.z) < 5.0f) {
                const bool need_crouch_tuck =
                    ((active_edge_flags & (ai::NavEdgeFlags::kCrouchJump | ai::NavEdgeFlags::kCrouch)) != 0u) ||
                    (dz_target > 34.0f);
                bot.vel_g.z = need_crouch_tuck ? 295.0f : 275.0f;
                if (need_crouch_tuck) {
                    bot.crouch_jump_hold_timer = 0.45f;
                    bot.crouching = true;
                    nav_use_crouch_hull = true;
                }
                if ((active_edge_flags & ai::NavEdgeFlags::kLongJump) != 0u) {
                    move_speed = 320.0f;
                }
            }

            // 4-ray local obstacle steering fallback when a wall/corner blocks the edge (#31)
            if (col.valid() && !nav_on_ladder && (std::abs(wish_xy.x) > 1e-3f || std::abs(wish_xy.y) > 1e-3f)) {
                const u32 steer_hull = nav_use_crouch_hull ? 3u : 1u;
                const f32 steer_z = bot.pos_g.z + (nav_use_crouch_hull ? -14.0f : 8.0f);
                const Vec3 probe_end{
                    bot.pos_g.x + wish_xy.x * 46.0f,
                    bot.pos_g.y + wish_xy.y * 46.0f,
                    steer_z
                };
                const physics::TraceResult ahead = col.trace_hull({bot.pos_g.x, bot.pos_g.y, steer_z}, probe_end, steer_hull);
                if (ahead.fraction < 0.88f && ahead.hit_entity_id > 0) {
                    // Closed door or breakable brush directly ahead: interact/break before detouring!
                    out_events.bot_use_positions_g.push_back(bot.pos_g);
                    if ((active_edge_flags & ai::NavEdgeFlags::kBreakable) != 0u) {
                        out_events.bot_breakable_rays_g.push_back({bot_eye, probe_end});
                    }
                }
                if (ahead.fraction < 0.88f && (active_edge_flags & (ai::NavEdgeFlags::kDoor | ai::NavEdgeFlags::kBreakable)) == 0u) {
                    const f32 base_ang = std::atan2(wish_xy.y, wish_xy.x);
                    constexpr std::array<f32, 4> kOffsets = {{0.62f, -0.62f, 1.30f, -1.30f}};
                    f32 best_frac = -1.0f;
                    f32 steer_ang = base_ang + ((bot.steer_dir >= 0.0f) ? 0.85f : -0.85f);
                    for (f32 off : kOffsets) {
                        const f32 cand_ang = base_ang + off;
                        const Vec3 cand_end{
                            bot.pos_g.x + std::cos(cand_ang) * 64.0f,
                            bot.pos_g.y + std::sin(cand_ang) * 64.0f,
                            steer_z
                        };
                        const f32 cf = col.trace_hull({bot.pos_g.x, bot.pos_g.y, steer_z}, cand_end, steer_hull).fraction;
                        const f32 bias = ((off > 0.0f) == (bot.steer_dir >= 0.0f)) ? 0.02f : 0.0f;
                        if (cf + bias > best_frac) {
                            best_frac = cf + bias;
                            steer_ang = cand_ang;
                        }
                    }
                    wish_xy = {std::cos(steer_ang), std::sin(steer_ang), 0.0f};
                    if (!has_enemy && bot.investigate_timer <= 0.0f) {
                        bot.yaw_rad = steer_ang;
                    }
                }
            }
        }

        // Unified ceiling clearance check (both combat & navigation): never stand up into a duct/vent ceiling!
        if (col.valid()) {
            const auto head_chk = col.trace_hull(bot.pos_g, bot.pos_g, 1u);
            if (head_chk.start_solid || head_chk.all_solid) {
                const Vec3 c_chk{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z - 18.0f};
                const auto h3_chk = col.trace_hull(c_chk, c_chk, 3u);
                if (!h3_chk.start_solid && !h3_chk.all_solid) {
                    bot.crouching = true;
                    bot.forced_crouch_ceiling = true;
                    nav_use_crouch_hull = true;
                    move_speed = std::min(move_speed, 115.0f);
                }
            }
        }

        move_actor_with_collision(
            bot.pos_g, bot.vel_g, wish_xy, move_speed, col, safe_dt,
            nav_use_crouch_hull, nav_on_ladder, nav_ladder_vel_z
        );
        const f32 actual_horiz_speed = std::hypot(bot.vel_g.x, bot.vel_g.y);
        bot.walking_gait = (actual_horiz_speed > 12.0f && !bot.crouching &&
                            (bot.stealth_walking || actual_horiz_speed < 145.0f));
        if (actual_horiz_speed > 12.0f) {
            const f32 ref_speed = bot.crouching ? 85.0f : (bot.walking_gait ? 115.0f : 220.0f);
            const f32 gait_rate = std::clamp(actual_horiz_speed / ref_speed, 0.45f, 1.20f);
            bot.anim_phase = std::fmod(bot.anim_phase + safe_dt * gait_rate, 1000.0f);
        } else {
            bot.anim_phase = std::fmod(bot.anim_phase + safe_dt, 1000.0f);
        }
        // Emit running footstep audio into AI hearing bus when moving un-crouched & non-stealth above silent walk speed (#42)
        if (!bot.crouching && !bot.stealth_walking && !nav_on_ladder && move_speed >= 150.0f &&
            vec_dist_xy(bot.pos_g, bot.last_pos_g) > 60.0f * safe_dt) {
            bot.footstep_emit_timer -= safe_dt;
            if (bot.footstep_emit_timer <= 0.0f) {
                bot.footstep_emit_timer = 0.34f;
                emit_ai_sound(&col, ai::SoundEvent{
                    bot.pos_g, bot.id, bot.team, ai::SoundKind::FootstepRun, 760.0f, ai_sim_time_s_
                });
            }
        }

        // Tiered stuck recovery: jump at 0.28s, skip snagged local waypoint at 0.60s, full reroute + pickup cooldown at 1.10s (#31)
        const f32 moved = vec_dist_xy(bot.pos_g, bot.last_pos_g);
        if (move_speed > 20.0f && moved < move_speed * safe_dt * 0.18f) {
            bot.stuck_timer += safe_dt;
            if (bot.stuck_timer > 0.25f && bot.stuck_timer < 0.35f && std::abs(bot.vel_g.z) < 5.0f) {
                bot.vel_g.z = 275.0f;
            }
            if (bot.stuck_timer > 0.60f && !bot.stuck_skipped_wp) {
                bot.stuck_skipped_wp = true;
                bot.steer_dir = -bot.steer_dir;
                if (bot.nav_path_idx + 1u < bot.nav_waypoints.size()) {
                    bot.nav_path_idx += 1u;
                }
            }
            if (bot.stuck_timer > 1.10f) {
                bot.stuck_timer = 0.0f;
                bot.stuck_skipped_wp = false;
                bot.strafe_dir = -bot.strafe_dir;
                bot.steer_dir = -bot.steer_dir;
                bot.detour_timer = 2.5f;
                if (bot.claimed_pickup_id >= 0) {
                    bot.last_failed_pickup_id = bot.claimed_pickup_id;
                    bot.failed_pickup_cooldown = 8.0f;
                    bot.claimed_pickup_id = -1;
                }
                bot.goal_commit_timer = 2.0f;
                assign_bot_goal(bot, pick_bot_goal(bot), true);
            }
        } else {
            bot.stuck_timer = 0.0f;
            bot.stuck_skipped_wp = false;
        }
        bot.last_pos_g = bot.pos_g;

        // 5. Update animation state & trigger non-looping shoot recoil from frame 0
        if (fired_this_tick) {
            bot.upper_anim_time_s = 0.0f;
            bot.shoot_pose_hold_s = 0.28f;
        }
        if (bot.reload_timer > 0.0f) {
            bot.anim_state = CsBotAnimState::Reload;
        } else if (fired_this_tick || bot.shoot_pose_hold_s > 0.0f) {
            bot.anim_state = CsBotAnimState::Shoot;
        } else if (bot.crouching) {
            bot.anim_state = CsBotAnimState::Crouch;
        } else if (actual_horiz_speed > 15.0f || moved > 0.25f) {
            bot.anim_state = CsBotAnimState::Run;
        } else {
            bot.anim_state = CsBotAnimState::Idle;
        }
    }
}

bool CsMatchSystem::damage_bot(
    i32 bot_id,
    f32 dmg,
    bool headshot,
    std::string_view killer_name,
    std::string_view weapon_name,
    CsMatchEvents& out_events,
    f32 armor_penetration,
    u8 attacker_team,
    const physics::BspCollisionWorld* col,
    std::string_view weapon_classname,
    i32 attacker_entity_id,
    Vec3 attacker_pos_g
) {
    CsBot* bot = find_bot(bot_id);
    if (bot == nullptr || !bot->alive || dmg <= 0.0f) {
        return false;
    }

    f32 effective_dmg = dmg;
    if (bot->armor > 0.0f && (!headshot || bot->has_helmet)) {
        const f32 pen = std::clamp(std::isfinite(armor_penetration) ? armor_penetration : 0.75f, 0.0f, 1.0f);
        f32 hp_dmg = dmg * pen;
        f32 armor_dmg = (dmg - hp_dmg) * 0.5f;
        if (armor_dmg > bot->armor) {
            armor_dmg = bot->armor;
            hp_dmg = dmg - armor_dmg * 2.0f;
        }
        bot->armor = std::max(0.0f, bot->armor - armor_dmg);
        effective_dmg = std::max(1.0f, hp_dmg);
    }

    bot->health -= effective_dmg;
    bot->los_check_timer = 0.0f;
    bot->last_damage_taken_s = ai_sim_time_s_;
    bot->last_attacker_entity_id = attacker_entity_id;
    const bool has_att_pos = (std::abs(attacker_pos_g.x) + std::abs(attacker_pos_g.y) + std::abs(attacker_pos_g.z) > 1e-3f);
    if (has_att_pos) {
        bot->last_attacker_pos_g = attacker_pos_g;
        bot->investigate_pos_g = attacker_pos_g;
        bot->investigate_timer = std::max(bot->investigate_timer, 3.0f);
        if (attacker_entity_id >= 0) {
            bot->ai_agent.perception().ingest_shared_threat(
                attacker_entity_id, attacker_team, attacker_pos_g, ai_sim_time_s_, 0.85f
            );
        }
    }
    {
        const u8 d_slot = (bot->team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;
        const Vec3 threat_p = has_att_pos ? attacker_pos_g : bot->cached_enemy_pos_g;
        ai_squads_[d_slot].report_engage1_damaged(bot->id, attacker_entity_id, bot->pos_g, threat_p, ai_sim_time_s_);
    }
    if (bot->health > 0.0f) {
        push_sound(out_events, deathmatch_ffa_ ? "player/pl_pain2.wav" : "player/bhit_flesh-1.wav", bot->pos_g, 0.85f, true);
        return false;
    }

    bot->health = 0.0f;
    bot->alive = false;
    bot->crouching = false;
    bot->anim_state = CsBotAnimState::Dead;
    bot->death_timer = 0.0f;
    bot->has_active_target = false;
    bot->cached_enemy_visible = false;
    bot->cached_enemy_is_player = false;
    bot->cached_enemy_bot_id = -1;
    bot->investigate_timer = 0.0f;
    bot->nav_path.clear();
    bot->nav_waypoints.clear();
    bot->nav_path_idx = 0u;
    bot->repath_pending = false;
    bot->force_repath_pending = false;
    bot->active_satchels = 0;
    disarm_bot_satchels(bot->id);
    bot->deaths += 1;
    bot->kill_streak = 0;
    ai::adjust_morale(bot->ai_agent.personality(), -1);
    if (!ai_nav_graph_.empty()) {
        const i32 v_node = ai_nav_graph_.nearest_node(bot->pos_g, col, 384.0f);
        const u8 d_slot = (bot->team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;
        if (v_node >= 0) {
            ai_nav_graph_.record_death_danger(v_node, -1, d_slot, 1.0f);
        }
        ai_squads_[d_slot].record_teammate_death(-1, bot->pos_g, ai_sim_time_s_);
        ai_squads_[d_slot].report_bot_death(bot->id, -1, bot->pos_g, bot->cached_enemy_pos_g, v_node, ai_sim_time_s_);
    }

    const u8 killer_team = deathmatch_ffa_
                               ? kCsTeamNone
                               : ((attacker_team != kCsTeamNone)
                                      ? attacker_team
                                      : ((bot->team == kCsTeamT) ? kCsTeamCT : kCsTeamT));
    const u8 victim_team = deathmatch_ffa_ ? kCsTeamNone : bot->team;
    push_kill_feed(
        out_events,
        killer_name.empty() ? "Player" : killer_name,
        bot->name,
        weapon_name.empty() ? "Weapon" : weapon_name,
        headshot,
        killer_team,
        victim_team,
        weapon_classname
    );

    const char* die_snd = kDeathSounds[next_rand() % kDeathSounds.size()];
    push_sound(out_events, resolve_bot_sound(die_snd), bot->pos_g, 0.9f, true);
    drop_bot_gear(*bot, col);
    return true;
}

void CsMatchSystem::record_bot_kill_on_player(
    i32 attacker_bot_id,
    std::string_view player_name,
    u8 player_team,
    std::string_view weapon_name,
    std::string_view weapon_classname,
    bool headshot,
    CsMatchEvents& out_events
) {
    CsBot* attacker = find_bot(attacker_bot_id);
    if (attacker == nullptr) {
        return;
    }
    const bool valid_enemy = deathmatch_ffa_ || (player_team == kCsTeamNone) || (attacker->team != player_team);
    if (valid_enemy) {
        attacker->kills += 1;
        attacker->kill_streak += 1;
        ai::adjust_morale(attacker->ai_agent.personality(), 1);
        attacker->money = std::min(16000, attacker->money + 300);
    } else {
        attacker->kills -= 1;
        attacker->money = std::max(0, attacker->money - 3300);
    }

    const std::string_view w_disp = !weapon_name.empty() ? weapon_name : std::string_view(attacker->weapon_name);
    const std::string_view w_cls = !weapon_classname.empty() ? weapon_classname : std::string_view(attacker->weapon_classname);
    push_kill_feed(
        out_events,
        attacker->name,
        player_name.empty() ? "Player" : player_name,
        w_disp.empty() ? "Weapon" : w_disp,
        headshot,
        deathmatch_ffa_ ? kCsTeamNone : attacker->team,
        deathmatch_ffa_ ? kCsTeamNone : player_team,
        w_cls
    );
}

CsRaycastHit CsMatchSystem::raycast_hit_bot_or_hostage(
    Vec3 start_g,
    Vec3 end_g,
    u8 shooter_team,
    bool friendly_fire
) const noexcept {
    CsRaycastHit best{};
    best.hit = false;
    best.fraction = 1.0f;

    const auto test_humanoid = [&](Vec3 center_g, i32 id, bool is_hostage, bool crouched) {
        // Test head hitbox first for clean headshot priority.
        // center_g is canonical Hull-1 center (feet + 36u); when crouched (Hull-3: 36u total height),
        // both head and body bounds drop cleanly to [feet, feet + 36u].
        const f32 feet_z = center_g.z - kPlayerHalfHeight;
        const f32 head_min_z = crouched ? (feet_z + 24.0f) : (center_g.z + kHeadMinZ);
        const f32 head_max_z = crouched ? (feet_z + 38.0f) : (center_g.z + kHeadMaxZ);
        const Vec3 head_min{center_g.x - kHeadRadius, center_g.y - kHeadRadius, head_min_z};
        const Vec3 head_max{center_g.x + kHeadRadius, center_g.y + kHeadRadius, head_max_z};
        f32 head_frac = 1.0f;
        if (ray_intersects_aabb(start_g, end_g, head_min, head_max, head_frac) && head_frac < best.fraction) {
            best.hit = true;
            best.is_hostage = is_hostage;
            best.target_id = id;
            best.headshot = true;
            best.fraction = head_frac;
            best.hit_pos_g = vec_add(start_g, vec_scale(math::sub(end_g, start_g), head_frac));
            return;
        }

        const f32 body_max_z = crouched ? (feet_z + 36.0f) : (center_g.z + kPlayerHalfHeight);
        const Vec3 body_min{center_g.x - kPlayerRadius, center_g.y - kPlayerRadius, feet_z};
        const Vec3 body_max{center_g.x + kPlayerRadius, center_g.y + kPlayerRadius, body_max_z};
        f32 body_frac = 1.0f;
        if (ray_intersects_aabb(start_g, end_g, body_min, body_max, body_frac) && body_frac < best.fraction) {
            best.hit = true;
            best.is_hostage = is_hostage;
            best.target_id = id;
            best.headshot = false;
            best.fraction = body_frac;
            best.hit_pos_g = vec_add(start_g, vec_scale(math::sub(end_g, start_g), body_frac));
        }
    };

    for (const auto& bot : bots_) {
        if (!bot.alive) {
            continue;
        }
        if (!friendly_fire && !deathmatch_ffa_ && shooter_team != kCsTeamNone && bot.team == shooter_team) {
            continue;
        }
        test_humanoid(bot.pos_g, bot.id, false, bot.crouching);
    }

    for (std::size_t i = 0; i < hostages_.size(); ++i) {
        const auto& h = hostages_[i];
        if (!h.alive || h.rescued) {
            continue;
        }
        if (h.is_chicken) {
            const Vec3 cmin{h.origin_g.x - 14.0f, h.origin_g.y - 14.0f, h.origin_g.z - 4.0f};
            const Vec3 cmax{h.origin_g.x + 14.0f, h.origin_g.y + 14.0f, h.origin_g.z + 22.0f};
            f32 frac = 1.0f;
            if (ray_intersects_aabb(start_g, end_g, cmin, cmax, frac) && frac < best.fraction) {
                best.hit = true;
                best.is_hostage = true;
                best.target_id = static_cast<i32>(i);
                best.headshot = false;
                best.fraction = frac;
                best.hit_pos_g = vec_add(start_g, vec_scale(math::sub(end_g, start_g), frac));
            }
        } else {
            test_humanoid(h.origin_g, static_cast<i32>(i), true, false);
        }
    }

    return best;
}

int CsMatchSystem::alive_ct_bots() const noexcept {
    int count = 0;
    for (const auto& b : bots_) {
        if (b.alive && b.team == kCsTeamCT) {
            ++count;
        }
    }
    return count;
}

int CsMatchSystem::alive_t_bots() const noexcept {
    int count = 0;
    for (const auto& b : bots_) {
        if (b.alive && b.team == kCsTeamT) {
            ++count;
        }
    }
    return count;
}


} // namespace gsr::world
