// Tests for the QA worker's engine session, on the bundled test chamber (no game files needed).

#include "qa_session.hpp"
#include "play_recorder.hpp"
#include "replay_playback.hpp"

#include "gsr/core/log.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void expect(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "[FAIL] %s\n", what);
    ++g_failures;
}

gsr::qa::QaSessionConfig test_config() {
    gsr::qa::QaSessionConfig c{};
    c.engine.graphics_backend = gsr::rhi::BackendType::Null;
    c.engine.enable_audio = false;
    c.engine.enable_gpu_validation = false;
    c.engine.load_default_testchamber = true;
    return c;
}

void set_action(GsrQaShmSlot& s, float forward, float yaw_deg, unsigned buttons) {
    s.step_ticks = 4u;
    s.fixed_dt = 0.01f;
    s.forward_move = forward;
    s.delta_yaw_deg = yaw_deg;
    s.button_mask = buttons;
}

// Plays a fixed varied input and returns everything the trainer would have seen.
std::vector<unsigned char> play(gsr::qa::QaSession& session, GsrQaShmSlot& s) {
    std::vector<unsigned char> seen;
    expect(static_cast<bool>(session.reset(s)), "reset loads the test chamber");
    for (int i = 0; i < 250; ++i) {
        set_action(s, i % 7 == 0 ? -0.5f : 1.0f, static_cast<float>((i * 37) % 41 - 20),
                   (i % 11 == 0 ? GSR_QA_BTN_JUMP : 0u) | (i % 13 == 0 ? GSR_QA_BTN_ATTACK1 : 0u));
        session.step(s);
        const auto* begin = reinterpret_cast<const unsigned char*>(&s) + offsetof(GsrQaShmSlot, total_sim_ticks);
        const auto* end = reinterpret_cast<const unsigned char*>(&s) + offsetof(GsrQaShmSlot, rgb_160x120);
        seen.insert(seen.end(), begin, end);
    }
    return seen;
}

// A platform that drives east at 200 units per second, and the player on it.
using gsr::Vec3;
using gsr::qa::RideWatch;
constexpr float kTick = 0.01f;
constexpr Vec3 kCarry{2.0f, 0.0f, 0.0f};

RideWatch::Tick ride_tick(Vec3 moved = kCarry, Vec3 velocity = {}) {
    RideWatch::Tick t{};
    t.to = moved;
    t.velocity = velocity;
    t.carry = kCarry;
    t.dt = kTick;
    return t;
}

float ride(const RideWatch::Tick& tick, int ticks = 50) {
    RideWatch watch;
    for (int i = 0; i < ticks; ++i) watch.ride(tick);
    const float slide = watch.take_slide();
    expect(watch.take_slide() == 0.0f, "each slide is reported once");
    expect(watch.take_jump_loss() == 0.0f, "standing is not a jump");
    return slide;
}

// `own` is the player's speed before the jump, `moved` how far they get in each tick of the flight, and `wish` where they
// steer.
float jump(Vec3 own, Vec3 moved, Vec3 wish = {}, int ticks = 40, Vec3 carry_at_jump = kCarry) {
    RideWatch watch;
    for (int i = 0; i < 50; ++i) watch.ride(ride_tick());
    watch.jump(own, carry_at_jump, wish, kTick);
    for (int i = 0; i < ticks && watch.flying(); ++i) watch.fly({}, moved, kCarry, wish, kTick);
    const float back = watch.take_jump_loss();
    expect(watch.take_jump_loss() == 0.0f, "each jump is reported once");
    expect(watch.take_slide() < 0.1f, "a jump is not a slide");
    return back;
}

bool about_200(float ups) { return ups > 195.0f && ups < 205.0f; }

