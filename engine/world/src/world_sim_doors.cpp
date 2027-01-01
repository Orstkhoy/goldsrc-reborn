// Doors and lifts that are blocked by the player, like `CBaseDoor::Blocked` and `CFuncPlat::Blocked` in the public Half-Life SDK.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::world {

namespace {

// A door that ends its way with a tiny step, or slides along the player, can touch them by a rounding error.
// That is no blockade: a step of 1/256 unit gets the player out of it.
bool step_out_of_rounding_error(const physics::BspCollisionWorld& collision, Vec3& origin_goldsrc, u32 hull_index) {
    constexpr f32 kStep = 1.0f / 256.0f;
    for (const Vec3 step : {Vec3{kStep, 0.0f, 0.0f}, Vec3{-kStep, 0.0f, 0.0f}, Vec3{0.0f, kStep, 0.0f},
                            Vec3{0.0f, -kStep, 0.0f}, Vec3{0.0f, 0.0f, kStep}, Vec3{0.0f, 0.0f, -kStep}}) {
        const Vec3 p = math::add(origin_goldsrc, step);
        const auto tr = collision.trace_hull(p, p, hull_index);
        if (!tr.start_solid && !tr.all_solid) {
            origin_goldsrc = p;
            return true;
        }
    }
    return false;
}

} // namespace

f32 WorldSimulation::mover_rotation_deg(const BrushEntity& ent, f32 progress) const noexcept {
    if (ent.kind == BrushEntityKind::TrackChange || ent.kind == BrushEntityKind::Platform) {
        return ent.plat_rotation_deg * progress; // turned at the first stop ("top"), straight at the second one
    }
    return ent.travel_distance * progress;
}

bool WorldSimulation::has_axis_rotation(const BrushEntity& ent) const noexcept {
    if (ent.kind == BrushEntityKind::Platform || ent.kind == BrushEntityKind::TrackChange) {
        return std::abs(ent.plat_rotation_deg) > 1e-4f;
    }
    return ent.kind == BrushEntityKind::DoorRotating ||
           ent.kind == BrushEntityKind::MomentaryRotButton ||
           ent.kind == BrushEntityKind::RotButton ||
           ent.kind == BrushEntityKind::Rotating ||
           ent.kind == BrushEntityKind::Pendulum;
}

bool WorldSimulation::is_yaw_parented_child(const BrushEntity& ent) const noexcept {
    return ent.parent_mover_id > 0 &&
           ent.parent_yaw_follow &&
           !has_axis_rotation(ent) &&
           std::abs(ent.cur_yaw_radians) > 1e-4f;
}

bool WorldSimulation::is_turned_train(const BrushEntity& ent) noexcept {
    const bool steers = (ent.kind == BrushEntityKind::TrackTrain || ent.kind == BrushEntityKind::Vehicle) && ent.yaw_follow;
    return (steers || ent.kind == BrushEntityKind::Train) && std::abs(ent.cur_yaw_radians) > 1e-4f;
}

Vec3 WorldSimulation::current_offset_goldsrc(const BrushEntity& ent) const noexcept {
    if (ent.kind == BrushEntityKind::DoorRotating ||
        ent.kind == BrushEntityKind::MomentaryRotButton ||
        ent.kind == BrushEntityKind::RotButton ||
        ent.kind == BrushEntityKind::StaticSolid ||
        ent.kind == BrushEntityKind::WallToggle ||
        ent.kind == BrushEntityKind::ButtonTarget ||
        ent.kind == BrushEntityKind::Conveyor ||
        ent.kind == BrushEntityKind::TriggerPush ||
        ent.kind == BrushEntityKind::TriggerGravity ||
        ent.kind == BrushEntityKind::TriggerFriction ||
        ent.kind == BrushEntityKind::Rotating ||
        ent.kind == BrushEntityKind::Pendulum ||
        ent.kind == BrushEntityKind::TrainControls ||
        ent.kind == BrushEntityKind::VehicleControls ||
        ent.kind == BrushEntityKind::TankControls ||
        ent.kind == BrushEntityKind::Tank ||
        ent.kind == BrushEntityKind::Train ||
        ent.kind == BrushEntityKind::TrackTrain ||
        ent.kind == BrushEntityKind::Vehicle ||
        ent.kind == BrushEntityKind::Pushable) {
        return ent.offset_g;
    }
    const f32 factor = ((ent.kind == BrushEntityKind::Platform || ent.kind == BrushEntityKind::TrackChange) && ent.plat_starts_bottom)
        ? (ent.progress - 1.0f)
        : ent.progress;
    const f32 d = ent.travel_distance * factor;
    f32 dx = ent.move_dir_goldsrc.x * d;
    f32 dy = ent.move_dir_goldsrc.y * d;
    const f32 dz = ent.move_dir_goldsrc.z * d;
    if (is_yaw_parented_child(ent)) {
        const f32 c = std::cos(ent.cur_yaw_radians);
        const f32 s = std::sin(ent.cur_yaw_radians);
        const f32 rdx = dx * c - dy * s;
        const f32 rdy = dx * s + dy * c;
        dx = rdx;
        dy = rdy;
    }
    return {dx + ent.offset_g.x, dy + ent.offset_g.y, dz + ent.offset_g.z};
}

