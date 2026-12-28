#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/mdl10.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>

namespace gsr::runtime {

using namespace engine_detail;

namespace {

[[nodiscard]] bool ray_intersects_aabb_g(
    Vec3 start_g,
    Vec3 end_g,
    Vec3 mins_g,
    Vec3 maxs_g,
    f32& out_frac
) noexcept {
    const Vec3 d{end_g.x - start_g.x, end_g.y - start_g.y, end_g.z - start_g.z};
    f32 tmin = 0.0f;
    f32 tmax = 1.0f;
    const f32 s_arr[3] = {start_g.x, start_g.y, start_g.z};
    const f32 d_arr[3] = {d.x, d.y, d.z};
    const f32 mn_arr[3] = {mins_g.x, mins_g.y, mins_g.z};
    const f32 mx_arr[3] = {maxs_g.x, maxs_g.y, maxs_g.z};
    for (int a = 0; a < 3; ++a) {
        if (std::abs(d_arr[a]) < 1e-6f) {
            if (s_arr[a] < mn_arr[a] || s_arr[a] > mx_arr[a]) return false;
        } else {
            const f32 inv_d = 1.0f / d_arr[a];
            f32 t1 = (mn_arr[a] - s_arr[a]) * inv_d;
            f32 t2 = (mx_arr[a] - s_arr[a]) * inv_d;
            if (t1 > t2) std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax) return false;
        }
    }
    out_frac = tmin;
    return tmin >= 0.0f && tmin <= 1.0f;
}

} // namespace

void Engine::detonate_explosion(Vec3 pos_goldsrc, Vec3 normal_goldsrc, f32 damage, f32 radius) {
    world_sim_.report_noise(pos_goldsrc, 1400.0f);
    spawn_explosion_fx(pos_goldsrc, std::max(96.0f, radius * 0.65f), false);
    if (collision_.valid()) {
        Vec3 scorch_pos = pos_goldsrc;
        Vec3 scorch_n = normal_goldsrc;
        if (math::length_sq(scorch_n) < 1e-4f) {
            const auto tr = collision_.trace_hull(
                {pos_goldsrc.x, pos_goldsrc.y, pos_goldsrc.z + 8.0f},
                {pos_goldsrc.x, pos_goldsrc.y, pos_goldsrc.z - 48.0f},
                0u
            );
            if (tr.fraction < 1.0f) {
                scorch_pos = tr.end_pos;
                scorch_n = tr.plane_normal;
            }
        }
        if (math::length_sq(scorch_n) > 1e-4f) {
            spawn_surface_decal(scorch_pos, scorch_n, formats::kCharTexConcrete, true);
        }
    }
    if (!cs_match_.bots().empty()) {
        cs_match_.emit_ai_sound(&collision_, ai::SoundEvent{
            pos_goldsrc, 0, cs_player_team_, ai::SoundKind::Explosion, 1400.0f, 0.0f
        });
    }
    const Vec3 hit_y = physics::BspCollisionWorld::goldsrc_to_yup(pos_goldsrc);
    const std::string exp_sfx = ensure_sound_loaded("weapons/explode3.wav")
        ? "weapons/explode3.wav"
        : "weapons/cbar_hit1.wav";
    play_sound_auto({exp_sfx, hit_y, true, 0.95f, 0.95f});
    trigger_screen_flash(1.0f, 0.72f, 0.28f, 0.16f);

    if (radius > 1.0f) {
        auto has_blast_los = [&](Vec3 target_g) -> bool {
            if (!collision_.valid()) return true;
            const Vec3 start_g{pos_goldsrc.x, pos_goldsrc.y, pos_goldsrc.z + 4.0f};
            const auto tr = collision_.trace_hull(start_g, target_g, 0u);
            return tr.fraction >= 0.96f;
        };
        for (std::size_t ni = 0; ni < world_sim_.npcs().size(); ++ni) {
            const auto& npc = world_sim_.npcs()[ni];
            if (!npc.alive) continue;
            const Vec3 npc_mid{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.5f};
            const Vec3 d{npc_mid.x - pos_goldsrc.x, npc_mid.y - pos_goldsrc.y, npc_mid.z - pos_goldsrc.z};
            const f32 dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            if (dist < radius && has_blast_los(npc_mid)) {
                const f32 falloff = 1.0f - (dist / radius);
                (void)world_sim_.damage_npc(npc.id, damage * falloff);
            }
        }
        if (!cs_match_.bots().empty()) {
            world::CsMatchEvents bev{};
            for (const auto& bot : cs_match_.bots()) {
                if (!bot.alive) continue;
                const Vec3 bmid{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z};
                const Vec3 d{bmid.x - pos_goldsrc.x, bmid.y - pos_goldsrc.y, bmid.z - pos_goldsrc.z};
                const f32 dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
                if (dist < radius && has_blast_los(bmid)) {
                    const f32 falloff = 1.0f - (dist / radius);
                    const bool killed = cs_match_.damage_bot(
                        bot.id, damage * falloff, false,
                        console_.get_string("name", "Player"), "Explosion", bev, 0.85f,
                        cs_player_team_, &collision_, "weapon_handgrenade",
                        0, pos_goldsrc, formats::kHitGroupChest
                    );
                    if (killed) {
                        ++local_cs_kills_;
                        ++local_kill_streak_;
                    }
                }
            }
            apply_cs_match_events(bev);
        }
        for (const auto& box : world_sim_.collect_solid_boxes()) {
            const Vec3 bc{
                0.5f * (box.mins_goldsrc.x + box.maxs_goldsrc.x),
                0.5f * (box.mins_goldsrc.y + box.maxs_goldsrc.y),
                0.5f * (box.mins_goldsrc.z + box.maxs_goldsrc.z)
            };
            const Vec3 d{bc.x - pos_goldsrc.x, bc.y - pos_goldsrc.y, bc.z - pos_goldsrc.z};
            const f32 dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            if (dist < radius) {
                const f32 falloff = 1.0f - (dist / radius);
                (void)world_sim_.damage_entity(box.entity_id, damage * falloff);
            }
        }
        const Vec3 po = player_.origin_goldsrc();
        const Vec3 dp{po.x - pos_goldsrc.x, po.y - pos_goldsrc.y, po.z - pos_goldsrc.z};
        const f32 pdist = std::sqrt(dp.x * dp.x + dp.y * dp.y + dp.z * dp.z);
        if (pdist < radius * 0.85f && has_blast_los(po)) {
            const f32 falloff = 1.0f - (pdist / (radius * 0.85f));
            apply_damage(damage * 0.45f * falloff, false);
            if (pdist > 1.0f) {
                const f32 push = 320.0f * falloff;
                player_.add_velocity_goldsrc({dp.x / pdist * push, dp.y / pdist * push, (dp.z / pdist + 0.35f) * push});
            }
        }
    }
}

