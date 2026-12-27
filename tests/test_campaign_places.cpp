// Where the player ends up: teleports, and starts that are not free.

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

} // namespace

void run_campaign_place_tests() {
    test_teleport_puts_feet_on_the_floor();
    test_crouched_teleport();
    test_start_inside_a_crate();
}
