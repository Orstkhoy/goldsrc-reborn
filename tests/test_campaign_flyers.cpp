// The Apache, the Osprey and its soldiers, the Ichthyosaur, and the birds of the last map.

#include "campaign_sim.hpp"

using namespace gsr;
using namespace campaign;

namespace {

using formats::BspEntityData;

BspEntityData corner(const std::string& name, const std::string& at, const std::string& next, const std::string& speed = "500") {
    return entity("path_corner", {{"targetname", name}, {"origin", at}, {"target", next}, {"speed", speed}});
}

BspEntityData apache(const std::string& flags, const std::string& at = "0 0 500") {
    return entity("monster_apache", {{"targetname", "heli"}, {"origin", at}, {"target", "p1"}, {"spawnflags", flags}, {"globalname", "heli1"}});
}

void test_apache_flies() {
    Sim s({apache("4"), corner("p1", "3000 0 500", "p2"), corner("p2", "3000 3000 500", "p1")});
    s.player = {0.0f, 90000.0f, 36.0f};
    s.run(1.0f);
    expect(s.npc().origin_goldsrc.x == 0.0f, "apache: with the flag for it, it waits for its trigger");
    s.fire("heli");
    s.run(3.0f);
    expect(s.npc().origin_goldsrc.x > 300.0f && std::abs(s.npc().origin_goldsrc.y) < 1.0f, "apache: then it flies to its first corner");
    s.run(10.0f);
    expect(s.npc().origin_goldsrc.y > 500.0f, "apache: and on to the next one");
    expect(std::abs(s.npc().origin_goldsrc.z + s.npc().model_offset_z - 500.0f) < 2.0f, "apache: at the height of the path");
    expect(s.hits == 0 && s.explosions == 0, "apache: it does not shoot at nobody");

    s.reload();
    const Vec3 saved = s.npc().origin_goldsrc;
    s.run(3.0f);
    expect(saved.y > 500.0f && std::abs(s.npc().origin_goldsrc.y - saved.y) > 100.0f, "apache: after loading a saved game it flies on");

    Sim at_once({apache("0"), corner("p1", "3000 0 500", "")});
    at_once.run(3.0f);
    expect(at_once.npc().origin_goldsrc.x > 300.0f, "apache: without the flag it starts by itself");
}

void test_apache_shoots() {
    Sim s({apache("0"), corner("p1", "0 0 500", "")});
    s.player = {900.0f, 0.0f, 36.0f};
    s.run(1.0f);
    expect(s.hits >= 1 && s.hits <= 4, "apache: some of its bullets hit");
    s.run(3.0f);
    expect(s.explosions == 2, "apache: it fires two rockets");
    s.run(4.0f);
    expect(s.explosions == 2, "apache: and then none for a while");
}

void test_apache_goes_down() {
    Sim s({apache("0"), corner("p1", "3000 0 500", "")});
    s.run(2.0f);
    (void)s.sim.damage_npc(s.npc().id, 249.0f);
    expect(s.npc().alive, "apache: it holds out");
    (void)s.sim.damage_npc(s.npc().id, 5.0f);
    const f32 height = s.npc().origin_goldsrc.z;
    s.run(1.0f);
    expect(!s.npc().alive && s.npc().visible && s.explosions == 1 && s.npc().origin_goldsrc.z < height - 100.0f, "apache: shot down, it burns and falls");
    s.run(12.0f);
    expect(!s.npc().visible && s.explosions == 2, "apache: and blows up in the end");
    expect(s.sim.global_states().contains("heli1") && s.sim.global_states().at("heli1") == 2, "apache: other maps hear about its death");

    Sim clean({apache("8"), corner("p1", "3000 0 500", "")});
    (void)clean.sim.damage_npc(clean.npc().id, 500.0f);
    clean.run(kDt);
    expect(!clean.npc().visible && clean.explosions == 1, "apache: with the flag for it, nothing falls down");

    Sim next({apache("0"), entity("info_landmark", {{"targetname", "lm"}, {"origin", "0 0 0"}})});
    world::ChangeLevelRequest req{};
    req.has_landmark = true;
    req.landmark_name = "lm";
    req.global_states["heli1"] = 2;
    Vec3 player{};
    (void)next.sim.apply_landmark_transition(req, player);
    expect(!next.npc().alive && !next.npc().visible, "apache: it does not come back on the next map");
}

void test_osprey_brings_soldiers() {
    Sim s({entity("monster_osprey", {{"targetname", "bird"}, {"origin", "0 0 1000"}, {"target", "a"}}),
           entity("monster_human_grunt", {{"targetname", "sarge"}, {"origin", "5000 5000 0"}, {"target", "fell"}}), bell("fell"),
           corner("a", "2000 0 1000", "b"), corner("b", "2000 2000 700", "c", "200"), corner("c", "2000 3000 400", "d", "0"), corner("d", "0 3000 1000", "a")});
    f32 lowest = 9999.0f;
    for (int i = 0; i < 300; ++i) {
        s.run(0.1f);
        lowest = std::min(lowest, s.npc(0).origin_goldsrc.z + s.npc(0).model_offset_z);
    }
    expect(lowest > 950.0f, "osprey: it stays up while no soldier is missing");
    (void)s.sim.damage_npc(s.npc(1).id, 500.0f);
    s.listen();
    expect(!s.npc(1).alive && s.heard["fell"] == 1, "osprey: a soldier dies");
    f32 back_at = -1.0f;
    for (int i = 0; i < 400 && back_at < 0.0f; ++i) {
        s.run(0.1f);
        if (s.npc(1).alive) back_at = static_cast<f32>(i);
    }
    const Vec3 at = s.npc(1).origin_goldsrc;
    expect(back_at >= 0.0f && s.npc(1).health == s.npc(1).max_health, "osprey: it brings another one");
    expect(std::abs(at.x - 2000.0f) < 250.0f && std::abs(at.y - 3000.0f) < 250.0f, "osprey: at the corner without speed");
    s.run(1.0f);
    expect(s.npc(1).on_rope && s.npc(1).origin_goldsrc.z < at.z - 100.0f, "osprey: he comes down a rope");
    (void)s.sim.damage_npc(s.npc(1).id, 500.0f);
    s.listen();
    expect(s.heard["fell"] == 1, "osprey: what the first one had to trigger does not happen twice");
}

void test_soldier_lands() {
    Chamber c({entity("monster_osprey", {{"origin", "0 -300 240"}, {"target", "c"}}), entity("monster_human_grunt", {{"origin", "300 -440 0"}}),
               corner("c", "0 -300 240", "d", "0"), corner("d", "0 -300 240", "c", "0")}, "-300 -440 36");
    (void)c.sim().damage_npc(c.sim().npcs().at(1).id, 500.0f);
    c.run(300);
    const auto& soldier = c.sim().npcs().at(1);
    expect(soldier.alive && !soldier.on_rope && std::abs(soldier.origin_goldsrc.z) < 2.0f, "osprey: the soldier lets go when he is on the floor");
}

void test_ichthyosaur() {
    Sim s({entity("monster_ichthyosaur", {{"origin", "-300 0 200"}}), entity("func_water", {{"model", "*1"}, {"skin", "-3"}})});
    s.mesh.submodels[0].mins_goldsrc = {-600.0f, -600.0f, 0.0f};
    s.mesh.submodels[0].maxs_goldsrc = {600.0f, 600.0f, 400.0f};
    s.sim.load_from_world(s.mesh);
    s.player = {300.0f, 0.0f, 200.0f};
    s.run(4.0f);
    expect(s.hits >= 1 && s.damage == 35.0f * static_cast<f32>(s.hits), "ichthyosaur: it swims to the player and bites hard");
    const int before = s.hits;
    s.run(3.0f);
    expect(s.hits - before == 2, "ichthyosaur: it needs a moment between two bites");
    s.player = {300.0f, 0.0f, 900.0f};
    s.run(5.0f);
    expect(s.hits - before == 2 && s.npc().origin_goldsrc.z + s.npc().height <= 400.0f, "ichthyosaur: it stays in the water");
}

void test_flock() {
    Sim s({entity("monster_flyer_flock", {{"origin", "0 0 1000"}, {"iFlockSize", "8"}, {"flFlockRadius", "128"}})});
    expect(s.sim.npcs().size() == 8, "flock: one entity is a whole flock");
    Chamber real({entity("monster_flyer_flock", {{"origin", "0 0 200"}, {"iFlockSize", "8"}, {"flFlockRadius", "64"}})});
    expect(real.sim().npcs().size() == 8, "flock: also with the keys as they come out of a map file");
    f32 farthest = 0.0f;
    f32 widest = 0.0f;
    for (int i = 0; i < 600; ++i) {
        s.run(0.1f);
        for (const auto& bird : s.sim.npcs()) {
            farthest = std::max(farthest, math::length(math::sub(bird.origin_goldsrc, bird.spawn_origin_goldsrc)));
            widest = std::max(widest, math::length(math::sub(bird.origin_goldsrc, s.npc().origin_goldsrc)));
        }
    }
    expect(farthest > 300.0f && farthest < 1300.0f, "flock: it flies around, but not away");
    expect(widest < 300.0f, "flock: the birds stay together");
    expect(s.sim.collect_solid_boxes().empty(), "flock: nobody bumps into a bird");
}

} // namespace

void run_campaign_flyer_tests() {
    test_apache_flies();
    test_apache_shoots();
    test_apache_goes_down();
    test_osprey_brings_soldiers();
    test_soldier_lands();
    test_ichthyosaur();
    test_flock();
}
