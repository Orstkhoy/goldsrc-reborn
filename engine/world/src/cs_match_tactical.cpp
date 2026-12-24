#include "gsr/world/cs_match.hpp"

#include "cs_match_internal.hpp"
#include "gsr/core/math.hpp"
#include "gsr/formats/mdl10.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::world {

using namespace cs_detail;

namespace {

constexpr f32 kDroppedRifleScavengeRange = 420.0f;
constexpr f32 kShieldFrontArcCos = 0.5f; // ~120 deg cone in front of CT shield
constexpr f32 kBackstabRearDot = 0.35f;  // Attacker positioned behind victim's facing vector

bool is_explosive_or_non_bullet_weapon(std::string_view cls) noexcept {
    return cls == "weapon_hegrenade" ||
           cls == "weapon_handgrenade" ||
           cls == "weapon_c4" ||
           cls == "HE Grenade" ||
           cls == "weapon_flashbang" ||
           cls == "weapon_smokegrenade";
}

} // namespace

// ============================================================================
// 1. Alive Team Member Counts (Bots + Live Human Player)
// ============================================================================

int CsMatchSystem::alive_ct_members() const noexcept {
    int count = alive_ct_bots();
    if (player_alive_ && player_team_ == kCsTeamCT) {
        ++count;
    }
    return count;
}

int CsMatchSystem::alive_t_members() const noexcept {
    int count = alive_t_bots();
    if (player_alive_ && player_team_ == kCsTeamT) {
        ++count;
    }
    return count;
}

// ============================================================================
// 2. Authentic C4 Defusal Validation & Single-Defuser Lock
// ============================================================================

bool CsMatchSystem::can_defuse_c4(
    Vec3 pos_g,
    bool on_ground,
    const physics::BspCollisionWorld* col
) const noexcept {
    if (!bomb_.c4_planted || !on_ground) {
        return false;
    }
    if (vec_dist(pos_g, bomb_.c4_pos_g) > kC4DefuseRange) {
        return false;
    }
    if (col != nullptr && col->valid()) {
        const Vec3 defuser_eye{pos_g.x, pos_g.y, pos_g.z + 16.0f};
        const Vec3 c4_target{bomb_.c4_pos_g.x, bomb_.c4_pos_g.y, bomb_.c4_pos_g.z + 6.0f};
        const physics::TraceResult los_tr = col->trace_hull(defuser_eye, c4_target, 0u);
        if (los_tr.all_solid || los_tr.fraction < 0.97f) {
            return false;
        }
    }
    return true;
}

bool CsMatchSystem::is_another_defuser_active(i32 candidate_bot_id) const noexcept {
    if (!bomb_.defusing_active) {
        return false;
    }
    if (candidate_bot_id < 0) {
        // Human player asking: blocked if a CT bot already holds the lock.
        return bomb_.active_defuser_bot_id >= 0;
    }
    // CT bot asking: blocked if human player is defusing or another CT bot holds the lock.
    if (bomb_.defusing_by_player) {
        return true;
    }
    return (bomb_.active_defuser_bot_id >= 0 && bomb_.active_defuser_bot_id != candidate_bot_id);
}

// ============================================================================
// 3. Hostage A* Pathfinding & kNoHostage Ladder/Vent Avoidance
// ============================================================================

bool CsMatchSystem::is_bot_escorting_hostage(i32 bot_id) const noexcept {
    if (bot_id < 0) {
        return false;
    }
    for (const auto& h : hostages_) {
        if (h.alive && !h.rescued && !h.is_chicken && h.following_bot_id == bot_id) {
            return true;
        }
    }
    return false;
}

bool CsMatchSystem::find_hostage_nav_path(Vec3 from_g, Vec3 to_g, std::vector<Vec3>& out_path) const {
    out_path.clear();
    std::vector<CsNavWaypoint> wps;
    if (!ai_nav_graph_.empty()) {
        if (find_nav_path_waypoints(from_g, to_g, 1u, 0.2f, wps, /*avoid_no_hostage=*/true)) {
            out_path.reserve(wps.size());
            for (const auto& wp : wps) {
                out_path.push_back(wp.pos_g);
            }
            return !out_path.empty();
        }
    }
    return find_nav_path(from_g, to_g, out_path);
}

