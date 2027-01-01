// What a fight leaves behind: marks go along with the things they are on, and a new round of Counter-Strike starts clean,
// alone and for everybody on a server.

#include "campaign_sim.hpp"
#include "two_players.hpp"

using namespace gsr;
using campaign::Chamber;
using campaign::entity;
using campaign::Sim;
using two_players::expect_that;

namespace {

constexpr f32 kFrame = 0.01f;

void shoot(runtime::Engine& engine, Vec3 from, Vec3 target, int shots) {
    const Vec3 d = math::sub(target, {from.x, from.y, from.z + 28.0f});
    physics::MoveCommand keys{};
    keys.yaw = std::atan2(d.x, d.y);
    keys.pitch = std::atan2(d.z, std::hypot(d.x, d.y));
    for (int i = 0; i < shots; ++i) {
        keys.fire = true;
        engine.step_frame(keys, kFrame, false);
        keys.fire = false;
        for (int k = 0; k < 40; ++k) engine.step_frame(keys, kFrame, false);
    }
}

void wait(runtime::Engine& engine, f32 seconds) {
    for (f32 t = 0.0f; t < seconds; t += kFrame) engine.step_frame({}, kFrame, false);
}

void test_marks_belong_to_things() {
    Chamber chamber({entity("func_door", {{"model", "*2"}, {"targetname", "gate"}, {"angle", "-1"}, {"speed", "95"}, {"lip", "8"}, {"wait", "-1"}}),
                     entity("func_breakable", {{"model", "*6"}, {"health", "500"}, {"material", "1"}})});
    auto& engine = chamber.engine;
    engine.execute_command("impulse 101");
    engine.select_weapon(world::WeaponId::Handgun9mm);
    wait(engine, 1.0f);
    shoot(engine, chamber.player(), {0.0f, 340.0f, 60.0f}, 1);
    const auto shut = engine.marks_yup();
    expect(shut.size() == 1u && std::abs(shut[0].z + 340.0f) < 1.0f, "marks: a shot leaves a hole in the door");
    if (shut.size() != 1u) return;
    chamber.sim().fire_target("gate");
    wait(engine, 0.5f);
    const auto half_open = engine.marks_yup();
    expect_that(half_open.size() == 1u && half_open[0].y > shut[0].y + 30.0f, "marks: the hole goes up with the door");
    wait(engine, 1.5f);
    const auto open = engine.marks_yup();
    expect(open.size() == 1u && std::abs(open[0].y - shut[0].y - 104.0f) < 1.0f && std::abs(open[0].z - shut[0].z) < 0.1f,
           "marks: and stops where the door stops");

    shoot(engine, chamber.player(), {-128.0f, -136.0f, 24.0f}, 2);
    expect(engine.active_decal_count() == 3u, "marks: two holes in the crate");
    for (const auto& box : chamber.sim().collect_solid_boxes()) {
        if (std::abs(box.mins_goldsrc.x + 152.0f) < 1.0f) (void)chamber.sim().damage_entity(box.entity_id, 1000.0f);
    }
    wait(engine, 0.05f);
    expect(engine.active_decal_count() == 1u, "marks: they are gone with the crate, and the one in the door stays");
}

void test_map_starts_again() {
    Sim sim({entity("ambient_generic", {{"targetname", "radio"}, {"message", "a.wav"}, {"origin", "0 0 0"}, {"spawnflags", "1"}}),
             entity("ambient_generic", {{"targetname", "alarm"}, {"message", "b.wav"}, {"origin", "0 0 0"}, {"spawnflags", "17"}}),
             entity("trigger_relay", {{"targetname", "remover"}, {"killtarget", "radio"}}),
             entity("trigger_camera", {{"targetname", "view"}, {"origin", "0 0 0"}, {"wait", "60"}})});
    const auto sounds = [&] {
        std::string out;
        for (const auto& s : sim.sim.take_sound_events()) out += s.sound_path + (s.stop ? " off " : s.loop ? " on " : " ");
        return out;
    };
    for (const auto& name : {"radio", "alarm", "view"}) sim.fire(name);
    expect_that(sounds() == "a.wav off b.wav on ", "round: the radio is switched off and the alarm on");
    expect(sim.sim.camera_view().has_value(), "round: the camera shows its view");
    sim.sim.reset_for_new_round();
    expect_that(sounds() == "a.wav on b.wav off ", "round: both are again as at the start");
    expect(!sim.sim.camera_view().has_value(), "round: the player sees with their own eyes again");
    sim.fire("remover");
    expect_that(sounds() == "a.wav off ", "round: the radio is removed");
    sim.sim.reset_for_new_round();
    expect_that(sounds() == "a.wav on ", "round: and back in the next round");
}

void test_new_round_is_clean() {
    runtime::Engine engine;
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.load_default_testchamber = false;
    expect(engine.initialize(cfg).ok(), "round: headless engine starts");
    const std::string liblist = "game \"Counter-Strike\"\ngamedir \"cstrike\"\n";
    engine.register_external_asset("liblist.gam", {liblist.begin(), liblist.end()});
    engine.refresh_mod_from_assets();
    expect(engine.load_bundled_testchamber().ok(), "round: the map loads");
    engine.set_noclip(false);
    (void)engine.execute_command("mp_freezetime 0");
    (void)engine.execute_command("decalfrequency 0");
    wait(engine, 4.0f); // The time to stand still is over
    const Vec3 start = engine.player().origin_goldsrc();
    shoot(engine, start, {start.x, start.y + 60.0f, 0.0f}, 1); // Into the floor
    const auto hole = engine.active_decal_count();
    expect(hole == 1u, "round: a shot leaves a hole");
    expect(engine.try_spray_decal(), "round: the player sprays their logo on the floor");
    shoot(engine, start, {start.x + 60.0f, start.y, 0.0f}, 1);
    expect(engine.active_decal_count() == 3u, "round: and shoots again");

    auto& guns = engine.mod_arsenal();
    (void)guns.give_weapon("weapon_awp", true);
    wait(engine, 1.5f);
    physics::MoveCommand scope{};
    scope.alt_fire = true;
    engine.step_frame(scope, kFrame, false);
    wait(engine, 0.1f);
    expect(guns.zoom_fov() > 1.0f && guns.zoom_fov() < 80.0f, "round: the player looks through the scope");

    engine.reset_cs_round_spawn(false);
    wait(engine, 0.02f);
    expect_that(engine.active_decal_count() == 1u, "round: only the logo stays, " + std::to_string(engine.active_decal_count()) + " marks");
    expect(engine.active_spark_count() == 0u, "round: nothing flies around any more");
    expect(guns.zoom_fov() < 1.0f || guns.zoom_fov() > 80.0f, "round: who survived does not start in the scope");
    expect(guns.active_def() != nullptr && guns.active_def()->classname == "weapon_awp", "round: but keeps the rifle");
}

void test_server_counts_the_rounds() {
    using Phase = net::CsNetRoundPhase;
    two_players::Game game("rounds", two_players::chamber_with({two_players::kTwoStarts}), "cstrike");
    auto& server = game.host.engine.net_server();
    expect(server.is_cs_mode(), "server: it plays Counter-Strike");
    game.host.engine.net_client().send_team_select(net::TeamId::Blue);
    game.guest.engine.net_client().send_team_select(net::TeamId::Red);
    const auto agree = [&](two_players::Player& who) {
        const auto& own = who.engine.cs_round().state();
        const auto& told = server.cs_round_state();
        const auto phase = told.phase == Phase::Freeze     ? world::CsRoundPhase::FreezeTime
                           : told.phase == Phase::RoundEnd ? world::CsRoundPhase::RoundEnd
                           : told.bomb_planted             ? world::CsRoundPhase::BombPlanted
                                                           : world::CsRoundPhase::Live;
        const f32 left = told.phase == Phase::Live && told.bomb_planted ? told.bomb_timer_s : told.phase_timer_s;
        return own.phase == phase && own.ct_score == told.ct_wins && own.t_score == told.t_wins && std::abs(own.phase_timer_s - left) < 0.5f;
    };
    int apart = 0, longest = 0;
    f32 jump = 0.0f;
    Vec3 last = game.guest.at();
    const auto play = [&](f32 seconds) {
        game.run(seconds, [&] {
            apart = agree(game.host) && agree(game.guest) ? 0 : apart + 1;
            longest = std::max(longest, apart);
            jump = std::max(jump, math::length(math::sub(game.guest.at(), last)));
            last = game.guest.at();
        });
    };
    play(4.0f); // Until the round has begun
    expect(server.cs_round_state().phase == Phase::Live, "server: the round has begun");
    for (auto* who : {&game.host, &game.guest}) shoot(who->engine, who->at(), {who->at().x, who->at().y + 60.0f, 0.0f}, 1);
    play(0.5f);
    expect(game.host.engine.active_decal_count() > 0u && game.guest.engine.active_decal_count() > 0u, "server: both see bullet holes");
    longest = 0;
    jump = 0.0f;
    server.report_round_won(1u, "Terrorists win!");
    play(4.5f);
    expect(game.host.engine.active_decal_count() > 0u && game.guest.engine.active_decal_count() > 0u, "server: they stay until the next round");
    expect_that(jump < 20.0f, "server: and nobody is put to another place before, " + std::to_string(jump));
    play(1.5f);
    expect(server.cs_round_state().phase == Phase::Freeze, "server: the next round starts");
    expect_that(game.host.engine.active_decal_count() == 0u, "server: clean for the host");
    expect_that(game.guest.engine.active_decal_count() == 0u, "server: and for the guest");
    play(4.0f);
    server.report_bomb_planted({0.0f, 0.0f, 0.0f});
    play(1.0f);
    expect(game.guest.engine.cs_round().is_bomb_planted(), "server: the guest hears of the bomb of a bot");
    server.report_bomb_exploded();
    play(1.0f);
    expect(game.guest.engine.cs_round().state().t_score == 2 && game.host.engine.cs_round().state().t_score == 2, "server: and that it has exploded");
    expect_that(longest <= 30, "server: everybody has the same clock and score, " + std::to_string(longest) + " frames apart");
}

} // namespace

void run_cs_round_tests() {
    test_marks_belong_to_things();
    test_map_starts_again();
    test_new_round_is_clean();
    test_server_counts_the_rounds();
}
