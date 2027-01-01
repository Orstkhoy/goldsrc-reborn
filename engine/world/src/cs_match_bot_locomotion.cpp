#include "gsr/world/cs_match.hpp"
#include "cs_match_internal.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::world {

using namespace cs_detail;

void CsMatchSystem::step_bot_locomotion(
    CsBot& bot,
    const physics::BspCollisionWorld& col,
    f32 safe_dt,
    CsMatchEvents& out_events,
    bool busy_with_objective,
    bool has_enemy,
    bool is_melee_weapon,
    u32 diff_idx,
    f32 crouch_chance,
    f32 best_enemy_dist,
    Vec3 enemy_pos,
    Vec3 bot_eye,
    bool want_counter_strafe,
    bool coalition_member,
    bool bounty_just_activated,
    bool fired_this_tick,
    const WorldSimulation* world_sim
) {
    // Jump pads, belts and gravity work for bots as for players
    physics::ZoneQuery zones{};
    if (world_sim != nullptr) {
        zones = [world_sim, &col](const physics::PlayerMove& moved) { return world_sim->zone_effects(moved, col); };
    }

    // 4. Navigation, A* waypoint following & tactical combat movement
    if (busy_with_objective) {
        if (col.valid()) {
            if (!bot.player_move_synced) {
                sync_bot_to_player_move(bot);
            }
            configure_bot_move_params(bot, false);
            physics::MoveCommand cmd{};
            cmd.yaw = (math::kPi * 0.5f) - bot.yaw_rad;
            cmd.crouch = bot.crouching || bot.forced_crouch_ceiling;
            bot.player_move.step(col, cmd, safe_dt, zones);
            sync_bot_from_player_move(bot);
        } else {
            bot.vel_g.x = 0.0f;
            bot.vel_g.y = 0.0f;
        }
        return;
    }

    bot.strafe_timer -= safe_dt;
    if (bot.strafe_timer <= 0.0f) {
        bot.strafe_dir = -bot.strafe_dir;
        bot.strafe_timer = rand_range(0.55f, 1.35f);
        if (bot.forced_crouch_active) {
            bot.crouching = bot.forced_crouch_value;
        } else if (has_enemy && !is_melee_weapon && diff_idx >= 1u && best_enemy_dist > 200.0f) {
            bot.crouching = (rand_unit() < crouch_chance);
        } else {
            bot.crouching = false;
        }
    }
    if (bot.forced_crouch_active) {
        bot.crouching = bot.forced_crouch_value;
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
        bot.puppeteer_hold_timer <= 0.0f &&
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
    bool want_jump = false;
    if (has_enemy && !is_melee_weapon) {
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
        if (has_enemy && is_melee_weapon) {
            target_pt = enemy_pos;
        } else if (bot.nav_path_idx < bot.nav_waypoints.size()) {
            target_pt = bot.nav_waypoints[bot.nav_path_idx].pos_g;
            active_edge_flags = bot.nav_waypoints[bot.nav_path_idx].edge_flags;
            active_ladder_norm = bot.nav_waypoints[bot.nav_path_idx].ladder_normal_g;
        } else if (bot.investigate_timer > 0.0f) {
            target_pt = bot.investigate_pos_g;
        }
        bot.active_target_pos_g = target_pt;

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

        // Jump / crouch-jump / long-jump over ledges & into raised wall vents when next waypoint is higher (#31, #77)
        if (!nav_on_ladder &&
            ((dz_target > 18.0f && dz_target <= 56.0f && len_xy < 120.0f) ||
             ((active_edge_flags & (ai::NavEdgeFlags::kJump | ai::NavEdgeFlags::kCrouchJump | ai::NavEdgeFlags::kLongJump)) != 0u && len_xy < 180.0f)) &&
            bot.on_ground) {
            const bool need_crouch_tuck =
                ((active_edge_flags & (ai::NavEdgeFlags::kCrouchJump | ai::NavEdgeFlags::kCrouch)) != 0u) ||
                (dz_target > 34.0f);
            want_jump = true;
            if (!col.valid()) {
                bot.vel_g.z = need_crouch_tuck ? 295.0f : 275.0f;
            }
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

    // Wire HumanMotor teammate separation, skill-gated air-strafe, and stuck watchdog
    if (!nav_on_ladder && bot.water_level < 2u && !nav_use_crouch_hull && move_speed > 20.0f) {
        std::array<Vec3, 16> mate_pos{};
        std::size_t mate_count = 0u;
        for (const auto& ob : bots_) {
            if (!ob.alive || ob.id == bot.id || mate_count >= mate_pos.size()) continue;
            if (!deathmatch_ffa_ && ob.team == bot.team) {
                if (vec_dist_xy(bot.pos_g, ob.pos_g) < 96.0f) {
                    mate_pos[mate_count++] = ob.pos_g;
                }
            }
        }
        if (mate_count > 0u) {
            const Vec3 sep = ai::HumanMotor::compute_separation(
                bot.pos_g,
                std::span<const Vec3>(mate_pos.data(), mate_count),
                bot.forced_crouch_ceiling,
                44.0f
            );
            if (std::abs(sep.x) + std::abs(sep.y) > 1e-3f) {
                wish_xy.x += sep.x * 0.45f;
                wish_xy.y += sep.y * 0.45f;
                const f32 wlen = std::hypot(wish_xy.x, wish_xy.y);
                if (wlen > 1e-3f) {
                    wish_xy.x /= wlen;
                    wish_xy.y /= wlen;
                }
            }
        }

        ai::MotorOutput motor_out{};
        motor_out.forward_move = 1.0f;
        const bool on_ground = bot.on_ground;
        bot.ai_agent.motor().air_strafe(
            static_cast<ai::BotDifficulty>(std::clamp<u32>(diff_idx, 0u, 3u)),
            on_ground,
            !has_enemy && !bot.near_cover,
            bot.forced_crouch_ceiling,
            bot.vel_g,
            bot.yaw_rad * (180.0f / math::kPi),
            safe_dt,
            motor_out
        );
        if (motor_out.air_strafing && !on_ground && std::abs(motor_out.side_move) > 0.05f) {
            const f32 cy = std::cos(bot.yaw_rad);
            const f32 sy = std::sin(bot.yaw_rad);
            wish_xy.x = std::clamp(wish_xy.x - sy * motor_out.side_move * 0.35f, -1.0f, 1.0f);
            wish_xy.y = std::clamp(wish_xy.y + cy * motor_out.side_move * 0.35f, -1.0f, 1.0f);
        }
        bot.ai_agent.motor().update_stuck_watchdog(bot.pos_g, move_speed > 20.0f, safe_dt, motor_out);
        if (motor_out.buttons & ai::ButtonBits::kJump) {
            if (on_ground) {
                want_jump = true;
                if (!col.valid()) {
                    bot.vel_g.z = 275.0f;
                }
            }
        }
    }

    // Check stuck-recovery jump request before stepping PlayerMove so jump goes through PlayerMove::check_jump
    if (!nav_on_ladder && bot.on_ground && bot.stuck_timer > 0.25f && bot.stuck_timer < 0.35f) {
        want_jump = true;
    }

    if (bot.puppeteer_hold_timer > 0.0f) {
        wish_xy = {};
        move_speed = 0.0f;
        want_jump = false;
    }

    if (has_enemy && !is_melee_weapon) {
        bot.active_target_pos_g = enemy_pos;
    }
    const bool was_airborne = !bot.on_ground && (bot.water_level == 0u) && !nav_on_ladder;
    const f32 pre_step_fall_speed = std::max(bot.prev_fall_speed, -bot.vel_g.z);
    bool new_on_ground = bot.on_ground;
    if (col.valid()) {
        if (!bot.player_move_synced) {
            sync_bot_to_player_move(bot);
        }
        configure_bot_move_params(bot, false);

        physics::MoveCommand cmd{};
        cmd.yaw = (math::kPi * 0.5f) - bot.yaw_rad;
        const Vec3 fwd_g{std::sin(cmd.yaw), std::cos(cmd.yaw), 0.0f};
        const Vec3 right_g{std::cos(cmd.yaw), -std::sin(cmd.yaw), 0.0f};
        const f32 base_speed = deathmatch_ffa_ ? 320.0f : 250.0f;
        const f32 speed_scale = std::clamp(move_speed / base_speed, 0.0f, 1.0f);
        cmd.forward = std::clamp((wish_xy.x * fwd_g.x + wish_xy.y * fwd_g.y) * speed_scale, -1.0f, 1.0f);
        cmd.right   = std::clamp((wish_xy.x * right_g.x + wish_xy.y * right_g.y) * speed_scale, -1.0f, 1.0f);
        cmd.crouch  = bot.crouching || nav_use_crouch_hull || bot.forced_crouch_ceiling;
        cmd.jump    = want_jump && bot.on_ground;
        cmd.sprint  = bot.stealth_walking && !deathmatch_ffa_;

        if (nav_on_ladder) {
            cmd.jump = false;
            cmd.pitch = (nav_ladder_vel_z >= 0.0f) ? 1.0f : -1.0f;
            cmd.up = std::clamp(nav_ladder_vel_z / 140.0f, -1.0f, 1.0f);
        } else if (bot.water_level >= 2u) {
            if (bot.underwater_time_s > 7.0f || bot.active_target_pos_g.z > bot.pos_g.z + 12.0f) {
                cmd.jump = true;
                cmd.crouch = false;
            } else if (bot.active_target_pos_g.z < bot.pos_g.z - 12.0f) {
                cmd.crouch = true;
                cmd.jump = false;
            } else {
                cmd.jump = false;
            }
        }

        bot.player_move.step(col, cmd, safe_dt, zones);
        sync_bot_from_player_move(bot);
        new_on_ground = bot.on_ground;
    } else {
        move_actor_with_collision(
            bot.pos_g, bot.vel_g, wish_xy, move_speed, col, safe_dt,
            nav_use_crouch_hull, nav_on_ladder, nav_ladder_vel_z,
            bot.water_level, bot.active_target_pos_g.z, bot.underwater_time_s,
            bot.base_vel_g, &new_on_ground
        );
    }
    if (bot.ground_entity_id > 0 && bot.vel_g.z <= 10.0f && bot.water_level < 2u) {
        new_on_ground = true;
    }
    if (bot.water_level == 0u && !nav_on_ladder) {
        if (!new_on_ground) {
            bot.prev_fall_speed = std::max(pre_step_fall_speed, -bot.vel_g.z);
        } else {
            if (was_airborne || pre_step_fall_speed > 580.0f) {
                apply_bot_fall_damage(bot, pre_step_fall_speed, col, out_events);
            }
            bot.prev_fall_speed = 0.0f;
        }
    } else {
        bot.prev_fall_speed = 0.0f;
    }
    bot.on_ground = new_on_ground;
    const f32 actual_horiz_speed = std::hypot(bot.vel_g.x, bot.vel_g.y);
    bot.walking_gait = (actual_horiz_speed > 12.0f && !bot.crouching &&
                        (bot.stealth_walking || actual_horiz_speed < 145.0f));
    if (!bot.forced_mdl_freeze_frame) {
        if (actual_horiz_speed > 12.0f) {
            const f32 ref_speed = bot.crouching ? 85.0f : (bot.walking_gait ? 115.0f : 220.0f);
            const f32 gait_rate = std::clamp(actual_horiz_speed / ref_speed, 0.45f, 1.20f);
            bot.anim_phase = std::fmod(bot.anim_phase + safe_dt * gait_rate, 1000.0f);
        } else {
            bot.anim_phase = std::fmod(bot.anim_phase + safe_dt, 1000.0f);
        }
        if (bot.forced_mdl_sequence >= 0) {
            bot.forced_mdl_time_s = std::fmod(bot.forced_mdl_time_s + safe_dt, 1000.0f);
        }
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
        if (bot.stuck_timer > 0.25f && bot.stuck_timer < 0.35f && bot.on_ground && !col.valid()) {
            bot.vel_g.z = 275.0f;
            bot.on_ground = false;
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

} // namespace gsr::world