void Engine::step_projectiles(f32 dt, Vec3 eye_goldsrc, Vec3 look_dir_goldsrc) {
    rpg_laser_dot_visible_ = false;
    Vec3 laser_target_g{};
    if (!player_dead_ && weapons_.active_weapon() == world::WeaponId::Rpg && weapons_.rpg_laser_on()) {
        const Vec3 end_g{
            eye_goldsrc.x + look_dir_goldsrc.x * 4096.0f,
            eye_goldsrc.y + look_dir_goldsrc.y * 4096.0f,
            eye_goldsrc.z + look_dir_goldsrc.z * 4096.0f
        };
        const auto tr = collision_.trace_hull(eye_goldsrc, end_g, 0u);
        laser_target_g = tr.end_pos;
        rpg_laser_dot_yup_ = physics::BspCollisionWorld::goldsrc_to_yup(laser_target_g);
        rpg_laser_dot_visible_ = true;
    }

    if (projectiles_.empty()) return;

    const bool is_cs_mode = (mod_manifest_.kind == formats::ModKind::CounterStrike) && !cs_match_.is_deathmatch_mode();
    const bool allow_ff = is_cs_mode ? console_.get_bool("mp_friendlyfire", false) : true;

    auto has_clear_los = [&](Vec3 a, Vec3 b) -> bool {
        if (!collision_.valid()) return true;
        return collision_.trace_hull(a, b, 0u).fraction >= 0.97f;
    };

    std::size_t write = 0;
    for (std::size_t i = 0; i < projectiles_.size(); ++i) {
        ActiveProjectile pr = projectiles_[i];
        pr.age += dt;
        pr.fuse -= dt;

        // 1. Stationary Laser Tripmine (2.0s arming + 2048u laser beam break detection)
        if (pr.kind == world::ProjectileKind::Tripmine) {
            if (!pr.armed && pr.age >= 2.0f) {
                pr.armed = true;
                const std::string arm_sfx = ensure_sound_loaded("weapons/mine_activate.wav")
                    ? "weapons/mine_activate.wav"
                    : "buttons/blip1.wav";
                play_sound_auto({arm_sfx, physics::BspCollisionWorld::goldsrc_to_yup(pr.pos_g), true, 0.78f, 1.15f});
            }
            bool explode_mine = false;
            // Verify supporting wall brush still exists behind planted mine
            if (collision_.valid()) {
                const Vec3 check_start{
                    pr.pos_g.x + pr.wall_normal_g.x * 2.0f,
                    pr.pos_g.y + pr.wall_normal_g.y * 2.0f,
                    pr.pos_g.z + pr.wall_normal_g.z * 2.0f
                };
                const Vec3 check_back{
                    pr.pos_g.x - pr.wall_normal_g.x * 10.0f,
                    pr.pos_g.y - pr.wall_normal_g.y * 10.0f,
                    pr.pos_g.z - pr.wall_normal_g.z * 10.0f
                };
                if (collision_.trace_hull(check_start, check_back, 0u).fraction >= 1.0f) {
                    explode_mine = true;
                }
            }
            if (!explode_mine && pr.armed) {
                const Vec3 beam_start{
                    pr.pos_g.x + pr.wall_normal_g.x * 3.0f,
                    pr.pos_g.y + pr.wall_normal_g.y * 3.0f,
                    pr.pos_g.z + pr.wall_normal_g.z * 3.0f
                };
                const Vec3 max_end{
                    beam_start.x + pr.wall_normal_g.x * 2048.0f,
                    beam_start.y + pr.wall_normal_g.y * 2048.0f,
                    beam_start.z + pr.wall_normal_g.z * 2048.0f
                };
                const Vec3 beam_end = collision_.valid()
                    ? collision_.trace_hull(beam_start, max_end, 0u).end_pos
                    : max_end;
                f32 npc_frac = 1.0f;
                Vec3 npc_hit_pos{};
                if (world_sim_.raycast_npc(beam_start, beam_end, npc_frac, npc_hit_pos) >= 0 && npc_frac < 0.999f) {
                    explode_mine = true;
                }
                if (!explode_mine && !cs_match_.bots().empty()) {
                    const auto bhit = cs_match_.raycast_hit_bot_or_hostage(beam_start, beam_end, 0u, true);
                    if (bhit.hit && bhit.fraction < 0.999f) {
                        explode_mine = true;
                    }
                }
                if (!explode_mine && !player_dead_) {
                    const Vec3 po = player_.origin_goldsrc();
                    const f32 hz = player_.is_crouching() ? 18.0f : 36.0f;
                    f32 pfrac = 1.0f;
                    if (ray_intersects_aabb_g(
                            beam_start, beam_end,
                            {po.x - 16.0f, po.y - 16.0f, po.z - hz},
                            {po.x + 16.0f, po.y + 16.0f, po.z + hz},
                            pfrac) && pfrac < 0.999f) {
                        explode_mine = true;
                    }
                }
            }
            if (explode_mine) {
                detonate_explosion(pr.pos_g, pr.wall_normal_g, pr.damage, pr.splash_radius);
            } else {
                projectiles_[write++] = pr;
            }
            continue;
        }

        // 2. Live Snark (monster_snark): floor-hopping, target-chasing, biting + 15s acid pop
        if (pr.kind == world::ProjectileKind::Snark) {
            pr.vel_g.z -= 720.0f * dt;
            pr.aux_timer -= dt;

            // Find closest visible alive NPC, bot, or (after 1.2s if no enemies nearby) local player
            bool found_target = false;
            Vec3 best_target_g{};
            f32 best_d2 = 640.0f * 640.0f;
            int target_kind = 0; // 1=npc, 2=bot, 3=local_player
            i32 target_id = -1;

            for (const auto& npc : world_sim_.npcs()) {
                if (!npc.alive || !npc.visible || npc.invulnerable) continue;
                const Vec3 tp{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.45f};
                const f32 d2 = math::length_sq(math::sub(tp, pr.pos_g));
                if (d2 < best_d2 && has_clear_los(pr.pos_g, tp)) {
                    best_d2 = d2;
                    best_target_g = tp;
                    found_target = true;
                    target_kind = 1;
                    target_id = npc.id;
                }
            }
            for (const auto& bot : cs_match_.bots()) {
                if (!bot.alive) continue;
                if (is_cs_mode && !allow_ff && bot.team == cs_player_team_) continue;
                const Vec3 tp{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z};
                const f32 d2 = math::length_sq(math::sub(tp, pr.pos_g));
                if (d2 < best_d2 && has_clear_los(pr.pos_g, tp)) {
                    best_d2 = d2;
                    best_target_g = tp;
                    found_target = true;
                    target_kind = 2;
                    target_id = bot.id;
                }
            }
            if (!found_target && !player_dead_ && pr.age > 1.25f) {
                const Vec3 po = player_.origin_goldsrc();
                const f32 d2 = math::length_sq(math::sub(po, pr.pos_g));
                if (d2 < best_d2 && has_clear_los(pr.pos_g, po)) {
                    best_d2 = d2;
                    best_target_g = po;
                    found_target = true;
                    target_kind = 3;
                }
            }

            if (found_target && best_d2 <= (50.0f * 50.0f) && pr.aux_timer <= 0.0f) {
                pr.aux_timer = 0.48f;
                if (target_kind == 1) {
                    const bool killed = world_sim_.damage_npc(target_id, pr.damage);
                    spawn_blood_fx(best_target_g, pr.vel_g, false, killed);
                } else if (target_kind == 2) {
                    world::CsMatchEvents bev{};
                    const bool killed = cs_match_.damage_bot(
                        target_id, pr.damage, false,
                        console_.get_string("name", "Player"), "Snark", bev, 0.75f,
                        cs_player_team_, &collision_, "weapon_snark", 0, pr.pos_g, formats::kHitGroupLeftLeg
                    );
                    if (killed) {
                        ++local_cs_kills_;
                        ++local_kill_streak_;
                    }
                    apply_cs_match_events(bev);
                    spawn_blood_fx(best_target_g, pr.vel_g, false, killed);
                } else if (target_kind == 3) {
                    apply_damage(pr.damage, false);
                }
                const std::string bite_sfx = ensure_sound_loaded("squeek/sqk_deploy1.wav")
                    ? "squeek/sqk_deploy1.wav"
                    : "weapons/cbar_hitbod1.wav";
                play_sound_auto({bite_sfx, physics::BspCollisionWorld::goldsrc_to_yup(pr.pos_g), true, 0.75f, 1.35f});
            }

            const Vec3 next_g{
                pr.pos_g.x + pr.vel_g.x * dt,
                pr.pos_g.y + pr.vel_g.y * dt,
                pr.pos_g.z + pr.vel_g.z * dt
            };
            if (collision_.valid()) {
                const auto tr = collision_.trace_hull(pr.pos_g, next_g, 0u);
                if (tr.fraction < 1.0f) {
                    pr.pos_g = {
                        tr.end_pos.x + tr.plane_normal.x * 2.5f,
                        tr.end_pos.y + tr.plane_normal.y * 2.5f,
                        tr.end_pos.z + tr.plane_normal.z * 2.5f
                    };
                    if (tr.plane_normal.z > 0.55f) {
                        if (pr.aux_timer <= 0.0f) {
                            Vec3 hdir{pr.vel_g.x, pr.vel_g.y, 0.0f};
                            if (found_target) {
                                hdir = {best_target_g.x - pr.pos_g.x, best_target_g.y - pr.pos_g.y, 0.0f};
                            }
                            const f32 hl = std::sqrt(hdir.x * hdir.x + hdir.y * hdir.y);
                            if (hl > 1e-3f) {
                                hdir.x /= hl;
                                hdir.y /= hl;
                            } else {
                                hdir = {1.0f, 0.0f, 0.0f};
                            }
                            pr.vel_g = {hdir.x * 270.0f, hdir.y * 270.0f, 205.0f};
                            pr.aux_timer = 0.34f;
                            if (ensure_sound_loaded("squeek/sqk_hunt2.wav")) {
                                play_sound_auto({"squeek/sqk_hunt2.wav", physics::BspCollisionWorld::goldsrc_to_yup(pr.pos_g), true, 0.55f, 1.15f});
                            }
                        } else {
                            pr.vel_g.z = 0.0f;
                            pr.vel_g.x *= 0.85f;
                            pr.vel_g.y *= 0.85f;
                        }
                    } else {
                        const f32 vn = pr.vel_g.x * tr.plane_normal.x + pr.vel_g.y * tr.plane_normal.y + pr.vel_g.z * tr.plane_normal.z;
                        pr.vel_g.x -= 1.8f * vn * tr.plane_normal.x;
                        pr.vel_g.y -= 1.8f * vn * tr.plane_normal.y;
                        pr.vel_g.z -= 1.2f * vn * tr.plane_normal.z;
                    }
                } else {
                    pr.pos_g = next_g;
                }
            } else {
                pr.pos_g = next_g;
            }

            if (pr.fuse <= 0.0f) {
                spawn_debris_chunks(pr.pos_g, 18.0f, 0.45f, 0.95f, 0.18f, 10);
                const std::string pop_sfx = ensure_sound_loaded("squeek/sqk_blast1.wav")
                    ? "squeek/sqk_blast1.wav"
                    : "weapons/cbar_hitbod1.wav";
                play_sound_auto({pop_sfx, physics::BspCollisionWorld::goldsrc_to_yup(pr.pos_g), true, 0.80f, 1.20f});
                for (const auto& npc : world_sim_.npcs()) {
                    if (!npc.alive) continue;
                    const f32 d = math::length(math::sub(npc.origin_goldsrc, pr.pos_g));
                    if (d < pr.splash_radius) {
                        (void)world_sim_.damage_npc(npc.id, 18.0f * (1.0f - d / pr.splash_radius));
                    }
                }
                if (!cs_match_.bots().empty()) {
                    world::CsMatchEvents bev{};
                    for (const auto& bot : cs_match_.bots()) {
                        if (!bot.alive) continue;
                        const f32 d = math::length(math::sub(bot.pos_g, pr.pos_g));
                        if (d < pr.splash_radius) {
                            const bool killed = cs_match_.damage_bot(
                                bot.id, 18.0f * (1.0f - d / pr.splash_radius), false,
                                console_.get_string("name", "Player"), "Snark", bev, 0.75f,
                                cs_player_team_, &collision_, "weapon_snark", 0, pr.pos_g, formats::kHitGroupChest
                            );
                            if (killed) {
                                ++local_cs_kills_;
                                ++local_kill_streak_;
                            }
                        }
                    }
                    apply_cs_match_events(bev);
                }
            } else {
                projectiles_[write++] = pr;
            }
            continue;
        }

        // 3. Flying Projectiles (Hornet, M203, Hand Grenade, Satchel, Crossbow Bolt, Guided RPG)
        if (pr.kind == world::ProjectileKind::Hornet) {
            const f32 spd = std::max(320.0f, math::length(pr.vel_g));
            Vec3 dir = math::normalize(pr.vel_g);
            if (pr.homing) {
                bool locked = false;
                Vec3 best_dir{};
                f32 best_score = -1.0f;
                auto consider_target = [&](Vec3 tp) {
                    const Vec3 to = math::sub(tp, pr.pos_g);
                    const f32 dist = math::length(to);
                    if (dist < 4.0f || dist > 900.0f) return;
                    const Vec3 nd{to.x / dist, to.y / dist, to.z / dist};
                    const f32 c = math::dot(dir, nd);
                    if (c < 0.42f || !has_clear_los(pr.pos_g, tp)) return;
                    const f32 score = c / (1.0f + dist * 0.002f);
                    if (score > best_score) {
                        best_score = score;
                        best_dir = nd;
                        locked = true;
                    }
                };
                for (const auto& npc : world_sim_.npcs()) {
                    if (!npc.alive || !npc.visible || npc.invulnerable) continue;
                    consider_target({npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.55f});
                }
                for (const auto& bot : cs_match_.bots()) {
                    if (!bot.alive) continue;
                    if (is_cs_mode && !allow_ff && bot.team == cs_player_team_) continue;
                    consider_target({bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + 12.0f});
                }
                if (locked) {
                    const f32 steer = std::min(1.0f, dt * 6.2f);
                    dir = math::normalize({
                        dir.x + (best_dir.x - dir.x) * steer,
                        dir.y + (best_dir.y - dir.y) * steer,
                        dir.z + (best_dir.z - dir.z) * steer
                    });
                }
            }
            pr.vel_g = {dir.x * spd, dir.y * spd, dir.z * spd};
        } else if (pr.kind == world::ProjectileKind::Mp5Grenade) {
            pr.vel_g.z -= 800.0f * dt;
        } else if (pr.kind == world::ProjectileKind::HandGrenade ||
                   pr.kind == world::ProjectileKind::SatchelCharge) {
            pr.vel_g.z -= 600.0f * dt;
        } else if (pr.kind == world::ProjectileKind::CrossbowBolt) {
            pr.vel_g.z -= 120.0f * dt;
        } else if (pr.kind == world::ProjectileKind::RpgRocket) {
            const f32 cur_spd = std::sqrt(pr.vel_g.x * pr.vel_g.x + pr.vel_g.y * pr.vel_g.y + pr.vel_g.z * pr.vel_g.z);
            Vec3 dir = (cur_spd > 1e-3f) ? Vec3{pr.vel_g.x / cur_spd, pr.vel_g.y / cur_spd, pr.vel_g.z / cur_spd} : look_dir_goldsrc;
            const f32 spd = std::min(1200.0f, cur_spd + 1400.0f * dt);
            if (rpg_laser_dot_visible_ && pr.age > 0.12f) {
                Vec3 to{laser_target_g.x - pr.pos_g.x, laser_target_g.y - pr.pos_g.y, laser_target_g.z - pr.pos_g.z};
                const f32 td = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
                if (td > 8.0f) {
                    to = {to.x / td, to.y / td, to.z / td};
                    const f32 steer = std::min(1.0f, dt * 5.5f);
                    dir = {dir.x + (to.x - dir.x) * steer, dir.y + (to.y - dir.y) * steer, dir.z + (to.z - dir.z) * steer};
                    const f32 dl = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
                    if (dl > 1e-4f) dir = {dir.x / dl, dir.y / dl, dir.z / dl};
                }
            }
            pr.vel_g = {dir.x * spd, dir.y * spd, dir.z * spd};
            if (sparks_.size() < 240u) {
                SparkParticle ex{};
                ex.pos_yup = physics::BspCollisionWorld::goldsrc_to_yup({
                    pr.pos_g.x - dir.x * 14.0f,
                    pr.pos_g.y - dir.y * 14.0f,
                    pr.pos_g.z - dir.z * 14.0f
                });
                ex.vel_yup = {0.0f, 18.0f, 0.0f};
                ex.life = 0.24f;
                ex.max_life = 0.24f;
                sparks_.push_back(ex);
            }
        }

        const Vec3 next_g{
            pr.pos_g.x + pr.vel_g.x * dt,
            pr.pos_g.y + pr.vel_g.y * dt,
            pr.pos_g.z + pr.vel_g.z * dt
        };

        const auto tr = collision_.trace_hull(pr.pos_g, next_g, 0u);
        f32 npc_frac = 1.0f;
        Vec3 npc_hit_pos{};
        const i32 hit_npc = world_sim_.raycast_npc(pr.pos_g, next_g, npc_frac, npc_hit_pos);
        const world::CsRaycastHit bot_hit = !cs_match_.bots().empty()
            ? cs_match_.raycast_hit_bot_or_hostage(pr.pos_g, next_g, cs_player_team_, allow_ff)
            : world::CsRaycastHit{};

        bool dead = false;
        if (bot_hit.hit && !bot_hit.is_hostage && bot_hit.fraction <= tr.fraction &&
            (hit_npc < 0 || bot_hit.fraction <= npc_frac)) {
            if (pr.kind == world::ProjectileKind::Hornet || pr.kind == world::ProjectileKind::CrossbowBolt) {
                const bool is_hornet = (pr.kind == world::ProjectileKind::Hornet);
                world::CsMatchEvents bev{};
                const bool killed = cs_match_.damage_bot(
                    bot_hit.target_id, pr.damage * (is_hornet ? 1.0f : bot_hit.damage_multiplier),
                    !is_hornet && bot_hit.headshot,
                    console_.get_string("name", "Player"),
                    is_hornet ? "Hivehand" : "Crossbow",
                    bev, 0.75f, cs_player_team_, &collision_,
                    is_hornet ? "weapon_hornetgun" : "weapon_crossbow",
                    0, pr.pos_g, bot_hit.hitgroup
                );
                if (killed) {
                    ++local_cs_kills_;
                    ++local_kill_streak_;
                }
                apply_cs_match_events(bev);
                spawn_blood_fx(bot_hit.hit_pos_g, pr.vel_g, !is_hornet && bot_hit.headshot, killed);
                const std::string hsfx = is_hornet
                    ? (ensure_sound_loaded("hornet/ag_hornethit1.wav") ? "hornet/ag_hornethit1.wav" : "weapons/cbar_hitbod1.wav")
                    : "weapons/xbow_hitbod1.wav";
                play_sound_auto({hsfx, physics::BspCollisionWorld::goldsrc_to_yup(bot_hit.hit_pos_g), true, 0.82f, 1.0f});
                dead = true;
            } else if (pr.kind == world::ProjectileKind::HandGrenade ||
                       pr.kind == world::ProjectileKind::SatchelCharge) {
                pr.pos_g = bot_hit.hit_pos_g;
                pr.vel_g = {-pr.vel_g.x * 0.35f, -pr.vel_g.y * 0.35f, pr.vel_g.z * 0.35f};
            } else {
                detonate_explosion(bot_hit.hit_pos_g, {0.0f, 0.0f, 1.0f}, pr.damage, pr.splash_radius);
                dead = true;
            }
        } else if (hit_npc >= 0 && npc_frac <= tr.fraction) {
            if (pr.kind == world::ProjectileKind::CrossbowBolt || pr.kind == world::ProjectileKind::Hornet) {
                const bool is_hornet = (pr.kind == world::ProjectileKind::Hornet);
                const bool killed = world_sim_.damage_npc(hit_npc, pr.damage);
                spawn_blood_fx(npc_hit_pos, pr.vel_g, false, killed);
                const std::string hsfx = is_hornet
                    ? (ensure_sound_loaded("hornet/ag_hornethit1.wav") ? "hornet/ag_hornethit1.wav" : "weapons/cbar_hitbod1.wav")
                    : "weapons/xbow_hitbod1.wav";
                play_sound_auto({hsfx, physics::BspCollisionWorld::goldsrc_to_yup(npc_hit_pos), true, 0.85f, 1.0f});
                dead = true;
            } else if (pr.kind == world::ProjectileKind::HandGrenade ||
                       pr.kind == world::ProjectileKind::SatchelCharge) {
                pr.pos_g = npc_hit_pos;
                pr.vel_g = {-pr.vel_g.x * 0.35f, -pr.vel_g.y * 0.35f, pr.vel_g.z * 0.35f};
            } else {
                detonate_explosion(npc_hit_pos, {0.0f, 0.0f, 1.0f}, pr.damage, pr.splash_radius);
                dead = true;
            }
        } else if (tr.fraction < 1.0f) {
            if (pr.kind == world::ProjectileKind::SatchelCharge) {
                pr.pos_g = {
                    tr.end_pos.x + tr.plane_normal.x * 2.0f,
                    tr.end_pos.y + tr.plane_normal.y * 2.0f,
                    tr.end_pos.z + tr.plane_normal.z * 2.0f
                };
                if (tr.plane_normal.z > 0.7f) {
                    pr.vel_g = {0.0f, 0.0f, 0.0f};
                } else {
                    pr.vel_g.x *= 0.25f;
                    pr.vel_g.y *= 0.25f;
                    pr.vel_g.z *= 0.25f;
                }
            } else if (pr.kind == world::ProjectileKind::HandGrenade) {
                pr.pos_g = {
                    tr.end_pos.x + tr.plane_normal.x * 2.0f,
                    tr.end_pos.y + tr.plane_normal.y * 2.0f,
                    tr.end_pos.z + tr.plane_normal.z * 2.0f
                };
                const f32 vn = pr.vel_g.x * tr.plane_normal.x + pr.vel_g.y * tr.plane_normal.y + pr.vel_g.z * tr.plane_normal.z;
                pr.vel_g.x -= 1.55f * vn * tr.plane_normal.x;
                pr.vel_g.y -= 1.55f * vn * tr.plane_normal.y;
                pr.vel_g.z -= 1.55f * vn * tr.plane_normal.z;
                pr.vel_g.x *= 0.72f;
                pr.vel_g.y *= 0.72f;
                pr.vel_g.z *= 0.65f;
                if (std::abs(vn) > 60.0f) {
                    play_sound_auto({"weapons/g_bounce1.wav", physics::BspCollisionWorld::goldsrc_to_yup(pr.pos_g), true, 0.7f, 1.0f});
                }
            } else if (pr.kind == world::ProjectileKind::CrossbowBolt || pr.kind == world::ProjectileKind::Hornet) {
                if (tr.hit_entity_id >= 0) {
                    (void)world_sim_.damage_entity(tr.hit_entity_id, pr.damage);
                }
                spawn_impact_sparks(tr.end_pos, tr.plane_normal, pr.kind == world::ProjectileKind::Hornet ? 4 : 6);
                if (pr.kind == world::ProjectileKind::CrossbowBolt) {
                    spawn_bullet_decal(tr.end_pos, tr.plane_normal);
                    play_sound_auto({"weapons/xbow_hit1.wav", physics::BspCollisionWorld::goldsrc_to_yup(tr.end_pos), true, 0.7f, 1.0f});
                }
                dead = true;
            } else {
                detonate_explosion(tr.end_pos, tr.plane_normal, pr.damage, pr.splash_radius);
                dead = true;
            }
        } else {
            pr.pos_g = next_g;
        }

        if (!dead && pr.fuse <= 0.0f) {
            if (pr.kind == world::ProjectileKind::HandGrenade ||
                pr.kind == world::ProjectileKind::Mp5Grenade ||
                pr.kind == world::ProjectileKind::RpgRocket) {
                detonate_explosion(pr.pos_g, {0.0f, 0.0f, 1.0f}, pr.damage, pr.splash_radius);
            }
            dead = true;
        }

        if (!dead) {
            projectiles_[write++] = pr;
        }
    }
    projectiles_.resize(write);
}

