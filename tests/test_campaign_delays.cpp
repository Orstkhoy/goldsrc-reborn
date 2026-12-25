#include "test_harness.hpp"

#include <cmath>

namespace {

gsr::formats::BspSubmodelSpan make_delay_submodel(
    gsr::u32 model_index,
    gsr::u32 first_vertex,
    gsr::Vec3 mins,
    gsr::Vec3 maxs
) {
    gsr::formats::BspSubmodelSpan sm{};
    sm.model_index = model_index;
    sm.first_vertex = first_vertex;
    sm.vertex_count = 3;
    sm.mins_goldsrc = mins;
    sm.maxs_goldsrc = maxs;
    return sm;
}

} // namespace

void run_campaign_delay_tests() {
    using namespace gsr;

    // 1. F12: delay keyvalue works on trigger_once, func_button, func_door, and func_breakable (including killtarget).
    {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_delay_submodel(1, 0, {-32.0f, -32.0f, 0.0f}, {32.0f, 32.0f, 64.0f}));    // trig_d
        mesh.submodels.push_back(make_delay_submodel(2, 3, {200.0f, 0.0f, 0.0f}, {232.0f, 32.0f, 64.0f}));     // door_a
        mesh.submodels.push_back(make_delay_submodel(3, 6, {240.0f, 0.0f, 0.0f}, {272.0f, 32.0f, 64.0f}));     // wall_a
        mesh.submodels.push_back(make_delay_submodel(4, 9, {300.0f, 0.0f, 0.0f}, {316.0f, 16.0f, 64.0f}));     // btn_d
        mesh.submodels.push_back(make_delay_submodel(5, 12, {340.0f, 0.0f, 0.0f}, {372.0f, 32.0f, 64.0f}));    // door_b
        mesh.submodels.push_back(make_delay_submodel(6, 15, {400.0f, 0.0f, 0.0f}, {432.0f, 32.0f, 64.0f}));    // crate_d
        mesh.submodels.push_back(make_delay_submodel(7, 18, {460.0f, 0.0f, 0.0f}, {492.0f, 32.0f, 64.0f}));    // door_c
        mesh.vertices.resize(21);

        mesh.entities.push_back({"trigger_once", {
            {"classname", "trigger_once"}, {"model", "*1"},
            {"target", "door_a"}, {"killtarget", "wall_a"}, {"delay", "1.0"}
        }});
        mesh.entities.push_back({"func_door", {
            {"classname", "func_door"}, {"targetname", "door_a"}, {"model", "*2"}, {"speed", "100"}
        }});
        mesh.entities.push_back({"func_wall", {
            {"classname", "func_wall"}, {"targetname", "wall_a"}, {"model", "*3"}
        }});
        mesh.entities.push_back({"func_button", {
            {"classname", "func_button"}, {"targetname", "btn_d"}, {"model", "*4"},
            {"target", "door_b"}, {"delay", "0.5"}, {"speed", "200"}
        }});
        mesh.entities.push_back({"func_door", {
            {"classname", "func_door"}, {"targetname", "door_b"}, {"model", "*5"}, {"speed", "100"}
        }});
        mesh.entities.push_back({"func_breakable", {
            {"classname", "func_breakable"}, {"targetname", "crate_d"}, {"model", "*6"},
            {"target", "door_c"}, {"delay", "0.5"}, {"health", "10"}
        }});
        mesh.entities.push_back({"func_door", {
            {"classname", "func_door"}, {"targetname", "door_c"}, {"model", "*7"}, {"speed", "100"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);
        const u32 solids_initial = static_cast<u32>(sim.collect_solid_boxes().size());

        // Step inside trigger_once, activate btn_d, and break crate_d
        sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        sim.fire_target("btn_d");
        expect(sim.damage_entity(6, 50.0f), "F12: Breakable crate shattered");

        // At t = 0.25s: NONE of the delayed targets or killtarget should have fired yet
        for (int i = 0; i < 4; ++i) {
            sim.step({-200.0f, 0.0f, 36.0f}, {-200.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(sim.entity_state_by_targetname("door_a") == world::MoverState::Closed,
               "F12: trigger_once with delay=1.0 does not open target before delay elapses");
        expect(sim.entity_state_by_targetname("door_b") == world::MoverState::Closed,
               "F12: func_button with delay=0.5 does not open target before delay elapses");
        expect(sim.entity_state_by_targetname("door_c") == world::MoverState::Closed,
               "F12: func_breakable with delay=0.5 does not open target before delay elapses");
        // Only crate_d broke so far; wall_a is still solid
        expect(sim.collect_solid_boxes().size() == solids_initial - 1u,
               "F12: trigger_once delayed killtarget does not remove wall_a early");

        // Advance past 0.55s -> btn_d and crate_d targets fire, trigger_once (1.0s) still pending
        for (int i = 0; i < 8; ++i) {
            sim.step({-200.0f, 0.0f, 36.0f}, {-200.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(sim.entity_state_by_targetname("door_b") != world::MoverState::Closed,
               "F12: func_button delayed target fires after 0.5s");
        expect(sim.entity_state_by_targetname("door_c") != world::MoverState::Closed,
               "F12: func_breakable delayed target fires after 0.5s");
        expect(sim.entity_state_by_targetname("door_a") == world::MoverState::Closed,
               "F12: trigger_once (delay=1.0s) still pending at 0.6s");

        // Advance past 1.05s -> trigger_once fires door_a and kills wall_a
        for (int i = 0; i < 12; ++i) {
            sim.step({-200.0f, 0.0f, 36.0f}, {-200.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(sim.entity_state_by_targetname("door_a") != world::MoverState::Closed,
               "F12: trigger_once delayed target fires after 1.0s");
        expect(sim.collect_solid_boxes().size() == solids_initial - 2u,
               "F12: trigger_once delayed killtarget removes wall_a after 1.0s");
    }

    // 2. F17: func_button / func_rot_button require health > 0 to shoot, and TOGGLE + wait=-1 stays pushed.
    {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_delay_submodel(1, 0, {0.0f, 0.0f, 0.0f}, {16.0f, 16.0f, 32.0f}));     // btn_nohp
        mesh.submodels.push_back(make_delay_submodel(2, 3, {40.0f, 0.0f, 0.0f}, {56.0f, 16.0f, 32.0f}));    // rbtn_nohp
        mesh.submodels.push_back(make_delay_submodel(3, 6, {80.0f, 0.0f, 0.0f}, {96.0f, 16.0f, 32.0f}));    // btn_shoot
        mesh.submodels.push_back(make_delay_submodel(4, 9, {120.0f, 0.0f, 0.0f}, {136.0f, 16.0f, 32.0f}));  // btn_stay
        mesh.submodels.push_back(make_delay_submodel(5, 12, {160.0f, 0.0f, 0.0f}, {176.0f, 16.0f, 32.0f})); // btn_toggle
        mesh.vertices.resize(15);

        mesh.entities.push_back({"func_button", {
            {"classname", "func_button"}, {"targetname", "btn_nohp"}, {"model", "*1"}, {"health", "0"}, {"speed", "200"}
        }});
        mesh.entities.push_back({"func_rot_button", {
            {"classname", "func_rot_button"}, {"targetname", "rbtn_nohp"}, {"model", "*2"}, {"health", "0"}, {"speed", "200"}
        }});
        mesh.entities.push_back({"func_button", {
            {"classname", "func_button"}, {"targetname", "btn_shoot"}, {"model", "*3"}, {"health", "10"}, {"speed", "200"}
        }});
        mesh.entities.push_back({"func_button", {
            {"classname", "func_button"}, {"targetname", "btn_stay"}, {"model", "*4"},
            {"spawnflags", "32"}, {"wait", "-1"}, {"speed", "500"}
        }});
        mesh.entities.push_back({"func_button", {
            {"classname", "func_button"}, {"targetname", "btn_toggle"}, {"model", "*5"},
            {"spawnflags", "32"}, {"wait", "1"}, {"speed", "500"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        // Shooting health=0 func_button and func_rot_button must NOT activate them
        (void)sim.damage_entity(1, 25.0f);
        (void)sim.damage_entity(2, 25.0f);
        expect(sim.entity_state_by_targetname("btn_nohp") == world::MoverState::Closed,
               "F17: func_button with health=0 does not activate when shot");
        expect(sim.entity_state_by_targetname("rbtn_nohp") == world::MoverState::Closed,
               "F17: func_rot_button with health=0 does not activate when shot");

        // Shooting health > 0 func_button DOES activate it
        (void)sim.damage_entity(3, 25.0f);
        expect(sim.entity_state_by_targetname("btn_shoot") == world::MoverState::Opening,
               "F17: func_button with health>0 activates when shot");

        // TOGGLE + wait=-1 stays pushed; TOGGLE + wait>=0 toggles back on second press
        sim.fire_target("btn_stay");
        sim.fire_target("btn_toggle");
        for (int i = 0; i < 12; ++i) {
            sim.step({-200.0f, 0.0f, 36.0f}, {-200.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(sim.entity_state_by_targetname("btn_stay") == world::MoverState::Open,
               "F17: TOGGLE + wait=-1 button reaches Open state");
        expect(sim.entity_state_by_targetname("btn_toggle") == world::MoverState::Open,
               "F17: TOGGLE + wait=1 button reaches Open state");

        sim.fire_target("btn_stay");
        sim.fire_target("btn_toggle");
        expect(sim.entity_state_by_targetname("btn_stay") == world::MoverState::Open,
               "F17: TOGGLE + wait=-1 button stays pushed and ignores further presses");
        expect(sim.entity_state_by_targetname("btn_toggle") == world::MoverState::Closing,
               "F17: TOGGLE + wait>=0 button closes on second press");
    }

    // 3. F19: trigger_multiple wait=-1 fires once, default wait=0.2s, ALLOWMONSTERS (1) triggers on NPCs,
    // and moving trains do NOT unconditionally fire player-only triggers.
    {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_delay_submodel(1, 0, {-32.0f, -32.0f, 0.0f}, {32.0f, 32.0f, 64.0f}));    // tm_once (wait=-1)
        mesh.submodels.push_back(make_delay_submodel(2, 3, {100.0f, -32.0f, 0.0f}, {164.0f, 32.0f, 64.0f}));   // tm_fast (default 0.2s)
        mesh.submodels.push_back(make_delay_submodel(3, 6, {240.0f, -32.0f, 0.0f}, {304.0f, 32.0f, 64.0f}));   // trig_npc (ALLOWMONSTERS | NOCLIENTS)
        mesh.submodels.push_back(make_delay_submodel(4, 9, {400.0f, -32.0f, 0.0f}, {464.0f, 32.0f, 64.0f}));   // trig_train (player-only)
        mesh.submodels.push_back(make_delay_submodel(5, 12, {340.0f, -16.0f, 0.0f}, {372.0f, 16.0f, 64.0f}));  // moving tram
        mesh.submodels.push_back(make_delay_submodel(6, 15, {600.0f, 0.0f, 0.0f}, {632.0f, 32.0f, 64.0f}));    // door_once2 (counter=2)
        mesh.submodels.push_back(make_delay_submodel(7, 18, {660.0f, 0.0f, 0.0f}, {692.0f, 32.0f, 64.0f}));    // door_fast2 (counter=2)
        mesh.submodels.push_back(make_delay_submodel(8, 21, {720.0f, 0.0f, 0.0f}, {752.0f, 32.0f, 64.0f}));    // door_npc
        mesh.submodels.push_back(make_delay_submodel(9, 24, {780.0f, 0.0f, 0.0f}, {812.0f, 32.0f, 64.0f}));    // door_train
        mesh.vertices.resize(27);

        mesh.entities.push_back({"trigger_multiple", {
            {"classname", "trigger_multiple"}, {"model", "*1"}, {"target", "cnt_once"}, {"wait", "-1"}
        }});
        mesh.entities.push_back({"game_counter", {
            {"classname", "game_counter"}, {"targetname", "cnt_once"}, {"target", "door_once2"}, {"health", "2"}
        }});
        mesh.entities.push_back({"func_door", {
            {"classname", "func_door"}, {"targetname", "door_once2"}, {"model", "*6"}
        }});

        mesh.entities.push_back({"trigger_multiple", {
            {"classname", "trigger_multiple"}, {"model", "*2"}, {"target", "cnt_fast"}
        }});
        mesh.entities.push_back({"game_counter", {
            {"classname", "game_counter"}, {"targetname", "cnt_fast"}, {"target", "door_fast2"}, {"health", "2"}
        }});
        mesh.entities.push_back({"func_door", {
            {"classname", "func_door"}, {"targetname", "door_fast2"}, {"model", "*7"}
        }});

        mesh.entities.push_back({"trigger_once", {
            {"classname", "trigger_once"}, {"model", "*3"}, {"target", "door_npc"}, {"spawnflags", "3"} // ALLOWMONSTERS | NOCLIENTS
        }});
        mesh.entities.push_back({"func_door", {
            {"classname", "func_door"}, {"targetname", "door_npc"}, {"model", "*8"}
        }});
        mesh.entities.push_back({"monster_scientist", {
            {"classname", "monster_scientist"}, {"origin", "272 0 0"}
        }});

        mesh.entities.push_back({"trigger_once", {
            {"classname", "trigger_once"}, {"model", "*4"}, {"target", "door_train"}, {"spawnflags", "0"}
        }});
        mesh.entities.push_back({"func_door", {
            {"classname", "func_door"}, {"targetname", "door_train"}, {"model", "*9"}
        }});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "tp1"}, {"origin", "356 0 32"}, {"target", "tp2"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "tp2"}, {"origin", "520 0 32"}}});
        mesh.entities.push_back({"func_tracktrain", {
            {"classname", "func_tracktrain"}, {"targetname", "tr"}, {"model", "*5"},
            {"target", "tp1"}, {"speed", "200"}, {"startspeed", "200"}, {"orientationtype", "0"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        // Stand inside wait=-1 trigger_multiple for 1.0s -> must only fire ONCE (counter stays at 1, door_once2 stays Closed)
        // Meanwhile monster_scientist inside trig_npc fires door_npc, and tram passes through trig_train without firing door_train!
        for (int i = 0; i < 20; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(sim.entity_state_by_targetname("door_once2") == world::MoverState::Closed,
               "F19: trigger_multiple with wait=-1 fires only once (not repeating every 0.5s)");
        expect(sim.entity_state_by_targetname("door_npc") != world::MoverState::Closed,
               "F19: trigger_once with SF_TRIGGER_ALLOWMONSTERS (1) triggers for overlapping NPC");
        expect(sim.entity_state_by_targetname("door_train") == world::MoverState::Closed,
               "F19: Moving func_tracktrain does not unconditionally fire player-only trigger_once");

        // Stand inside default-wait (0.2s) trigger_multiple for 0.35s -> fires twice (0.0s + 0.2s -> counter hits 2!)
        for (int i = 0; i < 7; ++i) {
            sim.step({132.0f, 0.0f, 36.0f}, {132.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(sim.entity_state_by_targetname("door_fast2") != world::MoverState::Closed,
               "F19: trigger_multiple default wait is 0.2s (fires twice within 0.35s)");
    }

    // 4. F25a: env_explosion NODECAL (16) keeps sound, non-repeatable fires once, REPEATABLE (2) fires twice,
    // and env_laser (life=0, damage>0) persists until toggled off and deals continuous beam damage.
    {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_delay_submodel(1, 0, {140.0f, -16.0f, 0.0f}, {172.0f, 16.0f, 64.0f}));
        mesh.vertices.resize(3);

        // Non-repeatable explosion with SF_ENVEXPLOSION_NODECAL (16)
        mesh.entities.push_back({"env_explosion", {
            {"classname", "env_explosion"}, {"targetname", "exp_once"},
            {"origin", "0 0 36"}, {"iMagnitude", "100"}, {"spawnflags", "16"}
        }});
        // Repeatable explosion with SF_ENVEXPLOSION_NODAMAGE (1) | SF_ENVEXPLOSION_REPEATABLE (2)
        mesh.entities.push_back({"env_explosion", {
            {"classname", "env_explosion"}, {"targetname", "exp_rep"},
            {"origin", "0 0 36"}, {"iMagnitude", "100"}, {"spawnflags", "3"}
        }});
        // Persistent env_laser (life=0, START_ON=1, damage=100) aimed through player at (100, 0, 36)
        mesh.entities.push_back({"info_target", {
            {"classname", "info_target"}, {"targetname", "beam_end"}, {"origin", "200 0 36"}
        }});
        mesh.entities.push_back({"env_laser", {
            {"classname", "env_laser"}, {"targetname", "kill_laser"},
            {"origin", "0 0 36"}, {"LaserTarget", "beam_end"},
            {"damage", "100"}, {"life", "0"}, {"spawnflags", "1"}
        }});
        mesh.entities.push_back({"func_breakable", {
            {"classname", "func_breakable"}, {"targetname", "laser_crate"}, {"model", "*1"}, {"health", "15"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);
        (void)sim.take_fx_events();
        (void)sim.take_sound_events();

        // Fire exp_once twice -> first emits explosion + sound (despite flag 16 NODECAL!), second emits nothing
        sim.fire_target("exp_once");
        const auto fx1 = sim.take_fx_events();
        const auto snd1 = sim.take_sound_events();
        expect(fx1.size() == 1u && fx1[0].kind == world::WorldFxKind::Explosion && (fx1[0].spawnflags & 16) != 0,
               "F25: env_explosion emits Explosion FX with spawnflags preserved");
        expect(!snd1.empty() && snd1[0].sound_path == "weapons/explode3.wav",
               "F25: env_explosion with SF_ENVEXPLOSION_NODECAL (16) still plays explosion sound");

        sim.fire_target("exp_once");
        expect(sim.take_fx_events().empty(),
               "F25: Non-repeatable env_explosion (bit 2 unset) removes itself after firing once");

        // Repeatable explosion fires twice with NODAMAGE bit preserved
        sim.fire_target("exp_rep");
        sim.fire_target("exp_rep");
        const auto fx_rep = sim.take_fx_events();
        expect(fx_rep.size() == 2u && (fx_rep[0].spawnflags & 1) != 0,
               "F25: Repeatable env_explosion (bit 2) fires multiple times and preserves NODAMAGE flag");

        // Persistent env_laser stays active past 1.0s, hurts player standing in beam, and breaks crate in beam
        f32 total_beam_dmg = 0.0f;
        int beam_fx_frames = 0;
        for (int i = 0; i < 24; ++i) {
            sim.step({100.0f, 0.0f, 36.0f}, {100.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
            for (const auto& d : sim.take_damage_events()) total_beam_dmg += d.amount;
            for (const auto& f : sim.take_fx_events()) {
                if (f.kind == world::WorldFxKind::Beam) ++beam_fx_frames;
            }
        }
        expect(beam_fx_frames >= 20, "F25: Persistent env_laser (life=0) stays active beyond 1.0s");
        expect(total_beam_dmg > 50.0f, "F25: Active env_laser with damage>0 damages player crossing beam");
        expect(sim.intact_breakable_count() == 0u,
               "F25: Active env_laser with damage>0 shatters func_breakable in beam path");

        // Toggle env_laser OFF -> stops emitting beams and stops dealing damage
        sim.fire_target("kill_laser");
        (void)sim.take_fx_events();
        (void)sim.take_damage_events();
        sim.step({100.0f, 0.0f, 36.0f}, {100.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(sim.take_fx_events().empty() && sim.take_damage_events().empty(),
               "F25: Toggling persistent env_laser OFF stops beam and damage");
    }

    // 5. F25b: Engine env_explosion respects SF_ENVEXPLOSION_NODAMAGE (1) and damages nearby func_breakable.
    {
        auto bsp_bytes = formats::generate_testchamber_bsp30();
        u32 ent_ofs = 0, ent_len = 0;
        std::memcpy(&ent_ofs, bsp_bytes.data() + 4, 4);
        std::memcpy(&ent_len, bsp_bytes.data() + 8, 4);
        std::string ent_str(reinterpret_cast<const char*>(bsp_bytes.data() + ent_ofs), ent_len);
        while (!ent_str.empty() && ent_str.back() == '\0') ent_str.pop_back();
        // Spawn in testchamber is around (0, 0, 36); func_breakable crate is at (-128, -136, 24).
        ent_str +=
            "\n{\n\"classname\" \"env_explosion\"\n\"targetname\" \"safe_boom\"\n"
            "\"origin\" \"0 0 36\"\n\"iMagnitude\" \"120\"\n\"spawnflags\" \"1\"\n}\n"
            "{\n\"classname\" \"env_explosion\"\n\"targetname\" \"crate_boom\"\n"
            "\"origin\" \"-128 -100 32\"\n\"iMagnitude\" \"100\"\n\"spawnflags\" \"0\"\n}\n";
        ent_str.push_back('\0');
        const u32 new_ofs = static_cast<u32>(bsp_bytes.size());
        const u32 new_len = static_cast<u32>(ent_str.size());
        bsp_bytes.insert(bsp_bytes.end(), ent_str.begin(), ent_str.end());
        write_le<u32>(bsp_bytes, 4, new_ofs);
        write_le<u32>(bsp_bytes, 8, new_len);

        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.enable_gpu_validation = false;
        cfg.load_default_testchamber = false;
        expect(engine.initialize(cfg).ok(), "F25: Headless engine initialized for env_explosion test");
        expect(engine.load_bsp_memory(bsp_bytes, {}, "test_exp.bsp").ok(),
               "F25: Patched testchamber BSP loaded");

        const int hp_before = engine.player_health();
        const u32 crates_before = engine.world_sim().intact_breakable_count();
        expect(crates_before >= 1u, "F25: Testchamber contains intact func_breakable crate");

        // Trigger NODAMAGE explosion right on top of player -> HP must stay unchanged!
        engine.world_sim().fire_target("safe_boom");
        physics::MoveCommand idle{};
        engine.step_player(idle, 0.05f);
        expect(engine.player_health() == hp_before,
               "F25: Engine env_explosion with SF_ENVEXPLOSION_NODAMAGE (1) deals zero damage to player");

        // Trigger normal explosion next to the func_breakable crate -> crate shatters!
        engine.world_sim().fire_target("crate_boom");
        engine.step_player(idle, 0.05f);
        expect(engine.world_sim().intact_breakable_count() < crates_before,
               "F25: Engine env_explosion damages and shatters nearby func_breakable");
        engine.shutdown();
    }
}
