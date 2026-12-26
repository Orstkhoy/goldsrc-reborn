#include "gsr/world/cs_match.hpp"

#include "cs_match_bot_step.hpp"
#include "cs_match_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace gsr::world {

using namespace cs_detail;

// Turns the bot towards its enemy like a person would, and shares the enemy with the squad.
void CsMatchSystem::aim_bot_at_enemy(CsBot& bot, const BotStepContext& ctx, BotTick& tick) {
    const i32 target_id = tick.enemy_is_player ? 0 : tick.enemy_bot_id;
    ai_squads_[tick.sq_slot].report_threat(bot.id, target_id, tick.enemy_pos, {}, ai_sim_time_s_, 0.25f);
    // enemy_pos is normalized to feet+36u: aim chest by default (-17.5u crouched = feet+18.5u, +12u standing = feet+48u)
    // and only aim head (-6u crouched = feet+30u, +25u standing = feet+61u) when personality head_aim_prob triggers!
    const f32 aim_z_off = tick.enemy_crouched
        ? (bot.aim_at_head_roll ? -6.0f : -17.5f)
        : (bot.aim_at_head_roll ? 25.0f : 12.0f);
    const Vec3 enemy_vel = tick.enemy_is_player
        ? player_vel_g_
        : ((tick.enemy_bot_id >= 0 && find_bot(tick.enemy_bot_id) != nullptr) ? find_bot(tick.enemy_bot_id)->vel_g : Vec3{});
    ai::LeadAimRequest lead_req{};
    lead_req.shooter_eye_g = tick.bot_eye;
    lead_req.target_pos_g = {tick.enemy_pos.x, tick.enemy_pos.y, tick.enemy_pos.z + aim_z_off};
    lead_req.target_vel_g = enemy_vel;
    if (bot.weapon_classname == "weapon_rpg") {
        lead_req.projectile_speed = 1200.0f;
        lead_req.blast_radius = 220.0f;
    } else if (bot.weapon_classname == "weapon_crossbow") {
        lead_req.projectile_speed = 2000.0f;
        lead_req.gravity = 120.0f;
    }
    const Vec3 lead_pt = ai::HumanMotor::compute_lead_aim(lead_req, &ctx.ai_world, bot.id).aim_point_g;
    bot.ai_agent.motor().push_target_sample(lead_pt, ai_sim_time_s_, target_id);
    const Vec3 lagged = bot.ai_agent.motor().sample_lagged_target(
        ai_sim_time_s_, bot.ai_agent.personality().tracking_lag_s, lead_pt
    );
    bot.ai_agent.motor().step_aim(
        bot.ai_agent.personality(), tick.bot_eye, lagged,
        -bot.recoil_pitch_deg, -bot.recoil_yaw_deg, ctx.safe_dt, bot.ai_agent.rng_state()
    );
    bot.yaw_rad = (bot.ai_agent.motor().yaw_deg() + bot.recoil_yaw_deg) * (math::kPi / 180.0f);
    bot.aim_pitch_rad = std::clamp(
        (-bot.ai_agent.motor().pitch_deg() + bot.recoil_pitch_deg) * (math::kPi / 180.0f),
        -0.7854f, 0.7854f
    );
    bot.reaction_timer += ctx.safe_dt;
    tick.to_enemy = math::sub(tick.enemy_pos, bot.pos_g);

    // Update SquadBlackboard Engage1 / Trade slot & shadow peek state
    const bool is_engage1 = ai_squads_[tick.sq_slot].reserve_slot(
        bot.id, target_id, ai::TacticalSlot::Engage1, ai_sim_time_s_, 3.5f
    );
    if (is_engage1) {
        const Vec3 fwd_xy{std::cos(bot.yaw_rad), std::sin(bot.yaw_rad), 0.0f};
        ai_squads_[tick.sq_slot].update_engage1_shadow(
            bot.id, target_id, bot.pos_g, fwd_xy, tick.enemy_pos, ai_sim_time_s_
        );
        bot.tactical_intent = BotTacticalIntent::Engaging;
    } else if (ai_squads_[tick.sq_slot].reserve_slot(
                   bot.id, target_id, ai::TacticalSlot::Trade, ai_sim_time_s_, 3.5f)) {
        bot.tactical_intent = BotTacticalIntent::Trading;
    }
}