void Engine::step_sparks_and_decals(f32 dt) {
    if (!sparks_.empty()) {
        std::size_t write = 0;
        for (std::size_t i = 0; i < sparks_.size(); ++i) {
            SparkParticle& sp = sparks_[i];
            sp.life -= dt;
            if (sp.life <= 0.0f) continue;
            if (sp.in_water && !collision_.is_in_water(physics::BspCollisionWorld::yup_to_goldsrc(sp.pos_yup))) continue;
            if (!sp.floats) sp.vel_yup.y -= (sp.custom_color ? 560.0f : 420.0f) * dt;
            const Vec3 next_y{
                sp.pos_yup.x + sp.vel_yup.x * dt,
                sp.pos_yup.y + sp.vel_yup.y * dt,
                sp.pos_yup.z + sp.vel_yup.z * dt
            };
            if (sp.custom_color && !sp.floats && collision_.valid()) {
                const Vec3 g0 = physics::BspCollisionWorld::yup_to_goldsrc(sp.pos_yup);
                const Vec3 g1 = physics::BspCollisionWorld::yup_to_goldsrc(next_y);
                const auto tr = collision_.trace_hull(g0, g1, 0u);
                if (!tr.start_solid && !tr.all_solid && tr.fraction < 1.0f) {
                    const Vec3 hit_y = physics::BspCollisionWorld::goldsrc_to_yup(tr.end_pos);
                    const Vec3 n_y = physics::BspCollisionWorld::goldsrc_to_yup(tr.plane_normal);
                    const f32 vn = sp.vel_yup.x * n_y.x + sp.vel_yup.y * n_y.y + sp.vel_yup.z * n_y.z;
                    if (vn < 0.0f) {
                        sp.vel_yup.x = (sp.vel_yup.x - 1.42f * vn * n_y.x) * 0.72f;
                        sp.vel_yup.y = (sp.vel_yup.y - 1.42f * vn * n_y.y) * 0.72f;
                        sp.vel_yup.z = (sp.vel_yup.z - 1.42f * vn * n_y.z) * 0.72f;
                    }
                    sp.pos_yup = {hit_y.x + n_y.x * 0.8f, hit_y.y + n_y.y * 0.8f, hit_y.z + n_y.z * 0.8f};
                } else {
                    sp.pos_yup = next_y;
                }
            } else {
                sp.pos_yup = next_y;
            }
            sparks_[write++] = sp;
        }
        sparks_.resize(write);
    }

    if (device_) {
        scratch_spark_verts_.clear();
        if (!sparks_.empty()) {
            scratch_spark_verts_.reserve(sparks_.size() * 6u);
            for (const auto& sp : sparks_) {
                const f32 frac = std::clamp(sp.life / std::max(sp.max_life, 1e-3f), 0.0f, 1.0f);
                const f32 sz = sp.custom_color ? (sp.base_size * (0.55f + 0.45f * frac)) : (2.2f + 2.0f * frac);
                const f32 r = sp.custom_color ? sp.r : 1.0f;
                const f32 g = sp.custom_color ? sp.g : (0.55f + 0.40f * frac);
                const f32 b = sp.custom_color ? sp.b : (0.15f + 0.35f * frac);
                const f32 a = sp.custom_color ? std::clamp(frac * 1.35f, 0.0f, 1.0f) : frac;
                const rhi::SpriteVertexData c0{{sp.pos_yup.x, sp.pos_yup.y, sp.pos_yup.z}, {-sz, -sz}, {0.0f, 1.0f}, {r, g, b, a}};
                const rhi::SpriteVertexData c1{{sp.pos_yup.x, sp.pos_yup.y, sp.pos_yup.z}, { sz, -sz}, {1.0f, 1.0f}, {r, g, b, a}};
                const rhi::SpriteVertexData c2{{sp.pos_yup.x, sp.pos_yup.y, sp.pos_yup.z}, { sz,  sz}, {1.0f, 0.0f}, {r, g, b, a}};
                const rhi::SpriteVertexData c3{{sp.pos_yup.x, sp.pos_yup.y, sp.pos_yup.z}, {-sz,  sz}, {0.0f, 0.0f}, {r, g, b, a}};
                scratch_spark_verts_.push_back(c0);
                scratch_spark_verts_.push_back(c1);
                scratch_spark_verts_.push_back(c2);
                scratch_spark_verts_.push_back(c0);
                scratch_spark_verts_.push_back(c2);
                scratch_spark_verts_.push_back(c3);
            }
        }
        auto emit_sprite = [&](Vec3 pos_y, f32 sz, f32 r, f32 g, f32 b, f32 a) {
            const rhi::SpriteVertexData c0{{pos_y.x, pos_y.y, pos_y.z}, {-sz, -sz}, {0.0f, 1.0f}, {r, g, b, a}};
            const rhi::SpriteVertexData c1{{pos_y.x, pos_y.y, pos_y.z}, { sz, -sz}, {1.0f, 1.0f}, {r, g, b, a}};
            const rhi::SpriteVertexData c2{{pos_y.x, pos_y.y, pos_y.z}, { sz,  sz}, {1.0f, 0.0f}, {r, g, b, a}};
            const rhi::SpriteVertexData c3{{pos_y.x, pos_y.y, pos_y.z}, {-sz,  sz}, {0.0f, 0.0f}, {r, g, b, a}};
            scratch_spark_verts_.push_back(c0); scratch_spark_verts_.push_back(c1); scratch_spark_verts_.push_back(c2);
            scratch_spark_verts_.push_back(c0); scratch_spark_verts_.push_back(c2); scratch_spark_verts_.push_back(c3);
        };
        const Vec3 cam_eye_y = (ai_studio_open_ && ai_studio_cam_active_)
            ? ai_studio_cam_eye_yup_
            : (spec_cam_active_ ? spec_cam_eye_yup_ : player_.eye_position_yup());

        for (const auto& pr : projectiles_) {
            if (pr.kind == world::ProjectileKind::RpgRocket) {
                const Vec3 py = physics::BspCollisionWorld::goldsrc_to_yup(pr.pos_g);
                emit_sprite(py, 9.5f, 1.0f, 0.68f, 0.22f, 0.92f);
            } else if (pr.kind == world::ProjectileKind::Hornet) {
                const Vec3 py = physics::BspCollisionWorld::goldsrc_to_yup(pr.pos_g);
                emit_sprite(py, 3.6f, 1.0f, pr.homing ? 0.68f : 0.35f, 0.12f, 0.88f);
            } else if (pr.kind == world::ProjectileKind::Tripmine && pr.armed) {
                const Vec3 beam_start_g{
                    pr.pos_g.x + pr.wall_normal_g.x * 3.0f,
                    pr.pos_g.y + pr.wall_normal_g.y * 3.0f,
                    pr.pos_g.z + pr.wall_normal_g.z * 3.0f
                };
                const Vec3 max_end_g{
                    beam_start_g.x + pr.wall_normal_g.x * 2048.0f,
                    beam_start_g.y + pr.wall_normal_g.y * 2048.0f,
                    beam_start_g.z + pr.wall_normal_g.z * 2048.0f
                };
                const Vec3 beam_end_g = collision_.valid()
                    ? collision_.trace_hull(beam_start_g, max_end_g, 0u).end_pos
                    : max_end_g;
                append_beam_ribbon_quads(
                    scratch_spark_verts_,
                    physics::BspCollisionWorld::goldsrc_to_yup(beam_start_g),
                    physics::BspCollisionWorld::goldsrc_to_yup(beam_end_g),
                    cam_eye_y,
                    1.35f,
                    0.08f, 0.88f, 0.96f, 0.82f
                );
            }
        }
        if (!explosions_.empty()) {
            std::size_t ew = 0;
            for (std::size_t i = 0; i < explosions_.size(); ++i) {
                ActiveExplosion ex = explosions_[i];
                ex.age += dt;
                if (ex.age >= ex.duration) continue;
                const f32 t = std::clamp(ex.age / std::max(ex.duration, 1e-3f), 0.0f, 1.0f);
                const f32 expand = std::sqrt(t);
                const f32 base_r = ex.max_radius * (0.28f + 0.72f * expand);
                const f32 fade = std::clamp(1.0f - t, 0.0f, 1.0f);
                const f32 core_a = std::clamp(1.0f - t * 1.45f, 0.0f, 1.0f);
                if (core_a > 0.02f) {
                    emit_sprite({ex.pos_yup.x, ex.pos_yup.y + base_r * 0.18f, ex.pos_yup.z},
                                base_r * 0.55f, 1.0f, 0.96f, 0.82f, core_a);
                }
                const int lobes = ex.is_c4 ? 14 : 9;
                for (int k = 0; k < lobes; ++k) {
                    const f32 ang = (static_cast<f32>(k) / static_cast<f32>(lobes)) * (2.0f * math::kPi) + t * 0.6f;
                    const f32 ring_r = base_r * (0.35f + 0.38f * static_cast<f32>(k % 3) * 0.5f);
                    const f32 lift = base_r * (0.15f + 0.48f * t) + static_cast<f32>(k % 3) * (ex.is_c4 ? 18.0f : 9.0f);
                    const Vec3 lp{
                        ex.pos_yup.x + std::cos(ang) * ring_r,
                        ex.pos_yup.y + lift,
                        ex.pos_yup.z + std::sin(ang) * ring_r
                    };
                    if (t < 0.58f) {
                        const f32 fa = std::clamp(1.0f - t / 0.58f, 0.0f, 1.0f);
                        emit_sprite(lp, base_r * 0.46f, 1.0f, 0.45f + 0.35f * fa, 0.08f, fa * 0.92f);
                    }
                    emit_sprite({lp.x, lp.y + base_r * 0.25f * t, lp.z},
                                base_r * 0.52f, 0.38f * fade + 0.16f, 0.26f * fade + 0.14f, 0.16f, fade * 0.55f);
                }
                explosions_[ew++] = ex;
            }
            explosions_.resize(ew);
        }
        for (const auto& g : cs_match_.grenades()) {
            if (g.detonated && g.kind == world::CsGrenade::Kind::Smoke && g.smoke_life_s > 0.0f) {
                const Vec3 gy = physics::BspCollisionWorld::goldsrc_to_yup(g.pos_g);
                const f32 life_fade = std::clamp(g.smoke_life_s / 3.0f, 0.0f, 1.0f);
                const f32 grow = std::clamp((world::CsMatchSystem::kSmokeLifeS - g.smoke_life_s) / 1.2f, 0.25f, 1.0f);
                constexpr int kPuffs = 10;
                for (int k = 0; k < kPuffs; ++k) {
                    const f32 ang = (static_cast<f32>(k) / static_cast<f32>(kPuffs)) * (2.0f * math::kPi);
                    const f32 rad = (k == 0 ? 0.0f : (38.0f + 22.0f * static_cast<f32>(k % 3))) * grow;
                    const f32 hy = (28.0f + 24.0f * static_cast<f32>(k % 3)) * grow;
                    emit_sprite({gy.x + std::cos(ang) * rad, gy.y + hy, gy.z + std::sin(ang) * rad},
                                68.0f * grow, 0.72f, 0.74f, 0.76f, 0.38f * life_fade);
                }
            }
        }
        if (cs_match_.c4_planted()) {
            const bool blink = (std::fmod(last_frame_time_ * 3.5f, 1.0f) < 0.35f);
            if (blink) {
                const Vec3 c4_y = physics::BspCollisionWorld::goldsrc_to_yup(cs_match_.c4_pos_g());
                emit_sprite({c4_y.x, c4_y.y + 6.0f, c4_y.z}, 5.5f, 1.0f, 0.10f, 0.08f, 0.95f);
            }
        }
        if (rpg_laser_dot_visible_) {
            emit_sprite(rpg_laser_dot_yup_, 4.2f, 1.0f, 0.08f, 0.05f, 0.98f);
        }
        if (!beam_trails_.empty()) {
            std::size_t bw = 0;
            for (std::size_t i = 0; i < beam_trails_.size(); ++i) {
                BeamTrail bt = beam_trails_[i];
                bt.life -= dt;
                if (bt.life <= 0.0f) continue;
                const f32 frac = std::clamp(bt.life / std::max(bt.max_life, 1e-3f), 0.0f, 1.0f);
                const bool is_energy = (bt.b > 0.65f && bt.r < 0.65f);
                append_beam_ribbon_quads(
                    scratch_spark_verts_,
                    bt.start_yup,
                    bt.end_yup,
                    cam_eye_y,
                    2.6f + 2.2f * frac,
                    bt.r,
                    bt.g,
                    bt.b,
                    frac,
                    last_frame_time_,
                    is_energy ? 2.4f : 0.0f
                );
                beam_trails_[bw++] = bt;
            }
            beam_trails_.resize(bw);
        }
        const int bot_dbg_mode = static_cast<int>(console_.get_float("bot_debug", 0.0f));
        const bool draw_paths = (bot_dbg_mode > 0) || (ai_studio_open_ && ai_studio_show_paths_);
        const bool draw_nav = (bot_dbg_mode >= 2) || (ai_studio_open_ && ai_studio_show_nav_);
        const bool draw_pickups = ai_studio_open_ && ai_studio_show_pickups_;
        const i32 studio_sel_id = (ai_studio_open_ && ai_studio_bot_idx_ >= 0 &&
                                   ai_studio_bot_idx_ < static_cast<int>(cs_match_.bots().size()))
            ? cs_match_.bots()[static_cast<std::size_t>(ai_studio_bot_idx_)].id
            : -1;

        if (draw_paths && !cs_match_.bots().empty()) {
            const bool is_cs_dbg = (mod_manifest_.kind == formats::ModKind::CounterStrike) && !cs_match_.is_deathmatch_mode();
            for (const auto& b : cs_match_.bots()) {
                if (!b.alive) continue;
                const bool is_sel = (studio_sel_id >= 0 && b.id == studio_sel_id);
                const f32 ffa_r = ((b.id & 1) == 0) ? 0.96f : 0.20f;
                const f32 ffa_g = ((b.id & 1) == 0) ? 0.62f : 0.90f;
                const f32 ffa_b = ((b.id & 1) == 0) ? 0.14f : 0.72f;
                const f32 tr = is_sel ? 1.0f : (is_cs_dbg ? ((b.team == world::kCsTeamT) ? 1.0f : 0.25f) : ffa_r);
                const f32 tg = is_sel ? 0.86f : (is_cs_dbg ? ((b.team == world::kCsTeamT) ? 0.35f : 0.75f) : ffa_g);
                const f32 tb = is_sel ? 0.16f : (is_cs_dbg ? ((b.team == world::kCsTeamT) ? 0.20f : 1.0f) : ffa_b);
                {
                    const bool is_stuck = (b.stuck_timer > 0.35f);
                    const bool is_coalition = cs_match_.is_bounty_coalition_active() &&
                                              cs_match_.ai_squad(0u).bounty().target_entity_id != b.id;
                    const f32 br = is_sel ? 1.0f : (b.cached_enemy_visible ? 1.0f : (is_stuck ? 1.0f : (is_coalition ? 1.0f : tr)));
                    const f32 bg = is_sel ? 0.92f : (b.cached_enemy_visible ? 0.15f : (is_stuck ? 0.50f : (is_coalition ? 0.85f : tg)));
                    const f32 bb = is_sel ? 0.20f : (b.cached_enemy_visible ? 0.15f : (is_stuck ? 0.05f : (is_coalition ? 0.10f : tb)));
                    const Vec3 head_y = physics::BspCollisionWorld::goldsrc_to_yup({b.pos_g.x, b.pos_g.y, b.pos_g.z + (b.crouching ? 44.0f : 78.0f)});
                    emit_sprite(head_y, (is_sel || is_stuck) ? 6.4f : 4.8f, br, bg, bb, 0.95f);
                }
                if (is_sel) {
                    const f32 eye_z = b.pos_g.z + (b.crouching ? 12.0f : 28.0f);
                    const f32 cy = std::cos(b.yaw_rad);
                    const f32 sy = std::sin(b.yaw_rad);
                    for (f32 dist : {64.0f, 128.0f, 192.0f, 256.0f}) {
                        const Vec3 ray_y = physics::BspCollisionWorld::goldsrc_to_yup({
                            b.pos_g.x + cy * dist, b.pos_g.y + sy * dist, eye_z
                        });
                        emit_sprite(ray_y, 2.2f, 1.0f, 0.92f, 0.24f, 0.78f);
                    }
                }
                for (std::size_t pi = b.nav_path_idx; pi < b.nav_path.size(); ++pi) {
                    const Vec3 wp_g = b.nav_path[pi];
                    const Vec3 wp_y = physics::BspCollisionWorld::goldsrc_to_yup({wp_g.x, wp_g.y, wp_g.z + 16.0f});
                    emit_sprite(wp_y, is_sel ? 4.4f : 3.8f, tr, tg, tb, 0.88f);
                    if (pi + 1u < b.nav_path.size()) {
                        const Vec3 nxt_g = b.nav_path[pi + 1u];
                        for (f32 frac : {0.25f, 0.50f, 0.75f}) {
                            const Vec3 mid_y = physics::BspCollisionWorld::goldsrc_to_yup({
                                wp_g.x + (nxt_g.x - wp_g.x) * frac,
                                wp_g.y + (nxt_g.y - wp_g.y) * frac,
                                wp_g.z + (nxt_g.z - wp_g.z) * frac + 16.0f
                            });
                            emit_sprite(mid_y, is_sel ? 2.6f : 2.0f, tr, tg, tb, 0.62f);
                        }
                    }
                }
                if (b.cached_enemy_visible || b.investigate_timer > 0.0f) {
                    const Vec3 mk_g = b.cached_enemy_visible ? b.cached_enemy_pos_g : b.investigate_pos_g;
                    const Vec3 mk_y = physics::BspCollisionWorld::goldsrc_to_yup({mk_g.x, mk_g.y, mk_g.z + 40.0f});
                    emit_sprite(mk_y, 5.2f, 1.0f, 0.88f, 0.15f, 0.92f);
                }
            }
        }
        if (draw_pickups) {
            for (const auto& pk : world_sim_.pickups()) {
                if (pk.respawn_timer > 0.0f) continue;
                const bool is_wep = (pk.kind == world::PickupKind::Weapon || pk.kind == world::PickupKind::Ammo || pk.kind == world::PickupKind::Mp5GrenadeAmmo);
                const Vec3 pk_y = physics::BspCollisionWorld::goldsrc_to_yup({pk.origin_goldsrc.x, pk.origin_goldsrc.y, pk.origin_goldsrc.z + 24.0f});
                emit_sprite(pk_y, is_wep ? 4.2f : 3.6f, is_wep ? 0.24f : 0.30f, is_wep ? 0.96f : 0.68f, is_wep ? 0.42f : 1.0f, 0.85f);
            }
        }
        if (draw_nav && !cs_match_.ai_nav_graph().empty()) {
            std::vector<ai::NavDebugEdge> nav_edges;
            const Vec3 cam_g = ai_studio_cam_active_
                ? physics::BspCollisionWorld::yup_to_goldsrc(ai_studio_cam_eye_yup_)
                : player_.origin_goldsrc();
            cs_match_.ai_nav_graph().collect_debug_edges(cam_g, 768.0f, nav_edges);
            const std::size_t max_draw = std::min<std::size_t>(nav_edges.size(), 180u);
            for (std::size_t ei = 0; ei < max_draw; ++ei) {
                const auto& e = nav_edges[ei];
                const f32 dng = std::clamp(e.max_danger * 0.5f, 0.0f, 1.0f);
                const bool is_crouch = ((e.flags & ai::NavEdgeFlags::kCrouch) != 0u);
                const bool is_ladder = ((e.flags & ai::NavEdgeFlags::kLadder) != 0u);
                const bool is_jump = ((e.flags & (ai::NavEdgeFlags::kJump | ai::NavEdgeFlags::kCrouchJump)) != 0u);
                f32 r = 0.15f + 0.85f * dng;
                f32 g = 0.85f * (1.0f - dng);
                f32 b = 0.90f * (1.0f - dng);
                if (is_crouch) { r = 0.98f; g = 0.90f; b = 0.20f; }
                else if (is_ladder) { r = 0.95f; g = 0.28f; b = 0.95f; }
                else if (is_jump) { r = 0.25f; g = 0.95f; b = 0.35f; }
                const Vec3 mid_y = physics::BspCollisionWorld::goldsrc_to_yup({
                    0.5f * (e.a_g.x + e.b_g.x),
                    0.5f * (e.a_g.y + e.b_g.y),
                    0.5f * (e.a_g.z + e.b_g.z) + 8.0f
                });
                emit_sprite(mid_y, is_crouch ? 3.0f : 2.4f, r, g, b, 0.78f);
            }
        }
        append_bot_hitbox_debug_ribbons(cam_eye_y);
        device_->update_dynamic_sprites(scratch_spark_verts_);

        if (decals_dirty_) {
            scratch_decal_verts_.clear();
            scratch_decal_verts_.reserve(bullet_decals_.size() * 6u);
            for (const auto& q : bullet_decals_) {
                scratch_decal_verts_.insert(scratch_decal_verts_.end(), q.begin(), q.end());
            }
            device_->update_decals(scratch_decal_verts_);
            decals_dirty_ = false;
        }
    }
}

