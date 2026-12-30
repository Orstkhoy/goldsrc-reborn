#include "test_harness.hpp"

#include "gsr/world/world_simulation.hpp"

#include <algorithm>
#include <string>
#include <vector>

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

// The hologram of t0a0d stood there twice, because every model that a map names was a still prop as well.
void test_models_stand_there_once() {
    std::string ents;
    const auto add = [&](const std::string& cls, const std::string& model) {
        ents += "{\n\"classname\" \"" + cls + "\"\n\"origin\" \"0 0 64\"\n\"model\" \"" + model + "\"\n}\n";
    };
    ents += "{\n\"classname\" \"worldspawn\"\n}\n";
    for (const char* cls : {"monster_generic", "monster_furniture", "cycler", "xen_tree", "hostage_entity"}) add(cls, "models/holo.mdl");
    add("cycler_sprite", "models/palm.mdl");
    ents.push_back('\0');
    auto bsp = formats::generate_testchamber_bsp30();
    write_le<i32>(bsp, 4u, static_cast<i32>(bsp.size())); // Lump 0 holds the entities
    write_le<i32>(bsp, 8u, static_cast<i32>(ents.size()));
    bsp.insert(bsp.end(), ents.begin(), ents.end());
    const auto built = formats::build_bsp30_world(bsp);
    expect(built.ok(), "scenery: the test map loads");
    if (!built.ok()) return;
    const auto& props = built.value().studio_props;
    expect(props.size() == 1u && props[0].model_path == "models/palm.mdl", "scenery: only models that nobody else draws are props");
}

void test_parts_of_a_model() {
    formats::Mdl10Model guard;
    guard.indices = {0, 1, 2, 3, 4, 5, 5, 4, 6, 7, 8, 9};
    guard.all_submodel_batches = {{0, 0, 3, 0}, {0, 3, 6, 0}, {0, 9, 3, 0}};
    formats::MdlBodypart body, gun;
    body.submodels = {{"guard", 0, 1}};
    gun.submodels = {{"in the holster", 1, 1}, {"in the hand", 2, 1}, {"blank", 3, 0}};
    guard.bodyparts = {body, gun};
    using V = std::vector<u32>;
    expect(formats::hidden_mdl10_body_vertices(guard, 0) == V{7, 8, 9}, "models: a pistol in the holster is not in the hand");
    expect(formats::hidden_mdl10_body_vertices(guard, 1) == V{3, 4, 5, 6}, "models: a pistol in the hand is not in the holster");
    expect(formats::hidden_mdl10_body_vertices(guard, 2) == V{3, 4, 5, 6, 7, 8, 9}, "models: without a pistol, both are hidden");
}

} // namespace

void run_campaign_scenery_tests() {
    test_models_stand_there_once();
    test_parts_of_a_model();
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