void WorldSimulation::entity_world_aabb(const BrushEntity& ent, Vec3& out_mins, Vec3& out_maxs) const noexcept {
    const Vec3 ofs = current_offset_goldsrc(ent);
    out_mins = {ent.base_mins_goldsrc.x + ofs.x, ent.base_mins_goldsrc.y + ofs.y, ent.base_mins_goldsrc.z + ofs.z};
    out_maxs = {ent.base_maxs_goldsrc.x + ofs.x, ent.base_maxs_goldsrc.y + ofs.y, ent.base_maxs_goldsrc.z + ofs.z};
    if (is_turned_train(ent)) {
        sim_detail::rotate_aabb_xy(
            ent.base_mins_goldsrc, ent.base_maxs_goldsrc, ent.ref_point, ent.cur_yaw_radians, ofs, out_mins, out_maxs
        );
    } else if (is_yaw_parented_child(ent)) {
        sim_detail::rotate_aabb_xy(
            ent.base_mins_goldsrc, ent.base_maxs_goldsrc, ent.parent_pivot_goldsrc, ent.cur_yaw_radians, ofs, out_mins, out_maxs
        );
    } else if (has_axis_rotation(ent)) {
        const f32 rad = mover_rotation_deg(ent, ent.progress) * math::kPi / 180.0f;
        if (std::abs(rad) > 1e-4f) {
            const f32 c = std::cos(rad);
            const f32 s = std::sin(rad);
            const f32 xs[2] = {ent.base_mins_goldsrc.x - ent.pivot_goldsrc.x, ent.base_maxs_goldsrc.x - ent.pivot_goldsrc.x};
            const f32 ys[2] = {ent.base_mins_goldsrc.y - ent.pivot_goldsrc.y, ent.base_maxs_goldsrc.y - ent.pivot_goldsrc.y};
            const f32 zs[2] = {ent.base_mins_goldsrc.z - ent.pivot_goldsrc.z, ent.base_maxs_goldsrc.z - ent.pivot_goldsrc.z};
            const bool rot_x = std::abs(ent.rot_axis.x) > 0.5f;
            const bool rot_y = std::abs(ent.rot_axis.y) > 0.5f;
            f32 mn_x = 1e9f, mn_y = 1e9f, mn_z = 1e9f;
            f32 mx_x = -1e9f, mx_y = -1e9f, mx_z = -1e9f;
            for (f32 rx : xs) {
                for (f32 ry : ys) {
                    for (f32 rz : zs) {
                        f32 wx = ent.pivot_goldsrc.x + rx + ofs.x;
                        f32 wy = ent.pivot_goldsrc.y + ry + ofs.y;
                        f32 wz = ent.pivot_goldsrc.z + rz + ofs.z;
                        if (rot_x) {
                            wy = ent.pivot_goldsrc.y + ry * c - rz * s + ofs.y;
                            wz = ent.pivot_goldsrc.z + ry * s + rz * c + ofs.z;
                        } else if (rot_y) {
                            wx = ent.pivot_goldsrc.x + rx * c + rz * s + ofs.x;
                            wz = ent.pivot_goldsrc.z - rx * s + rz * c + ofs.z;
                        } else {
                            wx = ent.pivot_goldsrc.x + rx * c - ry * s + ofs.x;
                            wy = ent.pivot_goldsrc.y + rx * s + ry * c + ofs.y;
                        }
                        mn_x = std::min(mn_x, wx); mx_x = std::max(mx_x, wx);
                        mn_y = std::min(mn_y, wy); mx_y = std::max(mx_y, wy);
                        mn_z = std::min(mn_z, wz); mx_z = std::max(mx_z, wz);
                    }
                }
            }
            out_mins = {mn_x, mn_y, mn_z};
            out_maxs = {mx_x, mx_y, mx_z};
        }
    }
}

