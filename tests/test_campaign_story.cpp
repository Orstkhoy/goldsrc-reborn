// Things that kept the player from finishing the Hazard Course or the first chapters.

#include "test_harness.hpp"

#include <algorithm>
#include <cmath>
#include <string>

using namespace gsr;

namespace {

formats::BspSubmodelSpan box_model(u32 index, Vec3 mins, Vec3 maxs, u32 first_vertex) {
    formats::BspSubmodelSpan sm{};
    sm.model_index = index;
    sm.first_vertex = first_vertex;
    sm.vertex_count = 3u;
    sm.mins_goldsrc = mins;
    sm.maxs_goldsrc = maxs;
    return sm;
}

void wait(world::WorldSimulation& sim, f32 seconds) {
    for (f32 t = 0.0f; t < seconds; t += 0.02f) {
        sim.step({-3000.0f, -3000.0f, 36.0f}, {-3000.0f, 64.0f, 3000.0f}, {1.0f, 0.0f, 0.0f}, false, 0.02f);
    }
}

// #49: the elevators of `t0a0c` and `t0a0d` change the level when their doors have closed.
void test_door_fires_when_it_has_closed() {
    formats::BspWorldMesh mesh{};
    mesh.vertices.resize(6u);
    mesh.submodels.push_back(box_model(1u, {0.0f, 0.0f, 0.0f}, {64.0f, 8.0f, 64.0f}, 0u));
    mesh.submodels.push_back(box_model(2u, {200.0f, 0.0f, 0.0f}, {264.0f, 8.0f, 64.0f}, 3u));
    mesh.entities.push_back({"func_door", {
        {"classname", "func_door"}, {"targetname", "elevator"}, {"model", "*1"}, {"angle", "-1"}, {"lip", "0"},
        {"speed", "200"}, {"wait", "-1"}, {"spawnflags", "32"}, {"netname", "next_level"}
    }});
    mesh.entities.push_back({"func_door", {
        {"classname", "func_door"}, {"targetname", "next_level"}, {"model", "*2"}, {"angle", "-1"}, {"lip", "0"},
        {"speed", "200"}, {"wait", "-1"}, {"spawnflags", "32"}
    }});
    world::WorldSimulation sim;
    sim.load_from_world(mesh);
    sim.fire_target("elevator");
    wait(sim, 1.0f);
    expect(sim.entity_state_by_targetname("elevator") == world::MoverState::Open, "story: the elevator door opens");
    expect(sim.entity_state_by_targetname("next_level") == world::MoverState::Closed, "story (#49): an open door does not change the level");
    sim.fire_target("elevator");
    wait(sim, 1.0f);
    expect(sim.entity_state_by_targetname("next_level") == world::MoverState::Open, "story (#49): a closed door does");
}

// The airlocks of Blast Pit: who comes back to `c1a4b` stands behind a door that was open when the map began.
void test_airlock_way_back() {
    formats::BspWorldMesh mesh{};
    mesh.vertices.resize(6u);
    mesh.submodels.push_back(box_model(1u, {0.0f, 0.0f, 0.0f}, {64.0f, 8.0f, 64.0f}, 0u));
    mesh.submodels.push_back(box_model(2u, {200.0f, 0.0f, 0.0f}, {201.0f, 28.0f, 2.0f}, 3u));
    mesh.entities.push_back({"info_landmark", {{"classname", "info_landmark"}, {"targetname", "here"}, {"origin", "0 0 0"}}});
    mesh.entities.push_back({"func_door", {
        {"classname", "func_door"}, {"targetname", "airlock"}, {"model", "*1"}, {"angle", "270"}, {"lip", "0"},
        {"speed", "200"}, {"wait", "-1"}, {"spawnflags", "33"}, {"netname", "way_out"}
    }});
    mesh.entities.push_back({"trigger_changelevel", {
        {"classname", "trigger_changelevel"}, {"targetname", "way_out"}, {"model", "*2"}, {"map", "other"},
        {"landmark", "here"}, {"changetarget", "airlock"}
    }});
    world::ChangeLevelRequest arrival{};
    arrival.map_name = "this";
    arrival.landmark_name = "here";
    arrival.changetarget = "airlock";
    arrival.has_landmark = true;

    world::WorldSimulation sim;
    sim.load_from_world(mesh);
    expect(sim.entity_state_by_targetname("airlock") == world::MoverState::Open, "story: the airlock is open when the map begins");
    Vec3 player{};
    expect(sim.apply_landmark_transition(arrival, player), "story: the player arrives in the airlock");
    wait(sim, 3.0f);
    expect(sim.entity_state_by_targetname("airlock") == world::MoverState::Open && sim.take_changelevel_request().map_name.empty(),
           "story: the airlock opens and lets the player stay");
    sim.fire_target("airlock");
    wait(sim, 1.0f);
    expect(sim.take_changelevel_request().map_name == "other", "story: closing it changes the level again");

    // A door that belongs to another way out is no airlock of this one.
    arrival.landmark_name = "elsewhere";
    world::WorldSimulation other;
    other.load_from_world(mesh);
    (void)other.apply_landmark_transition(arrival, player);
    wait(other, 1.0f);
    expect(other.take_changelevel_request().map_name == "other", "story: any other door does what its trigger says");
}

// #65: the suit of `c1a0d` is a `world_items` of type 45, and opens the way through its target.
void test_world_items() {
    std::string ents =
        "{\n\"classname\" \"worldspawn\"\n}\n"
        "{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 -300 36\"\n}\n"
        "{\n\"origin\" \"0 -200 20\"\n\"target\" \"hevmaster\"\n\"type\" \"45\"\n\"classname\" \"world_items\"\n}\n"
        "{\n\"origin\" \"64 -200 20\"\n\"type\" \"44\"\n\"classname\" \"world_items\"\n}\n"
        "{\n\"origin\" \"-64 -200 20\"\n\"type\" \"36\"\n\"classname\" \"world_items\"\n}\n";
    ents.push_back('\0');
    auto bsp = formats::generate_testchamber_bsp30();
    write_le<i32>(bsp, 4u, static_cast<i32>(bsp.size()));
    write_le<i32>(bsp, 8u, static_cast<i32>(ents.size()));
    bsp.insert(bsp.end(), ents.begin(), ents.end());

    runtime::Engine engine;
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.enable_gpu_validation = false;
    cfg.load_default_testchamber = false;
    expect(engine.initialize(cfg).ok() && engine.load_bsp_memory(bsp, {}, "world_items.bsp").ok(), "story: the map with world_items loads");
    const auto& items = engine.world_sim().pickups();
    expect(items.size() == 2u, "story (#65): types that the original does not know place nothing");
    const auto suit = std::find_if(items.begin(), items.end(), [](const auto& i) { return i.kind == world::PickupKind::Suit; });
    expect(suit != items.end() && suit->target == "hevmaster", "story (#65): type 45 is the HEV suit, with its target");
    expect(std::any_of(items.begin(), items.end(), [](const auto& i) { return i.kind == world::PickupKind::Battery; }),
           "story: type 44 is a battery");
    engine.shutdown();
}

// #48: the targets of the firing range drive up and down until they are shot. The last one opens the exit.
void test_gun_targets() {
    formats::BspWorldMesh mesh{};
    mesh.vertices.resize(6u);
    mesh.submodels.push_back(box_model(1u, {-16.0f, -2.0f, -16.0f}, {16.0f, 2.0f, 16.0f}, 0u));
    mesh.submodels.push_back(box_model(2u, {200.0f, 0.0f, 0.0f}, {264.0f, 8.0f, 64.0f}, 3u));
    mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "low"}, {"target", "high"}, {"origin", "0 0 0"}}});
    mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "high"}, {"target", "low"}, {"origin", "0 0 80"}}});
    mesh.entities.push_back({"func_guntarget", {
        {"classname", "func_guntarget"}, {"targetname", "target1"}, {"model", "*1"}, {"target", "low"}, {"speed", "100"},
        {"health", "5"}, {"message", "exit"}
    }});
    mesh.entities.push_back({"func_door", {
        {"classname", "func_door"}, {"targetname", "exit"}, {"model", "*2"}, {"angle", "-1"}, {"lip", "0"}, {"speed", "200"}, {"wait", "-1"}
    }});
    world::WorldSimulation sim;
    sim.load_from_world(mesh);
    const auto height = [&] { return sim.entity_offset_by_targetname("target1").z; };
    const i32 id = sim.collect_solid_boxes().at(0).entity_id;
    wait(sim, 0.5f);
    expect(std::abs(height()) < 0.5f, "story (#48): a target waits below until it is called");
    expect(sim.damage_entity(id, 50.0f) && sim.entity_state_by_targetname("exit") == world::MoverState::Closed,
           "story (#48): a target that waits cannot be hit");
    sim.fire_target("target1");
    wait(sim, 0.5f);
    expect(height() > 20.0f, "story (#48): a called target comes up");
    f32 lowest = 80.0f;
    f32 highest = 0.0f;
    for (int i = 0; i < 100; ++i) {
        wait(sim, 0.02f);
        lowest = std::min(lowest, height());
        highest = std::max(highest, height());
    }
    expect(lowest < 5.0f && highest > 75.0f, "story (#48): it keeps moving up and down");
    (void)sim.damage_entity(id, 3.0f);
    expect(sim.entity_state_by_targetname("exit") == world::MoverState::Closed, "story (#48): a light hit is not enough");
    (void)sim.damage_entity(id, 3.0f);
    const f32 stopped_at = height();
    wait(sim, 1.0f);
    expect(std::abs(height() - stopped_at) < 0.1f, "story (#48): a target that was shot stops");
    expect(sim.entity_state_by_targetname("exit") == world::MoverState::Open, "story (#48): it opens the exit");
}

} // namespace

void run_campaign_story_tests() {
    test_door_fires_when_it_has_closed();
    test_airlock_way_back();
    test_world_items();
    test_gun_targets();
}
