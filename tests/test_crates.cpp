// Crates (`func_pushable`) played through whole engine frames in the test chamber, with the map's real collision.

#include "test_harness.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

using namespace gsr;

namespace {

constexpr f32 kDt = 0.01f;
constexpr Vec3 kSpot{0.0f, -300.0f, 36.0f}; // Open floor. A standing player here is 32 x 32 wide and 72 high.
// Half a unit in front of the room's south wall. A player more than two units inside the map itself never gets free.
constexpr Vec3 kAtWall{0.0f, -495.5f, 36.0f};

// Brush models of the test chamber are plain boxes. Any of them can be a crate or a wall, but only one at a time.
struct Thing {
    u32 model;
    Vec3 mins; // Lowest corner in the map file
    Vec3 at;   // Lowest corner in this test
    std::string classname = "func_pushable";
    std::string keys{};

    [[nodiscard]] Vec3 origin() const { return math::sub(at, mins); }
};
Thing crate(Vec3 at) { return {6u, {-152.0f, -160.0f, 0.0f}, at}; }                // 48 x 48 x 48
Thing small_crate(Vec3 at) { return {7u, {84.0f, 316.0f, 36.0f}, at}; }            // 32 x 20 x 40
Thing wall(Vec3 at) { return {2u, {-64.0f, 340.0f, 0.0f}, at, "func_wall"}; }      // 128 x 16 x 112
Thing water(Vec3 at) { return {4u, {-460.0f, -180.0f, 0.0f}, at, "func_water", "\"skin\" \"-3\"\n"}; } // 240 x 360 x 44

void make_slim(std::vector<u8>& bsp, const Thing& t, Vec3 size, f32 slim);

struct Chamber {
    runtime::Engine engine;

    // `slim` makes the first thing a barrel, see `make_slim`.
    explicit Chamber(std::initializer_list<Thing> things, Vec3 spot = kSpot, f32 slim = 0.0f) {
        const auto text = [](Vec3 v) { return std::to_string(v.x) + " " + std::to_string(v.y) + " " + std::to_string(v.z); };
        std::string ents = "{\n\"classname\" \"worldspawn\"\n}\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"" +
                           text(spot) + "\"\n\"angle\" \"90\"\n}\n"; // The player looks along +Y
        for (const auto& t : things) {
            ents += "{\n\"classname\" \"" + t.classname + "\"\n\"model\" \"*" + std::to_string(t.model) + "\"\n\"origin\" \"" +
                    text(t.origin()) + "\"\n" + t.keys + "}\n";
        }
        ents.push_back('\0');
        auto bsp = formats::generate_testchamber_bsp30();
        write_le<i32>(bsp, 4u, static_cast<i32>(bsp.size())); // Lump 0 holds the entities
        write_le<i32>(bsp, 8u, static_cast<i32>(ents.size()));
        bsp.insert(bsp.end(), ents.begin(), ents.end());
        if (slim > 0.0f) make_slim(bsp, *things.begin(), {48.0f, 48.0f, 48.0f}, slim);

        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.enable_gpu_validation = false;
        cfg.load_default_testchamber = false;
        expect(engine.initialize(cfg).ok(), "crates: headless engine starts");
        expect(engine.load_bsp_memory(bsp, {}, "crates.bsp").ok(), "crates: test map loads");
        engine.set_noclip(false);
    }

    void run(int frames, f32 forward = 0.0f, bool use = false) {
        physics::MoveCommand cmd{};
        cmd.forward = forward;
        cmd.use = use;
        for (int i = 0; i < frames; ++i) engine.step_player(cmd, kDt);
    }
    [[nodiscard]] Vec3 player() const { return engine.player().origin_goldsrc(); }

    // Holds the same keys for some frames. Returns how often the player was inside something solid.
    int stuck_frames(int frames, const physics::MoveCommand& cmd = {}) {
        int stuck = 0;
        for (int i = 0; i < frames; ++i) {
            engine.step_player(cmd, kDt);
            const Vec3 p = player();
            if (engine.collision().trace_hull(p, p, engine.player().is_crouching() ? 3u : 1u).all_solid) ++stuck;
        }
        return stuck;
    }
    // Can the player walk out along +X?
    bool walks_out() {
        const f32 x = player().x;
        physics::MoveCommand cmd{};
        cmd.right = 1.0f;
        (void)stuck_frames(100, cmd);
        return player().x > x + 48.0f;
    }