// v0.10.2 CS 1.6 Utility Lineup Planner (Pop-flash punished/LKP corners, Smoke sniper lanes, HE-flush)
void CsMatchSystem::step_bot_grenade_throw(CsBot& bot, const BotStepContext& ctx, BotTick& tick) {
    const i32 target_id = tick.enemy_is_player ? 0 : tick.enemy_bot_id;
    if (bot.reaction_timer >= tick.reaction_base &&
        bot.reload_timer <= 0.0f &&
        bot.grenade_cooldown <= 0.0f &&
        (bot.has_he || bot.has_flash || bot.has_smoke)) {
        const f32 look_yaw_deg = bot.yaw_rad * (180.0f / math::kPi);
        const bool angle_punished = ai_squads_[tick.sq_slot].is_angle_recently_punished(
            bot.pos_g, look_yaw_deg, ai_sim_time_s_
        );
        f32 lane_exposure = 0.0f;
        if (!ai_nav_graph_.empty()) {
            const i32 e_node = ai_nav_graph_.nearest_node(tick.enemy_pos, nullptr, 256.0f);
            if (e_node >= 0) {
                lane_exposure = ai::compute_lane_exposure_score(ai_nav_graph_.node(e_node));
            }
        }
        const bool stationary_or_lkp = ai_squads_[tick.sq_slot].is_grenade_flush_ready(target_id, ai_sim_time_s_) ||
                                       (tick.best_enemy_dist >= 320.0f);
        const Vec3 rough_dir = math::normalize({tick.to_enemy.x, tick.to_enemy.y, tick.to_enemy.z + tick.best_enemy_dist * 0.16f});
        bool throw_clear = true;
        if (ctx.col.valid()) {
            const Vec3 probe_end = vec_add(tick.bot_eye, vec_scale(rough_dir, 150.0f));
            const physics::TraceResult gtr = ctx.col.trace_hull(tick.bot_eye, probe_end, 0u);
            throw_clear = (!gtr.all_solid && !gtr.start_solid && gtr.fraction >= 0.99f);
        }
        const ai::CsUtilityDecision udec = ai::plan_cs_utility_throw(
            tick.bot_eye,
            tick.enemy_pos,
            tick.best_enemy_dist,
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
            throw_grenade(kind, tick.bot_eye, udec.aim_dir_g, bot.team, bot.id, &ctx.col);
            bot.grenade_cooldown = 8.0f;
            bot.fire_cooldown = 0.65f;
            (void)ai_squads_[tick.sq_slot].request_bark(bark_evt, bot.id, target_id, ai_sim_time_s_);
            push_sound(ctx.out_events, "radio/ct_fireinhole.wav", bot.pos_g, 0.9f, true);
            const std::size_t r_idx = (bot.team < radio_cooldown_s_.size())
                                          ? static_cast<std::size_t>(bot.team)
                                          : 0u;
            radio_cooldown_s_[r_idx] = kRadioCooldownS;
        }
    }
}

