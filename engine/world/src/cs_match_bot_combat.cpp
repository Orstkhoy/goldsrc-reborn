#include "gsr/world/cs_match.hpp"

#include "cs_match_internal.hpp"
#include "gsr/formats/mdl10.hpp"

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
    f32 ladder_vel_z,
    u8 water_level,
    f32 swim_target_z,
    f32 underwater_time_s,
    Vec3 base_vel_g,
    bool* out_on_ground
) const noexcept {
    const bool in_deep_water = (water_level >= 2u);
    if (in_deep_water) {
        // GoldSrc viscous water drag + 3D swimming toward active target Z or surface for air
        const f32 water_speed = speed * 0.72f;
        const f32 wish_vx = wish_dir_xy.x * water_speed + base_vel_g.x;
        const f32 wish_vy = wish_dir_xy.y * water_speed + base_vel_g.y;
        const f32 drag = std::clamp(4.0f * dt, 0.0f, 1.0f);
        vel_g.x += (wish_vx - vel_g.x) * drag;
        vel_g.y += (wish_vy - vel_g.y) * drag;

        f32 target_vz = 0.0f;
        if (underwater_time_s > 7.0f) {
            target_vz = 185.0f; // Swim toward surface before drowning
        } else if (swim_target_z > pos_g.z + 12.0f) {
            target_vz = 165.0f;
        } else if (swim_target_z < pos_g.z - 12.0f) {
            target_vz = -130.0f;
        } else {
            // Mild positive buoyancy near neutral hover
            target_vz = 18.0f;
        }
        target_vz += base_vel_g.z;
        vel_g.z += (target_vz - vel_g.z) * std::clamp(3.5f * dt, 0.0f, 1.0f);
    } else {
        vel_g.x = wish_dir_xy.x * speed + base_vel_g.x;
        vel_g.y = wish_dir_xy.y * speed + base_vel_g.y;
        if (on_ladder) {
            vel_g.z = ladder_vel_z;
        } else {
            vel_g.z = vel_g.z - kGravityGoldSrc * dt + base_vel_g.z * dt;
        }
    }

    if (!col.valid()) {
        pos_g.x += vel_g.x * dt;
        pos_g.y += vel_g.y * dt;
        if (on_ladder || in_deep_water) {
            pos_g.z += vel_g.z * dt;
            if (out_on_ground != nullptr) *out_on_ground = false;
        } else {
            if (out_on_ground != nullptr) *out_on_ground = (vel_g.z <= 0.0f);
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
        if (out_on_ground != nullptr) *out_on_ground = false;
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

    const f32 snap_down = (in_deep_water || vel_g.z > 10.0f) ? 0.0f : 2.0f;
    const Vec3 vert_end{phys_p.x, phys_p.y, phys_p.z + vel_g.z * dt - snap_down};
    physics::TraceResult floor_tr = col.trace_hull(phys_p, vert_end, hull);
    bool grounded = false;
    if (floor_tr.all_solid) {
        constexpr std::array<Vec3, 12> kNudgeOffsets = {{
            {0.0f, 0.0f, 1.0f},  {0.0f, 0.0f, 2.0f},  {0.0f, 0.0f, 4.0f},
            {1.0f, 0.0f, 0.0f},  {-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},  {0.0f, -1.0f, 0.0f},
            {2.0f, 0.0f, 0.0f},  {-2.0f, 0.0f, 0.0f}, {0.0f, 2.0f, 0.0f},  {0.0f, -2.0f, 0.0f},
            {0.0f, 0.0f, -2.0f}
        }};
        for (const Vec3& off : kNudgeOffsets) {
            const Vec3 cand{phys_p.x + off.x, phys_p.y + off.y, phys_p.z + off.z};
            const physics::TraceResult ntr = col.trace_hull(cand, cand, hull);
            if (!ntr.all_solid && !ntr.start_solid) {
                phys_p = cand;
                const Vec3 retry_end{phys_p.x, phys_p.y, phys_p.z + vel_g.z * dt - snap_down};
                floor_tr = col.trace_hull(phys_p, retry_end, hull);
                break;
            }
        }
    }
    if (!floor_tr.all_solid) {
        phys_p = floor_tr.end_pos;
        if (floor_tr.fraction < 1.0f) {
            if (vel_g.z <= 0.0f && floor_tr.plane_normal.z > 0.7f) {
                vel_g.z = 0.0f;
                grounded = true;
            } else if (vel_g.z > 0.0f && floor_tr.plane_normal.z < -0.5f) {
                vel_g.z = 0.0f;
            }
        }
    } else if (vel_g.z < 0.0f) {
        // Fallback: never leave an actor suspended in mid-air when trapped inside a clipnode
        const physics::TraceResult pt_tr = col.trace_hull(phys_p, vert_end, 0u);
        if (!pt_tr.all_solid) {
            phys_p = pt_tr.end_pos;
            if (pt_tr.fraction < 1.0f && pt_tr.plane_normal.z > 0.7f) {
                vel_g.z = 0.0f;
                grounded = true;
            }
        } else {
            vel_g.z = 0.0f;
            grounded = true;
        }
    }
    if (out_on_ground != nullptr) {
        *out_on_ground = grounded;
    }
    pos_g = {phys_p.x, phys_p.y, phys_p.z - z_shift};
}

void CsMatchSystem::drop_bot_gear(CsBot& bot, const physics::BspCollisionWorld* col) {
    const auto st = weapon_stats_for(bot.weapon_classname);
    // CS 1.6 drops the best held gun on death, so pistol rounds leave pistols behind too (#111)
    if (st.is_primary || (!deathmatch_ffa_ && is_pistol_classname(st.classname))) {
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
    if (bot.team == kCsTeamCT && bot.has_defuse_kit) {
        bot.has_defuse_kit = false;
        (void)drop_weapon(
            "item_thighpack",
            "Defuse Kit",
            "models/w_thighpack.mdl",
            {bot.pos_g.x - 8.0f, bot.pos_g.y, bot.pos_g.z - 24.0f},
            0,
            0,
            false,
            0.35f,
            col,
            false,
            false,
            true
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
    CsMatchEvents& out_events,
    const physics::BspCollisionWorld* col
) {
    const auto release_lock = [&]() {
        if (bomb_.active_defuser_bot_id == bot.id) {
            bomb_.active_defuser_bot_id = -1;
            if (!bomb_.defusing_by_player) {
                bomb_.defusing_active = false;
                bomb_.defuse_progress = 0.0f;
                bomb_.defusing_with_kit = false;
            }
        }
    };

    if (bot.team == kCsTeamCT && bomb_.c4_planted && !nearby_threat &&
        can_defuse_c4(bot.pos_g, bot.on_ground, col)) {
        if (is_another_defuser_active(bot.id)) {
            bot.defuse_timer = 0.0f;
            bot.fake_defuse_timer = 0.0f;
            bot.crouching = false;
            bot.tactical_intent = BotTacticalIntent::Ambushing;
            return false;
        }
        if (bot.fake_defuse_timer > 0.0f) {
            bot.fake_defuse_timer -= dt;
            if (bot.fake_defuse_timer <= 0.0f) {
                bot.fake_defuse_timer = 0.0f;
                bot.defuse_timer = 0.0f;
                bot.crouching = false;
                release_lock();
                return false;
            }
            bot.crouching = true;
            bot.anim_state = CsBotAnimState::Defuse;
            bot.tactical_intent = BotTacticalIntent::Defusing;
            bomb_.active_defuser_bot_id = bot.id;
            bomb_.defusing_active = true;
            bomb_.defusing_with_kit = bot.has_defuse_kit;
            const f32 needed = bot.has_defuse_kit ? kC4DefuseKitS : kC4DefuseNoKitS;
            bomb_.defuse_progress = std::clamp(bot.defuse_timer / needed, 0.0f, 1.0f);
            return true;
        }

        if (bot.defuse_timer <= 0.0f) {
            const i32 alive_t = alive_t_members();
            const i32 alive_ct = alive_ct_members();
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
                release_lock();
                return false;
            }
            push_sound(out_events, "weapons/c4_disarm.wav", bomb_.c4_pos_g, 0.9f, true);
            if (dplan.plan == ai::CsDefusePlan::FakeDefuse) {
                bot.fake_defuse_timer = dplan.fake_duration_s;
                bot.last_fake_defuse_s = ai_sim_time_s_;
                bot.crouching = true;
                bot.anim_state = CsBotAnimState::Defuse;
                bot.tactical_intent = BotTacticalIntent::Defusing;
                bomb_.active_defuser_bot_id = bot.id;
                bomb_.defusing_active = true;
                bomb_.defusing_with_kit = bot.has_defuse_kit;
                bomb_.defuse_progress = 0.0f;
                return true;
            }
        }

        bot.crouching = true;
        bot.anim_state = CsBotAnimState::Defuse;
        bot.tactical_intent = BotTacticalIntent::Defusing;
        bot.defuse_timer += dt;
        const f32 needed = bot.has_defuse_kit ? kC4DefuseKitS : kC4DefuseNoKitS;
        bomb_.active_defuser_bot_id = bot.id;
        bomb_.defusing_active = true;
        bomb_.defusing_with_kit = bot.has_defuse_kit;
        bomb_.defuse_progress = std::clamp(bot.defuse_timer / needed, 0.0f, 1.0f);
        if (bot.defuse_timer >= needed) {
            bot.defuse_timer = 0.0f;
            bot.crouching = false;
            bomb_.c4_planted = false;
            bomb_.defusing_active = false;
            bomb_.defuse_progress = 0.0f;
            bomb_.active_defuser_bot_id = -1;
            bomb_.defusing_by_player = false;
            bomb_.defusing_with_kit = false;
            out_events.bomb_defused = true;
            push_sound(out_events, "radio/bombdef.wav", bomb_.c4_pos_g, 1.0f, false);
            out_events.hud_messages.push_back("The bomb has been defused!");
        }
        return true;
    }
    bot.defuse_timer = 0.0f;
    bot.fake_defuse_timer = 0.0f;
    release_lock();
    return false;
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
    Vec3 attacker_pos_g,
    i32 hitgroup
) {
    CsBot* bot = find_bot(bot_id);
    if (bot == nullptr || !bot->alive || dmg <= 0.0f) {
        return false;
    }

    const bool shield_active = bot->has_shield && bot->shield_closed && bot->reload_timer <= 0.0f;
    if ((hitgroup == formats::kHitGroupShield && shield_active) ||
        is_shield_deflecting(*bot, attacker_pos_g, weapon_classname)) {
        push_sound(out_events, "weapons/ric_metal-1.wav", bot->pos_g, 0.9f, true);
        return false;
    }

    // CS 1.6 (#99): Legs (LeftLeg/RightLeg) are never protected by Kevlar!
    const bool is_leg_hit =
        (hitgroup == formats::kHitGroupLeftLeg || hitgroup == formats::kHitGroupRightLeg);
    const bool absorbed_by_armor =
        (!is_leg_hit && bot->armor > 0.0f && (!headshot || bot->has_helmet));
    f32 effective_dmg = dmg;
    if (absorbed_by_armor) {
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
        // CS 1.6 horizontal bullet tagging slowdown (synced directly to embedded PlayerMove)
        if (!deathmatch_ffa_) {
            const f32 tag_scale = std::clamp(0.62f - effective_dmg * 0.006f, 0.38f, 0.62f);
            bot->vel_g.x *= tag_scale;
            bot->vel_g.y *= tag_scale;
            if (bot->player_move_synced) {
                const Vec3 pm_v = bot->player_move.velocity_goldsrc();
                bot->player_move.add_velocity_goldsrc({pm_v.x * (tag_scale - 1.0f), pm_v.y * (tag_scale - 1.0f), 0.0f});
            }
        }
        const char* hit_snd = "player/bhit_flesh-1.wav";
        if (deathmatch_ffa_) {
            hit_snd = "player/pl_pain2.wav";
        } else if (headshot) {
            static constexpr std::array<const char*, 3> kHeadshotSnds = {
                "player/headshot1.wav", "player/headshot2.wav", "player/headshot3.wav"
            };
            hit_snd = absorbed_by_armor ? "player/bhit_helmet-1.wav" : kHeadshotSnds[next_rand() % 3u];
        } else if (absorbed_by_armor) {
            hit_snd = "player/bhit_kevlar-1.wav";
        } else {
            static constexpr std::array<const char*, 3> kFleshSnds = {
                "player/bhit_flesh-1.wav", "player/bhit_flesh-2.wav", "player/bhit_flesh-3.wav"
            };
            hit_snd = kFleshSnds[next_rand() % 3u];
        }
        push_sound(out_events, hit_snd, bot->pos_g, headshot ? 0.96f : 0.86f, true);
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
    if (bomb_.active_defuser_bot_id == bot->id) {
        bomb_.active_defuser_bot_id = -1;
        if (!bomb_.defusing_by_player) {
            bomb_.defusing_active = false;
            bomb_.defuse_progress = 0.0f;
            bomb_.defusing_with_kit = false;
        }
    }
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
    bool friendly_fire,
    i32 ignore_bot_id
) const noexcept {
    CsRaycastHit best{};
    best.hit = false;
    best.fraction = 1.0f;

    const auto& ident_bones = identity_single_bone();
    const auto commit_hit = [&](const formats::MdlHitboxRayHit& hb_hit, i32 id, bool is_hostage, f32 yaw_rad) {
        if (hb_hit.hit && hb_hit.fraction < best.fraction) {
            best.hit = true;
            best.is_hostage = is_hostage;
            best.target_id = id;
            best.hitgroup = hb_hit.hitgroup;
            best.headshot = (hb_hit.hitgroup == formats::kHitGroupHead);
            best.damage_multiplier = formats::hitgroup_damage_multiplier_goldsrc(hb_hit.hitgroup);
            best.target_yaw_rad = yaw_rad;
            best.fraction = hb_hit.fraction;
            best.hit_pos_g = hb_hit.hit_point_goldsrc;
        }
    };

    for (const auto& bot : bots_) {
        if (!bot.alive || bot.id == ignore_bot_id) {
            continue;
        }
        if (!friendly_fire && !deathmatch_ffa_ && shooter_team != kCsTeamNone && bot.team == shooter_team) {
            continue;
        }
        if (bot.posed_mdl != nullptr && !bot.posed_mdl->hitboxes.empty() && !bot.posed_bones.empty()) {
            const Vec3 mdl_origin_g{
                bot.pos_g.x,
                bot.pos_g.y,
                (bot.pos_g.z - 36.0f) - bot.posed_rest_min_y
            };
            const bool shield_active = bot.has_shield && bot.shield_closed && bot.reload_timer <= 0.0f;
            const auto hb_hit = formats::raycast_mdl10_hitboxes_goldsrc(
                *bot.posed_mdl,
                bot.posed_bones,
                mdl_origin_g,
                bot.yaw_rad,
                start_g,
                end_g,
                0.0f,
                shield_active
            );
            commit_hit(hb_hit, bot.id, false, bot.yaw_rad);
        } else {
            const CsBotAnimState eff_anim =
                (bot.reload_timer > 0.0f) ? CsBotAnimState::Reload : bot.anim_state;
            const auto& rig = canonical_humanoid_hitbox_rig(bot.crouching, eff_anim);
            const auto hb_hit = formats::raycast_mdl10_hitboxes_goldsrc(
                rig,
                ident_bones,
                bot.pos_g,
                bot.yaw_rad,
                start_g,
                end_g
            );
            commit_hit(hb_hit, bot.id, false, bot.yaw_rad);
        }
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
                best.hitgroup = formats::kHitGroupGeneric;
                best.damage_multiplier = 1.0f;
                best.target_yaw_rad = h.yaw_rad;
                best.fraction = frac;
                best.hit_pos_g = vec_add(start_g, vec_scale(math::sub(end_g, start_g), frac));
            }
        } else {
            const auto& rig = canonical_humanoid_hitbox_rig(h.crouching || h.state == CsHostageState::Cowering, CsBotAnimState::Idle);
            const auto hb_hit = formats::raycast_mdl10_hitboxes_goldsrc(
                rig,
                ident_bones,
                h.origin_g,
                h.yaw_rad,
                start_g,
                end_g
            );
            commit_hit(hb_hit, static_cast<i32>(i), true, h.yaw_rad);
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