void Engine::trigger_screen_flash(f32 r, f32 g, f32 b, f32 a) noexcept {
    flash_rgba_[0] = r;
    flash_rgba_[1] = g;
    flash_rgba_[2] = b;
    flash_rgba_[3] = std::max(flash_rgba_[3], a);
}

void Engine::apply_damage(f32 amount, bool bypass_armor) {
    if (!std::isfinite(amount) || amount <= 0.0f || god_mode_ || player_dead_) {
        return;
    }
    if (!std::isfinite(health_f_)) health_f_ = 100.0f;
    if (!std::isfinite(suit_f_)) suit_f_ = 0.0f;

    f32 hp_loss = amount;
    if (!bypass_armor && suit_f_ > 0.0f) {
        const f32 desired_absorb = amount * 0.80f;
        const f32 max_absorb = suit_f_ * 2.0f;
        const f32 absorbed = std::min(desired_absorb, max_absorb);
        suit_f_ = std::max(0.0f, suit_f_ - absorbed * 0.5f);
        hp_loss = amount - absorbed;
    }

    health_f_ = std::max(0.0f, health_f_ - hp_loss);
    hud_health_ = static_cast<int>(std::ceil(health_f_));
    hud_suit_ = static_cast<int>(std::ceil(suit_f_));
    if (net_server_.is_running() && net_client_.is_connected()) {
        net_server_.apply_external_damage(net_client_.local_slot(), hp_loss);
    }
    trigger_screen_flash(0.92f, 0.08f, 0.06f, std::clamp(amount / 65.0f, 0.22f, 0.65f));
    play_sound_auto({"player/pl_pain2.wav", {}, false, 0.78f, 1.0f});

    if (health_f_ <= 0.0f) {
        player_dead_ = true;
        buy_menu_open_ = false;
        flashlight_on_ = false;
        hud_health_ = 0;
        stop_weapon_loop_sounds(false);
        weapons_.cancel_active_actions();
        if (mod_manifest_.kind == formats::ModKind::CounterStrike || cs_match_.is_deathmatch_mode()) {
            ++local_cs_deaths_;
        }
        local_kill_streak_ = 0;
        drop_cs_death_gear();
        console_.print("Player died — press Jump or Fire to respawn.");
    }
}

