#include "gsr/world/cs_match.hpp"
#include "cs_match_internal.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>

namespace gsr::world {

using namespace cs_detail;

namespace {

inline constexpr f32 kActorHullWidthXY      = kPlayerRadius * 2.0f; // 32u GoldSrc Hull 1/3 XY width
inline constexpr f32 kStandHeight           = kPlayerHalfHeight * 2.0f; // 72u
inline constexpr f32 kCrouchHeight          = 36.0f;
inline constexpr f32 kFallSafeSpeed         = 580.0f;
inline constexpr f32 kFallFatalSpeed        = 980.0f;
inline constexpr f32 kDrownAirLimitS        = 12.0f;
inline constexpr f32 kDrownDamageIntervalS  = 1.0f;
inline constexpr f32 kDrownDamageAmount     = 10.0f;
inline constexpr f32 kLavaDamagePerSec      = 30.0f;
inline constexpr f32 kSlimeDamagePerSec     = 10.0f;
inline constexpr f32 kHazardTickIntervalS   = 0.50f;

[[nodiscard]] inline i32 content_severity(i32 contents) noexcept {
    if (contents == physics::kContentsLava)  return 3;
    if (contents == physics::kContentsSlime) return 2;
    if (contents == physics::kContentsWater) return 1;
    return 0;
}

[[nodiscard]] inline bool try_push_actor_hull(
    Vec3& pos_g,
    Vec3 delta_xy,
    bool crouched,
    const physics::BspCollisionWorld& col
) noexcept {
    if (std::abs(delta_xy.x) < 1e-4f && std::abs(delta_xy.y) < 1e-4f) {
        return false;
    }
    if (!col.valid()) {
        pos_g.x += delta_xy.x;
        pos_g.y += delta_xy.y;
        return true;
    }
    const u32 hull = crouched ? 3u : 1u;
    const f32 z_shift = crouched ? -18.0f : 0.0f;
    const Vec3 phys_start{pos_g.x, pos_g.y, pos_g.z + z_shift};
    const Vec3 phys_end{phys_start.x + delta_xy.x, phys_start.y + delta_xy.y, phys_start.z};
    const physics::TraceResult tr = col.trace_hull(phys_start, phys_end, hull);
    if (tr.all_solid) {
        return false;
    }
    const f32 moved_x = tr.end_pos.x - phys_start.x;
    const f32 moved_y = tr.end_pos.y - phys_start.y;
    if (std::abs(moved_x) < 1e-4f && std::abs(moved_y) < 1e-4f) {
        return false;
    }
    pos_g.x += moved_x;
    pos_g.y += moved_y;
    return true;
}

[[nodiscard]] inline Vec3 compute_aabb_separation_xy(
    Vec3 a_pos,
    Vec3 b_pos,
    bool a_crouch,
    bool b_crouch
) noexcept {
    const f32 a_feet = a_pos.z - kPlayerHalfHeight;
    const f32 a_head = a_feet + (a_crouch ? kCrouchHeight : kStandHeight);
    const f32 b_feet = b_pos.z - kPlayerHalfHeight;
    const f32 b_head = b_feet + (b_crouch ? kCrouchHeight : kStandHeight);
    if (a_feet >= b_head - 0.5f || a_head <= b_feet + 0.5f) {
        return {};
    }
    const f32 dx = a_pos.x - b_pos.x;
    const f32 dy = a_pos.y - b_pos.y;
    const f32 pen_x = kActorHullWidthXY - std::abs(dx);
    const f32 pen_y = kActorHullWidthXY - std::abs(dy);
    if (pen_x <= 0.0f || pen_y <= 0.0f) {
        return {};
    }
    if (std::abs(dx) < 1e-4f && std::abs(dy) < 1e-4f) {
        return {kActorHullWidthXY, 0.0f, 0.0f};
    }
    if (pen_x <= pen_y) {
        return {(dx >= 0.0f) ? pen_x : -pen_x, 0.0f, 0.0f};
    }
    return {0.0f, (dy >= 0.0f) ? pen_y : -pen_y, 0.0f};
}

} // namespace

void CsMatchSystem::sync_bot_to_player_move(CsBot& bot) const noexcept {
    // CsBot::pos_g is always canonical Hull-1 center (feet_z + 36u).
    // PlayerMove::origin_goldsrc() is Hull-1 center when standing and Hull-3 center (feet_z + 18u) when crouching.
    const bool pm_crouched = bot.crouching;
    const Vec3 org{
        bot.pos_g.x,
        bot.pos_g.y,
        bot.pos_g.z - (pm_crouched ? 18.0f : 0.0f)
    };
    bot.player_move.restore_state_goldsrc(org, bot.vel_g, false, pm_crouched);
    bot.player_move.set_base_velocity_goldsrc(bot.base_vel_g);
    bot.player_move_synced = true;
}

void CsMatchSystem::sync_bot_from_player_move(CsBot& bot) const noexcept {
    const Vec3 org = bot.player_move.origin_goldsrc();
    bot.crouching = bot.player_move.is_crouching();
    bot.pos_g = {
        org.x,
        org.y,
        org.z + (bot.crouching ? 18.0f : 0.0f)
    };
    bot.vel_g = bot.player_move.velocity_goldsrc();
    bot.on_ground = bot.player_move.is_on_ground();
    bot.player_move_synced = true;
}

void CsMatchSystem::configure_bot_move_params(CsBot& bot, bool frozen) const noexcept {
    physics::MoveParams p{};
    p.gravity = kGravityGoldSrc;
    p.sv_gravity = kGravityGoldSrc;
    p.sv_stepsize = kStepHeight;
    p.friction = 4.0f;
    p.sv_friction = 4.0f;
    p.accelerate = 10.0f;
    p.sv_accelerate = 10.0f;
    p.air_accelerate = 10.0f;
    p.sv_airaccelerate = 10.0f;
    p.sv_stopspeed = 100.0f;
    p.cs_movement = !deathmatch_ffa_;
    p.frozen = frozen;
    p.auto_bhop = false;
    p.max_speed = deathmatch_ffa_ ? 320.0f : 250.0f;
    p.weapon_max_speed = deathmatch_ffa_ ? 320.0f : 250.0f;
    p.walk_speed_ratio = 0.52f;
    p.crouch_speed_ratio = 0.333f;
    bot.player_move.set_params(p);
}

u8 CsMatchSystem::compute_bot_water_level(
    Vec3 pos_g,
    bool crouched,
    const physics::BspCollisionWorld& col,
    i32& out_contents
) const noexcept {
    out_contents = physics::kContentsEmpty;
    u8 level = 0u;
    const f32 feet_z  = pos_g.z - 34.0f;
    const f32 waist_z = pos_g.z - (crouched ? 22.0f : 4.0f);
    const f32 eye_z   = pos_g.z + (crouched ? 2.0f : 26.0f);

    const std::array<f32, 3> sample_z = {{feet_z, waist_z, eye_z}};
    for (std::size_t idx = 0; idx < sample_z.size(); ++idx) {
        const i32 c = col.water_contents_at({pos_g.x, pos_g.y, sample_z[idx]});
        if (content_severity(c) > 0) {
            level = static_cast<u8>(idx + 1u);
            if (content_severity(c) > content_severity(out_contents)) {
                out_contents = c;
            }
        }
    }
    return level;
}

void CsMatchSystem::step_bot_water_and_hazards(
    CsBot& bot,
    const physics::BspCollisionWorld& col,
    const WorldSimulation* world_sim,
    f32 dt,
    CsMatchEvents& out_events
) {
    if (!bot.alive) return;

    i32 water_contents = physics::kContentsEmpty;
    bot.water_level = compute_bot_water_level(bot.pos_g, bot.crouching, col, water_contents);

    if (bot.water_level >= 2u) {
        bot.prev_fall_speed = 0.0f;
    }

    // Drowning timer & recovery
    if (bot.water_level == 3u) {
        bot.underwater_time_s += dt;
        if (bot.underwater_time_s > kDrownAirLimitS) {
            bot.drown_damage_timer -= dt;
            if (bot.drown_damage_timer <= 0.0f) {
                bot.drown_damage_timer = kDrownDamageIntervalS;
                (void)damage_bot(
                    bot.id, kDrownDamageAmount, false,
                    "World", "Drowning", out_events,
                    1.0f, kCsTeamNone, &col, "drowning"
                );
                if (!bot.alive) return;
            }
        }
    } else {
        bot.underwater_time_s = std::max(0.0f, bot.underwater_time_s - dt * 4.0f);
        bot.drown_damage_timer = 0.0f;
    }

    // Periodic lava / slime / trigger_hurt damage
    bot.hazard_damage_timer = std::max(0.0f, bot.hazard_damage_timer - dt);
    f32 pending_hazard_dmg = 0.0f;
    const char* hazard_label = "Hazard";
    const char* hazard_cls = "trigger_hurt";

    if (water_contents == physics::kContentsLava) {
        pending_hazard_dmg += kLavaDamagePerSec * kHazardTickIntervalS;
        hazard_label = "Lava";
        hazard_cls = "lava";
    } else if (water_contents == physics::kContentsSlime) {
        pending_hazard_dmg += kSlimeDamagePerSec * kHazardTickIntervalS;
        hazard_label = "Slime";
        hazard_cls = "slime";
    }

    bot.base_vel_g = {};
    if (world_sim != nullptr) {
        const f32 half_z = bot.crouching ? 18.0f : kPlayerHalfHeight;
        const Vec3 center_g = {
            bot.pos_g.x,
            bot.pos_g.y,
            bot.crouching ? (bot.pos_g.z - 18.0f) : bot.pos_g.z
        };
        const auto fx = world_sim->query_actor_volume_effects(center_g, kPlayerRadius, half_z);
        if (fx.hurt_hit && fx.hurt_damage > 0.0f) {
            pending_hazard_dmg += fx.hurt_damage;
            hazard_label = "Trigger Hurt";
            hazard_cls = "trigger_hurt";
        }
        bot.base_vel_g = fx.push_velocity_g; // Only for a world without collision. Else the movement asks the zones itself
        if (fx.push_once_impulse) {
            bot.vel_g.x += fx.push_velocity_g.x;
            bot.vel_g.y += fx.push_velocity_g.y;
            bot.vel_g.z += fx.push_velocity_g.z;
            bot.player_move_synced = false;
        }
    }
    bot.player_move.set_base_velocity_goldsrc(bot.base_vel_g);

    if (pending_hazard_dmg > 0.0f && bot.hazard_damage_timer <= 0.0f) {
        bot.hazard_damage_timer = kHazardTickIntervalS;
        (void)damage_bot(
            bot.id, pending_hazard_dmg, false,
            "World", hazard_label, out_events,
            1.0f, kCsTeamNone, &col, hazard_cls
        );
    }
}

void CsMatchSystem::step_bot_mover_carry(
    CsBot& bot,
    const physics::BspCollisionWorld& col,
    const WorldSimulation* world_sim
) noexcept {
    if (world_sim == nullptr || !bot.alive || bot.water_level >= 2u) {
        bot.ground_entity_id = -1;
        return;
    }

    const Vec3 feet_g{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z - kPlayerHalfHeight};
    i32 mover_id = -1;
    Vec3 delta_g{};
    f32 top_z = 0.0f;
    if (!world_sim->query_actor_ground_mover(feet_g, kPlayerRadius, mover_id, delta_g, top_z)) {
        bot.ground_entity_id = -1;
        return;
    }

    bot.ground_entity_id = mover_id;
    bot.on_ground = true;

    // Apply horizontal mover carry validated against BSP walls
    bool mover_mutated = false;
    if (std::abs(delta_g.x) > 1e-5f || std::abs(delta_g.y) > 1e-5f) {
        mover_mutated |= try_push_actor_hull(bot.pos_g, {delta_g.x, delta_g.y, 0.0f}, bot.crouching, col);
    }

    // Apply vertical mover carry cleanly so rising/lowering elevators never jitter or clip feet
    if (bot.vel_g.z <= 10.0f) {
        const f32 target_z = top_z + kPlayerHalfHeight;
        if (std::abs(delta_g.z) > 1e-5f || std::abs(bot.pos_g.z - target_z) <= 12.0f) {
            bot.pos_g.z = target_z;
            mover_mutated = true;
        }
        if (bot.vel_g.z < 0.0f) {
            bot.vel_g.z = 0.0f;
            mover_mutated = true;
        }
    }
    if (mover_mutated) {
        bot.player_move_synced = false;
    }
}

void CsMatchSystem::apply_bot_fall_damage(
    CsBot& bot,
    f32 prev_fall_speed,
    const physics::BspCollisionWorld& col,
    CsMatchEvents& out_events
) {
    if (!bot.alive || prev_fall_speed <= kFallSafeSpeed || bot.water_level != 0u) {
        return;
    }
    const f32 fall_dmg = (prev_fall_speed - kFallSafeSpeed) *
                         (100.0f / (kFallFatalSpeed - kFallSafeSpeed));
    if (fall_dmg <= 0.0f) return;
    (void)damage_bot(
        bot.id, fall_dmg, false,
        "World", "Fall Damage", out_events,
        1.0f, kCsTeamNone, &col, "worldspawn"
    );
}

void CsMatchSystem::resolve_actor_collisions(
    const physics::BspCollisionWorld& col,
    Vec3 player_pos_g,
    bool player_alive
) noexcept {
    // 1. Bot-vs-bot solid 32x32 XY / 72u (stand) or 36u (crouch) Z hull separation
    const std::size_t n = bots_.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (!bots_[i].alive) continue;
        for (std::size_t j = i + 1u; j < n; ++j) {
            if (!bots_[j].alive) continue;
            const Vec3 sep = compute_aabb_separation_xy(
                bots_[i].pos_g, bots_[j].pos_g, bots_[i].crouching, bots_[j].crouching
            );
            if (std::abs(sep.x) < 1e-4f && std::abs(sep.y) < 1e-4f) continue;

            const Vec3 half{sep.x * 0.5f, sep.y * 0.5f, 0.0f};
            const Vec3 neg_half{-half.x, -half.y, 0.0f};
            const bool a_moved = try_push_actor_hull(bots_[i].pos_g, half, bots_[i].crouching, col);
            const bool b_moved = try_push_actor_hull(bots_[j].pos_g, neg_half, bots_[j].crouching, col);
            if (a_moved) {
                bots_[i].player_move_synced = false;
            }
            if (b_moved) {
                bots_[j].player_move_synced = false;
            }
            if (a_moved && !b_moved) {
                (void)try_push_actor_hull(bots_[i].pos_g, half, bots_[i].crouching, col);
            } else if (!a_moved && b_moved) {
                (void)try_push_actor_hull(bots_[j].pos_g, neg_half, bots_[j].crouching, col);
            }
        }
    }

