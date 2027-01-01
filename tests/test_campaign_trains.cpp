#include "test_harness.hpp"

#include <cmath>

namespace {

gsr::formats::BspSubmodelSpan make_box_submodel(
    gsr::u32 model_index,
    gsr::u32 first_vertex,
    gsr::Vec3 mins,
    gsr::Vec3 maxs,
    gsr::Vec3 base_origin = {}
) {
    gsr::formats::BspSubmodelSpan sm{};
    sm.model_index = model_index;
    sm.first_vertex = first_vertex;
    sm.vertex_count = 3;
    sm.mins_goldsrc = mins;
    sm.maxs_goldsrc = maxs;
    sm.base_origin_goldsrc = base_origin;
    return sm;
}

// t0a0d and On a Rail: these carts have no func_traincontrols, and are driven from anywhere on them. On t0a0d, a second
// train without an origin brush has the same track. It belongs far away, not into the middle of the cart.
void test_cart_without_controls() {
    using namespace gsr;
    const auto cart = [](const std::string& flags, bool controls) {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_box_submodel(1, 0, {-107.0f, -54.0f, -32.0f}, {109.0f, 54.0f, 0.0f}));
        mesh.submodels.push_back(make_box_submodel(2, 3, {1284.0f, -888.0f, 476.0f}, {1324.0f, -852.0f, 532.0f}));
        mesh.submodels.push_back(make_box_submodel(3, 6, {-80.0f, -20.0f, 0.0f}, {-60.0f, 20.0f, 60.0f}));
        mesh.submodels[0].base_origin_goldsrc = {1341.0f, -848.0f, 476.0f};
        mesh.vertices.resize(9);
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "t1"}, {"origin", "184 -1076 -104"}, {"target", "t2"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "t2"}, {"origin", "184 -2524 -104"}}});
        for (const char* model : {"*1", "*2"}) {
            mesh.entities.push_back({"func_tracktrain", {{"classname", "func_tracktrain"}, {"targetname", "cart"}, {"model", model},
                {"target", "t1"}, {"speed", "200"}, {"height", "40"}, {"wheels", "50"}, {"spawnflags", flags}}});
        }
        if (controls) mesh.entities.push_back({"func_traincontrols", {{"classname", "func_traincontrols"}, {"model", "*3"}, {"target", "cart"}}});
        return mesh;
    };
    const Vec3 look{1.0f, 0.0f, 0.0f};
    const auto drives = [&](world::WorldSimulation& sim, Vec3 at) {
        sim.step(at, physics::BspCollisionWorld::goldsrc_to_yup(at), look, true, 0.01f);
        return sim.is_controlling_vehicle();
    };
    const auto press = [&](const formats::BspWorldMesh& mesh, Vec3 at) {
        world::WorldSimulation sim;
        sim.load_from_world(mesh);
        return drives(sim, at);
    };
    const Vec3 on_it{184.0f, -1150.0f, -28.0f}, beside{184.0f + 80.0f, -1150.0f, -60.0f};
    expect(press(cart("0", false), on_it), "carts: without a control area, a cart is driven from anywhere on it");
    expect(!press(cart("0", false), beside), "carts: but not from beside it");
    expect(!press(cart("2", false), on_it), "carts: and not if the map says that nobody drives it");
    expect(!press(cart("0", true), on_it), "carts: a cart with a control area is driven from there");

    world::WorldSimulation sim;
    sim.load_from_world(cart("0", false));
    int close = 0;
    for (const auto& box : sim.collect_solid_boxes()) close += box.maxs_goldsrc.x > 0.0f && box.mins_goldsrc.x < 400.0f ? 1 : 0;
    expect(close == 1, "carts: a train without an origin brush does not stand in the middle of another one");
    expect(drives(sim, on_it), "carts: the player takes the controls");
    world::VehicleControlInput forward{};
    forward.forward = 1.0f;
    sim.set_vehicle_control_input(forward);
    const Vec3 before = sim.entity_offset_by_targetname("cart");
    Vec3 at = on_it;
    for (int i = 0; i < 100; ++i) {
        sim.step(at, physics::BspCollisionWorld::goldsrc_to_yup(at), look, false, 0.01f);
        at = math::add(on_it, math::sub(sim.entity_offset_by_targetname("cart"), before));
    }
    expect(at.y < on_it.y - 80.0f && std::abs(at.x - on_it.x) < 1.0f, "carts: and it drives along its track");
}

