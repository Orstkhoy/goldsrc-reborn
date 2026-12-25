// Regression tests for Half-Life 1 campaign logic entities: multisource (F05) and trigger_auto (F06).

#include "test_harness.hpp"

#include <string>

using namespace gsr;

namespace {

formats::BspSubmodelSpan make_box_submodel(u32 model_index, Vec3 mins, Vec3 maxs, u32 first_vertex) {
    formats::BspSubmodelSpan sm{};
    sm.model_index = model_index;
    sm.first_vertex = first_vertex;
    sm.vertex_count = 3u;
    sm.mins_goldsrc = mins;
    sm.maxs_goldsrc = maxs;
    return sm;
}

void test_multisource_and_logic_with_globalstate() {
    formats::BspWorldMesh mesh{};
    mesh.vertices.resize(9u);
    mesh.submodels.push_back(make_box_submodel(1u, {-16.0f, -16.0f, 0.0f}, {16.0f, 16.0f, 64.0f}, 0u));
    mesh.submodels.push_back(make_box_submodel(2u, {48.0f, -16.0f, 0.0f}, {80.0f, 16.0f, 64.0f}, 3u));
    mesh.submodels.push_back(make_box_submodel(3u, {112.0f, -16.0f, 0.0f}, {144.0f, 16.0f, 64.0f}, 6u));

    mesh.entities.push_back({"func_button", {
        {"classname", "func_button"}, {"targetname", "btn_power"}, {"model", "*1"},
        {"target", "ms_gate"}, {"spawnflags", "32"} // TOGGLE
    }});
    mesh.entities.push_back({"multisource", {
        {"classname", "multisource"}, {"targetname", "ms_gate"},
        {"globalstate", "reactor_online"}, {"target", "door_auto"}
    }});
    mesh.entities.push_back({"func_door", {
        {"classname", "func_door"}, {"targetname", "door_master"}, {"model", "*2"},
        {"master", "ms_gate"}, {"spawnflags", "256"} // USE_ONLY
    }});
    mesh.entities.push_back({"func_door", {
        {"classname", "func_door"}, {"targetname", "door_auto"}, {"model", "*3"}
    }});
    mesh.entities.push_back({"env_global", {
        {"classname", "env_global"}, {"targetname", "set_reactor_on"},
        {"globalstate", "reactor_online"}, {"triggermode", "1"}
    }});
    mesh.entities.push_back({"env_global", {
        {"classname", "env_global"}, {"targetname", "set_reactor_off"},
        {"globalstate", "reactor_online"}, {"triggermode", "0"}
    }});

    world::WorldSimulation sim;
    sim.load_from_world(mesh);

    // 1. Global ON alone (button unpressed) must NOT unlock a multisource that expects 1 input.
    sim.fire_target("set_reactor_on");
    sim.fire_target("door_master");
    expect(sim.entity_state_by_targetname("door_master") == world::MoverState::Closed,
           "F05: multisource stays locked when globalstate is ON but button input is unpressed");

    // 2. Button pressed while globalstate is OFF must NOT unlock or fire multisource target.
    sim.fire_target("set_reactor_off");
    sim.fire_target("btn_power");
    sim.fire_target("door_master");
    expect(sim.entity_state_by_targetname("door_master") == world::MoverState::Closed,
           "F05: multisource stays locked when button is pressed but globalstate is OFF");
    expect(sim.entity_state_by_targetname("door_auto") == world::MoverState::Closed,
           "F05: multisource does not fire its target while globalstate is OFF");

    // 3. Turning globalstate ON while button is already pressed unlocks master-gated door.
    sim.fire_target("set_reactor_on");
    sim.fire_target("door_master");
    expect(sim.entity_state_by_targetname("door_master") == world::MoverState::Opening,
           "F05: multisource unlocks once BOTH input and globalstate are active");
}

void test_multisource_zero_inputs_global_only_and_killtarget() {
    formats::BspWorldMesh mesh{};
    mesh.vertices.resize(6u);
    mesh.submodels.push_back(make_box_submodel(1u, {0.0f, 0.0f, 0.0f}, {32.0f, 32.0f, 64.0f}, 0u));
    mesh.submodels.push_back(make_box_submodel(2u, {64.0f, 0.0f, 0.0f}, {96.0f, 32.0f, 64.0f}, 3u));

    mesh.entities.push_back({"multisource", {
        {"classname", "multisource"}, {"targetname", "ms_global_only"}, {"globalstate", "clearance"}
    }});
    mesh.entities.push_back({"func_door", {
        {"classname", "func_door"}, {"targetname", "door_global"}, {"model", "*1"}, {"master", "ms_global_only"}
    }});
    mesh.entities.push_back({"env_global", {
        {"classname", "env_global"}, {"targetname", "grant_clearance"},
        {"globalstate", "clearance"}, {"triggermode", "1"}
    }});

    mesh.entities.push_back({"multisource", {
        {"classname", "multisource"}, {"targetname", "ms_killable"}, {"globalstate", "never_set"}
    }});
    mesh.entities.push_back({"func_door", {
        {"classname", "func_door"}, {"targetname", "door_killable"}, {"model", "*2"}, {"master", "ms_killable"}
    }});
    mesh.entities.push_back({"trigger_relay", {
        {"classname", "trigger_relay"}, {"targetname", "unlock_by_kill"}, {"killtarget", "ms_killable"}
    }});

    world::WorldSimulation sim;
    sim.load_from_world(mesh);

    sim.fire_target("door_global");
    expect(sim.entity_state_by_targetname("door_global") == world::MoverState::Closed,
           "F05: zero-input multisource stays locked while globalstate is OFF");
    sim.fire_target("grant_clearance");
    sim.fire_target("door_global");
    expect(sim.entity_state_by_targetname("door_global") == world::MoverState::Opening,
           "F05: zero-input multisource unlocks once its globalstate is ON");

    // Matches HL1 UTIL_IsMasterTriggered (dlls/util.cpp): removing a master via killtarget unlocks its dependents,
    // and the killed state survives save/load.
    sim.fire_target("door_killable");
    expect(sim.entity_state_by_targetname("door_killable") == world::MoverState::Closed,
           "F05: killable multisource initially locks door");
    sim.fire_target("unlock_by_kill");

    std::string saved;
    sim.serialize_state(saved);
    world::WorldSimulation restored;
    restored.load_from_world(mesh);
    restored.deserialize_state(saved);
    restored.fire_target("door_killable");
    expect(restored.entity_state_by_targetname("door_killable") == world::MoverState::Opening,
           "F05: killtarget'd multisource stays removed across save/load");
}

void test_multisource_save_preserves_active_callers() {
    formats::BspWorldMesh mesh{};
    mesh.vertices.resize(9u);
    mesh.submodels.push_back(make_box_submodel(1u, {0.0f, 0.0f, 0.0f}, {16.0f, 16.0f, 32.0f}, 0u));
    mesh.submodels.push_back(make_box_submodel(2u, {48.0f, 0.0f, 0.0f}, {64.0f, 16.0f, 32.0f}, 3u));
    mesh.submodels.push_back(make_box_submodel(3u, {96.0f, 0.0f, 0.0f}, {128.0f, 16.0f, 64.0f}, 6u));

    mesh.entities.push_back({"func_button", {
        {"classname", "func_button"}, {"targetname", "sw_a"}, {"model", "*1"},
        {"target", "ms_pair"}, {"speed", "500"}, {"wait", "0.1"}
    }});
    mesh.entities.push_back({"func_button", {
        {"classname", "func_button"}, {"targetname", "sw_b"}, {"model", "*2"},
        {"target", "ms_pair"}, {"speed", "500"}, {"wait", "0.1"}
    }});
    mesh.entities.push_back({"multisource", {
        {"classname", "multisource"}, {"targetname", "ms_pair"}, {"target", "vault_door"}
    }});
    mesh.entities.push_back({"func_door", {
        {"classname", "func_door"}, {"targetname", "vault_door"}, {"model", "*3"}
    }});

    world::WorldSimulation sim;
    sim.load_from_world(mesh);

    // Press button A once and wait for it to return to rest so it can be pressed again.
    sim.fire_target("sw_a");
    for (int i = 0; i < 30; ++i) {
        sim.step({-200.0f, 0.0f, 36.0f}, {-200.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
    }
    expect(sim.entity_state_by_targetname("vault_door") == world::MoverState::Closed,
           "F05: vault door stays closed with only 1 of 2 multisource inputs active");

    std::string saved;
    sim.serialize_state(saved);

    world::WorldSimulation restored;
    restored.load_from_world(mesh);
    restored.deserialize_state(saved);

    // Pressing button A again after loading must toggle A OFF (not double-count A to 2).
    restored.fire_target("sw_a");
    for (int i = 0; i < 30; ++i) {
        restored.step({-200.0f, 0.0f, 36.0f}, {-200.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
    }
    expect(restored.entity_state_by_targetname("vault_door") == world::MoverState::Closed,
           "F05: re-pressing the same button after save/load toggles it off instead of double-counting");

    // Pressing A and B together now opens the vault door.
    restored.fire_target("sw_a");
    restored.fire_target("sw_b");
    expect(restored.entity_state_by_targetname("vault_door") == world::MoverState::Opening,
           "F05: pressing both distinct buttons after save/load opens the vault door");
}

void test_trigger_auto_after_landmark_transition_globals() {
    // Map A sets global "bridge_power" = 1 and triggers changelevel to Map B.
    formats::BspWorldMesh mapA{};
    mapA.vertices.resize(3u);
    mapA.submodels.push_back(make_box_submodel(1u, {-64.0f, -64.0f, 0.0f}, {64.0f, 64.0f, 128.0f}, 0u));
    mapA.entities.push_back({"info_landmark", {{"classname", "info_landmark"}, {"targetname", "lm_ab"}, {"origin", "0 0 0"}}});
    mapA.entities.push_back({"env_global", {
        {"classname", "env_global"}, {"targetname", "enable_bridge"},
        {"globalstate", "bridge_power"}, {"triggermode", "1"}
    }});
    mapA.entities.push_back({"trigger_changelevel", {
        {"classname", "trigger_changelevel"}, {"targetname", "go_b"},
        {"model", "*1"}, {"map", "map_b"}, {"landmark", "lm_ab"}, {"spawnflags", "2"}
    }});

    world::WorldSimulation simA;
    simA.load_from_world(mapA);
    simA.fire_target("enable_bridge");
    simA.fire_target("go_b");
    const auto req = simA.take_changelevel_request();
    expect(req.map_name == "map_b" && req.global_states.count("bridge_power") == 1u &&
           req.global_states.at("bridge_power") == 1,
           "F06: changelevel request carries global_states from Map A");

    // Map B has:
    //  - a trigger_auto guarded by globalstate "bridge_power" opening door_d
    //  - an unconditional toggle trigger_auto on sprite_once (must fire once, never double-toggle across transition)
    formats::BspWorldMesh mapB{};
    mapB.vertices.resize(3u);
    mapB.submodels.push_back(make_box_submodel(1u, {100.0f, -32.0f, 0.0f}, {132.0f, 32.0f, 96.0f}, 0u));
    formats::BspSpritePlacement sp{};
    sp.sprite_path = "sprites/glow01.spr";
    sp.targetname = "sprite_once";
    sp.start_on = false;
    mapB.sprites.push_back(sp);
    mapB.entities.push_back({"info_landmark", {{"classname", "info_landmark"}, {"targetname", "lm_ab"}, {"origin", "500 0 0"}}});
    mapB.entities.push_back({"func_door", {{"classname", "func_door"}, {"targetname", "door_d"}, {"model", "*1"}}});
    mapB.entities.push_back({"trigger_auto", {
        {"classname", "trigger_auto"}, {"globalstate", "bridge_power"},
        {"target", "door_d"}, {"triggerstate", "1"}, {"spawnflags", "1"}
    }});
    mapB.entities.push_back({"trigger_auto", {
        {"classname", "trigger_auto"}, {"target", "sprite_once"}, {"triggerstate", "2"}
    }});

    // Direct WorldSimulation path (load_from_world then apply_landmark_transition)
    {
        world::WorldSimulation simB;
        simB.load_from_world(mapB);
        expect(simB.entity_state_by_targetname("door_d") == world::MoverState::Closed,
               "F06: global-gated trigger_auto does not fire before transition globals arrive");
        expect(simB.sprite_active_by_targetname("sprite_once"),
               "F06: unconditional trigger_auto fires on initial load");

        Vec3 out_pos{};
        expect(simB.apply_landmark_transition(req, out_pos), "F06: landmark transition succeeds");
        expect(simB.entity_state_by_targetname("door_d") == world::MoverState::Opening,
               "F06: global-gated trigger_auto fires once transition copies global_states");
        expect(simB.sprite_active_by_targetname("sprite_once"),
               "F06: unconditional toggle trigger_auto does not double-fire on transition");
    }

    // Deferred transition path (as used by Engine::load_bsp_memory): Map A's OFF global overrides Map B's initialstate=1
    {
        formats::BspWorldMesh mapB_override = mapB;
        mapB_override.entities.push_back({"env_global", {
            {"classname", "env_global"}, {"globalstate", "bridge_power"},
            {"initialstate", "1"}, {"spawnflags", "1"}
        }});
        world::ChangeLevelRequest off_req = req;
        off_req.global_states["bridge_power"] = 0;

        world::WorldSimulation simB;
        simB.load_from_world(mapB_override, false, false, /*defer_auto_triggers=*/true);
        expect(simB.entity_state_by_targetname("door_d") == world::MoverState::Closed,
               "F06: deferred load holds trigger_auto until transition globals are applied");
        Vec3 out_pos{};
        expect(simB.apply_landmark_transition(off_req, out_pos), "F06: deferred landmark transition succeeds");
        expect(simB.entity_state_by_targetname("door_d") == world::MoverState::Closed,
               "F06: transitioned OFF global prevents trigger_auto from firing even when Map B env_global has initialstate=1");
        expect(simB.sprite_active_by_targetname("sprite_once"),
               "F06: deferred unconditional trigger_auto still fires after transition");
    }
}

void test_trigger_auto_state_killtarget_delay_and_fireonce() {
    formats::BspWorldMesh mesh{};
    mesh.vertices.resize(6u);
    mesh.submodels.push_back(make_box_submodel(1u, {0.0f, 0.0f, 0.0f}, {32.0f, 32.0f, 64.0f}, 0u));
    mesh.submodels.push_back(make_box_submodel(2u, {64.0f, 0.0f, 0.0f}, {96.0f, 32.0f, 64.0f}, 3u));

    formats::BspSpritePlacement sp_off{};
    sp_off.sprite_path = "sprites/glow01.spr";
    sp_off.targetname = "spr_start_on";
    sp_off.start_on = true;
    mesh.sprites.push_back(sp_off);

    formats::BspSpritePlacement sp_once{};
    sp_once.sprite_path = "sprites/glow01.spr";
    sp_once.targetname = "spr_fireonce";
    sp_once.start_on = false;
    mesh.sprites.push_back(sp_once);

    formats::BspSpritePlacement sp_repeat{};
    sp_repeat.sprite_path = "sprites/glow01.spr";
    sp_repeat.targetname = "spr_repeat";
    sp_repeat.start_on = false;
    mesh.sprites.push_back(sp_repeat);

    mesh.entities.push_back({"func_wall", {{"classname", "func_wall"}, {"targetname", "doomed_wall"}, {"model", "*1"}}});
    mesh.entities.push_back({"func_door", {{"classname", "func_door"}, {"targetname", "door_delayed"}, {"model", "*2"}}});

    // triggerstate=0 (USE_OFF) turns start-on sprite OFF.
    mesh.entities.push_back({"trigger_auto", {
        {"classname", "trigger_auto"}, {"target", "spr_start_on"}, {"triggerstate", "0"}, {"spawnflags", "1"}
    }});
    // killtarget-only with delay=0.1s removes doomed_wall after delay (not before).
    mesh.entities.push_back({"trigger_auto", {
        {"classname", "trigger_auto"}, {"killtarget", "doomed_wall"}, {"delay", "0.1"}, {"spawnflags", "1"}
    }});
    // SF_AUTO_FIREONCE (flag 1) toggle vs repeatable (flag 0) toggle across save/load.
    mesh.entities.push_back({"trigger_auto", {
        {"classname", "trigger_auto"}, {"target", "spr_fireonce"}, {"triggerstate", "2"}, {"spawnflags", "1"}
    }});
    mesh.entities.push_back({"trigger_auto", {
        {"classname", "trigger_auto"}, {"target", "spr_repeat"}, {"triggerstate", "2"}, {"spawnflags", "0"}
    }});

    world::WorldSimulation sim;
    sim.load_from_world(mesh);

    expect(!sim.sprite_active_by_targetname("spr_start_on"),
           "F06: trigger_auto with triggerstate=0 turns start-on target OFF");
    expect(sim.sprite_active_by_targetname("spr_fireonce"),
           "F06: SF_AUTO_FIREONCE trigger_auto fires on initial load");
    expect(sim.sprite_active_by_targetname("spr_repeat"),
           "F06: repeatable trigger_auto fires on initial load");

    auto has_model1_solid = [](const world::WorldSimulation& s) {
        for (const auto& box : s.collect_solid_boxes()) {
            if (box.model_index == 1u) return true;
        }
        return false;
    };
    expect(has_model1_solid(sim), "F06: delayed trigger_auto killtarget waits until delay elapses");

    sim.step({-200.0f, 0.0f, 36.0f}, {-200.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
    sim.step({-200.0f, 0.0f, 36.0f}, {-200.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
    sim.step({-200.0f, 0.0f, 36.0f}, {-200.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
    expect(!has_model1_solid(sim), "F06: delayed trigger_auto killtarget removes target after delay");

    // Save & restore: SF_AUTO_FIREONCE must NOT fire again; non-FIREONCE re-fires on restore.
    std::string saved;
    sim.serialize_state(saved);
    world::WorldSimulation restored;
    restored.load_from_world(mesh);
    restored.deserialize_state(saved);

    expect(restored.sprite_active_by_targetname("spr_fireonce"),
           "F06: SF_AUTO_FIREONCE trigger_auto does not re-fire on restore");
    expect(!restored.sprite_active_by_targetname("spr_repeat"),
           "F06: non-FIREONCE trigger_auto re-fires on restore");
}

void test_engine_transition_defers_trigger_auto() {
    auto patch_entities = [](std::string ents) {
        ents.push_back('\0');
        auto bsp = formats::generate_testchamber_bsp30();
        write_le<i32>(bsp, 4u, static_cast<i32>(bsp.size()));
        write_le<i32>(bsp, 8u, static_cast<i32>(ents.size()));
        bsp.insert(bsp.end(), ents.begin(), ents.end());
        return bsp;
    };

    // Map A: trigger_auto sets global "reactor_on" = 1 via env_global, and player spawns inside trigger_changelevel -> f06_b.
    const auto bsp_a = patch_entities(
        "{\n\"classname\" \"worldspawn\"\n}\n"
        "{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 -300 36\"\n}\n"
        "{\n\"classname\" \"info_landmark\"\n\"targetname\" \"lm_f06\"\n\"origin\" \"0 -300 0\"\n}\n"
        "{\n\"classname\" \"env_global\"\n\"targetname\" \"set_reactor\"\n\"globalstate\" \"reactor_on\"\n\"triggermode\" \"1\"\n}\n"
        "{\n\"classname\" \"trigger_auto\"\n\"target\" \"set_reactor\"\n\"spawnflags\" \"1\"\n}\n"
        "{\n\"classname\" \"trigger_changelevel\"\n\"model\" \"*6\"\n\"origin\" \"128 -164 0\"\n\"map\" \"f06_b\"\n\"landmark\" \"lm_f06\"\n}\n"
    );

    // Map B: trigger_auto checks globalstate "reactor_on" and opens door_b.
    const auto bsp_b = patch_entities(
        "{\n\"classname\" \"worldspawn\"\n}\n"
        "{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 -300 36\"\n}\n"
        "{\n\"classname\" \"info_landmark\"\n\"targetname\" \"lm_f06\"\n\"origin\" \"0 -300 0\"\n}\n"
        "{\n\"classname\" \"func_door\"\n\"targetname\" \"door_b\"\n\"model\" \"*2\"\n\"origin\" \"0 0 0\"\n\"speed\" \"200\"\n}\n"
        "{\n\"classname\" \"trigger_auto\"\n\"globalstate\" \"reactor_on\"\n\"target\" \"door_b\"\n\"triggerstate\" \"1\"\n\"spawnflags\" \"1\"\n}\n"
    );

    runtime::Engine engine;
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.enable_gpu_validation = false;
    cfg.load_default_testchamber = false;
    expect(engine.initialize(cfg).ok(), "F06: headless engine initializes for transition test");
    engine.register_external_asset("maps/f06_b.bsp", bsp_b);
    expect(engine.load_bsp_memory(bsp_a, {}, "f06_a.bsp").ok(), "F06: Map A loads cleanly");

    // Step frames so player touches trigger_changelevel -> Engine::load_bsp_memory loads f06_b with pending_transition_.
    physics::MoveCommand cmd{};
    for (int i = 0; i < 4 && engine.loaded_world_info().map_name != "f06_b.bsp"; ++i) {
        engine.step_player(cmd, 0.01f);
    }
    expect(engine.loaded_world_info().map_name == "f06_b.bsp", "F06: Engine transitions from Map A to Map B");
    expect(engine.world_sim().entity_state_by_targetname("door_b") == world::MoverState::Opening,
           "F06: Map B trigger_auto sees transitioned globalstate and opens door_b");
    engine.shutdown();
}

} // namespace

void run_campaign_trigger_tests() {
    test_multisource_and_logic_with_globalstate();
    test_multisource_zero_inputs_global_only_and_killtarget();
    test_multisource_save_preserves_active_callers();
    test_trigger_auto_after_landmark_transition_globals();
    test_trigger_auto_state_killtarget_delay_and_fireonce();
    test_engine_transition_defers_trigger_auto();
}
