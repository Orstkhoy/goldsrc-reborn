#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::world {

using namespace sim_detail;

namespace {

// Returns shortest Euclidean distance from a point to an AABB (0 when inside).
f32 point_to_aabb_dist(Vec3 p, Vec3 mn, Vec3 mx) noexcept {
    const f32 cx = std::clamp(p.x, mn.x, mx.x);
    const f32 cy = std::clamp(p.y, mn.y, mx.y);
    const f32 cz = std::clamp(p.z, mn.z, mx.z);
    const f32 dx = p.x - cx;
    const f32 dy = p.y - cy;
    const f32 dz = p.z - cz;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// Returns shortest horizontal+vertical surface distance between two AABBs (0 when overlapping).
f32 aabb_surface_dist(Vec3 a_min, Vec3 a_max, Vec3 b_min, Vec3 b_max) noexcept {
    const f32 dx = std::max({b_min.x - a_max.x, a_min.x - b_max.x, 0.0f});
    const f32 dy = std::max({b_min.y - a_max.y, a_min.y - b_max.y, 0.0f});
    const f32 dz = std::max({b_min.z - a_max.z, a_min.z - b_max.z, 0.0f});
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// Sweeps an axis-aligned box [cur_min, cur_max] by `delta` along one axis (0=X, 1=Y, 2=Z)
// against an obstacle box [obs_min, obs_max] with `skin` separation. Returns clamped delta.
f32 sweep_aabb_vs_aabb_axis(
    int axis,
    f32 delta,
    Vec3 cur_min,
    Vec3 cur_max,
    Vec3 obs_min,
    Vec3 obs_max,
    f32 skin
) noexcept {
    if (std::abs(delta) < 1e-6f) return 0.0f;

    auto overlap_other = [&](int a) noexcept -> bool {
        if (a == 0) return cur_max.x > obs_min.x + 0.05f && cur_min.x < obs_max.x - 0.05f;
        if (a == 1) return cur_max.y > obs_min.y + 0.05f && cur_min.y < obs_max.y - 0.05f;
        return cur_max.z > obs_min.z + 0.05f && cur_min.z < obs_max.z - 0.05f;
    };

    if (axis == 0) {
        if (!overlap_other(1) || !overlap_other(2)) return delta;
        if (delta > 0.0f && cur_max.x <= obs_min.x + 1.0f) {
            return std::clamp((obs_min.x - skin) - cur_max.x, 0.0f, delta);
        }
        if (delta < 0.0f && cur_min.x >= obs_max.x - 1.0f) {
            return std::clamp((obs_max.x + skin) - cur_min.x, delta, 0.0f);
        }
    } else if (axis == 1) {
        if (!overlap_other(0) || !overlap_other(2)) return delta;
        if (delta > 0.0f && cur_max.y <= obs_min.y + 1.0f) {
            return std::clamp((obs_min.y - skin) - cur_max.y, 0.0f, delta);
        }
        if (delta < 0.0f && cur_min.y >= obs_max.y - 1.0f) {
            return std::clamp((obs_max.y + skin) - cur_min.y, delta, 0.0f);
        }
    } else {
        if (!overlap_other(0) || !overlap_other(1)) return delta;
        if (delta > 0.0f && cur_max.z <= obs_min.z + 1.0f) {
            return std::clamp((obs_min.z - skin) - cur_max.z, 0.0f, delta);
        }
        if (delta < 0.0f && cur_min.z >= obs_max.z - 1.0f) {
            return std::clamp((obs_max.z + skin) - cur_min.z, delta, 0.0f);
        }
    }
    return delta;
}

// Sweeps a box's leading face (center + 4 corners inset slightly) against the map and its solid brushes.
// The samples start inside the box, and the box is one of those brushes, so it has to leave out itself.
f32 sweep_aabb_vs_bsp_axis(
    const physics::BspCollisionWorld* collision,
    i32 self_id,
    int axis,
    f32 delta,
    Vec3 cur_min,
    Vec3 cur_max,
    f32 skin
) noexcept {
    if (collision == nullptr || !collision->valid() || std::abs(delta) < 1e-6f) {
        return delta;
    }

    const f32 inset_z = std::min(1.5f, (cur_max.z - cur_min.z) * 0.25f);
    const f32 inset_x = std::min(1.0f, (cur_max.x - cur_min.x) * 0.25f);
    const f32 inset_y = std::min(1.0f, (cur_max.y - cur_min.y) * 0.25f);

    Vec3 samples[5]{};
    const f32 sign = (delta > 0.0f) ? 1.0f : -1.0f;
    const f32 sweep_len = delta + sign * skin;

    if (axis == 0) {
        const f32 fx = (delta > 0.0f) ? (cur_max.x - 0.5f) : (cur_min.x + 0.5f);
        const f32 cy = (cur_min.y + cur_max.y) * 0.5f;
        const f32 cz = (cur_min.z + cur_max.z) * 0.5f;
        samples[0] = {fx, cy, cz};
        samples[1] = {fx, cur_min.y + inset_y, cur_min.z + inset_z};
        samples[2] = {fx, cur_max.y - inset_y, cur_min.z + inset_z};
        samples[3] = {fx, cur_min.y + inset_y, cur_max.z - inset_z};
        samples[4] = {fx, cur_max.y - inset_y, cur_max.z - inset_z};
    } else if (axis == 1) {
        const f32 fy = (delta > 0.0f) ? (cur_max.y - 0.5f) : (cur_min.y + 0.5f);
        const f32 cx = (cur_min.x + cur_max.x) * 0.5f;
        const f32 cz = (cur_min.z + cur_max.z) * 0.5f;
        samples[0] = {cx, fy, cz};
        samples[1] = {cur_min.x + inset_x, fy, cur_min.z + inset_z};
        samples[2] = {cur_max.x - inset_x, fy, cur_min.z + inset_z};
        samples[3] = {cur_min.x + inset_x, fy, cur_max.z - inset_z};
        samples[4] = {cur_max.x - inset_x, fy, cur_max.z - inset_z};
    } else {
        const f32 fz = (delta > 0.0f) ? (cur_max.z - 0.5f) : (cur_min.z + 0.5f);
        const f32 cx = (cur_min.x + cur_max.x) * 0.5f;
        const f32 cy = (cur_min.y + cur_max.y) * 0.5f;
        samples[0] = {cx, cy, fz};
        samples[1] = {cur_min.x + inset_x, cur_min.y + inset_y, fz};
        samples[2] = {cur_max.x - inset_x, cur_min.y + inset_y, fz};
        samples[3] = {cur_min.x + inset_x, cur_max.y - inset_y, fz};
        samples[4] = {cur_max.x - inset_x, cur_max.y - inset_y, fz};
    }

    f32 best_frac = 1.0f;
    for (const Vec3& s : samples) {
        Vec3 e = s;
        if (axis == 0) e.x += sweep_len;
        else if (axis == 1) e.y += sweep_len;
        else e.z += sweep_len;
        const auto tr = collision->trace_hull_ignoring(s, e, 0u, self_id);
        if (tr.all_solid || tr.start_solid) {
            return 0.0f;
        }
        best_frac = std::min(best_frac, tr.fraction);
    }

    if (best_frac >= 1.0f) {
        return delta;
    }
    const f32 allowed = std::max(0.0f, std::abs(sweep_len) * best_frac - skin);
    return sign * std::min(allowed, std::abs(delta));
}

} // namespace

// The use key takes hold of one crate, the one the player looks at most directly (`CBasePlayer::PlayerUse`).
// Pulling all crates within reach at once jams them against each other (c2a5d). While the key is held, it stays the same
// crate, although the one at the player's feet may leave the middle of the view. Returns -1 for none.
i32 WorldSimulation::find_crate_in_hand(Vec3 p_min, Vec3 p_max, Vec3 player_eye_yup, Vec3 look_dir_yup) const {
    constexpr f32 kUseReach = 64.0f;
    constexpr f32 kInView = 0.30f;
    const Vec3 eye_g = physics::BspCollisionWorld::yup_to_goldsrc(player_eye_yup);
    i32 best = -1;
    f32 best_facing = kInView;
    for (const auto& ent : entities_) {
        if (ent.killed || ent.kind != BrushEntityKind::Pushable || ent.broken) continue;
        Vec3 emin{}, emax{};
        entity_world_aabb(ent, emin, emax);
        if (std::min(aabb_surface_dist(p_min, p_max, emin, emax), point_to_aabb_dist(eye_g, emin, emax)) > kUseReach) continue;
        const Vec3 closest_g{
            std::clamp(eye_g.x, emin.x, emax.x),
            std::clamp(eye_g.y, emin.y, emax.y),
            std::clamp(eye_g.z, emin.z, emax.z)
        };
        const Vec3 to_ent = math::sub(physics::BspCollisionWorld::goldsrc_to_yup(closest_g), player_eye_yup);
        const f32 len = math::length(to_ent);
        const f32 facing = math::dot(math::scale(to_ent, (len > 1e-4f) ? (1.0f / len) : 1.0f), look_dir_yup);
        if (facing > kInView && ent.id == crate_in_hand_) return ent.id;
        if (facing > best_facing) {
            best_facing = facing;
            best = ent.id;
        }
    }
    return best;
}

void WorldSimulation::step_pushables(
    Vec3 player_origin_goldsrc,
    Vec3 prev_player_origin_goldsrc,
    Vec3 player_eye_yup,
    Vec3 look_dir_yup,
    Vec3 p_min,
    Vec3 p_max,
    bool use_pressed,
    f32 dt,
    const physics::BspCollisionWorld* collision
) {
    constexpr f32 kSkin = 0.5f;
    constexpr f32 kPlayerSep = 1.0f;
    constexpr f32 kPlayerGap = 0.03125f; // The player keeps the same distance from walls. Zero fails by rounding.

    const f32 player_dx = player_origin_goldsrc.x - prev_player_origin_goldsrc.x;
    const f32 player_dy = player_origin_goldsrc.y - prev_player_origin_goldsrc.y;

    auto sweep_against_world_and_solids = [&](const BrushEntity& self, int axis, f32 delta, Vec3 cur_min, Vec3 cur_max, i32 ignore_id = -1) -> f32 {
        f32 clamped = sweep_aabb_vs_bsp_axis(collision, self.id, axis, delta, cur_min, cur_max, kSkin);
        if (std::abs(clamped) < 1e-6f) {
            return 0.0f;
        }
        for (const auto& other : entities_) {
            if (other.id == self.id || other.id == ignore_id || other.killed || other.broken || !other.solid) {
                continue;
            }
            if (other.kind == BrushEntityKind::TriggerOnce ||
                other.kind == BrushEntityKind::TriggerMultiple ||
                other.kind == BrushEntityKind::TriggerTeleport ||
                other.kind == BrushEntityKind::TriggerHurt ||
                other.kind == BrushEntityKind::TriggerChangeLevel ||
                other.kind == BrushEntityKind::TriggerPush ||
                other.kind == BrushEntityKind::TriggerGravity ||
                other.kind == BrushEntityKind::TriggerFriction ||
                other.kind == BrushEntityKind::TrainControls ||
                other.kind == BrushEntityKind::VehicleControls ||
                other.kind == BrushEntityKind::TankControls) {
                continue;
            }
            Vec3 omin{}, omax{};
            entity_world_aabb(other, omin, omax);
            clamped = sweep_aabb_vs_aabb_axis(axis, clamped, cur_min, cur_max, omin, omax, kSkin);
            if (std::abs(clamped) < 1e-6f) {
                return 0.0f;
            }
        }
        return clamped;
    };

    // For a crate, the player is solid, as in Half-Life. What moves the player moves them this frame as well.
    const u32 player_hull = (p_max.z - p_min.z < 60.0f) ? 3u : 1u;
    Vec3 player_at = player_origin_goldsrc;
    i32 stands_on = -1;
    if (collision != nullptr) {
        const auto below = collision->trace_hull(player_at, {player_at.x, player_at.y, player_at.z - 2.0f}, player_hull);
        if (below.fraction < 1.0f && !below.start_solid && !below.all_solid) stands_on = below.hit_entity_id;
        player_at = math::add(player_at, entity_frame_delta(stands_on));
    }
    // Moves a crate along one axis, but not into the player. Returns how far it went.
    const auto move_crate = [&](BrushEntity& crate, f32 Vec3::*axis, f32 delta) -> f32 {
        const f32 from = crate.offset_g.*axis;
        crate.offset_g.*axis = from + delta;
        if (collision == nullptr || !crate.solid || std::abs(delta) < 1e-6f) return delta;
        if (crate.id == stands_on) {
            if (axis != &Vec3::z || delta < 0.0f) return delta;
            // Going up, a crate lifts the player who stands on it until their head meets something.
            const Vec3 up{player_at.x, player_at.y, player_at.z + delta};
            const auto tr = collision->trace_hull_ignoring(player_at, up, player_hull, crate.id);
            const f32 lift = (tr.start_solid || tr.all_solid) ? 0.0f : std::clamp(tr.end_pos.z - player_at.z, 0.0f, delta);
            crate.offset_g.*axis = from + lift;
            return lift;
        }
        const auto meets_player = [&](f32 way) {
            crate.offset_g.*axis = from + way + std::copysign(kPlayerGap, delta);
            const bool meets = crate_holds_hull(crate, player_at, player_hull, *collision);
            crate.offset_g.*axis = from + way;
            return meets;
        };
        if (!meets_player(delta)) return delta;
        crate.offset_g.*axis = from;
        if (crate_holds_hull(crate, player_at, player_hull, *collision)) { // It is around them already and may leave
            crate.offset_g.*axis = from + delta;
            return delta;
        }
        for (const f32 part : {0.5f, 0.25f, 0.125f}) {
            if (!meets_player(delta * part)) return delta * part;
        }
        crate.offset_g.*axis = from;
        return 0.0f;
    };

    const i32 in_hand = find_crate_in_hand(p_min, p_max, player_eye_yup, look_dir_yup);
    if (in_hand > 0) has_nearby_usable_ = true;
    if (dt > 0.0f) crate_in_hand_ = use_pressed ? in_hand : -1;

    for (auto& ent : entities_) {
        if (ent.killed || ent.kind != BrushEntityKind::Pushable || ent.broken) {
            continue;
        }
        if (ent.cooldown > 0.0f) {
            ent.cooldown = std::max(0.0f, ent.cooldown - dt);
        }

        Vec3 emin{}, emax{};
        entity_world_aabb(ent, emin, emax);
        const Vec3 old_ofs = ent.offset_g;

        const f32 cx = (emin.x + emax.x) * 0.5f;
        const f32 cy = (emin.y + emax.y) * 0.5f;

        f32 want_x = 0.0f;
        f32 want_y = 0.0f;
        bool use_pulling = false;

        // 1. +use (E) Pulling & Pushing (GoldSrc CPushable::Use)
        // Nobody can move the crate they stand on. It would carry them along, faster and faster.
        if (ent.id == in_hand && use_pressed && dt > 0.0f && ent.id != stands_on) {
            use_pulling = true;
            want_x = player_dx;
            want_y = player_dy;
        }

        // 2. Body-contact pushing when not actively +use pulling
        const bool horiz_near = (p_min.x <= emax.x + 6.0f && p_max.x >= emin.x - 6.0f &&
                                 p_min.y <= emax.y + 6.0f && p_max.y >= emin.y - 6.0f);
        const bool vert_overlap = (p_min.z < emax.z - 4.0f && p_max.z > emin.z + 4.0f);
        if (!use_pulling && horiz_near && vert_overlap && dt > 0.0f) {
            f32 dx = cx - player_origin_goldsrc.x;
            f32 dy = cy - player_origin_goldsrc.y;
            const f32 len = std::sqrt(dx * dx + dy * dy);
            if (len > 1e-4f) {
                dx /= len;
                dy /= len;
                const f32 push_dist = 120.0f * dt;
                want_x = dx * push_dist;
                want_y = dy * push_dist;
            }
        }

        Vec3 cur_min = emin;
        Vec3 cur_max = emax;

        // 2b. Ride supporting moving platforms/trains/elevators and func_conveyor belts (F20, MOVETYPE_PUSHSTEP)
        i32 support_mover_id = -1;
        Vec3 support_delta{};
        f32 support_top_z = -1e9f;
        f32 carry_x = 0.0f;
        f32 carry_y = 0.0f;
        if (dt > 0.0f) {
            for (const auto& other : entities_) {
                if (other.id == ent.id || other.killed || other.broken) continue;
                if (other.kind == BrushEntityKind::Conveyor) {
                    Vec3 cmin{}, cmax{};
                    entity_world_aabb(other, cmin, cmax);
                    const bool horiz = (cur_min.x <= cmax.x && cur_max.x >= cmin.x &&
                                        cur_min.y <= cmax.y && cur_max.y >= cmin.y);
                    const bool on_belt = other.solid
                        ? (horiz && cur_min.z >= cmax.z - 8.0f && cur_min.z <= cmax.z + 8.0f)
                        : aabb_overlaps(cur_min, cur_max, cmin, cmax);
                    if (on_belt) {
                        carry_x += other.move_dir_goldsrc.x * other.speed * dt;
                        carry_y += other.move_dir_goldsrc.y * other.speed * dt;
                    }
                    continue;
                }
                if (!other.solid) continue;
                if (other.kind != BrushEntityKind::Platform &&
                    other.kind != BrushEntityKind::Train &&
                    other.kind != BrushEntityKind::TrackTrain &&
                    other.kind != BrushEntityKind::TrackChange &&
                    other.kind != BrushEntityKind::Door) {
                    continue;
                }
                if (std::abs(other.frame_delta.x) < 1e-6f &&
                    std::abs(other.frame_delta.y) < 1e-6f &&
                    std::abs(other.frame_delta.z) < 1e-6f) {
                    continue;
                }
                Vec3 mmin{}, mmax{};
                entity_world_aabb(other, mmin, mmax);
                const Vec3 prev_mmin = math::sub(mmin, other.frame_delta);
                const Vec3 prev_mmax = math::sub(mmax, other.frame_delta);
                if (cur_min.x <= prev_mmax.x && cur_max.x >= prev_mmin.x &&
                    cur_min.y <= prev_mmax.y && cur_max.y >= prev_mmin.y) {
                    const f32 z_tol = std::max(8.0f, std::abs(other.frame_delta.z) + 4.0f);
                    if (cur_min.z >= prev_mmax.z - z_tol && cur_min.z <= prev_mmax.z + 8.0f &&
                        mmax.z > support_top_z) {
                        support_mover_id = other.id;
                        support_delta = other.frame_delta;
                        support_top_z = mmax.z;
                    }
                }
            }
        }

        // Lift with rising supporting mover before horizontal sweep so the mover deck never clips into the crate
        if (support_mover_id > 0 && support_delta.z > 0.0f) {
            const f32 lift_z = move_crate(
                ent, &Vec3::z, sweep_against_world_and_solids(ent, 2, support_delta.z, cur_min, cur_max, support_mover_id));
            cur_min.z += lift_z;
            cur_max.z += lift_z;
        }
        want_x += support_delta.x + carry_x;
        want_y += support_delta.y + carry_y;

        // 3. Swept X then Y displacement (prevents clipping into walls, other crates, or the player)
        f32 move_x = sweep_against_world_and_solids(ent, 0, want_x, cur_min, cur_max, support_mover_id);
        if (use_pulling) {
            move_x = sweep_aabb_vs_aabb_axis(0, move_x, cur_min, cur_max, p_min, p_max, kPlayerSep);
        }
        move_x = move_crate(ent, &Vec3::x, move_x);
        cur_min.x += move_x;
        cur_max.x += move_x;

        f32 move_y = sweep_against_world_and_solids(ent, 1, want_y, cur_min, cur_max, support_mover_id);
        if (use_pulling) {
            move_y = sweep_aabb_vs_aabb_axis(1, move_y, cur_min, cur_max, p_min, p_max, kPlayerSep);
        }
        move_y = move_crate(ent, &Vec3::y, move_y);
        cur_min.y += move_y;
        cur_max.y += move_y;

        // 4. Swept vertical gravity drop against static BSP floor and lower solid crates, or floating in water
        if (dt > 0.0f) {
            const bool riding_up_or_flat = (support_mover_id > 0 && support_delta.z >= 0.0f && cur_min.z <= support_top_z + 1.5f);
            if (!riding_up_or_flat) {
                const auto in_water = [&](f32 z) {
                    return collision != nullptr &&
                           collision->is_in_water({(cur_min.x + cur_max.x) * 0.5f, (cur_min.y + cur_max.y) * 0.5f, z});
                };
                f32 want_z = (support_mover_id > 0 && support_delta.z < 0.0f)
                    ? std::min(support_delta.z - 2.0f, -320.0f * dt)
                    : (-320.0f * dt);
                if (in_water(cur_min.z + 1.0f)) {
                    constexpr f32 kCalm = 1.0f; // Within one unit of its waterline, a crate rests
                    const f32 waterline = cur_min.z + ent.float_depth;
                    const bool floats = ent.float_depth < cur_max.z - cur_min.z;
                    const bool too_deep = floats && in_water(waterline + kCalm);
                    const bool too_high = !floats || !in_water(waterline - kCalm);
                    want_z = too_deep ? 60.0f * dt : too_high ? -60.0f * dt : 0.0f;
                }
                const f32 move_z = sweep_against_world_and_solids(ent, 2, want_z, cur_min, cur_max);
                if (std::abs(move_z) > 1e-4f) {
                    (void)move_crate(ent, &Vec3::z, move_z);
                }
            }
        }

        ent.frame_delta = {
            ent.offset_g.x - old_ofs.x,
            ent.offset_g.y - old_ofs.y,
            ent.offset_g.z - old_ofs.z
        };
        if (ent.id == stands_on) player_at = math::add(player_at, ent.frame_delta);

        const f32 horiz_moved = std::sqrt(move_x * move_x + move_y * move_y);
        if (horiz_moved > 0.05f && ent.cooldown <= 0.0f) {
            ent.cooldown = 0.42f;
            const char* snd = (ent.id % 3 == 0) ? "debris/pushbox1.wav"
                            : (ent.id % 3 == 1) ? "debris/pushbox2.wav"
                                                : "debris/pushbox3.wav";
            sound_events_.push_back({snd, entity_center_yup(ent), 0.72f, 1.0f, true});
        }

        if (std::abs(ent.frame_delta.x) > 1e-5f ||
            std::abs(ent.frame_delta.y) > 1e-5f ||
            std::abs(ent.frame_delta.z) > 1e-5f) {
            emit_dirty_slice(ent);
        }
    }
}

bool WorldSimulation::crate_holds_hull(
    const BrushEntity& crate,
    Vec3 origin_goldsrc,
    u32 hull_index,
    const physics::BspCollisionWorld& collision
) const noexcept {
    // Move the player into the space of the crate at rest, as `door_holds_hull` does. A barrel is rounder than its box.
    physics::DynamicSolidBox rest{};
    rest.mins_goldsrc = math::sub(crate.base_mins_goldsrc, crate.pivot_goldsrc);
    rest.maxs_goldsrc = math::sub(crate.base_maxs_goldsrc, crate.pivot_goldsrc);
    rest.model_index = crate.submodel_index;
    const Vec3 moved = math::add(crate.pivot_goldsrc, current_offset_goldsrc(crate));
    return collision.hull_inside_solid(math::sub(origin_goldsrc, moved), hull_index, rest);
}

bool WorldSimulation::free_player_from_crates(
    Vec3& player_origin_goldsrc,
    Vec3 origin_before_goldsrc,
    i32 ground_entity_id,
    bool player_crouching,
    const physics::BspCollisionWorld& collision
) const noexcept {
    constexpr f32 kMargin = 1.0f;
    const u32 hull = player_crouching ? 3u : 1u;
    const f32 half_h = player_crouching ? 18.0f : 36.0f;
    const auto is_free = [&](Vec3 p) {
        const auto tr = collision.trace_hull(p, p, hull);
        return !tr.start_solid && !tr.all_solid;
    };
    Vec3& p = player_origin_goldsrc;
    bool moved = false;

    for (const auto& ent : entities_) {
        if (ent.killed || ent.kind != BrushEntityKind::Pushable || ent.broken || !ent.solid) {
            continue;
        }
        // The crate under the player carried them into something: they stop there, and the crate goes on without them.
        if (ent.id == ground_entity_id && !is_free(p)) {
            const auto way = collision.trace_hull_ignoring(origin_before_goldsrc, p, hull, ent.id);
            if (!way.start_solid && !way.all_solid && is_free(way.end_pos)) {
                p = way.end_pos;
                moved = true;
            }
        }
        if (!crate_holds_hull(ent, p, hull, collision)) {
            continue;
        }
        // Out of the crate on the shortest way that is free all along.
        Vec3 emin{}, emax{};
        entity_world_aabb(ent, emin, emax);
        std::array<Vec3, 6> ways{{
            {emin.x - 16.0f - kMargin - p.x, 0.0f, 0.0f},
            {emax.x + 16.0f + kMargin - p.x, 0.0f, 0.0f},
            {0.0f, emin.y - 16.0f - kMargin - p.y, 0.0f},
            {0.0f, emax.y + 16.0f + kMargin - p.y, 0.0f},
            {0.0f, 0.0f, emin.z - half_h - kMargin - p.z},
            {0.0f, 0.0f, emax.z + half_h + kMargin - p.z},
        }};
        std::stable_sort(ways.begin(), ways.end(), [](Vec3 a, Vec3 b) { return math::dot(a, a) < math::dot(b, b); });
        for (const Vec3& way : ways) {
            const Vec3 out = math::add(p, way);
            const auto tr = collision.trace_hull_ignoring(p, out, hull, ent.id);
            if (!tr.start_solid && !tr.all_solid && tr.fraction >= 1.0f) {
                p = out;
                moved = true;
                break;
            }
        }
    }
    return moved;
}

} // namespace gsr::world
