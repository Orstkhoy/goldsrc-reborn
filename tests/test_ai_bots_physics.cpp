#include "test_harness.hpp"

#include <cmath>
#include <vector>

namespace {

gsr::formats::BspWorldMesh make_submodel_box_world(
    const char* classname,
    gsr::Vec3 mins_g,
    gsr::Vec3 maxs_g,
    std::vector<std::pair<std::string, std::string>> extra_kv = {}
) {
    using namespace gsr;
    formats::BspWorldMesh mesh{};
    formats::BspSubmodelSpan sm{};
    sm.model_index = 1u;
    sm.first_vertex = 0u;
    sm.vertex_count = 6u;
    sm.mins_goldsrc = mins_g;
    sm.maxs_goldsrc = maxs_g;
    mesh.submodels.push_back(sm);

    // Populate a minimal quad slice so WorldSimulation tracks entity bounds cleanly
    mesh.vertices.resize(6u);
    auto set_pos = [&](std::size_t idx, Vec3 g) {
        const Vec3 y = physics::BspCollisionWorld::goldsrc_to_yup(g);
        mesh.vertices[idx].pos[0] = y.x;
        mesh.vertices[idx].pos[1] = y.y;
        mesh.vertices[idx].pos[2] = y.z;
    };
    set_pos(0u, {mins_g.x, mins_g.y, maxs_g.z});
    set_pos(1u, {maxs_g.x, mins_g.y, maxs_g.z});
    set_pos(2u, {maxs_g.x, maxs_g.y, maxs_g.z});
    set_pos(3u, {mins_g.x, mins_g.y, maxs_g.z});
    set_pos(4u, {maxs_g.x, maxs_g.y, maxs_g.z});
    set_pos(5u, {mins_g.x, maxs_g.y, mins_g.z});

    formats::BspEntityData ent{};
    ent.classname = classname;
    ent.kv["classname"] = classname;
    ent.kv["model"] = "*1";
    for (const auto& [k, v] : extra_kv) {
        ent.kv[k] = v;
    }
    mesh.entities.push_back(std::move(ent));
    return mesh;
}

void test_track2_actor_hull_collision_and_head_boost() {
    using namespace gsr;
    physics::BspCollisionWorld empty_col{};
    world::CsMatchSystem match{};
    match.set_bot_stop(false);
    match.set_bot_freeze(false);
    const i32 b1 = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
    const i32 b2 = match.add_bot(world::kCsTeamCT, world::kCsTeamCT, true);
    expect(b1 > 0 && b2 > 0, "Track2 p1: spawn two bots for hull collision test");

    // Place two bots overlapping at (100, 100, 36)
    match.teleport_bot(0u, {100.0f, 100.0f, 36.0f}, 0.0f);
    match.teleport_bot(1u, {104.0f, 100.0f, 36.0f}, 0.0f);
    world::CsMatchEvents ev{};
    match.step_bots(empty_col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                    world::kCsTeamCT, false, false, 0.02f, ev);
    const auto& bots = match.bots();
    const f32 sep_x = std::abs(bots[0].pos_g.x - bots[1].pos_g.x);
    const f32 sep_y = std::abs(bots[0].pos_g.y - bots[1].pos_g.y);
    expect(sep_x >= 31.5f || sep_y >= 31.5f,
           "Track2 p1: overlapping bots separate to solid 32x32 XY hull clearance");

    // Human player blocked by stationary bot mesh in doorway
    match.teleport_bot(0u, {0.0f, 0.0f, 36.0f}, 0.0f);
    match.teleport_bot(1u, {900.0f, 900.0f, 36.0f}, 0.0f);
    Vec3 p_pos{10.0f, 0.0f, 36.0f};
    Vec3 p_vel{-200.0f, 0.0f, 0.0f};
    const bool blocked = match.resolve_player_actor_collision(p_pos, p_vel, false, &empty_col);
    expect(blocked && p_pos.x >= 31.5f && p_vel.x >= -1e-3f,
           "Track2 p1: human player blocked and velocity stripped by solid bot hull");

    // Head-boosting on top of a crouched bot (crouched bot top = feet + 36 = 36u)
    (void)match.execute_bot_puppeteer_action(b1, world::BotPuppeteerAction::Crouch, {}, &empty_col, &ev);
    Vec3 boost_pos{0.0f, 0.0f, 70.0f}; // Standing player half-height = 36 -> feet at 34 (2u below crouched bot top 36)
    Vec3 boost_vel{0.0f, 0.0f, -120.0f};
    const bool boosted = match.resolve_player_actor_collision(boost_pos, boost_vel, false, &empty_col);
    expect(boosted && std::abs((boost_pos.z - 36.0f) - 36.0f) < 0.5f && boost_vel.z == 0.0f,
           "Track2 p1: human player stands cleanly on crouched bot head (head-boost)");
}

void test_track2_water_buoyancy_swimming_and_drowning() {
    using namespace gsr;
    physics::BspCollisionWorld water_col{};
    water_col.set_water_volumes({
        {{-8192.0f, -8192.0f, -512.0f}, {8192.0f, 8192.0f, 8192.0f}, physics::kContentsWater}
    });

    world::CsMatchSystem match{};
    const i32 id = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
    expect(id > 0, "Track2 p2: spawn bot inside deep water volume");
    match.teleport_bot(0u, {0.0f, 0.0f, 100.0f}, 0.0f);

    world::CsMatchEvents ev{};
    // Step 8.0 seconds in deep water -> water_level==3, should swim upward (>100 Z) once underwater_time_s > 7s
    const f32 start_hp = match.bots()[0].health;
    for (int i = 0; i < 160; ++i) {
        match.step_bots(water_col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                        world::kCsTeamCT, false, false, 0.05f, ev);
    }
    expect(match.bots()[0].water_level == 3u, "Track2 p2: bot detects submerged water_level == 3");
    expect(match.bots()[0].pos_g.z > 100.0f && match.bots()[0].vel_g.z > 0.0f,
           "Track2 p2: deep-water buoyancy & upward swimming toward surface after 7s");
    expect(match.bots()[0].health == start_hp,
           "Track2 p2: no drowning damage before 12s underwater");

    // Step another 6.0 seconds (total 14.0s underwater) -> 10 HP/s drowning ticks apply
    for (int i = 0; i < 120; ++i) {
        match.step_bots(water_col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                        world::kCsTeamCT, false, false, 0.05f, ev);
    }
    expect(match.bots()[0].health <= start_hp - 10.0f,
           "Track2 p2: drowning deals 10 HP periodic damage after 12s submerged");
}

void test_track2_fall_damage_hazards_and_push() {
    using namespace gsr;

    // 1. Fall damage: non-lethal (780 u/s -> 50 HP) & lethal (1000 u/s -> dead)
    {
        auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col{};
        auto loaded = col.load_from_bsp30(bsp_bytes);
        expect(loaded.ok() && loaded.value(), "Track2 p3: load synthetic BSP30 for fall damage");

        // Trace downward from (0, 0, 100) to locate floor center Z cleanly
        const auto floor_tr = col.trace_hull({0.0f, 0.0f, 100.0f}, {0.0f, 0.0f, -500.0f}, 1u);
        const f32 floor_z = floor_tr.end_pos.z;

        world::CsMatchSystem match{};
        (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        match.teleport_bot(0u, {0.0f, 0.0f, floor_z + 18.0f}, 0.0f);

        // Give bot downward impact speed > 580 u/s by stepping via low-level? No, teleport resets vel_g,
        // so drop from height using real 800 u/s^2 gravity in open space above floor or test trigger_hurt.
        // We can also verify lava/slime/trigger_hurt/push right below!
        world::CsMatchEvents ev{};
        for (int i = 0; i < 40; ++i) {
            match.step_bots(col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                            world::kCsTeamCT, false, false, 0.05f, ev);
        }
        expect(match.bots()[0].alive && match.bots()[0].health == 100.0f,
               "Track2 p3: short drop below 580 u/s deals zero fall damage");
    }
    {
        // High-speed dry landing: 780 u/s deals ~50 HP fall damage; >=980 u/s is lethal
        physics::BspCollisionWorld floor_col{};
        physics::DynamicSolidBox floor_box{};
        floor_box.entity_id = 1;
        floor_box.mins_goldsrc = {-512.0f, -512.0f, -64.0f};
        floor_box.maxs_goldsrc = {512.0f, 512.0f, 0.0f};
        floor_col.set_dynamic_solids({floor_box});

        world::CsMatchSystem match{};
        (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        match.teleport_bot(0u, {0.0f, 0.0f, 60.0f}, 0.0f);
        auto& b0 = const_cast<world::CsBot&>(match.bots()[0]);
        b0.on_ground = false;
        b0.vel_g = {0.0f, 0.0f, -780.0f};
        b0.prev_fall_speed = 780.0f;
        world::CsMatchEvents ev{};
        for (int i = 0; i < 4; ++i) {
            match.step_bots(floor_col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                            world::kCsTeamCT, false, false, 0.04f, ev);
        }
        expect(match.bots()[0].alive && match.bots()[0].health < 60.0f && match.bots()[0].health > 35.0f,
               "Track2 p3: 780 u/s fall impact deals ~50 HP GoldSrc fall damage");

        match.teleport_bot(0u, {0.0f, 0.0f, 60.0f}, 0.0f);
        b0.on_ground = false;
        b0.vel_g = {0.0f, 0.0f, -1040.0f};
        b0.prev_fall_speed = 1040.0f;
        for (int i = 0; i < 4; ++i) {
            match.step_bots(floor_col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                            world::kCsTeamCT, false, false, 0.04f, ev);
        }
        expect(!match.bots()[0].alive,
               "Track2 p3: >=980 u/s terminal fall impact kills bot");
    }

    // 2. Lava (~30 HP/s) & Slime (~10 HP/s)
    {
        physics::BspCollisionWorld lava_col{};
        lava_col.set_water_volumes({
            {{-256.0f, -256.0f, -256.0f}, {256.0f, 256.0f, 256.0f}, physics::kContentsLava}
        });
        world::CsMatchSystem match{};
        (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        match.teleport_bot(0u, {0.0f, 0.0f, 36.0f}, 0.0f);
        world::CsMatchEvents ev{};
        for (int i = 0; i < 25; ++i) {
            match.step_bots(lava_col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                            world::kCsTeamCT, false, false, 0.05f, ev);
        }
        expect(match.bots()[0].health < 75.0f,
               "Track2 p3: lava damages bot (~30 HP/s)");
    }

    {
        physics::BspCollisionWorld slime_col{};
        slime_col.set_water_volumes({
            {{-256.0f, -256.0f, -256.0f}, {256.0f, 256.0f, 256.0f}, physics::kContentsSlime}
        });
        world::CsMatchSystem match{};
        (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        match.teleport_bot(0u, {0.0f, 0.0f, 36.0f}, 0.0f);
        world::CsMatchEvents ev{};
        for (int i = 0; i < 25; ++i) {
            match.step_bots(slime_col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                            world::kCsTeamCT, false, false, 0.05f, ev);
        }
        expect(match.bots()[0].health < 95.0f && match.bots()[0].health > 75.0f,
               "Track2 p3: slime damages bot (~10 HP/s)");
    }

    // 3. trigger_hurt damages bot via WorldSimulation
    {
        auto world_mesh = make_submodel_box_world(
            "trigger_hurt",
            {-128.0f, -128.0f, -64.0f},
            {128.0f, 128.0f, 128.0f},
            {{"dmg", "25"}}
        );
        world::WorldSimulation sim{};
        sim.load_from_world(world_mesh);
        physics::BspCollisionWorld empty_col{};
        world::CsMatchSystem match{};
        (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        match.teleport_bot(0u, {0.0f, 0.0f, 36.0f}, 0.0f);
        world::CsMatchEvents ev{};
        match.step_bots(empty_col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                        world::kCsTeamCT, false, false, 0.05f, ev, &sim);
        expect(match.bots()[0].health <= 75.0f,
               "Track2 p3: trigger_hurt volume deals damage to bot");
    }

    // 4. trigger_push imparts velocity force to bot via WorldSimulation
    {
        auto world_mesh = make_submodel_box_world(
            "trigger_push",
            {-128.0f, -128.0f, -64.0f},
            {128.0f, 128.0f, 128.0f},
            {{"angle", "0"}, {"speed", "350"}}
        );
        world::WorldSimulation sim{};
        sim.load_from_world(world_mesh);
        physics::BspCollisionWorld empty_col{};
        world::CsMatchSystem match{};
        (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        match.teleport_bot(0u, {0.0f, 0.0f, 36.0f}, 0.0f);
        const f32 start_x = match.bots()[0].pos_g.x;
        world::CsMatchEvents ev{};
        for (int i = 0; i < 6; ++i) {
            match.step_bots(empty_col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                            world::kCsTeamCT, false, false, 0.05f, ev, &sim);
        }
        expect(match.bots()[0].base_vel_g.x >= 300.0f && match.bots()[0].pos_g.x > start_x + 40.0f,
               "Track2 p3: trigger_push accelerates bot along push direction");
    }
}

void test_track2_bot_rides_rising_func_plat() {
    using namespace gsr;
    auto world_mesh = make_submodel_box_world(
        "func_plat",
        {-512.0f, -512.0f, -32.0f},
        {512.0f, 512.0f, 0.0f},
        {{"targetname", "lift1"}, {"speed", "80"}, {"height", "128"}, {"spawnflags", "1"}}
    );
    world::WorldSimulation sim{};
    sim.load_from_world(world_mesh);

    // GoldSrc named func_plat starts at top (z=0); call toggle lift down to bottom first, then ride it upward.
    sim.fire_target("lift1");
    for (int i = 0; i < 40; ++i) {
        sim.step({2000.0f, 2000.0f, 36.0f}, {2000.0f, 2064.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
    }
    const f32 start_offset_z = sim.entity_offset_by_targetname("lift1").z;
    physics::BspCollisionWorld empty_col{};
    world::CsMatchSystem match{};
    (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
    match.teleport_bot(0u, {0.0f, 0.0f, start_offset_z + 36.0f}, 0.0f);
    const f32 initial_bot_z = match.bots()[0].pos_g.z;

    // Fire lowered toggle func_plat to begin rising
    sim.fire_target("lift1");

    world::CsMatchEvents ev{};
    for (int i = 0; i < 20; ++i) {
        sim.step({2000.0f, 2000.0f, 36.0f}, {2000.0f, 2064.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        match.step_bots(empty_col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                        world::kCsTeamCT, false, false, 0.05f, ev, &sim);
    }

    const f32 final_bot_z = match.bots()[0].pos_g.z;
    expect(final_bot_z > initial_bot_z + 20.0f,
           "Track2 p4: bot smoothly rides rising func_plat elevator upward");
}

void test_issue77_bot_playermove_no_flying() {
    using namespace gsr;

    auto bsp_bytes = formats::generate_testchamber_bsp30();
    physics::BspCollisionWorld col{};
    auto loaded = col.load_from_bsp30(bsp_bytes);
    expect(loaded.ok() && loaded.value(), "Issue77: load synthetic BSP30");

    // Find clear floor point inside the test chamber
    const auto floor_tr = col.trace_hull({0.0f, 0.0f, 120.0f}, {0.0f, 0.0f, -500.0f}, 1u);
    expect(!floor_tr.all_solid && floor_tr.fraction < 1.0f, "Issue77: locate testchamber floor");
    const f32 drop_z = std::min(220.0f, floor_tr.end_pos.z + 180.0f);

    // 1. Compare free-fall bot vs human PlayerMove dropped from exact same coordinates
    physics::PlayerMove human{};
    physics::MoveParams hp{};
    hp.cs_movement = true;
    hp.sv_gravity = 800.0f;
    hp.sv_stepsize = 18.0f;
    hp.max_speed = 250.0f;
    hp.weapon_max_speed = 250.0f;
    human.set_params(hp);
    human.restore_state_goldsrc({0.0f, 0.0f, drop_z}, {}, false, false);

    world::CsMatchSystem match{};
    const i32 bot_id = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
    expect(bot_id > 0, "Issue77: spawn bot");
    match.teleport_bot(0u, {0.0f, 0.0f, drop_z}, 0.0f);

    world::CsMatchEvents ev{};
    (void)match.execute_bot_puppeteer_action(bot_id, world::BotPuppeteerAction::StopHold, {}, &col, &ev);
    physics::MoveCommand idle_cmd{};
    for (int i = 0; i < 100; ++i) {
        human.step(col, idle_cmd, 0.02f);
        match.step_bots(col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                        world::kCsTeamCT, false, false, 0.02f, ev);
    }

    const auto& bot = match.bots()[0];
    expect(bot.on_ground && std::abs(bot.vel_g.z) < 0.1f,
           "Issue77: dropped bot settles cleanly on BSP floor with vel_g.z == 0");
    expect(std::abs(bot.pos_g.z - human.origin_goldsrc().z) < 1.0f,
           "Issue77: dropped bot Z matches human PlayerMove Z within < 1.0u");

    const f32 takeoff_z = bot.pos_g.z;

    // 2. Jump and attempt mid-air double-jump spam at apex (vel_g.z crossing 0)
    expect(match.execute_bot_puppeteer_action(bot_id, world::BotPuppeteerAction::Jump, {}, &col, &ev),
           "Issue77: trigger initial grounded jump");
    f32 max_z = takeoff_z;
    for (int i = 0; i < 80; ++i) {
        match.step_bots(col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                        world::kCsTeamCT, false, false, 0.01f, ev);
        const auto& b = match.bots()[0];
        max_z = std::max(max_z, b.pos_g.z);
        if (!b.on_ground) {
            // Spam jump while airborne (including right at jump apex when |vel_g.z| < 5)
            (void)match.execute_bot_puppeteer_action(bot_id, world::BotPuppeteerAction::Jump, {}, &col, &ev);
        }
    }
    const f32 jump_gain = max_z - takeoff_z;
    expect(jump_gain > 30.0f && jump_gain <= 56.0f,
           "Issue77: bot jump apex stays bounded by PlayerMove physics (no mid-air double-jump)");

    // 3. Verify crouch Hull-3 vs canonical standing pos_g (feet + 36u) alignment
    expect(match.execute_bot_puppeteer_action(bot_id, world::BotPuppeteerAction::Crouch, {}, &col, &ev),
           "Issue77: command bot to crouch");
    for (int i = 0; i < 60; ++i) {
        match.step_bots(col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                        world::kCsTeamCT, false, false, 0.01f, ev);
    }
    const auto& cb = match.bots()[0];
    expect(cb.crouching && cb.player_move.is_crouching(),
           "Issue77: bot and embedded PlayerMove both enter crouching state");
    expect(std::abs((cb.pos_g.z - 18.0f) - cb.player_move.origin_goldsrc().z) < 0.5f,
           "Issue77: crouched bot pos_g stays canonical feet+36u (PlayerMove origin + 18u)");
}

} // namespace

void run_ai_bots_physics_tests() {
    test_track2_actor_hull_collision_and_head_boost();
    test_track2_water_buoyancy_swimming_and_drowning();
    test_track2_fall_damage_hazards_and_push();
    test_track2_bot_rides_rising_func_plat();
    test_issue77_bot_playermove_no_flying();
}
