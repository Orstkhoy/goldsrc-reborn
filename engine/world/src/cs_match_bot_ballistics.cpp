#include "gsr/world/cs_match.hpp"

#include "cs_match_internal.hpp"
#include "gsr/core/math.hpp"
#include "gsr/formats/mdl10.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace gsr::world {

using namespace cs_detail;

namespace {

[[nodiscard]] f32 wallbang_penetration_depth_for(std::string_view cls) noexcept {
    if (cls == "weapon_awp") return 48.0f;
    if (cls == "weapon_scout" || cls == "weapon_g3sg1" || cls == "weapon_sg550" || cls == "weapon_m249") {
        return 36.0f;
    }
    if (cls == "weapon_ak47" || cls == "weapon_m4a1" || cls == "weapon_aug" ||
        cls == "weapon_sg552" || cls == "weapon_famas" || cls == "weapon_galil" ||
        cls == "weapon_deagle") {
        return 28.0f;
    }
    if (cls == "weapon_357" || cls == "weapon_9mmar") {
        return 24.0f;
    }
    return 0.0f;
}

[[nodiscard]] f32 wallbang_damage_scale_for(std::string_view cls) noexcept {
    if (cls == "weapon_awp") return 0.60f;
    if (cls == "weapon_scout" || cls == "weapon_g3sg1" || cls == "weapon_sg550" || cls == "weapon_m249") {
        return 0.55f;
    }
    return 0.50f;
}

[[nodiscard]] int pellet_count_for(std::string_view cls, bool used_alt_fire) noexcept {
    if (cls == "weapon_m3") return 8;
    if (cls == "weapon_xm1014") return 6;
    if (cls == "weapon_shotgun") return used_alt_fire ? 12 : 6;
    return 1;
}

[[nodiscard]] f32 spread_cone_deg_for(
    std::string_view cls,
    bool crouching,
    f32 horiz_speed,
    f32 base_acc,
    f32 alt_acc_scale,
    bool is_dm
) noexcept {
    f32 cone = 1.6f;
    if (cls == "weapon_m3") cone = 5.5f;
    else if (cls == "weapon_xm1014") cone = 6.2f;
    else if (cls == "weapon_shotgun") cone = 5.8f;
    else if (cls == "weapon_awp" || cls == "weapon_scout" || cls == "weapon_crossbow") cone = 0.35f;
    else if (cls == "weapon_ak47" || cls == "weapon_m4a1" || cls == "weapon_aug" ||
             cls == "weapon_sg552" || cls == "weapon_famas" || cls == "weapon_galil") cone = 1.25f;
    else if (cls == "weapon_deagle") cone = 1.4f;
    else if (cls == "weapon_mp5navy" || cls == "weapon_p90" || cls == "weapon_ump45" ||
             cls == "weapon_mac10" || cls == "weapon_tmp") cone = 2.4f;
    else cone = 2.0f;

    // Lower-skill bots have slightly wider dispersion; crouch tightens cone.
    const f32 skill_scale = std::clamp(2.95f - base_acc * 2.85f, 0.65f, 2.75f);
    cone *= skill_scale;
    if (crouching) cone *= 0.78f;
    if (!is_dm && horiz_speed > 95.0f) {
        cone += std::clamp((horiz_speed - 95.0f) / 140.0f, 0.0f, 2.2f);
    }
    if (alt_acc_scale > 0.1f) {
        cone /= alt_acc_scale;
    }
    return std::clamp(cone, 0.10f, 12.0f);
}

// Classifies hitgroup on the live human player's 32x32x72 (standing) or 32x32x36 (crouched) world OBB.
// `player_pos_g` is PlayerMove::origin_goldsrc() (Hull-1 center = feet+36u standing; Hull-3 center = feet+18u crouched).
[[nodiscard]] bool raycast_player_obb(
    Vec3 start_g,
    Vec3 end_g,
    Vec3 player_pos_g,
    bool crouched,
    f32& out_fraction,
    Vec3& out_hit_pos_g,
    i32& out_hitgroup,
    f32& out_dmg_mult
) noexcept {
    const f32 half_h = crouched ? 18.0f : 36.0f;
    const f32 height = half_h * 2.0f;
    const f32 feet_z = player_pos_g.z - half_h;
    const Vec3 mn{player_pos_g.x - kPlayerRadius, player_pos_g.y - kPlayerRadius, feet_z};
    const Vec3 mx{player_pos_g.x + kPlayerRadius, player_pos_g.y + kPlayerRadius, feet_z + height};

    f32 frac = 1.0f;
    if (!ray_intersects_aabb(start_g, end_g, mn, mx, frac)) {
        return false;
    }

    const Vec3 hit_pos = vec_add(start_g, vec_scale(math::sub(end_g, start_g), frac));
    const f32 rel_z = hit_pos.z - feet_z;
    const f32 lateral = std::hypot(hit_pos.x - player_pos_g.x, hit_pos.y - player_pos_g.y);

    i32 hg = formats::kHitGroupChest;
    if (crouched) {
        if (rel_z >= 25.0f) {
            hg = formats::kHitGroupHead;
        } else if (rel_z >= 15.0f) {
            hg = (lateral > 10.5f) ? formats::kHitGroupRightArm : formats::kHitGroupChest;
        } else if (rel_z >= 8.5f) {
            hg = formats::kHitGroupStomach;
        } else {
            hg = formats::kHitGroupRightLeg;
        }
    } else {
        if (rel_z >= 56.5f) {
            hg = formats::kHitGroupHead;
        } else if (rel_z >= 40.0f) {
            hg = (lateral > 10.5f) ? formats::kHitGroupRightArm : formats::kHitGroupChest;
        } else if (rel_z >= 26.0f) {
            hg = formats::kHitGroupStomach;
        } else {
            hg = formats::kHitGroupRightLeg;
        }
    }

    out_fraction = frac;
    out_hit_pos_g = hit_pos;
    out_hitgroup = hg;
    out_dmg_mult = formats::hitgroup_damage_multiplier_goldsrc(hg);
    return true;
}

} // namespace