u8 Engine::active_net_weapon_code() const noexcept {
    if (!mod_arsenal_.is_active()) {
        return static_cast<u8>(weapons_.active_weapon());
    }
    const auto* d = mod_arsenal_.active_def();
    if (!d) return 15u;
    return net::net_weapon_id_from_classname(d->classname, true);
}

world::WeaponId Engine::active_net_weapon_id() const noexcept {
    if (!mod_arsenal_.is_active()) {
        return weapons_.active_weapon();
    }
    const auto* d = mod_arsenal_.active_def();
    if (!d) return world::WeaponId::Handgun9mm;
    const std::string& cls = d->classname;
    if (cls == "weapon_c4") {
        return world::WeaponId::Satchel;
    }
    if (cls == "weapon_knife" || cls == "weapon_shield") {
        return world::WeaponId::Crowbar;
    }
    if (cls == "weapon_hegrenade" || cls == "weapon_flashbang" || cls == "weapon_smokegrenade") {
        return world::WeaponId::HandGrenade;
    }
    if (cls == "weapon_m3" || cls == "weapon_xm1014") {
        return world::WeaponId::Shotgun;
    }
    if (cls == "weapon_awp" || cls == "weapon_scout" || cls == "weapon_g3sg1" || cls == "weapon_sg550") {
        return world::WeaponId::Crossbow;
    }
    if (cls == "weapon_deagle") {
        return world::WeaponId::Magnum357;
    }
    if (d->automatic) {
        return world::WeaponId::Mp5;
    }
    return world::WeaponId::Handgun9mm;
}

