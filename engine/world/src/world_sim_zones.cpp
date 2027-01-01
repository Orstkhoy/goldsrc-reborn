// The zones that move a player: trigger_push, func_conveyor, trigger_gravity, func_friction and trigger_teleport. The engine, the
// server and the correction of a client all ask here, so that they agree where the player ends up.

#include "gsr/physics/player_move.hpp"
#include "gsr/world/world_simulation.hpp"

namespace gsr::world {

physics::ZoneEffects WorldSimulation::zone_effects(const physics::PlayerMove& player, const physics::BspCollisionWorld& collision) const {
    physics::ZoneEffects out{};
    const Vec3 at = player.origin_goldsrc();
    const u32 hull = player.is_crouching() ? 3u : 1u;
    const f32 half_height = player.is_crouching() ? 18.0f : 36.0f;
    const Vec3 mins{at.x - 16.0f, at.y - 16.0f, at.z - half_height};
    const Vec3 maxs{at.x + 16.0f, at.y + 16.0f, at.z + half_height};
    for (const auto& ent : entities_) {
        const bool is_belt = ent.kind == BrushEntityKind::Conveyor;
        const bool is_push = ent.kind == BrushEntityKind::TriggerPush && ent.active && (ent.spawnflags & 1) == 0;
        if (ent.killed || ent.broken) continue;
        if (!is_belt && !is_push && ent.kind != BrushEntityKind::TriggerGravity && ent.kind != BrushEntityKind::TriggerFriction) continue;
        Vec3 emin{}, emax{};
        entity_world_aabb(ent, emin, emax);
        if (is_belt) emax.z += 8.0f; // Who stands on a belt does not touch it
        if (mins.x > emax.x || maxs.x < emin.x || mins.y > emax.y || maxs.y < emin.y || mins.z > emax.z || maxs.z < emin.z) continue;
        if (!is_in_zone(ent, at, at, hull, &collision)) continue;
        if (ent.kind == BrushEntityKind::TriggerGravity) {
            out.gravity_scale = ent.gravity_scale;
        } else if (ent.kind == BrushEntityKind::TriggerFriction) {
            out.friction_scale = ent.friction_scale;
        } else {
            out.push_goldsrc = math::add(out.push_goldsrc, math::scale(ent.move_dir_goldsrc, is_belt ? belt_speed(ent) : ent.speed));
        }
    }
    return out;
}

// Where a teleport sends this player: the floor of its destination.
std::optional<Vec3> WorldSimulation::teleport_of(const physics::PlayerMove& player, const physics::BspCollisionWorld& collision) const {
    const Vec3 at = player.origin_goldsrc();
    for (const auto& ent : entities_) {
        if (ent.killed || ent.kind != BrushEntityKind::TriggerTeleport || ent.target.empty() || !is_master_triggered(ent.master)) continue;
        if (!is_in_zone(ent, at, at, player.is_crouching() ? 3u : 1u, &collision)) continue;
        for (const auto& dest : teleport_dests_) {
            if (dest.targetname == ent.target) return dest.origin_goldsrc;
        }
    }
    return std::nullopt;
}

void WorldSimulation::set_item_there(std::size_t index, bool is_there) {
    if (index >= pickups_.size() || pickups_[index].in_crate) return;
    pickups_[index].respawn_timer = is_there ? 0.0f : 3600.0f; // The server says when it is back
    emit_pickup_slice(pickups_[index], is_there);
}

} // namespace gsr::world
