// Crates (`func_pushable`) played through whole engine frames in the test chamber, with the map's real collision.

#include "test_harness.hpp"

#include <initializer_list>
#include <string>

using namespace gsr;

namespace {

constexpr f32 kDt = 0.01f;
constexpr Vec3 kSpot{0.0f, -300.0f, 36.0f}; // Open floor. A standing player here is 32 x 32 wide and 72 high.

// Brush models of the test chamber are plain boxes. Any of them can be a crate or a wall.
struct Thing {
    u32 model;
    Vec3 mins; // Lowest corner in the map file
    Vec3 at;   // Lowest corner in this test
    std::string classname = "func_pushable";
    std::string keys{};

    [[nodiscard]] Vec3 origin() const { return math::sub(at, mins); }
};
Thing crate(Vec3 at) { return {6u, {-152.0f, -160.0f, 0.0f}, at}; }                // 48 x 48 x 48
Thing small_crate(Vec3 at) { return {7u, {84.0f, 316.0f, 36.0f}, at}; }            // 32 x 20 x 40
Thing wall(Vec3 at) { return {2u, {-64.0f, 340.0f, 0.0f}, at, "func_wall"}; }      // 128 x 16 x 112

struct Chamber {
    runtime::Engine engine;

    explicit Chamber(std::initializer_list<Thing> things) {
        const auto text = [](Vec3 v) { return std::to_string(v.x) + " " + std::to_string(v.y) + " " + std::to_string(v.z); };
        std::string ents = "{\n\"classname\" \"worldspawn\"\n}\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"" +
                           text(kSpot) + "\"\n\"angle\" \"90\"\n}\n"; // The player looks along +Y
        for (const auto& t : things) {
            ents += "{\n\"classname\" \"" + t.classname + "\"\n\"model\" \"*" + std::to_string(t.model) + "\"\n\"origin\" \"" +
                    text(t.origin()) + "\"\n" + t.keys + "}\n";
        }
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
        expect(engine.initialize(cfg).ok(), "crates: headless engine starts");
        expect(engine.load_bsp_memory(bsp, {}, "crates.bsp").ok(), "crates: test map loads");
        engine.set_noclip(false);
    }

    void run(int frames, f32 forward = 0.0f, bool use = false) {
        physics::MoveCommand cmd{};
        cmd.forward = forward;
        cmd.use = use;
        for (int i = 0; i < frames; ++i) engine.step_player(cmd, kDt);
    }
    [[nodiscard]] Vec3 player() const { return engine.player().origin_goldsrc(); }

    // How far a crate is away from the place where it started.
    [[nodiscard]] Vec3 moved(const Thing& t) const {
        for (const auto& solid : engine.world_sim().collect_solid_boxes()) {
            if (solid.model_index == t.model) return math::sub(solid.hull_offset_goldsrc, t.origin());
        }
        expect(false, "crates: crate is solid");
        return {};
    }
};

const Thing kInFront = crate({-24.0f, -280.0f, 0.0f}); // 4 units in front of the player

void test_push() {
    Chamber c({kInFront});
    c.run(150, 1.0f);
    const Vec3 moved = c.moved(kInFront);
    expect(moved.y > 60.0f && std::abs(moved.x) < 1.0f && std::abs(moved.z) < 1.0f, "crates: a player can push a crate over the floor");
    expect(c.player().y + 16.0f <= -280.0f + moved.y + 0.1f, "crates: the player stays behind the crate");
}

void test_pull() {
    Chamber c({kInFront});
    c.run(60, -1.0f, true);
    const f32 walked = kSpot.y - c.player().y;
    const Vec3 moved = c.moved(kInFront);
    expect(walked > 24.0f && moved.y < -0.7f * walked, "crates: a crate follows a player who holds the use key and walks back");

    Chamber d({kInFront});
    d.run(60, -1.0f);
    expect(d.moved(kInFront).y > -1.0f, "crates: without the use key, the crate stays");
}

void test_things_in_the_way() {
    {
        const Thing behind = wall({-64.0f, -200.0f, 0.0f}); // 32 units behind the crate
        Chamber c({kInFront, behind});
        c.run(300, 1.0f);
        const f32 y = c.moved(kInFront).y;
        expect(y > 25.0f && y <= 32.0f, "crates: a wall stops a crate");
    }
    {
        const Thing second = small_crate({-16.0f, -200.0f, 0.0f});
        Chamber c({kInFront, second});
        c.run(300, 1.0f);
        const f32 gap = (-200.0f + c.moved(second).y) - (-232.0f + c.moved(kInFront).y);
        expect(c.moved(kInFront).y > 25.0f && gap >= 0.0f, "crates: two crates never slide into each other");
    }
}

void test_fall() {
    const Thing high = crate({100.0f, -280.0f, 90.0f});
    Chamber c({high});
    c.run(200);
    const f32 z = 90.0f + c.moved(high).z;
    expect(z > -0.1f && z < 2.0f, "crates: a crate in the air falls to the floor and stays on it");

    const Thing below = crate({100.0f, -280.0f, 0.0f});
    const Thing on_top = small_crate({108.0f, -266.0f, 80.0f});
    Chamber d({below, on_top});
    d.run(200);
    const f32 top = 80.0f + d.moved(on_top).z;
    expect(top > 47.9f && top < 50.0f, "crates: a crate lands on another crate");
}

void test_float() {
    // Water from the floor up to 44 units, 240 x 360 wide.
    const Thing water{4u, {-460.0f, -180.0f, 0.0f}, {60.0f, -480.0f, 0.0f}, "func_water", "\"skin\" \"-3\"\n"};
    const auto bottom_after = [&](const std::string& keys, f32 start_z) {
        Thing t = crate({150.0f, -330.0f, start_z});
        t.keys = keys;
        Chamber c({water, t});
        c.run(400);
        const f32 z = start_z + c.moved(t).z;
        c.run(100);
        expect(std::abs(start_z + c.moved(t).z - z) < 0.01f, "crates: a crate comes to rest in water");
        return z;
    };
    // 50 x 50 units and a buoyancy of 30 lift 37.5 per unit, so 21.3 units are under water, 2 of them below the crate.
    const f32 floats = 44.0f - (800.0f / (30.0f * 50.0f * 50.0f * 0.0005f) - 2.0f);
    expect(std::abs(bottom_after("\"buoyancy\" \"30\"\n", 120.0f) - floats) < 1.7f, "crates: a crate that falls into water floats");
    expect(std::abs(bottom_after("\"buoyancy\" \"30\"\n", 0.5f) - floats) < 1.7f, "crates: a crate under water comes up");
    expect(bottom_after("", 120.0f) < 1.7f, "crates: without buoyancy, a crate sinks to the ground");
    expect(bottom_after("\"buoyancy\" \"10\"\n", 120.0f) < 1.7f, "crates: with too little buoyancy as well");
}

} // namespace

void run_crate_tests() {
    test_push();
    test_pull();
    test_things_in_the_way();
    test_fall();
    test_float();
}