void Engine::apply_cs_damage(f32 amount, f32 armor_penetration, bool headshot, i32 hitgroup) {
    if (!std::isfinite(amount) || amount <= 0.0f || god_mode_ || player_dead_) return;
    if (!std::isfinite(health_f_)) health_f_ = 100.0f;
    if (!std::isfinite(suit_f_)) suit_f_ = 0.0f;
    f32 hp_loss = amount;
    // CS 1.6 rule: Kevlar protects chest/stomach/arms (and head only with helmet), never legs!
    const bool is_leg_hit = (hitgroup == formats::kHitGroupLeftLeg || hitgroup == formats::kHitGroupRightLeg);
    const bool armored = (suit_f_ > 0.0f) && !is_leg_hit && (!headshot || cs_has_helmet_);
    if (armored) {
        const f32 ratio = std::clamp(armor_penetration, 0.45f, 1.0f);
        const f32 desired_hp = amount * ratio;
        const f32 desired_armor = (amount - desired_hp) * 0.5f;
        if (desired_armor <= suit_f_) {
            suit_f_ -= desired_armor;
            hp_loss = desired_hp;
        } else {
            const f32 absorbed = suit_f_ * 2.0f;
            suit_f_ = 0.0f;
            hp_loss = std::max(0.0f, amount - absorbed);
        }
    }
    health_f_ = std::max(0.0f, health_f_ - hp_loss);
    hud_health_ = static_cast<int>(std::ceil(health_f_));
    hud_suit_ = static_cast<int>(std::ceil(suit_f_));
    if (net_server_.is_running() && net_client_.is_connected()) {
        net_server_.apply_external_damage(net_client_.local_slot(), hp_loss);
    }
    trigger_screen_flash(0.92f, 0.08f, 0.06f, std::clamp(amount / 65.0f, 0.22f, 0.65f));
    play_sound_auto({"player/pl_pain2.wav", {}, false, 0.78f, 1.0f});
    if (health_f_ <= 0.0f) {
        player_dead_ = true;
        buy_menu_open_ = false;
        flashlight_on_ = false;
        hud_health_ = 0;
        stop_weapon_loop_sounds(false);
        weapons_.cancel_active_actions();
        ++local_cs_deaths_;
        local_kill_streak_ = 0;
        drop_cs_death_gear();
    }
}

