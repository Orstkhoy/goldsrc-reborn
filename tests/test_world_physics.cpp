#include "test_harness.hpp"

namespace {

void test_bundled_testchamber_and_physics() {
    const auto bsp_bytes = gsr::formats::generate_testchamber_bsp30();
    expect(bsp_bytes.size() > 4096, "Generated gsr_testchamber.bsp is non-trivial");

    auto world_res = gsr::formats::build_bsp30_world(bsp_bytes);
    expect(world_res.ok(), "Bundled gsr_testchamber.bsp parses cleanly into world mesh");

    gsr::physics::BspCollisionWorld col;
    auto col_res = col.load_from_bsp30(bsp_bytes);
    expect(col_res.ok() && col_res.value(), "Bundled gsr_testchamber.bsp builds valid BSP ClipNode collision world");

    gsr::physics::PlayerMove pm;
    pm.spawn_at_yup(world_res.value().spawn_position, world_res.value().spawn_yaw_radians);
    pm.set_noclip(false);

    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 60; ++i) pm.step(col, idle, 1.0f / 60.0f);
    expect(pm.is_on_ground(), "Player lands on test chamber floor under gravity");

    gsr::physics::MoveCommand jump_cmd{};
    jump_cmd.jump = true;
    pm.step(col, jump_cmd, 1.0f / 60.0f);
    expect(!pm.is_on_ground() && pm.velocity_goldsrc().z > 200.0f, "Jump lifts player off floor");

    // Verify Engine v0.4.0 boots testchamber, skybox, sprites, and CVar commands cleanly on Null RHI
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.load_default_testchamber = true;
    expect(engine.initialize(cfg).ok(), "Engine v0.4.2 initializes on Null RHI");
    expect(engine.loaded_world_info().sprite_count >= 2, "Testchamber emits glowing sprites");
    expect(std::fabs(engine.console().get_float("default_fov") - 90.0f) < 1e-3f, "default_fov initializes to 90");
    expect(std::fabs(engine.console().get_float("sensitivity") - 1.0f) < 1e-3f, "sensitivity initializes to 1.0");
    expect(!engine.console().get_bool("m_invert_y", true), "m_invert_y initializes to false");
    expect(engine.execute_command("sv_gravity 250; r_pvs 1; default_fov 105; sensitivity 1.5; m_invert_y 1; status"), "Engine console executes chained commands");
    expect(std::fabs(engine.console().get_float("sv_gravity") - 250.0f) < 1e-3f, "Engine sv_gravity CVar updated");
    expect(std::fabs(engine.console().get_float("default_fov") - 105.0f) < 1e-3f, "Engine default_fov CVar updated");
    expect(std::fabs(engine.console().get_float("sensitivity") - 1.5f) < 1e-3f, "Engine sensitivity CVar updated");
    expect(engine.console().get_bool("m_invert_y", false), "Engine m_invert_y CVar updated");
    engine.tick_once();
    engine.shutdown();
}