void CsMatchSystem::step_bot_melee(CsBot& bot, const BotStepContext& ctx, BotTick& tick) {
    if (tick.best_enemy_dist <= tick.cur_wstats.max_range) {
        bot.fire_cooldown = tick.cur_wstats.fire_interval * ctx.rof_scale;
        tick.fired_this_tick = true;
        push_sound(ctx.out_events, resolve_bot_sound(tick.cur_wstats.fire_sound), bot.pos_g, 0.8f, true);
        if (tick.enemy_is_player) {
            ctx.out_events.player_damaged = true;
            ctx.out_events.player_damage += tick.cur_wstats.damage;
            ctx.out_events.player_armor_penetration = tick.cur_wstats.armor_pen;
            ctx.out_events.last_damage_source_g = bot.pos_g;
            ctx.out_events.player_attacker_bot_id = bot.id;
            ctx.out_events.player_attacker_team = bot.team;
            ctx.out_events.player_attacker_headshot = false;
            ctx.out_events.player_attacker_name = bot.name;
            ctx.out_events.player_attacker_weapon = tick.cur_wstats.display_name;
            ctx.out_events.player_attacker_weapon_classname = bot.weapon_classname;
        } else if (tick.enemy_bot_id >= 0) {
            if (damage_bot(tick.enemy_bot_id, tick.cur_wstats.damage, false, bot.name, tick.cur_wstats.display_name, ctx.out_events, tick.cur_wstats.armor_pen, bot.team, &ctx.col, bot.weapon_classname, bot.id, bot.pos_g)) {
                bot.kills += 1;
                bot.kill_streak += 1;
                ai::adjust_morale(bot.ai_agent.personality(), 1);
                bot.money = std::min(16000, bot.money + 300);
            }
        }
    }
}

// Reloads, or takes another weapon out when there is no ammunition left.
void CsMatchSystem::start_bot_reload_or_fallback(CsBot& bot, const BotStepContext& ctx, const BotTick& tick) {
    if (deathmatch_ffa_) {
        const std::size_t aidx = static_cast<std::size_t>(bot.active_dm_weapon);
        if (aidx < bot.dm_inventory.size()) {
            bot.dm_inventory[aidx].clip = std::max(0, bot.clip);
            if (bot.dm_inventory[aidx].reserve <= 0) {
                const WeaponId fallback_w = select_best_dm_weapon(bot, tick.best_enemy_dist);
                if (fallback_w != bot.active_dm_weapon) {
                    switch_bot_dm_weapon(bot, fallback_w);
                    return;
                }
                switch_bot_dm_weapon(bot, WeaponId::Crowbar);
                return;
            }
        }
    } else if (bot.reserve_ammo <= 0) {
        if (is_primary_classname(bot.weapon_classname) &&
            (bot.secondary_clip > 0 || bot.secondary_reserve > 0)) {
            const auto sst = weapon_stats_for(bot.secondary_classname);
            bot.weapon_classname = sst.classname;
            bot.weapon_name = sst.display_name;
            bot.weapon_worldmodel = sst.worldmodel;
            bot.max_clip = static_cast<i32>(sst.clip_size);
            bot.clip = bot.secondary_clip;
            bot.reserve_ammo = bot.secondary_reserve;
            return;
        }
        const auto kst = weapon_stats_for("weapon_knife");
        bot.weapon_classname = kst.classname;
        bot.weapon_name = kst.display_name;
        bot.weapon_worldmodel = kst.worldmodel;
        bot.clip = 0;
        bot.max_clip = 0;
        bot.reserve_ammo = 0;
        return;
    }
    bot.reload_timer = deathmatch_ffa_
        ? kBotReloadDurationS
        : cs_weapon_reload_duration(bot.weapon_classname);
    bot.upper_anim_time_s = 0.0f;
    bot.shoot_pose_hold_s = 0.0f;
    bot.anim_state = CsBotAnimState::Reload;
    push_sound(ctx.out_events, resolve_bot_sound("items/9mmclip1.wav"), bot.pos_g, 0.75f, true);
    emit_ai_sound(&ctx.col, ai::SoundEvent{bot.pos_g, bot.id, bot.team, ai::SoundKind::Reload, 620.0f, ai_sim_time_s_});
}