// The lift for people of On A Rail (c2a2e): a `func_train` whose stops are `path_track`s with the flag that closes a track.
// For a `func_train` it means: wait here for the next trigger.
void test_train_between_track_stops() {
    using namespace gsr;
    formats::BspWorldMesh mesh{};
    mesh.submodels.push_back(make_box_submodel(1, 0, {-32.0f, -32.0f, 0.0f}, {32.0f, 32.0f, 8.0f}));
    mesh.vertices.resize(3);
    mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "low"}, {"origin", "0 0 4"}, {"target", "high"}, {"spawnflags", "1"}}});
    mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "high"}, {"origin", "0 0 104"}, {"target", "low"}, {"spawnflags", "1"}}});
    mesh.entities.push_back({"func_train", {{"classname", "func_train"}, {"targetname", "lift"}, {"model", "*1"}, {"target", "low"}, {"speed", "100"}}});
    world::WorldSimulation sim;
    sim.load_from_world(mesh);
    const auto height_after_trigger = [&] {
        sim.fire_target("lift");
        for (int i = 0; i < 60; ++i) sim.step({-300.0f, -300.0f, 36.0f}, {-300.0f, 64.0f, 300.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        return sim.entity_offset_by_targetname("lift").z;
    };
    expect(std::abs(height_after_trigger() - 100.0f) < 1.0f, "trains: a lift between two closed tracks goes up and waits there");
    expect(std::abs(height_after_trigger()) < 1.0f, "trains: and comes down with the next trigger");
}

} // namespace