void Engine::drop_cs_death_gear() {
    if (mod_manifest_.kind != formats::ModKind::CounterStrike || cs_match_.is_deathmatch_mode()) return;
    const Vec3 p_g = player_.origin_goldsrc();
    if (cs_has_defuse_kit_) {
        cs_match_.drop_weapon(
            "item_thighpack", "Defuse Kit", "models/w_thighpack.mdl",
            {p_g.x + 14.0f, p_g.y - 10.0f, p_g.z - 16.0f},
            0, 0, false, 0.45f, &collision_, false, false, true
        );
        cs_has_defuse_kit_ = false;
    }
    if (!mod_arsenal_.is_active()) return;

    const world::DynamicWeaponDef* best_gun = nullptr;
    const world::ModWeaponSlotState* best_slot = nullptr;
    for (u32 idx : mod_arsenal_.owned_weapons()) {
        const auto& def = mod_arsenal_.catalog()[idx];
        if (def.classname == "weapon_c4") {
            cs_match_.drop_weapon(
                "weapon_c4", def.display_name, def.worldmodel_path,
                {p_g.x - 12.0f, p_g.y + 10.0f, p_g.z - 16.0f},
                1, 0, true, 0.45f, &collision_
            );
            cs_match_.set_player_has_c4(false);
        } else if ((def.hud_slot == 1u || def.hud_slot == 2u) &&
                   (best_gun == nullptr || def.hud_slot < best_gun->hud_slot)) {
            best_gun = &def;
            best_slot = mod_arsenal_.slot_state(idx);
        }
    }
    // Like CS 1.6, leave the best gun (primary, else pistol) on the floor (#111). Online matches are
    // server-authoritative, so a local-only gun would be a ghost pickup there.
    if (best_gun != nullptr && best_slot != nullptr && !net_client_.is_connected()) {
        cs_match_.drop_weapon(
            best_gun->classname, best_gun->display_name, best_gun->worldmodel_path,
            {p_g.x, p_g.y, p_g.z - 16.0f},
            best_slot->clip, best_slot->reserve, false, 0.45f, &collision_,
            best_slot->silenced, best_slot->burst_mode, false
        );
    }
}

