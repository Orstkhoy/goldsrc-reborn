// Jump pads, air vents, belts, teleports and the long jump module: alone, and on a server. The server moves every player itself
// and corrects them, so it has to know all of that too.

#include "two_players.hpp"

using namespace gsr;
using physics::MoveCommand;
using physics::PlayerMove;
using physics::ZoneEffects;

namespace {

const std::string kInTheAlcove = "\"0 458 44\""; // Both players start there, in the box that is a teleport or a pad

// How high a player gets who stands in a zone of 164 units with this upward push
f32 height_of_push(f32 push, f32 fps) {
    const auto world = flat_ground_world();
    PlayerMove pm;
    pm.restore_state_goldsrc({0.0f, 0.0f, 36.0f}, {}, false, false);
    const physics::ZoneQuery pad = [push](const PlayerMove& p) {
        ZoneEffects zone{};
        if (p.origin_goldsrc().z - 36.0f < 164.0f) zone.push_goldsrc = {0.0f, 0.0f, push};
        return zone;
    };
    f32 top = 0.0f;
    for (int i = 0; i < static_cast<int>(2.0f * fps); ++i) {
        pm.step(world, {}, 1.0f / fps, pad);
        top = std::max(top, pm.origin_goldsrc().z - 36.0f);
    }
    return top;
}

void test_push_is_an_acceleration() {
    // 2800 up against 800 of gravity: 2000 over 164 units give 810 units per second, and that is another 410 units
    const f32 high = height_of_push(2800.0f, 100.0f);
    two_players::expect_that(high > 520.0f && high < 640.0f, "jump pads: a pad throws a player as high as in the original game, " + std::to_string(high));
    expect(std::abs(height_of_push(2800.0f, 30.0f) - high) < 12.0f && std::abs(height_of_push(2800.0f, 250.0f) - high) < 12.0f,
           "jump pads: the frame rate does not change the height");
    expect(height_of_push(400.0f, 100.0f) < 1.0f, "jump pads: a weak air vent does not lift a player who stands on it");
}

void test_belt_and_leaving_it() {
    const auto world = flat_ground_world();
    PlayerMove pm;
    pm.restore_state_goldsrc({0.0f, 0.0f, 36.0f}, {}, false, false);
    const physics::ZoneQuery belt = [](const PlayerMove& p) {
        ZoneEffects zone{};
        if (p.origin_goldsrc().x < 200.0f) zone.push_goldsrc = {200.0f, 0.0f, 0.0f};
        return zone;
    };
    for (int i = 0; i < 50; ++i) pm.step(world, {}, 0.01f, belt);
    expect(std::abs(pm.origin_goldsrc().x - 100.0f) < 6.0f, "belts: a player rides with the speed of the belt");
    for (int i = 0; i < 52; ++i) pm.step(world, {}, 0.01f, belt);
    expect(pm.velocity_goldsrc().x > 120.0f, "belts: who leaves a belt keeps its speed for a moment");
    for (int i = 0; i < 100; ++i) pm.step(world, {}, 0.01f, belt);
    expect(pm.velocity_goldsrc().x < 1.0f, "belts: and then stops");
}

void test_gravity_stays_until_the_next_zone() {
    const auto world = flat_ground_world();
    PlayerMove pm;
    pm.restore_state_goldsrc({0.0f, 0.0f, 36.0f}, {}, false, false);
    const physics::ZoneQuery xen = [](const PlayerMove& p) {
        ZoneEffects zone{};
        if (p.origin_goldsrc().x < 1.0f) zone.gravity_scale = 0.6f;
        return zone;
    };
    pm.step(world, {}, 0.01f, xen);
    pm.restore_state_goldsrc({100.0f, 0.0f, 36.0f}, {}, false, false); // As after a correction by the server
    pm.step(world, {}, 0.01f, xen);
    expect(std::abs(pm.gravity_scale() - 0.6f) < 1e-3f, "gravity: it counts until the next zone, also after a correction");
}

void test_pad_on_a_server() {
    two_players::Game game("pad", two_players::chamber_with({
        {"\"classname\" \"trigger_teleport\"\n\"model\" \"*5\"\n\"target\" \"balcony_dest\"\n",
         "\"classname\" \"trigger_push\"\n\"model\" \"*5\"\n\"angle\" \"-1\"\n\"speed\" \"1800\"\n"},
        {"\"0 -280 40\"", kInTheAlcove}}));
    f32 host_top = -1e9f, guest_top = -1e9f, apart = 0.0f;
    game.run(1.5f, [&] {
        host_top = std::max(host_top, game.host.at().z);
        guest_top = std::max(guest_top, game.guest.at().z);
        apart = std::max(apart, math::length(math::sub(two_players::Game::seen_at(game.guest, game.host), game.guest.at())));
    });
    two_players::expect_that(guest_top > 110.0f, "jump pads: a guest flies on a server too, up to " + std::to_string(guest_top));
    two_players::expect_that(host_top > 110.0f, "jump pads: and so does the host, up to " + std::to_string(host_top));
    two_players::expect_that(apart < 70.0f, "jump pads: the others see them at the same place, " + std::to_string(apart) + " units apart at most");
}

void test_teleport_on_a_server() {
    two_players::Game game("teleport", two_players::chamber_with({{"\"0 -280 40\"", kInTheAlcove}}));
    game.run(1.0f);
    const Vec3 dest{350.0f, 200.0f, 72.0f};
    const auto is_there = [&](Vec3 p) { return std::hypot(p.x - dest.x, p.y - dest.y) < 40.0f; };
    expect(is_there(game.guest.at()) && is_there(two_players::Game::seen_at(game.guest, game.host)),
           "teleports: a guest stays at the destination");
    expect(is_there(game.host.at()) && is_there(two_players::Game::seen_at(game.host, game.guest)), "teleports: and the host too");
}

void test_long_jump_on_a_server() {
    two_players::Game game("longjump", two_players::chamber_with({
        {"\"classname\" \"item_battery\"\n\"origin\" \"140 -220 16\"\n", "\"classname\" \"item_longjump\"\n\"origin\" \"300 -280 16\"\n"},
        two_players::kTwoStarts}));
    expect(game.guest.engine.player().has_longjump() && !game.host.engine.player().has_longjump(), "long jump: the guest takes the module");
    game.guest.keys.yaw = -math::kPi * 0.5f; // Along the free front part of the room
    game.guest.keys.forward = 1.0f;
    game.run(0.15f);
    const Vec3 from = game.guest.at();
    game.guest.keys.crouch = true;
    game.guest.keys.jump = true;
    game.run(0.4f);
    const f32 own = math::length(math::sub(game.guest.at(), from));
    const f32 seen = math::length(math::sub(two_players::Game::seen_at(game.guest, game.host), from));
    two_players::expect_that(own > 190.0f, "long jump: it carries a player forward on a server, " + std::to_string(own));
    two_players::expect_that(seen > 150.0f, "long jump: and the others see it, " + std::to_string(seen));
}

void test_long_jump_in_a_save() {
    two_players::Player player("save");
    player.load(two_players::chamber_with({
        {"\"classname\" \"item_battery\"\n\"origin\" \"140 -220 16\"\n", "\"classname\" \"item_longjump\"\n\"origin\" \"0 -280 16\"\n"}}));
    for (int i = 0; i < 20; ++i) player.engine.step_frame({}, 0.01f, false);
    expect(player.engine.player().has_longjump(), "long jump: the player takes the module");
    const std::string save = player.engine.serialize_save_state();
    player.load(two_players::chamber_with({}));
    expect(!player.engine.player().has_longjump(), "long jump: a new game starts without it");
    expect(static_cast<bool>(player.engine.deserialize_save_state(save)) && player.engine.player().has_longjump(),
           "long jump: a saved game remembers the module");
}

} // namespace

void run_jump_pad_tests() {
    test_push_is_an_acceleration();
    test_belt_and_leaving_it();
    test_gravity_stays_until_the_next_zone();
    test_pad_on_a_server();
    test_teleport_on_a_server();
    test_long_jump_on_a_server();
    test_long_jump_in_a_save();
}
