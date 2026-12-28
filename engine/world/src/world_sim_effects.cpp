// Small things that a campaign map does: bubbles in water, particles around a portal, and soda cans from a machine.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace gsr::world {

using namespace sim_detail;

namespace {

constexpr f32 kBubblesSeenFrom = 1500.0f; // Farther away nobody would notice them

} // namespace

// env_funnel: once, when it is triggered. Flag 1 blows the particles away instead of sucking them in.
void WorldSimulation::load_funnel(const formats::BspEntityData& ent) {
    EnvFxEntity fx{};
    fx.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
    if (fx.targetname.empty() || !parse_vec3(get_kv_str(ent.kv, "origin"), fx.origin_goldsrc)) return;
    fx.kind = WorldFxKind::Funnel;
    fx.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
    fx.magnitude = 96.0f; // Particles
    fx.radius = 256.0f;
    fx.duration = 2.0f;
    fx.color_r = 150; fx.color_g = 235; fx.color_b = 140;
    fx.fires_once = true;
    env_fx_.push_back(std::move(fx));
}

// env_bubbles: a volume of water. `density` is how many come at once, and `frequency` how often.
void WorldSimulation::load_bubbles(const formats::BspEntityData& ent, const physics::VolumeBox& box) {
    EnvFxEntity fx{};
    fx.kind = WorldFxKind::Bubbles;
    fx.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
    fx.origin_goldsrc = box.mins_goldsrc;
    fx.size_goldsrc = math::sub(box.maxs_goldsrc, box.mins_goldsrc);
    fx.magnitude = std::clamp(get_kv_float(ent.kv, "density", 2.0f), 1.0f, 12.0f);
    fx.frequency = std::clamp(3.0f / std::max(1.0f, get_kv_float(ent.kv, "frequency", 2.0f)), 0.15f, 3.0f); // Seconds in between
    fx.active = (static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f)) & 1) == 0;
    env_fx_.push_back(std::move(fx));
}

void WorldSimulation::step_bubbles(Vec3 player_goldsrc, f32 dt) {
    for (auto& fx : env_fx_) {
        if (fx.kind != WorldFxKind::Bubbles || fx.killed || !fx.active) continue;
        fx.active_timer -= dt;
        if (fx.active_timer > 0.0f) continue;
        fx.active_timer = fx.frequency;
        const Vec3 top = math::add(fx.origin_goldsrc, fx.size_goldsrc);
        const Vec3 nearest{std::clamp(player_goldsrc.x, fx.origin_goldsrc.x, top.x), std::clamp(player_goldsrc.y, fx.origin_goldsrc.y, top.y),
                           std::clamp(player_goldsrc.z, fx.origin_goldsrc.z, top.z)};
        if (math::length(math::sub(nearest, player_goldsrc)) > kBubblesSeenFrom) continue;
        WorldFxEvent event{};
        event.kind = WorldFxKind::Bubbles;
        event.position_yup = physics::BspCollisionWorld::goldsrc_to_yup(fx.origin_goldsrc);
        event.end_position_yup = physics::BspCollisionWorld::goldsrc_to_yup(top);
        event.magnitude = fx.magnitude;
        fx_events_.push_back(event);
    }
}

void WorldSimulation::load_soda_machine(const formats::BspEntityData& ent) {
    PickupItem can{};
    can.dispenser = to_lower(get_kv_str(ent.kv, "targetname"));
    if (can.dispenser.empty() || !parse_vec3(get_kv_str(ent.kv, "origin"), can.origin_goldsrc)) return;
    can.kind = PickupKind::Health;
    can.amount = 1;
    can.cans_left = std::clamp(static_cast<int>(get_kv_float(ent.kv, "health", 10.0f)), 1, 100);
    can.slot = can.origin_goldsrc;
    can.respawn_timer = kPickupTaken;
    can.in_crate = true;
    pickups_.push_back(std::move(can));
}

} // namespace gsr::world
