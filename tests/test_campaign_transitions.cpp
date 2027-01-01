// Level changes with companions and crates, trigger_camera and player_loadsaved.

#include "campaign_sim.hpp"

#include <filesystem>

using namespace gsr;
using namespace campaign;

namespace {

using formats::BspEntityData;

const BspEntityData kExit = entity("trigger_changelevel", {{"targetname", "go"}, {"model", "*1"}, {"map", "next"}, {"landmark", "lm"}});
const BspEntityData kLandmark = entity("info_landmark", {{"targetname", "lm"}, {"origin", "100 0 0"}});
const BspEntityData kVolume = entity("trigger_transition", {{"targetname", "LM"}, {"model", "*2"}});

// Brush models: *1 the exit at the origin, *2 the volume (x and y from -200 to 200), *3 and *4 crates
void add_models(Sim& s) {
    const auto box = [&](Vec3 mins, Vec3 maxs) {
        formats::BspSubmodelSpan m{};
        m.model_index = static_cast<u32>(s.mesh.submodels.size()) + 1u;
        m.vertex_count = 3;
        m.mins_goldsrc = mins;
        m.maxs_goldsrc = maxs;
        s.mesh.submodels.push_back(m);
    };
    box({-200.0f, -200.0f, 0.0f}, {200.0f, 200.0f, 128.0f});
    box({150.0f, 100.0f, 0.0f}, {182.0f, 132.0f, 32.0f});
    box({150.0f, -500.0f, 0.0f}, {182.0f, -468.0f, 32.0f});
    s.sim.load_from_world(s.mesh);
}

void make_follow(Sim& s, Vec3 beside) {
    s.player = beside;
    s.sim.step(s.player, physics::BspCollisionWorld::goldsrc_to_yup({beside.x, beside.y, 64.0f}), physics::BspCollisionWorld::goldsrc_to_yup(s.look), true, kDt);
    s.run(kDt);
}

void test_volume_gates_the_exit() {
    Sim s({kExit, kLandmark, kVolume});
    add_models(s);
    s.player = {0.0f, 230.0f, 36.0f}; // In the exit, not in the volume
    s.run(0.2f);
    expect(s.sim.take_changelevel_request().map_name.empty(), "transition: the exit waits until the player is in the volume");
    s.player = {0.0f, 150.0f, 36.0f};
    s.run(0.2f);
    expect(s.sim.take_changelevel_request().map_name == "next", "transition: then it works");

    Sim other({kExit, kLandmark, entity("trigger_transition", {{"targetname", "elsewhere"}, {"model", "*2"}})});
    add_models(other);
    other.player = {0.0f, 230.0f, 36.0f};
    other.run(0.2f);
    expect(other.sim.take_changelevel_request().map_name == "next", "transition: the volume of another landmark does not matter");
}

world::ChangeLevelRequest leave_with_two(bool with_volume) {
    Sim s({kLandmark, kExit, with_volume ? kVolume : entity("info_null", {}),
           entity("monster_barney", {{"targetname", "bob"}, {"origin", "150 40 0"}, {"body", "1"}}),
           entity("monster_scientist", {{"targetname", "sci"}, {"origin", "150 -40 0"}}),
           entity("func_pushable", {{"model", "*3"}}), entity("func_pushable", {{"model", "*4"}})});
    add_models(s);
    make_follow(s, {150.0f, 0.0f, 36.0f}); // Looks at Barney
    expect(s.npc(0).following && !s.npc(1).following, "transition: Barney follows, the scientist does not");
    (void)s.sim.damage_npc(s.npc(0).id, 5.0f);
    s.fire("go");
    return s.sim.take_changelevel_request();
}

void test_travellers() {
    const auto req = leave_with_two(true);
    expect(req.companions.size() == 1 && req.crates.size() == 1, "transition: only followers and the crate in the volume go along");
    expect(leave_with_two(false).companions.size() == 1 && leave_with_two(false).crates.empty(), "transition: without a volume, a companion close by goes along");

    // The next map: its landmark is somewhere else, and so is its copy of the crate
    Sim next({entity("info_landmark", {{"targetname", "lm"}, {"origin", "1100 0 0"}}), entity("func_pushable", {{"model", "*3"}, {"origin", "1000 0 0"}}),
              entity("func_pushable", {{"model", "*4"}, {"origin", "1000 0 0"}})});
    add_models(next);
    for (auto& m : next.mesh.submodels) {
        if (m.model_index >= 3) m.base_origin_goldsrc = {1000.0f, 0.0f, 0.0f};
    }
    auto moved = req;
    if (!moved.crates.empty()) moved.crates[0].offset_goldsrc.x += 20.0f; // Pushed before the level change
    const auto companions = world::arriving_companions(moved, next.mesh);
    const auto home = next.mesh;
    world::add_companions(next.mesh, companions);
    next.sim.load_from_world(next.mesh);
    Vec3 player{};
    expect(next.sim.apply_landmark_transition(moved, player) && player.x == 1150.0f, "transition: the player arrives at the landmark");
    expect(next.sim.npcs().size() == 1, "transition: Barney arrives");
    const auto& bob = next.npc();
    expect(bob.classname == "monster_barney" && bob.targetname == "bob" && bob.body == 1, "transition: it is the same Barney");
    expect(math::length(math::sub(bob.origin_goldsrc, {1150.0f, 40.0f, 0.0f})) < 1.0f, "transition: at the same place beside the player");
    expect(bob.following && bob.health == bob.max_health - 5.0f, "transition: he still follows, and he is still hurt");
    const auto crate_x = [&](i32 nth) {
        for (const auto& box : next.sim.collect_solid_boxes()) {
            if (box.maxs_goldsrc.z - box.mins_goldsrc.z == 32.0f && nth-- == 0) return box.mins_goldsrc.x;
        }
        return 0.0f;
    };
    expect(crate_x(0) == 1170.0f && crate_x(1) == 1150.0f, "transition: the crate arrives where it was pushed to, the other one stays");

    std::ostringstream saved;
    world::write_companions(saved, companions);
    const auto loaded = world::read_companions("map x\n" + saved.str() + "npc 0\n");
    expect(loaded.size() == 1 && loaded[0].kv == companions[0].kv, "transition: a saved game knows the companions");

    // Back in the map he comes from, he must not stand there a second time
    Sim back({kLandmark, entity("monster_barney", {{"targetname", "bob"}, {"origin", "150 40 0"}, {"body", "1"}})});
    world::ChangeLevelRequest ret{};
    ret.has_landmark = true;
    ret.landmark_name = "lm";
    ret.companions.push_back({"monster_barney", bob.spawn_keys, {0.0f, 80.0f, 0.0f}, 0.0f, 20.0f});
    world::add_companions(back.mesh, world::arriving_companions(ret, back.mesh));
    back.sim.load_from_world(back.mesh);
    expect(back.sim.npcs().size() == 1 && back.npc().origin_goldsrc.y == 80.0f, "transition: who comes home does not meet himself");
}

// c0a0e: the guard who opens the tram stands in the map before, and nobody has asked him to come along.
void test_actor_for_a_scene() {
    const auto req = leave_with_two(true);
    expect(req.visitors.size() == 1 && req.visitors[0].spawn_keys.at("targetname") == "sci", "transition: who has a name and does not follow is remembered");
    const auto lm = entity("info_landmark", {{"targetname", "lm"}, {"origin", "1100 0 0"}});
    const auto scene = entity("scripted_sequence", {{"targetname", "scene"}, {"m_iszEntity", "sci"}, {"m_fMoveTo", "1"}, {"origin", "1250 -40 0"}});
    const auto own = entity("monster_scientist", {{"targetname", "sci"}, {"origin", "1300 0 0"}});
    Sim next({lm, scene});
    expect(world::arriving_companions(req, Sim({lm}).mesh).size() == 1, "transition: without a scene for him he stays at home");
    expect(world::arriving_companions(req, Sim({lm, scene, own}).mesh).size() == 1, "transition: or if the map has its own actor");
    world::add_companions(next.mesh, world::arriving_companions(req, next.mesh));
    next.sim.load_from_world(next.mesh);
    expect(next.sim.npcs().size() == 2, "transition: the actor for a scene arrives");
    const auto& sci = next.npc(1);
    expect(sci.targetname == "sci" && !sci.following && math::length(math::sub(sci.origin_goldsrc, {1150.0f, -40.0f, 0.0f})) < 1.0f,
           "transition: he stands where he stood, and does not follow the player");
    next.fire("scene");
    next.run(4.0f);
    expect(std::abs(next.npc(1).origin_goldsrc.x - 1250.0f) < 2.0f, "transition: and he plays the scene");
}

world::ChangeLevelRequest arrival() {
    world::ChangeLevelRequest req{};
    req.map_name = "next";
    req.has_landmark = true;
    req.landmark_name = "lm";
    return req;
}

// Whatever held a companion back at home is over once he follows the player.
void test_companion_wakes_up() {
    Sim s({entity("info_landmark", {{"targetname", "lm"}, {"origin", "0 0 0"}}), entity("monster_zombie", {{"origin", "300 0 0"}})});
    auto req = arrival();
    req.companions.push_back({"monster_barney", {{"classname", "monster_barney"}, {"origin", "9 9 9"}, {"spawnflags", "128"}}, {}, 0.0f, 35.0f});
    world::add_companions(s.mesh, world::arriving_companions(req, s.mesh));
    s.sim.load_from_world(s.mesh);
    expect(s.sim.npcs().size() == 2 && s.npc(1).following, "transition: Barney arrives with a flag from home");
    s.run(2.0f);
    expect(s.npc(0).health < s.npc(0).max_health, "transition: he fights for the player at once");
}

void test_crates_with_one_name() {
    const auto crate = [](const std::string& model) { return entity("func_pushable", {{"model", model}, {"targetname", "box"}}); };
    Sim s({kLandmark, crate("*3"), crate("*4")});
    add_models(s);
    auto req = arrival();
    const Vec3 size{32.0f, 32.0f, 32.0f};
    req.crates.push_back({"box", size, {50.0f, -500.0f, 0.0f}, {60.0f, -500.0f, 0.0f}, 30.0f}); // The second one first
    req.crates.push_back({"box", size, {50.0f, 100.0f, 0.0f}, {80.0f, 100.0f, 0.0f}, 30.0f});
    Vec3 player{};
    expect(s.sim.apply_landmark_transition(req, player), "transition: the player arrives");
    f32 first = 0.0f, second = 0.0f;
    for (const auto& box : s.sim.collect_solid_boxes()) (box.mins_goldsrc.y > 0.0f ? first : second) = box.mins_goldsrc.x;
    expect(first == 180.0f && second == 160.0f, "transition: two crates with one name do not become one");
}

std::vector<u8> chamber_map(std::initializer_list<BspEntityData> entities) {
    std::string ents = "{\n\"classname\" \"worldspawn\"\n}\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 -300 36\"\n\"angle\" \"90\"\n}\n";
    for (const auto& e : entities) {
        ents += "{\n";
        for (const auto& [key, value] : e.kv) ents += "\"" + key + "\" \"" + value + "\"\n";
        ents += "}\n";
    }
    ents.push_back('\0');
    auto bsp = formats::generate_testchamber_bsp30();
    write_le<i32>(bsp, 4u, static_cast<i32>(bsp.size()));
    write_le<i32>(bsp, 8u, static_cast<i32>(ents.size()));
    bsp.insert(bsp.end(), ents.begin(), ents.end());
    return bsp;
}

struct SaveFolder {
    std::filesystem::path path = std::filesystem::temp_directory_path() / "gsr_campaign_transition_saves";
    SaveFolder() { clear(); }
    ~SaveFolder() { clear(); }
    void clear() const {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void test_real_level_change() {
    const SaveFolder saves;
    const auto barney = entity("monster_barney", {{"targetname", "bob"}, {"origin", "0 -240 0"}});
    Chamber c({barney, entity("info_landmark", {{"targetname", "lm"}, {"origin", "0 -300 0"}}),
               entity("trigger_changelevel", {{"targetname", "go"}, {"model", "*5"}, {"map", "gsr_t_b"}, {"landmark", "lm"}})});
    c.engine.set_save_directory(saves.path);
    const auto second = chamber_map({entity("info_landmark", {{"targetname", "lm"}, {"origin", "100 -300 0"}}),
        entity("monster_scientist", {{"origin", "-100 -400 0"}}),
        entity("monstermaker", {{"targetname", "mk"}, {"monstertype", "monster_headcrab"}, {"origin", "-300 -400 0"}, {"monstercount", "1"}})});
    c.engine.register_external_asset("maps/gsr_t_b.bsp", second);
    c.engine.register_external_asset("maps/gsr_t_c.bsp", chamber_map({}));
    physics::MoveCommand use{};
    use.use = true;
    c.engine.step_player(use, 0.01f);
    expect(c.sim().npcs().at(0).following, "transition: Barney follows in a real map");
    (void)c.sim().damage_npc(c.sim().npcs().at(0).id, 7.0f);
    c.sim().fire_target("go");
    c.run(2);
    expect(c.engine.loaded_world_info().map_name == "gsr_t_b.bsp", "transition: the engine loads the next map");
    const auto find = [&]() -> const world::NpcEntity* {
        for (const auto& npc : c.sim().npcs()) {
            if (npc.targetname == "bob") return &npc;
        }
        return nullptr;
    };
    expect(find() != nullptr && find()->following && find()->health == find()->max_health - 7.0f, "transition: Barney is there, too");
    expect(find() != nullptr && std::abs(find()->origin_goldsrc.x - 100.0f) < 30.0f && std::abs(find()->origin_goldsrc.z) < 2.0f, "transition: he stands on the floor beside the player");
    expect(c.engine.save_game("t").ok(), "transition: the game is saved");
    expect(c.engine.load_bsp_memory(chamber_map({}), {}, "gsr_t_c.bsp").ok() && find() == nullptr, "transition: another map has no Barney");
    expect(c.engine.load_game("t").ok(), "transition: the saved game loads");
    expect(c.engine.loaded_world_info().map_name == "gsr_t_b.bsp" && find() != nullptr && find()->following && find()->health == find()->max_health - 7.0f,
           "transition: it brings Barney back");
    // The same map, but this time without him
    expect(c.engine.load_bsp_memory(second, {}, "gsr_t_b.bsp").ok() && find() == nullptr, "transition: who starts in this map does not have Barney");
    expect(c.engine.load_game("t").ok() && find() != nullptr && find()->following, "transition: the saved game brings him back there, too");
}

// The Gonarch goes on in the next map with the node where it was, however far away the player is.
void test_gonarch_crosses() {
    const auto mother = entity("monster_bigmomma", {{"targetname", "mom"}, {"origin", "1500 0 0"}, {"netname", "a"}});
    const auto leave = [&](f32 seconds) {
        Sim s({kLandmark, kExit, mother, entity("info_bigmomma", {{"targetname", "a"}, {"origin", "1600 0 0"}, {"target", "seam"}}),
               entity("info_bigmomma", {{"targetname", "seam"}, {"origin", "1900 0 0"}, {"spawnflags", "3"}, {"target", "x"}})});
        s.run(seconds);
        s.fire("go");
        return s.sim.take_changelevel_request();
    };
    struct Next : Sim {
        explicit Next(const world::ChangeLevelRequest& req, bool has_own = false)
            : Sim({entity("info_landmark", {{"targetname", "lm"}, {"origin", "100 1000 0"}}), bell("first"), bell("on"),
                   entity("info_bigmomma", {{"targetname", "start"}, {"origin", "1200 1000 0"}, {"reachtarget", "first"}, {"target", "seam"}}),
                   entity("info_bigmomma", {{"targetname", "seam"}, {"origin", "2200 1000 0"}, {"reachtarget", "on"}, {"target", "end"}}),
                   entity("info_bigmomma", {{"targetname", "end"}, {"origin", "2600 1000 0"}, {"health", "50"}}),
                   has_own ? entity("monster_bigmomma", {{"targetname", "own"}, {"origin", "0 0 0"}}) : entity("info_null", {})}) {
            world::add_companions(mesh, world::arriving_companions(req, mesh));
            sim.load_from_world(mesh);
        }
    };
    const auto waited = leave(6.0f);
    expect(waited.companions.size() == 1, "gonarch: it goes along, far away from the player");
    Next next(waited);
    expect(next.sim.npcs().size() == 1 && next.npc().targetname == "mom" && !next.npc().following, "gonarch: it is the same one, and no companion");
    expect(math::length(math::sub(next.npc().origin_goldsrc, {1900.0f, 1000.0f, 0.0f})) < 60.0f, "gonarch: it comes from where it waited");
    next.run(4.0f);
    expect(next.heard["on"] == 1 && next.heard["first"] == 0, "gonarch: it goes on with the node of the same name");

    Next hurried(leave(1.5f)); // On its way to the seam
    expect(hurried.npc().origin_goldsrc.x == 2200.0f, "gonarch: a player who is faster finds it at that node");
    hurried.run(1.0f);
    expect(hurried.heard["on"] == 1 && hurried.heard["first"] == 0, "gonarch: it goes on from there, too");

    Next early(leave(0.1f)); // This map does not know the node
    expect(early.npc().origin_goldsrc.x == 1200.0f, "gonarch: without a node of that name it starts at the first one");
    early.run(1.0f);
    expect(early.heard["first"] == 1, "gonarch: and follows the path from there");

    expect(Next(waited, true).sim.npcs().size() == 1 && Next(waited, true).npc().targetname == "own", "gonarch: a map with its own one keeps only that");
    Sim elsewhere({entity("info_landmark", {{"targetname", "lm"}, {"origin", "0 0 0"}})});
    expect(world::arriving_companions(waited, elsewhere.mesh).empty(), "gonarch: it does not come into a map without a path for it");
}

void test_camera() {
    Sim s({entity("trigger_camera", {{"targetname", "cam"}, {"origin", "0 0 100"}, {"angles", "0 90 0"}, {"target", "eye"}, {"wait", "3"}, {"spawnflags", "4"}}),
           entity("info_target", {{"targetname", "eye"}, {"origin", "500 0 100"}})});
    s.run(0.1f);
    expect(!s.sim.camera_view(), "camera: it waits for its trigger");
    s.fire("cam");
    s.run(kDt);
    auto view = s.sim.camera_view();
    expect(view && view->freezes_player && view->origin_goldsrc.z == 100.0f && view->look_goldsrc.y > 0.9f, "camera: it starts with its own angles");
    s.reload();
    s.run(2.0f);
    view = s.sim.camera_view();
    expect(view && view->look_goldsrc.x > 0.99f, "camera: it turns to its target, also after loading a saved game");
    s.run(1.2f);
    expect(!s.sim.camera_view(), "camera: the player gets the view back");
    s.fire("cam");
    s.run(0.1f);
    s.fire("cam");
    s.run(0.1f);
    expect(!s.sim.camera_view(), "camera: a second trigger ends it");
    s.fire("cam");
    s.sim.set_player_health(0.0f);
    s.run(0.1f);
    expect(!s.sim.camera_view(), "camera: so does the death of the player");

    Sim player({entity("trigger_camera", {{"targetname", "cam"}, {"origin", "0 0 100"}, {"wait", "5"}, {"spawnflags", "2"}})});
    player.player = {0.0f, -400.0f, 36.0f};
    player.fire("cam");
    player.run(2.0f);
    view = player.sim.camera_view();
    expect(view && !view->freezes_player && view->look_goldsrc.y < -0.9f, "camera: it can look at the player");

    Sim path({entity("trigger_camera", {{"targetname", "cam"}, {"origin", "0 0 100"}, {"wait", "20"}, {"speed", "100"}, {"acceleration", "10000"}, {"moveto", "p1"}, {"target", "eye"}}),
              entity("info_target", {{"targetname", "eye"}, {"origin", "0 500 100"}}),
              entity("path_corner", {{"targetname", "p1"}, {"origin", "0 0 100"}, {"target", "p2"}}),
              entity("path_corner", {{"targetname", "p2"}, {"origin", "200 0 100"}, {"target", "p3"}, {"message", "at2"}}),
              entity("path_corner", {{"targetname", "p3"}, {"origin", "200 0 300"}, {"speed", "50"}}), bell("at2")});
    path.fire("cam");
    path.run(1.0f);
    view = path.sim.camera_view();
    expect(view && std::abs(view->origin_goldsrc.x - 100.0f) < 5.0f && path.heard["at2"] == 0, "camera: it moves along its path");
    path.run(3.0f);
    view = path.sim.camera_view();
    expect(view && path.heard["at2"] == 1 && std::abs(view->origin_goldsrc.x - 200.0f) < 1.0f && std::abs(view->origin_goldsrc.z - 200.0f) < 10.0f,
           "camera: a corner fires its message and changes the speed");
    path.run(4.0f);
    view = path.sim.camera_view();
    expect(view && math::length(math::sub(view->origin_goldsrc, {200.0f, 0.0f, 300.0f})) < 2.0f, "camera: it stops at the last corner");
}

void test_camera_freezes_player() {
    const auto walked = [](const std::string& flags) {
        Chamber c({entity("trigger_camera", {{"targetname", "cam"}, {"origin", "0 0 200"}, {"wait", "5"}, {"spawnflags", flags}})});
        c.run(10);
        const Vec3 from = c.player();
        c.sim().fire_target("cam");
        physics::MoveCommand forward{};
        forward.forward = 1.0f;
        for (int i = 0; i < 50; ++i) c.engine.step_player(forward, 0.01f);
        return math::length(math::sub(c.player(), from));
    };
    expect(walked("4") < 1.0f && walked("0") > 30.0f, "camera: it holds the player only when the map says so");
}

void test_loadsaved() {
    const auto fail = entity("player_loadsaved", {{"targetname", "fail"}, {"duration", "1"}, {"messagetime", "0.5"}, {"message", "LOST"}, {"loadtime", "2"}, {"renderamt", "200"}});
    Sim s({fail});
    s.run(1.0f);
    expect(!s.sim.failure_fade(), "loadsaved: it waits for its trigger");
    s.sim.fire_target("fail");
    int fades = 0;
    for (const auto& fx : s.sim.take_fx_events()) fades += fx.kind == world::WorldFxKind::Fade ? 1 : 0;
    expect(fades == 1, "loadsaved: the screen fades");
    s.run(0.4f);
    expect(s.sim.take_message_events().empty() && s.sim.failure_fade()->color_a < 120, "loadsaved: slowly, and the message comes later");
    s.run(0.8f);
    expect(s.sim.take_message_events() == std::vector<std::string>{"LOST"} && s.sim.failure_fade()->color_a == 200, "loadsaved: the message, and the screen stays dark");
    expect(!s.sim.take_reload_request(), "loadsaved: not yet");
    s.run(1.0f);
    expect(s.sim.take_reload_request() && !s.sim.take_reload_request(), "loadsaved: then the game has to be loaded, once");
    Sim dm({fail}, true);
    dm.fire("fail");
    expect(!dm.sim.failure_fade(), "loadsaved: not in a deathmatch");

    const SaveFolder saves;
    const auto map = chamber_map({fail});
    Chamber c({});
    c.engine.set_save_directory(saves.path);
    c.engine.register_external_asset("maps/gsr_t_f.bsp", map);
    expect(c.engine.load_bsp_memory(map, {}, "gsr_t_f.bsp").ok(), "loadsaved: map loads");
    c.run(10);
    physics::MoveCommand forward{};
    forward.forward = 1.0f;
    const auto walk = [&] {
        for (int i = 0; i < 25; ++i) c.engine.step_player(forward, 0.01f);
        c.run(60);
    };
    walk();
    const Vec3 saved_at = c.player();
    expect(c.engine.save_game("here").ok(), "loadsaved: the game is saved");
    walk();
    expect(math::length(math::sub(c.player(), saved_at)) > 30.0f, "loadsaved: the player goes on");
    c.sim().fire_target("fail");
    c.run(210);
    expect(math::length(math::sub(c.player(), saved_at)) < 2.0f && !c.sim().failure_fade(), "loadsaved: failure brings the last saved game back");
    saves.clear();
    c.sim().fire_target("fail");
    c.run(210);
    expect(math::length(math::sub(c.player(), {0.0f, -300.0f, 36.0f})) < 5.0f && !c.sim().failure_fade(), "loadsaved: without one, the map starts again");
}

void test_loadsaved_when_dead() {
    Chamber c({entity("player_loadsaved", {{"targetname", "fail"}, {"duration", "1"}, {"loadtime", "2"}, {"renderamt", "200"}})});
    const SaveFolder saves;
    c.engine.set_save_directory(saves.path);
    c.run(10);
    c.engine.apply_damage(1000.0f, true);
    c.sim().fire_target("fail");
    physics::MoveCommand jump{};
    jump.jump = true;
    for (int i = 0; i < 50; ++i) c.engine.step_player(jump, 0.01f);
    expect(c.engine.is_player_dead() && c.sim().failure_fade().has_value(), "loadsaved: a dead player cannot jump back to life while the screen fades");
}

// The ride at the end of the game: the way from one scene to the next goes past the trigger that leads back to the start
void test_teleported_player_touches_nothing_on_the_way() {
    const auto teleports = [](std::initializer_list<f32> places) {
        Sim s({entity("trigger_teleport", {{"model", "*1"}, {"target", "start"}}),
               entity("info_teleport_destination", {{"targetname", "start"}, {"origin", "0 900 0"}})});
        for (const f32 x : places) {
            s.player = {x, 0.0f, 36.0f};
            s.run(kDt);
        }
        return s.sim.take_teleport_events().size();
    };
    expect(teleports({-2000.0f, 2000.0f}) == 0, "teleport: who was moved far away touches nothing in between");
    expect(teleports({-100.0f, 100.0f}) == 1, "teleport: nobody is too fast to touch one");
}

} // namespace

void run_campaign_transition_tests() {
    test_teleported_player_touches_nothing_on_the_way();
    test_volume_gates_the_exit();
    test_travellers();
    test_actor_for_a_scene();
    test_companion_wakes_up();
    test_crates_with_one_name();
    test_real_level_change();
    test_gonarch_crosses();
    test_camera();
    test_camera_freezes_player();
    test_loadsaved();
    test_loadsaved_when_dead();
}