void test_ride_watch() {
    // Must stay quiet.
    expect(ride(ride_tick()) < 0.1f, "standing still on a platform is no slide");
    expect(ride(ride_tick({0.8f, 2.5f, 0.0f}, {-120.0f, 250.0f, 0.0f})) < 0.1f, "walking on a platform is no slide");
    expect(ride(ride_tick({2.0f, 0.0f, 0.0f}, {300.0f, 90.0f, 0.0f})) < 0.1f, "running into a wall of the platform is no slide");
    expect(ride(ride_tick({900.0f, 0.0f, 0.0f})) == 0.0f, "a teleport is no slide");
    expect(ride(ride_tick({4.0f, 0.0f, 0.0f}), 23) == 0.0f, "less than a quarter of a second is no slide");
    {
        auto t = ride_tick({});
        t.held = true;
        expect(ride(t) == 0.0f, "being held back by a wall of the map is no slide");
        t = ride_tick({});
        t.carry = {0.1f, 0.0f, 0.0f};
        expect(ride(t) == 0.0f, "a platform that hardly moves is ignored");
        t.carry = {0.0f, 0.0f, 3.0f};
        expect(ride(t) == 0.0f, "only sideways movement counts");
        t = ride_tick();
        t.dt = 0.0f;
        expect(ride(t) == 0.0f, "a tick without time is ignored");
    }
    {
        RideWatch watch;
        for (int i = 0; i < 4; ++i) watch.ride(ride_tick({6.0f, 0.0f, 0.0f}));
        for (int i = 0; i < 40; ++i) watch.ride(ride_tick());
        expect(watch.take_slide() < 0.1f, "a short hiccup after a landing is no slide");
        watch.off();
        for (int i = 0; i < 10; ++i) {
            for (int k = 0; k < 20; ++k) watch.ride(ride_tick({4.0f, 0.0f, 0.0f}));
            watch.off();
        }
        expect(watch.take_slide() == 0.0f, "leaving the platform starts the measurement again");
    }
    expect(jump({50.0f, 0.0f, 0.0f}, {2.5f, 0.0f, 0.0f}) <= 0.0f, "a jump that keeps the speed of the platform is fine");
    expect(jump({-100.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}) < 0.1f, "a player may jump backwards on their own");
    expect(jump({300.0f, 0.0f, 0.0f}, kCarry) < 0.1f, "a jump against the front wall is fine");
    expect(jump({}, {}, {}, 2) == 0.0f, "a landing before the end says nothing");
    expect(jump({}, {1.1f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}) < 0.1f, "steering backwards in the air is fine");
    expect(jump({}, {1.1f, 0.0f, 0.0f}) > 80.0f, "without steering, the same is noticed");
    expect(jump({}, kCarry, {}, 40, {6.0f, 0.0f, 0.0f}) < 0.1f, "a jolt of the platform in the tick of the jump is fine");

    // Must be noticed.
    expect(about_200(ride(ride_tick({4.0f, 0.0f, 0.0f}))), "being pushed to the front is measured in units per second");
    expect(about_200(ride(ride_tick({}))), "being left behind is a slide too");
    expect(about_200(ride(ride_tick({2.0f, 3.0f, 0.0f}, {0.0f, 100.0f, 0.0f}))), "walking does not hide a slide");
    expect(about_200(jump({0.0f, 30.0f, 0.0f}, {0.0f, 0.3f, 0.0f})), "a jump that loses the speed of the platform");
    expect(jump({}, {-0.6f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}) > 100.0f, "steering does not hide the lost speed");
}

// A crate of 64 units east of the player, who touches it.
using gsr::qa::BrushWatch;
using gsr::world::BrushProbe;

struct CrateScene {
    BrushWatch watch;
    BrushProbe crate{};
    BrushWatch::Player player{};
    bool room = true;

    CrateScene() {
        crate.id = 5;
        crate.crate = true;
        crate.health = 25.0f;
        crate.mins = {17.0f, -32.0f, -36.0f};
        crate.maxs = {81.0f, 32.0f, 28.0f};
        player.eye = {0.0f, 0.0f, 28.0f};
        player.look = {1.0f, 0.0f, 0.0f};
        player.wish = {1.0f, 0.0f, 0.0f};
        player.dt = kTick;
    }
    // Per tick, the crate moves by `crate_x` and the player by `player_x`.
    BrushWatch::Counts run(int ticks, float crate_x = 0.0f, float player_x = 0.0f) {
        for (int i = 0; i < ticks; ++i) {
            player.from = player.to;
            player.to.x += player_x;
            player.eye.x = player.to.x;
            crate.mins.x += crate_x;
            crate.maxs.x += crate_x;
            watch.tick(player, {&crate, 1u}, [this](const BrushProbe&, int, float) { return room; });
        }
        return watch.counts();
    }
};

