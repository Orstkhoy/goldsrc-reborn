// Regression tests for Half-Life 1 campaign movers: START_OPEN doors (F08) and func_plat / func_platrot (F14).

#include "test_harness.hpp"

#include <cmath>

using namespace gsr;

namespace {

formats::BspSubmodelSpan make_mover_submodel(u32 model_index, Vec3 mins, Vec3 maxs, u32 first_vertex, Vec3 origin = {}) {
    formats::BspSubmodelSpan sm{};
    sm.model_index = model_index;
    sm.first_vertex = first_vertex;
    sm.vertex_count = 3u;
    sm.base_origin_goldsrc = origin;
    sm.mins_goldsrc = mins;
    sm.maxs_goldsrc = maxs;
    return sm;
}

void step_away(world::WorldSimulation& sim, int ticks, f32 dt = 0.05f) {
    for (int i = 0; i < ticks; ++i) {
        sim.step({-1000.0f, -1000.0f, 36.0f}, {-1000.0f, 64.0f, 1000.0f}, {1.0f, 0.0f, 0.0f}, false, dt);
    }
}

void test_start_open_func_door_rests_and_closes_on_trigger() {
    formats::BspWorldMesh mesh{};
    mesh.vertices.resize(6u);
    // 64u tall door, lip=0 -> travel_distance = 64u along +Z (angle -1)
    mesh.submodels.push_back(make_mover_submodel(1u, {-32.0f, -8.0f, 0.0f}, {32.0f, 8.0f, 64.0f}, 0u));
    mesh.submodels.push_back(make_mover_submodel(2u, {100.0f, -8.0f, 0.0f}, {164.0f, 8.0f, 64.0f}, 3u));

    mesh.entities.push_back({"func_door", {
        {"classname", "func_door"}, {"targetname", "door_so_wait"}, {"model", "*1"},
        {"angle", "-1"}, {"lip", "0"}, {"speed", "128"}, {"wait", "0.5"},
        {"spawnflags", "1"} // SF_DOOR_START_OPEN
    }});
    mesh.entities.push_back({"func_door", {
        {"classname", "func_door"}, {"targetname", "door_so_stay"}, {"model", "*2"},
        {"angle", "-1"}, {"lip", "0"}, {"speed", "128"}, {"wait", "-1"},
        {"spawnflags", "1"} // SF_DOOR_START_OPEN without TOGGLE
    }});

    world::WorldSimulation sim;
    sim.load_from_world(mesh);

    // 1. Both START_OPEN doors spawn at +64z and MUST stay open on frame 1..N without auto-closing.
    expect(std::abs(sim.entity_offset_by_targetname("door_so_wait").z - 64.0f) < 0.5f,
           "F08: START_OPEN func_door spawns at open position (+64z)");
    expect(std::abs(sim.entity_offset_by_targetname("door_so_stay").z - 64.0f) < 0.5f,
           "F08: wait=-1 START_OPEN func_door spawns at open position (+64z)");

    step_away(sim, 20, 0.05f); // 1.0s > wait=0.5s
    expect(std::abs(sim.entity_offset_by_targetname("door_so_wait").z - 64.0f) < 0.5f,
           "F08: START_OPEN func_door stays open until triggered (no frame-1 auto-close)");
    expect(std::abs(sim.entity_offset_by_targetname("door_so_stay").z - 64.0f) < 0.5f,
           "F08: wait=-1 START_OPEN func_door stays open until triggered");

    // 2. Triggering door_so_wait closes it to 0z, waits 0.5s, then re-opens it to +64z.
    sim.fire_target("door_so_wait");
    step_away(sim, 12, 0.05f); // 0.6s > 64/128 = 0.5s travel -> at closed position (0z)
    expect(std::abs(sim.entity_offset_by_targetname("door_so_wait").z) < 0.5f,
           "F08: triggering START_OPEN func_door moves it to closed position (0z)");

    step_away(sim, 25, 0.05f); // wait 0.5s + 0.5s return -> back to +64z
    expect(std::abs(sim.entity_offset_by_targetname("door_so_wait").z - 64.0f) < 0.5f,
           "F08: START_OPEN func_door re-opens to resting position after wait elapses");

    // 3. Triggering wait=-1 START_OPEN door closes it permanently to 0z (even without TOGGLE flag 32).
    sim.fire_target("door_so_stay");
    step_away(sim, 25, 0.05f);
    expect(std::abs(sim.entity_offset_by_targetname("door_so_stay").z) < 0.5f,
           "F08: wait=-1 START_OPEN func_door closes on trigger and stays closed");
}

void test_start_open_func_door_rotating() {
    formats::BspWorldMesh mesh{};
    mesh.vertices.resize(3u);
    mesh.submodels.push_back(make_mover_submodel(1u, {-32.0f, -8.0f, 0.0f}, {32.0f, 8.0f, 64.0f}, 0u));

    mesh.entities.push_back({"func_door_rotating", {
        {"classname", "func_door_rotating"}, {"targetname", "rot_so"}, {"model", "*1"},
        {"distance", "90"}, {"speed", "180"}, {"wait", "-1"},
        {"spawnflags", "1"} // SF_DOOR_START_OPEN, wait=-1
    }});

    world::WorldSimulation sim;
    sim.load_from_world(mesh);

    expect(std::abs(sim.entity_yaw_by_targetname("rot_so") - math::kPi * 0.5f) < 0.02f,
           "F08: START_OPEN func_door_rotating starts at +90 deg");
    step_away(sim, 10, 0.05f);
    expect(std::abs(sim.entity_yaw_by_targetname("rot_so") - math::kPi * 0.5f) < 0.02f,
           "F08: START_OPEN func_door_rotating stays at +90 deg until triggered");

    sim.fire_target("rot_so");
    step_away(sim, 15, 0.05f);
    expect(std::abs(sim.entity_yaw_by_targetname("rot_so")) < 0.02f,
           "F08: triggering wait=-1 START_OPEN func_door_rotating closes it to 0 deg and keeps it closed");
}

void test_named_func_plat_starts_at_top_and_goes_down_on_call() {
    formats::BspWorldMesh mesh{};
    mesh.vertices.resize(6u);
    mesh.submodels.push_back(make_mover_submodel(1u, {-64.0f, -64.0f, 128.0f}, {64.0f, 64.0f, 144.0f}, 0u));
    mesh.submodels.push_back(make_mover_submodel(2u, {200.0f, -64.0f, 128.0f}, {328.0f, 64.0f, 144.0f}, 3u));

    // Named non-toggle func_plat
    mesh.entities.push_back({"func_plat", {
        {"classname", "func_plat"}, {"targetname", "lift_named"}, {"model", "*1"},
        {"height", "128"}, {"speed", "256"}, {"wait", "0.5"}
    }});
    // Named toggle func_plat (SF_PLAT_TOGGLE = 1)
    mesh.entities.push_back({"func_plat", {
        {"classname", "func_plat"}, {"targetname", "lift_toggle"}, {"model", "*2"},
        {"height", "128"}, {"speed", "256"}, {"spawnflags", "1"}
    }});

    world::WorldSimulation sim;
    sim.load_from_world(mesh);

    // 1. Named platforms spawn at TOP (z offset == 0.0) and stay at top until triggered.
    expect(std::abs(sim.entity_offset_by_targetname("lift_named").z) < 0.5f,
           "F14: named func_plat starts at TOP (offset.z == 0)");
    expect(std::abs(sim.entity_offset_by_targetname("lift_toggle").z) < 0.5f,
           "F14: named toggle func_plat starts at TOP (offset.z == 0)");

    step_away(sim, 20, 0.05f);
    expect(std::abs(sim.entity_offset_by_targetname("lift_named").z) < 0.5f,
           "F14: named non-toggle func_plat waits at TOP until first trigger");

    // 2. First trigger sends named func_plat DOWN to -128z.
    sim.fire_target("lift_named");
    step_away(sim, 15, 0.05f); // 0.75s > 128/256 = 0.5s
    expect(std::abs(sim.entity_offset_by_targetname("lift_named").z + 128.0f) < 0.5f,
           "F14: triggering named func_plat lowers it to BOTTOM (-128z)");

    // 3. Once lowered, stepping onto lift_named at bottom sends it back UP to TOP (0z).
    for (int i = 0; i < 15; ++i) {
        sim.step({0.0f, 0.0f, 52.0f}, {0.0f, 80.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
    }
    expect(std::abs(sim.entity_offset_by_targetname("lift_named").z) < 0.5f,
           "F14: stepping onto lowered named func_plat rides it back UP to TOP (0z)");

    // 4. Named toggle func_plat alternates TOP -> BOTTOM -> TOP on each trigger.
    sim.fire_target("lift_toggle");
    step_away(sim, 15, 0.05f);
    expect(std::abs(sim.entity_offset_by_targetname("lift_toggle").z + 128.0f) < 0.5f,
           "F14: first trigger sends named toggle func_plat to BOTTOM (-128z)");
    sim.fire_target("lift_toggle");
    step_away(sim, 15, 0.05f);
    expect(std::abs(sim.entity_offset_by_targetname("lift_toggle").z) < 0.5f,
           "F14: second trigger returns named toggle func_plat to TOP (0z)");
}

void test_func_platrot_rotates_while_moving() {
    formats::BspWorldMesh mesh{};
    mesh.vertices.resize(6u);
    mesh.submodels.push_back(make_mover_submodel(1u, {-64.0f, -64.0f, 0.0f}, {64.0f, 64.0f, 16.0f}, 0u, {0.0f, 0.0f, 128.0f}));
    mesh.submodels.push_back(make_mover_submodel(2u, {-64.0f, -64.0f, 0.0f}, {64.0f, 64.0f, 16.0f}, 3u, {264.0f, 0.0f, 128.0f}));

    // Named toggle func_platrot rotating 90 deg from TOP (+90 deg) to BOTTOM (0 deg), like the lift of `c1a0b`
    mesh.entities.push_back({"func_platrot", {
        {"classname", "func_platrot"}, {"targetname", "rot_lift"}, {"model", "*1"},
        {"height", "128"}, {"speed", "256"}, {"rotation", "90"}, {"spawnflags", "1"}
    }});
    // Unnamed func_platrot starting at BOTTOM (-128z, 0 deg)
    mesh.entities.push_back({"func_platrot", {
        {"classname", "func_platrot"}, {"targetname", ""}, {"model", "*2"},
        {"height", "128"}, {"speed", "256"}, {"rotation", "90"}
    }});

    world::WorldSimulation sim;
    sim.load_from_world(mesh);

    expect(std::abs(sim.entity_offset_by_targetname("rot_lift").z) < 0.5f &&
           std::abs(sim.entity_yaw_by_targetname("rot_lift") - math::kPi * 0.5f) < 0.02f,
           "F14: named func_platrot starts at TOP (0z), rotated by `rotation` degrees");

    // Check unnamed func_platrot solid box starts straight at bottom (-128z)
    bool found_unnamed_at_bottom = false;
    for (const auto& box : sim.collect_solid_boxes()) {
        if (box.model_index == 2u) {
            found_unnamed_at_bottom =
                std::abs(box.mins_goldsrc.z - 0.0f) < 1.0f &&
                std::abs(box.hull_turn_radians) < 0.02f;
        }
    }
    expect(found_unnamed_at_bottom, "F14: unnamed func_platrot starts at BOTTOM as the map has it");

    // Trigger named func_platrot -> moves down AND turns back to 0 deg
    sim.fire_target("rot_lift");
    step_away(sim, 5, 0.05f); // halfway
    const f32 mid_yaw = sim.entity_yaw_by_targetname("rot_lift");
    expect(mid_yaw > 0.2f && mid_yaw < math::kPi * 0.5f - 0.1f,
           "F14: func_platrot smoothly rotates during travel");

    step_away(sim, 15, 0.05f);
    expect(std::abs(sim.entity_offset_by_targetname("rot_lift").z + 128.0f) < 0.5f &&
           std::abs(sim.entity_yaw_by_targetname("rot_lift")) < 0.02f,
           "F14: named func_platrot finishes at BOTTOM as the map has it");
}

// The lifts of `c1a0b` (-216) and `c4a1e` (-976) go up when they are called.
void test_negative_height_goes_up() {
    formats::BspWorldMesh mesh{};
    mesh.vertices.resize(3u);
    mesh.submodels.push_back(make_mover_submodel(1u, {-64.0f, -64.0f, 0.0f}, {64.0f, 64.0f, 16.0f}, 0u));
    mesh.entities.push_back({"func_platrot", {
        {"classname", "func_platrot"}, {"targetname", "up"}, {"model", "*1"}, {"height", "-976"}, {"speed", "976"}, {"spawnflags", "1"}
    }});
    world::WorldSimulation sim;
    sim.load_from_world(mesh);
    expect(std::abs(sim.entity_offset_by_targetname("up").z) < 0.5f, "movers: a lift with a negative height starts where the map has it");
    sim.fire_target("up");
    step_away(sim, 10, 0.05f);
    sim.fire_target("up");
    step_away(sim, 20, 0.05f);
    expect(std::abs(sim.entity_offset_by_targetname("up").z - 976.0f) < 0.5f, "movers: it goes up when it is called, and finishes its way");
    sim.fire_target("up");
    step_away(sim, 30, 0.05f);
    expect(std::abs(sim.entity_offset_by_targetname("up").z) < 0.5f, "movers: and down again");
}

} // namespace

void run_campaign_mover_tests() {
    test_start_open_func_door_rests_and_closes_on_trigger();
    test_start_open_func_door_rotating();
    test_named_func_plat_starts_at_top_and_goes_down_on_call();
    test_func_platrot_rotates_while_moving();
    test_negative_height_goes_up();
}