void CsMatchSystem::notify_hostages_threat(
    Vec3 threat_pos_g,
    f32 radius_g,
    f32 fear_delta,
    const physics::BspCollisionWorld* col
) noexcept {
    if (radius_g <= 0.0f || fear_delta <= 0.0f || hostages_.empty()) {
        return;
    }
    for (auto& h : hostages_) {
        if (!h.alive || h.rescued || h.is_chicken) continue;
        const f32 d = vec_dist(h.origin_g, threat_pos_g);
        if (d > radius_g) continue;
        f32 atten = 1.0f - (d / radius_g) * 0.65f;
        if (col != nullptr && col->valid() && d > 140.0f) {
            const auto tr = col->trace_hull(h.origin_g, threat_pos_g, 0u);
            if (tr.fraction < 0.92f) {
                atten *= 0.45f;
            }
        }
        const f32 gain = fear_delta * std::clamp(atten, 0.15f, 1.0f);
        if (gain > 0.03f) {
            h.fear = std::clamp(h.fear + gain, 0.0f, 1.0f);
            h.fear_quiet_timer = 0.0f;
            h.threat_pos_g = threat_pos_g;
        }
    }
}

void CsMatchSystem::step_hostage_navigation(
    CsHostage& h,
    Vec3 target_g,
    const physics::BspCollisionWorld& col,
    f32 dt,
    CsMatchEvents& out_events
) {
    if (h.path_recalc_timer > 0.0f) {
        h.path_recalc_timer = std::max(0.0f, h.path_recalc_timer - dt);
    }

    auto sync_to_pm = [&]() {
        const Vec3 pm_org{h.origin_g.x, h.origin_g.y, h.origin_g.z - (h.crouching ? 18.0f : 0.0f)};
        h.player_move.restore_state_goldsrc(pm_org, h.vel_g, false, h.crouching);
        h.player_move_synced = true;
    };
    auto sync_from_pm = [&]() {
        const Vec3 org = h.player_move.origin_goldsrc();
        const bool pm_crouched = h.player_move.is_crouching();
        h.crouching = pm_crouched || (h.state == CsHostageState::Cowering);
        h.origin_g = {org.x, org.y, org.z + (pm_crouched ? 18.0f : 0.0f)};
        h.vel_g = h.player_move.velocity_goldsrc();
        h.vel_z = h.vel_g.z;
        h.player_move_synced = true;
    };

    const Vec3 diff = math::sub(target_g, h.origin_g);
    const f32 dist_xy = std::sqrt(diff.x * diff.x + diff.y * diff.y);
    const bool leader_at_rescue = is_in_rescue_zone(target_g);
    const f32 hold_dist = leader_at_rescue ? 18.0f : kHostageFollowDist;
    const bool want_hold = (h.state == CsHostageState::Cowering || h.state == CsHostageState::Idle || dist_xy <= hold_dist);

    Vec3 wish_xy{0.0f, 0.0f, 0.0f};
    bool want_crouch = (h.state == CsHostageState::Cowering);
    f32 target_spd = 0.0f;

    if (!want_hold) {
        bool direct_clear = true;
        if (col.valid()) {
            const physics::TraceResult direct_tr = col.trace_hull(h.origin_g, target_g, 1u);
            direct_clear = (!direct_tr.all_solid && !direct_tr.start_solid && direct_tr.fraction >= 0.92f && std::abs(diff.z) <= 52.0f);
        }

        Vec3 steer_target = target_g;
        if (direct_clear) {
            h.nav_path.clear();
            h.nav_path_idx = 0u;
        } else {
            if (h.nav_path.empty() || h.nav_path_idx >= h.nav_path.size() || h.path_recalc_timer <= 0.0f) {
                std::vector<Vec3> new_path;
                bool ok = find_hostage_nav_path(h.origin_g, target_g, new_path) && !new_path.empty();
                if (!ok && !ai_nav_graph_.empty()) {
                    std::vector<CsNavWaypoint> wps;
                    if (find_nav_path_waypoints(h.origin_g, target_g, 1u, 0.2f, wps, false)) {
                        for (const auto& wp : wps) new_path.push_back(wp.pos_g);
                        ok = !new_path.empty();
                    }
                }
                if (ok) {
                    h.nav_path = std::move(new_path);
                    h.nav_path_idx = 0u;
                }
                h.path_recalc_timer = 0.45f;
            }
            while (h.nav_path_idx < h.nav_path.size() &&
                   vec_dist_xy(h.origin_g, h.nav_path[h.nav_path_idx]) <= kNavWaypointReach) {
                ++h.nav_path_idx;
            }
            if (h.nav_path_idx < h.nav_path.size()) {
                steer_target = h.nav_path[h.nav_path_idx];
            }
        }

        const Vec3 step_diff = math::sub(steer_target, h.origin_g);
        const f32 step_xy = std::sqrt(step_diff.x * step_diff.x + step_diff.y * step_diff.y);
        if (step_xy > 1e-3f) {
            wish_xy = {step_diff.x / step_xy, step_diff.y / step_xy, 0.0f};
            target_spd = (dist_xy > 280.0f) ? 235.0f : kHostageMoveSpeed;
            if (h.state == CsHostageState::Hesitant) {
                target_spd *= 0.65f;
                want_crouch = (h.fear >= 0.55f);
            }

            if (col.valid()) {
                const Vec3 ahead_g{h.origin_g.x + wish_xy.x * 34.0f, h.origin_g.y + wish_xy.y * 34.0f, h.origin_g.z};
                const auto stand_tr = col.trace_hull(h.origin_g, ahead_g, 1u);
                if (stand_tr.fraction < 0.85f) {
                    const Vec3 cr_start{h.origin_g.x, h.origin_g.y, h.origin_g.z - 18.0f};
                    const Vec3 cr_ahead{ahead_g.x, ahead_g.y, ahead_g.z - 18.0f};
                    const auto crouch_tr = col.trace_hull(cr_start, cr_ahead, 3u);
                    if (!crouch_tr.start_solid && crouch_tr.fraction > stand_tr.fraction + 0.15f) {
                        want_crouch = true;
                    } else if (stand_tr.hit_entity_id > 0 && h.door_use_cooldown <= 0.0f) {
                        out_events.bot_use_positions_g.push_back(h.origin_g);
                        h.door_use_cooldown = 0.75f;
                    }
                }
            }

            if (vec_dist_xy(h.origin_g, h.last_progress_pos_g) < 6.0f) {
                h.stuck_timer += dt;
                if (h.stuck_timer >= 0.45f) {
                    const f32 side_sign = ((h.id & 1) == 0) ? 1.0f : -1.0f;
                    const Vec3 perp{-wish_xy.y * side_sign, wish_xy.x * side_sign, 0.0f};
                    wish_xy = math::normalize({wish_xy.x * 0.55f + perp.x * 0.85f, wish_xy.y * 0.55f + perp.y * 0.85f, 0.0f});
                    if (h.stuck_timer >= 0.90f) {
                        h.path_recalc_timer = 0.0f;
                        h.stuck_timer = 0.0f;
                    }
                }
            } else {
                h.last_progress_pos_g = h.origin_g;
                h.stuck_timer = 0.0f;
            }
            h.yaw_rad = std::atan2(wish_xy.y, wish_xy.x);
        }
    } else {
        h.stuck_timer = 0.0f;
        h.last_progress_pos_g = h.origin_g;
    }

    if (col.valid()) {
        if (!h.player_move_synced) {
            sync_to_pm();
        }
        physics::MoveParams p{};
        p.gravity = kGravityGoldSrc;
        p.sv_gravity = kGravityGoldSrc;
        p.sv_stepsize = kStepHeight;
        p.friction = 4.5f;
        p.sv_friction = 4.5f;
        p.accelerate = 10.0f;
        p.sv_accelerate = 10.0f;
        p.air_accelerate = 10.0f;
        p.sv_airaccelerate = 10.0f;
        p.sv_stopspeed = 100.0f;
        p.cs_movement = true;
        p.max_speed = (target_spd > 0.0f) ? target_spd : kHostageMoveSpeed;
        p.weapon_max_speed = p.max_speed;
        h.player_move.set_params(p);

        physics::MoveCommand cmd{};
        cmd.yaw = (math::kPi * 0.5f) - h.yaw_rad;
        cmd.pitch = 0.0f;
        cmd.crouch = want_crouch;
        if (target_spd > 1.0f) {
            const f32 fwd_x = std::cos(h.yaw_rad);
            const f32 fwd_y = std::sin(h.yaw_rad);
            const f32 right_x = std::sin(h.yaw_rad);
            const f32 right_y = -std::cos(h.yaw_rad);
            cmd.forward = wish_xy.x * fwd_x + wish_xy.y * fwd_y;
            cmd.right = wish_xy.x * right_x + wish_xy.y * right_y;
        }
        h.player_move.step(col, cmd, dt);
        sync_from_pm();
    } else if (target_spd > 1.0f) {
        h.origin_g.x += wish_xy.x * target_spd * dt;
        h.origin_g.y += wish_xy.y * target_spd * dt;
        h.vel_g = {wish_xy.x * target_spd, wish_xy.y * target_spd, 0.0f};
        h.crouching = want_crouch;
    } else {
        h.vel_g = {};
        h.crouching = want_crouch;
    }

    const f32 hspd = std::hypot(h.vel_g.x, h.vel_g.y);
    h.moving = (hspd > 14.0f);
    const f32 anim_rate = h.moving ? std::clamp(hspd / 175.0f, 0.60f, 1.35f) : 1.0f;
    h.anim_phase = std::fmod(h.anim_phase + dt * anim_rate, 1000.0f);
}

