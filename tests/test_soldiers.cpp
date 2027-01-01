// The soldiers of the campaign: what they notice, how they shoot, and how they work together.

#include "campaign_sim.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

using namespace campaign;

namespace {

using Task = world::SoldierMind::Task;

formats::BspEntityData soldier(const std::string& origin, Keys keys = {}) {
    keys["origin"] = origin;
    return entity("monster_human_grunt", std::move(keys));
}

// Nobody sneaks up on a guard from the front, but from behind it works.
void test_senses() {
    const auto notices = [](const std::string& angle, bool noise) {
        Sim s({soldier("0 0 0", {{"angle", angle}})});
        s.player = {0.0f, 400.0f, 36.0f};
        s.run(0.5f);
        if (noise) s.sim.report_noise(s.player, 1000.0f);
        s.run(1.0f);
        return s.npc().enemy_id == world::kNpcEnemyPlayer;
    };
    expect(notices("90", false), "soldiers: one who looks at the player notices them");
    expect(!notices("270", false), "soldiers: one who looks away does not");
    expect(notices("270", true), "soldiers: a noise makes him turn around");

    Sim s({entity("monster_zombie", {{"origin", "0 0 0"}, {"angle", "270"}})});
    s.player = {0.0f, 200.0f, 36.0f};
    s.run(1.5f);
    expect(s.npc().enemy_id < 0, "senses: a zombie has no eyes in its back either");
    (void)s.sim.damage_npc(s.npc().id, 1.0f);
    s.run(0.2f);
    expect(s.npc().enemy_id == world::kNpcEnemyPlayer, "senses: but it feels a shot");
    (void)s.sim.damage_npc(s.npc().id, 1.0f);
}

void test_shooting() {
    Sim s({soldier("0 0 0", {{"angle", "90"}, {"weapons", "1"}})});
    s.player = {0.0f, 600.0f, 36.0f};
    s.run(0.3f);
    expect(s.hits == 0, "soldiers: nobody shoots in the moment in which he sees somebody");

    int bullets = 0, hits = 0, reloads = 0;
    bool was_reloading = false;
    i32 fewest = 100;
    for (int i = 0; i < 2000; ++i) {
        s.run(kDt);
        for (const auto& b : s.sim.take_npc_bullets()) {
            ++bullets;
            hits += b.hit == world::NpcBulletEvent::Hit::Player ? 1 : 0;
        }
        const auto& mind = s.npc().soldier;
        fewest = std::min(fewest, mind.rounds);
        reloads += mind.task == Task::Reload && !was_reloading ? 1 : 0;
        was_reloading = mind.task == Task::Reload;
    }
    expect(bullets > 60 && hits > bullets / 10 && hits < bullets * 8 / 10, "soldiers: some bullets hit, and some miss");
    expect(hits == s.hits && std::abs(s.damage - 4.0f * static_cast<f32>(hits)) < 0.1f, "soldiers: every bullet that hits costs the same");
    expect(fewest == 0 && reloads >= 1, "soldiers: the magazine gets empty, and he reloads");

    Sim close({soldier("0 0 0", {{"angle", "90"}})});
    close.player = {0.0f, 40.0f, 36.0f};
    bool kicks = false;
    for (int i = 0; i < 100; ++i) {
        close.run(kDt);
        kicks = kicks || close.npc().soldier.task == Task::Kick;
    }
    expect(kicks && close.hits > 0, "soldiers: who comes close gets kicked");

    Sim shotgun({soldier("0 0 0", {{"angle", "90"}, {"weapons", "8"}})});
    shotgun.player = {0.0f, 300.0f, 36.0f};
    std::size_t most = 0;
    for (int i = 0; i < 150; ++i) {
        shotgun.run(kDt);
        most = std::max(most, shotgun.sim.take_npc_bullets().size());
    }
    expect(most == 5 && shotgun.npc().body == 2 + 4, "soldiers: a shotgun fires five pellets at once, and looks like a shotgun");
}

void test_squad() {
    Sim s({soldier("0 0 0", {{"angle", "90"}, {"netname", "alpha"}, {"weapons", "1"}}), soldier("100 0 0", {{"angle", "270"}, {"netname", "alpha"}, {"weapons", "1"}}),
           soldier("200 0 0", {{"angle", "270"}, {"netname", "alpha"}, {"weapons", "1"}}), soldier("300 0 0", {{"angle", "270"}, {"netname", "alpha"}, {"weapons", "1"}}),
           soldier("0 -3000 0", {{"angle", "270"}, {"netname", "bravo"}})});
    s.player = {100.0f, 600.0f, 36.0f};
    std::size_t most = 0;
    std::set<i32> shooters;
    s.run(0.3f);
    const auto& npcs = s.sim.npcs();
    expect(std::all_of(npcs.begin(), npcs.begin() + 4, [](const auto& n) { return n.enemy_id == world::kNpcEnemyPlayer; }), "soldiers: one sees the enemy, and the whole squad knows");
    for (int i = 0; i < 1000; ++i) {
        s.run(kDt);
        std::size_t shooting = 0;
        for (const auto& n : npcs) {
            if (n.soldier.task != Task::Shoot) continue;
            ++shooting;
            shooters.insert(n.id);
        }
        most = std::max(most, shooting);
    }
    expect(most == 2 && shooters.size() >= 3, "soldiers: two shoot at the same time, and they take turns");
    expect(npcs[4].enemy_id < 0, "soldiers: another squad does not know it");
    expect(s.heard.contains("HG_ALERT"), "soldiers: somebody shouts");
}

void test_grenades() {
    Sim s({soldier("0 0 0", {{"angle", "90"}, {"weapons", "3"}})});
    s.player = {0.0f, 700.0f, 36.0f};
    std::vector<world::NpcGrenadeEvent> thrown;
    for (int i = 0; i < 4000 && thrown.empty(); ++i) {
        s.run(kDt);
        thrown = s.sim.take_npc_grenades();
    }
    expect(thrown.size() == 1 && !thrown.front().launched, "soldiers: sooner or later he throws a grenade");
    const auto& g = thrown.front();
    const f32 seconds = (700.0f - g.pos_goldsrc.y) / g.velocity_goldsrc.y;
    const f32 height = g.pos_goldsrc.z + g.velocity_goldsrc.z * seconds - 0.5f * world::projectile_gravity(world::ProjectileKind::HandGrenade) * seconds * seconds;
    expect(std::abs(height - 12.0f) < 40.0f && std::abs(g.velocity_goldsrc.x) < 1.0f, "soldiers: it comes down at the feet of the player");

    Sim flees({soldier("0 0 0", {{"angle", "90"}})});
    flees.run(0.1f);
    const auto away = [&] { return std::hypot(flees.npc().origin_goldsrc.x - 60.0f, flees.npc().origin_goldsrc.y); };
    const f32 before = away();
    for (int i = 0; i < 75; ++i) {
        flees.sim.report_danger({60.0f, 0.0f, 0.0f}, 300.0f);
        flees.run(kDt);
    }
    expect(away() > before + 100.0f, "soldiers: everybody runs from a grenade");
}

// Aliens and soldiers hate each other, and whoever is hit goes after the one who did it.
void test_sides() {
    Sim s({soldier("0 0 0", {{"angle", "0"}}), entity("monster_zombie", {{"origin", "300 0 0"}, {"angle", "180"}})});
    s.player = {0.0f, -700.0f, 36.0f};
    s.run(1.0f);
    expect(s.npc(0).enemy_id == s.npc(1).id && s.npc(1).enemy_id == s.npc(0).id, "sides: a soldier and a zombie fight each other");
    s.run(15.0f);
    expect(s.living().size() == 1, "sides: until one of them is dead");

    Sim far({soldier("0 0 0", {{"angle", "0"}}), entity("monster_zombie", {{"origin", "300 0 0"}, {"angle", "180"}})});
    far.run(3.0f);
    expect(far.npc(0).enemy_id < 0 && far.npc(1).enemy_id < 0, "sides: they wait with their fight until the player is there");

    Sim pain({soldier("0 0 0", {{"angle", "180"}}), entity("monster_barney", {{"origin", "900 0 0"}})});
    (void)pain.sim.damage_npc(pain.npc(0).id, 5.0f, pain.npc(1).id);
    expect(pain.npc(0).enemy_id == pain.npc(1).id, "sides: a soldier whom a guard shoots blames the guard and not the player");
    Sim steam({soldier("0 0 0", {{"angle", "180"}})});
    steam.run(0.1f);
    (void)steam.sim.damage_npc(steam.npc().id, 5.0f, world::kNobody);
    expect(steam.npc().enemy_id < 0, "sides: nobody is to blame for hot steam");
}

void test_dropped_weapons() {
    Chamber c({soldier("0 -420 0", {{"weapons", "8"}}), entity("monster_barney", {{"origin", "200 -420 0"}}), soldier("-200 -420 0", {{"spawnflags", "1024"}})});
    c.run(20);
    expect(c.sim().pickup_count() == 0u, "weapons: nobody has lost his weapon yet");
    for (const std::size_t i : {0u, 1u, 2u}) (void)c.sim().damage_npc(c.sim().npcs().at(i).id, 1000.0f);
    c.run(100);
    expect(c.sim().pickup_count() == 2u, "weapons: the dead leave them behind, apart from those who should not");
    const auto& items = c.sim().pickups();
    expect(items.at(0).weapon == world::WeaponId::Shotgun && items.at(1).weapon == world::WeaponId::Handgun9mm, "weapons: a shotgun and the pistol of the guard");
    expect(items.at(0).origin_goldsrc.z < 8.0f && std::abs(items.at(0).origin_goldsrc.x) < 32.0f, "weapons: they lie on the floor next to their owner");
    expect(c.sim().npcs().at(0).body / 4 == 2, "weapons: and his hands are empty");

    std::string saved;
    c.sim().serialize_state(saved);
    Chamber again({soldier("0 -420 0", {{"weapons", "8"}}), entity("monster_barney", {{"origin", "200 -420 0"}}), soldier("-200 -420 0", {{"spawnflags", "1024"}})});
    again.sim().deserialize_state(saved);
    expect(again.sim().pickup_count() == 2u && again.sim().pickups().at(0).respawn_timer <= 0.0f, "weapons: a saved game keeps them");
}

} // namespace

void run_soldier_tests() {
    test_senses();
    test_shooting();
    test_squad();
    test_grenades();
    test_sides();
    test_dropped_weapons();
}