void test_brush_watch() {
    // Crates, must stay quiet.
    expect(CrateScene{}.run(300, 1.2f, 1.2f).stuck_crates == 0u, "a crate that moves is fine");
    expect(CrateScene{}.run(90).stuck_crates == 0u, "less than a second of pushing says nothing");
    {
        CrateScene s;
        s.room = false;
        expect(s.run(300).stuck_crates == 0u, "a crate at a wall cannot move");
        s = {};
        s.player.wish = {0.0f, 1.0f, 0.0f};
        expect(s.run(300).stuck_crates == 0u, "walking along a crate does not push it");
        s = {};
        s.crate.maxs.z = -24.0f;
        expect(s.run(300).stuck_crates == 0u, "a low thing is walked onto");
        s = {};
        s.crate.mins.z = 36.0f;
        s.crate.maxs.z = 100.0f;
        expect(s.run(300).stuck_crates == 0u, "a crate above the head is not pushed");
        s = {};
        s.player.on_ground = false;
        expect(s.run(300).stuck_crates == 0u, "a flying player does not push");
        s = {};
        s.player.wish = {-1.0f, 0.0f, 0.0f};
        s.player.use = true;
        expect(s.run(60, -1.0f, -1.0f).stuck_crates == 0u, "a crate that follows the pull is fine");
        s = {};
        s.player.wish = {-1.0f, 0.0f, 0.0f};
        expect(s.run(60, 0.0f, -1.0f).stuck_crates == 0u, "walking away without the use key is no pull");
        s = {};
        s.player.wish = {-1.0f, 0.0f, 0.0f};
        s.player.use = true;
        s.player.look = {-1.0f, 0.0f, 0.0f};
        expect(s.run(60, 0.0f, -1.0f).stuck_crates == 0u, "a player who looks away does not pull");
    }
    // Crates, must be noticed.
    expect(CrateScene{}.run(300).stuck_crates == 1u, "a crate that cannot be pushed is counted once");
    {
        CrateScene s;
        s.player.wish = {-1.0f, 0.0f, 0.0f};
        s.player.use = true;
        expect(s.run(60, 0.0f, -1.0f).stuck_crates == 1u, "a crate that cannot be pulled");
    }

    // Broken things.
    {
        CrateScene s;
        s.crate.broken = true;
        s.crate.blocks = true;
        expect(s.run(5).broken_but_there == 0u, "the collision world may be a moment late");
        s.crate.blocks = false;
        expect(s.run(300).broken_but_there == 0u, "a broken crate that is gone is fine");
        expect(s.run(5, 1.2f).broken_but_there == 1u, "a broken crate that still moves");
        s = {};
        (void)s.run(5, 1.2f);
        s.crate.broken = true;
        (void)s.run(1, 1.2f);
        expect(s.run(300).broken_but_there == 0u, "a crate that breaks while it is pushed is fine");
        s = {};
        s.crate.broken = true;
        s.crate.blocks = true;
        const auto counts = s.run(300);
        expect(counts.broken_but_there == 1u && counts.broke_wrongly == 0u, "a broken crate that still blocks");
        s = {};
        s.crate.crate = false;
        s.crate.unbreakable = true;
        expect(s.run(50).broke_wrongly == 0u, "unbreakable glass that holds is fine");
        s.crate.broken = true;
        expect(s.run(50).broke_wrongly == 1u, "unbreakable glass that breaks is counted once");
    }

    // Hits.
    for (const int kind : {0, 1, 2, 3}) {
        CrateScene s;
        s.crate.crate = false;
        s.crate.unbreakable = kind == 1;
        s.crate.trigger_only = kind == 2;
        s.player.hit_id = 5;
        s.player.hits = 1.0f;
        for (int i = 0; i < 20; ++i) {
            if (kind == 3) s.crate.health -= 1.0f;
            (void)s.run(1);
        }
        expect(s.watch.counts().did_not_break == (kind == 0 ? 1u : 0u), "only glass that ignores hits is counted");
        s.watch.reset();
        expect(s.watch.counts().did_not_break == 0u, "a new map starts from zero");
    }
}