void CsMatchSystem::fire_bot_ballistic_shot(
    CsBot& bot,
    Vec3 bot_eye_g,
    const BotWeaponStats& wstats,
    const physics::BspCollisionWorld& col,
    Vec3 player_pos_g,
    u8 player_team,
    bool player_alive,
    f32 base_acc,
    f32 alt_dmg_scale,
    f32 alt_acc_scale,
    bool used_alt_fire,
    CsMatchEvents& out_events
) {
    const std::string_view wcls = bot.weapon_classname;
    const int pellets = pellet_count_for(wcls, used_alt_fire);
    const f32 horiz_spd = std::hypot(bot.vel_g.x, bot.vel_g.y);
    const f32 cone_deg = spread_cone_deg_for(wcls, bot.crouching, horiz_spd, base_acc, alt_acc_scale, deathmatch_ffa_);
    const f32 cone_rad = cone_deg * (math::kPi / 180.0f);
    const f32 max_pen_depth = wallbang_penetration_depth_for(wcls);
    const f32 pen_dmg_scale = wallbang_damage_scale_for(wcls);
    const f32 range = std::max(64.0f, wstats.max_range);
    const f32 per_pellet_base_dmg =
        (wcls == "weapon_m3" || wcls == "weapon_xm1014" || wcls == "weapon_shotgun")
            ? ((wstats.damage * alt_dmg_scale) / static_cast<f32>(std::max(1, pellets)))
            : (wstats.damage * alt_dmg_scale);

    const bool player_targetable = player_alive &&
        (friendly_fire_ || deathmatch_ffa_ || (player_team != kCsTeamNone && player_team != bot.team));

    const auto record_impact = [&](Vec3 pos_g, Vec3 normal_g, f32 dmg, bool is_wb, i32 hit_ent_id,
                                   bool is_flesh = false, bool is_hs = false, Vec3 sdir = {1.0f, 0.0f, 0.0f}) {
        BotBulletImpact imp{};
        imp.pos_g = pos_g;
        imp.normal_g = normal_g;
        imp.damage = dmg;
        imp.is_wallbang = is_wb;
        imp.is_flesh = is_flesh;
        imp.is_headshot = is_hs;
        imp.shot_dir_g = sdir;
        imp.shooter_bot_id = bot.id;
        imp.hit_entity_id = hit_ent_id;
        out_events.bullet_impacts.push_back(imp);
        pending_bullet_impacts_.push_back(imp);
        if (pending_bullet_impacts_.size() > 256u) {
            pending_bullet_impacts_.erase(pending_bullet_impacts_.begin());
        }
    };

    const auto trace_segment = [&](Vec3 seg_start, Vec3 seg_end, f32 dmg_scale, bool is_wb) -> bool {
        // 1. BSP world/brush trace
        f32 world_frac = 1.0f;
        Vec3 world_hit_pos = seg_end;
        Vec3 world_normal{0.0f, 0.0f, 1.0f};
        i32 hit_ent_id = -1;
        bool world_hit = false;
        {
            const physics::TraceResult tr = col.trace_hull(seg_start, seg_end, 0u);
            if (!tr.start_solid && !tr.all_solid && tr.fraction < 1.0f) {
                world_hit = true;
                world_frac = tr.fraction;
                world_hit_pos = tr.end_pos;
                world_normal = tr.plane_normal;
                hit_ent_id = tr.hit_entity_id;
            } else if (tr.start_solid || tr.all_solid) {
                world_hit = true;
                world_frac = 0.0f;
                world_hit_pos = seg_start;
                world_normal = {0.0f, 0.0f, -1.0f};
                hit_ent_id = tr.hit_entity_id;
            }
        }

        // Clip actor queries to the BSP wall hit distance so bullets never hit behind solid walls.
        const Vec3 actor_end = world_hit ? world_hit_pos : seg_end;

        // 2. Intermediate bots & hostages (ignoring shooter; respects mp_friendlyfire)
        const CsRaycastHit actor_hit = raycast_hit_bot_or_hostage(
            seg_start, actor_end, bot.team, friendly_fire_, bot.id
        );

        // 3. Live human player world OBB (32x32x72 standing / 32x32x36 crouched)
        bool p_hit = false;
        f32 p_frac = 1.0f;
        Vec3 p_hit_pos{};
        i32 p_hg = formats::kHitGroupChest;
        f32 p_mult = 1.0f;
        if (player_targetable) {
            p_hit = raycast_player_obb(
                seg_start, actor_end, player_pos_g, player_crouched_,
                p_frac, p_hit_pos, p_hg, p_mult
            );
        }

        // 4. Resolve closest hit along segment (actor_hit.fraction and p_frac are relative to [seg_start, actor_end])
        if (actor_hit.hit && (!p_hit || actor_hit.fraction <= p_frac)) {
            const Vec3 sdir = math::normalize(math::sub(actor_end, seg_start));
            record_impact(actor_hit.hit_pos_g, {-sdir.x, -sdir.y, -sdir.z}, per_pellet_base_dmg * dmg_scale, is_wb, -1, true, actor_hit.headshot, sdir);
            const f32 raw_dmg = per_pellet_base_dmg * dmg_scale * actor_hit.damage_multiplier;
            if (actor_hit.is_hostage) {
                (void)damage_hostage(actor_hit.target_id, raw_dmg, out_events, false);
            } else {
                const bool killed = damage_bot(
                    actor_hit.target_id,
                    raw_dmg,
                    actor_hit.headshot,
                    bot.name,
                    wstats.display_name,
                    out_events,
                    wstats.armor_pen,
                    bot.team,
                    &col,
                    bot.weapon_classname,
                    bot.id,
                    bot.pos_g,
                    actor_hit.hitgroup
                );
                if (killed) {
                    const CsBot* victim = find_bot(actor_hit.target_id);
                    const bool is_tk = (!deathmatch_ffa_ && victim != nullptr && victim->team == bot.team);
                    if (is_tk) {
                        bot.kills -= 1;
                        bot.money = std::max(0, bot.money - 3300);
                    } else {
                        bot.kills += 1;
                        bot.kill_streak += 1;
                        ai::adjust_morale(bot.ai_agent.personality(), 1);
                        bot.money = std::min(16000, bot.money + 300);
                    }
                }
            }
            return true;
        }

        if (p_hit) {
            // Cap bot headshot burst spike to 2.5x so expert rifles feel fair against players while preserving hitgroups
            const f32 bot_hg_mult = (p_hg == formats::kHitGroupHead) ? 2.5f : p_mult;
            const f32 raw_dmg = per_pellet_base_dmg * dmg_scale * bot_hg_mult;
            out_events.player_damaged = true;
            out_events.player_damage += raw_dmg;
            out_events.player_armor_penetration = wstats.armor_pen;
            out_events.last_damage_source_g = bot.pos_g;
            out_events.player_attacker_bot_id = bot.id;
            out_events.player_attacker_team = bot.team;
            out_events.player_attacker_headshot = out_events.player_attacker_headshot || (p_hg == formats::kHitGroupHead);
            out_events.player_hitgroup = p_hg;
            out_events.player_attacker_name = bot.name;
            out_events.player_attacker_weapon = wstats.display_name;
            out_events.player_attacker_weapon_classname = bot.weapon_classname;
            return true;
        }

        // 5. No actor closer than the wall: record BSP impact decal / breakable brush damage
        if (world_hit) {
            record_impact(world_hit_pos, world_normal, per_pellet_base_dmg * dmg_scale, is_wb, hit_ent_id);
            if (hit_ent_id >= 0) {
                out_events.bot_breakable_rays_g.push_back({seg_start, actor_end});
            }

            // CS 1.6 wallbang penetration through thin solid walls (<= max_pen_depth)
            if (!is_wb && max_pen_depth > 0.0f && world_frac > 0.0f) {
                const Vec3 seg_d = math::sub(seg_end, seg_start);
                const f32 seg_len = vec_len(seg_d);
                if (seg_len > 1.0f) {
                    const Vec3 dir = vec_scale(seg_d, 1.0f / seg_len);
                    const f32 step = 4.0f;
                    bool exited = false;
                    Vec3 exit_pt{};
                    for (f32 depth = step; depth <= max_pen_depth; depth += step) {
                        const Vec3 probe = vec_add(world_hit_pos, vec_scale(dir, depth));
                        const auto chk = col.trace_hull(probe, probe, 0u);
                        if (!chk.start_solid && !chk.all_solid) {
                            exit_pt = probe;
                            exited = true;
                            break;
                        }
                    }
                    if (exited) {
                        // Record exit bullet hole facing opposite the bullet direction
                        record_impact(exit_pt, {-dir.x, -dir.y, -dir.z}, per_pellet_base_dmg * pen_dmg_scale, true, -1);
                        return false; // Signal caller to trace post-wallbang segment from exit_pt
                    }
                }
            }
        }
        return true;
    };

    for (int pi = 0; pi < pellets; ++pi) {
        // Uniform disk sampling inside cone via triangular radial distribution
        const f32 u1 = (rand_unit() + rand_unit()) * 0.5f;
        const f32 u2 = rand_unit() * (2.0f * math::kPi);
        const f32 r_ang = u1 * cone_rad;
        const f32 yaw = bot.yaw_rad + std::cos(u2) * r_ang;
        const f32 pitch = std::clamp(bot.aim_pitch_rad + std::sin(u2) * r_ang, -1.48f, 1.48f);

        const f32 cp = std::cos(pitch);
        const Vec3 dir{cp * std::cos(yaw), cp * std::sin(yaw), std::sin(pitch)};
        const Vec3 seg_end = vec_add(bot_eye_g, vec_scale(dir, range));

        const bool stopped = trace_segment(bot_eye_g, seg_end, 1.0f, false);
        if (!stopped && max_pen_depth > 0.0f) {
            const physics::TraceResult tr = col.trace_hull(bot_eye_g, seg_end, 0u);
            if (!tr.start_solid && !tr.all_solid && tr.fraction < 1.0f) {
                for (f32 depth = 4.0f; depth <= max_pen_depth; depth += 4.0f) {
                    const Vec3 probe = vec_add(tr.end_pos, vec_scale(dir, depth));
                    const auto chk = col.trace_hull(probe, probe, 0u);
                    if (!chk.start_solid && !chk.all_solid) {
                        (void)trace_segment(probe, seg_end, pen_dmg_scale, true);
                        break;
                    }
                }
            }
        }
    }
}

} // namespace gsr::world
