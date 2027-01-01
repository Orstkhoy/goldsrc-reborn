// The characters of the campaign think with the AI of the deathmatch bots: eyes, hands, squads, decisions and ways.

#include "campaign_sim.hpp"

#include <algorithm>
#include <cmath>
#include <string>

using namespace campaign;

namespace {

using Task = world::SoldierMind::Task;

formats::BspEntityData someone(const std::string& classname, const std::string& origin, const std::string& angle, Keys keys = {}) {
    keys["origin"] = origin;
    keys["angle"] = angle;
    return entity(classname, std::move(keys));
}

f32 notices_after(const std::string& classname, f32 light, bool flashes, Vec3 player) {
    Sim s({someone(classname, "0 0 0", "90")});
    s.player = player;
    s.sim.set_player_visibility(light, flashes);
    for (int i = 0; i < 400; ++i) {
        s.run(kDt);
        if (s.npc().enemy_id == world::kNpcEnemyPlayer) return static_cast<f32>(i + 1) * kDt;
    }
    return 8.0f;
}

void test_eyes() {
    const Vec3 near{0.0f, 300.0f, 36.0f}, far{300.0f, 600.0f, 36.0f};
    const f32 bright = notices_after("monster_human_grunt", 0.9f, false, near);
    expect(bright > 0.3f && bright < 1.2f, "brain: a soldier needs a moment to notice somebody");
    expect(notices_after("monster_human_assassin", 0.9f, false, near) < bright, "brain: an assassin needs less");
    const f32 dark = notices_after("monster_human_grunt", 0.02f, false, far);
    expect(dark > notices_after("monster_human_grunt", 0.9f, false, far) + 0.3f, "brain: who stands in the dark has more time");
    expect(dark > notices_after("monster_human_grunt", 0.02f, true, far) + 0.3f, "brain: but not with a flashlight");
}

// One sees the player, and calls it out. The other one looks away, and hears it a moment later.
void test_callouts() {
    const auto apart = [](const std::string& other_squad) {
        Sim s({someone("monster_human_grunt", "0 0 0", "90", {{"netname", "alpha"}}), someone("monster_human_grunt", "200 0 0", "270", {{"netname", other_squad}})});
        s.player = {0.0f, 500.0f, 36.0f};
        f32 first = -1.0f, second = -1.0f;
        for (int i = 0; i < 150; ++i) {
            const f32 now = static_cast<f32>(i) * kDt;
            if (first >= 0.0f && now > first + 0.5f) break; // By then, the shots have made the other one look himself
            s.run(kDt);
            if (first < 0.0f && s.npc(0).enemy_id >= 0) first = now;
            if (second < 0.0f && s.npc(1).enemy_id >= 0) second = now;
        }
        return std::pair{first, second};
    };
    const auto [saw, heard] = apart("alpha");
    expect(saw >= 0.0f && heard > saw + 0.1f, "brain: the squad hears about the enemy a moment later");
    expect(apart("bravo").second < 0.0f, "brain: and another squad does not");
}

// The lightning of a slave needs a moment. Who stays gets hit, and who is gone by then does not.
void test_dodging() {
    const auto hits = [](bool dodges) {
        Sim s({someone("monster_alien_slave", "0 0 0", "90")});
        s.player = {0.0f, 250.0f, 36.0f};
        for (int i = 0; i < 400 && s.hits == 0; ++i) {
            s.run(kDt);
            if (s.npc().state != world::NpcState::Attack) continue;
            if (dodges && s.npc().attack_cooldown <= 0.0f) s.player.x += 12.0f; // 600 units per second
            if (dodges && s.player.x > 200.0f) break;
        }
        for (int i = 0; i < 40 && dodges; ++i) s.run(kDt);
        return s.hits;
    };
    expect(hits(false) > 0, "brain: the lightning hits somebody who stands still");

    Sim s({someone("monster_alien_slave", "0 0 0", "90")});
    s.player = {0.0f, 250.0f, 36.0f};
    f32 saw = -1.0f, hit = -1.0f;
    for (int i = 0; i < 400 && hit < 0.0f; ++i) {
        s.run(kDt);
        if (saw < 0.0f && s.npc().enemy_id >= 0) saw = static_cast<f32>(i) * kDt;
        if (s.hits > 0) hit = static_cast<f32>(i) * kDt;
    }
    expect(saw >= 0.0f && hit > saw + 0.7f, "brain: nobody gets hit in the moment in which a monster sees them");

    // Behind it, before the attack lands
    Sim gone({someone("monster_zombie", "0 0 0", "90")});
    gone.player = {0.0f, 60.0f, 36.0f};
    for (int i = 0; i < 400; ++i) {
        gone.run(kDt);
        if (gone.npc().state == world::NpcState::Attack && gone.npc().enemy_id >= 0) break;
    }
    expect(gone.hits == 0, "brain: a zombie lifts its arms before it hits");
    gone.player = {0.0f, -60.0f, 36.0f};
    gone.run(0.45f);
    expect(gone.hits == 0, "brain: and misses somebody who is behind it by then");
}

// He steps to the side while he shoots, and does not stand there like a tree.
void test_strafing() {
    Sim s({someone("monster_human_grunt", "0 0 0", "90", {{"weapons", "1"}})});
    s.player = {0.0f, 350.0f, 36.0f};
    f32 left = 0.0f, right = 0.0f;
    int steps = 0;
    for (int i = 0; i < 1000; ++i) {
        s.run(kDt);
        left = std::min(left, s.npc().origin_goldsrc.x);
        right = std::max(right, s.npc().origin_goldsrc.x);
        steps += s.npc().strafes != 0 ? 1 : 0;
    }
    expect(steps > 50 && right - left > 40.0f, "brain: a soldier strafes while he fights");
}

// A guard shoots real bullets at a monster now, and none of them hurts the player.
void test_guard() {
    Sim s({someone("monster_barney", "0 0 0", "90"), someone("monster_zombie", "0 400 0", "270")});
    s.player = {60.0f, 100.0f, 36.0f};
    int bullets = 0;
    for (int i = 0; i < 500; ++i) {
        s.run(kDt);
        bullets += static_cast<int>(s.sim.take_npc_bullets().size());
    }
    expect(bullets > 2 && s.npc(1).health < s.npc(1).max_health, "brain: a guard hits a monster with bullets");

    Sim behind({someone("monster_barney", "0 0 0", "180"), someone("monster_zombie", "60 0 0", "180")});
    behind.player = {0.0f, 400.0f, 36.0f};
    behind.run(8.0f);
    expect(behind.npc(1).health < behind.npc(1).max_health, "brain: a guard turns around when something hits him from behind");
}

// He knows his own steps, so he also hits a close monster while he strafes.
void test_aim_while_moving() {
    Sim s({someone("monster_human_grunt", "0 0 0", "0", {{"weapons", "1"}}), someone("monster_zombie", "300 0 0", "180")});
    s.player = {0.0f, -700.0f, 36.0f};
    int bullets = 0, hits = 0;
    for (int i = 0; i < 750 && s.npc(1).alive; ++i) {
        s.run(kDt);
        for (const auto& b : s.sim.take_npc_bullets()) {
            ++bullets;
            hits += b.hit == world::NpcBulletEvent::Hit::Body ? 1 : 0;
        }
    }
    expect(bullets > 5 && hits * 4 > bullets, "brain: every fourth bullet hits a close monster, at least");
}

bool sees(Chamber& c, const world::NpcEntity& npc) {
    const Vec3 eye{c.player().x, c.player().y, c.player().z + 28.0f};
    const Vec3 head{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + 50.0f};
    return c.engine.collision().trace_hull_ignoring(eye, head, 0u, -10000 - npc.id).fraction >= 0.99f;
}

// A badly hurt soldier goes behind one of the two pillars of the doorway.
void test_cover() {
    Chamber c({someone("monster_human_grunt", "0 400 0", "270", {{"weapons", "1"}})}, "0 0 36");
    for (int i = 0; i < 300 && c.sim().npcs().at(0).enemy_id < 0; ++i) c.run(1);
    expect(c.sim().npcs().at(0).enemy_id == world::kNpcEnemyPlayer, "brain: he has seen the player");
    (void)c.sim().damage_npc(c.sim().npcs().at(0).id, c.sim().npcs().at(0).max_health * 0.75f);
    bool hides = false, hidden = false;
    for (int i = 0; i < 400 && !hidden; ++i) {
        c.run(1);
        const auto& npc = c.sim().npcs().at(0);
        hides = hides || npc.soldier.task == Task::Hide;
        hidden = hides && !sees(c, npc);
    }
    expect(hides, "brain: a badly hurt soldier looks for cover");
    expect(hidden, "brain: and finds it");
}

} // namespace

void run_npc_brain_tests() {
    test_eyes();
    test_callouts();
    test_dodging();
    test_strafing();
    test_guard();
    test_aim_while_moving();
    test_cover();
}
