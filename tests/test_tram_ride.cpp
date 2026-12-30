// The tram ride of the Half-Life intro (c0a0 to c0a0e): riders keep their place, and the tram keeps its track.

#include "test_harness.hpp"

#include <cmath>
#include <string>
#include <vector>

using namespace gsr;

namespace {

using Keys = std::vector<std::pair<std::string, std::string>>;

std::string text(Vec3 v) {
    return std::to_string(v.x) + " " + std::to_string(v.y) + " " + std::to_string(v.z);
}

// ---------------------------------------------------------------------------------------------------------------------
// Riders, played through whole engine frames in the test chamber
// ---------------------------------------------------------------------------------------------------------------------

// A plate of 240 x 360 x 44 units that drives east at 200 units per second, with the player on top of it.
struct Ride {
    runtime::Engine engine;
    f32 dt = 0.01f;
    int frames_in_solid = 0;

    explicit Ride(f32 frame_time = 0.01f, const std::vector<Keys>& more = {}, const std::string& second_speed = "0") : dt(frame_time) {
        std::string ents;
        const auto add = [&ents](const Keys& keys) {
            ents += "{\n";
            for (const auto& [k, v] : keys) ents += "\"" + k + "\" \"" + v + "\"\n";
            ents += "}\n";
        };
        const Vec3 tram{-40.0f, -300.0f, 0.0f}; // The brush model *4 of the chamber starts at {-460, -180, 0}.
        add({{"classname", "worldspawn"}});
        add({{"classname", "info_player_start"}, {"origin", "-380 -300 84"}, {"angle", "0"}});
        add({{"classname", "path_track"}, {"targetname", "p1"}, {"origin", text(tram)}, {"target", "p2"}});
        add({{"classname", "path_track"}, {"targetname", "p2"}, {"origin", text({tram.x + 130.0f, tram.y, tram.z})}, {"target", "p3"},
             {"speed", second_speed}});
        add({{"classname", "path_track"}, {"targetname", "p3"}, {"origin", text({tram.x + 700.0f, tram.y, tram.z})}});
        add({{"classname", "func_tracktrain"}, {"targetname", "tram"}, {"model", "*4"}, {"origin", text(tram)}, {"target", "p1"},
             {"speed", "200"}, {"startspeed", "200"}, {"orientationtype", "0"}, {"spawnflags", "2"}});
        for (const auto& keys : more) add(keys);
        ents.push_back('\0');
        auto bsp = formats::generate_testchamber_bsp30();
        write_le<i32>(bsp, 4u, static_cast<i32>(bsp.size())); // Lump 0 holds the entities
        write_le<i32>(bsp, 8u, static_cast<i32>(ents.size()));
        bsp.insert(bsp.end(), ents.begin(), ents.end());

        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.enable_gpu_validation = false;
        cfg.load_default_testchamber = false;
        expect(engine.initialize(cfg).ok(), "tram: headless engine starts");
        expect(engine.load_bsp_memory(bsp, {}, "tram.bsp").ok(), "tram: test map loads");
        engine.set_noclip(false);
        run(0.4f);
        expect(engine.player().is_on_ground() && std::abs(engine.world_sim().entity_frame_delta(1).x - 200.0f * dt) < 0.05f,
               "tram: the player stands on a tram that drives");
    }