using gsr::qa::MoverWatch;
using gsr::world::MoverLink;
using gsr::world::MoverProbe;

// A button (1) that opens a door (2) far away, and a wheel (3) that turns a bridge (4). A lift (5) carries a button (6).
struct MoverScene {
    MoverWatch watch;
    std::vector<MoverProbe> things = std::vector<MoverProbe>(6);
    std::vector<MoverLink> links{{2, 0.0f}};
    gsr::Vec3 player{};

    MoverScene() {
        for (int i = 0; i < 6; ++i) {
            const float x = 1000.0f * static_cast<float>(i);
            things[i].id = i + 1;
            things[i].mins = {x, 0.0f, 0.0f};
            things[i].maxs = {x + 100.0f, 100.0f, 10.0f};
        }
        thing(1).role = MoverProbe::Role::Button;
        thing(2).ready = true;
        thing(3).role = MoverProbe::Role::Wheel;
        thing(4).follows_wheel = true;
        thing(5).lift = true;
        thing(6).role = MoverProbe::Role::Button;
        thing(6).mins = {4040.0f, 40.0f, 40.0f};
        thing(6).maxs = {4060.0f, 60.0f, 60.0f};
        step();
    }
    MoverProbe& thing(int id) { return things[static_cast<std::size_t>(id - 1)]; }
    std::vector<MoverLink> bridge{{4, 0.0f}};
    void step() {
        watch.tick(player, 0.08f, things, [&](gsr::i32 id) -> const std::vector<MoverLink>& { return id == 3 ? bridge : links; });
    }
    MoverWatch::Counts wait(float seconds) {
        for (float t = 0.0f; t < seconds; t += 0.08f) step();
        return watch.counts();
    }
    // Per step, the wheel turns by `wheel` and the bridge by `bridge`.
    MoverWatch::Counts turn(int steps, float wheel, float bridge) {
        for (int i = 0; i < steps; ++i) {
            thing(3).progress += wheel;
            thing(4).progress += bridge;
            step();
        }
        return watch.counts();
    }
};

