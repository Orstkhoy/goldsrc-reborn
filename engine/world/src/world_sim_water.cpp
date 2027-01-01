// Water that rises and falls: a func_water with a name moves like a door, and whoever swims in it notices.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace gsr::world {

using namespace sim_detail;

void WorldSimulation::load_moving_water(BrushEntity water, const formats::BspEntityData& ent) {
    water.kind = BrushEntityKind::Door;
    water.water_index = static_cast<i32>(water_volumes_.size()) - 1;
    water.solid = false;
    water.touch_activatable = false;
    water.use_activatable = false;
    water.move_dir_goldsrc = parse_movedir_from_kv(ent.kv);
    const Vec3 size = {water.base_maxs_goldsrc.x - water.base_mins_goldsrc.x, water.base_maxs_goldsrc.y - water.base_mins_goldsrc.y,
                       water.base_maxs_goldsrc.z - water.base_mins_goldsrc.z};
    water.travel_distance = std::abs(water.move_dir_goldsrc.x) * size.x + std::abs(water.move_dir_goldsrc.y) * size.y +
                            std::abs(water.move_dir_goldsrc.z) * size.z - get_kv_float(ent.kv, "lip", 0.0f);
    const f32 speed = get_kv_float(ent.kv, "speed", 0.0f);
    water.speed = speed > 0.0f ? speed : 100.0f;
    water.wait_seconds = get_kv_float(ent.kv, "wait", 0.0f);
    constexpr i32 kStartOpen = 1;
    constexpr i32 kToggle = 32;
    water.toggle_door = (water.spawnflags & kToggle) != 0;
    if (water.toggle_door) water.wait_seconds = -1.0f;
    if ((water.spawnflags & kStartOpen) != 0) {
        water.start_open = water.start_open_waiting = true;
        water.state = MoverState::Open;
        water.progress = 1.0f;
        emit_dirty_slice(water);
    }
    entities_.push_back(std::move(water));
    move_water();
}

// The volumes in which one swims follow the water that one sees.
void WorldSimulation::move_water() {
    for (const auto& ent : entities_) {
        if (ent.water_index < 0) continue;
        auto& volume = water_volumes_[static_cast<std::size_t>(ent.water_index)];
        Vec3 mins{1e6f, 1e6f, 1e6f}, maxs = mins; // Nowhere, when it is gone
        if (!ent.killed) entity_world_aabb(ent, mins, maxs);
        if (volume.mins_goldsrc.x == mins.x && volume.mins_goldsrc.y == mins.y && volume.mins_goldsrc.z == mins.z) continue;
        volume.mins_goldsrc = mins;
        volume.maxs_goldsrc = maxs;
        water_moved_ = true;
    }
}

} // namespace gsr::world
