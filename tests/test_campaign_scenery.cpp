#include "test_harness.hpp"

#include "gsr/world/world_simulation.hpp"

#include <algorithm>
#include <string>

using namespace gsr;

namespace {

formats::BspWorldMesh garden() {
    formats::BspWorldMesh mesh;
    const auto add = [&](const char* cls, const char* origin, const char* model = "") {
        mesh.entities.push_back({cls, {{"classname", cls}, {"origin", origin}, {"model", model}, {"angles", "0 90 0"}}});
    };
    add("monster_cockroach", "0 0 0");
    add("xen_tree", "200 0 0");
    add("cycler", "400 0 0", "models/filecabinet.mdl");
    add("cycler", "500 0 0", "sprites/steam1.spr");
    add("monster_scientist", "600 0 0");
    add("ammo_9mmarclip", "700 0 0");
    return mesh;
}

const world::NpcEntity* find(const world::WorldSimulation& sim, const std::string& cls) {
    const auto it = std::find_if(sim.npcs().begin(), sim.npcs().end(), [&](const auto& n) { return n.classname == cls; });
    return it == sim.npcs().end() ? nullptr : &*it;
}

} // namespace

void run_campaign_scenery_tests() {
    world::WorldSimulation sim;
    sim.load_from_world(garden());
    const auto* roach = find(sim, "monster_cockroach");
    const auto* tree = find(sim, "xen_tree");
    const auto* cabinet = find(sim, "cycler");
    expect(sim.npcs().size() == 4u && roach != nullptr && tree != nullptr && cabinet != nullptr, "scenery: plants, cockroaches and models are there");
    if (roach == nullptr || tree == nullptr || cabinet == nullptr) return;
    expect(sim.npcs()[0].classname == "monster_scientist", "scenery: it comes last, so that old saved games still fit");
    expect(tree->model_path == "models/tree.mdl" && cabinet->model_path == "models/filecabinet.mdl", "scenery: a model of the map comes before the usual one");

    const auto boxes = sim.collect_solid_boxes();
    const auto blocks_at = [&](f32 x) {
        return std::any_of(boxes.begin(), boxes.end(), [&](const auto& b) { return b.mins_goldsrc.x < x && b.maxs_goldsrc.x > x; });
    };
    expect(!blocks_at(0.0f) && blocks_at(200.0f) && blocks_at(400.0f), "scenery: a tree is in the way, a cockroach is not");
    expect(tree->invulnerable && !roach->invulnerable && roach->health == 1.0f, "scenery: a cockroach dies, a tree does not");
    expect(sim.pickups().size() == 1u && sim.pickups()[0].weapon == world::WeaponId::Mp5, "items: ammo_9mmarclip is ammo for the MP5");

    world::WorldSimulation deathmatch;
    deathmatch.load_from_world(garden(), /*is_deathmatch=*/true, /*allow_monsters=*/false);
    expect(find(deathmatch, "monster_cockroach") == nullptr && find(deathmatch, "xen_tree") != nullptr, "scenery: no monsters in deathmatch, but plants");
}
