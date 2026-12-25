// Regression tests for HL1 campaign hazards & suit state: trigger_hurt (F10), suit/func_recharge (F28), func_rotating (F29).

#include "test_harness.hpp"

#include <cmath>
#include <string>

using namespace gsr;

namespace {

formats::BspSubmodelSpan make_hazard_submodel(u32 model_index, Vec3 mins, Vec3 maxs, u32 first_vertex, Vec3 origin = {}) {
    formats::BspSubmodelSpan sm{};
    sm.model_index = model_index;
    sm.first_vertex = first_vertex;
    sm.vertex_count = 3u;
    sm.base_origin_goldsrc = origin;
    sm.mins_goldsrc = mins;
    sm.maxs_goldsrc = maxs;
    return sm;
}

void test_trigger_hurt_dps_flags_and_targets() {
    // 1. Half-second tick applies dmg * 0.5 (20 dmg -> 10 HP per 0.5s = 20 DPS),
    //    and repeatable trigger_hurt (without TARGETONCE flag 1) fires target on every tick.
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(3u);
        mesh.submodels.push_back(make_hazard_submodel(1u, {-64.0f, -64.0f, 0.0f}, {64.0f, 64.0f, 96.0f}, 0u));

        formats::BspSpritePlacement sp{};
        sp.sprite_path = "sprites/glow01.spr";
        sp.targetname = "hurt_lamp";
        sp.start_on = false;
        mesh.sprites.push_back(sp);

        mesh.entities.push_back({"trigger_hurt", {
            {"classname", "trigger_hurt"}, {"model", "*1"},
            {"dmg", "20"}, {"target", "hurt_lamp"}, {"spawnflags", "0"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        // Tick 1 at t=0.05s: 10.0 dmg + lamp toggles ON
        f32 total_dmg = 0.0f;
        for (int i = 0; i < 6; ++i) { // 0.30s -> 1 tick
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
            for (const auto& d : sim.take_damage_events()) total_dmg += d.amount;
        }
        expect(std::abs(total_dmg - 10.0f) < 0.01f,
               "F10: trigger_hurt with dmg=20 deals 10 damage per 0.5s tick (20 DPS)");
        expect(sim.sprite_active_by_targetname("hurt_lamp"),
               "F10: repeatable trigger_hurt fires target without TARGETONCE flag");

        // Advance past 0.50s cooldown -> second tick deals +10.0 dmg and toggles lamp OFF again
        for (int i = 0; i < 6; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
            for (const auto& d : sim.take_damage_events()) total_dmg += d.amount;
        }
        expect(std::abs(total_dmg - 20.0f) < 0.01f,
               "F10: two 0.5s ticks in dmg=20 trigger_hurt deal 20 total damage");
        expect(!sim.sprite_active_by_targetname("hurt_lamp"),
               "F10: repeatable trigger_hurt fires target again on second tick");
    }

    // 2. NO_CLIENTS (flag 8) spares the player while still hurting overlapping NPCs.
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(3u);
        mesh.submodels.push_back(make_hazard_submodel(1u, {-64.0f, -64.0f, 0.0f}, {64.0f, 64.0f, 96.0f}, 0u));
        mesh.entities.push_back({"trigger_hurt", {
            {"classname", "trigger_hurt"}, {"model", "*1"},
            {"dmg", "40"}, {"spawnflags", "8"} // SF_TRIGGER_HURT_NO_CLIENTS
        }});
        mesh.entities.push_back({"monster_headcrab", {
            {"classname", "monster_headcrab"}, {"origin", "0 0 4"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);
        const f32 npc_hp_before = sim.npcs()[0].health;

        sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(sim.take_damage_events().empty(),
               "F10: trigger_hurt with NO_CLIENTS (flag 8) deals zero damage to player");
        expect(sim.npcs()[0].health < npc_hp_before - 15.0f,
               "F10: trigger_hurt with NO_CLIENTS still damages overlapping NPCs");
    }

    // 3. Negative dmg heals an injured player inside Engine.
    {
        std::string ents =
            "{\n\"classname\" \"worldspawn\"\n}\n"
            "{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 -300 36\"\n}\n"
            "{\n\"classname\" \"trigger_hurt\"\n\"model\" \"*6\"\n\"origin\" \"128 -164 0\"\n\"dmg\" \"-20\"\n}\n";
        ents.push_back('\0');
        auto bsp = formats::generate_testchamber_bsp30();
        write_le<i32>(bsp, 4u, static_cast<i32>(bsp.size()));
        write_le<i32>(bsp, 8u, static_cast<i32>(ents.size()));
        bsp.insert(bsp.end(), ents.begin(), ents.end());

        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.enable_gpu_validation = false;
        cfg.load_default_testchamber = false;
        expect(engine.initialize(cfg).ok(), "F10: headless engine initializes for healing trigger_hurt");
        expect(engine.load_bsp_memory(bsp, {}, "heal_hurt.bsp").ok(), "F10: healing map loads");
        engine.apply_damage(40.0f, /*bypass_armor=*/true);
        expect(engine.player_health() == 60, "F10: player injured to 60 HP before healing trigger");
        engine.step_player({}, 0.05f);
        expect(engine.player_health() == 70, "F10: trigger_hurt with dmg=-20 heals player by +10 HP per tick");
        engine.shutdown();
    }
}

void test_suit_persistence_and_func_recharge_check() {
    // 1. func_recharge denies charging without HEV suit and charges with HEV suit.
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(3u);
        mesh.submodels.push_back(make_hazard_submodel(1u, {24.0f, -16.0f, 0.0f}, {40.0f, 16.0f, 64.0f}, 0u));
        mesh.entities.push_back({"func_recharge", {{"classname", "func_recharge"}, {"model", "*1"}}});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);
        sim.set_player_has_suit(false);

        const Vec3 eye_y = physics::BspCollisionWorld::goldsrc_to_yup({0.0f, 0.0f, 36.0f});
        for (int i = 0; i < 6; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, eye_y, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        }
        expect(sim.take_pickup_events().empty(),
               "F28: func_recharge emits zero battery pickups when player lacks HEV suit");
        bool played_deny = false;
        for (const auto& s : sim.take_sound_events()) {
            if (s.sound_path == "items/suitchargeno1.wav") played_deny = true;
        }
        expect(played_deny, "F28: func_recharge plays suitchargeno1.wav deny sound without HEV suit");

        // Equip suit -> func_recharge now charges armor cleanly
        sim.set_player_has_suit(true);
        for (int i = 0; i < 6; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, eye_y, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        }
        bool got_battery = false;
        for (const auto& p : sim.take_pickup_events()) {
            if (p.kind == world::PickupKind::Battery && p.amount > 0) got_battery = true;
        }
        expect(got_battery, "F28: func_recharge charges battery once player wears HEV suit");
    }

    // 2. Engine landmark transition preserves player_has_suit_ == true across changelevel.
    {
        auto patch_entities = [](std::string ents) {
            ents.push_back('\0');
            auto bsp = formats::generate_testchamber_bsp30();
            write_le<i32>(bsp, 4u, static_cast<i32>(bsp.size()));
            write_le<i32>(bsp, 8u, static_cast<i32>(ents.size()));
            bsp.insert(bsp.end(), ents.begin(), ents.end());
            return bsp;
        };

        const auto bsp_a = patch_entities(
            "{\n\"classname\" \"worldspawn\"\n}\n"
            "{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 -300 36\"\n}\n"
            "{\n\"classname\" \"info_landmark\"\n\"targetname\" \"lm_suit\"\n\"origin\" \"0 -300 0\"\n}\n"
            "{\n\"classname\" \"item_suit\"\n\"origin\" \"0 -300 12\"\n}\n"
            "{\n\"classname\" \"trigger_changelevel\"\n\"targetname\" \"go_next\"\n\"model\" \"*6\"\n"
            "\"origin\" \"128 -164 0\"\n\"map\" \"c1a0e\"\n\"landmark\" \"lm_suit\"\n\"spawnflags\" \"2\"\n}\n"
        );
        const auto bsp_b = patch_entities(
            "{\n\"classname\" \"worldspawn\"\n}\n"
            "{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 -300 36\"\n}\n"
            "{\n\"classname\" \"info_landmark\"\n\"targetname\" \"lm_suit\"\n\"origin\" \"0 -300 0\"\n}\n"
        );

        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.enable_gpu_validation = false;
        cfg.load_default_testchamber = false;
        expect(engine.initialize(cfg).ok(), "F28: headless engine initializes for suit transition");
        engine.register_external_asset("maps/c1a0e.bsp", bsp_b);
        expect(engine.load_bsp_memory(bsp_a, {}, "c1a0d.bsp").ok(), "F28: c1a0d loads without HEV suit");
        expect(!engine.world_sim().player_has_suit(), "F28: c1a0d starts without HEV suit");

        engine.step_player({}, 0.01f); // Pick up item_suit at spawn
        expect(engine.world_sim().player_has_suit(), "F28: picking up item_suit sets player_has_suit");

        engine.world_sim().fire_target("go_next");
        engine.step_player({}, 0.01f);
        expect(engine.loaded_world_info().map_name == "c1a0e.bsp", "F28: engine transitions to c1a0e");
        expect(engine.world_sim().player_has_suit(),
               "F28: player_has_suit_ persists across landmark level transition");
        engine.shutdown();
    }
}

void test_func_rotating_hurt_and_non_z_rotated_solid_offset() {
    // 1. func_rotating with SF_BRUSH_HURT (32) + START_ON (1) damages touching player by speed/10.
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(6u);
        mesh.submodels.push_back(make_hazard_submodel(1u, {-32.0f, -32.0f, 0.0f}, {32.0f, 32.0f, 64.0f}, 0u));
        mesh.submodels.push_back(make_hazard_submodel(2u, {200.0f, -32.0f, 0.0f}, {264.0f, 32.0f, 64.0f}, 3u));

        mesh.entities.push_back({"func_rotating", {
            {"classname", "func_rotating"}, {"model", "*1"},
            {"speed", "200"}, {"spawnflags", "33"} // START_ON (1) | SF_BRUSH_HURT (32)
        }});
        mesh.entities.push_back({"func_rotating", {
            {"classname", "func_rotating"}, {"model", "*2"},
            {"speed", "200"}, {"spawnflags", "1"} // START_ON only (no HURT)
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        sim.step({24.0f, 0.0f, 36.0f}, {24.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        const auto dmgs = sim.take_damage_events();
        expect(dmgs.size() == 1u && std::abs(dmgs[0].amount - 20.0f) < 0.01f,
               "F29: func_rotating with SF_BRUSH_HURT (32) and speed=200 deals 20 damage on contact");

        sim.step({232.0f, 0.0f, 36.0f}, {232.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(sim.take_damage_events().empty(),
               "F29: func_rotating without SF_BRUSH_HURT deals zero damage on contact");
    }

    // 2. Non-Z rotating brush translated by a parent mover includes ofs in collect_solid_boxes().
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(6u);
        mesh.submodels.push_back(make_hazard_submodel(1u, {-64.0f, -64.0f, 0.0f}, {64.0f, 64.0f, 64.0f}, 0u));
        mesh.submodels.push_back(make_hazard_submodel(2u, {-16.0f, -16.0f, 16.0f}, {16.0f, 16.0f, 48.0f}, 3u));

        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p_start"}, {"origin", "200 0 32"}}});
        mesh.entities.push_back({"func_tracktrain", {
            {"classname", "func_tracktrain"}, {"targetname", "tram"}, {"model", "*1"},
            {"target", "p_start"}, {"speed", "100"}
        }});
        mesh.entities.push_back({"func_door_rotating", {
            {"classname", "func_door_rotating"}, {"targetname", "hatch"}, {"model", "*2"},
            {"distance", "45"}, {"speed", "90"}, {"wait", "-1"},
            {"spawnflags", "65"} // START_OPEN (1) | X_AXIS (64)
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);
        bool hatch_moved_solid = false;
        for (const auto& box : sim.collect_solid_boxes()) {
            if (box.entity_id == 2) {
                hatch_moved_solid = (box.mins_goldsrc.x > 150.0f);
            }
        }
        expect(hatch_moved_solid,
               "F29: non-Z rotating brush solid box includes parent/entity offset instead of staying at origin");
    }
}

} // namespace

void run_campaign_hazard_tests() {
    test_trigger_hurt_dps_flags_and_targets();
    test_suit_persistence_and_func_recharge_check();
    test_func_rotating_hurt_and_non_z_rotated_solid_offset();
}