// v0.10.0.1 (#27): Tactical Bot ALT-Fire (Shotgun double-blast, MP5 M203 grenade, Gauss charged shot, Crossbow zoom, CS burst)
CsMatchSystem::BotAltFire CsMatchSystem::try_bot_alt_fire(CsBot& bot, const BotStepContext& ctx, BotTick& tick) {
    BotAltFire alt{};
    alt.sound = tick.cur_wstats.fire_sound;

    if (bot.alt_fire_cooldown <= 0.0f) {
        if (bot.weapon_classname == "weapon_9mmar" &&
            (!deathmatch_ffa_ || bot.mp5_grenades > 0) &&
            tick.best_enemy_dist >= 220.0f && tick.best_enemy_dist <= 820.0f) {
            const Vec3 throw_dir = math::normalize({
                tick.to_enemy.x, tick.to_enemy.y, tick.to_enemy.z + tick.best_enemy_dist * 0.14f
            });
            bool clear = true;
            if (ctx.col.valid()) {
                const auto gtr = ctx.col.trace_hull(tick.bot_eye, vec_add(tick.bot_eye, vec_scale(throw_dir, 72.0f)), 0u);
                clear = (!gtr.all_solid && !gtr.start_solid && gtr.fraction >= 0.98f);
            }
            if (clear) {
                if (deathmatch_ffa_) {
                    bot.mp5_grenades = std::max(0, bot.mp5_grenades - 1);
                }
                spawn_dm_projectile(DmProjectileKind::M203Grenade, tick.bot_eye, throw_dir, bot.id, bot.team, bot.name, &ctx.col);
                bot.alt_fire_cooldown = 6.5f;
                bot.fire_cooldown = 0.75f;
                tick.fired_this_tick = true;
                push_sound(ctx.out_events, resolve_bot_sound("weapons/glauncher.wav"), bot.pos_g, 0.92f, true);
                emit_ai_sound(&ctx.col, ai::SoundEvent{bot.pos_g, bot.id, bot.team, ai::SoundKind::GunshotRifle, 1300.0f, ai_sim_time_s_});
                alt.used = true;
            }
        } else if (bot.weapon_classname == "weapon_shotgun" &&
                   tick.best_enemy_dist <= 280.0f && bot.clip >= 2) {
            bot.clip -= 2;
            bot.fire_cooldown = 1.25f * ctx.rof_scale;
            bot.alt_fire_cooldown = 2.0f;
            alt.dmg_scale = 1.85f;
            alt.sound = "weapons/dbarrel1.wav";
            alt.used = true;
        } else if (bot.weapon_classname == "weapon_gauss" &&
                   tick.best_enemy_dist >= 260.0f && tick.best_enemy_dist <= 1300.0f && bot.clip >= 4) {
            bot.clip -= 4;
            bot.fire_cooldown = 0.95f * ctx.rof_scale;
            bot.alt_fire_cooldown = 3.5f;
            alt.dmg_scale = 2.25f;
            alt.acc_scale = 1.25f;
            alt.sound = "weapons/electro4.wav";
            alt.used = true;
        } else if (bot.weapon_classname == "weapon_crossbow" && tick.best_enemy_dist > 450.0f) {
            bot.clip -= 1;
            bot.fire_cooldown = tick.cur_wstats.fire_interval * ctx.rof_scale;
            bot.alt_fire_cooldown = 1.4f;
            alt.acc_scale = 1.35f;
            alt.used = true;
        } else if ((bot.weapon_classname == "weapon_glock18" || bot.weapon_classname == "weapon_famas") &&
                   tick.best_enemy_dist <= 520.0f && bot.clip >= 3) {
            bot.clip -= 3;
            bot.fire_cooldown = 0.55f * ctx.rof_scale;
            bot.alt_fire_cooldown = 1.6f;
            alt.dmg_scale = 1.85f;
            alt.used = true;
        }
    }
    return alt;
}