Vec3 WorldSimulation::entity_center_yup(const BrushEntity& ent) const noexcept {
    Vec3 mn{}, mx{};
    entity_world_aabb(ent, mn, mx);
    const Vec3 center_g{(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f};
    return physics::BspCollisionWorld::goldsrc_to_yup(center_g);
}

void WorldSimulation::emit_dirty_slice(const BrushEntity& ent) {
    if (ent.base_vertices.empty()) return;

    DirtyVertexSlice slice{};
    slice.first_vertex = ent.first_vertex;
    slice.vertices = ent.base_vertices;
    place_vertices(ent, slice.vertices);
    dirty_slices_.push_back(std::move(slice));
}

void WorldSimulation::emit_slice_as_seen(const BrushEntity& ent) {
    if (ent.broken || ent.killed || ent.start_invisible || (ent.kind == BrushEntityKind::WallToggle && !ent.solid)) {
        emit_collapsed_slice(ent);
    } else {
        emit_dirty_slice(ent);
    }
}

std::optional<WorldSimulation::EntityPose> WorldSimulation::entity_pose(i32 entity_id) const {
    const auto ent = std::find_if(entities_.begin(), entities_.end(), [&](const BrushEntity& e) { return e.id == entity_id; });
    if (entity_id <= 0 || ent == entities_.end() || ent->broken || ent->killed || ent->start_invisible ||
        (ent->kind == BrushEntityKind::WallToggle && !ent->solid)) {
        return std::nullopt;
    }
    std::array<formats::BspRenderVertex, 4> corners{}; // The origin, and one unit along each axis
    for (std::size_t i = 1; i < corners.size(); ++i) corners[i].pos[i - 1] = 1.0f;
    place_vertices(*ent, corners);
    const auto at = [&](std::size_t i) { return Vec3{corners[i].pos[0], corners[i].pos[1], corners[i].pos[2]}; };
    return EntityPose{at(0), math::sub(at(1), at(0)), math::sub(at(2), at(0)), math::sub(at(3), at(0))};
}

// Moves vertices from where the map file has them to where the entity is now
void WorldSimulation::place_vertices(const BrushEntity& ent, std::span<formats::BspRenderVertex> vertices) const {
    if (has_axis_rotation(ent)) {
        const f32 rad = mover_rotation_deg(ent, ent.progress) * math::kPi / 180.0f;
        const f32 c = std::cos(rad);
        const f32 s = std::sin(rad);
        const Vec3 pivot_y = physics::BspCollisionWorld::goldsrc_to_yup(ent.pivot_goldsrc);
        const Vec3 ofs_y = physics::BspCollisionWorld::goldsrc_to_yup(current_offset_goldsrc(ent));
        const bool rot_x = std::abs(ent.rot_axis.x) > 0.5f;
        const bool rot_y = std::abs(ent.rot_axis.y) > 0.5f;
        for (auto& v : vertices) {
            const f32 rx = v.pos[0] - pivot_y.x;
            const f32 ry = v.pos[1] - pivot_y.y;
            const f32 rz = v.pos[2] - pivot_y.z;
            const f32 nx = v.normal[0];
            const f32 ny = v.normal[1];
            const f32 nz = v.normal[2];
            if (rot_x) {
                v.pos[1] = pivot_y.y + ry * c - rz * s;
                v.pos[2] = pivot_y.z + ry * s + rz * c;
                v.normal[1] = ny * c - nz * s;
                v.normal[2] = ny * s + nz * c;
            } else if (rot_y) {
                v.pos[0] = pivot_y.x + rx * c + ry * s;
                v.pos[1] = pivot_y.y - rx * s + ry * c;
                v.normal[0] = nx * c + ny * s;
                v.normal[1] = -nx * s + ny * c;
            } else {
                // GoldSrc Z-axis yaw rotation corresponds to Y-axis rotation in Vulkan Y-up
                v.pos[0] = pivot_y.x + rx * c + rz * s;
                v.pos[2] = pivot_y.z - rx * s + rz * c;
                v.normal[0] = nx * c + nz * s;
                v.normal[2] = -nx * s + nz * c;
            }
            v.pos[0] += ofs_y.x;
            v.pos[1] += ofs_y.y;
            v.pos[2] += ofs_y.z;
        }
    } else if (ent.kind == BrushEntityKind::Tank &&
               (std::abs(ent.cur_yaw_radians) > 1e-4f || std::abs(ent.tank_pitch_radians) > 1e-4f)) {
        const f32 cy = std::cos(ent.cur_yaw_radians);
        const f32 sy = std::sin(ent.cur_yaw_radians);
        const f32 cp = std::cos(ent.tank_pitch_radians);
        const f32 sp = std::sin(ent.tank_pitch_radians);
        const Vec3 pivot_y = physics::BspCollisionWorld::goldsrc_to_yup(ent.pivot_goldsrc);
        for (auto& v : vertices) {
            // Pitch in local GoldSrc XY->Z, then yaw around Y-up
            const f32 rx = v.pos[0] - pivot_y.x;
            const f32 ry = v.pos[1] - pivot_y.y;
            const f32 rz = v.pos[2] - pivot_y.z;
            const f32 px = rx * cp - ry * sp;
            const f32 py = rx * sp + ry * cp;
            v.pos[0] = pivot_y.x + px * cy + rz * sy;
            v.pos[1] = pivot_y.y + py;
            v.pos[2] = pivot_y.z - px * sy + rz * cy;
            const f32 nx = v.normal[0] * cp - v.normal[1] * sp;
            const f32 ny = v.normal[0] * sp + v.normal[1] * cp;
            const f32 nz = v.normal[2];
            v.normal[0] = nx * cy + nz * sy;
            v.normal[1] = ny;
            v.normal[2] = -nx * sy + nz * cy;
        }
    } else if (is_turned_train(ent) || is_yaw_parented_child(ent)) {
        const f32 c = std::cos(ent.cur_yaw_radians);
        const f32 s = std::sin(ent.cur_yaw_radians);
        const Vec3 pivot_g = is_yaw_parented_child(ent) ? ent.parent_pivot_goldsrc : ent.ref_point;
        const Vec3 pivot_y = physics::BspCollisionWorld::goldsrc_to_yup(pivot_g);
        const Vec3 ofs_y = physics::BspCollisionWorld::goldsrc_to_yup(current_offset_goldsrc(ent));
        for (auto& v : vertices) {
            const f32 rx = v.pos[0] - pivot_y.x;
            const f32 rz = v.pos[2] - pivot_y.z;
            v.pos[0] = pivot_y.x + rx * c + rz * s + ofs_y.x;
            v.pos[1] = v.pos[1] + ofs_y.y;
            v.pos[2] = pivot_y.z - rx * s + rz * c + ofs_y.z;
            const f32 nx = v.normal[0];
            const f32 nz = v.normal[2];
            v.normal[0] = nx * c + nz * s;
            v.normal[2] = -nx * s + nz * c;
        }
    } else {
        const Vec3 ofs_y = physics::BspCollisionWorld::goldsrc_to_yup(current_offset_goldsrc(ent));
        for (auto& v : vertices) {
            v.pos[0] += ofs_y.x;
            v.pos[1] += ofs_y.y;
            v.pos[2] += ofs_y.z;
        }
    }
}

void WorldSimulation::emit_collapsed_slice(const BrushEntity& ent) {
    if (ent.base_vertices.empty()) return;
    DirtyVertexSlice slice{};
    slice.first_vertex = ent.first_vertex;
    slice.vertices = ent.base_vertices;
    for (auto& v : slice.vertices) {
        v.pos[0] = 0.0f;
        v.pos[1] = -99999.0f;
        v.pos[2] = 0.0f;
    }
    dirty_slices_.push_back(std::move(slice));
}

void WorldSimulation::step_mover_state(BrushEntity& ent, f32 dt) {
    const Vec3 old_offset = current_offset_goldsrc(ent);
    const f32 prev_progress = ent.progress;
    const f32 rate = ent.speed / std::max(1.0f, std::abs(ent.travel_distance));

    bool finished_open = false;
    bool finished_close = false;
    switch (ent.state) {
        case MoverState::Closed:
            if (ent.start_open && !ent.toggle_door && ent.wait_seconds >= 0.0f && ent.wait_timer > 0.0f) {
                ent.wait_timer -= dt;
                if (ent.wait_timer <= 0.0f) {
                    ent.state = MoverState::Opening;
                    if (!ent.sound_open.empty()) {
                        sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.85f, 1.0f, true});
                    }
                }
            }
            break;
        case MoverState::Opening:
            ent.progress = std::min(1.0f, ent.progress + rate * dt);
            if (ent.progress >= 1.0f) {
                ent.state = MoverState::Open;
                ent.wait_timer = ent.wait_seconds;
                if (ent.start_open) ent.start_open_waiting = true;
                finished_open = true;
            }
            break;
        case MoverState::Open:
            if (ent.wait_seconds >= 0.0f && !ent.start_open_waiting && !ent.plat_waiting_at_top) {
                ent.wait_timer -= dt;
                if (ent.wait_timer <= 0.0f) {
                    ent.state = MoverState::Closing;
                    if (!ent.sound_close.empty()) {
                        sound_events_.push_back({ent.sound_close, entity_center_yup(ent), 0.8f, 0.92f, true});
                    }
                }
            }
            break;
        case MoverState::Closing:
            ent.progress = std::max(0.0f, ent.progress - rate * dt);
            if (ent.progress <= 0.0f) {
                ent.state = MoverState::Closed;
                if (ent.start_open && !ent.toggle_door && ent.wait_seconds >= 0.0f) {
                    ent.wait_timer = ent.wait_seconds;
                }
                finished_close = true;
            }
            break;
    }

    if (std::abs(ent.progress - prev_progress) > 1e-5f) {
        const Vec3 new_offset = current_offset_goldsrc(ent);
        ent.frame_delta = {
            new_offset.x - old_offset.x,
            new_offset.y - old_offset.y,
            new_offset.z - old_offset.z
        };
        if (has_axis_rotation(ent)) {
            const f32 ddeg = mover_rotation_deg(ent, ent.progress) - mover_rotation_deg(ent, prev_progress);
            ent.frame_angle_delta_deg = {
                ent.rot_axis.y * ddeg,
                ent.rot_axis.z * ddeg,
                ent.rot_axis.x * ddeg
            };
            if (std::abs(ent.rot_axis.z) > 0.5f) {
                ent.frame_yaw_delta = ddeg * math::kPi / 180.0f;
            }
        }
        emit_dirty_slice(ent);
        if (ent.kind == BrushEntityKind::TrackChange) {
            step_trackchange_carry(ent);
        }
    }

    if (finished_open || finished_close) {
        if (finished_close &&
            (ent.kind == BrushEntityKind::Button || ent.kind == BrushEntityKind::RotButton) &&
            ent.tex_frame != 0u) {
            ent.tex_frame = 0u;
            submodel_tex_frame_events_.push_back({ent.submodel_index, 0u});
        }
        // `netname` is the "fire on close" target. The elevators of the Hazard Course change the level with it, so firing it
        // when a door has opened sent the player back and forth between two maps (#49).
        if (finished_close && (ent.kind == BrushEntityKind::Door || ent.kind == BrushEntityKind::DoorRotating) &&
            !ent.netname.empty()) {
            fire_target(ent.netname);
        }
        if (ent.kind == BrushEntityKind::TrackChange) {
            finish_trackchange(ent, finished_open);
        }
    }
}

