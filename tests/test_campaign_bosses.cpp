// The tentacle, the Gonarch with its path, and the Nihilanth.

#include "campaign_sim.hpp"

using namespace gsr;
using namespace campaign;

namespace {

constexpr f32 kStanding = 600.0f; // A tentacle that is up is higher than this

void walk(Sim& s, Vec3 velocity, f32 seconds) {
    for (f32 t = 0.0f; t < seconds; t += kDt) {
        s.player = math::add(s.player, {velocity.x * kDt, velocity.y * kDt, velocity.z * kDt});
        s.run(kDt);
    }
}

formats::BspEntityData tentacle() {
    return entity("monster_tentacle", {{"targetname", "t"}, {"origin", "0 0 0"}});
}

void test_tentacle_hears() {
    Sim s({tentacle()});
    s.player = {250.0f, 0.0f, 36.0f};
    s.run(5.0f);
    expect(s.hits == 0, "tentacle: it does not notice a player who stands still");
    walk(s, {0.0f, 40.0f, 0.0f}, 2.0f);
    expect(s.hits == 0, "tentacle: nor one who sneaks");
    s.player = {250.0f, 0.0f, 36.0f};
    s.run(1.0f);
    walk(s, {0.0f, 200.0f, 0.0f}, 0.2f);
    expect(s.hits == 0, "tentacle: a blow takes a moment");
    s.run(1.0f);
    expect(s.hits == 1 && s.damage == 200.0f, "tentacle: it strikes where it heard steps");

    Sim runner({tentacle()});
    runner.player = {250.0f, -200.0f, 36.0f};
    walk(runner, {0.0f, 300.0f, 0.0f}, 0.1f);
    walk(runner, {0.0f, 300.0f, 0.0f}, 1.0f);
    expect(runner.hits == 0, "tentacle: who keeps running is away before the blow lands");

    Sim decoy({tentacle()});
    decoy.player = {250.0f, 0.0f, 36.0f};
    decoy.run(1.0f);
    decoy.sim.report_noise({-250.0f, 0.0f, 36.0f}, 1000.0f);
    decoy.run(2.0f);
    expect(decoy.hits == 0 && std::abs(std::cos(decoy.npc().yaw_radians) + 1.0f) < 0.2f, "tentacle: a noise elsewhere distracts it");

    Sim near({tentacle()});
    near.player = {100.0f, 0.0f, 36.0f};
    near.sim.report_noise(near.player, 100.0f);
    near.run(1.0f);
    expect(near.hits == 1 && near.damage == 50.0f, "tentacle: it sweeps the floor close to itself");

    Sim high({tentacle()});
    high.player = {250.0f, 0.0f, 436.0f};
    high.sim.report_noise(high.player, 300.0f);
    high.run(1.0f);
    expect(high.hits == 1, "tentacle: it reaches the higher floors");
    high.player.z = 900.0f;
    high.run(1.0f);
    high.sim.report_noise(high.player, 1000.0f);
    high.run(1.0f);
    expect(high.hits == 1, "tentacle: but not everything");

    Sim far({tentacle()});
    far.player = {500.0f, 0.0f, 36.0f};
    far.sim.report_noise(far.player, 1000.0f);
    far.run(1.0f);
    expect(far.hits == 0, "tentacle: its length has a limit");
}

void test_tentacle_defeat() {
    Sim s({tentacle()});
    for (int i = 0; i < 20; ++i) (void)s.sim.damage_npc(s.npc().id, 50.0f);
    s.run(1.0f);
    expect(s.npc().alive && s.npc().height < 50.0f, "tentacle: gunfire only drives it into its pit");
    s.player = {250.0f, 0.0f, 36.0f};
    s.sim.report_noise(s.player, 1000.0f);
    s.run(1.0f);
    expect(s.hits == 0, "tentacle: it does not strike from there");
    s.run(6.0f);
    expect(s.npc().height > kStanding, "tentacle: it comes back");
    s.fire("t");
    s.run(1.0f);
    s.reload();
    s.sim.report_noise(s.player, 1000.0f);
    s.run(10.0f);
    expect(s.hits == 0 && s.npc().height < 50.0f, "tentacle: a trigger beats it for good, also in a saved game");

    const auto fire = [](const std::string& flags) {
        return entity("trigger_hurt", {{"targetname", "fire"}, {"model", "*1"}, {"dmg", "100"}, {"spawnflags", flags}});
    };
    Sim burnt({tentacle(), fire("10")}); // Off at first, and it spares players
    burnt.run(1.0f);
    expect(burnt.npc().height > kStanding, "tentacle: a hazard that is off does nothing");
    burnt.fire("fire");
    burnt.run(1.0f);
    expect(burnt.npc().height < 50.0f, "tentacle: a hazard that starts beats it");
    Sim pit({tentacle(), fire("0")});
    pit.run(1.0f);
    expect(pit.npc().height > kStanding, "tentacle: a pit that always hurts is its home");
}

void test_tentacle_second_hazard() {
    const auto hazard = [](const std::string& name, const std::string& flags) {
        return entity("trigger_hurt", {{"targetname", name}, {"model", "*1"}, {"dmg", "100"}, {"spawnflags", flags}});
    };
    Sim s({tentacle(), hazard("pit", "8"), hazard("rocket", "10")});
    s.run(1.0f);
    s.reload();
    s.run(1.0f);
    expect(s.npc().height > kStanding, "tentacle: it lives in a pit that hurts");
    s.fire("rocket");
    s.run(1.0f);
    expect(s.npc().height < 50.0f, "tentacle: a second hazard still beats it there");
}

// Its model shows it at the height where it strikes. Every other animation lies in the pit, where nobody sees it.
void test_tentacle_shows_itself() {
    Sim s({tentacle()});
    s.run(0.1f);
    expect(s.npc().active_sequence_name == "Lev3_Idle", "tentacle: it stands upright at first");
    const auto after_noise = [&](f32 height, f32 seconds) {
        s.sim.report_noise({180.0f, 0.0f, height}, 1000.0f);
        s.run(seconds);
        return s.npc().active_sequence_name;
    };
    expect(after_noise(36.0f, 0.3f) == "Floor_Strike", "tentacle: it strikes at the floor");
    s.run(2.0f);
    expect(s.npc().active_sequence_name == "Floor_Idle", "tentacle: and stays at that height");
    expect(after_noise(300.0f, 0.3f) == "Lev1_Strike", "tentacle: it reaches the first level");
    s.run(2.0f);
    expect(after_noise(484.0f, 0.3f) == "Lev2_Strike", "tentacle: and the second one");
    s.fire("t");
    s.run(0.1f);
    expect(s.npc().active_sequence_name == "Pit_Idle", "tentacle: beaten, it lies in its pit");
}

// The ladder of c1a4i switches the tentacles "on". That is a noise at the player's place, and only the rocket beats them.
void test_tentacle_switched_on() {
    const auto relay = [](const std::string& name, const std::string& state) {
        return entity("trigger_relay", {{"targetname", name}, {"target", "t"}, {"triggerstate", state}});
    };
    Sim s({tentacle(), relay("ladder", "1"), relay("rocket", "0")});
    s.player = {180.0f, 0.0f, 36.0f};
    s.run(2.0f);
    expect(s.hits == 0, "tentacle: nobody makes a noise");
    s.fire("ladder");
    s.run(3.0f);
    expect(s.npc().height > kStanding && s.npc().active, "tentacle: the ladder does not beat it");
    expect(s.hits > 0, "tentacle: it strikes at the player who set off the trigger");
    s.fire("rocket");
    s.run(1.0f);
    expect(s.npc().height < 50.0f && !s.npc().active, "tentacle: the rocket beats it");
}

// The trick of Blast Pit: a grenade makes its noise where it explodes, not where it is thrown.
void test_throwing_is_silent() {
    const auto strikes = [](world::WeaponId weapon) {
        Chamber c({entity("monster_tentacle", {{"origin", "0 -480 0"}})}, "0 300 36");
        c.engine.weapons().give_weapon(weapon, 5);
        c.engine.select_weapon(weapon);
        c.run(500);
        const auto attacks = [&] { return c.sim().npcs().at(0).state == world::NpcState::Attack; };
        expect(!attacks(), "tentacle: a player who stands still is not heard");
        physics::MoveCommand cmd{};
        cmd.pitch = 0.3f;
        bool heard = false;
        for (int i = 0; i < 120; ++i) { // The fuse is longer than that
            cmd.fire = i < 5;
            c.engine.step_player(cmd, 0.01f);
            heard = heard || attacks();
        }
        return heard;
    };
    expect(strikes(world::WeaponId::Handgun9mm), "tentacle: it hears a shot");
    expect(!strikes(world::WeaponId::HandGrenade), "tentacle: it does not hear the throw of a grenade");
    expect(!strikes(world::WeaponId::Snark), "tentacle: nor that of a snark");
}

// The test chamber: the door *2 stands between the tentacle and the player.
void test_tentacle_walls() {
    Chamber c({entity("monster_tentacle", {{"origin", "0 -480 0"}}),
               entity("func_door", {{"targetname", "d"}, {"model", "*2"}, {"origin", "0 -720 0"}, {"angle", "-1"}, {"wait", "-1"}, {"speed", "400"}})});
    const auto noise = [&] {
        c.sim().report_noise({0.0f, -300.0f, 36.0f}, 1000.0f);
        c.run(100);
    };
    c.run(100);
    noise();
    expect(c.engine.player_health() == 100, "tentacle: a wall protects the player");
    c.sim().fire_target("d");
    c.run(100);
    noise();
    expect(c.engine.is_player_dead(), "tentacle: without the wall, one blow kills");
}

void test_gonarch() {
    Sim s({entity("monster_bigmomma", {{"origin", "0 0 0"}, {"target", "n1"}, {"TriggerTarget", "dead"}, {"TriggerCondition", "4"}}),
           entity("info_bigmomma", {{"targetname", "n3"}, {"origin", "600 300 0"}, {"health", "100"}, {"reachtarget", "at3"}, {"target", "won"}}),
           entity("info_bigmomma", {{"targetname", "n1"}, {"origin", "300 0 0"}, {"reachdelay", "2"}, {"message", "at1"}, {"target", "n2"}}),
           entity("info_bigmomma", {{"targetname", "n2"}, {"origin", "600 0 0"}, {"health", "200"}, {"reachtarget", "at2"}, {"target", "n3"}}),
           bell("at1"), bell("at2"), bell("at3"), bell("won"), bell("dead")});
    s.run(1.0f);
    (void)s.sim.damage_npc(s.npc().id, 5000.0f);
    expect(s.npc().alive, "gonarch: it cannot die on its way");
    s.run(2.0f);
    expect(s.heard["at1"] == 1 && s.heard["at2"] == 0, "gonarch: the first node fires its target");
    s.run(1.0f);
    expect(s.npc().origin_goldsrc.x < 320.0f, "gonarch: it waits at the node");
    s.run(4.0f);
    expect(s.heard["at2"] == 1, "gonarch: then it goes on");
    s.run(5.0f);
    (void)s.sim.damage_npc(s.npc().id, 299.0f);
    s.run(2.0f);
    expect(s.heard["at3"] == 0 && s.npc().origin_goldsrc.x > 560.0f && s.npc().origin_goldsrc.y < 20.0f,
           "gonarch: it stays until the health of the node is used up");
    s.reload();
    (void)s.sim.damage_npc(s.npc().id, 50.0f);
    s.run(1.0f);
    expect(s.npc().alive && s.npc().origin_goldsrc.y > 50.0f, "gonarch: then it flees to the next node, also in a saved game");
    s.run(4.0f);
    expect(s.heard["at3"] == 1 && s.heard["at1"] == 1 && s.heard["at2"] == 1, "gonarch: every node fires once");
    s.reload();
    expect(s.heard["won"] == 0 && s.heard["dead"] == 0, "gonarch: it is not dead yet");
    (void)s.sim.damage_npc(s.npc().id, 151.0f);
    s.listen();
    expect(!s.npc().alive && s.heard["won"] == 1 && s.heard["dead"] == 1, "gonarch: at the end of its path it dies and fires its targets");

    Sim plain({entity("monster_bigmomma", {{"origin", "0 0 0"}, {"target", "won"}}),
               entity("info_bigmomma", {{"targetname", "b"}, {"origin", "200 0 0"}, {"health", "10"}, {"reachtarget", "at2"}}),
               entity("info_bigmomma", {{"targetname", "a"}, {"origin", "100 0 0"}, {"reachtarget", "at1"}, {"target", "b"}}),
               bell("at1"), bell("at2"), bell("won")});
    plain.run(4.0f);
    expect(plain.heard["at1"] == 1 && plain.heard["at2"] == 1, "gonarch: it finds the start of the path by itself");
    (void)plain.sim.damage_npc(plain.npc().id, 100.0f);
    plain.listen();
    expect(plain.heard["won"] == 1, "gonarch: `target` fires on death when it is no node");
}

void test_gonarch_fights() {
    Sim close({entity("monster_bigmomma", {{"origin", "0 0 0"}})});
    close.player = {100.0f, 0.0f, 36.0f};
    close.run(1.0f);
    expect(close.hits == 1 && close.damage == 50.0f, "gonarch: it kicks a player who is close");

    Sim far({entity("monster_bigmomma", {{"origin", "0 0 0"}})});
    far.player = {500.0f, 0.0f, 36.0f};
    far.run(0.5f);
    expect(far.hits == 0, "gonarch: the acid needs time to arrive");
    far.run(2.0f);
    expect(far.hits == 1 && far.damage > 30.0f, "gonarch: it throws acid at a player far away");
    Sim dodge({entity("monster_bigmomma", {{"origin", "0 0 0"}})});
    dodge.player = {500.0f, 0.0f, 36.0f};
    dodge.run(0.2f);
    dodge.player = {500.0f, 400.0f, 36.0f};
    dodge.run(1.2f);
    expect(dodge.hits == 0, "gonarch: the player can dodge it");

    // Its way leads into the wall behind which the node is
    Chamber c({entity("monster_bigmomma", {{"origin", "-200 -400 0"}, {"target", "n"}}),
               entity("info_bigmomma", {{"targetname", "n"}, {"origin", "200 -400 0"}, {"health", "50"}}),
               entity("func_wall", {{"model", "*2"}, {"origin", "0 -760 0"}})});
    c.run(1000);
    expect(math::length(math::sub(c.sim().npcs().at(0).origin_goldsrc, {200.0f, -400.0f, 0.0f})) < 60.0f, "gonarch: it gets to its node in a real room");
}

// Its fight goes over three maps. At the seam it waits for the player, and the nodes there have the same names.
void test_gonarch_waits_at_the_seam() {
    Sim s({entity("monster_bigmomma", {{"origin", "0 0 0"}, {"netname", "n1"}}),
           entity("info_bigmomma", {{"targetname", "n0"}, {"origin", "0 900 0"}, {"reachtarget", "wrong"}, {"target", "n1"}}),
           entity("info_bigmomma", {{"targetname", "n1"}, {"origin", "200 0 0"}, {"target", "seam"}}),
           entity("info_bigmomma", {{"targetname", "seam"}, {"origin", "400 0 0"}, {"spawnflags", "3"}, {"target", "beyond"}}),
           entity("info_bigmomma", {{"targetname", "beyond"}, {"origin", "400 300 0"}, {"reachtarget", "wrong"}}), bell("wrong")});
    s.run(10.0f);
    expect(s.heard["wrong"] == 0, "gonarch: `netname` names the first node, and it waits at a node with the flag for it");
    expect(std::abs(s.npc().origin_goldsrc.x - 400.0f) < 20.0f && std::abs(s.npc().origin_goldsrc.y) < 1.0f, "gonarch: it waits right there");
    (void)s.sim.damage_npc(s.npc().id, 5000.0f);
    s.run(3.0f);
    expect(s.npc().alive && s.heard["wrong"] == 0, "gonarch: no weapon can kill it or drive it away there");
}

void test_gonarch_runs_and_roars() {
    const auto way = [](const char* flags, const char* roar) {
        Sim s({entity("monster_bigmomma", {{"origin", "0 0 0"}, {"netname", "a"}}),
               entity("info_bigmomma", {{"targetname", "a"}, {"origin", "10 0 0"}, {"target", "b"}}),
               entity("info_bigmomma", {{"targetname", "b"}, {"origin", "2000 0 0"}, {"spawnflags", flags}, {"presequence", roar}})});
        s.run(1.0f);
        const std::string sequence = s.npc().active_sequence_name;
        s.run(3.0f);
        return std::pair{s.npc().origin_goldsrc.x, sequence};
    };
    expect(way("1", "").first > way("0", "").first * 1.8f, "gonarch: it runs to a node with the flag for it");
    expect(way("0", "angry1").second == "angry1" && way("0", "").second.empty(), "gonarch: it plays `presequence` before it sets out");
    expect(way("0", "angry1").first < way("0", "").first - 100.0f && way("0", "angry1").first > 200.0f, "gonarch: it stands still for that, then it goes");
}

// In its last map it stands on a monster clip, until the map takes that away.
void test_gonarch_falls_with_the_clip() {
    // The crate *6 as a clip, high above the open floor
    Chamber c({entity("monster_bigmomma", {{"origin", "-160 -160 180"}, {"spawnflags", "4"}}),
               entity("func_monsterclip", {{"targetname", "web"}, {"model", "*6"}, {"origin", "0 0 100"}}),
               entity("trigger_relay", {{"targetname", "cut"}, {"killtarget", "web"}})});
    const auto height = [&] { return c.sim().npcs().at(0).origin_goldsrc.z; };
    c.run(200);
    const f32 on_clip = height();
    expect(on_clip > 120.0f, "gonarch: a monster clip below it is a floor");
    std::string before;
    c.sim().serialize_state(before);
    c.sim().fire_target("cut");
    c.run(5);
    std::string after;
    c.sim().serialize_state(after);
    c.run(200);
    expect(height() < 20.0f, "gonarch: it falls when the map removes the clip");
    c.sim().deserialize_state(before);
    c.run(200);
    expect(std::abs(height() - on_clip) < 1.0f, "gonarch: the clip is back in the saved game from before");
    c.sim().deserialize_state(after);
    c.run(200);
    expect(height() < 20.0f, "gonarch: and gone in the one from after");
}

void test_nihilanth() {
    Sim s({entity("monster_nihilanth", {{"origin", "800 0 600"}, {"target", "won"}}), entity("info_target", {{"targetname", "n_max"}, {"origin", "0 0 200"}}),
           bell("won"), bell("n_dead")});
    s.player = {0.0f, 0.0f, 36.0f};
    s.run(10.0f);
    const f32 middle = s.npc().origin_goldsrc.z + s.npc().height * 0.5f;
    expect(s.hits >= 5 && s.damage == 30.0f * static_cast<f32>(s.hits), "nihilanth: it fires volleys of energy balls");
    expect(middle > 150.0f && middle < 210.0f, "nihilanth: it flies above the player, but not higher than n_max");
    f32 way = 0.0f;
    for (int i = 0; i < 50; ++i) { // It may turn around in that second
        const Vec3 before = s.npc().origin_goldsrc;
        s.run(kDt);
        way += math::length(math::sub(s.npc().origin_goldsrc, before));
    }
    expect(way > 40.0f, "nihilanth: it keeps moving");
    (void)s.sim.damage_npc(s.npc().id, 799.0f);
    expect(s.npc().alive, "nihilanth: 800 health");
    (void)s.sim.damage_npc(s.npc().id, 2.0f);
    s.run(1.0f);
    expect(!s.npc().alive && s.heard["n_dead"] == 1 && s.heard["won"] == 1, "nihilanth: its death fires n_dead");
    s.hits = 0;
    s.run(2.0f);
    s.reload();
    s.run(4.0f);
    expect(s.npc().visible && s.hits == 0, "nihilanth: it takes a while to fall apart");
    s.run(2.0f);
    expect(!s.npc().visible, "nihilanth: then nothing is left");
    s.reload();
    s.run(10.0f);
    expect(s.heard["n_dead"] == 1 && !s.npc().visible, "nihilanth: all this happens once");
}

// c4a3: n_dead starts the last scene, and that triggers the Nihilanth, which sends the player through n_ending.
void test_nihilanth_ends_the_game() {
    Sim s({entity("monster_nihilanth", {{"origin", "800 0 200"}, {"targetname", "nihilanth"}}),
           entity("trigger_relay", {{"targetname", "n_dead"}, {"target", "nihilanth"}, {"delay", "10"}}),
           entity("trigger_relay", {{"targetname", "wake"}, {"target", "nihilanth"}, {"triggerstate", "1"}}),
           entity("trigger_teleport", {{"targetname", "n_ending"}, {"model", "*1"}, {"target", "petal"}}),
           entity("info_teleport_destination", {{"targetname", "petal"}, {"origin", "500 600 700"}})});
    s.fire("wake");
    s.fire("nihilanth");
    s.run(1.0f);
    expect(s.sim.take_teleport_events().empty(), "nihilanth: nobody leaves while it lives");
    (void)s.sim.damage_npc(s.npc().id, 5000.0f);
    s.run(9.0f);
    s.reload();
    expect(s.sim.take_teleport_events().empty(), "nihilanth: the last scene takes its time");
    s.run(2.0f);
    const auto out = s.sim.take_teleport_events();
    expect(out.size() == 1 && out[0].floor_goldsrc.z == 700.0f, "nihilanth: then the player is sent to the end of the game");
}

void test_trigger_conditions_from_bsp() {
    // Real BSP30 lumps have all entity keys lowercased by bsp30_parse.cpp ("triggertarget" / "triggercondition").
    Sim s({entity("monster_zombie", {{"origin", "150 0 0"}, {"angle", "180"}, {"triggertarget", "seen"}, {"triggercondition", "1"}}),
           entity("monster_zombie", {{"origin", "300 0 0"}, {"triggertarget", "hurt"}, {"triggercondition", "2"}}),
           entity("monster_zombie", {{"origin", "450 0 0"}, {"triggertarget", "half"}, {"triggercondition", "3"}}),
           entity("monster_zombie", {{"origin", "600 0 0"}, {"triggertarget", "died"}, {"triggercondition", "4"}}),
           bell("seen"), bell("hurt"), bell("half"), bell("died")});
    s.player = {0.0f, 0.0f, 36.0f};
    s.run(1.5f); // It needs a moment to notice somebody
    expect(s.heard["seen"] == 1 && s.heard["hurt"] == 0 && s.heard["half"] == 0 && s.heard["died"] == 0,
           "triggercondition: lowercase key fires condition 1 (sees player)");
    (void)s.sim.damage_npc(s.npc(1).id, 5.0f);
    (void)s.sim.damage_npc(s.npc(2).id, s.npc(2).max_health * 0.6f);
    (void)s.sim.damage_npc(s.npc(3).id, s.npc(3).max_health + 10.0f);
    s.listen();
    expect(s.heard["hurt"] == 1 && s.heard["half"] == 1 && s.heard["died"] == 1,
           "triggercondition: lowercase keys fire conditions 2, 3 and 4");

    // End-to-end through the real BSP30 entity parser (mixed-case in lump -> lowercased in ent.kv)
    Chamber c({entity("monster_zombie", {{"origin", "0 -420 0"}, {"TriggerTarget", "door_open"}, {"TriggerCondition", "4"}}),
               entity("func_door", {{"targetname", "door_open"}, {"model", "*2"}, {"origin", "0 -720 0"}, {"angle", "-1"}, {"wait", "-1"}, {"speed", "400"}})});
    c.run(5);
    const f32 closed_z = c.sim().collect_solid_boxes().at(0).mins_goldsrc.z;
    (void)c.sim().damage_npc(c.sim().npcs().at(0).id, 500.0f);
    c.run(40);
    expect(c.sim().collect_solid_boxes().at(0).mins_goldsrc.z > closed_z + 10.0f,
           "triggercondition: TriggerTarget/TriggerCondition survive real BSP30 parsing");
}

} // namespace

void run_campaign_boss_tests() {
    test_tentacle_hears();
    test_tentacle_defeat();
    test_tentacle_second_hazard();
    test_tentacle_shows_itself();
    test_tentacle_switched_on();
    test_throwing_is_silent();
    test_tentacle_walls();
    test_gonarch();
    test_gonarch_fights();
    test_gonarch_waits_at_the_seam();
    test_gonarch_runs_and_roars();
    test_gonarch_falls_with_the_clip();
    test_nihilanth();
    test_nihilanth_ends_the_game();
    test_trigger_conditions_from_bsp();
}