void test_mover_watch() {
    // Buttons, must stay quiet.
    {
        MoverScene s;
        expect(s.wait(10.0f).dead_buttons == 0u, "a button that nobody presses is fine");
        s.thing(1).pressed = true;
        s.thing(2).busy = true;
        expect(s.wait(1.0f).dead_buttons == 0u, "a door that starts at once is an answer");
        s = {};
        s.links = {{2, 4.0f}};
        s.thing(1).pressed = true;
        expect(s.wait(5.0f).dead_buttons == 0u, "a delay of the map is waited for");
        s.thing(2).progress = 0.1f;
        expect(s.wait(5.0f).dead_buttons == 0u, "a door that starts after its delay is an answer");
        s = {};
        s.thing(2).ready = false;
        s.step();
        s.thing(1).pressed = true;
        expect(s.wait(5.0f).dead_buttons == 0u, "a locked door or one that is already open does not have to move");
        s = {};
        s.links = {};
        s.thing(1).pressed = true;
        expect(s.wait(5.0f).dead_buttons == 0u, "a button that moves nothing is not judged");
        s = {};
        s.links = {{2, 0.0f}, {5, 0.0f}};
        s.thing(5).ready = true;
        s.step();
        s.thing(1).pressed = true;
        s.thing(5).busy = true;
        expect(s.wait(1.0f).dead_buttons == 0u, "one of several doors is enough");
    }
    // Buttons, must be noticed.
    {
        MoverScene s;
        s.thing(1).pressed = true;
        expect(s.wait(1.0f).dead_buttons == 0u, "a door may take a moment");
        expect(s.wait(1.0f).dead_buttons == 1u, "a pressed button without an answer is noticed");
        s.thing(1).pressed = false;
        s.step();
        s.thing(1).pressed = true;
        expect(s.wait(5.0f).dead_buttons == 1u, "the same button counts once");
        s.watch.reset();
        s.thing(1).pressed = false;
        s.step();
        expect(s.watch.counts().dead_buttons == 0u, "a new map starts from zero");
    }
    // Wheels.
    expect(MoverScene{}.turn(50, 0.02f, 0.02f).dead_buttons == 0u, "a bridge that turns with its wheel is fine");
    expect(MoverScene{}.turn(10, 0.02f, 0.0f).dead_buttons == 0u, "a short turn says nothing");
    expect(MoverScene{}.turn(50, 0.02f, 0.0f).dead_buttons == 1u, "a wheel that turns without its bridge is noticed");
    {
        MoverScene s;
        s.thing(2).follows_wheel = true;
        s.bridge = {{4, 0.0f}, {2, 0.0f}};
        expect(s.turn(50, 0.02f, 0.02f).dead_buttons == 1u, "everything on a wheel has to follow it");
    }
    // Movers that stop.
    {
        MoverScene s;
        s.thing(2).busy = true;
        s.player = {1050.0f, -30.0f, 0.0f};
        expect(s.wait(10.0f).stopped_movers == 0u, "a player can hold a door");
        s = {};
        expect(s.wait(10.0f).stopped_movers == 0u, "a door that rests is fine");
        s.thing(2).busy = true;
        for (int i = 0; i < 100; ++i) {
            s.thing(2).progress += 0.001f;
            s.step();
        }
        expect(s.watch.counts().stopped_movers == 0u, "a slow door is fine");
        expect(s.wait(2.5f).stopped_movers == 0u, "a short stop is fine");
        expect(s.wait(1.5f).stopped_movers == 1u, "a door that stands still on its way is noticed");
    }
    // Lifts and their buttons.
    {
        MoverScene s;
        s.thing(5).offset.z = 200.0f;
        s.thing(6).offset.z = 200.0f;
        expect(s.wait(1.0f).left_buttons == 0u, "a button that travels with its lift is fine");
        s = {};
        s.thing(5).offset.z = 20.0f;
        expect(s.wait(1.0f).left_buttons == 0u, "a lift that has just started says nothing");
        s.thing(5).offset.z = 200.0f;
        expect(s.wait(1.0f).left_buttons == 1u, "a lift that leaves its button behind is noticed");
        s = {};
        s.thing(2).lift = true;
        s.thing(2).offset.z = 200.0f;
        expect(s.wait(1.0f).left_buttons == 0u, "a lift without a button is fine");
    }
}

} // namespace

