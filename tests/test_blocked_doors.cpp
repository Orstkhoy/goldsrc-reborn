// Doors that meet the player (`CBaseDoor::Blocked`), played through whole engine frames in the test chamber.

#include "test_harness.hpp"

#include <cmath>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>

using namespace gsr;

namespace {

using world::MoverState;

constexpr f32 kDt = 0.01f;
constexpr Vec3 kSpot{0.0f, -300.0f, 36.0f}; // Open floor. A standing player here is 32 x 32 wide and 72 high.

// The brush models of the test chamber are plain boxes, and any of them can be a door.
struct Box {
    u32 model;
    Vec3 mins;
};
constexpr Box kBlock{6u, {-152.0f, -160.0f, 0.0f}};      // 48 x 48 x 48
constexpr Box kSmallBlock{7u, {84.0f, 316.0f, 36.0f}};   // 32 x 20 x 40
constexpr Box kPanel{2u, {-64.0f, 340.0f, 0.0f}};        // 128 x 16 x 112
constexpr Box kFloorPlate{4u, {-460.0f, -180.0f, 0.0f}}; // 240 x 360 x 44

struct Door {
    Box box;
    Vec3 at; // Lowest corner while the door is closed
    std::string keys;
    std::string classname = "func_door";

    [[nodiscard]] Vec3 origin() const { return math::sub(at, box.mins); }
};

std::string text(Vec3 v) {
    return std::to_string(v.x) + " " + std::to_string(v.y) + " " + std::to_string(v.z);
}

struct Chamber {
    runtime::Engine engine;
    int frames_in_solid = 0;

    Chamber(Vec3 player_start, std::initializer_list<Door> doors) {
        std::string ents = "{\n\"classname\" \"worldspawn\"\n}\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"" +
                           text(player_start) + "\"\n\"angle\" \"90\"\n}\n";
        for (const auto& d : doors) {
            ents += "{\n\"classname\" \"" + d.classname + "\"\n\"targetname\" \"d\"\n\"model\" \"*" +
                    std::to_string(d.box.model) + "\"\n\"origin\" \"" + text(d.origin()) + "\"\n" + d.keys + "\n}\n";
        }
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
        expect(engine.initialize(cfg).ok(), "doors: headless engine starts");
        expect(engine.load_bsp_memory(bsp, {}, "doors.bsp").ok(), "doors: test map loads");
        engine.set_noclip(false);
    }

    void fire() { engine.world_sim().fire_target("d"); }
    void step() {
        engine.step_player({}, kDt);
        const auto tr = engine.collision().trace_hull(player(), player(), 1u);
        if (!engine.is_player_dead() && (tr.start_solid || tr.all_solid)) ++frames_in_solid;
    }
    void run(int frames) {
        for (int i = 0; i < frames; ++i) step();
    }
    void run_until_hurt() {
        for (int i = 0; i < 200 && hurt() == 0; ++i) step();
    }
    [[nodiscard]] Vec3 player() const { return engine.player().origin_goldsrc(); }
    // All damage so far. The player starts with 25 armor, and each point of it absorbs 2 points of damage.
    [[nodiscard]] int hurt() const { return 100 - engine.player_health() + 2 * (25 - engine.player_armor()); }
    [[nodiscard]] MoverState state() const { return engine.world_sim().entity_state_by_targetname("d"); }
    [[nodiscard]] bool stands_at(Vec3 p) const { return math::length(math::sub(player(), p)) < 1.0f; }

