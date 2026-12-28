// Where the player, the items and the characters end up: teleports, starts that are not free, the HEV suit, scientists.

#include "test_harness.hpp"

#include "gsr/core/math.hpp"

#include <cmath>
#include <string>

using namespace gsr;

namespace {

// The start stands on the floor of the test chamber. Model *6 is its crate, moved with `origin`.
constexpr Vec3 kStart{0.0f, -300.0f, 36.0f};

struct Room {
    runtime::Engine engine;

    explicit Room(const std::string& entities) {
        std::string ents = "{\n\"classname\" \"worldspawn\"\n}\n"
                           "{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 -300 36\"\n\"angle\" \"90\"\n}\n" + entities;
        ents.push_back('\0');
        auto bsp = formats::generate_testchamber_bsp30();
        write_le<i32>(bsp, 4u, static_cast<i32>(bsp.size())); // Lump 0 holds the entities
        write_le<i32>(bsp, 8u, static_cast<i32>(ents.size()));
        bsp.insert(bsp.end(), ents.begin(), ents.end());
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.enable_gpu_validation = false;
        cfg.load_default_testchamber = false;
        expect(engine.initialize(cfg).ok() && engine.load_bsp_memory(bsp, {}, "places.bsp").ok(), "places: the test map loads");
        engine.set_noclip(false);
    }

    [[nodiscard]] Vec3 player() const { return engine.player().origin_goldsrc(); }
    [[nodiscard]] bool stuck() const {
        const auto tr = engine.collision().trace_hull(player(), player(), engine.player().is_crouching() ? 3u : 1u);
        return tr.start_solid || tr.all_solid;
    }
};

std::string teleport_to(const std::string& classname) {
    return "{\n\"classname\" \"trigger_teleport\"\n\"model\" \"*6\"\n\"origin\" \"128 -164 0\"\n\"target\" \"there\"\n}\n"
           "{\n\"classname\" \"" + classname + "\"\n\"targetname\" \"There\"\n\"origin\" \"0 -120 0\"\n\"angle\" \"180\"\n}\n";
}

// A map gives the place for the feet. Half of all teleports of the campaign put the player into the floor.
void test_teleport_puts_feet_on_the_floor() {
    for (const char* classname : {"info_teleport_destination", "info_target", "info_landmark"}) {
        Room room(teleport_to(classname));
        for (int i = 0; i < 20; ++i) room.engine.step_player({}, 0.01f);
        const Vec3 p = room.player();
        const std::string what = std::string("places: a teleport to an ") + classname;
        expect(std::abs(p.x) < 1.0f && std::abs(p.y + 120.0f) < 1.0f, (what + " moves the player").c_str());
        expect(!room.stuck() && p.z > 35.9f && p.z < 37.1f, (what + " puts the feet on the floor").c_str());
        f32 yaw = 0.0f, pitch = 0.0f;
        expect(room.engine.take_restored_view_angles(yaw, pitch) && std::abs(yaw - 0.5f * math::kPi) < 0.01f,
               (what + " turns the view").c_str());
        room.engine.shutdown();
    }
}

void test_crouched_teleport() {
    Room room(teleport_to("info_target"));
    room.engine.place_player_goldsrc({0.0f, -300.0f, 18.0f}, {}, /*crouching=*/true);
    physics::MoveCommand cmd{};
    cmd.crouch = true;
    for (int i = 0; i < 20; ++i) room.engine.step_player(cmd, 0.01f);
    expect(std::abs(room.player().y + 120.0f) < 1.0f && !room.stuck() && room.player().z < 19.1f,
           "places: a crouched player is teleported to the floor as well");
    room.engine.shutdown();
}

// The start of `c1a2d` is 5 units inside a crate.
void test_start_inside_a_crate() {
    Room room("{\n\"classname\" \"func_breakable\"\n\"model\" \"*6\"\n\"origin\" \"163 -164 0\"\n\"health\" \"25\"\n\"material\" \"1\"\n}\n");
    expect(!room.stuck(), "places: a start that touches a crate moves aside");
    expect(math::length(math::sub(room.player(), kStart)) < 12.0f, "places: but not further than it has to");
    room.engine.shutdown();
}

// The map holds the HEV suit 32 units above its platform on c1a0d, and like all items it drops
void test_the_suit_stands_on_the_floor() {
    Room room("{\n\"classname\" \"item_suit\"\n\"origin\" \"200 -300 40\"\n}\n");
    const auto& items = room.engine.world_sim().pickups();
    expect(items.size() == 1 && std::abs(items[0].origin_goldsrc.z) < 2.0f, "places: the HEV suit stands on the floor");
    room.engine.set_noclip(false);
    room.engine.place_player_goldsrc({168.0f, -300.0f, 36.5f}, {}, false);
    for (int i = 0; i < 5; ++i) room.engine.step_player({}, 0.01f);
    expect(room.engine.world_sim().player_has_suit(), "places: who touches it puts it on");
    room.engine.shutdown();
}

// Old Counter-Strike maps call their hostages monster_scientist. In the campaign that gave every scientist a second body.
void test_scientists_are_no_hostages() {
    const std::string scientist = "{\n\"classname\" \"monster_scientist\"\n\"origin\" \"200 -300 40\"\n}\n";
    Room room(scientist);
    expect(room.engine.world_sim().npcs().size() == 1, "places: a scientist is there");
    expect(room.engine.cs_match().hostages().empty(), "places: and only once, not as a hostage too");
    room.engine.shutdown();

    formats::BspWorldMesh mesh{};
    mesh.entities.push_back({"monster_scientist", {{"classname", "monster_scientist"}, {"origin", "0 0 0"}}});
    mesh.entities.push_back({"hostage_entity", {{"classname", "hostage_entity"}, {"origin", "90 0 0"}}});
    world::CsMatchSystem match;
    match.load_from_bsp_entities(mesh.entities, mesh, false);
    expect(match.hostages().size() == 1, "places: outside Counter-Strike only a hostage is a hostage");
    match.load_from_bsp_entities(mesh.entities, mesh, true);
    expect(match.hostages().size() == 2, "places: in Counter-Strike a scientist is one as well");
}

} // namespace

void run_campaign_place_tests() {
    test_scientists_are_no_hostages();
    test_the_suit_stands_on_the_floor();
    test_teleport_puts_feet_on_the_floor();
    test_crouched_teleport();
    test_start_inside_a_crate();
}
