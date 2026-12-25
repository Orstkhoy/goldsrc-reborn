#include "test_harness.hpp"

#include <cmath>

namespace {

gsr::formats::BspSubmodelSpan make_turret_submodel(
    gsr::u32 model_index,
    gsr::u32 first_vertex,
    gsr::Vec3 mins,
    gsr::Vec3 maxs,
    gsr::Vec3 base_origin = {}
) {
    gsr::formats::BspSubmodelSpan sm{};
    sm.model_index = model_index;
    sm.first_vertex = first_vertex;
    sm.vertex_count = 3;
    sm.mins_goldsrc = mins;
    sm.maxs_goldsrc = maxs;
    sm.base_origin_goldsrc = base_origin;
    return sm;
}

} // namespace

void run_campaign_turret_tests() {
    using namespace gsr;

    // 1. F11: SF_TANK_LINEOFSIGHT (16) and SF_TANK_SOUNDON (0x8000) are NOT player-controllable;
    // autonomous enemy turrets with those flags still track and fire at the player!
    {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_turret_submodel(1, 0, {-16.0f, -16.0f, 32.0f}, {16.0f, 16.0f, 64.0f}));
        mesh.submodels.push_back(make_turret_submodel(2, 3, {-16.0f, 184.0f, 32.0f}, {16.0f, 216.0f, 64.0f}));
        mesh.vertices.resize(6);

        // spawnflags = 17 (ACTIVE | LINEOFSIGHT)
        mesh.entities.push_back({"func_tank", {
            {"classname", "func_tank"}, {"targetname", "ai_los_turret"}, {"model", "*1"},
            {"spawnflags", "17"}, {"yawrange", "90"}, {"yawrate", "360"}, {"firerate", "10"}
        }});
        // spawnflags = 32769 (ACTIVE | SOUNDON = 0x8001)
        mesh.entities.push_back({"func_tank", {
            {"classname", "func_tank"}, {"targetname", "ai_snd_turret"}, {"model", "*2"},
            {"spawnflags", "32769"}, {"yawrange", "90"}, {"yawrate", "360"}, {"firerate", "10"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        // Standing right next to ai_los_turret and pressing +use must NOT mount it
        sim.step({48.0f, 0.0f, 36.0f}, {48.0f, 64.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, true, 0.05f);
        expect(!sim.is_controlling_turret(),
               "F11: func_tank with SF_TANK_LINEOFSIGHT (16) is not player-controllable");

        // Stepping in front of both turrets produces autonomous fire events from BOTH
        sim.step({200.0f, 100.0f, 36.0f}, {200.0f, 64.0f, -100.0f}, {-1.0f, 0.0f, 0.0f}, false, 0.25f);
        const auto shots = sim.take_turret_fire_events();
        bool fired_los = false;
        bool fired_snd = false;
        for (const auto& s : shots) {
            if (!s.player_controlled && s.turret_entity_id == 1) fired_los = true;
            if (!s.player_controlled && s.turret_entity_id == 2) fired_snd = true;
        }
        expect(fired_los, "F11: Active func_tank with SF_TANK_LINEOFSIGHT (16) fires autonomously at player");
        expect(fired_snd, "F11: Active func_tank with SF_TANK_SOUNDON (0x8000) fires autonomously at player");
    }

    // 2. F11: yawrange = 0 means unlimited 360-degree rotation (never locks turret to 0 degrees).
    {
        formats::BspWorldMesh mesh{};
        mesh.submodels.push_back(make_turret_submodel(1, 0, {-16.0f, -16.0f, 32.0f}, {16.0f, 16.0f, 64.0f}));
        mesh.vertices.resize(3);

        // Base angle = 0 (+X), yawrange = 0 (unlimited 360 deg), player stands behind at -X (-200, 10, 36)
        mesh.entities.push_back({"func_tank", {
            {"classname", "func_tank"}, {"targetname", "turret_360"}, {"model", "*1"},
            {"spawnflags", "1"}, {"angle", "0"}, {"yawrange", "0"}, {"yawrate", "360"}, {"firerate", "10"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        bool fired = false;
        for (int i = 0; i < 12; ++i) {
            sim.step({-200.0f, 10.0f, 36.0f}, {-200.0f, 64.0f, -10.0f}, {1.0f, 0.0f, 0.0f}, false, 0.10f);
            if (!sim.take_turret_fire_events().empty()) {
                fired = true;
            }
        }
        const f32 yaw = sim.entity_yaw_by_targetname("turret_360");
        expect(std::abs(yaw) > 2.5f,
               "F11: func_tank with yawrange=0 rotates past 140 deg to track player behind it");
        expect(fired, "F11: func_tank with yawrange=0 fires at target outside forward hemisphere");
    }

    // 3. F11: func_tankcontrols links player +use inside the control volume to a named func_tank*
    // (including remote control stands >128u away) and is hidden from BSP rendering.
    {
        formats::BspWorldMesh mesh{};
        // Gun at X=0, remote func_tankcontrols stand at X=220 (>128u away!)
        mesh.submodels.push_back(make_turret_submodel(1, 0, {-16.0f, -16.0f, 32.0f}, {16.0f, 16.0f, 64.0f}));
        mesh.submodels.push_back(make_turret_submodel(2, 3, {200.0f, -24.0f, 0.0f}, {248.0f, 24.0f, 72.0f}));
        mesh.vertices.resize(6);

        // Gun has spawnflags=0 (not active, not directly CANCONTROL) -> operated exclusively via func_tankcontrols
        mesh.entities.push_back({"func_tankmortar", {
            {"classname", "func_tankmortar"}, {"targetname", "bunker_gun"}, {"model", "*1"},
            {"spawnflags", "0"}, {"yawrange", "90"}, {"pitchrange", "45"}, {"firerate", "5"}, {"imagnitude", "120"}
        }});
        mesh.entities.push_back({"func_tankcontrols", {
            {"classname", "func_tankcontrols"}, {"model", "*2"}, {"target", "bunker_gun"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        // Outside func_tankcontrols (near the gun itself): pressing +use does NOT mount
        sim.step({48.0f, 0.0f, 36.0f}, {48.0f, 64.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, true, 0.05f);
        expect(!sim.is_controlling_turret() && sim.take_turret_fire_events().empty(),
               "F11: func_tank without SF_TANK_CANCONTROL does not mount outside func_tankcontrols");

        // Standing inside func_tankcontrols: usable prompt surfaces, +use mounts remote gun
        sim.step({224.0f, 0.0f, 36.0f}, {224.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(sim.has_nearby_usable(), "F11: Standing inside func_tankcontrols surfaces [E] USE prompt");

        sim.step({224.0f, 0.0f, 36.0f}, {224.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        expect(sim.is_controlling_turret(), "F11: +use inside func_tankcontrols mounts named func_tankmortar");

        // Fire while standing at remote control stand (>128u from gun) -> stays mounted and fires player-controlled shot
        world::VehicleControlInput vin{};
        vin.fire_pressed = true;
        sim.set_vehicle_control_input(vin);
        sim.step({224.0f, 0.0f, 36.0f}, {224.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.10f);
        const auto shots = sim.take_turret_fire_events();
        expect(sim.is_controlling_turret() && !shots.empty() &&
               shots[0].player_controlled && shots[0].kind == world::TankWeaponKind::Mortar,
               "F11: Remote func_tankcontrols keeps player mounted and fires Mortar TurretFireEvent");

        // Press +use again to dismount
        vin.fire_pressed = false;
        sim.set_vehicle_control_input(vin);
        sim.step({224.0f, 0.0f, 36.0f}, {224.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        expect(!sim.is_controlling_turret(), "F11: Pressing +use again dismounts func_tankcontrols");
    }

    // 4. F11: func_tankcontrols brush is hidden from rendering by bsp30 builder (submodel_hidden).
    {
        auto bsp_bytes = formats::generate_testchamber_bsp30();
        const auto parsed = formats::build_bsp30_world(bsp_bytes);
        expect(parsed.ok(), "F11: Reference BSP30 builds cleanly");

        // Locate entity lump in bsp_bytes and replace a visible brush entity with func_tankcontrols
        u32 ent_ofs = 0, ent_len = 0;
        std::memcpy(&ent_ofs, bsp_bytes.data() + 4, 4);
        std::memcpy(&ent_len, bsp_bytes.data() + 8, 4);
        std::string ent_str(reinterpret_cast<const char*>(bsp_bytes.data() + ent_ofs), ent_len);
        while (!ent_str.empty() && ent_str.back() == '\0') ent_str.pop_back();

        u32 target_mod = 0u;
        for (const auto& sm : parsed.value().submodels) {
            if (sm.vertex_count > 0u) {
                target_mod = sm.model_index;
                break;
            }
        }
        expect(target_mod > 0u, "F11: Reference BSP30 has a visible brush submodel");
        const std::string needle = "\"*" + std::to_string(target_mod) + "\"";
        const std::size_t pos = ent_str.find(needle);
        expect(pos != std::string::npos, "F11: Located target brush submodel in entity lump");
        if (pos != std::string::npos) {
            const std::size_t block_start = ent_str.rfind('{', pos);
            const std::size_t block_end = ent_str.find('}', pos);
            if (block_start != std::string::npos && block_end != std::string::npos) {
                const std::string replacement =
                    "{\n\"classname\" \"func_tankcontrols\"\n\"model\" \"*" +
                    std::to_string(target_mod) + "\"\n\"target\" \"gun1\"\n}";
                ent_str.replace(block_start, block_end - block_start + 1, replacement);
                ent_str.push_back('\0');
                const u32 new_ofs = static_cast<u32>(bsp_bytes.size());
                const u32 new_len = static_cast<u32>(ent_str.size());
                bsp_bytes.insert(bsp_bytes.end(), ent_str.begin(), ent_str.end());
                write_le<u32>(bsp_bytes, 4, new_ofs);
                write_le<u32>(bsp_bytes, 8, new_len);

                const auto reparsed = formats::build_bsp30_world(bsp_bytes);
                expect(reparsed.ok(), "F11: Patched BSP30 with func_tankcontrols builds cleanly");
                bool found_sub = false;
                u32 vcount = 1u;
                for (const auto& sm : reparsed.value().submodels) {
                    if (sm.model_index == target_mod) {
                        found_sub = true;
                        vcount = sm.vertex_count;
                        break;
                    }
                }
                expect(found_sub && vcount == 0u,
                       "F11: bsp30 builder hides func_tankcontrols submodel geometry (vertex_count == 0)");
            }
        }
    }
}
