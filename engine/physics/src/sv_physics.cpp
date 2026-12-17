#include "gsr/physics/sv_physics.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::physics {

namespace {

constexpr f32 kStopEpsilon = 0.1f;
constexpr f32 kMaxEntityVelocity = 2000.0f;

bool is_finite_v3(Vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

void clamp_entity_velocity(Vec3& v) noexcept {
    if (!std::isfinite(v.x)) v.x = 0.0f;
    if (!std::isfinite(v.y)) v.y = 0.0f;
    if (!std::isfinite(v.z)) v.z = 0.0f;
    v.x = std::clamp(v.x, -kMaxEntityVelocity, kMaxEntityVelocity);
    v.y = std::clamp(v.y, -kMaxEntityVelocity, kMaxEntityVelocity);
    v.z = std::clamp(v.z, -kMaxEntityVelocity, kMaxEntityVelocity);
}

Vec3 sv_clip_velocity(Vec3 in, Vec3 normal, f32 overbounce) noexcept {
    const f32 backoff = math::dot(in, normal) * overbounce;
    Vec3 out{
        in.x - normal.x * backoff,
        in.y - normal.y * backoff,
        in.z - normal.z * backoff
    };
    if (std::abs(out.x) < kStopEpsilon) out.x = 0.0f;
    if (std::abs(out.y) < kStopEpsilon) out.y = 0.0f;
    if (std::abs(out.z) < kStopEpsilon) out.z = 0.0f;
    return out;
}

f32 hull_half_height(u32 hull_index) noexcept {
    if (hull_index == 0u) return 2.0f;
    if (hull_index == 2u) return 32.0f;
    if (hull_index == 3u) return 18.0f;
    return 36.0f;
}

void update_water_transition(
    const BspCollisionWorld& world,
    SvPhysEntityState& ent,
    SvPhysStepResult& res
) noexcept {
    const i32 prev_level = ent.water_level;
    const f32 hh = hull_half_height(ent.hull_index);
    const i32 c_bottom = world.water_contents_at({ent.origin_g.x, ent.origin_g.y, ent.origin_g.z - hh + 1.0f});
    if (c_bottom != kContentsEmpty) {
        ent.water_type = c_bottom;
        ent.water_level = 1;
        if (world.water_contents_at(ent.origin_g) != kContentsEmpty) {
            ent.water_level = 2;
            if (world.water_contents_at({ent.origin_g.x, ent.origin_g.y, ent.origin_g.z + hh - 1.0f}) != kContentsEmpty) {
                ent.water_level = 3;
            }
        }
    } else {
        ent.water_level = 0;
        ent.water_type = kContentsEmpty;
    }

    if (prev_level == 0 && ent.water_level > 0) {
        res.entered_water = true;
    } else if (prev_level > 0 && ent.water_level == 0) {
        res.exited_water = true;
    }
}

void integrate_angles(SvPhysEntityState& ent, f32 dt) noexcept {
    ent.angles_deg.x = std::fmod(ent.angles_deg.x + ent.avelocity_deg.x * dt, 360.0f);
    ent.angles_deg.y = std::fmod(ent.angles_deg.y + ent.avelocity_deg.y * dt, 360.0f);
    ent.angles_deg.z = std::fmod(ent.angles_deg.z + ent.avelocity_deg.z * dt, 360.0f);
}

TraceResult sv_push_entity(
    const BspCollisionWorld& world,
    SvPhysEntityState& ent,
    Vec3 push_g,
    SvPhysStepResult& res
) noexcept {
    const Vec3 end_g{
        ent.origin_g.x + push_g.x,
        ent.origin_g.y + push_g.y,
        ent.origin_g.z + push_g.z
    };
    const TraceResult tr = world.trace_hull(ent.origin_g, end_g, ent.hull_index);
    if (!tr.all_solid) {
        if (math::length(math::sub(tr.end_pos, ent.origin_g)) > 1e-5f) {
            res.moved = true;
        }
        ent.origin_g = tr.end_pos;
    }
    if (tr.fraction < 1.0f) {
        res.hit_solid = true;
        res.hit_entity_id = tr.hit_entity_id;
        res.impact_pos_g = tr.end_pos;
        res.impact_normal_g = tr.plane_normal;
        res.impact_speed = std::abs(math::dot(ent.velocity_g, tr.plane_normal));
    }
    return tr;
}

} // namespace

SvPhysStepResult step_sv_physics_entity(
    const BspCollisionWorld& world,
    SvPhysEntityState& ent,
    f32 sv_gravity,
    f32 dt,
    const SvPhysEntityState* follow_target
) noexcept {
    SvPhysStepResult res{};
    if (!std::isfinite(dt) || dt <= 0.0f || !is_finite_v3(ent.origin_g)) {
        return res;
    }
    dt = std::min(dt, 0.1f);
    clamp_entity_velocity(ent.velocity_g);
    clamp_entity_velocity(ent.base_velocity_g);

    switch (ent.movetype) {
        case SvMoveType::None:
        case SvMoveType::Push:
        case SvMoveType::Walk:
            return res;

        case SvMoveType::Noclip: {
            integrate_angles(ent, dt);
            ent.origin_g.x += ent.velocity_g.x * dt;
            ent.origin_g.y += ent.velocity_g.y * dt;
            ent.origin_g.z += ent.velocity_g.z * dt;
            res.moved = (math::length(ent.velocity_g) > 1e-4f);
            return res;
        }

        case SvMoveType::Follow: {
            if (follow_target != nullptr && is_finite_v3(follow_target->origin_g)) {
                const math::Mat3x4 m = math::mat3x4_from_angles_pos_goldsrc(
                    follow_target->angles_deg,
                    follow_target->origin_g
                );
                const Vec3 next_org = math::mat3x4_transform_point(m, ent.follow_offset_g);
                res.moved = (math::length(math::sub(next_org, ent.origin_g)) > 1e-5f);
                ent.origin_g = next_org;
                ent.angles_deg = follow_target->angles_deg;
                ent.velocity_g = follow_target->velocity_g;
            }
            update_water_transition(world, ent, res);
            return res;
        }

        case SvMoveType::Toss:
        case SvMoveType::Bounce:
        case SvMoveType::BounceMissile:
        case SvMoveType::Fly:
        case SvMoveType::FlyMissile: {
            update_water_transition(world, ent, res);

            // If resting on ground and not moving upward, verify support beneath us
            if (ent.on_ground && ent.velocity_g.z <= 1.0f) {
                const TraceResult support = world.trace_hull(
                    ent.origin_g,
                    {ent.origin_g.x, ent.origin_g.y, ent.origin_g.z - 2.0f},
                    ent.hull_index
                );
                if (support.fraction >= 1.0f || support.plane_normal.z < 0.7f) {
                    ent.on_ground = false;
                    ent.ground_entity_id = -1;
                } else if (std::abs(ent.velocity_g.x) < kStopEpsilon &&
                           std::abs(ent.velocity_g.y) < kStopEpsilon &&
                           std::abs(ent.base_velocity_g.x) < kStopEpsilon &&
                           std::abs(ent.base_velocity_g.y) < kStopEpsilon) {
                    ent.velocity_g = {0.0f, 0.0f, 0.0f};
                    ent.avelocity_deg = {0.0f, 0.0f, 0.0f};
                    return res;
                }
            }

            const bool uses_gravity =
                (ent.movetype != SvMoveType::Fly &&
                 ent.movetype != SvMoveType::FlyMissile &&
                 ent.movetype != SvMoveType::BounceMissile);
            if (uses_gravity && !ent.on_ground) {
                const f32 g_scale = (ent.gravity_scale > 0.0f) ? ent.gravity_scale : 1.0f;
                // GoldSrc underwater buoyancy damping on tossed/bouncing items
                const f32 water_grav_mult = (ent.water_level >= 2) ? 0.35f : 1.0f;
                ent.velocity_g.z -= g_scale * sv_gravity * water_grav_mult * dt;
            }
            if (ent.water_level >= 2) {
                const f32 spd = math::length(ent.velocity_g);
                if (spd > 0.1f) {
                    const f32 drop = spd * 1.8f * dt;
                    const f32 scale = std::max(0.0f, spd - drop) / spd;
                    ent.velocity_g = math::scale(ent.velocity_g, scale);
                }
            }

            integrate_angles(ent, dt);

            const Vec3 move{
                (ent.velocity_g.x + ent.base_velocity_g.x) * dt,
                (ent.velocity_g.y + ent.base_velocity_g.y) * dt,
                (ent.velocity_g.z + ent.base_velocity_g.z) * dt
            };
            const TraceResult tr = sv_push_entity(world, ent, move, res);
            clamp_entity_velocity(ent.velocity_g);

            if (tr.fraction < 1.0f && !tr.all_solid) {
                f32 backoff = 1.0f;
                if (ent.movetype == SvMoveType::Bounce) {
                    backoff = 2.0f - std::clamp(ent.friction, 0.0f, 1.0f) * (1.0f - std::clamp(ent.elasticity, 0.0f, 1.0f));
                } else if (ent.movetype == SvMoveType::BounceMissile) {
                    backoff = 2.0f;
                }

                ent.velocity_g = sv_clip_velocity(ent.velocity_g, tr.plane_normal, backoff);

                // Stop on walkable floor (> 0.7 Z normal) when vertical bounce speed drops below threshold
                if (tr.plane_normal.z > 0.7f) {
                    const f32 stop_vz = (ent.movetype == SvMoveType::Bounce)
                        ? (sv_gravity * std::max(0.05f, dt) * 3.0f + 45.0f)
                        : 60.0f;
                    if (ent.velocity_g.z < stop_vz && ent.movetype != SvMoveType::BounceMissile) {
                        ent.on_ground = true;
                        ent.ground_entity_id = tr.hit_entity_id;
                        ent.velocity_g = {0.0f, 0.0f, 0.0f};
                        ent.avelocity_deg = {0.0f, 0.0f, 0.0f};
                        res.came_to_rest = true;
                    } else if (ent.movetype == SvMoveType::Bounce) {
                        const f32 rem = 1.0f - tr.fraction;
                        const Vec3 rem_move{
                            (ent.velocity_g.x + ent.base_velocity_g.x) * rem * dt,
                            (ent.velocity_g.y + ent.base_velocity_g.y) * rem * dt,
                            (ent.velocity_g.z + ent.base_velocity_g.z) * rem * dt
                        };
                        (void)sv_push_entity(world, ent, rem_move, res);
                    }
                }
            }

            update_water_transition(world, ent, res);
            return res;
        }

        case SvMoveType::Step: {
            update_water_transition(world, ent, res);

            if (!ent.on_ground) {
                const f32 g_scale = (ent.gravity_scale > 0.0f) ? ent.gravity_scale : 1.0f;
                ent.velocity_g.z -= g_scale * sv_gravity * dt;
            } else {
                // Ground friction (SV_Friction)
                const f32 spd_xy = std::sqrt(ent.velocity_g.x * ent.velocity_g.x + ent.velocity_g.y * ent.velocity_g.y);
                if (spd_xy > 0.1f) {
                    const f32 control = (spd_xy < 100.0f) ? 100.0f : spd_xy;
                    const f32 drop = control * 4.0f * std::max(0.1f, ent.friction) * dt;
                    const f32 next_spd = std::max(0.0f, spd_xy - drop);
                    const f32 scale = next_spd / spd_xy;
                    ent.velocity_g.x *= scale;
                    ent.velocity_g.y *= scale;
                } else {
                    ent.velocity_g.x = 0.0f;
                    ent.velocity_g.y = 0.0f;
                }
                ent.velocity_g.z = 0.0f;
            }

            integrate_angles(ent, dt);

            const Vec3 start_org = ent.origin_g;
            const Vec3 total_vel{
                ent.velocity_g.x + ent.base_velocity_g.x,
                ent.velocity_g.y + ent.base_velocity_g.y,
                ent.velocity_g.z + ent.base_velocity_g.z
            };
            const Vec3 delta{total_vel.x * dt, total_vel.y * dt, total_vel.z * dt};

            if (math::length(delta) > 1e-5f) {
                const TraceResult tr = sv_push_entity(world, ent, delta, res);
                if (tr.fraction < 1.0f && ent.on_ground && std::abs(tr.plane_normal.z) < 0.3f) {
                    // Attempt 18u stair step-up (SV_FlyMove + step)
                    const Vec3 flat_org = ent.origin_g;
                    const f32 step_h = std::clamp(ent.step_size, 1.0f, 32.0f);
                    const TraceResult up_tr = world.trace_hull(
                        start_org,
                        {start_org.x, start_org.y, start_org.z + step_h},
                        ent.hull_index
                    );
                    if (!up_tr.all_solid && !up_tr.start_solid && up_tr.end_pos.z > start_org.z + 0.5f) {
                        const f32 gained = up_tr.end_pos.z - start_org.z;
                        const TraceResult fwd_tr = world.trace_hull(
                            up_tr.end_pos,
                            {up_tr.end_pos.x + delta.x, up_tr.end_pos.y + delta.y, up_tr.end_pos.z},
                            ent.hull_index
                        );
                        if (!fwd_tr.all_solid && !fwd_tr.start_solid) {
                            const TraceResult dn_tr = world.trace_hull(
                                fwd_tr.end_pos,
                                {fwd_tr.end_pos.x, fwd_tr.end_pos.y, fwd_tr.end_pos.z - (gained + 2.0f)},
                                ent.hull_index
                            );
                            if (!dn_tr.all_solid && !dn_tr.start_solid &&
                                dn_tr.fraction < 1.0f && dn_tr.plane_normal.z >= 0.7f) {
                                const f32 flat_d2 = (flat_org.x - start_org.x) * (flat_org.x - start_org.x) +
                                                    (flat_org.y - start_org.y) * (flat_org.y - start_org.y);
                                const f32 step_d2 = (dn_tr.end_pos.x - start_org.x) * (dn_tr.end_pos.x - start_org.x) +
                                                    (dn_tr.end_pos.y - start_org.y) * (dn_tr.end_pos.y - start_org.y);
                                if (step_d2 > flat_d2) {
                                    ent.origin_g = dn_tr.end_pos;
                                    res.moved = true;
                                }
                            }
                        }
                    }
                } else if (tr.fraction < 1.0f) {
                    ent.velocity_g = sv_clip_velocity(ent.velocity_g, tr.plane_normal, 1.0f);
                }
            }

            // Categorize ground beneath MOVETYPE_STEP entity
            const TraceResult floor_tr = world.trace_hull(
                ent.origin_g,
                {ent.origin_g.x, ent.origin_g.y, ent.origin_g.z - 2.0f},
                ent.hull_index
            );
            if (!floor_tr.all_solid && floor_tr.fraction < 1.0f &&
                floor_tr.plane_normal.z >= 0.7f && ent.velocity_g.z <= 80.0f) {
                ent.on_ground = true;
                ent.ground_entity_id = floor_tr.hit_entity_id;
                ent.velocity_g.z = 0.0f;
            } else {
                ent.on_ground = false;
                ent.ground_entity_id = -1;
            }

            update_water_transition(world, ent, res);
            return res;
        }
    }

    return res;
}

Vec3 compute_3axis_rider_carry_goldsrc(
    Vec3 point_g,
    const BrushMoverTransformDelta& delta
) noexcept {
    if (!is_finite_v3(point_g) || !is_finite_v3(delta.pivot_old_g) ||
        !is_finite_v3(delta.translation_g) || !is_finite_v3(delta.delta_angles_deg)) {
        return {0.0f, 0.0f, 0.0f};
    }

    Vec3 carry = delta.translation_g;
    const bool has_rot =
        std::abs(delta.delta_angles_deg.x) > 1e-5f ||
        std::abs(delta.delta_angles_deg.y) > 1e-5f ||
        std::abs(delta.delta_angles_deg.z) > 1e-5f;
    if (!has_rot) {
        return carry;
    }

    const Vec3 rel = math::sub(point_g, delta.pivot_old_g);
    const math::Mat3x4 rot_m = math::mat3x4_from_angles_pos_goldsrc(delta.delta_angles_deg, {0.0f, 0.0f, 0.0f});
    const Vec3 rot_rel = math::mat3x4_transform_vector(rot_m, rel);
    carry.x += (rot_rel.x - rel.x);
    carry.y += (rot_rel.y - rel.y);
    carry.z += (rot_rel.z - rel.z);
    return carry;
}

bool resolve_3axis_brush_push_goldsrc(
    const BspCollisionWorld& world,
    Vec3& io_origin_g,
    u32 hull_index,
    const BrushMoverTransformDelta& delta,
    bool* out_blocked
) noexcept {
    if (out_blocked != nullptr) {
        *out_blocked = false;
    }
    if (!world.valid() || !is_finite_v3(io_origin_g)) {
        return false;
    }

    const Vec3 carry = compute_3axis_rider_carry_goldsrc(io_origin_g, delta);
    const f32 carry_len2 = math::dot(carry, carry);

    // Check if the brush mover's new solid state overlaps the actor's current hull
    const TraceResult cur_check = world.trace_hull(io_origin_g, io_origin_g, hull_index);
    if (!cur_check.start_solid && !cur_check.all_solid) {
        return false;
    }

    // 1. Primary 3-axis coupled displacement (`SV_PushRotate` + `SV_PushMove`)
    if (carry_len2 > 1e-8f) {
        const Vec3 cand1 = math::add(io_origin_g, carry);
        const TraceResult tr1 = world.trace_hull(cand1, cand1, hull_index);
        if (!tr1.start_solid && !tr1.all_solid) {
            io_origin_g = cand1;
            return true;
        }

        // 2. Slight upward + outward clearance for pitching/rolling ramps and fast rotating blades
        constexpr std::array<f32, 3> kScales = {1.25f, 1.6f, 2.0f};
        for (f32 s : kScales) {
            const Vec3 cand_s{
                io_origin_g.x + carry.x * s,
                io_origin_g.y + carry.y * s,
                io_origin_g.z + carry.z * s + 2.0f
            };
            const TraceResult tr_s = world.trace_hull(cand_s, cand_s, hull_index);
            if (!tr_s.start_solid && !tr_s.all_solid) {
                io_origin_g = cand_s;
                return true;
            }
        }
    }

    // 3. Radial normal escape from pivot so pitching/rolling doors never trap an actor at the hinge
    const Vec3 radial = math::sub(io_origin_g, math::add(delta.pivot_old_g, delta.translation_g));
    const f32 rlen = math::length(radial);
    if (rlen > 1e-3f) {
        const Vec3 rdir = math::scale(radial, 1.0f / rlen);
        for (f32 push_d : {4.0f, 8.0f, 16.0f}) {
            const Vec3 cand_r{
                io_origin_g.x + carry.x + rdir.x * push_d,
                io_origin_g.y + carry.y + rdir.y * push_d,
                io_origin_g.z + std::max(0.0f, carry.z) + 2.0f
            };
            const TraceResult tr_r = world.trace_hull(cand_r, cand_r, hull_index);
            if (!tr_r.start_solid && !tr_r.all_solid) {
                io_origin_g = cand_r;
                return true;
            }
        }
    }

    if (out_blocked != nullptr) {
        *out_blocked = true;
    }
    return false;
}

} // namespace gsr::physics
