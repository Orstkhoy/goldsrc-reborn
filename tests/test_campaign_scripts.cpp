// scripted_sequence, aiscripted_sequence and monstermaker: first alone, then with real collision in the test chamber.

#include "campaign_sim.hpp"

using namespace gsr;
using namespace campaign;

namespace {

const formats::BspEntityData kActor = entity("monster_scientist", {{"targetname", "sci"}, {"origin", "0 0 0"}});

formats::BspEntityData sequence(Keys keys, const std::string& classname = "scripted_sequence") {
    keys.emplace("m_iszEntity", "sci");
    keys.emplace("origin", "200 0 0");
    keys.emplace("angles", "0 90 0");
    return entity(classname, std::move(keys));
}

bool at_mark(const world::NpcEntity& npc) {
    return std::abs(npc.origin_goldsrc.x - 200.0f) < 0.01f && std::abs(npc.origin_goldsrc.y) < 0.01f;
}

void test_unnamed_sequence_starts_by_itself() {
    Sim s({kActor, sequence({{"target", "done"}}), bell("done")});
    s.run(0.1f);
    expect(s.heard["done"] == 1, "scripts: a sequence without name, radius and animation completes at once and fires its target");
    s.run(3.0f);
    expect(s.heard["done"] == 1, "scripts: it completes only once");

    Sim near({kActor, sequence({{"target", "done"}, {"m_flRadius", "100"}}), bell("done")});
    near.run(1.0f);
    expect(near.heard["done"] == 0, "scripts: a sequence with a radius waits for the player");
    near.player = {240.0f, 0.0f, 36.0f};
    near.run(0.1f);
    expect(near.heard["done"] == 1, "scripts: a sequence with a radius starts when the player comes near");
}

// The guard at the desk of c1a0: no name, no animation to play, only a pose.
void test_pose_stays() {
    Sim s({kActor, sequence({{"m_iszIdle", "sit1"}, {"m_fMoveTo", "4"}, {"target", "done"}}), bell("done")});
    s.run(2.0f);
    expect(s.npc().active_sequence_name == "sit1" && at_mark(s.npc()), "scripts: a sequence that is only a pose keeps the pose");
    expect(s.heard["done"] == 1, "scripts: it still fires its target once");
    s.reload();
    s.run(1.0f);
    expect(s.npc().active_sequence_name == "sit1", "scripts: also in a saved game");

    Sim next({kActor, sequence({{"m_iszIdle", "sit1"}, {"m_fMoveTo", "4"}}), sequence({{"targetname", "up"}, {"m_iszPlay", "stand"}})});
    next.run(1.0f);
    next.fire("up");
    expect(next.npc().active_sequence_name == "stand", "scripts: the next sequence ends the pose");
    next.end_animation(next.npc());
    expect(next.npc().active_sequence_name.empty(), "scripts: and it does not come back");
}

void test_walk_play_finish() {
    Sim s({kActor, bell("done"), bell("victim"),
           sequence({{"targetname", "go"}, {"m_fMoveTo", "1"}, {"m_iszPlay", "wave"}, {"target", "done"}, {"killtarget", "victim"}})});
    s.run(1.0f);
    expect(s.npc().origin_goldsrc.x == 0.0f, "scripts: a sequence with a name waits for its trigger");
    s.fire("go");
    s.fire("victim");
    expect(s.heard["victim"] == 1, "scripts: the killtarget still exists while the sequence runs");
    s.run(1.0f);
    expect(s.npc().origin_goldsrc.x > 40.0f && !s.npc().playing_script, "scripts: the actor walks to its mark");
    s.run(2.0f);
    expect(at_mark(s.npc()) && s.npc().playing_script && s.npc().active_sequence_name == "wave" &&
           std::abs(s.npc().yaw_radians - math::kPi * 0.5f) < 0.01f, "scripts: the actor plays its animation on the mark and faces the right way");
    expect(s.heard["done"] == 0, "scripts: the target does not fire before the end of the animation");
    s.end_animation(s.npc());
    s.fire("victim");
    expect(s.heard["done"] == 1 && s.heard["victim"] == 1, "scripts: the end fires the target and kills the killtarget");
    expect(!s.npc().playing_script && s.npc().active_sequence_name.empty(), "scripts: the actor is free after the end");
}

void test_move_types() {
    Sim jump({kActor, sequence({{"targetname", "go"}, {"m_fMoveTo", "4"}, {"m_iszPlay", "wave"}})});
    jump.fire("go");
    expect(at_mark(jump.npc()) && jump.npc().playing_script, "scripts: move type 4 puts the actor on the mark");
    Sim turn({kActor, sequence({{"targetname", "go"}, {"m_fMoveTo", "5"}, {"m_iszPlay", "wave"}})});
    turn.fire("go");
    expect(turn.npc().origin_goldsrc.x == 0.0f && std::abs(turn.npc().yaw_radians - math::kPi * 0.5f) < 0.01f,
           "scripts: move type 5 only turns the actor");
}

void test_chains() {
    Sim chain({kActor, bell("done"),
               sequence({{"targetname", "one"}, {"m_iszPlay", "wave"}, {"target", "two"}}),
               sequence({{"targetname", "two"}, {"m_fMoveTo", "1"}, {"target", "three"}}),
               sequence({{"targetname", "three"}, {"target", "done"}, {"delay", "0.5"}})});
    chain.fire("one");
    chain.end_animation(chain.npc());
    chain.run(2.6f);
    expect(at_mark(chain.npc()), "scripts: the next sequence of a chain gets the same actor");
    expect(chain.heard["done"] == 0, "scripts: `delay` holds the target back");
    chain.run(0.6f);
    expect(chain.heard["done"] == 1, "scripts: the last target of a chain fires");

    Sim busy({kActor, bell("first"), bell("second"),
              sequence({{"targetname", "go"}, {"m_iszPlay", "wave"}, {"target", "first"}}),
              sequence({{"targetname", "go"}, {"m_iszPlay", "nod"}, {"target", "second"}})});
    busy.fire("go");
    busy.run(1.2f);
    expect(busy.npc().active_sequence_name == "wave", "scripts: a second sequence does not interrupt the first");
    busy.end_animation(busy.npc());
    busy.run(1.2f);
    expect(busy.heard["first"] == 1 && busy.npc().active_sequence_name == "nod", "scripts: the second sequence waits for the actor");
    busy.end_animation(busy.npc());
    expect(busy.heard["second"] == 1, "scripts: both sequences fire their targets");
}

void test_playing_again() {
    Sim repeat({kActor, bell("done"), sequence({{"target", "done"}, {"m_flRepeat", "500"}})});
    repeat.run(2.2f);
    expect(repeat.heard["done"] == 5, "scripts: m_flRepeat plays the sequence again and again");

    Sim once({kActor, bell("done"), sequence({{"targetname", "go"}, {"target", "done"}})});
    once.fire("go");
    once.fire("go");
    expect(once.heard["done"] == 1, "scripts: a sequence plays once");
    Sim often({kActor, bell("done"), sequence({{"targetname", "go"}, {"target", "done"}, {"spawnflags", "4"}})});
    often.fire("go");
    often.fire("go");
    expect(often.heard["done"] == 2, "scripts: a repeatable sequence plays each time it is triggered");
}

void test_ai_sequence_interrupts_a_fight() {
    Sim s({entity("monster_zombie", {{"targetname", "sci"}, {"origin", "0 0 0"}, {"angle", "90"}}), bell("done"),
           sequence({{"targetname", "go"}, {"m_fMoveTo", "2"}, {"m_iszPlay", "roar"}, {"target", "done"}}, "aiscripted_sequence")});
    s.player = {0.0f, 40.0f, 36.0f};
    s.run(3.0f);
    expect(s.hits > 0, "scripts: the zombie attacks a near player");
    s.fire("go");
    s.hits = 0;
    s.run(3.0f);
    expect(at_mark(s.npc()) && s.npc().playing_script && s.hits == 0, "scripts: an aiscripted_sequence takes the zombie out of its fight");
    s.end_animation(s.npc());
    s.run(5.0f);
    expect(s.heard["done"] == 1 && s.hits > 0, "scripts: the zombie fights again after the sequence");
}

void test_dead_actor_and_killed_sequence() {
    Sim dead({kActor, bell("done"), sequence({{"targetname", "go"}, {"m_iszPlay", "wave"}, {"target", "done"}})});
    dead.fire("go");
    (void)dead.sim.damage_npc(dead.npc().id, 1000.0f);
    dead.end_animation(dead.npc());
    dead.run(2.0f);
    expect(dead.heard["done"] == 0 && !dead.npc().playing_script, "scripts: a dead actor does not finish its sequence");

    Sim killed({kActor, bell("done"), sequence({{"targetname", "go"}, {"m_fMoveTo", "1"}, {"target", "done"}}),
                entity("trigger_relay", {{"targetname", "stop"}, {"killtarget", "go"}})});
    killed.fire("go");
    killed.run(0.5f);
    killed.fire("stop");
    const f32 x = killed.npc().origin_goldsrc.x;
    killed.run(3.0f);
    expect(killed.npc().origin_goldsrc.x == x && killed.heard["done"] == 0, "scripts: a killed sequence frees its actor");
}

void test_sequence_save() {
    Sim s({kActor, bell("done"), sequence({{"targetname", "go"}, {"m_fMoveTo", "1"}, {"m_iszPlay", "wave"}, {"target", "done"}})});
    s.fire("go");
    s.run(1.0f);
    s.reload();
    s.run(2.0f);
    expect(at_mark(s.npc()) && s.npc().playing_script, "scripts: an actor keeps walking after loading a saved game");
    s.reload();
    s.end_animation(s.npc());
    expect(s.heard["done"] == 1, "scripts: a sequence finishes after loading a saved game");
    s.reload();
    s.fire("go");
    s.end_animation(s.npc());
    expect(s.heard["done"] == 1, "scripts: a saved game remembers that a sequence is over");

    Sim old({kActor, bell("done"), sequence({{"targetname", "go"}, {"target", "done"}})});
    old.sim.deserialize_state("npc 0 1 0 40 5 0 0 0 0\nseq 0 1 1\nseq 99 1 1\nmaker 0 x\nnpcowner 0\n");
    old.fire("go");
    expect(old.npc().origin_goldsrc.x == 5.0f && old.heard["done"] == 0, "scripts: saved games from before still load");
}

formats::BspEntityData maker(Keys keys) {
    keys.emplace("monstertype", "monster_zombie");
    keys.emplace("origin", "0 0 0");
    keys.emplace("angles", "0 90 0");
    keys.emplace("netname", "child");
    keys.emplace("target", "made");
    return entity("monstermaker", std::move(keys));
}

void test_maker_limits() {
    Sim s({maker({{"targetname", "mk"}, {"spawnflags", "1"}, {"monstercount", "3"}, {"m_imaxlivechildren", "1"}, {"delay", "1"}}), bell("made")});
    expect(s.living().empty() && s.sim.collect_solid_boxes().empty(), "maker: nothing is there at the start");
    s.run(0.9f);
    expect(s.living().empty(), "maker: the first monster comes after `delay`");
    s.run(0.2f);
    const auto first = s.living();
    expect(first.size() == 1 && first[0].classname == "monster_zombie" && first[0].targetname == "child" && first[0].visible &&
           first[0].health == first[0].max_health && std::abs(first[0].yaw_radians - math::kPi * 0.5f) < 0.01f,
           "maker: the monster has its class, name, health and direction");
    expect(s.heard["made"] == 1, "maker: `target` fires when a monster appears");
    s.player = {0.0f, 400.0f, 36.0f}; // The zombie walks away from the place where the next one would appear
    s.run(3.0f);
    expect(s.living().size() == 1 && s.living()[0].origin_goldsrc.y > 100.0f, "maker: m_imaxlivechildren limits the living monsters");
    for (int i = 0; i < 5; ++i) {
        for (const auto& npc : s.living()) (void)s.sim.damage_npc(npc.id, 1000.0f);
        s.run(1.1f);
    }
    expect(s.living().empty() && s.heard["made"] == 3, "maker: monstercount limits all monsters");
}

void test_maker_never_stops() {
    Sim s({maker({{"monstercount", "-1"}, {"m_imaxlivechildren", "2"}, {"delay", "0.1"}, {"target", "made"}}), bell("made")});
    for (int i = 0; i < 300; ++i) { // They die where they appear
        for (const auto& npc : s.living()) (void)s.sim.damage_npc(npc.id, 1000.0f);
        s.run(0.1f);
    }
    expect(s.heard["made"] > 100, "maker: monstercount -1 has no end, and old bodies make place for new monsters");
    s.run(10.0f);
    int bodies = 0;
    for (const auto& npc : s.sim.npcs()) bodies += (!npc.alive && npc.visible) ? 1 : 0;
    expect(bodies == 0, "maker: bodies disappear after a while");
}

void test_maker_triggers() {
    Sim toggle({maker({{"targetname", "mk"}, {"monstercount", "-1"}, {"delay", "5"}}), bell("made")});
    toggle.run(6.0f);
    expect(toggle.living().empty(), "maker: a maker with a name waits for its trigger");
    toggle.fire("mk");
    toggle.run(0.1f);
    expect(toggle.living().size() == 1, "maker: the trigger switches it on, and the first monster comes at once");
    toggle.fire("mk");
    for (const auto& npc : toggle.living()) (void)toggle.sim.damage_npc(npc.id, 1000.0f);
    toggle.run(11.0f);
    expect(toggle.living().empty(), "maker: the next trigger switches it off");

    Sim cyclic({maker({{"targetname", "mk"}, {"monstercount", "2"}, {"spawnflags", "4"}}), bell("made")});
    for (int i = 0; i < 4; ++i) {
        cyclic.fire("mk");
        cyclic.run(1.0f);
        expect(cyclic.living().size() == (i < 2 ? 1u : 0u), "maker: a cyclic maker makes one monster for each trigger");
        for (const auto& npc : cyclic.living()) (void)cyclic.sim.damage_npc(npc.id, 1000.0f);
    }
}

void test_maker_waits_for_space() {
    Sim s({maker({{"monstercount", "5"}, {"delay", "0.5"}}), bell("made")});
    s.player = {20.0f, 0.0f, 36.0f};
    s.run(2.0f);
    expect(s.living().empty(), "maker: no monster appears inside the player");
    s.player.z = 76.0f; // In the air, 40 units above the maker
    s.run(1.0f);
    expect(s.living().empty(), "maker: no monster appears around the legs of a player who jumps");
    s.player = kFarAway;
    s.run(3.0f);
    expect(s.living().size() == 1, "maker: no monster appears inside another one");
}

void test_maker_kill_and_bad_class() {
    Sim s({maker({{"targetname", "mk"}, {"spawnflags", "1"}, {"monstercount", "9"}, {"delay", "0.5"}}), bell("made"),
           entity("trigger_relay", {{"targetname", "clean"}, {"killtarget", "child"}}),
           entity("trigger_relay", {{"targetname", "stop"}, {"killtarget", "mk"}})});
    s.run(0.6f);
    s.fire("clean");
    expect(s.living().empty(), "maker: killtarget finds the monsters by their name");
    s.run(0.6f);
    expect(s.living().size() == 1, "maker: the maker goes on");
    s.fire("stop");
    s.fire("clean");
    s.run(3.0f);
    expect(s.living().empty(), "maker: killtarget stops a maker");

    Sim bad({maker({{"monstertype", "monster_nobody_knows"}, {"monstercount", "3"}}), bell("made")});
    bad.run(1.0f);
    expect(bad.sim.npcs().empty() && bad.heard["made"] == 0, "maker: an unknown class makes nothing");
    Sim deathmatch({maker({{"monstercount", "3"}}), bell("made")}, true);
    deathmatch.run(1.0f);
    expect(deathmatch.sim.npcs().empty(), "maker: no monsters in deathmatch");
}

void test_monster_clip() {
    for (const bool clip : {false, true}) {
        Sim s({maker({{"monstercount", "1"}, {"spawnflags", clip ? "9" : "1"}, {"angles", "0 0 0"}}), bell("made"),
               entity("func_monsterclip", {{"model", "*1"}})});
        // The wall is around x = 0, and the monster starts on one side of the player's way
        s.mesh.submodels[0].base_origin_goldsrc = {100.0f, 0.0f, 0.0f};
        s.sim.load_from_world(s.mesh);
        s.player = {300.0f, 0.0f, 36.0f};
        s.run(4.0f);
        const auto made = s.living();
        expect(made.size() == 1 && (made[0].origin_goldsrc.x < 80.0f) == clip, "maker: func_monsterclip stops only monsters with that flag");
        expect(s.sim.collect_solid_boxes().size() == 1, "maker: func_monsterclip is not solid for anybody else");
    }
}

void test_maker_save() {
    Sim s({maker({{"targetname", "mk"}, {"monstercount", "3"}, {"m_imaxlivechildren", "1"}, {"delay", "1"}}), bell("made"),
           sequence({{"targetname", "go"}, {"m_iszEntity", "child"}, {"target", "done"}}), bell("done")});
    s.fire("mk");
    s.run(0.1f);
    (void)s.sim.damage_npc(s.living().at(0).id, 10.0f);
    s.reload();
    expect(s.living().size() == 1 && s.living()[0].health == s.living()[0].max_health - 10.0f, "maker: a saved game keeps the monsters");
    s.fire("go");
    expect(s.heard["done"] == 1, "maker: a sequence can use a monster from a saved game");
    for (int i = 0; i < 5; ++i) {
        for (const auto& npc : s.living()) (void)s.sim.damage_npc(npc.id, 1000.0f);
        s.reload();
        s.run(1.1f);
        s.reload();
    }
    expect(s.heard["made"] == 3 && s.living().empty(), "maker: a saved game keeps the switch and the count");
}

// The same with a real map, where every NPC is a solid box itself.
void test_real_map() {
    Chamber c({
        entity("monster_scientist", {{"targetname", "sci"}, {"origin", "-150 -300 0"}}),
        entity("scripted_sequence", {{"targetname", "go"}, {"m_iszEntity", "sci"}, {"m_fMoveTo", "1"}, {"origin", "-150 -200 0"}}),
        maker({{"targetname", "mk"}, {"monstercount", "1"}, {"origin", "200 -300 60"}, {"angles", "0 180 0"}}),
    });
    const auto& npcs = c.sim().npcs();
    expect(npcs.size() == 2, "scripts: the map has a scientist and a place for the zombie");
    if (npcs.size() != 2) return;

    c.run(10);
    c.sim().fire_target("go");
    c.run(60);
    const f32 halfway = npcs[0].origin_goldsrc.y;
    expect(halfway > -270.0f && halfway < -210.0f, "scripts: an actor walks through a real map step by step");
    c.run(100);
    expect(std::abs(npcs[0].origin_goldsrc.y + 200.0f) < 1.0f && std::abs(npcs[0].origin_goldsrc.z) < 1.0f, "scripts: it reaches its mark on the floor");

    c.sim().fire_target("mk");
    c.run(250);
    expect(npcs[1].alive && std::abs(npcs[1].origin_goldsrc.z) < 1.0f, "maker: a monster falls to the floor");
    expect(npcs[1].origin_goldsrc.x < 150.0f, "maker: a monster hunts the player through a real map");
}

} // namespace

void run_campaign_script_tests() {
    test_unnamed_sequence_starts_by_itself();
    test_pose_stays();
    test_walk_play_finish();
    test_move_types();
    test_chains();
    test_playing_again();
    test_ai_sequence_interrupts_a_fight();
    test_dead_actor_and_killed_sequence();
    test_sequence_save();
    test_maker_limits();
    test_maker_never_stops();
    test_maker_triggers();
    test_maker_waits_for_space();
    test_maker_kill_and_bad_class();
    test_monster_clip();
    test_maker_save();
    test_real_map();
}