    // 2. Bot-vs-hostage separation
    for (auto& bot : bots_) {
        if (!bot.alive) continue;
        for (auto& h : hostages_) {
            if (!h.alive || h.rescued) continue;
            const Vec3 sep = compute_aabb_separation_xy(
                bot.pos_g, h.origin_g, bot.crouching, false
            );
            if (std::abs(sep.x) < 1e-4f && std::abs(sep.y) < 1e-4f) continue;
            const Vec3 half{sep.x * 0.5f, sep.y * 0.5f, 0.0f};
            const Vec3 neg_half{-half.x, -half.y, 0.0f};
            const bool b_moved = try_push_actor_hull(bot.pos_g, half, bot.crouching, col);
            const bool h_moved = try_push_actor_hull(h.origin_g, neg_half, false, col);
            if (b_moved) {
                bot.player_move_synced = false;
            }
            if (b_moved && !h_moved) {
                (void)try_push_actor_hull(bot.pos_g, half, bot.crouching, col);
            } else if (!b_moved && h_moved) {
                (void)try_push_actor_hull(h.origin_g, neg_half, false, col);
            }
        }
    }

    // 3. Bot-vs-local-human-player separation (human acts as immovable anchor)
    if (player_alive) {
        const Vec3 p_canon{
            player_pos_g.x,
            player_pos_g.y,
            player_crouched_ ? (player_pos_g.z + 18.0f) : player_pos_g.z
        };
        for (auto& bot : bots_) {
            if (!bot.alive) continue;
            const Vec3 sep = compute_aabb_separation_xy(
                bot.pos_g, p_canon, bot.crouching, player_crouched_
            );
            if (std::abs(sep.x) < 1e-4f && std::abs(sep.y) < 1e-4f) continue;
            if (try_push_actor_hull(bot.pos_g, sep, bot.crouching, col)) {
                bot.player_move_synced = false;
            }
        }
    }
}

