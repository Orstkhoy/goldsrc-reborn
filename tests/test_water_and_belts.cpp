// Water that rises and falls, belts that change their direction, and makers of small animals.

#include "campaign_sim.hpp"

#include <cmath>
#include <string>

using namespace campaign;

namespace {

formats::BspEntityData water(Keys keys) {
    keys.emplace("model", "*1"); // 128 high
    keys.emplace("targetname", "pool");
    keys.emplace("angle", "-2");
    keys.emplace("wait", "-1");
    keys.emplace("speed", "32");
    return entity("func_water", std::move(keys));
}

f32 surface(const Sim& s) { return s.sim.water_volumes().at(0).maxs_goldsrc.z; }

void test_moving_water() {
    Sim drains({water({{"lip", "28"}})});
    drains.run(1.0f);
    expect(surface(drains) == 128.0f, "water: it stays where it is until somebody pulls the plug");
    drains.fire("pool");
    drains.run(1.0f);
    expect(std::abs(surface(drains) - 96.0f) < 2.0f, "water: it falls slowly");
    drains.run(5.0f);
    expect(std::abs(surface(drains) - 28.0f) < 0.1f, "water: lip says how much is left");
    drains.reload();
    expect(std::abs(surface(drains) - 28.0f) < 0.1f, "water: a saved game remembers it");

    Sim slow({water({{"speed", "4"}})});
    slow.fire("pool");
    slow.run(2.0f);
    expect(std::abs(surface(slow) - 120.0f) < 1.0f, "water: a slow pump stays slow");

    Sim rises({water({{"spawnflags", "1"}, {"lip", "-32"}})});
    expect(surface(rises) == -32.0f, "water: some starts at the end of its way");
    rises.fire("pool");
    rises.run(6.0f);
    expect(std::abs(surface(rises) - 128.0f) < 0.1f, "water: and rises when a valve opens");

    Sim toggles({water({{"spawnflags", "32"}, {"wait", "1"}, {"speed", "200"}})});
    toggles.fire("pool");
    toggles.run(3.0f);
    expect(surface(toggles) == 0.0f, "water: with a switch for both ways it waits");
    toggles.fire("pool");
    toggles.run(3.0f);
    expect(surface(toggles) == 128.0f, "water: for the second time");
}

// The pool of the test chamber (240 x 360 x 44) around the player
void test_swimmer() {
    Chamber c({entity("func_water", {{"model", "*4"}, {"origin", "340 -300 0"}, {"targetname", "pool"}, {"angle", "-2"}, {"speed", "100"}, {"wait", "-1"}})});
    c.run(20);
    expect(c.engine.player().water_level() > 0, "water: the player stands in it");
    c.sim().fire_target("pool");
    c.run(100);
    expect(c.engine.player().water_level() == 0, "water: and on dry ground when it is gone");
}

void test_belts() {
    Chamber c({entity("func_conveyor", {{"model", "*4"}, {"origin", "340 -300 -43"}, {"targetname", "belt"}, {"angle", "0"}, {"speed", "50"}})});
    c.run(50);
    const f32 there = c.player().x;
    expect(there > 10.0f, "belts: one carries the player along");
    c.sim().fire_target("belt");
    c.run(30);
    const f32 turned = c.player().x;
    c.run(50);
    expect(c.player().x < turned - 10.0f, "belts: its lever turns it around");
    std::string saved;
    c.sim().serialize_state(saved);
    c.sim().fire_target("belt");
    c.sim().deserialize_state(saved);
    const f32 before = c.player().x;
    c.run(20);
    expect(c.player().x < before - 5.0f, "belts: a saved game remembers the direction");
}

void test_makers() {
    Sim roaches({entity("monstermaker", {{"monstertype", "monster_cockroach"}, {"origin", "0 0 0"}, {"targetname", "nest"}, {"monstercount", "2"}, {"spawnflags", "4"}})});
    expect(roaches.living().empty(), "makers: no cockroach yet");
    roaches.fire("nest");
    roaches.run(0.1f);
    expect(roaches.living().size() == 1 && roaches.living()[0].classname == "monster_cockroach", "makers: a cockroach comes");

    Chamber c({entity("monstermaker", {{"monstertype", "monster_snark"}, {"origin", "150 -300 30"}, {"targetname", "nest"}, {"monstercount", "1"}, {"delay", "0.1"}})});
    c.run(200);
    expect(c.engine.player_health() == 100, "makers: a closed nest is safe");
    c.sim().fire_target("nest");
    c.run(400);
    expect(c.engine.player_health() < 100, "makers: snarks slip out of it and bite");
    std::string count;
    c.sim().serialize_state(count);
    expect(c.sim().take_snark_events().empty(), "makers: no more than the map wants");
}

} // namespace

void run_water_and_belt_tests() {
    test_moving_water();
    test_swimmer();
    test_belts();
    test_makers();
}
