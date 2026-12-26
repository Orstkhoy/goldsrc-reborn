#include "gsr/world/cs_match.hpp"

#include "cs_match_bot_step.hpp"
#include "cs_match_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::world {

using namespace cs_detail;

// Objective interactions (Dropped C4 pickup / bomb plant / defuse / hostage escort)
void CsMatchSystem::step_bot_objectives(CsBot& bot, const BotStepContext& ctx, BotTick& tick) {
    // T bot picking up dropped C4
    if (bot.team == kCsTeamT && !bot.has_c4 && !bomb_.c4_planted && !bomb_.player_has_c4) {
        for (auto dw_it = dropped_weapons_.begin(); dw_it != dropped_weapons_.end(); ++dw_it) {
            if (dw_it->is_c4 && dw_it->pickup_cooldown_s <= 0.0f &&
                vec_dist(bot.pos_g, dw_it->pos_g) <= kPickupRadius) {
                bot.has_c4 = true;
                push_sound(ctx.out_events, "items/gunpickup2.wav", dw_it->pos_g, 0.85f, true);
                dropped_weapons_.erase(dw_it);
                if (!bomb_sites_.empty()) {
                    assign_bot_goal(bot, pick_bot_goal(bot));
                }
                break;
            }
        }
    }

    bot.shield_closed = bot.has_shield && (bot.reload_timer <= 0.0f) && (bot.fire_cooldown <= 0.0f);

    const bool nearby_threat = tick.has_enemy && (tick.best_enemy_dist < 420.0f);
    if (step_bot_plant(bot, ctx.col, nearby_threat, ctx.safe_dt, ctx.out_events)) {
        tick.busy_with_objective = true;
    }
    if (step_bot_defuse(bot, nearby_threat, ctx.safe_dt, ctx.out_events, &ctx.col)) {
        tick.busy_with_objective = true;
    }
    if (!tick.busy_with_objective && !deathmatch_ffa_) {
        Vec3 scavenge_goal{};
        if (try_bot_scavenge_dropped_rifle(bot, &ctx.col, ctx.out_events, scavenge_goal) &&
            vec_dist_xy(bot.goal_g, scavenge_goal) > 24.0f) {
            assign_bot_goal(bot, scavenge_goal);
        }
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
                push_sound(ctx.out_events, kHostageSounds[next_rand() % kHostageSounds.size()], h.origin_g, 0.85f, true);
                break;
            }
        }
    }
}