int main() {
#if defined(_WIN32)
    (void)_putenv_s("GSR_NO_STEAM_AUTODETECT", "1");
#else
    (void)setenv("GSR_NO_STEAM_AUTODETECT", "1", 1);
#endif
    gsr::core::set_min_log_level(gsr::core::LogLevel::Warn);

    test_ride_watch();
    test_brush_watch();
    test_mover_watch();

    const auto slot = std::make_unique<GsrQaShmSlot>();
    GsrQaShmSlot& s = *slot;
    gsr::qa::QaSession session(test_config());

    // Equal inputs give equal episodes, also after other episodes were played.
    const auto first = play(session, s);
    expect(first == play(session, s), "a replayed episode is identical");

    // The first view.
    expect(static_cast<bool>(session.reset(s)), "reset");
    expect((s.slot_flags & GSR_QA_SLOT_WORKER_READY) != 0u, "ready after reset");
    expect((s.slot_flags & GSR_QA_SLOT_EPISODE_DONE) == 0u, "alive after reset");
    expect(s.health == 100 && s.total_sim_ticks == 0u && s.map_crc32 != 0u, "fresh player and known map");
    expect(std::strcmp(s.map_stem, "gsr_testchamber") == 0, "map name without extension");
    int hits = 0;
    for (const auto& row : s.ray_mat_entity) {
        for (const auto kind : row) hits += kind != 0u ? 1 : 0;
    }
    expect(hits > 2000, "rays hit the closed room");

    // Walking moves the player along the reported view direction, which fixes the angle convention.
    for (const float turn : {0.0f, 40.0f, -75.0f}) {
        expect(static_cast<bool>(session.reset(s)), "reset");
        set_action(s, 0.0f, turn, 0u);
        const float before = s.view_angles_deg[0];
        for (int i = 0; i < 10; ++i) {
            session.step(s);
            s.delta_yaw_deg = 0.0f;
        }
        const float turned = std::remainder(s.view_angles_deg[0] - before - turn, 360.0f);
        expect(std::abs(turned) < 0.01f, "positive yaw turns counter-clockwise by the requested angle");
        const float x0 = s.origin_g[0];
        const float y0 = s.origin_g[1];
        s.forward_move = 1.0f;
        for (int i = 0; i < 3; ++i) session.step(s);
        const float dx = s.origin_g[0] - x0;
        const float dy = s.origin_g[1] - y0;
        const float yaw = s.view_angles_deg[0] * 3.14159265f / 180.0f;
        const float len = std::sqrt(dx * dx + dy * dy);
        expect(len > 1.0f, "walking forward moves the player");
        expect((dx * std::cos(yaw) + dy * std::sin(yaw)) > 0.99f * len, "forward follows the view angle");
    }

    // Column 0 is the left: turning left by a quarter of the view moves the picture to the right.
    expect(static_cast<bool>(session.reset(s)), "reset");
    set_action(s, 0.0f, 0.0f, 0u);
    for (int i = 0; i < 25; ++i) session.step(s);
    std::vector<int> row(s.ray_depth_q16[17], s.ray_depth_q16[17] + GSR_QA_RAY_W);
    set_action(s, 0.0f, 22.5f, 0u);
    session.step(s);
    long moved_right = 0;
    long moved_left = 0;
    for (int x = 0; x < 48; ++x) {
        moved_right += std::abs(s.ray_depth_q16[17][x + 16] - row[static_cast<std::size_t>(x)]);
        moved_left += std::abs(s.ray_depth_q16[17][x] - row[static_cast<std::size_t>(x + 16)]);
    }
    expect(moved_right < moved_left, "turning left shifts the view to the right");

    // Replaying without the view leaves the picture alone but gives the same state.
    {
        expect(static_cast<bool>(session.reset(s)), "reset");
        for (int i = 0; i < 40; ++i) {
            set_action(s, 1.0f, static_cast<float>(i % 9 - 4), 0u);
            session.step(s);
        }
        const float x = s.origin_g[0];
        const float y = s.origin_g[1];
        const auto depth = s.ray_depth_q16[17][32];
        expect(static_cast<bool>(session.reset(s)), "reset");
        s.skip_view = 1u;
        for (int i = 0; i < 40; ++i) {
            if (i == 39) s.skip_view = 0u;
            set_action(s, 1.0f, static_cast<float>(i % 9 - 4), 0u);
            session.step(s);
        }
        expect(s.origin_g[0] == x && s.origin_g[1] == y && s.ray_depth_q16[17][32] == depth, "replay without view is exact");
        expect(s.stuck_crate_count + s.broken_but_there_count + s.broke_wrongly_count + s.did_not_break_count == 0u, "no crates or glass");
        expect(s.interaction_count == 0u && s.items_taken_count == 0u, "nothing to interact with in the test chamber");
        expect(s.platform_drift_speed_ups == 0.0f && s.platform_jump_loss_ups == 0.0f && (s.locomotion_flags & GSR_QA_LOCO_ON_MOVING_PLATFORM) == 0u,
               "solid ground is not a moving platform");
    }

    // A person's play is written down with the keys they press, by the rules of the bots, and nothing is overwritten
    {
        const auto file = std::filesystem::temp_directory_path() / "gsr_test_play.gsrplay";
        std::error_code ec;
        std::filesystem::remove(file, ec);
        std::string error;
        auto recorder = gsr::desktop::PlayRecorder::create(file, error);
        expect(recorder != nullptr, "recorder starts");
        expect(gsr::desktop::PlayRecorder::create(file, error) == nullptr && !error.empty(), "a recording is never overwritten");
        gsr::runtime::Engine engine;
        expect(static_cast<bool>(engine.initialize(test_config().engine)), "engine starts");
        engine.console().set_cvar("sv_maxspeed", "270");
        gsr::physics::MoveCommand cmd{};
        cmd.forward = 1.0f;
        cmd.yaw = engine.loaded_world_info().spawn_yaw_radians;
        for (int i = 0; i < 300 && recorder; ++i) {
            cmd.use = i == 201; // shorter than one row
            recorder->before_step(engine);
            if (i == 100) expect(engine.console().get_string("sv_maxspeed", "") == "320", "the rules of the bots");
            engine.step_player(cmd, 0.004f);
            recorder->after_step(engine, 0.004f);
        }
        if (recorder) recorder->finish(engine);
        expect(engine.console().get_string("sv_maxspeed", "") == "270", "own settings are restored after recording");
        const auto p = engine.player().origin_goldsrc();
        std::ifstream in(file);
        std::string line, last;
        int rows = 0, used = 0, ms = 0;
        float x = 0.0f, y = 0.0f;
        expect(std::getline(in, line) && line == "GSR_PLAY 1" && std::getline(in, line) && line == "map gsr_testchamber", "recording head");
        while (std::getline(in, line)) {
            last = line;
            std::istringstream words(line);
            std::string tag;
            float skip = 0.0f;
            int row_ms = 0;
            unsigned buttons = 0;
            if (!(words >> tag >> row_ms >> x >> y)) continue;
            for (int k = 0; k < 13; ++k) words >> skip;
            expect(static_cast<bool>(words >> buttons), "every row is complete");
            ++rows;
            ms += row_ms;
            used += (buttons & GSR_QA_BTN_USE) != 0u ? 1 : 0;
        }
        expect(rows == 100 && std::abs(ms - 1200) <= 1 && used == 1 && last == "end", "rows, time, keys and end of a recording");
        expect(std::abs(x - p.x) < 0.1f && std::abs(y - p.y) < 0.1f, "the last row is where the player is");
        engine.shutdown();
        in.close();
        std::filesystem::remove(file, ec);
    }

    // A recording ends at the same place in the game window, whatever the player's own settings are,
    // and at any frame rate. The settings come back afterwards.
    {
        const auto file = std::filesystem::temp_directory_path() / "gsr_test_recording.replay";
        std::ofstream rec(file, std::ios::trunc);
        rec << "GSR_QA_REPLAY 1\nmap gsr_testchamber\n";
        expect(static_cast<bool>(session.reset(s)), "reset");
        for (int i = 0; i < 80; ++i) {
            const float yaw = static_cast<float>((i * 29) % 31 - 15);
            const unsigned buttons = i % 5 == 0 ? GSR_QA_BTN_JUMP : 0u;
            set_action(s, 1.0f, yaw, buttons);
            session.step(s);
            rec << "in 4 1 0 0 " << yaw << " 0 " << buttons << " 0\n";
        }
        rec.close();
        for (const float frame_s : {0.004f, 0.016f, 0.05f}) {
            std::string error;
            auto replay = gsr::desktop::ReplayPlayback::load(file, error);
            expect(replay.has_value(), "recording loads");
            if (!replay) break;
            gsr::runtime::Engine engine;
            expect(static_cast<bool>(engine.initialize(test_config().engine)), "engine starts");
            engine.console().set_cvar("sv_maxspeed", "270");
            engine.console().set_cvar("sv_autobunnyhopping", "1");
            for (int i = 0; i < 5000 && !replay->finished(); ++i) replay->advance(engine, frame_s);
            const auto p = engine.player().origin_goldsrc();
            expect(replay->finished() && p.x == s.origin_g[0] && p.y == s.origin_g[1] && p.z == s.origin_g[2],
                   "playback ends exactly where the recording did");
            expect(engine.console().get_string("sv_maxspeed", "") == "270" &&
                   engine.console().get_string("sv_autobunnyhopping", "") == "1", "own settings are restored");
            engine.shutdown();
        }
        std::ofstream(file, std::ios::trunc) << "GSR_QA_REPLAY 1\nmap ../secret\nin 4 1 0 0 0 0 0 0\n";
        std::string error;
        expect(!gsr::desktop::ReplayPlayback::load(file, error) && !error.empty(), "map names cannot leave the maps folder");
        std::error_code ec;
        std::filesystem::remove(file, ec);
    }

    // A player who is put back to an earlier moment walks on exactly as before.
    {
        expect(static_cast<bool>(session.reset(s)), "reset");
        expect((s.slot_flags & GSR_QA_SLOT_CAN_PLACE) != 0u, "the worker says that it can place the player");
        expect((s.taint_flags & GSR_QA_TAINT_FORCED_NOCLIP_OR_CHEAT) == 0u, "a fresh start is not marked");
        const auto walk = [&](int from, int to) {
            for (int i = from; i < to; ++i) {
                set_action(s, 1.0f, static_cast<float>((i * 17) % 23 - 11), i % 10 == 5 ? GSR_QA_BTN_JUMP : 0u);
                session.step(s);
            }
        };
        walk(0, 33);
        const GsrQaShmSlot moment = s;
        walk(33, 60);
        const GsrQaShmSlot later = s;
        expect(std::hypot(later.origin_g[0] - moment.origin_g[0], later.origin_g[1] - moment.origin_g[1]) > 20.0f, "the player moved on");

        std::memcpy(s.origin_g, moment.origin_g, sizeof(s.origin_g));
        std::memcpy(s.velocity_g, moment.velocity_g, sizeof(s.velocity_g));
        std::memcpy(s.view_angles_deg, moment.view_angles_deg, sizeof(s.view_angles_deg));
        s.button_mask = 0u;
        expect(session.place(s), "a usable place is accepted");
        expect(s.origin_g[0] == moment.origin_g[0] && s.origin_g[2] == moment.origin_g[2] && s.velocity_g[1] == moment.velocity_g[1],
               "the player is exactly there");
        expect(std::abs(s.view_angles_deg[0] - moment.view_angles_deg[0]) < 0.01f && s.health == 100, "looks the same way, healthy");
        expect((s.taint_flags & GSR_QA_TAINT_FORCED_NOCLIP_OR_CHEAT) != 0u, "a placed player is marked");
        walk(33, 60);
        float off = 0.0f;
        for (int k = 0; k < 3; ++k) off = std::max(off, std::abs(s.origin_g[k] - later.origin_g[k]));
        expect(off < 0.5f, "the same keys lead to the same place");

        s.button_mask = GSR_QA_BTN_DUCK;
        expect(session.place(s) && (s.locomotion_flags & GSR_QA_LOCO_DUCKING) != 0u, "can be placed ducking");
        const float x = s.origin_g[0];
        s.origin_g[0] = std::nanf("");
        expect(!session.place(s) && s.origin_g[0] == x, "a place that is no number changes nothing");
        expect(static_cast<bool>(session.reset(s)) && (s.taint_flags & GSR_QA_TAINT_FORCED_NOCLIP_OR_CHEAT) == 0u, "a reset clears the mark");
    }

    // Garbage input must not break the engine.
    expect(static_cast<bool>(session.reset(s)), "reset");
    set_action(s, std::nanf(""), std::nanf(""), 0xFFFFFFFFu);
    s.step_ticks = 0xFFFFFFFFu;
    s.weapon_select = 255u;
    session.step(s);
    expect(s.total_sim_ticks <= 100u && s.nan_or_inf_events == 0u && std::isfinite(s.origin_g[0]), "bad input is contained");

    if (g_failures == 0) std::puts("[PASS] QA session tests passed.");
    return g_failures == 0 ? 0 : 1;
}