    void step(const physics::MoveCommand& cmd = {}) {
        engine.step_player(cmd, dt);
        const Vec3 at = engine.player().origin_goldsrc();
        const auto tr = engine.collision().trace_hull(at, at, 1u);
        if (tr.start_solid || tr.all_solid) ++frames_in_solid;
    }
    void run(f32 seconds, const physics::MoveCommand& cmd = {}) {
        for (int i = static_cast<int>(std::lround(seconds / dt)); i > 0; --i) step(cmd);
    }
    // Where the player is, as seen from the tram.
    [[nodiscard]] Vec3 place() const {
        return math::sub(engine.player().origin_goldsrc(), engine.world_sim().entity_offset_by_targetname("tram"));
    }
};

// A block of 48 x 48 x 48 units with its lowest corner at `at`. It rides along if it is near the tram.
Keys block(const std::string& classname, Vec3 at) {
    return {{"classname", classname}, {"targetname", "block"}, {"model", "*6"}, {"origin", text({at.x + 152.0f, at.y + 160.0f, at.z})}};
}

physics::MoveCommand jump_key() {
    physics::MoveCommand cmd{};
    cmd.jump = true;
    return cmd;
}

// One press of the jump key for one frame, then 1.2 seconds. Returns how far the player got away from their place meanwhile.
f32 jump_once(Ride& r) {
    const Vec3 before = r.place();
    const f32 height = before.z;
    f32 away = 0.0f;
    f32 highest = 0.0f;
    r.step(jump_key());
    for (f32 t = 0.0f; t < 1.2f; t += r.dt) {
        r.step();
        const Vec3 now = r.place();
        away = std::max(away, math::length({now.x - before.x, now.y - before.y, 0.0f}));
        highest = std::max(highest, now.z - height);
    }
    expect(highest > 40.0f && r.engine.player().is_on_ground() && r.frames_in_solid == 0, "tram: the player jumps and lands");
    return away;
}

void test_jump_keeps_the_place() {
    for (const f32 fps : {100.0f, 60.0f, 300.0f}) {
        Ride r(1.0f / fps); // At 300 frames per second, the jump itself happens some frames after the key.
        const f32 from = r.engine.player().origin_goldsrc().x;
        expect(jump_once(r) < 1.0f, "tram: a jumping player stays above their place");
        expect(r.engine.player().origin_goldsrc().x - from > 200.0f, "tram: a jumping player moves on with the tram");
    }
    {
        Ride r(0.01f, {block("func_wall_toggle", {-363.0f, -324.0f, 44.0f})}); // Right in front of the player, and it rides along
        expect(jump_once(r) < 1.0f, "tram: a wall in front of a jumping player does not take the speed of the tram away");
    }
    {
        Ride r(0.01f, {}, "60");
        expect(jump_once(r) < 1.0f, "tram: a player who is in the air while the tram brakes stays above their place");
    }
}

void test_held_jump_key_does_not_push() {
    Ride r;
    const Vec3 before = r.place();
    r.run(1.8f, jump_key());
    expect(r.engine.player().is_on_ground() && math::length(math::sub(r.place(), before)) < 1.0f,
           "tram: holding the jump key does not push the player to the front");
}

void test_getting_off() {
    physics::MoveCommand walk{};
    walk.yaw = -math::kPi * 0.5f; // west, off the back at 320 units per second
    walk.forward = 1.0f;
    const auto until_off = [](Ride& r, const physics::MoveCommand& cmd) {
        for (int i = 0; i < 150 && r.engine.player().ride_entity() != 0; ++i) r.step(cmd);
        expect(r.engine.player().ride_entity() == 0 && !r.engine.player().is_on_ground(), "tram: the player gets off");
        return r.engine.player().velocity_goldsrc().x;
    };
    {
        Ride r;
        r.run(0.2f, walk);
        r.step([&] { auto cmd = walk; cmd.jump = true; return cmd; }());
        expect(std::abs(until_off(r, walk) + 120.0f) < 15.0f, "tram: a player who jumps off takes the speed of the tram along");
    }
    {
        Ride r;
        expect(std::abs(until_off(r, walk) + 320.0f) < 15.0f, "tram: a player who only walks off does not");
    }
}

void test_beam_above_the_track() {
    // Only a jumping player is high enough to hit it. The tram drives 10 units per frame, too far to be pushed out again.
    Ride r(0.05f, {block("func_wall", {-250.0f, -324.0f, 130.0f})});
    const Vec3 before = r.place();
    r.step(jump_key());
    r.run(1.2f);
    expect(r.frames_in_solid == 0 && r.place().x < before.x - 10.0f, "tram: it does not carry a jumping player into a beam");
}

// c2a3: the train carried its rider through solid walls.
void test_wall_holds_a_rider_back() {
    for (const f32 fps : {100.0f, 20.0f}) {
        Ride r(1.0f / fps, {block("func_wall", {-250.0f, -324.0f, 60.0f})}); // The tram fits below it, its rider does not
        const Vec3 before = r.place();
        r.run(0.9f);
        const f32 x = r.engine.player().origin_goldsrc().x;
        expect(r.frames_in_solid == 0 && x < -265.0f && x > -275.0f, "tram: a wall holds a rider back");
        expect(r.place().x < before.x - 50.0f && r.engine.player_health() == 100, "tram: and the tram drives on under them");
    }
}

void test_jump_off_a_conveyor() {
    const auto bsp = formats::generate_testchamber_bsp30();
    physics::BspCollisionWorld world;
    expect(world.load_from_bsp30(bsp).ok(), "tram: chamber for the conveyor loads");
    physics::PlayerMove player;
    player.spawn_at_yup(physics::BspCollisionWorld::goldsrc_to_yup({0.0f, -300.0f, 64.0f}), 0.0f);
    for (int i = 0; i < 40; ++i) player.step(world, {}, 0.01f);
    const f32 from = player.origin_goldsrc().x;
    player.set_base_velocity_goldsrc({160.0f, 0.0f, 0.0f});
    player.step(world, jump_key(), 0.01f);
    expect(player.last_events().jumped && std::abs(player.velocity_goldsrc().x - 160.0f) < 0.1f &&
               std::abs(player.origin_goldsrc().x - from - 1.6f) < 0.1f,
           "tram: the speed of a conveyor moves a jumping player once, not twice");
}

// ---------------------------------------------------------------------------------------------------------------------
// The tram on its track
// ---------------------------------------------------------------------------------------------------------------------

struct Track {
    formats::BspWorldMesh mesh;
    world::WorldSimulation sim;