// ============================================================================
// 4. Per-Weapon CS 1.6 Reload Durations, Weapon Tiers & Eco Rifle Scavenging
// ============================================================================

bool CsMatchSystem::is_cs_shotgun_classname(std::string_view classname) noexcept {
    return classname == "weapon_m3" || classname == "weapon_xm1014";
}

f32 CsMatchSystem::cs_weapon_reload_duration(std::string_view classname) noexcept {
    // Authentic CS 1.6 per-weapon reload durations (seconds)
    if (classname == "weapon_awp")       return 3.60f;
    if (classname == "weapon_scout")     return 2.00f;
    if (classname == "weapon_ak47")      return 2.45f;
    if (classname == "weapon_m4a1")      return 3.05f;
    if (classname == "weapon_famas")     return 3.30f;
    if (classname == "weapon_galil")     return 2.45f;
    if (classname == "weapon_aug")       return 3.30f;
    if (classname == "weapon_sg552")     return 3.00f;
    if (classname == "weapon_mp5navy")   return 2.63f;
    if (classname == "weapon_p90")       return 3.40f;
    if (classname == "weapon_ump45")     return 3.50f;
    if (classname == "weapon_mac10")     return 3.15f;
    if (classname == "weapon_tmp")       return 2.12f;
    if (classname == "weapon_glock18")   return 2.20f;
    if (classname == "weapon_usp")       return 2.70f;
    if (classname == "weapon_p228")      return 2.70f;
    if (classname == "weapon_deagle")    return 2.20f;
    if (classname == "weapon_elite")     return 4.50f;
    if (classname == "weapon_fiveseven") return 3.20f;
    if (classname == "weapon_m249")      return 4.70f;
    if (classname == "weapon_m3")        return 0.50f; // Per-shell reload
    if (classname == "weapon_xm1014")    return 0.45f; // Per-shell reload
    return weapon_stats_for(classname).reload_time;
}

