// Scientists, guards and monsters are solid. They must not stand in their own way, and never walk into the player.

#include "test_harness.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace gsr;

namespace {

constexpr f32 kStep = 0.01f;

// One character on flat ground, and a player who stands still.
struct Scene {
    world::WorldSimulation sim;
    physics::BspCollisionWorld collision = flat_ground_world();
    std::vector<physics::DynamicSolidBox> walls;
    Vec3 player{};
    f32 longest_step = 0.0f;
    bool held_player = false;

    Scene(const char* classname, const char* origin, Vec3 player_at, const char* walk_to = nullptr) : player(player_at) {
        formats::BspWorldMesh mesh{};
        mesh.entities.push_back({classname, {{"classname", classname}, {"origin", origin}, {"targetname", "somebody"}}});
        if (walk_to != nullptr) {
            mesh.entities.push_back({"scripted_sequence", {
                {"classname", "scripted_sequence"}, {"targetname", "scene"}, {"m_iszEntity", "somebody"},
                {"m_fMoveTo", "1"}, {"origin", walk_to}
            }});
        }
        sim.load_from_world(mesh);
        if (walk_to != nullptr) sim.fire_target("scene");
    }

    [[nodiscard]] Vec3 at() const { return sim.npcs().empty() ? Vec3{} : sim.npcs()[0].origin_goldsrc; }

    void run(f32 seconds) {
        for (f32 t = 0.0f; t < seconds; t += kStep) {
            auto solids = sim.collect_solid_boxes();
            solids.insert(solids.end(), walls.begin(), walls.end());
            collision.set_dynamic_solids(std::move(solids));
            const Vec3 before = at();
            sim.step(player, physics::BspCollisionWorld::goldsrc_to_yup(player), {0.0f, 0.0f, -1.0f}, false, kStep, &collision);
            longest_step = std::max(longest_step, std::hypot(at().x - before.x, at().y - before.y));
            collision.set_dynamic_solids(sim.collect_solid_boxes());
            held_player = held_player || collision.trace_hull(player, player, 1u).all_solid;
        }
    }
};

constexpr Vec3 kFarAway{-4000.0f, -4000.0f, 36.0f};

void test_characters_walk() {
    Scene scene("monster_scientist", "0 0 0", kFarAway, "200 0 0");
    scene.run(1.0f);
    expect(scene.at().x > 50.0f && scene.at().x < 150.0f, "characters: a scientist walks to a scene");
    scene.run(2.0f);
    expect(scene.at().x > 175.0f && scene.longest_step < 3.0f, "characters: the scientist arrives without a jump");

    Scene zombie("monster_zombie", "0 0 0", {300.0f, 0.0f, 36.0f});
    zombie.run(1.0f);
    expect(zombie.at().x > 50.0f, "characters: a zombie comes for the player");
    zombie.run(6.0f);
    expect(zombie.sim.take_damage_events().size() > 0u, "characters: the zombie hits a player in reach");
}

void test_characters_stop_at_the_player() {
    Scene in_the_way("monster_scientist", "0 0 0", {100.0f, 0.0f, 36.0f}, "102 6 0");
    in_the_way.run(6.0f);
    expect(!in_the_way.held_player && in_the_way.at().x > 40.0f,
           "characters: a scientist whose place is taken waits in front of the player");
    in_the_way.player = kFarAway;
    in_the_way.run(2.0f);
    expect(in_the_way.at().x > 80.0f, "characters: the scientist goes on when the player has left");

    // Both boxes have corners, so the distance alone does not say whether they touch.
    Scene diagonal("monster_headcrab", "0 0 0", {200.0f, 200.0f, 36.0f});
    diagonal.run(5.0f);
    expect(!diagonal.held_player && diagonal.at().x > 100.0f, "characters: a headcrab that comes diagonally does not hold the player");
}

void test_characters_stay_on_the_edge() {
    Scene scene("monster_zombie", "0 0 400", {400.0f, 0.0f, 36.0f}); // Far enough away to be seen over the edge
    physics::DynamicSolidBox ledge{};
    ledge.mins_goldsrc = {-100.0f, -100.0f, 300.0f};
    ledge.maxs_goldsrc = {40.0f, 100.0f, 399.9f};
    ledge.entity_id = 7;
    scene.walls.push_back(ledge);
    scene.run(3.0f);
    expect(scene.at().x > 30.0f && scene.at().z > 390.0f, "characters: a zombie does not walk off a high edge");
}

} // namespace

void run_campaign_character_tests() {
    test_characters_walk();
    test_characters_stop_at_the_player();
    test_characters_stay_on_the_edge();
}