    // How far a sliding door is away from its closed place.
    [[nodiscard]] Vec3 moved(const Door& d) const {
        for (const auto& solid : engine.world_sim().collect_solid_boxes()) {
            if (solid.model_index == d.box.model) return math::sub(solid.hull_offset_goldsrc, d.origin());
        }
        expect(false, "doors: door is solid");
        return {};
    }
};

// A block 128 units above the player's head that falls to the floor.
Door falling_block(const std::string& keys) {
    return {kBlock, {-24.0f, -324.0f, 200.0f}, "\"angle\" \"-2\"\n\"lip\" \"-152\"\n\"speed\" \"400\"\n" + keys};
}

void test_falling_rock_kills() {
    const Door rock = falling_block("\"wait\" \"-1\"\n\"dmg\" \"10000\"");
    Chamber c(kSpot, {rock});
    c.run(20);
    c.fire();
    f32 lowest = 0.0f;
    for (int i = 0; i < 100 && !c.engine.is_player_dead(); ++i) {
        c.step();
        lowest = std::min(lowest, c.moved(rock).z);
    }
    expect(c.engine.is_player_dead() && c.engine.player_health() == 0, "doors: a falling rock with high dmg kills the player");
    expect(lowest < -120.0f && lowest > -128.5f && c.frames_in_solid == 0, "doors: the rock stops on the player's head");
    c.run(100);
    expect(c.state() == MoverState::Open && std::abs(c.moved(rock).z + 200.0f) < 0.1f,
           "doors: the rock falls to the ground once the player is dead");
}

void test_negative_wait_keeps_pressing() {
    {
        const Door press = falling_block("\"wait\" \"-1\"\n\"dmg\" \"10\"");
        Chamber c(kSpot, {press});
        c.run(20);
        c.fire();
        c.run_until_hurt();
        const f32 height = c.moved(press).z;
        expect(c.hurt() == 10, "doors: a pressing door takes its dmg");
        c.run(4);
        expect(c.hurt() == 50 && c.state() == MoverState::Opening && c.moved(press).z == height,
               "doors: a door with negative wait does not turn around and takes its dmg again and again");
        c.run(20);
        expect(c.engine.is_player_dead(), "doors: pressing kills in the end");
    }
    {
        const Door press = falling_block("\"wait\" \"-1\"");
        Chamber c(kSpot, {press});
        c.run(20);
        c.fire();
        c.run(300);
        expect(c.hurt() == 0 && c.frames_in_solid == 0 && c.stands_at(kSpot) && c.state() == MoverState::Opening,
               "doors: without dmg a pressing door only waits on top of the player");
    }
}

void test_reverses() {
    {
        const Door press = falling_block("\"wait\" \"4\"\n\"dmg\" \"30\"");
        Chamber c(kSpot, {press});
        c.run(20);
        c.fire();
        c.run_until_hurt();
        expect(c.hurt() == 30 && c.state() == MoverState::Closing, "doors: a blocked door takes its dmg and turns around");
        c.run(100);
        expect(c.hurt() == 30 && c.state() == MoverState::Closed && c.moved(press).z == 0.0f,
               "doors: it goes all the way back and hurts only once");
        expect(c.frames_in_solid == 0 && c.stands_at(kSpot), "doors: the player stays free");
    }
    {
        // Starts open (1) and stays where it is until the next trigger (32), like `cavein1_ceil` and `td9`.
        const Door gate{kPanel, {-64.0f, -308.0f, 0.0f},
                        "\"angle\" \"-1\"\n\"wait\" \"4\"\n\"speed\" \"100\"\n\"lip\" \"0\"\n\"spawnflags\" \"33\""};
        Chamber c(kSpot, {gate});
        c.run(20);
        c.fire();
        c.run(30);
        expect(c.state() == MoverState::Closing && c.moved(gate).z < 90.0f, "doors: the gate comes down");
        c.run(100);
        expect(c.state() == MoverState::Open && std::abs(c.moved(gate).z - 112.0f) < 0.1f,
               "doors: a toggle door opens again too, because the map's own wait counts");
        expect(c.hurt() == 0 && c.frames_in_solid == 0 && c.stands_at(kSpot), "doors: a gate without dmg does not hurt");
    }
}

void test_rotating_door() {
    // Swings towards the west wall with the player in between.
    const Door swing{kPanel, {-400.0f, -308.0f, 0.0f},
                     "\"distance\" \"20\"\n\"speed\" \"40\"\n\"wait\" \"2\"\n\"dmg\" \"25\"", "func_door_rotating"};
    const Vec3 spot{-490.0f, -315.0f, 36.0f};
    Chamber c(spot, {swing});
    c.run(20);
    c.fire();
    c.run_until_hurt();
    expect(c.hurt() == 25 && c.state() == MoverState::Closing, "doors: a rotating door is blocked in the same way");
    c.run(100);
    expect(c.hurt() == 25 && c.state() == MoverState::Closed && c.frames_in_solid == 0,
           "doors: a rotating door swings back and lets the player go");
}

void test_paired_doors() {
    // Two halves close on the player, and a third piece moves where nobody stands.
    const std::string keys = "\"speed\" \"100\"\n\"wait\" \"1\"\n";
    const Door left{kBlock, {-100.0f, -324.0f, 0.0f}, keys + "\"angle\" \"0\"\n\"lip\" \"-4\""};
    const Door right{kSmallBlock, {52.0f, -310.0f, 0.0f}, keys + "\"angle\" \"180\"\n\"lip\" \"-20\""};
    const Door far_piece{kPanel, {-64.0f, 200.0f, 0.0f}, keys + "\"angle\" \"-1\"\n\"lip\" \"60\""};
    Chamber c(kSpot, {left, right, far_piece});
    c.run(20);
    c.fire();
    f32 widest = 0.0f;
    f32 out_of_step = 0.0f;
    for (int i = 0; i < 150; ++i) {
        c.step();
        const f32 l = c.moved(left).x;
        widest = std::max(widest, l);
        out_of_step = std::max({out_of_step, std::abs(l + c.moved(right).x), std::abs(l - c.moved(far_piece).z)});
    }
    expect(widest > 34.0f && widest < 37.0f, "doors: both halves reach the player and stop there");
    expect(out_of_step < 0.01f, "doors: pieces with the same name stay in step");
    expect(c.state() == MoverState::Closed && c.moved(left).x == 0.0f && c.moved(right).x == 0.0f && c.moved(far_piece).z == 0.0f,
           "doors: all pieces go back");
    expect(c.hurt() == 0 && c.frames_in_solid == 0 && c.stands_at(kSpot), "doors: the player between them is free");
}

void test_lift_under_ceiling() {
    const Door lift{kFloorPlate, {-120.0f, -480.0f, 0.0f}, "\"angle\" \"-1\"\n\"lip\" \"-216\"\n\"speed\" \"100\"\n\"wait\" \"2\"\n\"dmg\" \"5\""};
    const Vec3 on_top{0.0f, -300.0f, 80.0f + 1.0f / 32.0f}; // As far above the floor as a player who landed there
    Chamber c(on_top, {lift});
    c.run(20);
    c.fire();
    f32 highest = 0.0f;
    for (int i = 0; i < 260; ++i) {
        c.step();
        highest = std::max(highest, c.player().z);
    }
    expect(highest > 280.0f && c.hurt() == 5, "doors: a lift that presses its rider into the ceiling is blocked");
    c.run(260);
    expect(c.state() == MoverState::Closed && c.frames_in_solid == 0 && c.stands_at(on_top),
           "doors: the lift brings its rider down again");
}

// `CFuncPlat::Blocked`: a lift that comes down on the player hurts them a little and goes back up.
void test_lift_comes_down_on_player() {
    for (const char* turn : {"0", "90"}) {
        const Door lift{kFloorPlate, {-120.0f, -480.0f, 200.0f},
                        std::string("\"height\" \"190\"\n\"speed\" \"100\"\n\"spawnflags\" \"1\"\n\"rotation\" \"") + turn + "\"",
                        "func_platrot"};
        Chamber c(kSpot, {lift});
        c.run(20);
        c.fire();
        f32 lowest = 0.0f;
        for (int i = 0; i < 200 && c.state() != MoverState::Opening; ++i) {
            c.step();
            lowest = std::min(lowest, c.moved(lift).z);
        }
        expect(c.state() == MoverState::Opening && lowest < -120.0f, "doors: a lift that meets the player's head turns back");
        expect(c.hurt() <= 2, "doors: a lift only scratches");
        c.run(300);
        expect(c.state() == MoverState::Open && std::abs(c.moved(lift).z) < 1.0f && c.frames_in_solid == 0 && c.stands_at(kSpot),
               "doors: it is up again, and the player stands where they stood");
    }
}

// Everything below must be as it was before blocked doors were handled.
void test_not_blocked() {
    {
        const Door press = falling_block("\"wait\" \"0.5\"\n\"dmg\" \"10000\"");
        Chamber c({300.0f, -400.0f, 36.0f}, {press});
        c.run(20);
        c.fire();
        c.run(25);
        expect(c.state() == MoverState::Opening && std::abs(c.moved(press).z + 100.0f) < 0.1f, "doors: a free door moves at its speed");
        c.run(35);
        expect(c.state() == MoverState::Open && std::abs(c.moved(press).z + 200.0f) < 0.1f, "doors: a free door arrives");
        c.run(100);
        expect(c.state() == MoverState::Closed && c.moved(press).z == 0.0f, "doors: a free door goes back after its wait");
        expect(c.hurt() == 0, "doors: a free door hurts nobody");
    }
    {
        const Door pusher{kBlock, {-80.0f, -324.0f, 0.0f},
                          "\"angle\" \"0\"\n\"lip\" \"-52\"\n\"speed\" \"100\"\n\"wait\" \"-1\"\n\"dmg\" \"50\""};
        Chamber c(kSpot, {pusher});
        c.run(20);
        c.fire();
        c.run(150);
        expect(c.state() == MoverState::Open && std::abs(c.moved(pusher).x - 100.0f) < 0.1f, "doors: a player with room does not stop a door");
        expect(c.player().x > 83.0f && c.player().x < 88.0f && c.hurt() == 0 && c.frames_in_solid == 0,
               "doors: the player is pushed aside unhurt");
    }
    {
        const Door around{kBlock, {-24.0f, -324.0f, 0.0f},
                          "\"angle\" \"-1\"\n\"lip\" \"-152\"\n\"speed\" \"200\"\n\"wait\" \"-1\"\n\"dmg\" \"50\""};
        Chamber c(kSpot, {around});
        c.engine.place_player_goldsrc(kSpot, {}, false); // A map does not start players inside a door
        c.fire();
        c.run(150);
        expect(c.state() == MoverState::Open && c.hurt() == 0, "doors: a door that already held the player moves on and lets them out");
    }
    {
        const Door rock = falling_block("\"wait\" \"-1\"\n\"dmg\" \"10000\"");
        Chamber c(kSpot, {rock});
        c.run(20);
        c.engine.set_noclip(true);
        c.fire();
        c.run(100);
        expect(c.state() == MoverState::Open && c.hurt() == 0, "doors: a noclip player blocks nothing");
    }
}

// The box around a tilted hatch is much larger than the hatch, and here it would press the player against the
// south wall. The hatch itself never comes closer than 58 units.
void test_tilted_hatch() {
    const Vec3 at_wall{0.0f, -494.0f, 36.0f};
    const Door hatch{kPanel, {-64.0f, at_wall.y - 226.0f + 340.0f, -104.0f},
                     "\"distance\" \"60\"\n\"speed\" \"60\"\n\"wait\" \"-1\"\n\"dmg\" \"10000\"\n\"spawnflags\" \"64\"", "func_door_rotating"};
    Chamber c(at_wall, {hatch});
    c.run(20);
    c.fire();
    c.run(150);
    expect(c.state() == MoverState::Open && c.hurt() == 0, "doors: a hatch that swings past the player is not blocked");

    // This one does hit the player, and is blocked like any other door.
    const Door hit{kPanel, {-64.0f, at_wall.y - 273.0f + 340.0f, -186.0f},
                   "\"distance\" \"60\"\n\"speed\" \"60\"\n\"wait\" \"9\"\n\"dmg\" \"30\"\n\"spawnflags\" \"64\"", "func_door_rotating"};
    Chamber d(at_wall, {hit});
    d.run(20);
    d.fire();
    d.run_until_hurt();
    expect(d.hurt() == 30 && d.state() == MoverState::Closing, "doors: a hatch that hits the player deals its dmg and swings back");
    d.frames_in_solid = 0;
    d.run(100);
    expect(d.frames_in_solid == 0 && d.hurt() == 30, "doors: it lets the player go");
}

// The pipe of `c1a4j` and other floors that tilt away under the player. The box around the tilted brush must not hold them.
void test_floor_tilts_away() {
    // Around the X axis, hinged in its middle, and around the Y axis (backwards), hinged 340 units east of the player
    for (const auto& [flags, corner] : {std::pair{"64", Vec3{-120.0f, -380.0f, 150.0f}}, std::pair{"130", Vec3{-120.0f, -480.0f, 150.0f}}}) {
        const Door plate{kFloorPlate, corner,
                         std::string("\"distance\" \"80\"\n\"speed\" \"40\"\n\"wait\" \"-1\"\n\"dmg\" \"5000\"\n\"spawnflags\" \"") + flags + "\"",
                         "func_door_rotating"};
        Chamber c({0.0f, -300.0f, 231.0f}, {plate});
        c.run(30);
        const f32 height = c.player().z;
        c.fire();
        c.run(400);
        expect(c.frames_in_solid == 0 && c.hurt() < 50, "doors: a floor that tilts away does not catch the player");
        expect(height > 229.0f && c.player().z < 40.0f, "doors: the player falls down to the next floor");
    }
}

} // namespace

void run_blocked_door_tests() {
    test_falling_rock_kills();
    test_negative_wait_keeps_pressing();
    test_reverses();
    test_rotating_door();
    test_paired_doors();
    test_lift_under_ceiling();
    test_lift_comes_down_on_player();
    test_not_blocked();
    test_tilted_hatch();
    test_floor_tilts_away();
}