    void add(const Keys& keys) {
        formats::BspEntityData e{};
        for (const auto& [k, v] : keys) e.kv[k] = v;
        e.classname = e.kv["classname"];
        mesh.entities.push_back(std::move(e));
    }
    void point(const std::string& name, Vec3 at, const std::string& next, Keys more = {}) {
        Keys keys{{"classname", "path_track"}, {"targetname", name}, {"origin", text(at)}, {"target", next}};
        keys.insert(keys.end(), more.begin(), more.end());
        add(keys);
    }
    void box(Vec3 mins, Vec3 maxs) {
        formats::BspSubmodelSpan sm{};
        sm.model_index = static_cast<u32>(mesh.submodels.size()) + 1u;
        sm.mins_goldsrc = mins;
        sm.maxs_goldsrc = maxs;
        mesh.submodels.push_back(sm);
    }
    void tram(const std::string& start) {
        box({-60.0f, -30.0f, -40.0f}, {60.0f, 30.0f, 40.0f}); // Centered, so its offset is its place.
        add({{"classname", "func_tracktrain"}, {"targetname", "tram"}, {"model", "*" + std::to_string(mesh.submodels.size())},
             {"target", start}, {"speed", "200"}, {"startspeed", "200"}, {"wheels", "40"}, {"spawnflags", "2"}});
    }
    void load() { sim.load_from_world(mesh); }
    void run(f32 seconds) {
        for (int i = static_cast<int>(std::lround(seconds * 100.0f)); i > 0; --i) step();
    }
    void step() { sim.step({0.0f, -4000.0f, 0.0f}, {0.0f, 0.0f, 4000.0f}, {1.0f, 0.0f, 0.0f}, false, 0.01f); }
    [[nodiscard]] Vec3 at() const { return sim.entity_offset_by_targetname("tram"); }
    [[nodiscard]] bool near(Vec3 p) const { return math::length(math::sub(at(), p)) < 3.0f; }
};

// c0a0c: the tram switches itself off at a track point and waits until the forklifts have passed.
void test_tram_waits_and_starts_again() {
    Track t;
    t.point("p1", {0.0f, 0.0f, 0.0f}, "p2");
    t.point("p2", {200.0f, 0.0f, 0.0f}, "p3", {{"message", "wait_mm"}});
    t.point("p3", {900.0f, 0.0f, 0.0f}, "");
    t.add({{"classname", "multi_manager"}, {"targetname", "wait_mm"}, {"tram", "0"}, {"go_mm", "1"}});
    t.add({{"classname", "multi_manager"}, {"targetname", "go_mm"}, {"tram", "1"}});
    t.tram("p1");
    t.load();
    t.run(2.5f);
    expect(t.near({200.0f, 0.0f, 0.0f}), "tram: it stops at the track point that switches it off");
    t.run(1.5f);
    expect(std::abs(t.at().x - 400.0f) < 10.0f, "tram: it drives on when it is switched on again");
}

// c0a0b and c0a0d: the end of the track calls the elevator under the tram, which turns it towards the lower track.
void test_track_elevator_takes_the_tram() {
    Track t;
    t.point("top1", {-300.0f, 0.0f, 0.0f}, "top2");
    t.point("top2", {0.0f, 0.0f, 0.0f}, "", {{"netname", "lift"}});
    t.point("low1", {0.0f, 0.0f, -300.0f}, "low2");
    t.point("low2", {0.0f, 600.0f, -300.0f}, "");
    t.box({-12.0f, -150.0f, 237.0f}, {12.0f, 150.0f, 253.0f}); // It hangs far above the tram, like on c0a0d.
    t.add({{"classname", "func_trackautochange"}, {"targetname", "lift"}, {"model", "*1"}, {"train", "tram"}, {"toptrack", "top2"},
           {"bottomtrack", "low1"}, {"height", "300"}, {"speed", "300"}, {"rotation", "-90"}});
    t.tram("top1");
    t.load();
    const f32 lift_turned = t.sim.collect_solid_boxes().front().hull_turn_radians;
    expect(std::abs(lift_turned + math::kPi * 0.5f) < 0.01f, "tram: a track elevator is turned while it is at the top");
    t.run(2.2f);
    expect(t.at().z < -50.0f && std::abs(t.at().x) < 1.0f, "tram: the elevator takes the tram that has just stopped on it");
    while (t.at().z > -299.9f && t.sim.is_entity_moving(1)) t.step();
    f32 swing = 0.0f;
    for (int i = 0; i < 150; ++i) {
        t.step();
        if (t.at().y > 0.0f) swing += std::abs(t.sim.entity_yaw_delta(2));
    }
    expect(t.at().y > 100.0f && std::abs(t.at().z + 300.0f) < 1.0f, "tram: it drives on at the bottom");
    expect(swing < 0.1f, "tram: the elevator has turned it into the direction of the lower track");
}

// c0a0e: when the map is loaded directly, the tram starts at the last point of its track, with nothing ahead of it.
void test_tram_at_the_end_of_its_track() {
    Track t;
    t.point("p1", {0.0f, 400.0f, 0.0f}, "P2");
    t.point("p2", {0.0f, 0.0f, 0.0f}, "");
    t.tram("p2");
    t.load();
    expect(t.near({0.0f, 0.0f, 0.0f}), "tram: it starts at the last point of its track");
    expect(std::abs(t.sim.entity_yaw_by_targetname("tram") - math::kPi * 0.5f) < 0.01f, "tram: it stands the way it came in");
    t.run(1.0f);
    expect(std::abs(t.sim.entity_yaw_by_targetname("tram") - math::kPi * 0.5f) < 0.01f, "tram: and it stays like that");
}

// c0a0e: the door of the tram is a train of its own, and the map turns it.
void test_door_of_the_tram_is_turned() {
    const auto door = [](const Keys& turned) {
        Track t;
        t.add({{"classname", "path_corner"}, {"targetname", "c1"}, {"origin", "500 0 0"}});
        t.box({-28.0f, -5.0f, -40.0f}, {28.0f, 5.0f, 40.0f});
        Keys keys{{"classname", "func_train"}, {"targetname", "door"}, {"model", "*1"}, {"target", "c1"}};
        keys.insert(keys.end(), turned.begin(), turned.end());
        t.add(keys);
        t.load();
        t.run(0.5f);
        const auto box = t.sim.collect_solid_boxes().front();
        return Vec3{box.maxs_goldsrc.x - box.mins_goldsrc.x, box.maxs_goldsrc.y - box.mins_goldsrc.y, t.sim.entity_yaw_by_targetname("door")};
    };
    const Vec3 plain = door({}), by_angle = door({{"angle", "90"}}), by_angles = door({{"angles", "0 90 0"}});
    expect(plain.x == 56.0f && plain.z == 0.0f, "tram: a door without an angle stays as it is");
    for (const Vec3 d : {by_angle, by_angles}) {
        expect(std::abs(d.x - 10.0f) < 0.1f && std::abs(d.y - 56.0f) < 0.1f && std::abs(d.z - math::kPi * 0.5f) < 0.01f, "tram: a door with an angle is turned");
    }
}

// c0a0a: the tram arrives far away from the track point where it starts when the map is loaded directly.
void test_tram_stays_on_track_after_level_change() {
    const auto arrive = [](Vec3 at, f32 yaw = math::kPi) { // drives east
        Track t;
        t.add({{"classname", "info_landmark"}, {"targetname", "lm"}, {"origin", "0 0 0"}});
        t.point("p1", {0.0f, 0.0f, 0.0f}, "p2");
        t.point("p2", {400.0f, 0.0f, 0.0f}, "p3", {{"message", "gate"}});
        t.point("p3", {400.0f, 900.0f, 0.0f}, "p4");
        t.point("p4", {900.0f, 900.0f, 0.0f}, "");
        t.tram("p3");
        t.box({2000.0f, 0.0f, 0.0f}, {2010.0f, 90.0f, 90.0f});
        t.add({{"classname", "func_door"}, {"targetname", "gate"}, {"model", "*2"}, {"wait", "-1"}, {"speed", "400"}});
        t.load();
        world::ChangeLevelRequest req{};
        req.has_landmark = true;
        req.landmark_name = "lm";
        req.has_tram = true;
        req.tram_targetname = "tram";
        req.tram_offset_goldsrc = at;
        req.tram_speed = 200.0f;
        req.tram_yaw = yaw;
        Vec3 player{};
        expect(t.sim.apply_landmark_transition(req, player), "tram: level change works");
        return t;
    };
    Track middle = arrive({100.0f, 0.0f, 0.0f});
    middle.run(1.0f);
    expect(middle.near({300.0f, 0.0f, 0.0f}), "tram: after a level change it follows the track it stands on");
    middle.run(1.5f);
    expect(middle.near({400.0f, 200.0f, 0.0f}), "tram: it takes the next corner too");
    expect(middle.sim.entity_state_by_targetname("gate") != world::MoverState::Closed, "tram: it fires the points it passes");

    Track before = arrive({0.0f, -100.0f, 0.0f}, -math::kPi * 0.5f); // drives north
    before.run(1.0f);
    expect(before.near({100.0f, 0.0f, 0.0f}), "tram: it reaches the first point of a track that starts ahead of it");

    Track on_point = arrive({400.0f, 0.0f, 0.0f});
    on_point.run(1.0f);
    expect(on_point.near({400.0f, 200.0f, 0.0f}) && on_point.sim.entity_state_by_targetname("gate") == world::MoverState::Closed,
           "tram: a point that it had reached before the level change does not fire again");

    Track westward = arrive({100.0f, 0.0f, 0.0f}, 0.0f);
    westward.run(0.4f);
    expect(westward.near({20.0f, 0.0f, 0.0f}), "tram: it does not turn around when it drives against the track");
}

} // namespace

void run_tram_ride_tests() {
    test_jump_keeps_the_place();
    test_held_jump_key_does_not_push();
    test_getting_off();
    test_beam_above_the_track();
    test_wall_holds_a_rider_back();
    test_jump_off_a_conveyor();
    test_tram_waits_and_starts_again();
    test_track_elevator_takes_the_tram();
    test_tram_at_the_end_of_its_track();
    test_door_of_the_tram_is_turned();
    test_tram_stays_on_track_after_level_change();
}