bool WorldSimulation::door_holds_hull(
    const BrushEntity& door,
    f32 progress,
    Vec3 origin_goldsrc,
    u32 hull_index,
    const physics::BspCollisionWorld& collision
) const noexcept {
    // Move the player into the space of the closed door instead of moving the door.
    Vec3 p = math::sub(origin_goldsrc, math::add(door.pivot_goldsrc, door.offset_g));
    if (door.kind == BrushEntityKind::Door) {
        p = math::sub(p, math::scale(door.move_dir_goldsrc, door.travel_distance * progress));
    } else if (door.kind == BrushEntityKind::Platform) {
        p = math::sub(p, math::scale(door.move_dir_goldsrc, door.travel_distance * (progress - 1.0f)));
    }
    if (has_axis_rotation(door)) {
        const f32 rad = mover_rotation_deg(door, progress) * math::kPi / 180.0f;
        const f32 c = std::cos(rad);
        const f32 s = std::sin(rad);
        if (std::abs(door.rot_axis.x) > 0.5f) {
            p = {p.x, p.y * c + p.z * s, p.z * c - p.y * s};
        } else if (std::abs(door.rot_axis.y) > 0.5f) {
            p = {p.x * c - p.z * s, p.y, p.x * s + p.z * c};
        } else {
            p = {p.x * c + p.y * s, p.y * c - p.x * s, p.z};
        }
    }
    physics::DynamicSolidBox closed{};
    closed.mins_goldsrc = math::sub(door.base_mins_goldsrc, door.pivot_goldsrc);
    closed.maxs_goldsrc = math::sub(door.base_maxs_goldsrc, door.pivot_goldsrc);
    closed.model_index = door.submodel_index;
    return collision.hull_inside_solid(p, hull_index, closed);
}

