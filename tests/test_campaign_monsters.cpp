// How NPCs see, wait and fight, and the monsters that do not walk: tripmine, barnacle, leech and alien controller.

#include "campaign_sim.hpp"

using namespace gsr;
using namespace campaign;

namespace {

using world::NpcState;

constexpr Vec3 kNear{0.0f, 0.0f, 36.0f}; // The player, 40 units away from `monster`

formats::BspEntityData monster(const std::string& classname, Keys keys = {}) {
    keys.emplace("origin", "0 40 0");
    return entity(classname, std::move(keys));
}

void test_prisoner() {
    Sim s({monster("monster_scientist", {{"spawnflags", "16"}, {"origin", "300 0 0"}}), monster("monster_zombie", {{"origin", "300 40 0"}})});
    s.run(4.0f);
    expect(s.npc(0).health == s.npc(0).max_health, "npc: monsters leave a prisoner alone");
    (void)s.sim.damage_npc(s.npc(0).id, 10.0f);
    expect(s.npc(0).health == s.npc(0).max_health - 10.0f, "npc: the player can hurt a prisoner");
    expect(s.sim.raycast_npc_hitbox({200.0f, 0.0f, 40.0f}, {400.0f, 0.0f, 40.0f}).npc_id == s.npc(0).id, "npc: bullets hit a prisoner");

    Sim zombie({monster("monster_zombie", {{"spawnflags", "16"}}), monster("monster_barney", {{"origin", "100 40 0"}})});
    zombie.player = kNear;
    zombie.run(4.0f);
    expect(zombie.hits == 0 && zombie.npc(0).health == zombie.npc(0).max_health, "npc: a captive monster fights nobody, and nobody fights it");
}

void test_waiting() {
    Sim seen({monster("monster_zombie", {{"spawnflags", "1"}, {"angle", "270"}})});
    seen.player = kNear;
    seen.look = {0.0f, -1.0f, 0.0f};
    seen.run(3.0f);
    expect(seen.hits == 0, "npc: WAIT_TILL_SEEN holds a monster behind the player's back");
    seen.look = {0.0f, 1.0f, 0.0f};
    seen.run(0.3f);
    seen.look = {0.0f, -1.0f, 0.0f};
    seen.hits = 0;
    seen.run(3.0f);
    expect(seen.hits > 0, "npc: once the player has seen it, it fights for good");

    Sim provoked({monster("monster_zombie", {{"spawnflags", "64"}})});
    provoked.player = kNear;
    provoked.run(3.0f);
    expect(provoked.hits == 0, "npc: WAIT_UNTIL_PROVOKED holds a monster");
    provoked.reload();
    provoked.run(1.0f);
    expect(provoked.hits == 0, "npc: also after loading a saved game");
    (void)provoked.sim.damage_npc(provoked.npc().id, 1.0f);
    provoked.reload();
    provoked.run(3.0f);
    expect(provoked.hits > 0, "npc: pain provokes it");

    Sim script({monster("monster_zombie", {{"spawnflags", "128"}, {"targetname", "z"}, {"angle", "270"}}),
                entity("scripted_sequence", {{"targetname", "go"}, {"m_iszEntity", "z"}, {"origin", "0 40 0"}})});
    script.player = kNear;
    script.run(3.0f);
    expect(script.hits == 0, "npc: WAIT_FOR_SCRIPT holds a monster");
    script.fire("go");
    script.run(3.0f);
    expect(script.hits > 0, "npc: it fights after its script");
}

void test_turrets() {
    const auto hits_of = [](const std::string& flags) {
        Sim s({monster("monster_turret", {{"spawnflags", flags}})});
        s.player = kNear;
        s.run(3.0f);
        return s.hits;
    };
    expect(hits_of("32") > 0, "turret: AUTOACTIVATE fires at once");
    expect(hits_of("0") == 0 && hits_of("64") == 0 && hits_of("96") == 0, "turret: without it, or with STARTINACTIVE, a turret waits");

    Sim s({monster("monster_miniturret", {{"targetname", "t"}})});
    s.player = kNear;
    (void)s.sim.damage_npc(s.npc().id, 100.0f);
    expect(s.npc().alive && s.npc().health == 40.0f, "turret: its armor protects it while it is off");
    s.fire("t");
    s.run(2.0f);
    expect(s.hits > 0, "turret: the trigger switches it on");
    s.reload();
    s.hits = 0;
    s.run(2.0f);
    expect(s.hits > 0, "turret: a saved game keeps it on");
    s.fire("t");
    s.hits = 0;
    s.run(2.0f);
    expect(s.hits == 0, "turret: the next trigger switches it off");

    Sim sentry({monster("monster_sentry")});
    sentry.player = kNear;
    sentry.run(1.0f);
    expect(sentry.hits == 0, "turret: a sentry waits, too");
    (void)sentry.sim.damage_npc(sentry.npc().id, 1.0f);
    sentry.run(2.0f);
    expect(sentry.hits > 0, "turret: a sentry wakes up when it is hurt");
}

// t0a0d: a turret sleeps in the ceiling above a guard, who aimed at it with an empty hand.
void test_guard_and_sleeping_turret() {
    Sim s({monster("monster_barney", {{"origin", "0 0 0"}}), monster("monster_miniturret", {{"origin", "300 0 0"}, {"targetname", "t"}, {"spawnflags", "96"}})});
    s.run(2.0f);
    expect(s.npc(0).state == NpcState::Idle && s.npc(0).body == 0, "npc: a guard leaves a turret alone that is switched off");
    s.fire("t");
    s.run(1.0f);
    expect(s.npc(0).state == NpcState::Attack && s.npc(0).body == 1, "npc: he draws his pistol when it wakes up");
    s.fire("t");
    s.run(1.0f);
    expect(s.npc(0).state == NpcState::Idle && s.npc(0).body == 1, "npc: he stops when it sleeps again, but he stays ready");
    s.run(3.0f);
    expect(s.npc(0).body == 0, "npc: and then he puts the pistol away");
}

void test_dead_player() {
    Sim s({monster("monster_zombie")});
    s.player = kNear;
    s.sim.set_player_health(0.0f);
    s.run(3.0f);
    expect(s.hits == 0 && s.npc().state == NpcState::Idle, "npc: monsters leave a dead player alone");
}

void test_friends() {
    Sim fight({monster("monster_barney", {{"origin", "0 0 0"}}), monster("monster_zombie", {{"origin", "400 0 0"}})});
    fight.run(2.0f);
    expect(fight.npc(1).health < fight.npc(1).max_health, "npc: Barney shoots at a monster");
    expect(fight.npc(1).origin_goldsrc.x < 380.0f, "npc: the monster goes for Barney");
    fight.run(10.0f);
    expect(!fight.npc(1).alive && fight.npc(0).alive && fight.npc(0).state == NpcState::Idle, "npc: Barney wins and calms down");

    Sim s({monster("monster_scientist")});
    s.player = kNear;
    s.sim.set_player_health(40.0f);
    s.run(2.0f);
    expect(s.healed == 0, "npc: a scientist who does not follow the player does not help");
    s.sim.step(s.player, physics::BspCollisionWorld::goldsrc_to_yup({0.0f, 0.0f, 64.0f}), physics::BspCollisionWorld::goldsrc_to_yup(s.look), true, kDt);
    s.listen();
    expect(s.npc().following, "npc: the scientist follows");
    s.run(1.0f);
    expect(s.healed == 25, "npc: a scientist heals a badly hurt player");
    s.end_animation(s.npc());
    s.run(20.0f);
    expect(s.healed == 25 && s.npc().following, "npc: but only once a minute");
    s.reload();
    s.sim.set_player_health(40.0f);
    s.run(20.0f);
    expect(s.healed == 25, "npc: a saved game does not refill the syringe");
    s.sim.set_player_health(51.0f);
    s.run(30.0f);
    expect(s.healed == 25, "npc: a scratch is no reason");
    s.sim.set_player_health(50.0f);
    s.run(1.0f);
    expect(s.healed == 50, "npc: after a minute he helps again");
}

// A door of the test chamber, 128 wide and 112 high, stands between the player and a soldier.
void test_line_of_sight() {
    Chamber c({monster("monster_human_grunt", {{"origin", "0 -450 0"}, {"angle", "90"}}),
               entity("func_door", {{"targetname", "d"}, {"model", "*2"}, {"origin", "0 -720 0"}, {"angle", "-1"}, {"wait", "-1"}, {"speed", "400"}})});
    c.run(200);
    const auto& grunt = c.sim().npcs().at(0);
    expect(c.engine.player_health() == 100 && std::abs(grunt.origin_goldsrc.y + 450.0f) < 1.0f, "npc: a soldier does not see through a wall");
    c.sim().fire_target("d");
    c.run(200);
    expect(c.engine.player_health() < 100 || c.engine.player_armor() < 25, "npc: he shoots when the wall is gone");
}

formats::BspEntityData tripmine(Keys keys = {}) {
    keys.emplace("origin", "0 0 40");
    return entity("monster_tripmine", std::move(keys));
}

void test_tripmine() {
    Sim s({tripmine()});
    s.player = {200.0f, 0.0f, 36.0f};
    s.run(2.0f);
    expect(s.explosions == 0, "tripmine: the laser needs time to start");
    s.player = {200.0f, 100.0f, 36.0f};
    s.run(5.0f);
    expect(s.explosions == 0 && s.npc().alive, "tripmine: it waits");
    s.reload();
    s.run(0.1f);
    s.player = {200.0f, 10.0f, 36.0f};
    s.run(0.1f);
    expect(s.explosions == 1 && !s.npc().alive && !s.npc().visible, "tripmine: it explodes when the player walks through the laser");
    s.run(1.0f);
    expect(s.explosions == 1, "tripmine: only once");

    Sim shot({tripmine()});
    const auto hit = shot.sim.raycast_npc_hitbox({-100.0f, 0.0f, 40.0f}, {100.0f, 0.0f, 40.0f});
    expect(hit.hit && hit.npc_id == shot.npc().id, "tripmine: bullets hit it");
    (void)shot.sim.damage_npc(shot.npc().id, 1.0f);
    shot.listen();
    expect(shot.explosions == 1, "tripmine: a shot sets it off");

    Sim walker({tripmine({{"angles", "0 90 0"}, {"spawnflags", "1"}}),
                entity("monster_scientist", {{"targetname", "sci"}, {"origin", "-100 100 0"}}),
                entity("scripted_sequence", {{"targetname", "go"}, {"m_iszEntity", "sci"}, {"m_fMoveTo", "1"}, {"origin", "100 100 0"}})});
    walker.run(1.5f);
    walker.fire("go");
    walker.run(0.5f);
    expect(walker.explosions == 0, "tripmine: the scientist is still on his side");
    walker.run(2.0f);
    expect(walker.explosions == 1, "tripmine: other NPCs set it off, too");

    // Real walls end the laser, and something that slides into it counts
    Chamber c({tripmine({{"origin", "-60 -480 40"}}),
               entity("func_door", {{"targetname", "d"}, {"model", "*7"}, {"origin", "-84 -806 160"}, {"angle", "-2"}, {"lip", "-120"}, {"wait", "-1"}, {"speed", "300"}})});
    c.run(400);
    expect(c.sim().npcs().at(0).alive && c.sim().npcs().at(0).active, "tripmine: it is quiet in a real room");
    c.sim().fire_target("d");
    c.run(100);
    expect(!c.sim().npcs().at(0).alive, "tripmine: a door that closes breaks the laser");
}

void test_barnacle() {
    const auto barnacle = entity("monster_barnacle", {{"origin", "0 -300 320"}}); // The ceiling, above the player
    Chamber c({barnacle});
    c.run(100);
    expect(!c.sim().player_is_held() && c.player().z < 40.0f, "barnacle: its tongue comes down slowly");
    c.run(200);
    expect(c.sim().player_is_held(), "barnacle: the tongue catches the player");
    c.run(100);
    const f32 lifted = c.player().z;
    expect(lifted > 100.0f && !c.engine.is_player_dead(), "barnacle: it pulls the player up");
    (void)c.sim().damage_npc(c.sim().npcs().at(0).id, 1000.0f);
    c.run(150);
    expect(!c.sim().player_is_held() && c.player().z < 40.0f && !c.engine.is_player_dead(), "barnacle: its death frees the player");

    Chamber eaten({barnacle});
    eaten.run(700);
    expect(eaten.engine.is_player_dead(), "barnacle: the bite kills");
    expect(!eaten.sim().player_is_held(), "barnacle: it lets go of a dead player");

    Sim s({entity("monster_barnacle", {{"origin", "0 0 200"}}), monster("monster_scientist", {{"origin", "6 0 0"}}),
           monster("monster_scientist", {{"origin", "60 0 0"}})});
    s.run(4.0f);
    expect(s.npc(1).origin_goldsrc.z > 40.0f && s.npc(2).origin_goldsrc.z == 0.0f, "barnacle: it also takes NPCs, but only below it");
    s.reload();
    s.run(4.0f);
    expect(s.npc(1).alive && s.npc(1).origin_goldsrc.z > 80.0f, "barnacle: a saved game keeps its prey");
    s.run(10.0f);
    expect(!s.npc(1).alive, "barnacle: it kills its prey after a while");
}

void test_leech() {
    const auto in_pool = [](Vec3 player, const std::string& leech = "0 0 60") {
        auto s = std::make_unique<Sim>(std::initializer_list<formats::BspEntityData>{
            entity("monster_leech", {{"origin", leech}}), entity("func_water", {{"model", "*1"}, {"skin", "-3"}})});
        s->mesh.submodels[0].mins_goldsrc = {-400.0f, -400.0f, 0.0f};
        s->mesh.submodels[0].maxs_goldsrc = {400.0f, 400.0f, 100.0f};
        s->sim.load_from_world(s->mesh);
        s->player = player;
        return s;
    };
    const auto swim = in_pool({200.0f, 0.0f, 60.0f});
    swim->run(6.0f);
    expect(swim->hits > 1 && swim->damage == 2.0f * static_cast<f32>(swim->hits), "leech: it swims to the player and bites");
    const auto surface = in_pool({200.0f, 0.0f, 99.5f}, "-200 0 90");
    f32 highest = 0.0f;
    for (int i = 0; i < 60; ++i) {
        surface->run(0.1f);
        highest = std::max(highest, surface->npc().origin_goldsrc.z + surface->npc().height);
    }
    expect(highest > 70.0f && highest <= 100.0f, "leech: it never comes out of the water");
    const auto dry = in_pool({200.0f, 0.0f, 150.0f});
    dry->run(6.0f);
    expect(dry->hits == 0, "leech: it does not bite a player on land");
    expect(math::length(math::sub(dry->npc().origin_goldsrc, {0.0f, 0.0f, 60.0f})) > 1.0f, "leech: it keeps moving");
    (void)dry->sim.damage_npc(dry->npc().id, 5.0f);
    expect(!dry->npc().alive, "leech: it dies quickly");
}

void test_controller() {
    Sim s({entity("monster_alien_controller", {{"origin", "600 0 0"}})});
    s.player = kNear;
    s.run(6.0f);
    const Vec3 at = s.npc().origin_goldsrc;
    const f32 dist = std::hypot(at.x, at.y);
    expect(at.z > 60.0f && dist > 150.0f && dist < 500.0f, "controller: it flies above the player and keeps its distance");
    expect(s.hits > 3, "controller: its energy balls hit");
    Sim gone({entity("monster_alien_controller", {{"origin", "600 0 0"}})});
    gone.player = kNear;
    for (int i = 0; i < 400 && gone.npc().state != NpcState::Attack; ++i) gone.run(kDt);
    gone.hits = 0;
    gone.player = {0.0f, 400.0f, 36.0f}; // A ball needs time to arrive
    gone.run(0.3f);
    expect(gone.hits == 0, "controller: the player can dodge");

    Chamber c({entity("monster_alien_controller", {{"origin", "300 -300 100"}})});
    c.run(500);
    const Vec3 real = c.sim().npcs().at(0).origin_goldsrc;
    expect(std::abs(real.x) < 500.0f && std::abs(real.y) < 500.0f && real.z > 0.0f && real.z < 270.0f, "controller: it stays inside a real room");
    expect(c.engine.player_health() < 100 || c.engine.player_armor() < 25, "controller: it hurts the player there");
}

// A captive monster may be hurt, but it stays where it is.
void test_hurt_prisoner_stays() {
    Sim s({monster("monster_zombie", {{"spawnflags", "16"}})});
    s.player = {0.0f, 300.0f, 36.0f};
    s.run(0.5f);
    (void)s.sim.damage_npc(s.npc().id, 5.0f);
    s.run(2.0f);
    expect(s.npc().origin_goldsrc.y == 40.0f && s.npc().state == NpcState::Idle, "npc: a hurt prisoner does not come after the player");
}

// The way to a player at the surface goes up a little, and the water ends there.
void test_leech_at_the_surface() {
    Sim s({entity("monster_leech", {{"origin", "-200 0 90"}}), entity("func_water", {{"model", "*1"}, {"skin", "-3"}})});
    s.mesh.submodels[0].mins_goldsrc = {-400.0f, -400.0f, 0.0f};
    s.mesh.submodels[0].maxs_goldsrc = {400.0f, 400.0f, 100.0f};
    s.sim.load_from_world(s.mesh);
    s.player = {200.0f, 0.0f, 99.5f};
    f32 highest = 0.0f;
    for (int i = 0; i < 60; ++i) {
        s.run(0.1f);
        highest = std::max(highest, s.npc().origin_goldsrc.z + s.npc().height);
    }
    expect(s.hits > 0 && highest <= 100.0f, "leech: it reaches a player who swims at the surface, and stays in the water");
}

// Energy balls belong to the moment, not to the saved game.
void test_loading_clears_shots() {
    const auto controller = entity("monster_alien_controller", {{"origin", "600 0 0"}});
    Sim calm({controller});
    (void)calm.sim.damage_npc(calm.npc().id, 1000.0f);
    std::string saved;
    calm.sim.serialize_state(saved);

    Sim s({controller});
    s.player = kNear;
    for (int i = 0; i < 400 && s.npc().state != NpcState::Attack; ++i) s.run(kDt);
    expect(s.npc().state == NpcState::Attack && s.hits == 0, "controller: a ball is on its way");
    s.sim.deserialize_state(saved);
    s.run(3.0f);
    expect(!s.npc().alive && s.hits == 0, "controller: loading a saved game takes the balls out of the air");
}

void test_controller_follows_its_victim() {
    Sim s({entity("monster_alien_controller", {{"origin", "300 0 60"}}), entity("monster_barney", {{"origin", "0 0 0"}})});
    int followed = 0;
    f32 astray = 0.0f;
    for (int i = 0; i < 400; ++i) { // The player stands far away along +Y
        s.sim.step(s.player, physics::BspCollisionWorld::goldsrc_to_yup({s.player.x, s.player.y, 64.0f}), {0.0f, 0.0f, -1.0f}, false, kDt);
        const f32 y = s.npc(0).origin_goldsrc.y;
        for (const auto& fx : s.sim.take_fx_events()) {
            if (fx.kind != world::WorldFxKind::Beam || fx.color_g != 220) continue; // The slow ball that follows
            ++followed;
            const Vec3 at = physics::BspCollisionWorld::yup_to_goldsrc(fx.end_position_yup);
            if (at.x > 60.0f) astray = std::max(astray, at.y - std::max(y, 0.0f));
        }
    }
    expect(followed > 0 && astray < 60.0f, "controller: a ball for Barney does not turn to the player");
}

void test_flyers_and_monsterclip() {
    for (const bool clip : {false, true}) {
        Sim s({entity("monster_alien_controller", {{"origin", "300 0 60"}, {"spawnflags", clip ? "4" : "0"}}), entity("func_monsterclip", {{"model", "*1"}})});
        s.mesh.submodels[0].mins_goldsrc = {-8.0f, -2000.0f, -500.0f};
        s.mesh.submodels[0].maxs_goldsrc = {8.0f, 2000.0f, 1000.0f};
        s.sim.load_from_world(s.mesh);
        s.player = {-600.0f, 0.0f, 36.0f};
        f32 nearest = 1000.0f;
        for (int i = 0; i < 60; ++i) {
            s.run(0.1f);
            nearest = std::min(nearest, s.npc().origin_goldsrc.x);
        }
        expect((nearest > 0.0f) == clip, "controller: func_monsterclip stops it when it has the flag");
    }
}

void test_vortigaunt() {
    Sim s({monster("monster_vortigaunt")});
    s.player = kNear;
    s.run(2.0f);
    expect(s.npc().model_path == "models/islave.mdl" && s.hits > 0, "npc: monster_vortigaunt is an alien slave");
}

} // namespace

void run_campaign_monster_tests() {
    test_prisoner();
    test_waiting();
    test_turrets();
    test_guard_and_sleeping_turret();
    test_dead_player();
    test_friends();
    test_line_of_sight();
    test_tripmine();
    test_barnacle();
    test_leech();
    test_controller();
    test_hurt_prisoner_stays();
    test_leech_at_the_surface();
    test_loading_clears_shots();
    test_controller_follows_its_victim();
    test_flyers_and_monsterclip();
    test_vortigaunt();
}