void CsMatchSystem::fire_bot_weapon(CsBot& bot, const BotStepContext& ctx, BotTick& tick, const ai::CsFireDecision& cs_fd) {
    const BotAltFire alt = try_bot_alt_fire(bot, ctx, tick);
    if (!alt.used) {
        bot.clip -= 1;
        bot.fire_cooldown = tick.cur_wstats.fire_interval * ctx.rof_scale;
    }
    if (deathmatch_ffa_) {
        const std::size_t aidx = static_cast<std::size_t>(bot.active_dm_weapon);
        if (aidx < bot.dm_inventory.size()) {
            bot.dm_inventory[aidx].clip = std::max(0, bot.clip);
        }
    }
    if (alt.used && bot.weapon_classname == "weapon_9mmar") {
        return; // The grenade launcher has already made its sound
    }
    tick.fired_this_tick = true;
    if (!deathmatch_ffa_) {
        const f32 rec_kick = tick.cur_wstats.is_primary ? 1.55f : 0.95f;
        bot.recoil_pitch_deg = std::min(8.5f, bot.recoil_pitch_deg + rec_kick);
        const f32 yaw_jolt = (static_cast<f32>(next_rand() % 200u) / 100.0f - 1.0f) * 0.55f;
        bot.recoil_yaw_deg = std::clamp(bot.recoil_yaw_deg + yaw_jolt, -4.0f, 4.0f);
    }
    push_sound(ctx.out_events, resolve_bot_sound(alt.sound), bot.pos_g, 0.88f, true);
    emit_ai_sound(&ctx.col, ai::SoundEvent{bot.pos_g, bot.id, bot.team, ai::SoundKind::GunshotRifle, 1150.0f, ai_sim_time_s_});

    if (!deathmatch_ffa_ && tick.cur_wstats.is_primary && bot.weapon_classname != "weapon_awp") {
        bot.burst_shots += 1;
        const int burst_limit = std::max(1, cs_fd.recommended_burst_rounds);
        if (bot.burst_shots >= burst_limit) {
            bot.burst_shots = 0;
            bot.burst_timer = (cs_fd.fire_mode == ai::CsFireMode::Tap) ? 0.34f : 0.24f;
        }
    }

    // HL1 DM physical projectiles: no frame-0 instant hitscan!
    const bool is_hl1_proj = deathmatch_ffa_ &&
        (bot.weapon_classname == "weapon_rpg" ||
         bot.weapon_classname == "weapon_crossbow" ||
         bot.weapon_classname == "weapon_handgrenade");
    if (is_hl1_proj) {
        const DmProjectileKind pk = (bot.weapon_classname == "weapon_rpg")
            ? DmProjectileKind::RpgRocket
            : ((bot.weapon_classname == "weapon_crossbow")
                   ? DmProjectileKind::CrossbowBolt
                   : DmProjectileKind::HandGrenade);
        const Vec3 fire_dir = math::normalize(tick.to_enemy);
        spawn_dm_projectile(pk, tick.bot_eye, fire_dir, bot.id, bot.team, bot.name, &ctx.col);
    } else {
        // HL1 DM visible Gauss/Egon energy beams
        const bool is_gauss = deathmatch_ffa_ && (bot.weapon_classname == "weapon_gauss");
        const bool is_egon = deathmatch_ffa_ && (bot.weapon_classname == "weapon_egon");
        if (is_gauss || is_egon) {
            emit_dm_beam(tick.bot_eye, tick.to_enemy, tick.cur_wstats.max_range, is_egon,
                         is_gauss && alt.used, bot.id, &ctx.col, ctx.out_events);
        }
        fire_bot_ballistic_shot(
            bot,
            tick.bot_eye,
            tick.cur_wstats,
            ctx.col,
            ctx.player_pos_g,
            ctx.player_team,
            ctx.player_alive,
            ctx.base_acc,
            alt.dmg_scale,
            alt.acc_scale,
            alt.used,
            ctx.out_events
        );
    }

    if (bot.clip <= 0) {
        start_bot_reload_or_fallback(bot, ctx, tick);
    }
}