void run_campaign_train_tests() {
    test_train_between_track_stops();
    using namespace gsr;
    test_cart_without_controls();

    // 1. F09: path_track SF_PATH_DISABLE_TRAIN (8) sets SF_TRACKTRAIN_NOCONTROL (2) without stopping the train,
    // and path_track speed only overrides when NOCONTROL is set.
    {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_box_submodel(1, 0, {-48.0f, -32.0f, 0.0f}, {48.0f, 32.0f, 64.0f}));
        mesh.submodels.push_back(make_box_submodel(2, 3, {-16.0f, -16.0f, 0.0f}, {16.0f, 16.0f, 64.0f}));
        mesh.vertices.resize(6);

        mesh.entities.push_back({"path_track", {
            {"classname", "path_track"}, {"targetname", "pt1"}, {"origin", "0 0 32"}, {"target", "pt2"}
        }});
        // pt2 has speed=300 but NO disable flag -> must NOT override player-controlled speed
        mesh.entities.push_back({"path_track", {
            {"classname", "path_track"}, {"targetname", "pt2"}, {"origin", "40 0 32"}, {"target", "pt3"}, {"speed", "300"}
        }});
        // pt3 has SF_PATH_DISABLE_TRAIN (8) and speed=200 -> dismounts player, locks controls, keeps moving at 200 u/s
        mesh.entities.push_back({"path_track", {
            {"classname", "path_track"}, {"targetname", "pt3"}, {"origin", "80 0 32"}, {"target", "pt4"},
            {"spawnflags", "8"}, {"speed", "200"}
        }});
        mesh.entities.push_back({"path_track", {
            {"classname", "path_track"}, {"targetname", "pt4"}, {"origin", "600 0 32"}
        }});
        mesh.entities.push_back({"func_tracktrain", {
            {"classname", "func_tracktrain"}, {"targetname", "tram"}, {"model", "*1"},
            {"target", "pt1"}, {"speed", "200"}, {"orientationtype", "0"}
        }});
        mesh.entities.push_back({"func_traincontrols", {
            {"classname", "func_traincontrols"}, {"model", "*2"}, {"target", "tram"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        // Mount tram and shift into gear 2 (50% of 200 = 100 u/s)
        const Vec3 look{1.0f, 0.0f, 0.0f};
        sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, look, true, 0.05f);
        expect(sim.is_controlling_vehicle(), "F09: Player mounts controllable func_tracktrain");

        world::VehicleControlInput vin{};
        vin.forward = 1.0f;
        sim.set_vehicle_control_input(vin);
        sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, look, false, 0.05f); // gear 1 (50 u/s)
        // Wait out 0.26s gear shift cooldown while keeping player aboard
        for (int i = 0; i < 6; ++i) {
            const Vec3 ofs = sim.entity_offset_by_targetname("tram");
            sim.step({ofs.x, ofs.y, 36.0f}, {ofs.x, 64.0f, -ofs.y}, look, false, 0.05f);
        }
        // Shift to gear 2 (100 u/s) and release forward input
        vin.forward = 1.0f;
        sim.set_vehicle_control_input(vin);
        {
            const Vec3 ofs = sim.entity_offset_by_targetname("tram");
            sim.step({ofs.x, ofs.y, 36.0f}, {ofs.x, 64.0f, -ofs.y}, look, false, 0.05f);
        }
        vin.forward = 0.0f;
        sim.set_vehicle_control_input(vin);
        expect(sim.controlled_vehicle_gear() == 2, "F09: Train shifted to gear 2 (100 u/s)");

        // Step past pt2 (x=40, speed=300) — player still in control so speed stays ~100 u/s (5u per 0.05s step)
        f32 max_step_dx_after_pt2 = 0.0f;
        for (int i = 0; i < 8; ++i) {
            const Vec3 prev = sim.entity_offset_by_targetname("tram");
            sim.step({prev.x, prev.y, 36.0f}, {prev.x, 64.0f, -prev.y}, look, false, 0.05f);
            const Vec3 cur = sim.entity_offset_by_targetname("tram");
            if (prev.x >= 40.0f && cur.x < 79.0f) {
                max_step_dx_after_pt2 = std::max(max_step_dx_after_pt2, cur.x - prev.x);
            }
        }
        expect(max_step_dx_after_pt2 > 3.0f && max_step_dx_after_pt2 < 7.0f,
               "F09: path_track speed does not override player-controlled func_tracktrain");

        // Continue past pt3 (x=80, SF_PATH_DISABLE_TRAIN | speed=200)
        for (int i = 0; i < 8; ++i) {
            const Vec3 prev = sim.entity_offset_by_targetname("tram");
            sim.step({prev.x, prev.y, 36.0f}, {prev.x, 64.0f, -prev.y}, look, false, 0.05f);
        }
        const f32 x_before = sim.entity_offset_by_targetname("tram").x;
        expect(x_before > 80.0f, "F09: Train passed SF_PATH_DISABLE_TRAIN node");
        expect(!sim.is_controlling_vehicle(), "F09: SF_PATH_DISABLE_TRAIN dismounts player");
        expect(sim.is_entity_moving(1), "F09: SF_PATH_DISABLE_TRAIN keeps train moving instead of stopping dead");

        // Measure next step delta -> should reflect pt3's speed=200 (10u per 0.05s step) now that NOCONTROL is set
        sim.step({x_before, 0.0f, 36.0f}, {x_before, 64.0f, 0.0f}, look, false, 0.05f);
        const f32 x_after = sim.entity_offset_by_targetname("tram").x;
        expect(std::abs((x_after - x_before) - 10.0f) < 0.5f,
               "F09: path_track speed applies once SF_TRACKTRAIN_NOCONTROL is set");

        // Attempt to remount via +use -> denied because SF_TRACKTRAIN_NOCONTROL is latched
        sim.step({x_after, 0.0f, 36.0f}, {x_after, 64.0f, 0.0f}, look, true, 0.05f);
        expect(!sim.is_controlling_vehicle(), "F09: Player cannot remount train after SF_PATH_DISABLE_TRAIN");
    }

    // 2. F15a: Landmark transition applies delta (not double offset_g) to parented tram children.
    {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_box_submodel(1, 0, {-64.0f, -48.0f, 0.0f}, {64.0f, 48.0f, 96.0f}));
        mesh.submodels.push_back(make_box_submodel(2, 3, {48.0f, -24.0f, 4.0f}, {60.0f, 24.0f, 84.0f}));
        mesh.vertices.resize(6);

        mesh.entities.push_back({"info_landmark", {{"classname", "info_landmark"}, {"targetname", "lm1"}, {"origin", "0 0 0"}}});
        // Tram ref_point is (0, 0, 48); pt1 at (100, 0, 48) gives initial spawn offset_g = (100, 0, 0)
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt1"}, {"origin", "100 0 48"}, {"target", "pt2"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt2"}, {"origin", "400 0 48"}}});
        mesh.entities.push_back({"func_tracktrain", {
            {"classname", "func_tracktrain"}, {"targetname", "tram"}, {"model", "*1"},
            {"target", "pt1"}, {"speed", "100"}, {"orientationtype", "0"}
        }});
        mesh.entities.push_back({"func_door", {
            {"classname", "func_door"}, {"targetname", "tram_door"}, {"model", "*2"}, {"speed", "80"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);
        expect(std::abs(sim.entity_offset_by_targetname("tram_door").x - 100.0f) < 0.25f,
               "F15: Parented tram door inherits initial tram spawn offset on load");

        world::ChangeLevelRequest req{};
        req.has_landmark = true;
        req.landmark_name = "lm1";
        req.player_offset_goldsrc = {200.0f, 0.0f, 36.0f};
        req.has_tram = true;
        req.tram_targetname = "tram";
        req.tram_offset_goldsrc = {200.0f, 0.0f, 48.0f}; // Desired tram offset_g = (200, 0, 0)
        req.tram_speed = 0.0f;
        req.tram_yaw = 0.0f;
        Vec3 out_player{};
        expect(sim.apply_landmark_transition(req, out_player), "F15: Landmark transition succeeded");

        const Vec3 tram_ofs = sim.entity_offset_by_targetname("tram");
        const Vec3 door_ofs = sim.entity_offset_by_targetname("tram_door");
        expect(std::abs(tram_ofs.x - 200.0f) < 0.25f, "F15: Tram positioned at target landmark offset (200, 0, 0)");
        expect(std::abs(door_ofs.x - 200.0f) < 0.25f,
               "F15: Parented tram door matches tram offset (200, 0, 0) without double-counting initial offset (300)");
    }

    // 3. F15b: Parented tram door vertices, solid AABB/hull yaw, and func_traincontrols rotate with tram yaw.
    {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_box_submodel(1, 0, {-64.0f, -48.0f, 0.0f}, {64.0f, 48.0f, 96.0f}));
        mesh.submodels.push_back(make_box_submodel(2, 3, {48.0f, -12.0f, 4.0f}, {56.0f, 12.0f, 84.0f}));
        mesh.submodels.push_back(make_box_submodel(3, 6, {40.0f, -12.0f, 0.0f}, {56.0f, 12.0f, 64.0f}));
        mesh.vertices.resize(9);
        // Set door vertex 3 at GoldSrc (52, 0, 40) -> Y-up (52, 40, 0)
        mesh.vertices[3].pos[0] = 52.0f;
        mesh.vertices[3].pos[1] = 40.0f;
        mesh.vertices[3].pos[2] = 0.0f;

        // Track heading +Y (dx=0, dy=200) -> cur_yaw_radians = atan2(200, 0) + pi = -pi/2 (-90 deg)
        // Rotating GoldSrc (52, 0) by -pi/2 around (0, 0) yields GoldSrc (0, -52) -> Y-up (0, 40, +52)!
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt1"}, {"origin", "0 0 48"}, {"target", "pt2"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt2"}, {"origin", "0 200 48"}}});
        mesh.entities.push_back({"func_tracktrain", {
            {"classname", "func_tracktrain"}, {"targetname", "tram"}, {"model", "*1"},
            {"target", "pt1"}, {"speed", "100"}, {"orientationtype", "1"}
        }});
        mesh.entities.push_back({"func_door", {
            {"classname", "func_door"}, {"targetname", "tram_door"}, {"model", "*2"}, {"speed", "80"}
        }});
        mesh.entities.push_back({"func_traincontrols", {
            {"classname", "func_traincontrols"}, {"model", "*3"}, {"target", "tram"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        const auto boxes = sim.collect_solid_boxes();
        expect(boxes.size() == 2u, "F15: Tram and parented door both emit solid boxes");
        const auto& door_box = boxes[1];
        expect(std::abs(door_box.hull_turn_radians - (-math::kPi * 0.5f)) < 0.02f,
               "F15: Parented door solid box carries tram yaw");
        const f32 door_cx = (door_box.mins_goldsrc.x + door_box.maxs_goldsrc.x) * 0.5f;
        const f32 door_cy = (door_box.mins_goldsrc.y + door_box.maxs_goldsrc.y) * 0.5f;
        expect(std::abs(door_cx) < 1.0f && std::abs(door_cy - (-52.0f)) < 1.0f,
               "F15: Parented door AABB orbits around tram pivot when turned 90 deg");

        const auto slices = sim.take_dirty_vertex_slices();
        bool found_rotated_door_vtx = false;
        for (const auto& sl : slices) {
            if (sl.first_vertex == 3u && !sl.vertices.empty()) {
                const auto& v = sl.vertices[0];
                // GoldSrc (0, -52, 40) -> Y-up (0, 40, +52)
                if (std::abs(v.pos[0]) < 1.0f && std::abs(v.pos[2] - 52.0f) < 1.0f) {
                    found_rotated_door_vtx = true;
                }
            }
        }
        expect(found_rotated_door_vtx, "F15: Parented door visual vertices rotate around tram pivot");

        // Standing at unrotated controls spot (48, 0, 36) should NOT mount; rotated spot (0, -48, 36) SHOULD mount!
        sim.step({48.0f, 0.0f, 36.0f}, {48.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        expect(!sim.is_controlling_vehicle(),
               "F15: func_traincontrols does not mount at unrotated pre-turn position");
        sim.step({0.0f, -48.0f, 36.0f}, {0.0f, 64.0f, 48.0f}, {0.0f, 0.0f, 1.0f}, false, 0.05f);
        sim.step({0.0f, -48.0f, 36.0f}, {0.0f, 64.0f, 48.0f}, {0.0f, 0.0f, 1.0f}, true, 0.05f);
        expect(sim.is_controlling_vehicle(),
               "F15: func_traincontrols rotates with tram yaw and mounts at rotated position");
    }

    // 4. F26: func_tracktrain/func_train Use toggles moving->stopped, SF_CORNER_TELEPORT teleports straight to
    // flagged corner, and passing trains do NOT auto-open nearby closed doors.
    {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_box_submodel(1, 0, {-32.0f, -32.0f, 0.0f}, {32.0f, 32.0f, 64.0f}));
        mesh.submodels.push_back(make_box_submodel(2, 3, {-16.0f, -16.0f, 0.0f}, {16.0f, 16.0f, 64.0f}));
        mesh.submodels.push_back(make_box_submodel(3, 6, {48.0f, 48.0f, 0.0f}, {80.0f, 80.0f, 96.0f}));
        mesh.vertices.resize(9);

        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "tt1"}, {"origin", "0 0 32"}, {"target", "tt2"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "tt2"}, {"origin", "400 0 32"}}});
        mesh.entities.push_back({"func_tracktrain", {
            {"classname", "func_tracktrain"}, {"targetname", "ttrain"}, {"model", "*1"},
            {"target", "tt1"}, {"speed", "100"}, {"startspeed", "100"}, {"orientationtype", "0"}
        }});

        mesh.entities.push_back({"path_corner", {{"classname", "path_corner"}, {"targetname", "pc1"}, {"origin", "0 0 32"}, {"target", "pc2"}}});
        mesh.entities.push_back({"path_corner", {
            {"classname", "path_corner"}, {"targetname", "pc2"}, {"origin", "1000 0 32"}, {"target", "pc3"}, {"spawnflags", "2"}
        }});
        mesh.entities.push_back({"path_corner", {{"classname", "path_corner"}, {"targetname", "pc3"}, {"origin", "1000 500 32"}}});
        mesh.entities.push_back({"func_train", {
            {"classname", "func_train"}, {"targetname", "tp_train"}, {"model", "*2"},
            {"target", "pc1"}, {"speed", "100"}
        }});

        // Nearby closed named door within 64 units of ttrain (must NOT auto-open!)
        mesh.entities.push_back({"func_door", {
            {"classname", "func_door"}, {"targetname", "side_door"}, {"model", "*3"}, {"speed", "80"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        // Step ttrain past side_door
        for (int i = 0; i < 12; ++i) {
            sim.step({-300.0f, -300.0f, 36.0f}, {-300.0f, 64.0f, 300.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(sim.is_entity_moving(1), "F26: func_tracktrain starts moving with startspeed");
        expect(sim.entity_state_by_targetname("side_door") == world::MoverState::Closed,
               "F26: Passing func_tracktrain does not auto-open nearby closed func_door");

        // Trigger moving func_tracktrain -> toggles OFF
        sim.fire_target("ttrain");
        sim.step({-300.0f, -300.0f, 36.0f}, {-300.0f, 64.0f, 300.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(!sim.is_entity_moving(1), "F26: Triggering moving func_tracktrain stops it");

        // Trigger again -> resumes moving
        sim.fire_target("ttrain");
        sim.step({-300.0f, -300.0f, 36.0f}, {-300.0f, 64.0f, 300.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(sim.is_entity_moving(1), "F26: Triggering stopped func_tracktrain resumes it");

        // Trigger func_train -> on first step, next_node is pc2 (SF_CORNER_TELEPORT) -> teleports straight to (1000, 0, 0)
        sim.fire_target("tp_train");
        sim.step({-300.0f, -300.0f, 36.0f}, {-300.0f, 64.0f, 300.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        const Vec3 tp_ofs = sim.entity_offset_by_targetname("tp_train");
        expect(std::abs(tp_ofs.x - 1000.0f) < 1.0f && std::abs(tp_ofs.y) < 1.0f,
               "F26: SF_CORNER_TELEPORT teleports func_train straight to flagged corner (not one corner late)");

        // Trigger moving func_train -> toggles OFF
        sim.fire_target("tp_train");
        sim.step({-300.0f, -300.0f, 36.0f}, {-300.0f, 64.0f, 300.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(!sim.is_entity_moving(2), "F26: Triggering moving func_train stops it");
    }

    // 5. F27: func_trackchange never drags distant train; carries & relinks train aboard; honors ACTIVATETRAIN,
    // DONT_MOVE, and func_trackautochange rules.
    {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_box_submodel(1, 0, {-64.0f, -64.0f, 0.0f}, {64.0f, 64.0f, 16.0f}));    // tc_far
        mesh.submodels.push_back(make_box_submodel(2, 3, {-32.0f, -32.0f, -32.0f}, {32.0f, 32.0f, 32.0f}, {0.0f, 0.0f, 48.0f}));  // train_far
        mesh.submodels.push_back(make_box_submodel(3, 6, {400.0f, -64.0f, 0.0f}, {528.0f, 64.0f, 16.0f}));  // tc_aboard
        mesh.submodels.push_back(make_box_submodel(4, 9, {-32.0f, -32.0f, -32.0f}, {32.0f, 32.0f, 32.0f}, {464.0f, 0.0f, 48.0f})); // train_aboard
        mesh.submodels.push_back(make_box_submodel(5, 12, {800.0f, -64.0f, 0.0f}, {928.0f, 64.0f, 16.0f})); // tc_auto
        mesh.submodels.push_back(make_box_submodel(6, 15, {-32.0f, -32.0f, -32.0f}, {32.0f, 32.0f, 32.0f}, {864.0f, 0.0f, 48.0f})); // train_auto
        mesh.vertices.resize(18);

        // Distant train parked at x = -500 (500u away from tc_far at x = 0)
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "far_p"}, {"origin", "-500 0 48"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "far_bot"}, {"origin", "0 0 -80"}, {"target", "far_bot2"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "far_bot2"}, {"origin", "200 0 -80"}}});
        mesh.entities.push_back({"func_trackchange", {
            {"classname", "func_trackchange"}, {"targetname", "tc_far"}, {"model", "*1"},
            {"train", "train_far"}, {"toptrack", "far_p"}, {"bottomtrack", "far_bot"},
            {"height", "128"}, {"speed", "256"}, {"spawnflags", "1"} // ACTIVATETRAIN
        }});
        mesh.entities.push_back({"func_tracktrain", {
            {"classname", "func_tracktrain"}, {"targetname", "train_far"}, {"model", "*2"},
            {"target", "far_p"}, {"speed", "100"}, {"orientationtype", "0"}
        }});

        // Stopped train aboard tc_aboard (NO ACTIVATETRAIN flag -> relinks to ab_bot without auto-starting)
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "ab_top"}, {"origin", "464 0 48"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "ab_bot"}, {"origin", "464 0 -80"}, {"target", "ab_bot2"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "ab_bot2"}, {"origin", "700 0 -80"}}});
        mesh.entities.push_back({"func_trackchange", {
            {"classname", "func_trackchange"}, {"targetname", "tc_aboard"}, {"model", "*3"},
            {"train", "train_aboard"}, {"toptrack", "ab_top"}, {"bottomtrack", "ab_bot"},
            {"height", "128"}, {"speed", "256"}, {"spawnflags", "0"}
        }});
        mesh.entities.push_back({"func_tracktrain", {
            {"classname", "func_tracktrain"}, {"targetname", "train_aboard"}, {"model", "*4"},
            {"target", "ab_top"}, {"speed", "100"}, {"orientationtype", "0"}
        }});

        // func_trackautochange with DONT_MOVE (16) -> relinks & auto-activates stopped train aboard without moving Z
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "au_top"}, {"origin", "864 0 48"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "au_bot"}, {"origin", "864 0 48"}, {"target", "au_bot2"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "au_bot2"}, {"origin", "1100 0 48"}}});
        mesh.entities.push_back({"func_trackautochange", {
            {"classname", "func_trackautochange"}, {"targetname", "tc_auto"}, {"model", "*5"},
            {"train", "train_auto"}, {"toptrack", "au_top"}, {"bottomtrack", "au_bot"},
            {"height", "128"}, {"speed", "256"}, {"spawnflags", "16"} // SF_TRACK_DONT_MOVE
        }});
        mesh.entities.push_back({"func_tracktrain", {
            {"classname", "func_tracktrain"}, {"targetname", "train_auto"}, {"model", "*6"},
            {"target", "au_top"}, {"speed", "100"}, {"orientationtype", "0"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        sim.fire_target("tc_far");
        sim.fire_target("tc_aboard");
        sim.fire_target("tc_auto");
        for (int i = 0; i < 20; ++i) {
            sim.step({0.0f, -500.0f, 36.0f}, {0.0f, 64.0f, 500.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }

        const Vec3 tc_far_ofs = sim.entity_offset_by_targetname("tc_far");
        const Vec3 train_far_ofs = sim.entity_offset_by_targetname("train_far");
        expect(std::abs(tc_far_ofs.z - (-128.0f)) < 1.0f, "F27: Empty func_trackchange moves to bottom");
        expect(std::abs(train_far_ofs.z) < 0.5f && !sim.is_entity_moving(2),
               "F27: func_trackchange does not drag or activate a distant train");

        const Vec3 train_aboard_ofs = sim.entity_offset_by_targetname("train_aboard");
        expect(std::abs(train_aboard_ofs.z - (-128.0f)) < 1.0f,
               "F27: func_trackchange carries stopped train aboard down by height");
        expect(!sim.is_entity_moving(4),
               "F27: func_trackchange without SF_TRACK_ACTIVATETRAIN does not auto-start stopped train");
        // Triggering the relinked train now drives it along ab_bot -> ab_bot2 (+X)
        sim.fire_target("train_aboard");
        for (int i = 0; i < 10; ++i) {
            sim.step({0.0f, -500.0f, 36.0f}, {0.0f, 64.0f, 500.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(sim.entity_offset_by_targetname("train_aboard").x > 25.0f,
               "F27: Train carried by func_trackchange is relinked to bottomtrack");

        const Vec3 tc_auto_ofs = sim.entity_offset_by_targetname("tc_auto");
        const Vec3 train_auto_ofs = sim.entity_offset_by_targetname("train_auto");
        expect(std::abs(tc_auto_ofs.z) < 0.5f,
               "F27: func_trackautochange with SF_TRACK_DONT_MOVE stays in place vertically");
        expect(train_auto_ofs.x > 50.0f,
               "F27: func_trackautochange relinks and automatically activates aboard train");
    }
}
