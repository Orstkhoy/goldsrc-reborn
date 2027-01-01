// What the bots see, and what they tell each other.

#include "test_harness.hpp"

#include "gsr/ai/human_motor.hpp"
#include "gsr/ai/perception.hpp"
#include "gsr/ai/squad_blackboard.hpp"
#include "gsr/world/cs_match.hpp"

#include <array>
#include <cmath>

using namespace gsr;

namespace {

// Flat and empty, apart from a crate across the way: 44 high, 40 deep
struct CrateWorld final : ai::IAIWorldView {
    f32 now = 0.0f;
    f32 crate_at = 560.0f;
    f32 crate_top = 44.0f;

    f32 time_seconds() const noexcept override { return now; }
    ai::RayTraceResult trace_line(Vec3 a, Vec3 b, i32) const noexcept override {
        ai::RayTraceResult r{};
        r.end_pos_g = b;
        for (int i = 0; i <= 200; ++i) {
            const f32 t = static_cast<f32>(i) / 200.0f;
            const f32 x = a.x + (b.x - a.x) * t, z = a.z + (b.z - a.z) * t;
            if (std::abs(x - crate_at) > 20.0f || z > crate_top) continue;
            r.hit = true;
            r.fraction = t;
            r.end_pos_g = {x, a.y + (b.y - a.y) * t, z};
            break;
        }
        return r;
    }
    ai::RayTraceResult trace_hull(Vec3 a, Vec3 b, bool) const noexcept override { return trace_line(a, b, -1); }
    i32 count_walls_between(Vec3, Vec3) const noexcept override { return 0; }
    f32 sample_light_level(Vec3) const noexcept override { return 0.78f; }
    std::span<const ai::SmokeVolume> smoke_volumes() const noexcept override { return {}; }
    std::span<const ai::HazardVolume> hazard_volumes() const noexcept override { return {}; }
};

void test_callouts() {
    ai::SquadBlackboard board;
    std::array<ai::SquadThreatRecord, 4> heard{};
    f32 first = -1.0f;
    for (f32 t = 0.0f; t < 1.0f; t += 0.016f) { // Somebody sees the enemy all the time
        board.report_threat(1, 9, {t * 100.0f, 0.0f, 0.0f}, {}, t, 0.25f);
        if (first < 0.0f && board.collect_deliverable_threats(t, heard) > 0u) first = t;
    }
    expect(first > 0.24f && first < 0.28f, "callouts: the others hear about an enemy while he is still in sight");
    expect(!board.is_grenade_flush_ready(9, 1.0f), "callouts: somebody who walks slowly does not sit in one place");
    for (f32 t = 1.0f; t < 3.0f; t += 0.016f) board.report_threat(1, 9, {100.0f, 0.0f, 0.0f}, {}, t, 0.25f);
    expect(board.is_grenade_flush_ready(9, 3.0f), "callouts: somebody who stays does");
    board.forget_threat(9);
    expect(board.collect_deliverable_threats(3.0f, heard) == 0u, "callouts: nobody looks for a dead enemy");
}

void test_hiding_behind_a_crate() {
    const ai::BotPersonality person = ai::generate_personality(ai::BotDifficulty::Expert, 5u);
    const auto sees = [&](bool crouched) {
        CrateWorld world;
        ai::PerceptionSystem eyes;
        ai::BotTargetView player{};
        player.entity_id = 0;
        player.team = 2u;
        player.alive = true;
        player.crouched = crouched;
        player.origin_g = {604.0f, 0.0f, 36.0f};
        eyes.update_vision(world, person, 1, 1u, false, {0.0f, 0.0f, 64.0f}, 0.0f, 0.0f, {&player, 1}, 0.1f);
        return !eyes.threats().empty();
    };
    expect(sees(false), "hiding: a bot sees somebody who stands behind a crate");
    expect(!sees(true), "hiding: but not somebody who ducks behind it");
}

// The hand follows a moving target with the same delay on a fast and on a slow PC.
void test_delay_of_the_aim() {
    const auto behind = [](f32 frames_per_second) {
        ai::HumanMotor hands;
        f32 t = 0.0f;
        for (; t < 1.0f; t += 1.0f / frames_per_second) hands.push_target_sample({t * 100.0f, 0.0f, 0.0f}, t, 1);
        return (t * 100.0f - hands.sample_lagged_target(t, 0.28f, {}).x) / 100.0f;
    };
    expect(std::abs(behind(60.0f) - 0.28f) < 0.03f, "aim: 0.28 s behind at 60 frames per second");
    expect(std::abs(behind(240.0f) - 0.28f) < 0.03f, "aim: and at 240");
}

// Two bots on an empty field. Number 1 looks at the player, and number 2 looks the other way.
struct Field {
    world::CsMatchSystem match;
    physics::BspCollisionWorld nothing;
    Vec3 player{600.0f, 0.0f, 36.0f};
    f32 light = 0.9f;

    explicit Field(bool deathmatch) {
        match.set_deathmatch_mode(deathmatch);
        match.set_bounty_coalition_enabled(false);
        match.set_bot_difficulty(1);
        (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
    }
    void place() {
        match.teleport_bot(0, {0.0f, 0.0f, 36.0f}, 0.0f);
        match.teleport_bot(1, {-300.0f, 0.0f, 36.0f}, math::kPi);
    }
    void step() {
        world::CsMatchEvents events{};
        match.set_player_telemetry(false, {}, 100.0f, 0.0f, light, false, 1.0f);
        match.step_bots(nothing, player, {player.x, player.y, player.z + 28.0f}, world::kCsTeamCT, true, false, 0.01f, events);
    }
};

void test_rivals() {
    for (const bool deathmatch : {false, true}) {
        Field field(deathmatch);
        bool first_sees = false, second_knows = false;
        for (int i = 0; i < 100; ++i) {
            field.place(); // Nobody turns around
            field.step();
            first_sees = first_sees || field.match.bots()[0].has_active_target;
            const auto& second = field.match.bots()[1]; // He hears the shots of the first one, but that is another place
            second_knows = second_knows || (second.investigate_timer > 0.0f && second.investigate_pos_g.x > 400.0f);
        }
        expect(first_sees, "rivals: the first bot sees the player");
        expect(second_knows != deathmatch, deathmatch ? "rivals: in deathmatch, he keeps it to himself" : "rivals: in a team, the other one hears about it");
    }
}

void test_darkness() {
    const auto notices_after = [](f32 light, Vec3 at) {
        Field field(true);
        field.light = light;
        field.player = at;
        for (int i = 0; i < 1000; ++i) {
            field.place();
            field.step();
            if (field.match.bots()[0].has_active_target) return static_cast<f32>(i) * 0.01f;
        }
        return 10.0f;
    };
    const f32 bright = notices_after(0.9f, {500.0f, 0.0f, 36.0f}), dark = notices_after(0.03f, {500.0f, 480.0f, 36.0f});
    expect(bright < 0.8f, "darkness: a bot notices somebody in the light soon");
    expect(dark > bright + 0.4f && dark < 9.0f, "darkness: somebody in a dark corner has more time");
}

} // namespace

void run_bot_sense_tests() {
    test_callouts();
    test_hiding_behind_a_crate();
    test_delay_of_the_aim();
    test_rivals();
    test_darkness();
}