void Engine::respawn_player() {
    if (device_) {
        device_->request_temporal_reset();
    }
    rt_has_prev_camera_ = false;
    if (mod_manifest_.kind == formats::ModKind::CounterStrike) {
        reset_cs_round_spawn(false);
        play_sound_auto({"items/suitchargeok1.wav", {}, false, 0.7f, 1.0f});
        return;
    }
    player_dead_ = false;
    health_f_ = 100.0f;
    suit_f_ = 25.0f;
    hud_health_ = 100;
    hud_suit_ = 25;
    drown_timer_ = 0.0f;
    flashlight_on_ = false;
    flashlight_battery_ = 100.0f;
    flash_rgba_[3] = 0.0f;
    Vec3 spawn_pos = world_info_.spawn_position;
    f32 spawn_yaw = world_info_.spawn_yaw_radians;
    if (!is_hl1_campaign_map(world_info_.map_name)) {
        if (t_spawns_.size() > 1u) {
            const std::size_t n = t_spawns_.size();
            std::size_t best_idx = (dm_spawn_cursor_++) % n;
            if (static_cast<int>(best_idx) == last_dm_spawn_idx_) {
                best_idx = (best_idx + 1u) % n;
            }
            if (!cs_match_.bots().empty()) {
                f32 best_min_dist = -1.0f;
                for (std::size_t k = 0; k < n; ++k) {
                    const std::size_t idx = (best_idx + k) % n;
                    if (static_cast<int>(idx) == last_dm_spawn_idx_) continue;
                    const Vec3 cand_g = physics::BspCollisionWorld::yup_to_goldsrc(t_spawns_[idx].eye_yup);
                    f32 min_d = 1e9f;
                    for (const auto& b : cs_match_.bots()) {
                        if (!b.alive) continue;
                        const f32 dx = b.pos_g.x - cand_g.x;
                        const f32 dy = b.pos_g.y - cand_g.y;
                        const f32 dz = b.pos_g.z - cand_g.z;
                        const f32 d = std::sqrt(dx * dx + dy * dy + dz * dz);
                        if (d < min_d) min_d = d;
                    }
                    if (min_d > best_min_dist) {
                        best_min_dist = min_d;
                        best_idx = idx;
                    }
                }
            }
            last_dm_spawn_idx_ = static_cast<int>(best_idx);
            dm_spawn_cursor_ = static_cast<u32>((best_idx + 1u) % n);
            spawn_pos = t_spawns_[best_idx].eye_yup;
            spawn_yaw = t_spawns_[best_idx].yaw_rad;
        } else if (mp_spawn_points_.size() > 1u) {
            const std::size_t n = mp_spawn_points_.size();
            std::size_t idx = (dm_spawn_cursor_++) % n;
            if (static_cast<int>(idx) == last_dm_spawn_idx_) {
                idx = (idx + 1u) % n;
            }
            last_dm_spawn_idx_ = static_cast<int>(idx);
            dm_spawn_cursor_ = static_cast<u32>((idx + 1u) % n);
            spawn_pos = mp_spawn_points_[idx].eye_yup;
            spawn_yaw = mp_spawn_points_[idx].yaw;
        }
    }
    player_.spawn_at_yup(spawn_pos, spawn_yaw);
    stop_weapon_loop_sounds(false);
    weapons_.clear_active_satchels();
    projectiles_.clear();
    beam_trails_.clear();
    explosions_.clear();
    rpg_laser_dot_visible_ = false;
    const std::string resp_map_l = formats::to_lower_ascii(world_info_.map_name);
    if (cs_match_.is_deathmatch_mode() && resp_map_l != "gsr_testchamber.bsp") {
        weapons_.reset_deathmatch_loadout();
    } else if (is_hl1_campaign_map(world_info_.map_name)) {
        weapons_.reset_empty_loadout();
    } else {
        weapons_.reset_default_loadout();
    }
    {
        std::scoped_lock lock(asset_mutex_);
        uploaded_vm_path_.clear();
        uploaded_vm_weapon_ = world::WeaponId::Count;
        remote_player_mdl_dirty_ = true;
    }
    dyn_tex_atlas_dirty_ = true;
    upload_active_viewmodel();
    play_sound_auto({"items/suitchargeok1.wav", {}, false, 0.7f, 1.0f});
}

} // namespace gsr::runtime