void WorldSimulation::undo_door_step(BrushEntity& door) {
    if (door.progress == door.prev_progress) return;
    // A door that arrived in this very frame did not arrive after all.
    door.state = door.progress > door.prev_progress ? MoverState::Opening : MoverState::Closing;
    const Vec3 moved = current_offset_goldsrc(door);
    door.progress = door.prev_progress;
    const Vec3 back = math::sub(current_offset_goldsrc(door), moved);
    door.frame_delta = math::add(door.frame_delta, back);
    door.frame_yaw_delta = 0.0f;
    door.frame_angle_delta_deg = {};
    emit_dirty_slice(door);
    for (auto& rider : entities_) { // Buttons mounted on the door
        if (rider.killed || rider.parent_mover_id != door.id) continue;
        rider.offset_g = math::add(rider.offset_g, back);
        rider.frame_delta = math::add(rider.frame_delta, back);
        emit_dirty_slice(rider);
    }
}

void WorldSimulation::turn_door_around(BrushEntity& door) {
    if (door.state == MoverState::Closed) return;
    const bool opens = door.state == MoverState::Closing;
    door.state = opens ? MoverState::Opening : MoverState::Closing;
    const std::string& sound = opens ? door.sound_open : door.sound_close;
    if (!sound.empty()) {
        sound_events_.push_back({sound, entity_center_yup(door), 0.8f, opens ? 1.0f : 0.92f, true});
    }
}

