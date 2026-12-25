// Tests for the QA worker's engine session, on the bundled test chamber (no game files needed).

#include "qa_session.hpp"
#include "replay_playback.hpp"

#include "gsr/core/log.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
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

} // namespace

int main() {
#if defined(_WIN32)
    (void)_putenv_s("GSR_NO_STEAM_AUTODETECT", "1");
#else
    (void)setenv("GSR_NO_STEAM_AUTODETECT", "1", 1);
#endif
    gsr::core::set_min_log_level(gsr::core::LogLevel::Warn);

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
        expect(s.interaction_count == 0u && s.items_taken_count == 0u, "nothing to interact with in the test chamber");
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