// Per-bot Utility AI evaluation (populates Confidence, Weapon Need, Pickup Utility & top-6 scores)
void CsMatchSystem::step_bot_utility(CsBot& bot, const BotStepContext& ctx, BotTick& tick) {
    ai::UtilityContext uctx{};
    uctx.now_s = ai_sim_time_s_;
    uctx.health_norm = std::clamp(bot.health / 100.0f, 0.0f, 1.0f);
    uctx.armor_norm = std::clamp(bot.armor / 100.0f, 0.0f, 1.0f);
    uctx.ammo_norm = (bot.max_clip > 0) ? std::clamp(static_cast<f32>(bot.clip) / static_cast<f32>(bot.max_clip), 0.0f, 1.0f) : 1.0f;
    uctx.threat_awareness = tick.has_enemy ? 1.0f : (bot.investigate_timer > 0.0f ? 0.45f : 0.0f);
    uctx.threat_proximity = tick.has_enemy ? std::clamp(1.0f - tick.best_enemy_dist / 1400.0f, 0.0f, 1.0f) : 0.0f;
    uctx.objective_urgency = bomb_.c4_planted ? std::clamp(1.0f - (bomb_.c4_timer_s / 45.0f), 0.35f, 1.0f) : (bot.has_c4 ? 0.85f : 0.40f);
    uctx.aggression = bot.ai_agent.personality().aggression;
    uctx.confidence = bot.confidence.total;
    if (deathmatch_ffa_) {
        const f32 best_tier = dm_weapon_tier_score(select_best_dm_weapon(bot, 450.0f));
        uctx.weapon_need = std::clamp(1.0f - best_tier, 0.0f, 1.0f);
        tick.best_scavenge_idx = select_best_dm_pickup_index(bot, 1100.0f, tick.best_scavenge_score);
        uctx.pickup_utility = std::clamp(tick.best_scavenge_score, 0.0f, 1.0f);
    }
    if (bot.blind_timer > 0.0f) uctx.interrupts |= ai::InterruptBits::kGrenadeIncoming;
    if (deathmatch_ffa_ && dm_hazard_monitor_.is_siren_active(dm_hazards_, ai_sim_time_s_)) {
        uctx.interrupts |= ai::InterruptBits::kHazardShelter;
    }
    if (deathmatch_ffa_ && ctx.active_bounty_id >= 0 && bot.id != ctx.active_bounty_id) {
        if (ctx.bounty_just_activated) {
            uctx.interrupts |= ai::InterruptBits::kBountyActivated;
        }
        uctx.bounty_urgency = 0.95f;
    }
    const auto actions = deathmatch_ffa_ ? ai::dm_arena_actions() : ai::cs_tactical_actions();
    tick.chosen_utility_action_id = bot.ai_agent.brain().evaluate(uctx, actions).action_id;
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

// Sync winning UtilityBrain action into live bot tactical_intent & steering
void CsMatchSystem::sync_bot_intent(CsBot& bot, const BotTick& tick) {
    if (!tick.busy_with_objective && bot.puppeteer_hold_timer <= 0.0f && !bot.saving_weapon) {
        if (!deathmatch_ffa_) {
            const auto cs_act = static_cast<ai::CsActionId>(tick.chosen_utility_action_id);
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
            const auto dm_act = static_cast<ai::DmActionId>(tick.chosen_utility_action_id);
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

// CS 1.6 Save-Weapon evaluation when retake is unwinnable
void CsMatchSystem::step_bot_save_weapon(CsBot& bot, const BotTick& tick) {
    if (!deathmatch_ffa_ && bot.team == kCsTeamCT && bomb_.c4_planted && !tick.busy_with_objective) {
        const f32 dist_to_c4 = vec_dist(bot.pos_g, bomb_.c4_pos_g);
        const i32 alive_t = alive_t_members();
        const i32 alive_ct = alive_ct_members();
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
}

// True Trade double-peek shadow coordination & Anti-Pattern Death Memory avoidance
void CsMatchSystem::step_bot_trade(CsBot& bot, const BotStepContext& ctx, const BotTick& tick) {
    if (!deathmatch_ffa_ && !tick.has_enemy && !bot.saving_weapon && !tick.busy_with_objective) {
        Vec3 shadow_goal{};
        bool swing_now = false;
        Vec3 swing_target{};
        if (ai_squads_[tick.sq_slot].compute_trade_shadow_goal(
                bot.id, bot.pos_g, ai_sim_time_s_, shadow_goal, swing_now, swing_target)) {
            bot.tactical_intent = BotTacticalIntent::Trading;
            if (vec_dist_xy(bot.goal_g, shadow_goal) > 48.0f) {
                assign_bot_goal(bot, shadow_goal, swing_now);
            }
            if (swing_now) {
                (void)ai_squads_[tick.sq_slot].request_bark(ai::BarkEvent::TradeSwing, bot.id, -1, ai_sim_time_s_);
                bot.investigate_pos_g = swing_target;
                bot.investigate_timer = 1.5f;
            }
        } else {
            const f32 look_yaw_deg = bot.yaw_rad * (180.0f / math::kPi);
            if (ai_squads_[tick.sq_slot].is_angle_recently_punished(bot.pos_g, look_yaw_deg, ai_sim_time_s_)) {
                if (bot.has_flash && bot.grenade_cooldown <= 0.0f) {
                    const Vec3 flash_dir = math::normalize({std::cos(bot.yaw_rad), std::sin(bot.yaw_rad), 0.22f});
                    throw_grenade(CsGrenade::Kind::Flashbang, tick.bot_eye, flash_dir, bot.team, bot.id, &ctx.col);
                    bot.has_flash = false;
                    bot.grenade_cooldown = 8.0f;
                    bot.tactical_intent = BotTacticalIntent::Flashing;
                    (void)ai_squads_[tick.sq_slot].request_bark(ai::BarkEvent::Flashing, bot.id, -1, ai_sim_time_s_);
                } else if (bot.detour_timer <= 0.0f) {
                    bot.detour_timer = 2.5f;
                    bot.tactical_intent = BotTacticalIntent::Rotating;
                    (void)ai_squads_[tick.sq_slot].request_bark(ai::BarkEvent::Rotating, bot.id, -1, ai_sim_time_s_);
                    assign_bot_goal(bot, pick_bot_goal(bot), true);
                }
            }
        }
    }
}

} // namespace gsr::world