int CsMatchSystem::cs_weapon_tier(std::string_view classname) noexcept {
    if (classname == "weapon_knife" || classname == "weapon_crowbar") return 0;
    if (classname == "weapon_glock18" || classname == "weapon_usp" ||
        classname == "weapon_p228" || classname == "weapon_fiveseven" ||
        classname == "weapon_elite") {
        return 1;
    }
    if (classname == "weapon_deagle") return 2;
    if (classname == "weapon_tmp" || classname == "weapon_mac10" ||
        classname == "weapon_ump45" || classname == "weapon_mp5navy" ||
        classname == "weapon_p90" || classname == "weapon_m3" ||
        classname == "weapon_xm1014" || classname == "weapon_scout") {
        return 3;
    }
    if (classname == "weapon_famas" || classname == "weapon_galil") return 4;
    if (classname == "weapon_ak47" || classname == "weapon_m4a1" ||
        classname == "weapon_aug" || classname == "weapon_sg552" ||
        classname == "weapon_m249") {
        return 5;
    }
    if (classname == "weapon_awp") return 6;
    return 0;
}

bool CsMatchSystem::try_bot_scavenge_dropped_rifle(
    CsBot& bot,
    const physics::BspCollisionWorld* col,
    CsMatchEvents& out_events,
    Vec3& out_steer_goal
) {
    if (deathmatch_ffa_ || !bot.alive || dropped_weapons_.empty() ||
        settings_.bot_knives_only || settings_.bot_pistols_only) {
        return false;
    }

    const int cur_tier = cs_weapon_tier(bot.weapon_classname);
    const bool primary_empty = is_primary_classname(bot.weapon_classname) &&
                               bot.clip <= 0 && bot.reserve_ammo <= 0;
    // Eligible when holding pistol/SMG/knife (tier <= 3) or an empty primary.
    if (cur_tier >= 4 && !primary_empty) {
        return false;
    }

    const Vec3 bot_eye{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + (bot.crouching ? 12.0f : kEyeHeightOffset)};
    i32 best_idx = -1;
    f32 best_score = 0.0f;
    for (std::size_t i = 0; i < dropped_weapons_.size(); ++i) {
        const auto& dw = dropped_weapons_[i];
        if (dw.is_c4 || dw.pickup_cooldown_s > 0.0f) {
            continue;
        }
        const int dw_tier = cs_weapon_tier(dw.classname);
        if (dw_tier < 4) {
            continue; // Only scavenge primary rifles (FAMAS/Galil/AK-47/M4A1/AUG/SG552/AWP)
        }
        if (dw_tier <= cur_tier && !primary_empty) {
            continue;
        }
        if (dw.clip <= 0 && dw.reserve <= 0) {
            continue;
        }
        const f32 dist = vec_dist(bot.pos_g, dw.pos_g);
        if (dist > kDroppedRifleScavengeRange) {
            continue;
        }
        if (col != nullptr && col->valid() && !has_line_of_sight(*col, bot_eye, {dw.pos_g.x, dw.pos_g.y, dw.pos_g.z + 8.0f})) {
            continue;
        }
        const f32 score = static_cast<f32>(dw_tier) * 100.0f - dist * 0.25f;
        if (score > best_score) {
            best_score = score;
            best_idx = static_cast<i32>(i);
        }
    }

    if (best_idx < 0) {
        return false;
    }

    // Copy: dropping the replaced gun below may reallocate `dropped_weapons_`
    const DroppedWeapon target = dropped_weapons_[static_cast<std::size_t>(best_idx)];
    const f32 dist = vec_dist(bot.pos_g, target.pos_g);
    if (dist <= kPickupRadius) {
        dropped_weapons_.erase(dropped_weapons_.begin() + best_idx);
        // Swap instead of deleting the primary being replaced (#111)
        if (const auto old_st = weapon_stats_for(bot.weapon_classname); old_st.is_primary) {
            (void)drop_weapon(
                old_st.classname,
                old_st.display_name,
                old_st.worldmodel,
                {bot.pos_g.x, bot.pos_g.y, bot.pos_g.z - 24.0f},
                static_cast<int>(bot.clip),
                static_cast<int>(bot.reserve_ammo),
                false,
                0.75f,
                col
            );
        }
        const auto st = weapon_stats_for(target.classname);
        bot.weapon_classname = st.classname;
        bot.weapon_name = st.display_name;
        bot.weapon_worldmodel = st.worldmodel;
        bot.max_clip = static_cast<i32>(st.clip_size);
        bot.clip = std::clamp<i32>(target.clip, 0, bot.max_clip);
        bot.reserve_ammo = std::clamp<i32>(target.reserve, 0, static_cast<i32>(st.reserve_size));
        bot.reload_timer = 0.0f;
        push_sound(out_events, "items/gunpickup2.wav", target.pos_g, 0.85f, true);
        out_steer_goal = bot.pos_g;
        return true;
    }

    out_steer_goal = target.pos_g;
    return true;
}