bool CsMatchSystem::resolve_player_actor_collision(
    Vec3& player_pos_g,
    Vec3& player_vel_g,
    bool crouched,
    const physics::BspCollisionWorld* col
) const noexcept {
    bool collided = false;
    const f32 p_half_z = crouched ? 18.0f : kPlayerHalfHeight;
    const f32 p_height = crouched ? kCrouchHeight : kStandHeight;
    const u32 p_hull = crouched ? 3u : 1u;

    const auto push_player = [&](Vec3 delta_xy) -> bool {
        if (col != nullptr && col->valid()) {
            const Vec3 end{player_pos_g.x + delta_xy.x, player_pos_g.y + delta_xy.y, player_pos_g.z};
            const physics::TraceResult tr = col->trace_hull(player_pos_g, end, p_hull);
            if (tr.all_solid) return false;
            const f32 mx = tr.end_pos.x - player_pos_g.x;
            const f32 my = tr.end_pos.y - player_pos_g.y;
            if (std::abs(mx) < 1e-4f && std::abs(my) < 1e-4f) return false;
            player_pos_g.x += mx;
            player_pos_g.y += my;
            return true;
        }
        player_pos_g.x += delta_xy.x;
        player_pos_g.y += delta_xy.y;
        return true;
    };

    const auto resolve_against = [&](Vec3 actor_pos_g, bool actor_crouched) {
        const f32 dx = player_pos_g.x - actor_pos_g.x;
        const f32 dy = player_pos_g.y - actor_pos_g.y;
        const f32 pen_x = kActorHullWidthXY - std::abs(dx);
        const f32 pen_y = kActorHullWidthXY - std::abs(dy);
        if (pen_x <= 0.0f || pen_y <= 0.0f) return;

        const f32 p_feet = player_pos_g.z - p_half_z;
        const f32 p_head = p_feet + p_height;
        const f32 b_feet = actor_pos_g.z - kPlayerHalfHeight;
        const f32 b_head = b_feet + (actor_crouched ? kCrouchHeight : kStandHeight);

        // Allow standing on a bot's head (head-boost!) when player feet are near/above bot top
        if (p_feet >= b_head - 10.0f && p_feet <= b_head + 4.0f && player_vel_g.z <= 20.0f) {
            player_pos_g.z = b_head + p_half_z;
            if (player_vel_g.z < 0.0f) {
                player_vel_g.z = 0.0f;
            }
            collided = true;
            return;
        }

        if (p_feet >= b_head - 0.5f || p_head <= b_feet + 0.5f) {
            return;
        }

        Vec3 sep{};
        if (std::abs(dx) < 1e-4f && std::abs(dy) < 1e-4f) {
            sep = {kActorHullWidthXY, 0.0f, 0.0f};
        } else if (pen_x <= pen_y) {
            sep = {(dx >= 0.0f) ? pen_x : -pen_x, 0.0f, 0.0f};
        } else {
            sep = {0.0f, (dy >= 0.0f) ? pen_y : -pen_y, 0.0f};
        }

        if (push_player(sep)) {
            collided = true;
            const f32 len = std::hypot(sep.x, sep.y);
            if (len > 1e-4f) {
                const f32 nx = sep.x / len;
                const f32 ny = sep.y / len;
                const f32 vn = player_vel_g.x * nx + player_vel_g.y * ny;
                if (vn < 0.0f) {
                    player_vel_g.x -= nx * vn;
                    player_vel_g.y -= ny * vn;
                }
            }
        }
    };

    for (const auto& bot : bots_) {
        if (!bot.alive) continue;
        resolve_against(bot.pos_g, bot.crouching);
    }
    for (const auto& h : hostages_) {
        if (!h.alive || h.rescued) continue;
        resolve_against(h.origin_g, false);
    }
    return collided;
}

} // namespace gsr::world
