#include "test_harness.hpp"

#include <cmath>

namespace {

gsr::formats::BspSubmodelSpan make_item_submodel(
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

void run_campaign_item_tests() {
    using namespace gsr;

    // 1. F13: func_breakable `spawnobject` (1..21) spawns the matching pickup at the crate center on shatter.
    {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_item_submodel(1, 0, {-16.0f, -16.0f, 0.0f}, {16.0f, 16.0f, 32.0f}));    // medkit
        mesh.submodels.push_back(make_item_submodel(2, 3, {100.0f, -16.0f, 0.0f}, {132.0f, 16.0f, 32.0f}));   // battery
        mesh.submodels.push_back(make_item_submodel(3, 6, {200.0f, -16.0f, 0.0f}, {232.0f, 16.0f, 32.0f}));   // shotgun
        mesh.submodels.push_back(make_item_submodel(4, 9, {300.0f, -16.0f, 0.0f}, {332.0f, 16.0f, 32.0f}));   // empty
        mesh.vertices.resize(12);

        mesh.entities.push_back({"func_breakable", {
            {"classname", "func_breakable"}, {"model", "*1"}, {"health", "10"}, {"spawnobject", "2"} // item_healthkit
        }});
        mesh.entities.push_back({"func_breakable", {
            {"classname", "func_breakable"}, {"model", "*2"}, {"health", "10"}, {"spawnobject", "1"} // item_battery
        }});
        mesh.entities.push_back({"func_breakable", {
            {"classname", "func_breakable"}, {"model", "*3"}, {"health", "10"}, {"spawnobject", "8"} // weapon_shotgun
        }});
        mesh.entities.push_back({"func_breakable", {
            {"classname", "func_breakable"}, {"model", "*4"}, {"health", "10"}, {"spawnobject", "0"} // none
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);
        expect(sim.pickup_count() == 0u, "F13: No pickups exist before crates are broken");

        expect(sim.damage_entity(1, 20.0f), "F13: Crate 1 breaks");
        expect(sim.pickup_count() == 1u, "F13: Breaking crate with spawnobject=2 increments pickup_count");
        sim.step({0.0f, 0.0f, 20.0f}, {0.0f, 48.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        const auto pk1 = sim.take_pickup_events();
        expect(pk1.size() == 1u && pk1[0].kind == world::PickupKind::Health && pk1[0].amount == 25,
               "F13: Walking over broken spawnobject=2 crate collects item_healthkit (+25)");

        expect(sim.damage_entity(2, 20.0f), "F13: Crate 2 breaks");
        expect(sim.damage_entity(3, 20.0f), "F13: Crate 3 breaks");
        expect(sim.damage_entity(4, 20.0f), "F13: Crate 4 (spawnobject=0) breaks");
        expect(sim.pickup_count() == 3u, "F13: Only crates with spawnobject 1..21 spawn pickups");

        sim.step({116.0f, 0.0f, 20.0f}, {116.0f, 48.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        const auto pk2 = sim.take_pickup_events();
        expect(pk2.size() == 1u && pk2[0].kind == world::PickupKind::Battery,
               "F13: spawnobject=1 drops item_battery");

        sim.step({216.0f, 0.0f, 20.0f}, {216.0f, 48.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        const auto pk3 = sim.take_pickup_events();
        expect(pk3.size() == 1u && pk3[0].kind == world::PickupKind::Weapon && pk3[0].weapon == world::WeaponId::Shotgun,
               "F13: spawnobject=8 drops weapon_shotgun");
    }

    // 2. F23: weaponbox point entity loads as a pickup and grants all packed weapons & ammo on touch.
    {
        formats::BspWorldMesh mesh{};
        mesh.entities.push_back({"weaponbox", {
            {"classname", "weaponbox"},
            {"origin", "64 0 12"},
            {"9mm", "50"},
            {"buckshot", "12"},
            {"weapon_shotgun", "1"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);
        expect(sim.pickup_count() == 1u, "F23: weaponbox loads into WorldSimulation pickups");

        sim.step({64.0f, 0.0f, 24.0f}, {64.0f, 52.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        const auto evs = sim.take_pickup_events();
        bool got_9mm = false, got_shells = false, got_shotgun = false;
        for (const auto& e : evs) {
            if (e.kind == world::PickupKind::Ammo && e.weapon == world::WeaponId::Handgun9mm && e.amount == 50) got_9mm = true;
            if (e.kind == world::PickupKind::Ammo && e.weapon == world::WeaponId::Shotgun && e.amount == 12) got_shells = true;
            if (e.kind == world::PickupKind::Weapon && e.weapon == world::WeaponId::Shotgun) got_shotgun = true;
        }
        expect(got_9mm && got_shells && got_shotgun,
               "F23: Touching weaponbox grants all packed ammo and weapon items");

        // Second step does not double-collect
        sim.step({64.0f, 0.0f, 24.0f}, {64.0f, 52.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(sim.take_pickup_events().empty(), "F23: weaponbox is consumed on touch");
    }

    // 3. F21: func_friction scales player friction to modifier/100 in PlayerMove and is hidden by bsp30 builder.
    {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_item_submodel(1, 0, {-64.0f, -64.0f, 0.0f}, {64.0f, 64.0f, 64.0f}));
        mesh.vertices.resize(3);
        mesh.entities.push_back({"func_friction", {
            {"classname", "func_friction"}, {"model", "*1"}, {"modifier", "10"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        // Inside func_friction (modifier=10 -> 0.10)
        sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(std::abs(sim.player_friction_scale() - 0.10f) < 1e-4f,
               "F21: Standing inside func_friction (modifier=10) sets player_friction_scale to 0.10");

        // Outside func_friction -> reverts to 1.0
        sim.step({200.0f, 0.0f, 36.0f}, {200.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(std::abs(sim.player_friction_scale() - 1.0f) < 1e-4f,
               "F21: Leaving func_friction restores player_friction_scale to 1.0");

        // Verify PlayerMove deceleration difference on the testchamber floor
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(), "F21: Testchamber collision loads");

        auto run_slide = [&](f32 friction_scale) -> f32 {
            physics::PlayerMove pm;
            // Open floor at info_player_start (0, -280, 40) -> eye at z=68
            pm.spawn_at_yup(physics::BspCollisionWorld::goldsrc_to_yup({0.0f, -280.0f, 68.0f}), 0.0f);
            physics::MoveCommand idle{};
            for (int i = 0; i < 15; ++i) pm.step(col, idle, 0.02f); // Settle on ground
            expect(pm.is_on_ground(), "F21: PlayerMove settled cleanly on testchamber floor");
            pm.set_friction_scale(friction_scale);
            pm.add_velocity_goldsrc({220.0f, 0.0f, 0.0f});
            for (int i = 0; i < 10; ++i) pm.step(col, idle, 0.02f); // Coast for 0.2s
            return pm.horizontal_speed_ups();
        };
        const f32 speed_dry = run_slide(1.0f);
        const f32 speed_ice = run_slide(0.10f);
        expect(speed_ice > speed_dry + 80.0f,
               "F21: PlayerMove decelerates far less on modifier=10 ice surface than dry concrete");

        // Verify bsp30 builder hides func_friction brush geometry
        auto patched = bsp_bytes;
        u32 ent_ofs = 0, ent_len = 0;
        std::memcpy(&ent_ofs, patched.data() + 4, 4);
        std::memcpy(&ent_len, patched.data() + 8, 4);
        std::string ent_str(reinterpret_cast<const char*>(patched.data() + ent_ofs), ent_len);
        while (!ent_str.empty() && ent_str.back() == '\0') ent_str.pop_back();
        const auto built = formats::build_bsp30_world(patched);
        expect(built.ok(), "F21: Reference BSP30 builds cleanly");
        u32 target_mod = 0u;
        for (const auto& sm : built.value().submodels) {
            if (sm.vertex_count > 0u) { target_mod = sm.model_index; break; }
        }
        const std::string needle = "\"*" + std::to_string(target_mod) + "\"";
        const std::size_t pos = ent_str.find(needle);
        if (pos != std::string::npos) {
            const std::size_t b0 = ent_str.rfind('{', pos);
            const std::size_t b1 = ent_str.find('}', pos);
            ent_str.replace(b0, b1 - b0 + 1,
                "{\n\"classname\" \"func_friction\"\n\"model\" \"*" + std::to_string(target_mod) + "\"\n\"modifier\" \"10\"\n}");
            ent_str.push_back('\0');
            const u32 new_ofs = static_cast<u32>(patched.size());
            const u32 new_len = static_cast<u32>(ent_str.size());
            patched.insert(patched.end(), ent_str.begin(), ent_str.end());
            write_le<u32>(patched, 4, new_ofs);
            write_le<u32>(patched, 8, new_len);
            const auto rebuilt = formats::build_bsp30_world(patched);
            expect(rebuilt.ok(), "F21: Patched BSP30 with func_friction builds cleanly");
            u32 vcount = 1u;
            for (const auto& sm : rebuilt.value().submodels) {
                if (sm.model_index == target_mod) { vcount = sm.vertex_count; break; }
            }
            expect(vcount == 0u, "F21: bsp30 builder hides func_friction submodel geometry");
        }
    }

    // 4. F20: func_pushable crates ride func_conveyor belts, rising func_plat lifts, and moving func_tracktrain decks.
    {
        formats::BspWorldMesh mesh{};
        // A: Conveyor at Z in [-16, 0], X in [-64, 256], Y in [-64, 64] + crate resting on top Z in [0, 32]
        mesh.submodels.push_back(make_item_submodel(1, 0, {-64.0f, -64.0f, -16.0f}, {256.0f, 64.0f, 0.0f}));
        mesh.submodels.push_back(make_item_submodel(2, 3, {-16.0f, -16.0f, 0.0f}, {16.0f, 16.0f, 32.0f}));
        // B: Unnamed func_plat (starts at bottom Z = -128.. -112) at X in [400, 528] + crate resting on it at Z in [-112, -80]
        mesh.submodels.push_back(make_item_submodel(3, 6, {400.0f, -64.0f, -16.0f}, {528.0f, 64.0f, 0.0f}));
        mesh.submodels.push_back(make_item_submodel(4, 9, {448.0f, -16.0f, -112.0f}, {480.0f, 16.0f, -80.0f}));
        // C: Moving func_tracktrain at X in [800, 928], Z in [-16, 0] + crate resting on it at Z in [0, 32]
        mesh.submodels.push_back(make_item_submodel(5, 12, {-64.0f, -64.0f, -8.0f}, {64.0f, 64.0f, 8.0f}));
        mesh.submodels.back().base_origin_goldsrc = {864.0f, 0.0f, -8.0f};
        mesh.submodels.push_back(make_item_submodel(6, 15, {848.0f, -16.0f, 0.0f}, {880.0f, 16.0f, 32.0f}));
        mesh.vertices.resize(18);

        mesh.entities.push_back({"func_conveyor", {
            {"classname", "func_conveyor"}, {"model", "*1"}, {"angle", "0"}, {"speed", "100"}
        }});
        mesh.entities.push_back({"func_pushable", {
            {"classname", "func_pushable"}, {"targetname", "crate_conv"}, {"model", "*2"}
        }});

        mesh.entities.push_back({"func_plat", {
            {"classname", "func_plat"}, {"model", "*3"}, {"height", "112"}, {"speed", "112"}
        }});
        mesh.entities.push_back({"func_pushable", {
            {"classname", "func_pushable"}, {"targetname", "crate_plat"}, {"model", "*4"}
        }});

        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "ct1"}, {"origin", "864 0 -8"}, {"target", "ct2"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "ct2"}, {"origin", "1264 0 -8"}}});
        mesh.entities.push_back({"func_tracktrain", {
            {"classname", "func_tracktrain"}, {"targetname", "crate_tram"}, {"model", "*5"},
            {"target", "ct1"}, {"speed", "100"}, {"startspeed", "100"}, {"orientationtype", "0"}
        }});
        mesh.entities.push_back({"func_pushable", {
            {"classname", "func_pushable"}, {"targetname", "crate_train"}, {"model", "*6"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        // Step once with player stepping on the unnamed func_plat edge to trigger it rising, then stand clear
        sim.step({410.0f, -50.0f, -76.0f}, {410.0f, -48.0f, 50.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        for (int i = 0; i < 20; ++i) {
            sim.step({0.0f, -400.0f, 36.0f}, {0.0f, 64.0f, 400.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }

        const Vec3 conv_ofs = sim.entity_offset_by_targetname("crate_conv");
        expect(conv_ofs.x > 85.0f && conv_ofs.x < 120.0f,
               "F20: func_pushable resting on func_conveyor moves along belt velocity (~100u in 1s)");

        const Vec3 plat_ofs = sim.entity_offset_by_targetname("crate_plat");
        expect(plat_ofs.z > 95.0f,
               "F20: func_pushable resting on rising func_plat is lifted smoothly with platform");

        const Vec3 tram_ofs = sim.entity_offset_by_targetname("crate_tram");
        const Vec3 tr_crate_ofs = sim.entity_offset_by_targetname("crate_train");
        expect(tram_ofs.x > 90.0f && std::abs(tr_crate_ofs.x - tram_ofs.x) < 2.0f,
               "F20: func_pushable resting on moving func_tracktrain rides horizontally in lockstep");
    }
}
