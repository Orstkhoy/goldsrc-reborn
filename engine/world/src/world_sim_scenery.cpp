// Things on a campaign map that only stand there: the plants of Xen, cockroaches, rats, furniture and lone models.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

namespace gsr::world {

using namespace sim_detail;

namespace {

struct SceneryKind {
    const char* classname;
    const char* model; // Empty: the map names it
    f32 radius;
    f32 height;
    bool solid;
    f32 health;        // 0: it cannot be hurt
};

constexpr SceneryKind kScenery[] = {
    {"monster_cockroach", "models/roach.mdl",         4.0f,   4.0f, false, 1.0f},
    {"monster_rat",       "models/bigrat.mdl",        8.0f,   8.0f, false, 8.0f},
    {"monster_furniture", "",                        16.0f,  72.0f, true,  0.0f},
    {"cycler",            "",                        16.0f,  72.0f, true,  0.0f},
    {"xen_plantlight",    "models/light.mdl",         8.0f,  16.0f, false, 0.0f},
    {"xen_hair",          "models/hair.mdl",          8.0f,  16.0f, false, 0.0f},
    {"xen_tree",          "models/tree.mdl",         30.0f, 188.0f, true,  0.0f},
    {"xen_spore_small",   "models/fungus(small).mdl", 16.0f, 64.0f, true,  0.0f},
    {"xen_spore_medium",  "models/fungus.mdl",       40.0f, 120.0f, true,  0.0f},
    {"xen_spore_large",   "models/fungus(large).mdl", 48.0f, 240.0f, false, 0.0f}, // The player walks below its cap
};

} // namespace

std::optional<NpcEntity> sim_detail::make_scenery(const formats::BspEntityData& ent, i32 id) {
    const std::string cls = to_lower(ent.classname);
    const auto kind = std::find_if(std::begin(kScenery), std::end(kScenery), [&](const SceneryKind& k) { return cls == k.classname; });
    if (kind == std::end(kScenery)) return std::nullopt;
    NpcEntity npc{};
    if (!parse_vec3(get_kv_str(ent.kv, "origin"), npc.origin_goldsrc)) return std::nullopt;
    npc.model_path = get_kv_str(ent.kv, "model");
    if (!to_lower(npc.model_path).ends_with(".mdl")) npc.model_path = kind->model;
    if (npc.model_path.empty()) return std::nullopt;
    npc.id = id;
    npc.classname = cls;
    npc.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
    npc.spawn_origin_goldsrc = npc.origin_goldsrc;
    f32 yaw_deg = get_kv_float(ent.kv, "angle", 0.0f);
    if (Vec3 angles{}; parse_vec3(get_kv_str(ent.kv, "angles"), angles)) yaw_deg = angles.y;
    npc.yaw_radians = yaw_deg * math::kPi / 180.0f;
    npc.body = std::max(0, static_cast<i32>(get_kv_float(ent.kv, "body", 0.0f)));
    npc.radius = kind->radius;
    npc.height = kind->height;
    npc.solid = kind->solid;
    npc.move_speed = 0.0f;
    npc.invulnerable = kind->health <= 0.0f;
    npc.health = npc.max_health = npc.invulnerable ? 1.0f : kind->health;
    return npc;
}

void WorldSimulation::load_scenery(const formats::BspEntityData& ent, bool monsters_allowed) {
    if (!monsters_allowed && to_lower(ent.classname).starts_with("monster_")) return;
    if (auto npc = make_scenery(ent, 10000 + static_cast<i32>(npcs_.size())); npc) npcs_.push_back(std::move(*npc));
}

} // namespace gsr::world