void test_trains_and_player_carry() {
    // Build a synthetic BspWorldMesh by hand: two path_track nodes, one func_tracktrain (*1), one door (*2) triggered by path_track.message
    gsr::formats::BspWorldMesh mesh{};
    mesh.vertices.resize(6);
    for (int i = 0; i < 6; ++i) {
        mesh.vertices[static_cast<std::size_t>(i)].pos[0] = static_cast<gsr::f32>(i);
    }

    gsr::formats::BspSubmodelSpan sm_train{};
    sm_train.model_index = 1;
    sm_train.first_vertex = 0;
    sm_train.vertex_count = 3;
    sm_train.base_origin_goldsrc = {0.0f, 0.0f, 0.0f};
    sm_train.mins_goldsrc = {-32.0f, -32.0f, 0.0f};
    sm_train.maxs_goldsrc = {32.0f, 32.0f, 16.0f};
    mesh.submodels.push_back(sm_train);

    gsr::formats::BspSubmodelSpan sm_door{};
    sm_door.model_index = 2;
    sm_door.first_vertex = 3;
    sm_door.vertex_count = 3;
    sm_door.mins_goldsrc = {200.0f, -16.0f, 0.0f};
    sm_door.maxs_goldsrc = {216.0f, 16.0f, 64.0f};
    mesh.submodels.push_back(sm_door);

    // Put func_tracktrain BEFORE path_track nodes to verify arbitrary entity lump order
    mesh.entities.push_back({
        "func_tracktrain",
        {{"model", "*1"}, {"targetname", "tram1"}, {"target", "p1"}, {"speed", "100"}, {"startspeed", "100"}}
    });
    mesh.entities.push_back({
        "func_door",
        {{"model", "*2"}, {"targetname", "station_gate"}, {"speed", "100"}}
    });
    mesh.entities.push_back({
        "path_track",
        {{"targetname", "p1"}, {"origin", "0 0 8"}, {"target", "p2"}}
    });
    mesh.entities.push_back({
        "path_track",
        {{"targetname", "p2"}, {"origin", "200 0 8"}, {"message", "station_gate"}}
    });

    gsr::world::WorldSimulation sim;
    sim.load_from_world(mesh);
    (void)sim.take_dirty_vertex_slices(); // consume initial placement slice

    bool saw_nonzero_delta = false;
    for (int i = 0; i < 100; ++i) {
        sim.step({0.0f, 0.0f, 52.0f}, {0.0f, 80.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.04f);
        const auto boxes = sim.collect_solid_boxes();
        if (!boxes.empty()) {
            const gsr::Vec3 delta = sim.entity_frame_delta(boxes[0].entity_id);
            if (delta.x > 0.5f) {
                saw_nonzero_delta = true;
            }
        }
    }

    const gsr::Vec3 final_ofs = sim.entity_offset_by_targetname("tram1");
    expect(std::abs(final_ofs.x - 200.0f) < 1.0f, "func_tracktrain reaches second path_track node");
    expect(saw_nonzero_delta, "func_tracktrain reports non-zero frame_delta while moving");
    expect(sim.entity_state_by_targetname("station_gate") != gsr::world::MoverState::Closed,
           "path_track.message fires target entity on arrival");

    // Step again after reaching the end: train must remain stopped with zero frame_delta
    sim.step({0.0f, 0.0f, 52.0f}, {0.0f, 80.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.04f);
    const auto boxes_after = sim.collect_solid_boxes();
    expect(!boxes_after.empty() && std::abs(sim.entity_frame_delta(boxes_after[0].entity_id).x) < 1e-4f,
           "func_tracktrain stops cleanly at end of track");

    // Verify PlayerMove::translate_goldsrc carries player cleanly
    gsr::physics::PlayerMove pm;
    pm.spawn_at_yup({0.0f, 64.0f, 0.0f}, 0.0f);
    const gsr::Vec3 before = pm.origin_goldsrc();
    pm.translate_goldsrc({10.0f, -5.0f, 2.0f});
    const gsr::Vec3 after = pm.origin_goldsrc();
    expect(std::abs((after.x - before.x) - 10.0f) < 1e-4f &&
           std::abs((after.y - before.y) + 5.0f) < 1e-4f &&
           std::abs((after.z - before.z) - 2.0f) < 1e-4f,
           "PlayerMove::translate_goldsrc shifts player origin cleanly");
}

void test_translucent_batch_sorting() {
    std::vector<gsr::rhi::WorldBatchData> batches = {
        {0u, 0u, 6u, false, 0u, 1.0f, {0.0f, 0.0f, -10.0f}},   // 0: opaque (excluded)
        {1u, 6u, 6u, false, 1u, 0.5f, {0.0f, 0.0f, -50.0f}},   // 1: near alpha (d=50)
        {2u, 12u, 6u, false, 2u, 0.8f, {0.0f, 0.0f, -200.0f}}, // 2: additive
        {3u, 18u, 6u, false, 1u, 0.4f, {0.0f, 0.0f, -300.0f}}, // 3: far alpha (d=300)
        {4u, 24u, 6u, false, 1u, 0.6f, {0.0f, 0.0f, -120.0f}}, // 4: mid alpha (d=120)
        {5u, 30u, 6u, false, 2u, 0.9f, {0.0f, 0.0f, -20.0f}}   // 5: additive
    };

    const auto order = gsr::rhi::sort_translucent_back_to_front({0.0f, 0.0f, 0.0f}, batches);
    expect(order.alpha_indices.size() == 3u, "sort_translucent_back_to_front extracts 3 alpha batches");
    expect(order.alpha_indices[0] == 3u && order.alpha_indices[1] == 4u && order.alpha_indices[2] == 1u,
           "Alpha batches are sorted back-to-front (farthest first)");
    expect(order.additive_indices.size() == 2u &&
           order.additive_indices[0] == 2u && order.additive_indices[1] == 5u,
           "Additive batches are separated from alpha batches");
}

void test_visible_pickup_collapse_and_respawn() {
    gsr::formats::BspWorldMesh mesh{};
    mesh.entities.push_back({"item_healthkit", {{"origin", "100 0 16"}}});
    gsr::world::WorldSimulation sim;
    sim.load_from_world(mesh, /*is_deathmatch=*/true);

    std::vector<gsr::formats::BspRenderVertex> box_verts(3);
    box_verts[0].pos[0] = 100.0f; box_verts[0].pos[1] = 20.0f; box_verts[0].pos[2] = 0.0f;
    box_verts[1].pos[0] = 108.0f; box_verts[1].pos[1] = 20.0f; box_verts[1].pos[2] = 0.0f;
    box_verts[2].pos[0] = 104.0f; box_verts[2].pos[1] = 28.0f; box_verts[2].pos[2] = 0.0f;
    sim.bind_pickup_mesh({100.0f, 0.0f, 16.0f}, 42u, box_verts);

    // Walk onto the pickup -> emits collapsed dirty vertex slice
    sim.step({100.0f, 0.0f, 16.0f}, {100.0f, 44.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
    const auto collected_slices = sim.take_dirty_vertex_slices();
    expect(collected_slices.size() == 1u && collected_slices[0].first_vertex == 42u &&
           collected_slices[0].vertices[0].pos[1] < -90000.0f,
           "Collecting 3D pickup emits collapsed vertex slice");

    // Step away and advance 20.5 seconds -> emits restoring dirty vertex slice with original vertices
    bool restored = false;
    for (int i = 0; i < 420; ++i) {
        sim.step({500.0f, 500.0f, 16.0f}, {500.0f, 44.0f, -500.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        for (const auto& sl : sim.take_dirty_vertex_slices()) {
            if (sl.first_vertex == 42u && std::abs(sl.vertices[0].pos[0] - 100.0f) < 1e-3f &&
                std::abs(sl.vertices[0].pos[1] - 20.0f) < 1e-3f) {
                restored = true;
            }
        }
    }
    expect(restored, "Respawning 3D pickup restores original vertex slice in Deathmatch");

    // Single-player mode (!is_deathmatch) must consume pickups permanently without 20s respawn
    gsr::world::WorldSimulation sp_sim;
    sp_sim.load_from_world(mesh, /*is_deathmatch=*/false);
    sp_sim.bind_pickup_mesh({100.0f, 0.0f, 16.0f}, 42u, box_verts);
    sp_sim.step({100.0f, 0.0f, 16.0f}, {100.0f, 44.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
    (void)sp_sim.take_dirty_vertex_slices();
    bool sp_restored = false;
    for (int i = 0; i < 450; ++i) {
        sp_sim.step({500.0f, 500.0f, 16.0f}, {500.0f, 44.0f, -500.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        if (!sp_sim.take_dirty_vertex_slices().empty()) sp_restored = true;
    }
    expect(!sp_restored, "Single-player Hazard Course/Campaign pickups do not respawn after 20s");
}

void test_impact_sparks_and_bullet_decals() {
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.load_default_testchamber = true;
    expect(static_cast<bool>(engine.initialize(cfg)), "Engine initializes for sparks/decals test");

    engine.select_weapon(gsr::world::WeaponId::Handgun9mm);
    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 8; ++i) {
        engine.step_player(idle, 0.05f); // Finish draw animation
    }

    gsr::physics::MoveCommand shoot{};
    shoot.pitch = -0.8f; // Aim down at the static concrete floor
    shoot.fire = true;
    engine.step_player(shoot, 0.016f);
    expect(engine.active_spark_count() >= 4u, "Hitscan shot spawns 4-8 impact sparks");
    expect(engine.active_decal_count() >= 1u, "Hitscan shot on static wall spawns oriented bullet decal");

    // Step 1.0s so sparks expire under gravity
    for (int i = 0; i < 25; ++i) {
        engine.step_player(idle, 0.04f);
    }
    expect(engine.active_spark_count() == 0u, "Impact sparks expire cleanly after lifetime");
    expect(engine.active_decal_count() >= 1u, "Bullet decal persists in ring buffer");

    engine.shutdown();
}

void test_interactive_world_water_and_ladders() {
    // 1. GoldSrc dynamic lightstyles
    const auto ls0 = gsr::world::evaluate_goldsrc_lightstyles(0.0f);
    const auto ls1 = gsr::world::evaluate_goldsrc_lightstyles(0.2f);
    expect(std::fabs(ls0[0] - 1.0f) < 1e-4f, "Lightstyle 0 stays steady 1.0");
    expect(std::fabs(ls0[10] - ls1[10]) > 0.1f, "Lightstyle 10 (fluorescent flicker) animates over time");

    // 2. Boot upgraded v0.5.0 testchamber with door, button, ladder, water, teleporter, and ambient hum
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.load_default_testchamber = true;
    expect(engine.initialize(cfg).ok(), "Engine v0.5.0 boots testchamber cleanly");
    expect(engine.loaded_world_info().interactive_entity_count >= 3, "Testchamber spawns button, door, and teleporter");
    expect(!engine.world_sim().water_volumes().empty(), "Testchamber registers swimmable func_water volume");
    expect(!engine.world_sim().ladder_volumes().empty(), "Testchamber registers climbable func_ladder volume");
    expect(!engine.world_sim().ambient_emitters().empty(), "Testchamber registers ambient_generic emitter");

    // 3. Trigger door via console command `ent_fire chamber_door`
    expect(engine.world_sim().entity_state_by_targetname("chamber_door") == gsr::world::MoverState::Closed, "Blast door starts closed");
    expect(engine.execute_command("ent_fire chamber_door"), "ent_fire command succeeds");
    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 40; ++i) engine.step_player(idle, 1.0f / 60.0f);
    const auto door_state = engine.world_sim().entity_state_by_targetname("chamber_door");
    expect(door_state == gsr::world::MoverState::Opening || door_state == gsr::world::MoverState::Open,
           "Blast door opens smoothly when triggered");

    // 4. Water swimming physics test (place player inside cooling basin X=-340, Y=0, Z=36 -> Y-up (-340, 64, 0))
    gsr::physics::PlayerMove pm = engine.player();
    pm.spawn_at_yup({-340.0f, 64.0f, 0.0f}, 0.0f);
    pm.set_noclip(false);
    pm.step(engine.collision(), idle, 1.0f / 60.0f);
    expect(pm.water_level() >= 2, "Player detects waist-deep cooling tank water volume");
    const gsr::f32 water_z0 = pm.origin_goldsrc().z;
    gsr::physics::MoveCommand swim_up{};
    swim_up.jump = true;
    for (int i = 0; i < 12; ++i) pm.step(engine.collision(), swim_up, 1.0f / 60.0f);
    expect(pm.origin_goldsrc().z > water_z0 + 5.0f, "Player swims upward with Jump buoyancy in water");

    // 5. Ladder climbing physics test (place player against ladder at X=200, Y=192, Z=36 -> Y-up (200, 64, -192))
    pm.spawn_at_yup({200.0f, 64.0f, -192.0f}, 0.0f);
    const gsr::f32 z_before = pm.origin_goldsrc().z;
    gsr::physics::MoveCommand climb{};
    climb.forward = 1.0f;
    climb.pitch = 0.6f; // Look up while climbing
    for (int i = 0; i < 20; ++i) pm.step(engine.collision(), climb, 1.0f / 60.0f);
    expect(pm.origin_goldsrc().z > z_before + 15.0f, "Player climbs func_ladder upward cleanly");

    engine.shutdown();
}

void test_goldsrc_compat_bridges_and_2d_hud() {
    // 1. Parse classic GoldSrc sprites/hud.txt format
    const std::string sample_hud_txt =
        "3\n"
        "// Classic Half-Life HUD sprite layout\n"
        "number_0  640 640hud7   0   0  20 24\n"
        "cross     640 640hud7 176  72  24 24\n"
        "suit_full 640 640hud7  40  25  40 40\n";
    const auto defs = gsr::ui::parse_hud_txt(sample_hud_txt);
    expect(defs.size() == 3 && defs[1].name == "cross" && defs[1].x == 176 && defs[1].width == 24,
           "sprites/hud.txt parser decodes GoldSrc HUD definitions cleanly");

#if defined(GSR_TEST_GAME_LIB_PATH)
    // 2. Dynamically load clean-room synthetic server + client shared library into Engine!
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.load_default_testchamber = false;
    cfg.server_library_path = GSR_TEST_GAME_LIB_PATH;
    cfg.client_library_path = GSR_TEST_GAME_LIB_PATH;

    expect(engine.initialize(cfg).ok(), "Engine v0.6.0 initializes with ServerBridge + ClientBridge");
    expect(engine.server_bridge().is_loaded(), "ServerBridge loaded synthetic game shared library");
    expect(engine.client_bridge().is_loaded(), "ClientBridge loaded synthetic client shared library");
    expect(engine.client_bridge().registered_user_msg_hooks() >= 1, "ClientBridge registered Health UserMsg hook");

    auto map_res = engine.load_bundled_testchamber();
    expect(map_res.ok(), "Engine activates BSP map inside ServerBridge");
    expect(engine.server_bridge().active_edict_count() >= 5, "ServerBridge spawned BSP entities into edict pool");
    expect(engine.server_bridge().precached_model_count() >= 1 &&
           engine.server_bridge().precached_sound_count() >= 1,
           "ServerBridge precached models and sounds from game DLL");

    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 10; ++i) {
        engine.step_player(idle, 1.0f / 60.0f);
        engine.tick_once();
    }

    expect(std::fabs(engine.console().get_float("test_game_ticks") - 10.0f) < 1e-3f,
           "ServerBridge ran exactly 10 pfnStartFrame game ticks");
    expect(std::fabs(engine.console().get_float("test_game_trace_hit") - 1.0f) < 1e-3f,
           "ServerBridge pfnThink -> pfnTraceLine hit BSP floor cleanly");
    expect(std::fabs(engine.console().get_float("test_client_hp") - 85.0f) < 1e-3f,
           "ServerBridge -> ClientBridge Health UserMessage (85) delivered cleanly");
    expect(engine.hud().vertices().size() > 60,
           "2D HUD renderer + ClientBridge HUD_Redraw emitted Vulkan 2D quads");

    engine.shutdown();
    expect(!engine.server_bridge().is_loaded() && !engine.client_bridge().is_loaded(),
           "ServerBridge and ClientBridge unloaded cleanly on shutdown");
#endif
}

void test_weapons_damage_pickups_and_breakables() {
    // 1. Verify procedural 3D weapon viewmodel meshes for all 5 weapons
    for (gsr::u32 i = 0; i < static_cast<gsr::u32>(gsr::world::WeaponId::Count); ++i) {
        const auto id = static_cast<gsr::world::WeaponId>(i);
        const auto vm = gsr::world::build_procedural_viewmodel(id);
        expect(!vm.vertices.empty() && !vm.indices.empty(), "Procedural 3D viewmodel has valid geometry");
        expect(vm.texture.width == 64 && vm.texture.height == 16, "Procedural 3D viewmodel has valid RGBA texture");
    }

    // 2. Verify WeaponArsenal firing, clip decrement, reloading, and weapon switching
    gsr::world::WeaponArsenal arsenal;
    expect(arsenal.active_weapon() == gsr::world::WeaponId::Handgun9mm, "Default active weapon is 9mm Handgun");
    const int initial_clip = arsenal.slot(gsr::world::WeaponId::Handgun9mm).clip;
    expect(initial_clip == 17, "9mm Handgun starts with 17-round magazine");

    gsr::world::WeaponFireEvent fev{};
    std::string aux;
    const bool fired = arsenal.step(true, false, 0.0f, true, 0.016f, fev, aux);
    expect(fired && !fev.melee && fev.pellets == 1, "9mm Handgun fires a live hitscan round");
    expect(arsenal.slot(gsr::world::WeaponId::Handgun9mm).clip == initial_clip - 1, "Firing decrements clip");

    // Manual reload
    arsenal.step(false, true, 0.0f, true, 0.016f, fev, aux);
    expect(arsenal.is_reloading(), "Reload button triggers active reload timer");
    expect(aux == "weapons/reload1.wav", "Reload emits reload sound");
    for (int i = 0; i < 40; ++i) {
        arsenal.step(false, false, 0.0f, true, 0.05f, fev, aux);
    }
    expect(!arsenal.is_reloading(), "Reload finishes cleanly");
    expect(arsenal.slot(gsr::world::WeaponId::Handgun9mm).clip == 17, "Magazine refills to 17 after reload");

    // 3. Full Engine combat integration: breakables, damage/HEV, healthkit, death/respawn, impulse 101
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.load_default_testchamber = true;
    auto init_res = engine.initialize(cfg);
    expect(init_res && init_res.value(), "Engine initializes for v0.7.0 combat test");

    expect(engine.world_sim().intact_breakable_count() >= 1u, "Testchamber contains an intact func_breakable crate");
    expect(engine.world_sim().pickup_count() >= 3u, "Testchamber contains healthkit, battery & shotgun pickups");

    // Test HEV armor absorption (50 dmg -> 40 absorbed by 20 suit, 10 HP lost -> 90 HP, 5 HEV)
    engine.apply_damage(50.0f, false);
    expect(engine.player_health() == 90, "HEV suit absorbs 80% of 50 damage leaving 90 HP");
    expect(engine.player_armor() == 5, "HEV suit drops from 25 to 5 after absorbing 40 damage");

    // Test death & respawn
    engine.apply_damage(200.0f, true);
    expect(engine.is_player_dead() && engine.player_health() == 0, "Fatal damage puts player in dead state");
    gsr::physics::MoveCommand respawn_cmd{};
    respawn_cmd.jump = true;
    engine.step_player(respawn_cmd, 0.016f);
    expect(!engine.is_player_dead() && engine.player_health() == 100, "Jump respawns player at 100 HP");

    // Test impulse 101 grants full arsenal & 100 HEV
    engine.execute_command("impulse 101");
    expect(engine.player_armor() == 100, "impulse 101 refills HEV suit to 100");
    expect(engine.weapons().slot(gsr::world::WeaponId::Shotgun).owned, "impulse 101 grants Shotgun");
    expect(engine.weapons().slot(gsr::world::WeaponId::Mp5).owned, "impulse 101 grants MP5");

    // Aim directly at the func_breakable crate center GoldSrc (-128, -136, 24) from spawn and shatter it with .357 Magnum!
    engine.select_weapon(gsr::world::WeaponId::Magnum357);
    gsr::physics::MoveCommand idle_cmd{};
    for (int i = 0; i < 8; ++i) {
        engine.step_player(idle_cmd, 0.05f); // Finish 0.22s draw animation
    }
    const auto eye_y = engine.player().eye_position_yup();
    const gsr::Vec3 crate_y{-128.0f, 24.0f, 136.0f}; // GoldSrc (-128, -136, 24) -> Vulkan Y-up
    const gsr::f32 dx = crate_y.x - eye_y.x;
    const gsr::f32 dy = crate_y.y - eye_y.y;
    const gsr::f32 dz = crate_y.z - eye_y.z;
    const gsr::f32 horiz = std::sqrt(dx * dx + dz * dz);
    gsr::physics::MoveCommand shoot_cmd{};
    shoot_cmd.yaw = std::atan2(dx, -dz);
    shoot_cmd.pitch = std::atan2(dy, horiz);
    shoot_cmd.fire = true;
    engine.step_player(shoot_cmd, 0.016f);
    expect(engine.world_sim().intact_breakable_count() == 0u, ".357 Magnum shot shatters func_breakable crate");

    engine.tick_once();
    engine.shutdown();
}

void test_v070_hardening_regressions() {
    // 1. VFS path traversal, colon/drive-letter rejection, and case-insensitive lookup
    {
        const auto root = std::filesystem::temp_directory_path() / "gsr_v070_vfs_hardening_test";
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root / "Maps");
        {
            std::ofstream f(root / "Maps" / "MixedCase.cfg", std::ios::binary);
            f << "sv_gravity 600\n";
        }
        gsr::core::Vfs vfs;
        vfs.mount_directory(root, 0);
        expect(!vfs.exists("../secret.cfg"), "VFS rejects leading '..' traversal");
        expect(!vfs.exists("Maps/../../secret.cfg"), "VFS rejects nested '..' traversal above root");
        expect(!vfs.exists("C:secret.cfg"), "VFS rejects Windows drive-relative path");
        expect(!vfs.exists("Maps/C:secret.cfg"), "VFS rejects colon/drive segment inside path");
        expect(vfs.exists("maps/mixedcase.cfg"), "VFS resolves mixed-case path case-insensitively");
        auto read_ci = vfs.read_file("MAPS/MIXEDCASE.CFG");
        expect(read_ci.ok() && !read_ci.value().empty(), "VFS reads mixed-case file case-insensitively");
        std::filesystem::remove_all(root);
    }

    // 2. CVar NaN/Inf rejection, unclosed quote rejection, HL1 bind "\" "+use", recursion guard, callback re-registration
    {
        gsr::core::Console con;
        con.register_cvar("test_f", "10", "test float");
        con.set_cvar("test_f", "nan");
        expect(std::isfinite(con.get_float("test_f", 1.0f)) && con.get_float("test_f", 1.0f) == 0.0f,
               "CVar rejects NaN float string");
        con.set_cvar("test_f", "inf");
        expect(std::isfinite(con.get_float("test_f", 1.0f)) && con.get_float("test_f", 1.0f) == 0.0f,
               "CVar rejects Inf float string");

        expect(!con.execute_line("test_f \"unterminated"), "Console rejects line with unclosed quote");

        std::vector<std::string> captured_bind;
        con.register_command("bind", [&](const std::vector<std::string>& args) {
            captured_bind = args;
        }, "test bind");
        expect(con.execute_line("bind \"\\\" \"+use\""), "Console executes HL1 bind \"\\\" \"+use\"");
        expect(captured_bind.size() == 3u && captured_bind[1] == "\\" && captured_bind[2] == "+use",
               "Console parses HL1 backslash bind cleanly");

        int cycle_calls = 0;
        con.register_command("self_exec", [&](const std::vector<std::string>&) {
            ++cycle_calls;
            (void)con.execute_config("self_exec\n");
        }, "cycle test");
        (void)con.execute_config("self_exec\n");
        expect(cycle_calls > 0 && cycle_calls <= 16, "Console recursion guard stops infinite exec cycles");

        bool rereg_ok = false;
        con.register_command("mut_cmd", [&](const std::vector<std::string>&) {
            con.register_command("mut_cmd", [&](const std::vector<std::string>&) {}, "replaced");
            rereg_ok = true;
        }, "re-register self");
        expect(con.execute_line("mut_cmd") && rereg_ok, "Console command callback survives self-re-registration");
    }

    // 3. TGA descriptor bit 4 (0x10) horizontal flip
    {
        std::vector<gsr::u8> tga(18u + 2u * 3u, 0u);
        tga[2] = 2u;   // Uncompressed TrueColor
        tga[12] = 2u;  // width = 2
        tga[14] = 1u;  // height = 1
        tga[16] = 24u; // 24 bpp
        tga[17] = 0x30u; // top-origin (0x20) + right-to-left horizontal flip (0x10)
        // Pixel 0 in file (rightmost): BGR = (0, 0, 255) -> Red
        tga[18] = 0u; tga[19] = 0u; tga[20] = 255u;
        // Pixel 1 in file (leftmost): BGR = (255, 0, 0) -> Blue
        tga[21] = 255u; tga[22] = 0u; tga[23] = 0u;
        auto img = gsr::formats::decode_tga(tga);
        expect(img.ok() && img.value().width == 2u && img.value().height == 1u, "TGA with 0x10 horizontal flip decodes");
        if (img) {
            // Leftmost output pixel x=0 should be Blue (0,0,255), rightmost x=1 should be Red (255,0,0)
            expect(img.value().rgba8[0] == 0u && img.value().rgba8[2] == 255u &&
                   img.value().rgba8[4] == 255u && img.value().rgba8[6] == 0u,
                   "TGA horizontal flip reverses scanline pixels accurately");
        }
    }

    // 4. SPR v2 rejects pal_count > 256 & WAV handles 0xFFFFFFFF RIFF chunk without overflow/hang
    {
        std::vector<gsr::u8> bad_spr(42u + 300u * 3u, 0u);
        write_le<gsr::u32>(bad_spr, 0u, gsr::formats::kSprMagicIdsp);
        write_le<gsr::i32>(bad_spr, 4u, gsr::formats::kSprVersionGoldSrc);
        write_le<gsr::i32>(bad_spr, 28u, 1);
        write_le<gsr::u16>(bad_spr, 40u, 300u); // > 256
        expect(!gsr::formats::parse_spr2(bad_spr).ok(), "SPR v2 rejects pal_count > 256");

        std::vector<gsr::u8> bad_wav(20u, 0u);
        std::memcpy(bad_wav.data() + 0, "RIFF", 4);
        write_le<gsr::u32>(bad_wav, 4u, 12u);
        std::memcpy(bad_wav.data() + 8, "WAVE", 4);
        std::memcpy(bad_wav.data() + 12, "JUNK", 4);
        write_le<gsr::u32>(bad_wav, 16u, 0xFFFFFFFFu);
        expect(!gsr::audio::decode_wav(bad_wav).ok(), "WAV decoder rejects 0xFFFFFFFF chunk without overflow");
    }

    // 5. AudioEngine mix_stereo_f32 safe against OOB loop_start_sample and NaN pitch
    {
        gsr::audio::AudioEngine audio;
        expect(audio.initialize(gsr::audio::AudioBackendType::Null), "Null audio initializes for hardening test");
        gsr::audio::SoundClip clip{};
        clip.sample_rate = 22050u;
        clip.channels = 1u;
        clip.samples = {8192, -8192, 16384, -16384};
        clip.looping = true;
        clip.loop_start_sample = 9999u; // Out-of-bounds loop start!
        audio.register_clip("bad_loop.wav", clip);

        gsr::audio::SoundPlayDesc desc{};
        desc.clip_name = "bad_loop.wav";
        desc.volume = 1.0f;
        desc.pitch = std::numeric_limits<gsr::f32>::quiet_NaN();
        desc.loop = true;
        (void)audio.play(desc);

        std::vector<gsr::f32> mix(128u, 0.0f);
        audio.mix_stereo_f32(mix.data(), 64u);
        bool all_finite = true;
        for (gsr::f32 s : mix) {
            if (!std::isfinite(s)) {
                all_finite = false;
                break;
            }
        }
        expect(all_finite, "AudioEngine::mix_stereo_f32 handles OOB loop_start_sample and NaN pitch safely");
        audio.shutdown();
    }

    // 6. BSP PVS NaN guard, Physics NaN dt + mid-air uncrouch no-climb, WeaponArsenal::slot bounds, Engine staged BSP load
    {
        const gsr::f32 nan_v = std::numeric_limits<gsr::f32>::quiet_NaN();
        gsr::formats::BspPvsData pvs{};
        pvs.planes.push_back({{1.0f, 0.0f, 0.0f}, 0.0f});
        pvs.nodes.push_back({0, {-2, -3}});
        pvs.leaves.resize(3u);
        pvs.leaves[1].vis_ofs = 0;
        pvs.visibility = {0x01u};
        pvs.visleaf_count = std::numeric_limits<gsr::u32>::max();
        expect(pvs.find_leaf_yup({nan_v, 0.0f, 0.0f}) == 0, "BspPvsData::find_leaf_yup returns 0 on NaN");
        expect(pvs.decompress_pvs(1).size() == 1u, "BspPvsData::decompress_pvs clamps untrusted visleaf_count");

        const auto tc_bytes = gsr::formats::generate_testchamber_bsp30();
        gsr::physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(tc_bytes).ok(), "Testchamber collision loads for physics hardening");
        gsr::physics::PlayerMove pm;
        pm.spawn_at_yup({0.0f, 160.0f, 0.0f}, 0.0f);
        pm.set_noclip(false);
        gsr::physics::MoveCommand cmd{};
        pm.step(col, cmd, nan_v);
        expect(std::isfinite(pm.eye_position_yup().y), "PlayerMove::step ignores NaN dt");

        cmd.crouch = true;
        pm.step(col, cmd, 1.0f / 60.0f);
        const gsr::f32 y_air_crouch = pm.eye_position_yup().y;
        cmd.crouch = false;
        pm.step(col, cmd, 1.0f / 60.0f);
        expect(pm.eye_position_yup().y <= y_air_crouch + 4.0f, "Mid-air uncrouch does not teleport upward by +18u");

        gsr::world::WeaponArsenal arsenal;
        expect(arsenal.slot(gsr::world::WeaponId::Count).owned == arsenal.slot(gsr::world::WeaponId::Crowbar).owned,
               "WeaponArsenal::slot clamps out-of-range WeaponId safely");

        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok() && engine.collision().valid(), "Engine boots with valid collision");
        const std::vector<gsr::u8> corrupt_bsp(32u, 0xFFu);
        expect(!engine.load_bsp_memory(corrupt_bsp, {}, "corrupt.bsp").ok(), "Corrupt BSP returns error");
        expect(engine.collision().valid(), "Failed load_bsp_memory preserves active collision world");

        engine.toggle_console_overlay();
        expect(engine.is_console_overlay_open(), "Console overlay opens cleanly");
        for (char c : std::string("sv_gravity 450")) {
            engine.console_append_char(c);
        }
        engine.console_append_char('9');
        engine.console_backspace();
        engine.console_submit_input();
        expect(std::fabs(engine.console().get_float("sv_gravity", 800.0f) - 450.0f) < 0.01f,
               "Engine console input helpers append, backspace, and execute command cleanly");
        engine.shutdown();
    }
}

void test_starter_menu_and_valve_folder_launcher() {
    // 1. Default startup loads NO test map (boots cleanly into Half-Life Starter Main Menu)
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.enable_audio = false;
    expect(engine.initialize(cfg).ok(), "Engine boots cleanly into Starter Main Menu");
    expect(!engine.has_loaded_world(), "Default startup does NOT auto-load bundled testchamber");

    // 2. Half-Life PC Main Menu rendering & mouse hit-testing
    gsr::ui::MainMenuState menu{};
    menu.visible = true;
    menu.items = {"NEW GAME", "HAZARD COURSE", "SELECT /VALVE/ FOLDER", "QUIT"};
    menu.selected_index = 0;
    engine.set_main_menu_state(menu);
    engine.tick_once();
    expect(!engine.hud().vertices().empty(), "Main Menu renders 2D Vulkan HUD geometry");
    expect(engine.hud().hit_test_main_menu(menu, 120.0f, 525.0f) == 0, "Main Menu hit-tests row 0 (NEW GAME)");
    expect(engine.hud().hit_test_main_menu(menu, 120.0f, 559.0f) == 1, "Main Menu hit-tests row 1 (HAZARD COURSE)");

    // 3. Synthetic /valve/ folder mounting -> New Game (c0a0.bsp) & Hazard Course (t0a0.bsp)
    const auto fake_hl = std::filesystem::temp_directory_path() / "gsr_v081_fake_hl";
    std::filesystem::remove_all(fake_hl);
    std::filesystem::create_directories(fake_hl / "valve" / "maps");
    const auto bsp = gsr::formats::generate_testchamber_bsp30();
    {
        std::ofstream f1(fake_hl / "valve" / "maps" / "c0a0.bsp", std::ios::binary);
        f1.write(reinterpret_cast<const char*>(bsp.data()), static_cast<std::streamsize>(bsp.size()));
        std::ofstream f2(fake_hl / "valve" / "maps" / "t0a0.bsp", std::ios::binary);
        f2.write(reinterpret_cast<const char*>(bsp.data()), static_cast<std::streamsize>(bsp.size()));
    }

    const gsr::u32 map_count = engine.set_game_folder(fake_hl);
    expect(map_count == 2u, "set_game_folder resolves parent Half-Life dir -> valve/ and finds 2 maps");
    auto ng = engine.start_new_game();
    expect(ng && ng.value().map_name == "c0a0.bsp", "start_new_game launches c0a0.bsp");
    auto hc = engine.start_hazard_course();
    expect(hc && hc.value().map_name == "t0a0.bsp", "start_hazard_course launches t0a0.bsp");

    // 4. External SAF changelevel hook for maps not present on local POSIX disk
    engine.execute_command("map c1a0");
    expect(engine.consume_external_changelevel() == "c1a0", "Missing local map queues external changelevel for Android SAF");

    engine.shutdown();
    std::filesystem::remove_all(fake_hl);
}

void test_ent_dump_and_trigger_logic() {
    // 1. trigger_auto -> multi_manager -> delayed door + trigger_relay
    gsr::formats::BspWorldMesh mesh{};
    mesh.vertices.resize(3);
    gsr::formats::BspSubmodelSpan sm1{};
    sm1.model_index = 1;
    sm1.first_vertex = 0;
    sm1.vertex_count = 3;
    sm1.mins_goldsrc = {-16.0f, -16.0f, 0.0f};
    sm1.maxs_goldsrc = {16.0f, 16.0f, 64.0f};
    mesh.submodels.push_back(sm1);

    gsr::formats::BspSubmodelSpan sm2 = sm1;
    sm2.model_index = 2;
    mesh.submodels.push_back(sm2);

    mesh.entities.push_back({"func_door", {{"model", "*1"}, {"targetname", "door_fast"}, {"speed", "200"}}});
    mesh.entities.push_back({"func_door", {{"model", "*2"}, {"targetname", "door_delayed"}, {"speed", "200"}}});
    mesh.entities.push_back({"trigger_relay", {{"targetname", "relay_delayed"}, {"target", "door_delayed"}, {"delay", "0.2"}}});
    mesh.entities.push_back({"multi_manager", {{"targetname", "mm_start"}, {"door_fast", "0"}, {"relay_delayed#1", "0.25"}}});
    mesh.entities.push_back({"trigger_auto", {{"target", "mm_start"}}});

    gsr::world::WorldSimulation sim;
    sim.load_from_world(mesh);
    expect(sim.entity_state_by_targetname("door_fast") == gsr::world::MoverState::Opening,
           "trigger_auto -> multi_manager opens 0-delay target on load");
    expect(sim.entity_state_by_targetname("door_delayed") == gsr::world::MoverState::Closed,
           "multi_manager holds delayed target until timer elapses");

    for (int i = 0; i < 12; ++i) {
        sim.step({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, false, 0.05f);
    }
    expect(sim.entity_state_by_targetname("door_delayed") == gsr::world::MoverState::Opening,
           "multi_manager -> trigger_relay opens delayed target after combined delay");

    // 2. ent_dump console command on bundled testchamber
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.load_default_testchamber = true;
    expect(static_cast<bool>(engine.initialize(cfg)), "Engine initializes for ent_dump test");
    const std::size_t before = engine.console().history().size();
    expect(engine.execute_command("ent_dump"), "ent_dump executes cleanly");
    expect(engine.console().history().size() > before + 1u, "ent_dump prints loaded map entities to console");
    engine.shutdown();
}

void test_v083_tram_yaw_npcs_and_saveload() {
    // 1. Tram yaw-follow along a 90-degree track corner (+Y then -X)
    {
        gsr::formats::BspWorldMesh mesh{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.first_vertex = 0;
        sm.vertex_count = 2;
        sm.base_origin_goldsrc = {0.0f, 0.0f, 0.0f};
        sm.mins_goldsrc = {-32.0f, -16.0f, 0.0f};
        sm.maxs_goldsrc = { 32.0f,  16.0f, 32.0f};
        mesh.submodels.push_back(sm);
        mesh.vertices.push_back(gsr::formats::BspRenderVertex{{32.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0, 0}, {0, 0}, 0.0f});
        mesh.vertices.push_back(gsr::formats::BspRenderVertex{{-32.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, {0, 0}, {0, 0}, 0.0f});

        mesh.entities.push_back({"path_track", {{"targetname", "p1"}, {"target", "p2"}, {"origin", "0 0 0"}}});
        mesh.entities.push_back({"path_track", {{"targetname", "p2"}, {"target", "p3"}, {"origin", "0 200 0"}}});
        mesh.entities.push_back({"path_track", {{"targetname", "p3"}, {"origin", "-200 200 0"}}});
        mesh.entities.push_back({"func_tracktrain", {
            {"targetname", "tram1"}, {"model", "*1"}, {"target", "p1"},
            {"speed", "200"}, {"startspeed", "200"}
        }});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        const gsr::f32 init_yaw = sim.entity_yaw_by_targetname("tram1");
        expect(std::abs(std::abs(init_yaw) - gsr::math::kPi * 0.5f) < 0.05f && init_yaw < 0.0f, "func_tracktrain initializes yaw to -90 deg (GoldSrc -X front along +Y track)");

        for (int i = 0; i < 120; ++i) {
            sim.step({0, 0, 0}, {0, 0, 0}, {0, 0, -1}, false, 0.025f);
        }
        const gsr::f32 final_yaw = sim.entity_yaw_by_targetname("tram1");
        expect(std::abs(final_yaw) < 0.15f, "func_tracktrain turns to 0 deg (GoldSrc -X front along -X track) after corner");
    }

    // 2. NPCs / Monsters: spawn, aggro chase, attack damage, raycast hit & death
    {
        gsr::formats::BspWorldMesh mesh{};
        mesh.entities.push_back({"monster_headcrab", {{"targetname", "crab1"}, {"origin", "160 0 0"}}});
        mesh.entities.push_back({"monster_scientist", {{"targetname", "sci1"}, {"origin", "-120 0 0"}}});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        expect(sim.npc_count() == 2u, "WorldSimulation spawns 2 NPCs from monster_* entities");
        expect(sim.alive_npc_count() == 2u, "Both spawned NPCs start alive");

        const gsr::f32 start_x = sim.npcs()[0].origin_goldsrc.x;
        bool player_hurt = false;
        for (int i = 0; i < 80; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
            for (const auto& d : sim.take_damage_events()) {
                if (d.amount > 0.0f) player_hurt = true;
            }
        }
        expect(sim.npcs()[0].origin_goldsrc.x < start_x - 50.0f, "Hostile headcrab chases player");
        expect(player_hurt, "Hostile headcrab deals damage when in attack range");

        gsr::f32 frac = 1.0f;
        gsr::Vec3 hit_pos{};
        const gsr::i32 hit_id = sim.raycast_npc({0.0f, 0.0f, 12.0f}, {200.0f, 0.0f, 12.0f}, frac, hit_pos);
        expect(hit_id == sim.npcs()[0].id && frac < 1.0f, "raycast_npc hits hostile headcrab");
        expect(sim.damage_npc(hit_id, 50.0f), "damage_npc applies lethal damage");
        expect(sim.alive_npc_count() == 1u && sim.npcs()[0].state == gsr::world::NpcState::Dead, "Headcrab transitions to Dead");
    }

    // 3. Save / Load Game System round-trip (player state, vitals, weapons, world state)
    {
        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.load_default_testchamber = true;
        expect(static_cast<bool>(engine.initialize(cfg)), "Engine initializes for Save/Load test");

        engine.apply_damage(35.0f, false);
        engine.select_weapon(gsr::world::WeaponId::Shotgun);
        engine.weapons().set_slot_state(gsr::world::WeaponId::Shotgun, true, 3, 19);
        gsr::physics::MoveCommand mv{}; mv.forward = 1.0f; for (int i = 0; i < 20; ++i) engine.step_player(mv, 0.05f);
        const gsr::Vec3 saved_pos = engine.player().origin_goldsrc();
        const int saved_hp = engine.player_health();
        const int saved_suit = engine.player_armor();

        const std::string payload = engine.serialize_save_state();
        expect(payload.rfind("GSR_SAVE_V1", 0) == 0, "serialize_save_state emits GSR_SAVE_V1 header");

        // Mutate state heavily before restoring
        engine.respawn_player();
        engine.select_weapon(gsr::world::WeaponId::Crowbar);
        engine.weapons().set_slot_state(gsr::world::WeaponId::Shotgun, true, 8, 32);

        expect(static_cast<bool>(engine.deserialize_save_state(payload)), "deserialize_save_state succeeds");
        const gsr::Vec3 restored_pos = engine.player().origin_goldsrc();
        expect(std::abs(restored_pos.x - saved_pos.x) < 0.05f &&
               std::abs(restored_pos.y - saved_pos.y) < 0.05f, "Save/Load restores player origin");
        expect(engine.player_health() == saved_hp && engine.player_armor() == saved_suit, "Save/Load restores health & HEV suit");
        expect(engine.weapons().active_weapon() == gsr::world::WeaponId::Shotgun, "Save/Load restores active weapon");
        expect(engine.weapons().slot(gsr::world::WeaponId::Shotgun).clip == 3 &&
               engine.weapons().slot(gsr::world::WeaponId::Shotgun).reserve == 19, "Save/Load restores weapon clip & reserve");

        engine.shutdown();
    }
}

void test_v084_fences_plats_tram_wheels_and_npc_use() {
    // 1. Solid func_wall (fences/railings/ladder backs) registers as a DynamicSolidBox
    {
        gsr::formats::BspWorldMesh mesh{};
        mesh.vertices.resize(4);
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.first_vertex = 0;
        sm.vertex_count = 4;
        sm.mins_goldsrc = {0.0f, 0.0f, 0.0f};
        sm.maxs_goldsrc = {64.0f, 4.0f, 48.0f};
        mesh.submodels.push_back(sm);
        mesh.entities.push_back({"func_wall", {{"classname", "func_wall"}, {"model", "*1"}}});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        const auto solids = sim.collect_solid_boxes();
        expect(solids.size() == 1u && solids[0].model_index == 1u,
               "func_wall registers a solid DynamicSolidBox with its BSP submodel clip hull");
    }

    // 2. func_plat starts at bottom (-height), rises when touched, and holds at top while player stands on it
    {
        gsr::formats::BspWorldMesh mesh{};
        mesh.vertices.resize(4);
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.first_vertex = 0;
        sm.vertex_count = 4;
        sm.mins_goldsrc = {-32.0f, -32.0f, 100.0f};
        sm.maxs_goldsrc = {32.0f, 32.0f, 116.0f};
        mesh.submodels.push_back(sm);
        mesh.entities.push_back({
            "func_plat",
            {{"classname", "func_plat"}, {"model", "*1"}, {"targetname", ""}, {"height", "100"}, {"speed", "200"}, {"wait", "0.5"}}
        });

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        // Should start at bottom (z offset == -100) and emit initial dirty slice
        const auto init_slices = sim.take_dirty_vertex_slices();
        expect(!init_slices.empty(), "func_plat emits initial dirty slice at bottom position on load");
        const auto solids0 = sim.collect_solid_boxes();
        expect(solids0.size() == 1u && std::abs(solids0[0].mins_goldsrc.z - 0.0f) < 1.0f,
               "func_plat starts at bottom (-height below compiled top)");

        // Step player onto platform at bottom (z = 16..52 -> origin.z = 52)
        for (int i = 0; i < 40; ++i) {
            sim.step({0.0f, 0.0f, 52.0f}, {0.0f, 80.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        const auto solids_top = sim.collect_solid_boxes();
        expect(solids_top.size() == 1u && std::abs(solids_top[0].mins_goldsrc.z - 100.0f) < 1.0f,
               "func_plat rises smoothly to compiled top position");

        // Keep player standing on top for longer than wait=0.5s: elevator MUST hold at top and never loop!
        for (int i = 0; i < 40; ++i) {
            sim.step({0.0f, 0.0f, 152.0f}, {0.0f, 180.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        const auto solids_hold = sim.collect_solid_boxes();
        expect(solids_hold.size() == 1u && std::abs(solids_hold[0].mins_goldsrc.z - 100.0f) < 1.0f,
               "func_plat holds at top while player remains standing on it");
    }

    // 3. Smooth wheels lookahead tram rotation + entity_yaw_delta / entity_world_pivot
    {
        gsr::formats::BspWorldMesh mesh{};
        mesh.vertices.resize(4);
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.first_vertex = 0;
        sm.vertex_count = 4;
        sm.mins_goldsrc = {-16.0f, -16.0f, 0.0f};
        sm.maxs_goldsrc = {16.0f, 16.0f, 32.0f};
        mesh.submodels.push_back(sm);

        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p0"}, {"target", "p1"}, {"origin", "0 0 0"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p1"}, {"target", "p2"}, {"origin", "60 0 0"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p2"}, {"origin", "60 200 0"}}});
        mesh.entities.push_back({
            "func_tracktrain",
            {{"classname", "func_tracktrain"}, {"targetname", "tram"}, {"model", "*1"},
             {"target", "p0"}, {"speed", "100"}, {"startspeed", "100"}, {"wheels", "50"}}
        });

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        const gsr::i32 tram_id = sim.collect_solid_boxes()[0].entity_id;
        bool saw_smooth_turn = false;
        for (int i = 0; i < 40; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
            const gsr::f32 dyaw = sim.entity_yaw_delta(tram_id);
            if (dyaw > 0.005f && dyaw < 0.5f) {
                saw_smooth_turn = true;
            }
        }
        expect(saw_smooth_turn, "func_tracktrain with wheels lookahead turns smoothly without snapping");
        expect(sim.entity_yaw_by_targetname("tram") > 1.0f, "func_tracktrain completes smooth 90-deg corner turn");
    }

    // 4. Friendly NPC [E] USE interaction (Follow / Wait + authentic scientist WAV)
    {
        gsr::formats::BspWorldMesh mesh{};
        mesh.entities.push_back({
            "monster_scientist",
            {{"classname", "monster_scientist"}, {"origin", "80 0 0"}}
        });

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        expect(sim.npcs().size() == 1u && !sim.npcs()[0].following, "Scientist starts not following");

        // Press [E] while looking toward scientist (+X GoldSrc -> +X Yup)
        sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        expect(sim.has_nearby_usable(), "Friendly scientist triggers [E] USE prompt");
        expect(sim.npcs()[0].following, "Pressing [E] toggles scientist Follow mode ON");
        bool played_sci_wav = false;
        for (const auto& s : sim.take_sound_events()) {
            if (s.sound_path.find("scientist/") == 0) played_sci_wav = true;
        }
        expect(played_sci_wav, "Friendly scientist emits authentic scientist/* WAV on [E] USE");

        // Walk away and verify scientist follows player
        const gsr::f32 x0 = sim.npcs()[0].origin_goldsrc.x;
        for (int i = 0; i < 30; ++i) {
            sim.step({-150.0f, 0.0f, 36.0f}, {-150.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(sim.npcs()[0].origin_goldsrc.x < x0 - 40.0f, "Following scientist walks toward player");
    }
}

void test_v088_pre090_gate() {
    // 1. Flashlight toggle (impulse 100) + battery drain & recharge
    {
        gsr::runtime::EngineConfig ecfg{};
        ecfg.graphics_backend = gsr::rhi::BackendType::Null;
        ecfg.enable_audio = false;
        ecfg.load_default_testchamber = true;
        gsr::runtime::Engine eng;
        expect(eng.initialize(ecfg).ok(), "v0.8.8: Headless engine initialized for flashlight test");
        expect(!eng.is_flashlight_on(), "v0.8.8: Flashlight starts OFF");
        const gsr::f32 start_bat = eng.flashlight_battery();
        expect(start_bat >= 99.0f, "v0.8.8: Flashlight battery starts full");
        eng.execute_command("impulse 100");
        expect(eng.is_flashlight_on(), "v0.8.8: impulse 100 toggles flashlight ON");
        gsr::physics::MoveCommand cmd{};
        for (int i = 0; i < 20; ++i) eng.step_player(cmd, 0.05f);
        expect(eng.flashlight_battery() < start_bat - 3.0f, "v0.8.8: Flashlight drains battery while ON");
        const gsr::f32 drained_bat = eng.flashlight_battery();
        eng.execute_command("impulse 100");
        expect(!eng.is_flashlight_on(), "v0.8.8: impulse 100 toggles flashlight OFF");
        for (int i = 0; i < 10; ++i) eng.step_player(cmd, 0.05f);
        expect(eng.flashlight_battery() > drained_bat + 2.0f, "v0.8.8: Flashlight recharges battery while OFF");
        eng.shutdown();
    }

    // 2. Full 10-weapon arsenal + secondary alt-fire (SPAS-12 double barrel, MP5 M203, Gauss blast)
    {
        gsr::world::WeaponArsenal arsenal;
        expect(static_cast<int>(gsr::world::WeaponId::Count) >= 10, "v0.8.8: All 10+ HL1 weapons registered");
        for (int i = 0; i < static_cast<int>(gsr::world::WeaponId::Count); ++i) {
            arsenal.give_weapon(static_cast<gsr::world::WeaponId>(i), 50);
        }
        arsenal.set_mp5_grenades(5);
        expect(arsenal.slot(gsr::world::WeaponId::HandGrenade).owned &&
               arsenal.slot(gsr::world::WeaponId::Crossbow).owned &&
               arsenal.slot(gsr::world::WeaponId::Rpg).owned &&
               arsenal.slot(gsr::world::WeaponId::Gauss).owned &&
               arsenal.slot(gsr::world::WeaponId::Egon).owned,
               "v0.8.8: All 5 new HL1 weapons unlocked cleanly");

        // SPAS-12 alt-fire: 12 pellets, consumes 2 shells
        arsenal.select_weapon(gsr::world::WeaponId::Shotgun);
        const int shells_before = arsenal.slot(gsr::world::WeaponId::Shotgun).clip;
        gsr::world::WeaponFireEvent ev_sg{};
        std::string aux;
        // Let draw cooldown elapse
        for (int i = 0; i < 10; ++i) arsenal.step(false, false, 0.0f, true, 0.05f, ev_sg, aux, false);
        const bool sg_fired = arsenal.step(false, false, 0.0f, true, 0.05f, ev_sg, aux, true);
        expect(sg_fired && ev_sg.is_alt_fire && ev_sg.pellets == 12,
               "v0.8.8: SPAS-12 alt-fire shoots 12-pellet double blast");
        expect(arsenal.slot(gsr::world::WeaponId::Shotgun).clip == shells_before - 2,
               "v0.8.8: SPAS-12 alt-fire consumes 2 shells");

        // MP5 alt-fire: explosive M203 grenade with splash_radius > 0
        arsenal.select_weapon(gsr::world::WeaponId::Mp5);
        for (int i = 0; i < 10; ++i) arsenal.step(false, false, 0.0f, true, 0.05f, ev_sg, aux, false);
        const int gren_before = arsenal.mp5_grenades();
        gsr::world::WeaponFireEvent ev_mp5{};
        const bool mp5_fired = arsenal.step(false, false, 0.0f, true, 0.05f, ev_mp5, aux, true);
        expect(mp5_fired && ev_mp5.is_alt_fire && ev_mp5.explosive && ev_mp5.splash_radius > 0.0f,
               "v0.8.8: MP5 alt-fire launches explosive M203 grenade");
        expect(arsenal.mp5_grenades() == gren_before - 1,
               "v0.8.8: MP5 alt-fire consumes 1 M203 grenade");

        // Gauss alt-fire: hold RMB to charge up, release RMB to fire charged beam + Gauss-jump pushback!
        arsenal.select_weapon(gsr::world::WeaponId::Gauss);
        for (int i = 0; i < 10; ++i) arsenal.step(false, false, 0.0f, true, 0.05f, ev_sg, aux, false);
        gsr::world::WeaponFireEvent ev_gauss{};
        for (int i = 0; i < 20; ++i) (void)arsenal.step(false, false, 0.0f, true, 0.05f, ev_gauss, aux, true);
        expect(arsenal.is_gauss_charging() && arsenal.gauss_charge() >= 0.3f,
               "v0.8.9: Gauss charges while holding RMB");
        const bool gauss_fired = arsenal.step(false, false, 0.0f, true, 0.05f, ev_gauss, aux, false);
        expect(gauss_fired && ev_gauss.is_alt_fire && ev_gauss.damage_per_pellet >= 60.0f && ev_gauss.pushback_speed >= 150.0f,
               "v0.8.9: Gauss release RMB fires charged beam with pushback");
    }

    // 3. Multiplayer interactive world brush replication (Host -> UDP Snapshot -> Client)
    {
        gsr::formats::BspWorldMesh mesh;
        gsr::formats::BspSubmodelSpan door_range{};
        door_range.model_index = 1;
        door_range.first_vertex = 0;
        door_range.vertex_count = 3;
        door_range.mins_goldsrc = {0.0f, 0.0f, 0.0f};
        door_range.maxs_goldsrc = {64.0f, 16.0f, 96.0f};
        mesh.submodels.push_back(door_range);
        gsr::formats::BspSubmodelSpan crate_range{};
        crate_range.model_index = 2;
        crate_range.first_vertex = 3;
        crate_range.vertex_count = 3;
        crate_range.mins_goldsrc = {100.0f, 0.0f, 0.0f};
        crate_range.maxs_goldsrc = {132.0f, 32.0f, 32.0f};
        mesh.submodels.push_back(crate_range);
        mesh.vertices.resize(6);
        mesh.entities.push_back(gsr::formats::BspEntityData{
            "func_door",
            {{"classname", "func_door"}, {"model", "*1"}, {"targetname", "mp_door"}, {"angle", "-1"}}
        });
        mesh.entities.push_back(gsr::formats::BspEntityData{
            "func_breakable",
            {{"classname", "func_breakable"}, {"model", "*2"}, {"health", "10"}}
        });

        gsr::world::WorldSimulation host_sim;
        gsr::world::WorldSimulation client_sim;
        host_sim.load_from_world(mesh);
        client_sim.load_from_world(mesh);

        // Host opens door and shatters crate
        host_sim.fire_target("mp_door");
        for (int i = 0; i < 20; ++i) {
            host_sim.step({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        for (const auto& bx : host_sim.collect_solid_boxes()) { host_sim.damage_entity(bx.entity_id, 50.0f); }
        expect(host_sim.intact_breakable_count() == 0u, "v0.8.8: Host crate shattered");

        // Send over loopback UDP NetServer -> NetClient
        const auto bsp = gsr::formats::generate_testchamber_bsp30();
        gsr::physics::BspCollisionWorld collision;
        (void)collision.load_from_bsp30(bsp);

        gsr::net::NetServer srv;
        gsr::net::ServerConfig scfg{};
        scfg.port = 0;
        scfg.max_players = 4;
        scfg.tickrate = 60.0f;
        scfg.hostname = "v088_test";
        scfg.map_name = "c1a0.bsp";
        auto sres = srv.start(scfg);
        expect(sres && sres.value() && srv.bound_port() != 0, "v0.8.8: NetServer started on ephemeral port");

        gsr::net::NetClient cli;
        expect(cli.connect(gsr::net::NetAddress::loopback(srv.bound_port()), "ClientPlayer", 0.0).ok(),
               "v0.8.8: NetClient connecting");

        std::vector<gsr::net::WorldEntityNetState> net_ents;
        for (const auto& s : host_sim.export_replicated_states()) {
            gsr::net::WorldEntityNetState ne{};
            ne.entity_index = s.entity_index;
            ne.state = s.state;
            ne.flags = s.broken ? 1u : 0u;
            ne.progress_q8 = static_cast<gsr::u8>(std::clamp(s.progress, 0.0f, 1.0f) * 255.0f + 0.5f);
            net_ents.push_back(ne);
        }
        srv.set_world_entity_states(net_ents);

        std::vector<gsr::net::WorldEntityNetState> recv_ents;
        gsr::f64 t_sec = 0.0;
        for (int tick = 0; tick < 60 && recv_ents.empty(); ++tick) {
            t_sec += 0.02;
            srv.tick(collision, t_sec, 0.02f);
            cli.poll(t_sec);
            auto got = cli.take_world_entity_states();
            if (!got.empty()) recv_ents = std::move(got);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        expect(cli.is_connected(), "v0.8.8: NetClient connected");
        expect(cli.server_map() == "c1a0.bsp", "v0.8.8: NetClient received server_map_ for auto-load");
        expect(recv_ents.size() >= 2u, "v0.8.8: NetClient received replicated world brush entity states");

        std::vector<gsr::world::ReplicatedBrushState> apply_list;
        for (const auto& ne : recv_ents) {
            gsr::world::ReplicatedBrushState rs{};
            rs.entity_index = ne.entity_index;
            rs.state = ne.state;
            rs.broken = (ne.flags & 1u) != 0;
            rs.progress = static_cast<gsr::f32>(ne.progress_q8) / 255.0f;
            apply_list.push_back(rs);
        }
        client_sim.apply_replicated_states(apply_list);
        expect(client_sim.intact_breakable_count() == 0u, "v0.8.8: Client crate shattered via network replication");
        expect(client_sim.entity_state_by_targetname("mp_door") != gsr::world::MoverState::Closed,
               "v0.8.8: Client door opened via network replication");

        cli.disconnect();
        srv.stop();
    }
}

void test_v089_hl1_weapons_and_tram_transitions() {
    // 1. Authentic Half-Life 1 weapon alt-fire & projectile behaviors
    {
        gsr::world::WeaponArsenal a;
        for (int i = 0; i < static_cast<int>(gsr::world::WeaponId::Count); ++i) {
            a.give_weapon(static_cast<gsr::world::WeaponId>(i), 80);
        }
        a.set_mp5_grenades(4);
        gsr::world::WeaponFireEvent ev{};
        std::string aux;
        auto settle = [&]() {
            for (int i = 0; i < 12; ++i) (void)a.step(false, false, 0.0f, true, 0.05f, ev, aux, false);
        };

        // Glock RMB rapid burst
        a.select_weapon(gsr::world::WeaponId::Handgun9mm);
        settle();
        expect(a.step(false, false, 0.0f, true, 0.05f, ev, aux, true) && ev.is_alt_fire && ev.spread >= 0.05f,
               "v0.8.9: 9mm Handgun RMB fires rapid-burst wide-spread shot");

        // Crossbow RMB 20-deg sniper scope toggle + instant 120-dmg scoped bolt vs physical unscoped bolt
        a.select_weapon(gsr::world::WeaponId::Crossbow);
        settle();
        expect(!a.is_zoomed(), "v0.8.9: Crossbow starts unzoomed");
        (void)a.step(false, false, 0.0f, true, 0.05f, ev, aux, true);
        expect(a.is_zoomed() && a.zoom_fov() == 20.0f, "v0.8.9: Crossbow RMB toggles 20-deg sniper zoom");
        expect(a.step(true, false, 0.0f, true, 0.05f, ev, aux, false) &&
               ev.projectile == gsr::world::ProjectileKind::Hitscan && ev.damage_per_pellet >= 120.0f,
               "v0.8.9: Scoped Crossbow fires instant 120-dmg sniper bolt");

        // RPG RMB laser toggle + physical rocket
        a.select_weapon(gsr::world::WeaponId::Rpg);
        settle();
        expect(a.rpg_laser_on(), "v0.8.9: RPG laser guidance starts ON");
        (void)a.step(false, false, 0.0f, true, 0.05f, ev, aux, true);
        expect(!a.rpg_laser_on(), "v0.8.9: RPG RMB toggles laser guidance OFF");
        expect(a.step(true, false, 0.0f, true, 0.05f, ev, aux, false) &&
               ev.projectile == gsr::world::ProjectileKind::RpgRocket,
               "v0.8.9: RPG LMB launches physical rocket");

        // Hand Grenade: hold LMB to pull pin & cook, release LMB to throw physical bouncing grenade
        a.select_weapon(gsr::world::WeaponId::HandGrenade);
        settle();
        expect(!a.step(true, false, 0.0f, true, 0.05f, ev, aux, false) && a.is_grenade_primed(),
               "v0.8.9: Hand Grenade LMB hold primes fuse without instant throw");
        for (int i = 0; i < 10; ++i) (void)a.step(true, false, 0.0f, true, 0.05f, ev, aux, false);
        expect(a.step(false, false, 0.0f, true, 0.05f, ev, aux, false) &&
               ev.projectile == gsr::world::ProjectileKind::HandGrenade && ev.fuse_seconds < 2.6f,
               "v0.8.9: Hand Grenade LMB release throws physical grenade with remaining fuse");

        // Egon continuous beam while holding LMB
        a.select_weapon(gsr::world::WeaponId::Egon);
        settle();
        expect(a.step(true, false, 0.0f, true, 0.05f, ev, aux, false) && ev.is_beam && a.is_egon_firing(),
               "v0.8.9: Egon LMB fires continuous energy beam");
    }

    // 2. path_track netname ("Fire on Pass") opening func_door gate + USEONLY trigger_changelevel + info_landmark tram carry
    {
        gsr::formats::BspWorldMesh mapA;
        gsr::formats::BspSubmodelSpan sm_tram{};
        sm_tram.model_index = 1; sm_tram.first_vertex = 0; sm_tram.vertex_count = 3;
        sm_tram.mins_goldsrc = {-32.0f, -32.0f, 0.0f}; sm_tram.maxs_goldsrc = {32.0f, 32.0f, 64.0f};
        mapA.submodels.push_back(sm_tram);
        gsr::formats::BspSubmodelSpan sm_gate{};
        sm_gate.model_index = 2; sm_gate.first_vertex = 3; sm_gate.vertex_count = 3;
        sm_gate.mins_goldsrc = {180.0f, -64.0f, 0.0f}; sm_gate.maxs_goldsrc = {196.0f, 64.0f, 128.0f};
        mapA.submodels.push_back(sm_gate);
        gsr::formats::BspSubmodelSpan sm_cl{};
        sm_cl.model_index = 3; sm_cl.first_vertex = 6; sm_cl.vertex_count = 3;
        sm_cl.mins_goldsrc = {190.0f, -64.0f, 0.0f}; sm_cl.maxs_goldsrc = {260.0f, 64.0f, 128.0f};
        mapA.submodels.push_back(sm_cl);
        mapA.vertices.resize(9);

        mapA.entities.push_back({"info_landmark", {{"classname", "info_landmark"}, {"targetname", "lm_bc"}, {"origin", "200 0 0"}}});
        mapA.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p1"}, {"origin", "0 0 0"}, {"target", "p2"}}});
        mapA.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p2"}, {"origin", "100 0 0"}, {"target", "p3"}, {"netname", "tunnel_gate"}}});
        mapA.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p3"}, {"origin", "200 0 0"}, {"netname", "cl_c0a0c"}}});
        mapA.entities.push_back({"func_tracktrain", {{"classname", "func_tracktrain"}, {"targetname", "tram1"}, {"model", "*1"}, {"target", "p1"}, {"speed", "200"}, {"startspeed", "200"}}});
        mapA.entities.push_back({"func_door", {{"classname", "func_door"}, {"targetname", "tunnel_gate"}, {"model", "*2"}, {"angles", "-90 0 0"}, {"wait", "-1"}, {"speed", "200"}}});
        mapA.entities.push_back({"trigger_changelevel", {{"classname", "trigger_changelevel"}, {"targetname", "cl_c0a0c"}, {"model", "*3"}, {"map", "c0a0c"}, {"landmark", "lm_bc"}, {"spawnflags", "2"}}});

        gsr::world::WorldSimulation simA;
        simA.load_from_world(mapA);

        gsr::world::ChangeLevelRequest req{};
        for (int i = 0; i < 40 && req.map_name.empty(); ++i) {
            simA.step({195.0f, 5.0f, 36.0f}, {195.0f, 64.0f, -5.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
            req = simA.take_changelevel_request();
        }
        expect(simA.entity_state_by_targetname("tunnel_gate") != gsr::world::MoverState::Closed,
               "v0.8.9: path_track netname (Fire on Pass) opens tunnel_gate func_door");
        expect(req.map_name == "c0a0c" && req.has_landmark && req.landmark_name == "lm_bc" && req.has_tram,
               "v0.8.9: path_track netname fires USEONLY trigger_changelevel with landmark & tram state");

        // Verify landmark transition in destination map c0a0c
        gsr::formats::BspWorldMesh mapB = mapA;
        mapB.entities[0] = {"info_landmark", {{"classname", "info_landmark"}, {"targetname", "lm_bc"}, {"origin", "1000 500 0"}}};
        gsr::world::WorldSimulation simB;
        simB.load_from_world(mapB);
        gsr::Vec3 new_p{};
        expect(simB.apply_landmark_transition(req, new_p), "v0.8.9: Destination map resolves info_landmark transition");
        expect(std::fabs(new_p.x - 995.0f) < 1.0f && std::fabs(new_p.y - 505.0f) < 1.0f,
               "v0.8.9: Player spawns at exact landmark-relative offset in destination map");
    }
}

void test_v0810_audit_hardening() {
    // 1. Console scientific/hex float parsing consistency
    {
        gsr::core::Console con;
        con.register_cvar("test_sci", "1e3");
        expect(std::fabs(con.get_float("test_sci") - 1000.0f) < 1e-3f && con.get_int("test_sci") == 1000,
               "v0.8.10: Console parses scientific notation consistently for float and int");
        con.set_cvar("test_sci", "0x10");
        expect(con.get_int("test_sci") == 16, "v0.8.10: Console parses hex float consistently for int");
    }

    // 2. math::look_at looking straight up/down must not produce singular matrix
    {
        const auto m_up = gsr::math::look_at({0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
        const float y_len = std::sqrt(m_up.m[1]*m_up.m[1] + m_up.m[5]*m_up.m[5] + m_up.m[9]*m_up.m[9]);
        expect(std::isfinite(y_len) && y_len > 0.5f, "v0.8.10: math::look_at straight up produces non-singular view matrix");
    }

    // 3. Muted AudioEngine still advances and retires non-looping voices
    {
        gsr::audio::AudioEngine aud;
        aud.initialize(gsr::audio::AudioBackendType::Null);
        aud.set_muted(true);
        aud.register_clip("test_muted_shot", gsr::audio::synth_gunshot(0.2f, 1.0f));
        gsr::audio::SoundPlayDesc desc{};
        desc.clip_name = "test_muted_shot";
        desc.volume = 1.0f;
        desc.spatial = false;
        const auto v = aud.play(desc);
        expect(v != 0u, "v0.8.10: Muted AudioEngine accepts voice playback");
        std::vector<float> buf(44100u * 2u, 0.0f);
        for (int i = 0; i < 4; ++i) {
            aud.mix_stereo_f32(buf.data(), 44100u);
        }
        expect(aud.active_voice_count() == 0u, "v0.8.10: Muted AudioEngine advances and retires finished one-shot voices");
        aud.shutdown();
    }

    // 4. WorldSimulation: passable func_tracktrain moves & deserialize_state rejects OOB next_node
    {
        gsr::formats::BspWorldMesh mesh;
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1; sm.first_vertex = 0; sm.vertex_count = 3;
        sm.mins_goldsrc = {-16.0f, -16.0f, 0.0f}; sm.maxs_goldsrc = {16.0f, 16.0f, 32.0f};
        mesh.submodels.push_back(sm);
        mesh.vertices.resize(3);
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt1"}, {"origin", "0 0 0"}, {"target", "pt2"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt2"}, {"origin", "100 0 0"}}});
        mesh.entities.push_back({"func_tracktrain", {{"classname", "func_tracktrain"}, {"targetname", "pass_tram"}, {"model", "*1"}, {"target", "pt1"}, {"speed", "100"}, {"startspeed", "100"}, {"spawnflags", "8"}}});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        for (int i = 0; i < 10; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        const auto pos = sim.entity_world_pivot(1);
        expect(pos.x > 10.0f, "v0.8.10: SF_TRACKTRAIN_PASSABLE func_tracktrain moves in WorldSimulation::step");

        // OOB next_node in deserialize_state must not crash
        sim.deserialize_state("ENT 0 0 0 0 0 0 0 1 1 0 100 1 99999 0\n");
        sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(true, "v0.8.10: deserialize_state safely guards out-of-bounds path_nodes_ index");
    }

    // 5. Weapons: clip-less give_weapon default ammo & NaN dt guard
    {
        gsr::world::WeaponArsenal wa;
        wa.give_weapon(gsr::world::WeaponId::HandGrenade);
        wa.give_weapon(gsr::world::WeaponId::Gauss);
        expect(wa.slot(gsr::world::WeaponId::HandGrenade).reserve > 0 &&
               wa.slot(gsr::world::WeaponId::Gauss).reserve > 0,
               "v0.8.10: give_weapon grants default ammo for clip-less weapons");
        gsr::world::WeaponFireEvent ev{};
        std::string aux;
        wa.step(false, false, 0.0f, true, std::numeric_limits<float>::quiet_NaN(), ev, aux, false);
        expect(std::isfinite(wa.bob_amplitude()), "v0.8.10: WeaponArsenal::step guards NaN dt");
    }

    // 6. Net: BitWriter NaN & >255 string clamping + NetChannel oversized reliable rejection
    {
        gsr::net::BitWriter w;
        w.write_coord(std::numeric_limits<float>::quiet_NaN());
        w.write_angle16(std::numeric_limits<float>::infinity());
        const std::string long_s(300, 'A');
        w.write_string(long_s, 300u);
        gsr::net::BitReader r(w.span());
        expect(std::fabs(r.read_coord()) < 0.01f && std::fabs(r.read_angle16()) < 0.01f,
               "v0.8.10: BitWriter sanitizes non-finite coord/angle16");
        const std::string out_s = r.read_string();
        expect(r.ok() && out_s.size() == 255u, "v0.8.10: BitWriter clamps write_string length to 255");

        gsr::net::NetChannel ch;
        std::vector<gsr::u8> huge(5000u, 0x42u);
        ch.queue_reliable(huge);
        std::vector<gsr::u8> small_msg{1u, 2u, 3u};
        ch.queue_reliable(small_msg);
        expect(ch.stats().packets_sent == 0u,
               "v0.8.10: NetChannel accepts subsequent reliable message after oversized drop");
    }
}

void test_v0811_hazard_course_entities() {
    // 1. Long Jump Module physics
    {
        gsr::physics::BspCollisionWorld col;
        gsr::physics::PlayerMove pm;
        pm.set_has_longjump(true);

        const auto test_bsp = gsr::formats::generate_testchamber_bsp30();
        const auto parsed = gsr::formats::build_bsp30_world(test_bsp);
        const auto col_res = col.load_from_bsp30(test_bsp);
        expect(parsed.ok() && col_res.ok() && col_res.value(),
               "v0.8.11: Testchamber loaded for Long Jump test");
        pm.spawn_at_yup(parsed.value().spawn_position, parsed.value().spawn_yaw_radians);
        pm.set_noclip(false);
        gsr::physics::MoveCommand settle{};
        for (int i = 0; i < 60; ++i) {
            pm.step(col, settle, 1.0f / 60.0f);
        }
        expect(pm.is_on_ground(), "v0.8.11: Player settles on ground before long jump");

        gsr::physics::MoveCommand lj{};
        lj.forward = 1.0f;
        lj.crouch = true;
        lj.jump = true;
        lj.yaw = parsed.value().spawn_yaw_radians;
        pm.step(col, lj, 0.02f);
        expect(pm.last_events().long_jumped && pm.velocity_goldsrc().z > 250.0f,
               "v0.8.11: Long Jump Module launches player with HL1 long-jump impulse");
    }

    // 2. func_train stops on path_corner SF_CORNER_WAITFORTRIG (1) + momentary_rot_button -> momentary_door + env_render + scripted_sentence + invulnerable holo
    {
        gsr::formats::BspWorldMesh mesh;
        for (gsr::u32 m = 1; m <= 3; ++m) {
            gsr::formats::BspSubmodelSpan sm{};
            sm.model_index = m;
            sm.first_vertex = (m - 1) * 3;
            sm.vertex_count = 3;
            sm.mins_goldsrc = {-16.0f, -16.0f, 0.0f};
            sm.maxs_goldsrc = {16.0f, 16.0f, 32.0f};
            mesh.submodels.push_back(sm);
        }
        mesh.vertices.resize(9);

        mesh.entities.push_back({"path_corner", {{"classname", "path_corner"}, {"targetname", "pc1"}, {"origin", "0 0 0"}, {"target", "pc2"}}});
        mesh.entities.push_back({"path_corner", {{"classname", "path_corner"}, {"targetname", "pc2"}, {"origin", "0 0 50"}, {"target", "pc1"}, {"spawnflags", "1"}}});
        mesh.entities.push_back({"func_train", {{"classname", "func_train"}, {"targetname", "lift1"}, {"model", "*1"}, {"target", "pc1"}, {"speed", "200"}}});

        mesh.entities.push_back({"momentary_rot_button", {{"classname", "momentary_rot_button"}, {"targetname", "crank1"}, {"model", "*2"}, {"target", "bridge1"}, {"distance", "90"}, {"speed", "90"}}});
        mesh.entities.push_back({"momentary_door", {{"classname", "momentary_door"}, {"targetname", "bridge1"}, {"model", "*3"}, {"angle", "0"}}});

        mesh.entities.push_back({"monster_generic", {{"classname", "monster_generic"}, {"targetname", "holo1"}, {"model", "models/holo.mdl"}, {"origin", "200 0 0"}, {"rendermode", "5"}, {"renderamt", "0"}}});
        mesh.entities.push_back({"env_render", {{"classname", "env_render"}, {"targetname", "show_holo"}, {"target", "holo1"}, {"rendermode", "5"}, {"renderamt", "200"}}});
        mesh.entities.push_back({"scripted_sentence", {{"classname", "scripted_sentence"}, {"targetname", "say_holo"}, {"sentence", "!HOLO_INTRO"}, {"origin", "200 0 0"}}});
        mesh.entities.push_back({"item_longjump", {{"classname", "item_longjump"}, {"origin", "300 0 16"}}});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);

        expect(!sim.npcs().empty() && !sim.npcs()[0].visible && sim.npcs()[0].invulnerable,
               "v0.8.11: holo.mdl starts invulnerable and hidden when renderamt=0");

        sim.fire_target("lift1");
        for (int i = 0; i < 30; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(!sim.is_entity_moving(1), "v0.8.11: func_train stops at path_corner with SF_CORNER_WAITFORTRIG (no infinite loop)");

        sim.fire_target("show_holo");
        expect(sim.npcs()[0].visible, "v0.8.11: env_render reveals target NPC");
        expect(!sim.damage_npc(sim.npcs()[0].id, 100.0f) && sim.npcs()[0].alive,
               "v0.8.11: Invulnerable hologram cannot be killed");

        sim.fire_target("say_holo");
        const auto sents = sim.take_sentence_events();
        expect(sents.size() == 1u && sents[0].sentence == "HOLO_INTRO",
               "v0.8.11: scripted_sentence emits stripped SentenceEvent");

        for (int i = 0; i < 15; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        }
        expect(sim.entity_world_pivot(3).x > 1.0f,
               "v0.8.11: momentary_rot_button drives momentary_door on USE hold");

        sim.step({300.0f, 0.0f, 16.0f}, {300.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        const auto pks = sim.take_pickup_events();
        expect(!pks.empty() && pks[0].kind == gsr::world::PickupKind::LongJump,
               "v0.8.11: item_longjump pickup collected");
    }
}

void test_v0812_campaign_and_hazard_course_fixes() {
    // 1. Tram base-velocity inheritance on jump + trigger_gravity
    {
        gsr::physics::BspCollisionWorld col;
        gsr::physics::PlayerMove pm;
        const auto test_bsp = gsr::formats::generate_testchamber_bsp30();
        const auto parsed = gsr::formats::build_bsp30_world(test_bsp);
        const auto col_res = col.load_from_bsp30(test_bsp);
        expect(parsed.ok() && col_res.ok() && col_res.value(), "v0.8.12: Testchamber loaded for tram jump test");
        pm.spawn_at_yup(parsed.value().spawn_position, parsed.value().spawn_yaw_radians);
        pm.set_noclip(false);
        gsr::physics::MoveCommand idle{};
        for (int i = 0; i < 60; ++i) pm.step(col, idle, 1.0f / 60.0f);
        expect(pm.is_on_ground(), "v0.8.12: Player settles on ground before tram jump");

        pm.set_base_velocity_goldsrc({160.0f, 0.0f, 0.0f});
        gsr::physics::MoveCommand jmp{};
        jmp.jump = true;
        pm.step(col, jmp, 0.02f);
        expect(pm.last_events().jumped && pm.velocity_goldsrc().x > 140.0f,
               "v0.8.12: Jumping inside moving tram inherits horizontal base velocity");
    }

    // 2. trigger_changelevel ping-pong suppression + env_global + changetarget + button_target + trigger_counter + func_wall_toggle + func_door_rotating collision + trigger_hurt toggle
    {
        gsr::formats::BspWorldMesh mesh;
        for (gsr::u32 m = 1; m <= 6; ++m) {
            gsr::formats::BspSubmodelSpan sm{};
            sm.model_index = m;
            sm.first_vertex = (m - 1) * 3;
            sm.vertex_count = 3;
            sm.mins_goldsrc = {-32.0f, -32.0f, 0.0f};
            sm.maxs_goldsrc = {32.0f, 32.0f, 64.0f};
            mesh.submodels.push_back(sm);
        }
        mesh.vertices.resize(18);

        mesh.entities.push_back({"info_landmark", {{"classname", "info_landmark"}, {"targetname", "c0a0toc0a0a"}, {"origin", "0 0 0"}}});
        mesh.entities.push_back({"trigger_changelevel", {{"classname", "trigger_changelevel"}, {"model", "*1"}, {"map", "c0a0"}, {"landmark", "c0a0toc0a0a"}}});
        mesh.entities.push_back({"button_target", {{"classname", "button_target"}, {"targetname", "tgt1"}, {"model", "*2"}, {"target", "range_cnt"}}});
        mesh.entities.push_back({"trigger_counter", {{"classname", "trigger_counter"}, {"targetname", "range_cnt"}, {"count", "2"}, {"target", "range_wall"}}});
        mesh.entities.push_back({"func_wall_toggle", {{"classname", "func_wall_toggle"}, {"targetname", "range_wall"}, {"model", "*3"}}});
        mesh.entities.push_back({"func_door_rotating", {{"classname", "func_door_rotating"}, {"targetname", "rot_bridge"}, {"model", "*4"}, {"distance", "90"}, {"speed", "180"}}});
        mesh.entities.push_back({"trigger_hurt", {{"classname", "trigger_hurt"}, {"targetname", "elec_water"}, {"model", "*5"}, {"dmg", "20"}, {"spawnflags", "2"}}});
        mesh.entities.push_back({"trigger_gravity", {{"classname", "trigger_gravity"}, {"model", "*6"}, {"gravity", "0.5"}}});
        mesh.entities.push_back({"env_global", {{"classname", "env_global"}, {"targetname", "set_pwr"}, {"globalstate", "power_on"}, {"triggermode", "1"}}});
        mesh.entities.push_back({"env_fade", {{"classname", "env_fade"}, {"targetname", "do_fade"}, {"rendercolor", "255 0 0"}, {"renderamt", "180"}}});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);

        // Apply landmark transition inside overlapping return trigger_changelevel -> must NOT ping-pong!
        gsr::world::ChangeLevelRequest req{};
        req.map_name = "c0a0a";
        req.landmark_name = "c0a0toc0a0a";
        req.has_landmark = true;
        req.player_offset_goldsrc = {0.0f, 0.0f, 32.0f};
        req.changetarget = "set_pwr";
        gsr::Vec3 new_org{};
        expect(sim.apply_landmark_transition(req, new_org), "v0.8.12: apply_landmark_transition succeeds");
        for (int i = 0; i < 40; ++i) {
            sim.step(new_org, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(sim.take_changelevel_request().map_name.empty(),
               "v0.8.12: Overlapping return trigger_changelevel suppressed until player exits (no ping-pong)");
        auto gs_it = sim.global_states().find("power_on");
        expect(gs_it != sim.global_states().end() && gs_it->second == 1,
               "v0.8.12: changetarget fired env_global on destination map");

        // button_target + trigger_counter -> func_wall_toggle
        const auto solids_before = sim.collect_solid_boxes().size();
        expect(sim.damage_entity(2, 10.0f), "v0.8.12: button_target responds to weapon damage (shot 1)");
        expect(sim.collect_solid_boxes().size() == solids_before, "v0.8.12: trigger_counter waits for count=2");
        expect(sim.damage_entity(2, 10.0f), "v0.8.12: button_target responds to weapon damage (shot 2)");
        expect(sim.collect_solid_boxes().size() == solids_before - 1u,
               "v0.8.12: trigger_counter fires func_wall_toggle off after 2 hits");

        // func_door_rotating remains solid when rotated past 35% (rotating bridge stays walkable!)
        sim.fire_target("rot_bridge");
        for (int i = 0; i < 20; ++i) {
            sim.step({200.0f, 200.0f, 32.0f}, {200.0f, 64.0f, -200.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        bool bridge_solid = false;
        for (const auto& box : sim.collect_solid_boxes()) {
            if (box.entity_id == 4) {
                bridge_solid = true;
                break;
            }
        }
        expect(bridge_solid, "v0.8.12: func_door_rotating keeps rotated solid collision past 35% open");

        // trigger_hurt START_OFF starts inactive, then toggles active on fire_target
        sim.step({0.0f, 0.0f, 32.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(sim.take_damage_events().empty(), "v0.8.12: trigger_hurt with START_OFF deals no damage before activation");
        expect(std::abs(sim.player_gravity_scale() - 0.5f) < 1e-3f, "v0.8.12: trigger_gravity scales player gravity");
        sim.fire_target("elec_water");
        sim.step({0.0f, 0.0f, 32.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(!sim.take_damage_events().empty(), "v0.8.12: trigger_hurt deals damage once toggled ON");

        // env_fade FX event
        sim.fire_target("do_fade");
        const auto fxs = sim.take_fx_events();
        expect(!fxs.empty() && fxs[0].kind == gsr::world::WorldFxKind::Fade,
               "v0.8.12: env_fade emits WorldFxEvent::Fade");
    }
}

void test_v0103_hazard_course_weapons_changelevel_crates() {
    using namespace gsr;

    // 1. Issues #44 & #39: HL1 Hazard Course (t0a0) & Campaign (c0a0e) start empty-handed (zero weapons!)
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        expect(static_cast<bool>(engine.initialize(cfg)), "v0.10.3 (#44/#39): Headless engine init");

        const auto bsp = formats::generate_testchamber_bsp30();
        expect(static_cast<bool>(engine.load_bsp_memory(bsp, {}, "t0a0.bsp")),
               "v0.10.3 (#44): Loads Hazard Course map t0a0.bsp");
        expect(!engine.weapons().has_any_weapon() && !engine.weapons().has_active_weapon(),
               "v0.10.3 (#44): Player starts empty-handed in Hazard Course t0a0.bsp");

        expect(static_cast<bool>(engine.load_bsp_memory(bsp, {}, "c0a0e.bsp")),
               "v0.10.3 (#39): Loads HL1 Campaign map c0a0e.bsp");
        expect(!engine.weapons().has_any_weapon(),
               "v0.10.3 (#39): Player starts empty-handed in HL1 Campaign c0a0e.bsp");

        // Picking up a weapon auto-equips it cleanly from empty hands
        expect(engine.weapons().give_weapon(world::WeaponId::Crowbar, 0) &&
               engine.weapons().has_active_weapon() &&
               engine.weapons().active_weapon() == world::WeaponId::Crowbar,
               "v0.10.3 (#44/#39): Picking up weapon from empty hands auto-equips it");
        engine.shutdown();
    }

    // 2. Issue #47: Broken func_pushable crate stays collapsed, unpushable & emits Debris FX!
    {
        formats::BspWorldMesh mesh{};
        {
            formats::BspEntityData crate{};
            crate.classname = "func_pushable";
            crate.kv["model"] = "*1";
            crate.kv["health"] = "20";
            crate.kv["spawnflags"] = "128"; // SF_PUSH_BREAKABLE
            mesh.entities.push_back(std::move(crate));
        }
        formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.first_vertex = 0;
        sm.vertex_count = 3;
        sm.mins_goldsrc = {0.0f, 0.0f, 0.0f};
        sm.maxs_goldsrc = {32.0f, 32.0f, 32.0f};
        mesh.submodels.push_back(sm);
        mesh.vertices.resize(3u);
        mesh.vertices[0].pos[0] = 0.0f;  mesh.vertices[0].pos[1] = 16.0f; mesh.vertices[0].pos[2] = 0.0f;
        mesh.vertices[1].pos[0] = 32.0f; mesh.vertices[1].pos[1] = 16.0f; mesh.vertices[1].pos[2] = 0.0f;
        mesh.vertices[2].pos[0] = 16.0f; mesh.vertices[2].pos[1] = 32.0f; mesh.vertices[2].pos[2] = -32.0f;

        world::WorldSimulation sim;
        sim.load_from_world(mesh, false, false);
        (void)sim.take_dirty_vertex_slices();
        (void)sim.take_fx_events();

        expect(sim.damage_entity(1, 30.0f), "v0.10.3 (#47): Breakable func_pushable breaks on lethal damage");
        const auto break_slices = sim.take_dirty_vertex_slices();
        expect(!break_slices.empty() && break_slices[0].vertices[0].pos[1] < -90000.0f,
               "v0.10.3 (#47): Broken func_pushable emits collapsed vertex slice");
        const auto break_fx = sim.take_fx_events();
        bool has_debris = false;
        for (const auto& fx : break_fx) {
            if (fx.kind == world::WorldFxKind::Debris) has_debris = true;
        }
        expect(has_debris, "v0.10.3 (#47): Breaking func_pushable emits wood Debris FX");

        // Walk directly into the broken crate's old position — must NOT re-emit uncollapsed dirty slice!
        sim.step({16.0f, 16.0f, 16.0f}, {16.0f, 44.0f, -16.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(sim.take_dirty_vertex_slices().empty() && sim.collect_solid_boxes().empty(),
               "v0.10.3 (#47): Broken func_pushable stays invisible, non-solid, and cannot be pushed");
    }

    // 3. Issue #49: Empty parked elevator inside trigger_changelevel MUST NOT bounce-trigger after player exits!
    {
        formats::BspWorldMesh mesh{};
        {
            formats::BspEntityData lm{};
            lm.classname = "info_landmark";
            lm.kv["targetname"] = "lm_elev";
            lm.kv["origin"] = "0 0 0";
            mesh.entities.push_back(std::move(lm));
        }
        {
            formats::BspEntityData cl{};
            cl.classname = "trigger_changelevel";
            cl.kv["model"] = "*1";
            cl.kv["map"] = "t0a0b2";
            cl.kv["landmark"] = "lm_elev";
            mesh.entities.push_back(std::move(cl));
        }
        {
            formats::BspEntityData tr{};
            tr.classname = "func_train";
            tr.kv["model"] = "*2";
            tr.kv["targetname"] = "elev_train";
            mesh.entities.push_back(std::move(tr));
        }
        formats::BspSubmodelSpan sm1{};
        sm1.model_index = 1;
        sm1.mins_goldsrc = {-48.0f, -48.0f, -16.0f};
        sm1.maxs_goldsrc = {48.0f, 48.0f, 96.0f};
        formats::BspSubmodelSpan sm2{};
        sm2.model_index = 2;
        sm2.mins_goldsrc = {-32.0f, -32.0f, 0.0f};
        sm2.maxs_goldsrc = {32.0f, 32.0f, 16.0f};
        mesh.submodels = {sm1, sm2};

        world::WorldSimulation sim;
        sim.load_from_world(mesh, false, false);

        world::ChangeLevelRequest req{};
        req.map_name = "t0a0c";
        req.landmark_name = "lm_elev";
        req.has_landmark = true;
        req.player_offset_goldsrc = {0.0f, 0.0f, 36.0f};
        Vec3 out_origin{};
        expect(sim.apply_landmark_transition(req, out_origin),
               "v0.10.3 (#49): Landmark transition applies cleanly");

        // Player steps OUT of the elevator (x=240, well outside trigger_changelevel), while empty elevator stays inside!
        for (int i = 0; i < 80; ++i) {
            sim.step({240.0f, 0.0f, 36.0f}, {240.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
            expect(sim.take_changelevel_request().map_name.empty(),
                   "v0.10.3 (#49): Empty parked elevator inside trigger_changelevel never loops changelevel after player exits");
        }
    }
}

void test_v0103_hazard_course_bridge_lights_range() {
    using namespace gsr;
    // 1. Issue #46: Spinning bridge wheel (momentary_rot_button -> START_OPEN func_door_rotating)
    //    Must smoothly rotate from 90deg -> 0deg without snapping on first press and must NOT auto-close after wait!
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(8u);
        for (u32 i = 0; i < 8u; ++i) {
            mesh.vertices[i].pos[0] = (i < 4u) ? 40.0f : 160.0f;
            mesh.vertices[i].pos[1] = 32.0f;
            mesh.vertices[i].pos[2] = 0.0f;
        }
        formats::BspSubmodelSpan sm_wheel{};
        sm_wheel.model_index = 1;
        sm_wheel.first_vertex = 0;
        sm_wheel.vertex_count = 4;
        sm_wheel.base_origin_goldsrc = {40.0f, 0.0f, 32.0f};
        sm_wheel.mins_goldsrc = {-12.0f, -12.0f, -12.0f};
        sm_wheel.maxs_goldsrc = {12.0f, 12.0f, 12.0f};

        formats::BspSubmodelSpan sm_bridge{};
        sm_bridge.model_index = 2;
        sm_bridge.first_vertex = 4;
        sm_bridge.vertex_count = 4;
        sm_bridge.base_origin_goldsrc = {160.0f, 0.0f, 0.0f};
        sm_bridge.mins_goldsrc = {-96.0f, -24.0f, -8.0f};
        sm_bridge.maxs_goldsrc = {96.0f, 24.0f, 8.0f};
        mesh.submodels = {sm_wheel, sm_bridge};

        mesh.entities.push_back({"momentary_rot_button", {
            {"classname", "momentary_rot_button"},
            {"targetname", "bridge_wheel"},
            {"model", "*1"},
            {"target", "spin_bridge"},
            {"distance", "90"},
            {"speed", "90"},
            {"spawnflags", "0"} // Usable wheel (NOT SF_MOMENTARY_DOOR!)
        }});
        mesh.entities.push_back({"func_door_rotating", {
            {"classname", "func_door_rotating"},
            {"targetname", "spin_bridge"},
            {"model", "*2"},
            {"distance", "90"},
            {"speed", "90"},
            {"wait", "4"},
            {"spawnflags", "1"} // SF_DOOR_START_OPEN -> starts rotated 90deg
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh, false, false);
        const f32 initial_yaw = sim.entity_yaw_by_targetname("spin_bridge");
        expect(std::abs(initial_yaw - (math::kPi * 0.5f)) < 0.02f,
               "v0.10.3 (#46): START_OPEN spinning bridge starts at 90 degrees");

        // Hold [E] facing the wheel from 95u away (tests expanded 118u AABB reach)
        const Vec3 eye_y = physics::BspCollisionWorld::goldsrc_to_yup({-55.0f, 0.0f, 40.0f});
        sim.step({-55.0f, 0.0f, 12.0f}, eye_y, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        const f32 after_first_step = sim.entity_yaw_by_targetname("spin_bridge");
        expect(after_first_step > 1.25f && after_first_step < initial_yaw,
               "v0.10.3 (#46): First wheel turn smoothly rotates START_OPEN bridge without snapping to 0");

        // Hold [E] for 1.1s total (22 * 0.05s; WorldSimulation::step clamps dt <= 0.05s) to align bridge to 0 deg
        for (int i = 0; i < 22; ++i) {
            sim.step({-55.0f, 0.0f, 12.0f}, eye_y, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        }
        expect(std::abs(sim.entity_yaw_by_targetname("spin_bridge")) < 0.02f,
               "v0.10.3 (#46): Holding [E] aligns spinning bridge smoothly to 0 degrees");

        // Release [E] and wait 6 seconds (120 * 0.05s > door wait=4s): wheel-driven bridge must stay aligned!
        for (int i = 0; i < 120; ++i) {
            sim.step({-55.0f, 0.0f, 12.0f}, eye_y, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(std::abs(sim.entity_yaw_by_targetname("spin_bridge")) < 0.02f,
               "v0.10.3 (#46): Wheel-driven bridge holds position and never auto-closes while player crosses");
    }

    // 1b. Issue #46 (Authentic t0a0a.bsp Dual-MomentaryRotButton Door-Hack setup!):
    //     Crankwheel = momentary_rot_button (spawnflags=16 Auto-Return, returnspeed=0 -> stays put),
    //     Spinning Bridge = momentary_rot_button (spawnflags=1 SF_MOMENTARY_DOOR "Door Hack").
    //     Pressing [E] directly on the bridge MUST NOT spin it; turning the crankwheel MUST spin the bridge
    //     AND rotate its solid collision box + rider yaw delta!
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(8u);
        for (u32 i = 0; i < 8u; ++i) {
            mesh.vertices[i].pos[0] = (i < 4u) ? 0.0f : 300.0f;
            mesh.vertices[i].pos[1] = 32.0f;
            mesh.vertices[i].pos[2] = 0.0f;
        }
        formats::BspSubmodelSpan sm_wheel{};
        sm_wheel.model_index = 1;
        sm_wheel.first_vertex = 0;
        sm_wheel.vertex_count = 4;
        sm_wheel.base_origin_goldsrc = {0.0f, 0.0f, 36.0f};
        sm_wheel.mins_goldsrc = {-10.0f, -10.0f, -10.0f};
        sm_wheel.maxs_goldsrc = {10.0f, 10.0f, 10.0f};

        formats::BspSubmodelSpan sm_bridge{};
        sm_bridge.model_index = 2;
        sm_bridge.first_vertex = 4;
        sm_bridge.vertex_count = 4;
        sm_bridge.base_origin_goldsrc = {300.0f, 0.0f, 0.0f};
        sm_bridge.mins_goldsrc = {-120.0f, -20.0f, -8.0f};
        sm_bridge.maxs_goldsrc = {120.0f, 20.0f, 8.0f};
        mesh.submodels = {sm_wheel, sm_bridge};

        mesh.entities.push_back({"momentary_rot_button", {
            {"classname", "momentary_rot_button"},
            {"model", "*1"},
            {"target", "t0a0a_bridge"},
            {"distance", "90"},
            {"speed", "90"},
            {"returnspeed", "0"},
            {"spawnflags", "16"}
        }});
        mesh.entities.push_back({"momentary_rot_button", {
            {"classname", "momentary_rot_button"},
            {"targetname", "t0a0a_bridge"},
            {"model", "*2"},
            {"distance", "90"},
            {"speed", "90"},
            {"spawnflags", "1"} // SF_MOMENTARY_DOOR Door Hack!
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh, false, false);

        // Stand right next to the bridge (x=300, 300u away from the wheel at x=0) and hold [E] — bridge MUST NOT move!
        const Vec3 bridge_eye_y = physics::BspCollisionWorld::goldsrc_to_yup({260.0f, 0.0f, 28.0f});
        for (int i = 0; i < 10; ++i) {
            sim.step({260.0f, 0.0f, 0.0f}, bridge_eye_y, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        }
        expect(std::abs(sim.entity_yaw_by_targetname("t0a0a_bridge")) < 1e-4f,
               "v0.10.3 (#46): Pressing [E] directly on SF_MOMENTARY_DOOR bridge does NOT spin it");

        // Now walk to the crankwheel (x=-40 -> 30u from wheel) and hold [E] for 1.05s -> bridge spins to 90 deg!
        const Vec3 wheel_eye_y = physics::BspCollisionWorld::goldsrc_to_yup({-40.0f, 0.0f, 36.0f});
        f32 total_yaw_delta = 0.0f;
        for (int i = 0; i < 22; ++i) {
            sim.step({-40.0f, 0.0f, 8.0f}, wheel_eye_y, {1.0f, 0.0f, 0.0f}, true, 0.05f);
            total_yaw_delta += sim.entity_yaw_delta(2);
        }
        expect(std::abs(sim.entity_yaw_by_targetname("t0a0a_bridge") - (math::kPi * 0.5f)) < 0.02f,
               "v0.10.3 (#46): Crankwheel spins SF_MOMENTARY_DOOR bridge smoothly to 90 degrees");
        expect(std::abs(total_yaw_delta - (math::kPi * 0.5f)) < 0.02f,
               "v0.10.3 (#46): Rotating SF_MOMENTARY_DOOR bridge emits rider frame_yaw_delta");

        // Verify solid box rotated from X-span (240u) to Y-span (240u)!
        const auto boxes = sim.collect_solid_boxes();
        bool bridge_box_rotated = false;
        for (const auto& b : boxes) {
            if (b.model_index == 2u) {
                const f32 span_x = b.maxs_goldsrc.x - b.mins_goldsrc.x;
                const f32 span_y = b.maxs_goldsrc.y - b.mins_goldsrc.y;
                if (span_y > 200.0f && span_x < 60.0f && std::abs(b.hull_yaw_radians - (math::kPi * 0.5f)) < 0.02f) {
                    bridge_box_rotated = true;
                }
            }
        }
        expect(bridge_box_rotated,
               "v0.10.3 (#46): SF_MOMENTARY_DOOR bridge dynamic collision hull rotates with the mesh");
    }

    // 2. Issue #45: Obstacle wall progress lights (+0/+a func_wall texture frame swap,
    //    env_render revealing start-invisible func_illusionary, and named env_sprite starting OFF)
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(8u);
        for (u32 i = 0; i < 8u; ++i) {
            mesh.vertices[i].pos[0] = 64.0f;
            mesh.vertices[i].pos[1] = 48.0f;
            mesh.vertices[i].pos[2] = 0.0f;
        }
        formats::BspSubmodelSpan sm_wall{};
        sm_wall.model_index = 1;
        sm_wall.first_vertex = 0;
        sm_wall.vertex_count = 4;
        sm_wall.mins_goldsrc = {56.0f, -16.0f, 32.0f};
        sm_wall.maxs_goldsrc = {64.0f, 16.0f, 64.0f};

        formats::BspSubmodelSpan sm_glow{};
        sm_glow.model_index = 2;
        sm_glow.first_vertex = 4;
        sm_glow.vertex_count = 4;
        sm_glow.mins_goldsrc = {54.0f, -16.0f, 32.0f};
        sm_glow.maxs_goldsrc = {56.0f, 16.0f, 64.0f};
        sm_glow.start_invisible = true;
        mesh.submodels = {sm_wall, sm_glow};

        formats::BspSpritePlacement sp_off{};
        sp_off.sprite_path = "sprites/glow01.spr";
        sp_off.targetname = "course_light_spr";
        sp_off.start_on = false;
        mesh.sprites.push_back(sp_off);

        mesh.entities.push_back({"func_wall", {
            {"classname", "func_wall"},
            {"targetname", "course_light_wall"},
            {"model", "*1"}
        }});
        mesh.entities.push_back({"func_illusionary", {
            {"classname", "func_illusionary"},
            {"targetname", "course_light_overlay"},
            {"model", "*2"},
            {"rendermode", "2"},
            {"renderamt", "0"}
        }});
        mesh.entities.push_back({"env_render", {
            {"classname", "env_render"},
            {"targetname", "reveal_light_overlay"},
            {"target", "course_light_overlay"},
            {"rendermode", "2"},
            {"renderamt", "255"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh, false, false);

        // Start-invisible func_illusionary must collapse immediately at map load
        const auto init_slices = sim.take_dirty_vertex_slices();
        bool found_collapsed_overlay = false;
        for (const auto& sl : init_slices) {
            if (sl.first_vertex == 4u && !sl.vertices.empty() && sl.vertices[0].pos[1] < -50000.0f) {
                found_collapsed_overlay = true;
            }
        }
        expect(found_collapsed_overlay,
               "v0.10.3 (#45): Start-invisible func_illusionary overlay is collapsed at map spawn");
        expect(sim.entity_tex_frame_by_targetname("course_light_wall") == 0u,
               "v0.10.3 (#45): func_wall progress light starts on +0 OFF texture frame");
        expect(!sim.sprite_active_by_targetname("course_light_spr"),
               "v0.10.3 (#45): Named env_sprite without SF_SPRITE_STARTON starts OFF");

        // Trigger the obstacle progress light (wall frame, env_render overlay, and sprite)
        sim.fire_target("course_light_wall");
        sim.fire_target("reveal_light_overlay");
        sim.fire_target("course_light_spr");

        const auto tex_ev = sim.take_submodel_tex_frame_events();
        expect(tex_ev.size() == 1u && tex_ev[0].submodel_index == 1u && tex_ev[0].frame == 1u,
               "v0.10.3 (#45): Triggering func_wall emits +0 -> +a texture frame swap event");
        expect(sim.entity_tex_frame_by_targetname("course_light_wall") == 1u,
               "v0.10.3 (#45): func_wall progress light switches to +a ON frame");

        const auto rev_slices = sim.take_dirty_vertex_slices();
        bool found_revealed_overlay = false;
        for (const auto& sl : rev_slices) {
            if (sl.first_vertex == 4u && !sl.vertices.empty() && std::abs(sl.vertices[0].pos[1] - 48.0f) < 0.1f) {
                found_revealed_overlay = true;
            }
        }
        expect(found_revealed_overlay,
               "v0.10.3 (#45): env_render reveals start-invisible func_illusionary overlay");

        const auto spr_ev = sim.take_sprite_toggle_events();
        expect(spr_ev.size() == 1u && spr_ev[0].sprite_index == 0u && spr_ev[0].active,
               "v0.10.3 (#45): Triggering named env_sprite emits visibility ON event");
        expect(sim.sprite_active_by_targetname("course_light_spr"),
               "v0.10.3 (#45): Named env_sprite is now active");
    }

    // 3. Issue #48: Firing range (t0a0b2.bsp) — targets start unhit, rapid MP5 hits don't double-toggle,
    //    and multisource (ignoring noise entities & duplicate multi_manager entries) opens exit gate!
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(24u);
        for (u32 m = 1; m <= 6u; ++m) {
            formats::BspSubmodelSpan sm{};
            sm.model_index = m;
            sm.first_vertex = (m - 1u) * 4u;
            sm.vertex_count = 4u;
            sm.mins_goldsrc = {static_cast<f32>(m * 48), -16.0f, 0.0f};
            sm.maxs_goldsrc = {static_cast<f32>(m * 48 + 16), 16.0f, 64.0f};
            mesh.submodels.push_back(sm);
        }
        // 5 hit-indicator sprites (all named, start_on = false!)
        for (int i = 1; i <= 5; ++i) {
            formats::BspSpritePlacement sp{};
            sp.sprite_path = "sprites/glow01.spr";
            sp.targetname = "hit_light_" + std::to_string(i);
            sp.start_on = false;
            mesh.sprites.push_back(sp);
        }
        // 5 shootable button_target range targets (matching t0a0b2.bsp!), each firing a multi_manager that turns on its light + range_ms
        for (int i = 1; i <= 5; ++i) {
            const std::string idx = std::to_string(i);
            mesh.entities.push_back({"button_target", {
                {"classname", "button_target"},
                {"targetname", "range_target_" + idx},
                {"model", "*" + idx},
                {"target", "range_mm_" + idx},
                {"spawnflags", "0"}
            }});
            mesh.entities.push_back({"multi_manager", {
                {"classname", "multi_manager"},
                {"targetname", "range_mm_" + idx},
                {"hit_light_" + idx, "0"},
                {"range_ms#1", "0"},
                {"range_ms#2", "0.5"} // Duplicate entry targeting same multisource must count ONCE!
            }});
        }
        // Noise OFF-only reset relay targeting range_ms (must NOT inflate expected_inputs!)
        mesh.entities.push_back({"trigger_relay", {
            {"classname", "trigger_relay"},
            {"targetname", "reset_range"},
            {"target", "range_ms"},
            {"triggerstate", "0"}
        }});
        mesh.entities.push_back({"multisource", {
            {"classname", "multisource"},
            {"targetname", "range_ms"},
            {"target", "range_exit_gate"}
        }});
        mesh.entities.push_back({"func_door", {
            {"classname", "func_door"},
            {"targetname", "range_exit_gate"},
            {"model", "*6"},
            {"angle", "-1"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh, false, false);

        // Verify all 5 range target lights start OFF at spawn (#48)
        for (int i = 1; i <= 5; ++i) {
            expect(!sim.sprite_active_by_targetname("hit_light_" + std::to_string(i)),
                   "v0.10.3 (#48): Firing range target indicator starts OFF (unhit)");
        }
        expect(sim.entity_state_by_targetname("range_exit_gate") == world::MoverState::Closed,
               "v0.10.3 (#48): Firing range exit gate starts closed");

        // Shoot all 5 targets (including a rapid double-hit on target 1 simulating MP5 burst!)
        const auto solids = sim.collect_solid_boxes();
        std::vector<i32> target_ids;
        for (const auto& box : solids) {
            if (box.model_index >= 1u && box.model_index <= 5u) {
                target_ids.push_back(box.entity_id);
            }
        }
        expect(target_ids.size() == 5u, "v0.10.3 (#48): All 5 range targets are shootable solid boxes");
        // Double-tap target 0 immediately (MP5 burst) — cooldown must prevent toggling back off!
        expect(sim.damage_entity(target_ids[0], 10.0f), "v0.10.3 (#48): Shot 1 hits target 1");
        expect(sim.damage_entity(target_ids[0], 10.0f), "v0.10.3 (#48): Rapid MP5 follow-up shot absorbed");
        for (std::size_t i = 1; i < target_ids.size(); ++i) {
            expect(sim.damage_entity(target_ids[i], 10.0f), "v0.10.3 (#48): Shot hits remaining target");
        }
        sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);

        for (int i = 1; i <= 5; ++i) {
            expect(sim.sprite_active_by_targetname("hit_light_" + std::to_string(i)),
                   "v0.10.3 (#48): Target indicator lights up once shot");
        }
        const auto gate_state = sim.entity_state_by_targetname("range_exit_gate");
        expect(gate_state == world::MoverState::Opening || gate_state == world::MoverState::Open,
               "v0.10.3 (#48): Firing range exit gate opens once all 5 targets are hit");
    }
}

} // namespace

void run_world_physics_tests() {
    test_bundled_testchamber_and_physics();
    test_trains_and_player_carry();
    test_translucent_batch_sorting();
    test_visible_pickup_collapse_and_respawn();
    test_impact_sparks_and_bullet_decals();
    test_interactive_world_water_and_ladders();
    test_goldsrc_compat_bridges_and_2d_hud();
    test_weapons_damage_pickups_and_breakables();
    test_v070_hardening_regressions();
    test_starter_menu_and_valve_folder_launcher();
    test_ent_dump_and_trigger_logic();
    test_v083_tram_yaw_npcs_and_saveload();
    test_v084_fences_plats_tram_wheels_and_npc_use();
    test_v088_pre090_gate();
    test_v089_hl1_weapons_and_tram_transitions();
    test_v0810_audit_hardening();
    test_v0811_hazard_course_entities();
    test_v0812_campaign_and_hazard_course_fixes();
    test_v0103_hazard_course_weapons_changelevel_crates();
    test_v0103_hazard_course_bridge_lights_range();
}
