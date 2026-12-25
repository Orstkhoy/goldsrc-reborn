// Doors that are blocked by the player, like `CBaseDoor::Blocked` in the public Half-Life SDK (dlls/doors.cpp).

#include "gsr/world/world_simulation.hpp"

#include "gsr/core/math.hpp"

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

bool WorldSimulation::door_holds_hull(
    const BrushEntity& door,
    f32 progress,
    Vec3 origin_goldsrc,
    u32 hull_index,
    const physics::BspCollisionWorld& collision
) const noexcept {
    // Move the player into the space of the closed door instead of moving the door. Unlike the solid boxes used
    // for walking, this is also exact for doors that turn around the X or Y axis.
    Vec3 p = math::sub(origin_goldsrc, math::add(door.pivot_goldsrc, door.offset_g));
    if (door.kind == BrushEntityKind::Door) {
        p = math::sub(p, math::scale(door.move_dir_goldsrc, door.travel_distance * progress));
    } else {
        const f32 rad = door.travel_distance * progress * math::kPi / 180.0f;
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
        return (ent.kind == BrushEntityKind::Door || ent.kind == BrushEntityKind::DoorRotating) &&
               !ent.killed && !ent.momentary_driven;
    };
    const u32 hull = player_crouching ? 3u : 1u;
    bool any = false;
    for (auto& door : entities_) {
        if (!is_door(door) || !door.solid || door.progress == door.prev_progress) continue;
        // For walking, a door that tilts around the X or Y axis is one big box. Stopped halfway, it would lock the
        // player into that box, so it moves on and only deals its damage, twice per second like a trigger_hurt.
        const bool tilts = door.kind == BrushEntityKind::DoorRotating && std::abs(door.rot_axis.z) < 0.5f;
        if (tilts && (door.hurt_damage <= 0.0f || door.cooldown > 0.0f)) continue;
        if (!door_holds_hull(door, door.progress, player_origin_goldsrc, hull, collision)) continue;
        // A door that already held the player before it moved may go on, because that can set them free.
        if (!tilts && door_holds_hull(door, door.prev_progress, last_player_origin_goldsrc_, hull, collision)) continue;
        if (step_out_of_rounding_error(collision, player_origin_goldsrc, hull)) continue;
        if (door.hurt_damage > 0.0f) {
            damage_events_.push_back({door.hurt_damage, false});
        }
        if (tilts) {
            door.cooldown = 0.5f;
            continue;
        }
        any = true;
        undo_door_step(door);
        if (door.reverses_when_blocked) {
            turn_door_around(door);
        }
        if (door.targetname.empty()) continue;
        for (auto& pair : entities_) {
            if (&pair == &door || !is_door(pair) || !pair.reverses_when_blocked || pair.targetname != door.targetname) continue;
            undo_door_step(pair);
            turn_door_around(pair);
        }
    }
    return any;
}

} // namespace gsr::world