bool WorldSimulation::block_doors(
    Vec3& player_origin_goldsrc,
    bool player_crouching,
    const physics::BspCollisionWorld& collision
) {
    const auto is_door = [](const BrushEntity& ent) {
        return (ent.kind == BrushEntityKind::Door || ent.kind == BrushEntityKind::DoorRotating ||
                ent.kind == BrushEntityKind::Platform) &&
               !ent.killed && !ent.momentary_driven;
    };
    const u32 hull = player_crouching ? 3u : 1u;
    bool any = false;
    for (auto& door : entities_) {
        if (!is_door(door) || !door.solid || door.progress == door.prev_progress) continue;
        if (!door_holds_hull(door, door.progress, player_origin_goldsrc, hull, collision)) continue;
        // A door that already held the player before it moved may go on, because that can set them free.
        if (door_holds_hull(door, door.prev_progress, last_player_origin_goldsrc_, hull, collision)) continue;
        if (step_out_of_rounding_error(collision, player_origin_goldsrc, hull)) continue;
        if (door.hurt_damage > 0.0f) {
            damage_events_.push_back({door.hurt_damage, false});
        }
        any = true;
        undo_door_step(door);
        if (door.reverses_when_blocked) {
            turn_door_around(door);
        }
        if (door.targetname.empty() || door.kind == BrushEntityKind::Platform) continue;
        for (auto& pair : entities_) {
            if (&pair == &door || pair.kind == BrushEntityKind::Platform || !is_door(pair) || !pair.reverses_when_blocked || pair.targetname != door.targetname) continue;
            undo_door_step(pair);
            turn_door_around(pair);
        }
    }
    return any;
}

} // namespace gsr::world