// ============================================================================
// 5. CT Tactical Shield Deflection & 7-Hitgroup / Knife Backstab Multipliers
// ============================================================================

bool CsMatchSystem::is_shield_deflecting(
    const CsBot& bot,
    Vec3 attacker_pos_g,
    std::string_view weapon_classname
) noexcept {
    if (!bot.has_shield || !bot.shield_closed || bot.reload_timer > 0.0f) {
        return false;
    }
    if (is_explosive_or_non_bullet_weapon(weapon_classname)) {
        return false;
    }
    const f32 dx = attacker_pos_g.x - bot.pos_g.x;
    const f32 dy = attacker_pos_g.y - bot.pos_g.y;
    const f32 len_sq = dx * dx + dy * dy;
    if (len_sq < 1e-4f) {
        return false;
    }
    const f32 inv_len = 1.0f / std::sqrt(len_sq);
    const f32 fwd_x = std::cos(bot.yaw_rad);
    const f32 fwd_y = std::sin(bot.yaw_rad);
    const f32 dot_xy = (dx * inv_len) * fwd_x + (dy * inv_len) * fwd_y;
    return dot_xy > kShieldFrontArcCos;
}

f32 CsMatchSystem::apply_cs_hitgroup_and_backstab(
    f32 base_dmg,
    i32 hitgroup,
    bool is_knife,
    f32 target_yaw_rad,
    Vec3 attacker_pos_g,
    Vec3 target_pos_g
) noexcept {
    if (base_dmg <= 0.0f) {
        return 0.0f;
    }
    if (is_knife) {
        const f32 to_tgt_x = target_pos_g.x - attacker_pos_g.x;
        const f32 to_tgt_y = target_pos_g.y - attacker_pos_g.y;
        const f32 len_sq = to_tgt_x * to_tgt_x + to_tgt_y * to_tgt_y;
        if (len_sq > 1e-4f) {
            const f32 inv_len = 1.0f / std::sqrt(len_sq);
            const f32 fwd_x = std::cos(target_yaw_rad);
            const f32 fwd_y = std::sin(target_yaw_rad);
            // If attack direction aligns with victim's facing direction, attacker struck from behind.
            const f32 dot_xy = (to_tgt_x * inv_len) * fwd_x + (to_tgt_y * inv_len) * fwd_y;
            if (dot_xy > kBackstabRearDot) {
                return base_dmg * 3.0f;
            }
        }
        return base_dmg;
    }

    switch (hitgroup) {
        case formats::kHitGroupHead:     return base_dmg * 4.0f;
        case formats::kHitGroupStomach:  return base_dmg * 1.25f;
        case formats::kHitGroupLeftLeg:
        case formats::kHitGroupRightLeg: return base_dmg * 0.75f;
        case formats::kHitGroupChest:
        case formats::kHitGroupLeftArm:
        case formats::kHitGroupRightArm:
        default:                         return base_dmg * 1.0f;
    }
}

} // namespace gsr::world