    // How far a crate is away from the place where it started.
    [[nodiscard]] Vec3 moved(const Thing& t) const {
        for (const auto& solid : engine.world_sim().collect_solid_boxes()) {
            if (solid.model_index == t.model) return math::sub(solid.hull_offset_goldsrc, t.origin());
        }
        expect(false, "crates: crate is solid");
        return {};
    }
};

const Thing kInFront = crate({-24.0f, -280.0f, 0.0f}); // 4 units in front of the player

void test_push() {
    Chamber c({kInFront});
    c.run(150, 1.0f);
    const Vec3 moved = c.moved(kInFront);
    expect(moved.y > 60.0f && std::abs(moved.x) < 1.0f && std::abs(moved.z) < 1.0f, "crates: a player can push a crate over the floor");
    expect(c.player().y + 16.0f <= -280.0f + moved.y + 0.1f, "crates: the player stays behind the crate");
}

void test_pull() {
    Chamber c({kInFront});
    c.run(60, -1.0f, true);
    const f32 walked = kSpot.y - c.player().y;
    const Vec3 moved = c.moved(kInFront);
    expect(walked > 24.0f && moved.y < -0.7f * walked, "crates: a crate follows a player who holds the use key and walks back");

    Chamber d({kInFront});
    d.run(60, -1.0f);
    expect(d.moved(kInFront).y > -1.0f, "crates: without the use key, the crate stays");

    const Thing beside = small_crate({30.0f, -280.0f, 0.0f});
    Chamber e({kInFront, beside});
    e.run(60, -1.0f, true);
    expect(e.moved(kInFront).y < -16.0f && math::length(e.moved(beside)) < 1.0f, "crates: the use key pulls one crate, not its neighbor as well");
}

// Standing next to a crate was enough to make it slide away.
void test_who_pushes() {
    const Thing close = crate({-24.0f, -283.0f, 0.0f}); // 1 unit in front of the player
    Chamber c({close});
    c.run(100);
    expect(math::length(c.moved(close)) < 0.1f, "crates: a crate stays where it is next to a player who only stands there");
    physics::MoveCommand sideways{};
    sideways.right = 1.0f;
    (void)c.stuck_frames(20, sideways);
    expect(math::length(c.moved(close)) < 0.1f, "crates: and next to one who walks past");

    const auto pushed = [](const std::string& friction) {
        Thing t = crate({-24.0f, -283.0f, 0.0f});
        t.keys = "\"friction\" \"" + friction + "\"\n";
        Chamber d({t});
        d.run(50, 1.0f);
        return d.moved(t).y;
    };
    const f32 heavy = pushed("350");
    const f32 light = pushed("200");
    expect(heavy > 20.0f && heavy < 26.0f, "crates: a heavy crate is pushed slowly");
    expect(light > 60.0f && light < 101.0f, "crates: a light one faster");
}

void test_things_in_the_way() {
    {
        const Thing behind = wall({-64.0f, -200.0f, 0.0f}); // 32 units behind the crate
        Chamber c({kInFront, behind});
        c.run(300, 1.0f);
        const f32 y = c.moved(kInFront).y;
        expect(y > 25.0f && y <= 32.0f, "crates: a wall stops a crate");
    }
    {
        const Thing second = small_crate({-16.0f, -200.0f, 0.0f});
        Chamber c({kInFront, second});
        c.run(300, 1.0f);
        const f32 gap = (-200.0f + c.moved(second).y) - (-232.0f + c.moved(kInFront).y);
        expect(c.moved(kInFront).y > 25.0f && gap >= 0.0f, "crates: two crates never slide into each other");
    }
}

void test_fall() {
    const Thing high = crate({100.0f, -280.0f, 90.0f});
    Chamber c({high});
    c.run(200);
    const f32 z = 90.0f + c.moved(high).z;
    expect(z > -0.1f && z < 2.0f, "crates: a crate in the air falls to the floor and stays on it");

    const Thing below = crate({100.0f, -280.0f, 0.0f});
    const Thing on_top = small_crate({108.0f, -266.0f, 80.0f});
    Chamber d({below, on_top});
    d.run(200);
    const f32 top = 80.0f + d.moved(on_top).z;
    expect(top > 47.9f && top < 50.0f, "crates: a crate lands on another crate");
}

void test_float() {
    const Thing pool = water({60.0f, -480.0f, 0.0f});
    const auto bottom_after = [&](const std::string& keys, f32 start_z) {
        Thing t = crate({150.0f, -330.0f, start_z});
        t.keys = keys;
        Chamber c({pool, t});
        c.run(400);
        const f32 z = start_z + c.moved(t).z;
        c.run(100);
        expect(std::abs(start_z + c.moved(t).z - z) < 0.01f, "crates: a crate comes to rest in water");
        return z;
    };
    // 50 x 50 units and a buoyancy of 30 lift 37.5 per unit, so 21.3 units are under water, 2 of them below the crate.
    const f32 floats = 44.0f - (800.0f / (30.0f * 50.0f * 50.0f * 0.0005f) - 2.0f);
    expect(std::abs(bottom_after("\"buoyancy\" \"30\"\n", 120.0f) - floats) < 1.7f, "crates: a crate that falls into water floats");
    expect(std::abs(bottom_after("\"buoyancy\" \"30\"\n", 0.5f) - floats) < 1.7f, "crates: a crate under water comes up");
    expect(bottom_after("", 120.0f) < 1.7f, "crates: without buoyancy, a crate sinks to the ground");
    expect(bottom_after("\"buoyancy\" \"10\"\n", 120.0f) < 1.7f, "crates: with too little buoyancy as well");
}

i32 read_i32(const std::vector<u8>& data, std::size_t offset) {
    i32 value = 0;
    std::memcpy(&value, data.data() + offset, sizeof(value));
    return value;
}

// Half-Life's barrels are rounder than the box around them. This gives a model a real shape that is `slim` units
// smaller than its box on every side but the top and the bottom.
void make_slim(std::vector<u8>& bsp, const Thing& t, Vec3 size, f32 slim) {
    constexpr std::size_t kPlanes = 1, kClipNodes = 9, kModels = 14; // Lumps
    const auto offset = [&](std::size_t lump) { return static_cast<std::size_t>(read_i32(bsp, 4 + lump * 8)); };
    const auto length = [&](std::size_t lump) { return static_cast<std::size_t>(read_i32(bsp, 8 + lump * 8)); };
    std::vector<u8> planes(bsp.begin() + static_cast<std::ptrdiff_t>(offset(kPlanes)),
                           bsp.begin() + static_cast<std::ptrdiff_t>(offset(kPlanes) + length(kPlanes)));
    std::vector<u8> nodes(bsp.begin() + static_cast<std::ptrdiff_t>(offset(kClipNodes)),
                          bsp.begin() + static_cast<std::ptrdiff_t>(offset(kClipNodes) + length(kClipNodes)));
    const Vec3 lo{t.mins.x + slim, t.mins.y + slim, t.mins.z};
    const Vec3 hi{t.mins.x + size.x - slim, t.mins.y + size.y - slim, t.mins.z + size.z};
    constexpr Vec3 kHulls[4]{{0.0f, 0.0f, 0.0f}, {16.0f, 16.0f, 36.0f}, {32.0f, 32.0f, 32.0f}, {16.0f, 16.0f, 18.0f}};
    for (std::size_t h = 0; h < 4; ++h) {
        const Vec3 grow = kHulls[h];
        const f32 sides[6] = {lo.x - grow.x, hi.x + grow.x, lo.y - grow.y, hi.y + grow.y, lo.z - grow.z, hi.z + grow.z};
        const std::size_t first = nodes.size() / 8;
        write_le<i32>(bsp, offset(kModels) + t.model * 64 + 36 + h * 4, static_cast<i32>(first));
        for (std::size_t i = 0; i < 6; ++i) {
            append_le<i32>(nodes, static_cast<i32>(planes.size() / 20));
            const auto next = static_cast<i16>(i == 5 ? -2 : static_cast<int>(first + i + 1)); // -2 = solid, -1 = empty
            append_le<i16>(nodes, i % 2 == 0 ? next : static_cast<i16>(-1));
            append_le<i16>(nodes, i % 2 == 0 ? static_cast<i16>(-1) : next);
            for (std::size_t axis = 0; axis < 3; ++axis) append_le<f32>(planes, axis == i / 2 ? 1.0f : 0.0f);
            append_le<f32>(planes, sides[i]);
            append_le<i32>(planes, static_cast<i32>(i / 2));
        }
    }
    for (const auto& [lump, data] : {std::pair{kPlanes, &planes}, std::pair{kClipNodes, &nodes}}) {
        write_le<i32>(bsp, 4 + lump * 8, static_cast<i32>(bsp.size()));
        write_le<i32>(bsp, 8 + lump * 8, static_cast<i32>(data->size()));
        bsp.insert(bsp.end(), data->begin(), data->end());
    }
}

// c2a2a: the zone along the rail hurt everybody on the map, because the engine only knew the box around it.
void test_zone_has_its_own_shape() {
    // A post of 8 x 8 units in the middle of a box of 48 x 48 units, `away` units from the player's middle
    const auto hurt = [](f32 away) {
        Thing zone = crate({kSpot.x - 24.0f + away, kSpot.y - 24.0f, 0.0f});
        zone.classname = "trigger_hurt";
        zone.keys = "\"dmg\" \"20\"\n";
        Chamber c({zone}, kSpot, 20.0f);
        const int before = c.engine.player_health() + c.engine.player_armor();
        c.run(200);
        return c.engine.player_health() + c.engine.player_armor() < before;
    };
    expect(hurt(0.0f) && hurt(17.0f), "zones: a trigger hurts whoever touches it");
    expect(!hurt(24.0f) && !hurt(-36.0f), "zones: but not whoever only touches the box around it");
}

// The player stands between the map's wall and a barrel that cannot give way. They touch the box of the barrel, but
// not the barrel. The engine used to shove them out of the box and into the wall, where they stayed for good.
void test_no_shove_into_a_wall() {
    const Thing barrel = crate({-24.0f, -481.5f, 0.0f});
    Chamber c({barrel, wall({-64.0f, -433.0f, 0.0f})}, kAtWall, 4.0f);
    expect(c.stuck_frames(50) == 0, "crates: a crate never shoves the player into a wall");
    expect(math::length(math::sub(c.player(), kAtWall)) < 0.1f, "crates: a crate leaves a player alone who does not touch it");
    expect(c.walks_out(), "crates: a player between a crate and a wall can walk away");
}

// A player who stood on a crate, held the use key and walked took the crate along. It carried them, faster and faster,
// and into the next wall.
void test_use_on_top() {
    const Thing under = crate({-24.0f, -324.0f, 0.0f});
    Chamber c({under, wall({-64.0f, -200.0f, 49.0f})}, {0.0f, -300.0f, 85.0f}); // The crate fits below this wall
    c.run(20);
    expect(c.player().z > 83.9f && c.player().z < 85.1f, "crates: a player can stand on a crate");
    physics::MoveCommand cmd{};
    cmd.pitch = -1.2f; // Looks down at the crate
    cmd.use = true;
    cmd.forward = 0.2f;
    int stuck = c.stuck_frames(30, cmd);
    expect(math::length(c.moved(under)) < 0.1f, "crates: nobody can move the crate they stand on");
    stuck += c.stuck_frames(200, cmd);
    expect(stuck == 0, "crates: the use key on top of a crate does not end inside a wall");
}

// A conveyor belt that moves things towards the south wall. Its top is one unit above the floor.
Thing belt(f32 south_end, const std::string& speed) {
    return {4u, {-460.0f, -180.0f, 0.0f}, {-120.0f, south_end, -43.0f}, "func_conveyor",
            "\"angle\" \"270\"\n\"speed\" \"" + speed + "\"\n"};
}

void test_carried_against_a_wall() {
    // The player stands on the front edge of the crate, so they reach the wall 12 units before it does. The belt is
    // fast, because walking helps a player out of the first two units of a wall.
    const Thing under = crate({-24.0f, -484.0f, 1.0f});
    Chamber c({belt(-560.0f, "400"), under}, {0.0f, -480.0f, 86.0f});
    expect(c.stuck_frames(60) == 0, "crates: a crate never carries the player into a wall");
    expect(c.moved(under).y < -26.0f, "crates: the crate goes on to the wall");
    expect(c.player().y < -495.0f && c.player().z > 84.0f, "crates: the player rides along up to the wall");
}

void test_moves_against_the_player() {
    const Thing coming = crate({-24.0f, -400.0f, 1.0f});
    Chamber c({belt(-440.0f, "400"), coming}, kAtWall);
    expect(c.stuck_frames(100) == 0, "crates: a crate does not move into a player who has no room");
    const f32 y = c.moved(coming).y;
    expect(y < -50.0f && y >= -79.5f, "crates: it stops in front of them");
    expect(c.walks_out(), "crates: the player can walk away from it");
}

void test_falls_on_the_player() {
    // A gap between two walls, open to the left and to the right.
    const Thing falling = small_crate({-16.0f, -505.0f, 110.0f});
    Chamber c({falling, wall({-64.0f, -479.0f, 0.0f})}, kAtWall);
    expect(c.stuck_frames(100) == 0, "crates: a crate that falls on the player does not trap them");
    const f32 z = 110.0f + c.moved(falling).z;
    expect(z > 71.9f && z < 73.0f, "crates: it stays on their head");
    expect(c.walks_out(), "crates: the player can walk away below it");
    c.run(100);
    expect(110.0f + c.moved(falling).z < 2.0f, "crates: then it falls to the floor");
}

void test_rises_with_the_player() {
    Thing raft = crate({150.0f, -330.0f, 0.5f});
    raft.keys = "\"buoyancy\" \"30\"\n";
    const Vec3 on_top{174.0f, -306.0f, 85.0f};
    {
        Chamber c({water({60.0f, -480.0f, 0.0f}), raft}, on_top);
        expect(c.stuck_frames(300) == 0 && c.moved(raft).z > 20.0f, "crates: a crate comes up with a player on it");
        const f32 gap = c.player().z - 36.0f - (48.5f + c.moved(raft).z);
        expect(gap > -0.1f && gap < 1.1f, "crates: and lifts them");
    }
    {
        const Thing ceiling = wall({110.0f, -314.0f, 125.0f}); // 4.5 units above their head
        Chamber c({water({60.0f, -480.0f, 0.0f}), raft, ceiling}, on_top);
        expect(c.stuck_frames(300) == 0, "crates: a crate never lifts the player into a ceiling");
        expect(c.moved(raft).z > 3.0f && c.moved(raft).z < 4.6f, "crates: it waits below them");
    }
}

// The only item of the map, which a crate drops.
const world::WorldSimulation::PickupItem& item_of(const Chamber& c) {
    static const world::WorldSimulation::PickupItem none{};
    const auto& items = c.engine.world_sim().pickups();
    expect(items.size() == 1u, "crates: the map has one item");
    return items.empty() ? none : items.front();
}

// How far the drawn model of an item is away from the place where a player can take it.
f32 model_distance(const world::WorldSimulation::PickupItem& item) {
    const Vec3 at = physics::BspCollisionWorld::goldsrc_to_yup(item.origin_goldsrc);
    f32 far_away = item.base_vertices.empty() ? 1e9f : 0.0f;
    for (const auto& v : item.base_vertices) {
        far_away = std::max({far_away, std::abs(v.pos[0] - at.x), std::abs(v.pos[1] - at.y), std::abs(v.pos[2] - at.z)});
    }
    return far_away;
}

void test_item_in_crate() {
    Thing full = kInFront;
    full.keys = "\"spawnflags\" \"128\"\n\"health\" \"10\"\n\"spawnobject\" \"2\"\n"; // Breakable, with a health kit
    Chamber c({full});
    expect(item_of(c).in_crate && c.engine.world_sim().pickup_count() == 0u, "crates: an item in a crate is not in the world yet");
    expect(model_distance(item_of(c)) < 40.0f, "crates: an item in a crate has its model from the start");
    c.run(150, 1.0f);
    const Vec3 moved = c.moved(full);
    expect(moved.y > 60.0f, "crates: a full crate can be pushed");
    const std::string whole = c.engine.serialize_save_state();

    expect(c.engine.world_sim().damage_entity(1, 20.0f), "crates: a full crate breaks");
    const auto shown = c.engine.world_sim().take_dirty_vertex_slices();
    const bool drawn = std::any_of(shown.begin(), shown.end(), [&](const auto& s) {
        return !s.vertices.empty() && s.first_vertex == item_of(c).first_vertex && s.vertices.front().pos[1] > -1000.0f;
    });
    expect(drawn, "crates: the dropped item is drawn");
    expect(c.engine.world_sim().pickup_count() == 1u && !item_of(c).in_crate, "crates: the broken crate drops its item");
    expect(std::abs(item_of(c).origin_goldsrc.y - (full.at.y + 24.0f + moved.y)) < 1.0f, "crates: the item lies where the crate was pushed to");
    expect(model_distance(item_of(c)) < 40.0f, "crates: the model lies where the item is");

    // Saved after the crate broke, but before anybody took the item
    std::string broken;
    c.engine.world_sim().serialize_state(broken);
    Chamber later({full});
    later.engine.world_sim().deserialize_state(broken);
    expect(!item_of(later).in_crate && item_of(later).respawn_timer <= 0.0f, "crates: a saved game keeps a dropped item");
    expect(std::abs(item_of(later).origin_goldsrc.y - item_of(c).origin_goldsrc.y) < 1.0f, "crates: a saved game keeps its place");

    // Saved while the crate was whole
    Chamber before({full});
    expect(before.engine.deserialize_save_state(whole).ok(), "crates: a game with a full crate loads");
    expect(item_of(before).in_crate, "crates: the item of a whole crate stays inside after loading");
}

void test_item_falls() {
    // Too high to push, so this breaks in the air and its item has to come down
    Thing high = small_crate({100.0f, -400.0f, 120.0f});
    high.classname = "func_breakable";
    high.keys = "\"health\" \"10\"\n\"spawnobject\" \"1\"\n";
    Chamber c({high});
    c.run(5);
    expect(item_of(c).origin_goldsrc.z > 100.0f, "crates: an item waits where its crate is");
    expect(c.engine.world_sim().damage_entity(1, 20.0f), "crates: a high crate breaks");
    c.run(5);
    expect(std::abs(item_of(c).origin_goldsrc.z) < 3.0f, "crates: a dropped item falls to the floor");
    expect(model_distance(item_of(c)) < 40.0f, "crates: the model falls with it");
}

// Taking an item may fire a target that breaks crates. Their items must not disturb the list that is being walked.
void test_item_breaks_crates() {
    formats::BspWorldMesh mesh{};
    mesh.entities.push_back({"item_battery", {{"classname", "item_battery"}, {"origin", "0 0 0"}, {"target", "boom"}}});
    constexpr u32 kCrates = 40u;
    for (u32 i = 1; i <= kCrates; ++i) {
        formats::BspSubmodelSpan box{};
        box.model_index = i;
        box.mins_goldsrc = {1000.0f + 64.0f * static_cast<f32>(i), 0.0f, 0.0f};
        box.maxs_goldsrc = {1032.0f + 64.0f * static_cast<f32>(i), 32.0f, 32.0f};
        mesh.submodels.push_back(box);
        mesh.entities.push_back({"func_breakable", {{"classname", "func_breakable"}, {"targetname", "boom"},
            {"model", "*" + std::to_string(i)}, {"health", "10"}, {"spawnobject", "2"}}});
    }
    mesh.entities.push_back({"item_healthkit", {{"classname", "item_healthkit"}, {"origin", "8 0 0"}}});
    world::WorldSimulation sim;
    sim.load_from_world(mesh);
    expect(sim.pickup_count() == 2u, "crates: only the two items outside the crates can be taken at first");
    const std::size_t listed = sim.pickups().size();
    sim.step({0.0f, 0.0f, 20.0f}, {0.0f, 48.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.01f);
    expect(sim.take_pickup_events().size() == 2u, "crates: both items are taken in the step that breaks the crates");
    expect(sim.pickup_count() == 2u + kCrates, "crates: every crate drops its item");
    expect(sim.pickups().size() == listed, "crates: the list of items does not grow while it is walked");
}

} // namespace

void run_crate_tests() {
    test_item_in_crate();
    test_item_falls();
    test_item_breaks_crates();
    test_push();
    test_pull();
    test_who_pushes();
    test_things_in_the_way();
    test_fall();
    test_float();
    test_no_shove_into_a_wall();
    test_zone_has_its_own_shape();
    test_use_on_top();
    test_carried_against_a_wall();
    test_moves_against_the_player();
    test_falls_on_the_player();
    test_rises_with_the_player();
}
