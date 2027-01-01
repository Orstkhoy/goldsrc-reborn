// Ways around corners along info_node, and doors that characters open.

#include "campaign_sim.hpp"

using namespace gsr;
using namespace campaign;

namespace {

using formats::BspEntityData;

// The crate *6 of the test chamber as a wall: x from -24 to 24, y from -374 to -326, 48 high
const BspEntityData kWall = entity("func_wall", {{"model", "*6"}, {"origin", "128 -214 0"}});

BspEntityData node(const std::string& at) { return entity("info_node", {{"origin", at}}); }

// The longest step of the first NPC in one tick: a jump to the end of its way is one, too
f32 walk(Chamber& c, int frames) {
    f32 longest = 0.0f;
    for (int i = 0; i < frames; ++i) {
        const Vec3 before = c.sim().npcs().at(0).origin_goldsrc;
        c.run(1);
        const Vec3 d = math::sub(c.sim().npcs().at(0).origin_goldsrc, before);
        longest = std::max(longest, std::sqrt(d.x * d.x + d.y * d.y));
    }
    return longest;
}

void test_monster_gets_around_a_wall() {
    const auto zombie = entity("monster_zombie", {{"origin", "0 -440 0"}, {"angle", "90"}});
    Chamber alone({zombie, kWall}, "0 -240 36");
    alone.sim().set_nav_graph(nullptr);
    alone.run(700);
    expect(alone.sim().npcs().at(0).origin_goldsrc.y < -380.0f && alone.engine.player_health() == 100, "paths: without nodes, a zombie stops at the wall");

    Chamber bots({zombie, kWall}, "0 -240 36");
    expect(walk(bots, 700) < 5.0f && bots.engine.player_health() < 100, "paths: but it knows the ways of the bots, and walks around the wall");

    Chamber c({zombie, kWall, node("90 -440 30"), node("90 -250 30"), node("400 -440 30")}, "0 -240 36");
    expect(walk(c, 700) < 5.0f, "paths: it walks all the way");
    expect(c.engine.player_health() < 100, "paths: with nodes, it walks around the wall and attacks");
}

BspEntityData to_mark(const std::string& actor) {
    return entity("scripted_sequence", {{"targetname", "go"}, {"m_iszEntity", actor}, {"m_fMoveTo", "1"}, {"m_iszPlay", "wave"}, {"origin", "0 -240 0"}});
}

void test_actor_gets_around_a_wall() {
    Chamber c({entity("monster_scientist", {{"targetname", "sci"}, {"origin", "0 -440 0"}}), kWall, to_mark("sci"), node("-90 -440 30"), node("-90 -250 30")},
              "300 -300 36");
    c.sim().fire_target("go");
    const f32 longest = walk(c, 600);
    const Vec3 at = c.sim().npcs().at(0).origin_goldsrc;
    expect(std::abs(at.x) < 3.0f && std::abs(at.y + 240.0f) < 3.0f, "paths: an actor gets to his mark behind the wall");
    expect(longest < 5.0f, "paths: he walks there and does not jump");
}

// The Gonarch is large, and monster clips fence it in.
void test_monster_clip_on_the_way() {
    const auto largest_detour = [](const char* flags) {
        Chamber c({entity("monster_bigmomma", {{"origin", "-200 -400 0"}, {"target", "n"}, {"spawnflags", flags}}),
                   entity("info_bigmomma", {{"targetname", "n"}, {"origin", "200 -400 0"}, {"health", "50"}}),
                   entity("func_monsterclip", {{"model", "*6"}, {"origin", "128 -264 0"}}), node("-150 -300 30"), node("150 -300 30")}, "0 -100 36");
        f32 detour = 0.0f;
        f32 longest = 0.0f;
        for (int i = 0; i < 900; ++i) {
            longest = std::max(longest, walk(c, 1));
            detour = std::max(detour, c.sim().npcs().at(0).origin_goldsrc.y + 400.0f);
        }
        expect(longest < 5.0f && std::abs(c.sim().npcs().at(0).origin_goldsrc.x - 200.0f) < 20.0f, "paths: the Gonarch walks to its node");
        return detour;
    };
    expect(largest_detour("4") > 60.0f, "paths: around a monster clip that stops it");
    expect(largest_detour("0") < 5.0f, "paths: and through one that does not");
}

// The blast door *2 between an actor and his mark: x from -64 to 64, y from -420 to -404
bool opens(const std::string& classname, Keys door) {
    door["model"] = "*2";
    door["origin"] = "0 -760 0";
    door["targetname"] = "d";
    Chamber c({entity(classname, {{"targetname", "who"}, {"origin", "0 -450 0"}}), entity("func_door", door), to_mark("who")}, "300 -300 36");
    c.sim().fire_target("go");
    bool opened = false;
    for (int i = 0; i < 100; ++i) {
        c.run(1);
        opened = opened || c.sim().entity_state_by_targetname("d") != world::MoverState::Closed;
    }
    return opened;
}

void test_doors() {
    // With a name, only a door that has to be used may be opened by hand
    expect(opens("monster_scientist", {{"spawnflags", "256"}}), "paths: a scientist opens a door in his way");
    expect(opens("monster_human_grunt", {{"spawnflags", "256"}}), "paths: a soldier, too");
    expect(!opens("monster_headcrab", {{"spawnflags", "256"}}), "paths: a headcrab has no hands");
    expect(!opens("monster_scientist", {}), "paths: a door with a name waits for its trigger");
    expect(!opens("monster_scientist", {{"spawnflags", "768"}}), "paths: a door that keeps monsters out stays closed");

    // One without a name, like most of them
    Chamber c({entity("monster_scientist", {{"targetname", "who"}, {"origin", "0 -450 0"}}), entity("func_door", {{"model", "*2"}, {"origin", "0 -760 0"}}), to_mark("who")},
              "300 -300 36");
    c.sim().fire_target("go");
    expect(walk(c, 500) < 5.0f && c.sim().npcs().at(0).origin_goldsrc.y > -250.0f, "paths: he walks through a door without a name");
}

} // namespace

void run_campaign_path_tests() {
    test_monster_gets_around_a_wall();
    test_actor_gets_around_a_wall();
    test_monster_clip_on_the_way();
    test_doors();
}