// Attacks when the bot has reacted, is ready to fire and thinks that it will hit.
void CsMatchSystem::step_bot_attack(CsBot& bot, const BotStepContext& ctx, BotTick& tick) {
    if (bot.reaction_timer < tick.reaction_base ||
        bot.reload_timer > 0.0f ||
        bot.fire_cooldown > 0.0f ||
        bot.burst_timer > 0.0f) {
        return;
    }
    if (tick.cur_wstats.is_melee) {
        step_bot_melee(bot, ctx, tick);
        return;
    }
    if (bot.clip <= 0) {
        start_bot_reload_or_fallback(bot, ctx, tick);
        return;
    }

    // Split HL1 arena combat vs CS 1.6 fire discipline:
    // Half-Life 1 weapons have zero movement-inaccuracy penalty, so HL1 DM bots run/strafe & fire
    // continuously without CS counter-strafe stops or AK/M4 tap pauses!
    ai::CsFireDecision cs_fd{};
    if (deathmatch_ffa_) {
        const f32 max_hl_err = (tick.best_enemy_dist < 260.0f) ? 22.0f : (tick.best_enemy_dist < 750.0f ? 13.0f : 8.5f);
        cs_fd.should_fire = (bot.blind_timer <= 0.15f) &&
                            (bot.reaction_timer >= tick.reaction_base) &&
                            (bot.ai_agent.motor().aim_error_deg() <= max_hl_err);
        cs_fd.should_counter_strafe = false;
        cs_fd.burst_pause = false;
        cs_fd.recommended_burst_rounds = 999;
    } else {
        cs_fd = ai::evaluate_cs_fire_discipline(
            tick.best_enemy_dist,
            bot.ai_agent.motor().aim_error_deg(),
            bot.vel_g,
            weapon_class_for(bot.weapon_classname),
            bot.ai_agent.personality(),
            bot.reaction_timer >= tick.reaction_base,
            true,
            bot.blind_timer,
            bot.burst_shots
        );
    }
    tick.want_counter_strafe = !deathmatch_ffa_ && cs_fd.should_counter_strafe;
    if (!deathmatch_ffa_ && cs_fd.burst_pause) {
        bot.burst_shots = 0;
        bot.burst_timer = (cs_fd.fire_mode == ai::CsFireMode::Tap) ? 0.34f : 0.24f;
    }
    if (cs_fd.should_fire) {
        fire_bot_weapon(bot, ctx, tick, cs_fd);
    }
}

// Combat engagement (reaction delay, grenades, controlled bursts, reloads)
// 360-degree bounty omniscient override removed (#42) — coalition hunters use PerceptionSystem forward FOV + shared LKP + corner audio!
void CsMatchSystem::step_bot_combat(CsBot& bot, const BotStepContext& ctx, BotTick& tick) {
    if (tick.has_enemy) {
        aim_bot_at_enemy(bot, ctx, tick);
        step_bot_grenade_throw(bot, ctx, tick);
        step_bot_attack(bot, ctx, tick);
        return;
    }

    // Coalition cooperative search: report cleared sectors so teammates sweep other areas (#30)
    if (deathmatch_ffa_ && ctx.active_bounty_id >= 0 && bot.id != ctx.active_bounty_id &&
        bot.coalition_clear_timer <= 0.0f) {
        ai_squads_[0].report_cleared_sector(bot.id, bot.pos_g, ai_sim_time_s_);
        bot.coalition_clear_timer = 1.5f;
    }
    // Reset reaction timer when target is lost so bots never instant-snap on frame 0
    bot.reaction_timer = 0.0f;
    bot.burst_shots = 0;
    bot.burst_timer = 0.0f;
    bot.aim_pitch_rad *= std::max(0.0f, 1.0f - ctx.safe_dt * 6.0f);
    if (!tick.busy_with_objective) {
        bot.crouching = false;
    }
}

} // namespace gsr::world
