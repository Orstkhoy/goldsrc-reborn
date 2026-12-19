#include "gsr/world/cs_match.hpp"

#include "cs_match_internal.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>

namespace gsr::world {

using namespace cs_detail;

void CsMatchSystem::spawn_dm_projectile(
    DmProjectileKind kind,
    Vec3 start_g,
    Vec3 dir_g,
    i32 owner_bot_id,
    u8 owner_team,
    std::string_view owner_name,
    const physics::BspCollisionWorld* col
) {
    const Vec3 ndir = math::normalize(dir_g);
    Vec3 spawn_pos = vec_add(start_g, vec_scale(ndir, 20.0f));
    if (col != nullptr && col->valid()) {
        const auto tr = col->trace_hull(start_g, spawn_pos, 0u);
        if (tr.fraction < 1.0f && !tr.start_solid) {
            spawn_pos = vec_add(start_g, vec_scale(ndir, std::max(4.0f, tr.fraction * 20.0f - 2.0f)));
        }
    }

    DmProjectile pr{};
    pr.kind = kind;
    pr.pos_g = spawn_pos;
    pr.owner_bot_id = owner_bot_id;
    pr.owner_team = owner_team;
    pr.owner_name = owner_name.empty() ? "Bot" : std::string(owner_name);
    pr.active = true;

    switch (kind) {
        case DmProjectileKind::RpgRocket:
            pr.vel_g = vec_scale(ndir, 1200.0f);
            pr.damage = 120.0f;
            pr.splash_radius = 250.0f;
            pr.max_life_s = 5.0f;
            pr.fuse_s = 5.0f;
            pr.weapon_name = "RPG";
            pr.weapon_classname = "weapon_rpg";
            break;
        case DmProjectileKind::CrossbowBolt:
            pr.vel_g = vec_scale(ndir, 2000.0f);
            pr.damage = 50.0f;
            pr.splash_radius = 120.0f;
            pr.max_life_s = 4.0f;
            pr.fuse_s = 4.0f;
            pr.weapon_name = "Crossbow";
            pr.weapon_classname = "weapon_crossbow";
            break;
        case DmProjectileKind::M203Grenade:
            pr.vel_g = vec_scale(ndir, 800.0f);
            pr.damage = 100.0f;
            pr.splash_radius = 200.0f;
            pr.max_life_s = 5.0f;
            pr.fuse_s = 5.0f;
            pr.weapon_name = "MP5 Grenade";
            pr.weapon_classname = "weapon_9mmar";
            break;
        case DmProjectileKind::HandGrenade:
            pr.vel_g = {ndir.x * 520.0f, ndir.y * 520.0f, ndir.z * 520.0f + 160.0f};
            pr.damage = 100.0f;
            pr.splash_radius = 220.0f;
            pr.max_life_s = 3.2f;
            pr.fuse_s = 3.0f;
            pr.weapon_name = "Hand Grenade";
            pr.weapon_classname = "weapon_handgrenade";
            break;
    }

    // Keep bounded pool so degenerate fights cannot leak memory
    if (dm_projectiles_.size() >= 64u) {
        dm_projectiles_.erase(dm_projectiles_.begin());
    }
    dm_projectiles_.push_back(std::move(pr));
}

void CsMatchSystem::emit_dm_beam(
    Vec3 start_g,
    Vec3 dir_g,
    f32 max_range,
    bool is_egon,
    bool is_charged_gauss,
    i32 owner_bot_id,
    const physics::BspCollisionWorld* col,
    CsMatchEvents& out_events,
    Vec3* out_impact_g,
    bool* out_wallbanged
) {
    const Vec3 ndir = math::normalize(dir_g);
    const f32 range = std::clamp(max_range, 64.0f, 4096.0f);
    Vec3 end_g = vec_add(start_g, vec_scale(ndir, range));
    bool wallbanged = false;

    if (col != nullptr && col->valid()) {
        const auto tr = col->trace_hull(start_g, end_g, 0u);
        if (tr.fraction < 1.0f) {
            end_g = tr.end_pos;
            // Tau Cannon (Gauss) wallbang penetration through thin brushes
            if (!is_egon) {
                const f32 max_thickness = is_charged_gauss ? 36.0f : 18.0f;
                Vec3 probe = vec_add(end_g, vec_scale(ndir, 2.0f));
                bool exited = false;
                for (f32 depth = 2.0f; depth <= max_thickness; depth += 4.0f) {
                    const Vec3 test_pt = vec_add(end_g, vec_scale(ndir, depth));
                    const auto point_tr = col->trace_hull(test_pt, vec_add(test_pt, vec_scale(ndir, 2.0f)), 0u);
                    if (!point_tr.start_solid && !point_tr.all_solid) {
                        probe = test_pt;
                        exited = true;
                        break;
                    }
                }
                if (exited) {
                    wallbanged = true;
                    const Vec3 exit_end = vec_add(probe, vec_scale(ndir, range * 0.5f));
                    const auto tr2 = col->trace_hull(probe, exit_end, 0u);
                    const Vec3 seg2_end = (tr2.fraction < 1.0f) ? tr2.end_pos : exit_end;

                    DmBeamSegment b2{};
                    b2.start_g = probe;
                    b2.end_g = seg2_end;
                    b2.rgb = is_charged_gauss ? std::array<f32, 3>{1.0f, 0.90f, 0.45f}
                                              : std::array<f32, 3>{1.0f, 0.72f, 0.22f};
                    b2.thickness = is_charged_gauss ? 3.2f : 1.8f;
                    b2.ttl_s = 0.18f;
                    b2.max_ttl_s = 0.18f;
                    b2.owner_bot_id = owner_bot_id;
                    b2.is_egon = false;
                    dm_beams_.push_back(b2);
                    if (out_impact_g != nullptr) *out_impact_g = seg2_end;
                }
            }
        }
    }

    DmBeamSegment beam{};
    beam.start_g = start_g;
    beam.end_g = end_g;
    beam.is_egon = is_egon;
    beam.owner_bot_id = owner_bot_id;
    if (is_egon) {
        beam.rgb = {0.35f, 0.65f, 1.0f}; // Blue/violet Gluon beam
        beam.thickness = 3.2f;
        beam.ttl_s = 0.12f;
        beam.max_ttl_s = 0.12f;
    } else {
        beam.rgb = is_charged_gauss ? std::array<f32, 3>{1.0f, 0.90f, 0.45f}
                                    : std::array<f32, 3>{1.0f, 0.72f, 0.22f};
        beam.thickness = is_charged_gauss ? 4.0f : 2.4f;
        beam.ttl_s = 0.18f;
        beam.max_ttl_s = 0.18f;
    }

    if (dm_beams_.size() >= 64u) {
        dm_beams_.erase(dm_beams_.begin());
    }
    dm_beams_.push_back(beam);

    if (out_impact_g != nullptr && !wallbanged) {
        *out_impact_g = end_g;
    }
    if (out_wallbanged != nullptr) {
        *out_wallbanged = wallbanged;
    }
    (void)out_events;
}

void CsMatchSystem::step_dm_beams(f32 dt) noexcept {
    if (dt <= 0.0f || dm_beams_.empty()) {
        return;
    }
    for (auto& b : dm_beams_) {
        b.ttl_s -= dt;
    }
    dm_beams_.erase(
        std::remove_if(dm_beams_.begin(), dm_beams_.end(),
                       [](const DmBeamSegment& b) noexcept { return b.ttl_s <= 0.0f; }),
        dm_beams_.end()
    );
}

void CsMatchSystem::detonate_dm_projectile(
    const DmProjectile& proj,
    const physics::BspCollisionWorld& col,
    Vec3 player_pos_g,
    bool player_alive,
    CsMatchEvents& out_events
) {
    const Vec3 impact = proj.pos_g;
    const f32 radius = std::max(1.0f, proj.splash_radius);

    if (proj.kind == DmProjectileKind::CrossbowBolt) {
        push_sound(out_events, "weapons/xbow_hit1.wav", impact, 0.85f, true);
    } else {
        push_sound(out_events, "weapons/explode3.wav", impact, 1.0f, true);
        out_events.he_explosion_positions_g.push_back(impact);
        out_events.screen_shake = std::max(out_events.screen_shake, 0.65f);
    }

    auto has_los = [&](Vec3 target_g) -> bool {
        if (!col.valid()) return true;
        const auto tr = col.trace_hull(impact, target_g, 0u);
        return tr.fraction >= 0.94f;
    };

    // Splash damage to human player
    if (player_alive) {
        const f32 pdist = vec_dist(player_pos_g, impact);
        if (pdist < radius && has_los(player_pos_g)) {
            const f32 falloff = 1.0f - (pdist / radius);
            const f32 dmg = proj.damage * std::max(0.10f, falloff);
            out_events.player_damaged = true;
            out_events.player_damage += dmg;
            out_events.player_armor_penetration = 0.65f;
            out_events.last_damage_source_g = impact;
            out_events.player_attacker_bot_id = proj.owner_bot_id;
            out_events.player_attacker_team = proj.owner_team;
            out_events.player_attacker_headshot = false;
            out_events.player_attacker_name = proj.owner_name;
            out_events.player_attacker_weapon = proj.weapon_name;
            out_events.player_attacker_weapon_classname = proj.weapon_classname;
        }
    }

    // Splash damage to all alive bots (attenuated by distance & LOS)
    CsBot* owner_bot = find_bot(proj.owner_bot_id);
    for (auto& ob : bots_) {
        if (!ob.alive) continue;
        const f32 bdist = vec_dist(ob.pos_g, impact);
        if (bdist >= radius) continue;
        if (!has_los(ob.pos_g)) continue;
        const f32 falloff = 1.0f - (bdist / radius);
        f32 dmg = proj.damage * std::max(0.10f, falloff);
        // Reduced self-damage so bots don't accidentally instakill themselves on minor splash
        if (ob.id == proj.owner_bot_id) {
            dmg *= 0.45f;
        }
        const bool killed = damage_bot(
            ob.id, dmg, false, proj.owner_name, proj.weapon_name,
            out_events, 0.65f, proj.owner_team, &col,
            proj.weapon_classname, proj.owner_bot_id, impact
        );
        if (killed && owner_bot != nullptr && ob.id != owner_bot->id) {
            owner_bot->kills += 1;
            owner_bot->kill_streak += 1;
            ai::adjust_morale(owner_bot->ai_agent.personality(), 1);
        }
    }
}

void CsMatchSystem::step_dm_projectiles(
    const physics::BspCollisionWorld& col,
    Vec3 player_pos_g,
    bool player_alive,
    f32 dt,
    CsMatchEvents& out_events
) {
    if (dt <= 0.0f || dm_projectiles_.empty()) {
        return;
    }
    const f32 safe_dt = std::clamp(dt, 0.0f, 0.05f);
    std::vector<DmProjectile> detonated;

    for (auto& pr : dm_projectiles_) {
        if (!pr.active) continue;
        pr.age_s += safe_dt;
        pr.fuse_s -= safe_dt;

        if (pr.kind == DmProjectileKind::M203Grenade || pr.kind == DmProjectileKind::HandGrenade) {
            pr.vel_g.z -= kGravityGoldSrc * safe_dt;
        }

        const Vec3 prev = pr.pos_g;
        const Vec3 next = vec_add(prev, vec_scale(pr.vel_g, safe_dt));

        bool hit_world = false;
        Vec3 hit_normal{0.0f, 0.0f, 1.0f};
        Vec3 hit_pos = next;
        if (col.valid()) {
            const auto tr = col.trace_hull(prev, next, 0u);
            if (tr.fraction < 1.0f) {
                hit_world = true;
                hit_pos = tr.end_pos;
                hit_normal = tr.plane_normal;
            }
        }

        // Check direct actor impact (segment-to-sphere proximity on alive bots & player)
        bool hit_actor = false;
        const auto check_segment_hit = [&](Vec3 center_g, f32 hit_radius) -> bool {
            const Vec3 seg = math::sub(hit_pos, prev);
            const f32 seg_len_sq = seg.x * seg.x + seg.y * seg.y + seg.z * seg.z;
            f32 t = 0.0f;
            if (seg_len_sq > 1e-4f) {
                const Vec3 to_c = math::sub(center_g, prev);
                t = std::clamp((to_c.x * seg.x + to_c.y * seg.y + to_c.z * seg.z) / seg_len_sq, 0.0f, 1.0f);
            }
            const Vec3 closest = vec_add(prev, vec_scale(seg, t));
            return vec_dist(closest, center_g) <= hit_radius;
        };

        if (pr.kind != DmProjectileKind::HandGrenade) {
            for (const auto& b : bots_) {
                if (!b.alive) continue;
                if (b.id == pr.owner_bot_id && pr.age_s < 0.12f) continue;
                if (check_segment_hit(b.pos_g, 26.0f)) {
                    hit_actor = true;
                    hit_pos = b.pos_g;
                    break;
                }
            }
            if (!hit_actor && player_alive && check_segment_hit(player_pos_g, 26.0f)) {
                hit_actor = true;
                hit_pos = player_pos_g;
            }
        }

        if (pr.kind == DmProjectileKind::HandGrenade) {
            if (hit_world) {
                const f32 vn = pr.vel_g.x * hit_normal.x + pr.vel_g.y * hit_normal.y + pr.vel_g.z * hit_normal.z;
                pr.vel_g.x -= 1.45f * vn * hit_normal.x;
                pr.vel_g.y -= 1.45f * vn * hit_normal.y;
                pr.vel_g.z -= 1.45f * vn * hit_normal.z;
                pr.vel_g.x *= 0.72f;
                pr.vel_g.y *= 0.72f;
                pr.vel_g.z *= 0.65f;
                pr.pos_g = vec_add(hit_pos, vec_scale(hit_normal, 2.0f));
                if (std::abs(vn) > 65.0f) {
                    push_sound(out_events, "weapons/g_bounce1.wav", pr.pos_g, 0.55f, true);
                }
            } else {
                pr.pos_g = next;
            }
            if (pr.fuse_s <= 0.0f || pr.age_s >= pr.max_life_s) {
                pr.active = false;
                detonated.push_back(pr);
            }
        } else {
            pr.pos_g = hit_pos;
            if (hit_world || hit_actor || pr.age_s >= pr.max_life_s) {
                pr.active = false;
                detonated.push_back(pr);
            }
        }
    }

    dm_projectiles_.erase(
        std::remove_if(dm_projectiles_.begin(), dm_projectiles_.end(),
                       [](const DmProjectile& p) noexcept { return !p.active; }),
        dm_projectiles_.end()
    );

    for (const auto& dp : detonated) {
        detonate_dm_projectile(dp, col, player_pos_g, player_alive, out_events);
    }
}

i32 CsMatchSystem::select_best_dm_charger_index(const CsBot& bot, f32 max_dist) const noexcept {
    if (!deathmatch_ffa_ || dm_chargers_.empty() || !bot.alive) {
        return -1;
    }
    const bool need_hp = (bot.health < 75.0f);
    const bool need_ap = (bot.armor < 60.0f);
    if (!need_hp && !need_ap) {
        return -1;
    }

    i32 best_idx = -1;
    f32 best_score = 0.0f;
    for (std::size_t i = 0; i < dm_chargers_.size(); ++i) {
        const auto& st = dm_chargers_[i];
        if (st.remaining_juice <= 0.5f) continue;
        if (st.is_health && !need_hp) continue;
        if (!st.is_health && !need_ap) continue;
        const f32 dist = vec_dist(bot.pos_g, st.use_pos_g);
        if (dist > max_dist) continue;
        const f32 deficit = st.is_health ? ((100.0f - bot.health) / 100.0f) * 1.45f
                                         : ((100.0f - bot.armor) / 100.0f) * 0.95f;
        const f32 score = deficit / (1.0f + dist / 360.0f);
        if (score > best_score) {
            best_score = score;
            best_idx = static_cast<i32>(i);
        }
    }
    return best_idx;
}

bool CsMatchSystem::step_bot_charger_use(CsBot& bot, f32 dt, CsMatchEvents& out_events) {
    if (!deathmatch_ffa_ || !bot.alive || dm_chargers_.empty() || dt <= 0.0f) {
        bot.active_charger_entity_id = -1;
        return false;
    }
    const i32 cidx = select_best_dm_charger_index(bot, 72.0f);
    if (cidx < 0) {
        bot.active_charger_entity_id = -1;
        bot.charger_accum = 0.0f;
        return false;
    }
    auto& st = dm_chargers_[static_cast<std::size_t>(cidx)];
    // Face the wall charger brush
    const Vec3 to_ch = math::sub(st.center_g, bot.pos_g);
    if (std::abs(to_ch.x) + std::abs(to_ch.y) > 1e-2f) {
        bot.yaw_rad = std::atan2(to_ch.y, to_ch.x);
    }

    const f32 rate = st.is_health ? 12.0f : 10.0f; // Authentic GoldSrc wall charger rates
    const f32 cur_val = st.is_health ? bot.health : bot.armor;
    const f32 headroom = std::max(0.0f, 100.0f - cur_val);
    if (headroom <= 0.1f || st.remaining_juice <= 0.1f) {
        bot.active_charger_entity_id = -1;
        return false;
    }

    if (bot.active_charger_entity_id != st.entity_id) {
        bot.active_charger_entity_id = st.entity_id;
        push_sound(out_events, st.is_health ? "items/medshot4.wav" : "items/suitcharge1.wav",
                   st.center_g, 0.72f, true);
    }

    bot.charger_accum += rate * dt;
    if (bot.charger_accum >= 1.0f) {
        const f32 max_units = std::min({bot.charger_accum, headroom, st.remaining_juice});
        const f32 units = std::floor(max_units);
        if (units >= 1.0f) {
            bot.charger_accum -= units;
            st.remaining_juice = std::max(0.0f, st.remaining_juice - units);
            if (st.is_health) {
                bot.health = std::min(100.0f, bot.health + units);
            } else {
                bot.armor = std::min(100.0f, bot.armor + units);
            }
            out_events.bot_charger_drains.push_back({st.entity_id, units});
        }
    }
    return true;
}

} // namespace gsr::world
