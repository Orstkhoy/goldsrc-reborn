// How a player walks, climbs and swims, compared with the original game. The numbers come from recordings of a person
// who played the original game, measured with `goldsrc-gym compare`.

#include "two_players.hpp"

#include <array>
#include <cmath>
#include <vector>

using namespace gsr;
using physics::MoveCommand;

namespace {

constexpr f32 kEast = math::kPi * 0.5f; // the yaw of a player who looks along +x
constexpr f32 kUp45 = math::kPi * 0.25f;

// A world that is only ground: solid below a plane through the origin that falls towards +x with this angle.
physics::BspCollisionWorld ground(f32 slope_degrees = 0.0f, f32 height = 0.0f) {
    const f32 a = slope_degrees * math::kPi / 180.0f;
    const Vec3 n{std::sin(a), 0.0f, std::cos(a)};
    std::vector<u8> planes, nodes, model;
    constexpr std::array<Vec3, 4> kHulls = {{{0.0f, 0.0f, 0.0f}, {16.0f, 16.0f, 36.0f}, {32.0f, 32.0f, 32.0f}, {16.0f, 16.0f, 18.0f}}};
    for (i32 hull = 0; hull < 4; ++hull) {
        const Vec3 half = kHulls[static_cast<std::size_t>(hull)];
        for (const f32 v : {n.x, n.y, n.z, height * n.z + half.x * n.x + half.z * n.z}) append_le<f32>(planes, v);
        append_le<i32>(planes, 5);
        append_le<i32>(nodes, hull);
        append_le<i16>(nodes, static_cast<i16>(physics::kContentsEmpty));
        append_le<i16>(nodes, static_cast<i16>(physics::kContentsSolid));
    }
    for (int i = 0; i < 9; ++i) append_le<f32>(model, 0.0f);
    for (i32 hull = 0; hull < 4; ++hull) append_le<i32>(model, hull);
    for (int i = 0; i < 3; ++i) append_le<i32>(model, 0);

    constexpr std::size_t kLumps = 15;
    std::vector<u8> bsp;
    append_le<i32>(bsp, 30);
    bsp.resize(4 + kLumps * 8, 0);
    const auto put = [&bsp](std::size_t lump, const std::vector<u8>& data) {
        write_le<i32>(bsp, 4 + lump * 8, static_cast<i32>(bsp.size()));
        write_le<i32>(bsp, 8 + lump * 8, static_cast<i32>(data.size()));
        bsp.insert(bsp.end(), data.begin(), data.end());
    };
    put(static_cast<std::size_t>(formats::BspLumpType::Planes), planes);
    put(static_cast<std::size_t>(formats::BspLumpType::ClipNodes), nodes);
    put(static_cast<std::size_t>(formats::BspLumpType::Models), model);

    physics::BspCollisionWorld world;
    const auto loaded = world.load_from_bsp30(bsp);
    expect(loaded.ok() && loaded.value(), "movement: the small test world loads");
    return world;
}

physics::DynamicSolidBox box(Vec3 mins, Vec3 maxs) {
    physics::DynamicSolidBox b{};
    b.mins_goldsrc = mins;
    b.maxs_goldsrc = maxs;
    b.entity_id = 7;
    return b;
}

physics::PlayerMove player_at(Vec3 origin, Vec3 velocity = {0.0f, 0.0f, 0.0f}, bool ducked = false) {
    physics::PlayerMove pm;
    pm.restore_state_goldsrc(origin, velocity, false, ducked);
    return pm;
}

MoveCommand forward(f32 pitch = 0.0f, f32 amount = 1.0f) {
    MoveCommand cmd{};
    cmd.yaw = kEast;
    cmd.pitch = pitch;
    cmd.forward = amount;
    return cmd;
}

void run(physics::PlayerMove& pm, const physics::BspCollisionWorld& world, const MoveCommand& cmd, f32 seconds) {
    for (int i = static_cast<int>(std::lround(seconds * 100.0f)); i > 0; --i) pm.step(world, cmd, 0.01f);
}

bool near(f32 a, f32 b, f32 tolerance = 1.0f) { return std::abs(a - b) <= tolerance; }

void test_crouch_walking() {
    const auto world = ground();
    MoveCommand cmd = forward();
    auto pm = player_at({0.0f, 0.0f, 36.0f});
    run(pm, world, cmd, 1.0f);
    expect(near(pm.horizontal_speed_ups(), 320.0f), "movement: a player runs with 320 units per second");
    cmd.crouch = true;
    run(pm, world, cmd, 0.3f);
    expect(!pm.is_crouching() && near(pm.horizontal_speed_ups(), 320.0f), "movement: full speed until the player is down");
    run(pm, world, cmd, 1.5f);
    expect(pm.is_crouching() && near(pm.horizontal_speed_ups(), 106.6f), "movement: a ducked player walks at a third of the speed");

    physics::MoveParams cs{};
    cs.cs_movement = true;
    auto cs_player = player_at({0.0f, 0.0f, 18.0f}, {}, true);
    cs_player.set_params(cs);
    run(cs_player, world, cmd, 1.5f);
    expect(near(cs_player.horizontal_speed_ups(), 83.3f), "movement: the same third in Counter-Strike");
}

// c0a0d: a player leans on the front wall of the moving tram, and the wall touches them by a rounding error in every tick.
void test_leaning_on_a_wall() {
    auto world = ground();
    auto pm = player_at({0.0f, 0.0f, 36.0f});
    run(pm, world, {}, 0.1f);
    const Vec3 start = pm.origin_goldsrc();
    for (int i = 0; i < 100; ++i) {
        const Vec3 at = pm.origin_goldsrc();
        world.set_dynamic_solids({box({at.x + 15.9997f, -400.0f, 0.0f}, {at.x + 40.0f, 400.0f, 100.0f})});
        pm.step(world, {}, 0.01f);
    }
    expect(math::length(math::sub(pm.origin_goldsrc(), start)) < 2.0f, "movement: a wall that barely touches the player does not shove them away");
}

void test_edges_and_ramps() {
    // Down from a step of 18 units, the highest stair a player can walk up
    auto world = ground();
    world.set_dynamic_solids({box({-400.0f, -400.0f, 0.0f}, {0.0f, 400.0f, 18.0f})});
    auto pm = player_at({-40.0f, 0.0f, 54.0f}, {320.0f, 0.0f, 0.0f});
    f32 largest_drop = 0.0f;
    int ticks_in_air = 0;
    bool landed = false;
    for (int i = 0; i < 100; ++i) {
        const f32 before = pm.origin_goldsrc().z;
        pm.step(world, forward(), 0.01f);
        largest_drop = std::max(largest_drop, before - pm.origin_goldsrc().z);
        if (!pm.is_on_ground()) ++ticks_in_air;
        landed = landed || pm.last_events().landed;
    }
    expect(largest_drop < 3.0f && ticks_in_air > 10, "movement: a player falls off a step and is not pulled down");
    expect(pm.is_on_ground() && near(pm.origin_goldsrc().z, 36.0f, 0.1f), "movement: the player lands below the step");
    expect(!landed, "movement: a stair is no landing, so it makes no landing sound");
    run(pm, world, forward(0.0f, -1.0f), 1.5f);
    expect(near(pm.origin_goldsrc().z, 54.0f, 0.1f), "movement: walking up the step still works");
    MoveCommand jump{};
    jump.jump = true;
    landed = false;
    for (int i = 0; i < 100; ++i) {
        pm.step(world, i == 0 ? jump : MoveCommand{}, 0.01f);
        landed = landed || pm.last_events().landed;
    }
    expect(landed, "movement: a jump ends with a landing");

    // Ramps (#20)
    for (const f32 degrees : {10.0f, 25.0f}) {
        const auto ramp = ground(degrees);
        const f32 fall = std::tan(degrees * math::kPi / 180.0f);
        for (const f32 way : {1.0f, -1.0f}) {
            auto walker = player_at({0.0f, 0.0f, 36.0f + 16.0f * fall + 0.5f});
            run(walker, ramp, {}, 0.5f);
            const Vec3 rest = walker.origin_goldsrc();
            run(walker, ramp, {}, 1.0f);
            expect(walker.is_on_ground() && near(walker.origin_goldsrc().x, rest.x, 0.01f), "movement: nobody slides down a ramp while standing");
            int off = 0;
            for (int i = 0; i < 100; ++i) {
                walker.step(ramp, forward(0.0f, way), 0.01f);
                if (!walker.is_on_ground()) ++off;
            }
            expect(off == 0, "movement: a player who walks on a ramp stays on it");
            expect(std::abs(walker.origin_goldsrc().x - rest.x) > 230.0f, "movement: a player gets ahead on a ramp");
        }
    }
}

void test_swimming() {
    auto world = ground(0.0f, -4000.0f);
    world.set_water_volumes({{{-4000.0f, -4000.0f, -4000.0f}, {4000.0f, 4000.0f, 0.0f}, physics::kContentsWater}});
    const auto swim = [&world](const MoveCommand& cmd, bool ducked = false) {
        auto pm = player_at({0.0f, 0.0f, -2000.0f}, {}, ducked);
        run(pm, world, cmd, 2.0f);
        return pm.velocity_goldsrc();
    };
    expect(near(swim(forward()).x, 256.0f), "movement: a player swims at 80 percent of the running speed");
    const Vec3 up = swim(forward(kUp45));
    expect(near(up.x, 181.0f) && near(up.z, 181.0f), "movement: a player swims where they look");
    MoveCommand both = forward();
    both.right = 1.0f;
    expect(near(math::length(swim(both)), 256.0f), "movement: two keys do not swim faster than one");
    expect(near(swim({}).z, -48.0f), "movement: without a key, a player sinks slowly");
    MoveCommand jump{};
    jump.jump = true;
    expect(near(swim(jump).z, 96.0f), "movement: the jump key swims up");
    MoveCommand ducked = forward();
    ducked.crouch = true;
    const Vec3 slow = swim(ducked, true);
    expect(near(slow.x, 85.2f) && near(slow.z, 0.0f), "movement: a ducked player swims at a third of the speed and does not dive");

    auto pm = player_at({0.0f, 0.0f, -2000.0f});
    for (int i = 0; i < 100; ++i) {
        pm.set_base_velocity_goldsrc({0.0f, 90.0f, 0.0f});
        pm.step(world, {}, 0.01f);
    }
    expect(near(pm.origin_goldsrc().y, 90.0f, 2.0f) && near(pm.velocity_goldsrc().y, 0.0f), "movement: a current carries a player along");
}

void test_climbing_out_of_water() {
    struct Result { bool pushed_up = false; bool on_edge = false; };
    const auto swim_to_edge = [](f32 edge_height, const MoveCommand& cmd) {
        auto world = ground(0.0f, -500.0f);
        world.set_water_volumes({{{-400.0f, -400.0f, -500.0f}, {40.0f, 400.0f, 0.0f}, physics::kContentsWater}});
        world.set_dynamic_solids({box({40.0f, -400.0f, -500.0f}, {400.0f, 400.0f, edge_height})});
        auto pm = player_at({20.0f, 0.0f, -3.0f});
        Result r{};
        for (int i = 0; i < 200; ++i) {
            pm.step(world, cmd, 0.01f);
            r.pushed_up = r.pushed_up || pm.velocity_goldsrc().z > 200.0f;
            r.on_edge = r.on_edge || (pm.is_on_ground() && pm.origin_goldsrc().x > 40.0f);
        }
        return r;
    };
    const Result out = swim_to_edge(12.0f, forward());
    expect(out.pushed_up && out.on_edge, "movement: swimming to an edge climbs out of the water without the jump key");
    expect(!swim_to_edge(80.0f, forward()).pushed_up, "movement: nobody climbs out where the wall is too high");
    expect(!swim_to_edge(12.0f, forward(0.0f, 0.0f)).pushed_up, "movement: a player who only floats next to an edge stays in the water");
}

void test_ladders() {
    // The ladder is 4 units thick and hangs on a wall in the east.
    auto world = ground();
    world.set_ladder_volumes({{{30.0f, -32.0f, 0.0f}, {34.0f, 32.0f, 2000.0f}, physics::kContentsLadder}});
    world.set_dynamic_solids({box({34.0f, -400.0f, 0.0f}, {80.0f, 400.0f, 2000.0f})});
    const auto climb = [&world](const MoveCommand& cmd) {
        auto pm = player_at({14.0f, 0.0f, 900.0f});
        run(pm, world, cmd, 0.3f);
        return pm.velocity_goldsrc();
    };
    expect(near(climb(forward()).z, 200.0f), "movement: walking into a ladder climbs with 200 units per second");
    expect(near(climb(forward(kUp45)).z, 282.8f), "movement: looking up climbs faster");
    expect(near(climb(forward(kUp45, -1.0f)).z, -282.8f), "movement: and backwards down just as fast");
    expect(near(math::length(climb({})), 0.0f), "movement: a player holds on to a ladder without a key");

    auto pm = player_at({14.0f, 0.0f, 900.0f});
    pm.step(world, forward(), 0.01f);
    MoveCommand jump{};
    jump.yaw = kEast;
    jump.jump = true;
    pm.step(world, jump, 0.01f);
    const Vec3 v = pm.velocity_goldsrc();
    expect(!pm.is_on_ladder() && near(v.x, -270.0f) && near(v.y, 0.0f) && near(v.z, -8.0f), "movement: the jump key pushes off a ladder with 270 units per second");

    auto foot = player_at({14.0f, 0.0f, 36.0f});
    run(foot, world, forward(0.0f, -1.0f), 0.5f);
    expect(foot.origin_goldsrc().x < -40.0f && foot.is_on_ground(), "movement: a player walks away from the foot of a ladder");
}

// Angles on a map turn from east over north: 0 is +x, 90 is +y.
void test_direction_at_the_start() {
    const auto world = ground();
    for (const int degrees : {0, 45, 90, 180, 270}) {
        const std::string angle = "\"angle\" \"" + std::to_string(degrees) + "\"";
        const auto map = formats::build_bsp30_world(two_players::chamber_with({
            {"\"0 -280 40\"\n\"angle\" \"90\"", "\"0 -280 40\"\n" + angle}, {"\"350 200 72\"\n\"angle\" \"180\"", "\"350 200 72\"\n" + angle}}));
        expect(map.ok(), "movement: the map with another start loads");
        const f32 a = static_cast<f32>(degrees) * math::kPi / 180.0f;
        const auto walks_there = [&](f32 yaw) {
            MoveCommand cmd{};
            cmd.yaw = yaw;
            cmd.forward = 1.0f;
            auto pm = player_at({0.0f, 0.0f, 36.0f});
            run(pm, world, cmd, 0.3f);
            const Vec3 at = pm.origin_goldsrc();
            return (at.x * std::cos(a) + at.y * std::sin(a)) / std::hypot(at.x, at.y) > 0.999f;
        };
        two_players::expect_that(walks_there(map.value().spawn_yaw_radians), "movement: a player starts looking where the map says, " + angle);
        world::WorldSimulation sim;
        sim.load_from_world(map.value());
        sim.step({0.0f, 458.0f, 42.0f}, {0.0f, 70.0f, -458.0f}, {0.0f, 0.0f, -1.0f}, false, 0.01f);
        const auto sent = sim.take_teleport_events();
        two_players::expect_that(sent.size() == 1u && walks_there(sent[0].dest_yaw_radians), "movement: and so does a teleport, " + angle);
    }
}

} // namespace

physics::BspCollisionWorld flat_ground_world() { return ground(); }

void run_original_movement_tests() {
    test_direction_at_the_start();
    test_crouch_walking();
    test_leaning_on_a_wall();
    test_edges_and_ramps();
    test_swimming();
    test_climbing_out_of_water();
    test_ladders();
}
