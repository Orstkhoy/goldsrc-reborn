#include "test_harness.hpp"
#include "gsr/physics/sv_physics.hpp"

namespace {

void test_v0104_sv_physics_and_3axis_push() {
    const auto bsp = gsr::formats::generate_testchamber_bsp30();
    gsr::physics::BspCollisionWorld world;
    expect(world.load_from_bsp30(bsp).ok(), "v0.10.4: load testchamber BSP for sv_physics");

    // 1. MOVETYPE_TOSS falls under gravity, hits floor, and comes to rest
    {
        gsr::physics::SvPhysEntityState toss{};
        toss.entity_id = 101;
        toss.movetype = gsr::physics::SvMoveType::Toss;
        toss.hull_index = 0u;
        toss.origin_g = {0.0f, -120.0f, 96.0f};
        toss.velocity_g = {40.0f, 0.0f, 0.0f};
        toss.friction = 1.0f;

        bool hit_floor = false;
        bool rested = false;
        for (int i = 0; i < 140; ++i) {
            const auto res = gsr::physics::step_sv_physics_entity(world, toss, 800.0f, 1.0f / 60.0f);
            if (res.hit_solid) hit_floor = true;
            if (res.came_to_rest || (toss.on_ground && std::abs(toss.velocity_g.x) < 1.0f && std::abs(toss.velocity_g.z) < 1.0f)) {
                rested = true;
                break;
            }
        }
        expect(hit_floor && toss.on_ground && rested, "v0.10.4: SvMoveType::Toss falls, slides, and comes to rest on BSP floor");
    }

    // 2. MOVETYPE_BOUNCE reflects upward on floor impact
    {
        gsr::physics::SvPhysEntityState gren{};
        gren.entity_id = 102;
        gren.movetype = gsr::physics::SvMoveType::Bounce;
        gren.hull_index = 0u;
        gren.origin_g = {0.0f, -120.0f, 96.0f};
        gren.velocity_g = {30.0f, 0.0f, -220.0f};
        gren.elasticity = 0.65f;

        bool bounced_up = false;
        for (int i = 0; i < 60; ++i) {
            const auto res = gsr::physics::step_sv_physics_entity(world, gren, 800.0f, 1.0f / 60.0f);
            if (res.hit_solid && gren.velocity_g.z > 40.0f) {
                bounced_up = true;
                break;
            }
        }
        expect(bounced_up, "v0.10.4: SvMoveType::Bounce rebounds upward off floor with GoldSrc overbounce");
    }

    // 3. MOVETYPE_STEP climbs a 16-unit step obstacle (<= 18u sv_stepsize)
    {
        gsr::physics::BspCollisionWorld step_world;
        expect(step_world.load_from_bsp30(bsp).ok(), "v0.10.4: load testchamber BSP for MOVETYPE_STEP");
        // Determine exact floor Z at (0, -160)
        const auto floor_tr = step_world.trace_hull({0.0f, -160.0f, 128.0f}, {0.0f, -160.0f, -256.0f}, 1u);
        const float floor_center_z = floor_tr.end_pos.z;
        const float floor_z = floor_center_z - 36.0f;

        gsr::physics::DynamicSolidBox stair{};
        stair.entity_id = 500;
        stair.mins_goldsrc = {-64.0f, -120.0f, floor_z};
        stair.maxs_goldsrc = { 64.0f,  -40.0f, floor_z + 16.0f};
        step_world.set_dynamic_solids({stair});

        gsr::physics::SvPhysEntityState monster{};
        monster.entity_id = 103;
        monster.movetype = gsr::physics::SvMoveType::Step;
        monster.hull_index = 1u;
        monster.origin_g = {0.0f, -152.0f, floor_center_z};
        monster.on_ground = true;
        monster.step_size = 18.0f;
        monster.friction = 0.0f; // Keep constant forward velocity across test steps

        for (int i = 0; i < 45; ++i) {
            monster.velocity_g.x = 0.0f;
            monster.velocity_g.y = 140.0f;
            (void)gsr::physics::step_sv_physics_entity(step_world, monster, 800.0f, 1.0f / 60.0f);
        }
        expect(monster.origin_g.y > -120.0f && monster.origin_g.z >= floor_center_z + 14.0f,
               "v0.10.4: SvMoveType::Step climbs 16u step onto raised dynamic brush");
    }

    // 4. MOVETYPE_FOLLOW tracks target Mat3x4 transform + local offset, plus water entry detection
    {
        gsr::physics::BspCollisionWorld water_world;
        expect(water_world.load_from_bsp30(bsp).ok(), "v0.10.4: load testchamber BSP for water & FOLLOW");
        water_world.set_water_volumes({
            gsr::physics::VolumeBox{{-128.0f, -200.0f, -64.0f}, {128.0f, 200.0f, 64.0f}, gsr::physics::kContentsSlime}
        });

        gsr::physics::SvPhysEntityState parent{};
        parent.entity_id = 10;
        parent.origin_g = {10.0f, 20.0f, 10.0f};
        parent.angles_deg = {0.0f, 90.0f, 0.0f}; // +90 deg yaw: local +X -> world +Y

        gsr::physics::SvPhysEntityState child{};
        child.entity_id = 11;
        child.movetype = gsr::physics::SvMoveType::Follow;
        child.aiment_id = 10;
        child.follow_offset_g = {15.0f, 0.0f, 5.0f};

        const auto fres = gsr::physics::step_sv_physics_entity(water_world, child, 800.0f, 1.0f / 60.0f, &parent);
        expect(std::abs(child.origin_g.x - 10.0f) < 0.05f &&
               std::abs(child.origin_g.y - 35.0f) < 0.05f &&
               std::abs(child.origin_g.z - 15.0f) < 0.05f,
               "v0.10.4: SvMoveType::Follow rotates local offset through parent Mat3x4");
        expect(fres.entered_water && child.water_type == gsr::physics::kContentsSlime,
               "v0.10.4: sv_physics detects slime volume contents on water entry");
    }

    // 5. Coupled 3-axis brush mover rider carry & overlap push resolution
    {
        gsr::physics::BrushMoverTransformDelta delta{};
        delta.pivot_old_g = {0.0f, 0.0f, 0.0f};
        delta.translation_g = {0.0f, 0.0f, 10.0f};
        delta.delta_angles_deg = {0.0f, 90.0f, 0.0f}; // +90 deg yaw around origin + +10 Z translation

        const gsr::Vec3 carry = gsr::physics::compute_3axis_rider_carry_goldsrc({20.0f, 0.0f, 4.0f}, delta);
        // (20, 0, 4) rotated +90 yaw -> (0, 20, 4) + (0, 0, 10) = (0, 20, 14) => delta = (-20, +20, +10)
        expect(std::abs(carry.x - (-20.0f)) < 0.05f &&
               std::abs(carry.y - 20.0f) < 0.05f &&
               std::abs(carry.z - 10.0f) < 0.05f,
               "v0.10.4: compute_3axis_rider_carry_goldsrc couples 3-axis rotation + translation");

        gsr::physics::BspCollisionWorld push_world;
        expect(push_world.load_from_bsp30(bsp).ok(), "v0.10.4: load BSP for 3-axis push");
        const auto fl = push_world.trace_hull({0.0f, -120.0f, 128.0f}, {0.0f, -120.0f, -256.0f}, 1u);
        gsr::Vec3 actor_g = {0.0f, -120.0f, fl.end_pos.z + 4.0f};

        // Place a moved dynamic brush overlapping actor_g after moving +12u along +X
        gsr::physics::DynamicSolidBox mover{};
        mover.entity_id = 777;
        mover.mins_goldsrc = {actor_g.x - 50.0f, actor_g.y - 32.0f, actor_g.z - 32.0f};
        mover.maxs_goldsrc = {actor_g.x - 6.0f,  actor_g.y + 32.0f, actor_g.z + 32.0f}; // overlaps Hull 1 [-16..+16] by 10u!
        push_world.set_dynamic_solids({mover});

        gsr::physics::BrushMoverTransformDelta push_delta{};
        push_delta.pivot_old_g = {actor_g.x - 40.0f, actor_g.y, actor_g.z};
        push_delta.translation_g = {14.0f, 0.0f, 0.0f};
        bool blocked = true;
        const bool pushed = gsr::physics::resolve_3axis_brush_push_goldsrc(push_world, actor_g, 1u, push_delta, &blocked);
        expect(pushed && !blocked && push_world.point_contents(actor_g, 1u) != gsr::physics::kContentsSolid,
               "v0.10.4: resolve_3axis_brush_push_goldsrc pushes actor cleanly out of moving brush hull");
    }
}

void test_v0104_pmove_duck_fuser2_fall_materials_and_hazards() {
    const auto bsp = gsr::formats::generate_testchamber_bsp30();
    gsr::physics::BspCollisionWorld world;
    expect(world.load_from_bsp30(bsp).ok(), "v0.10.4: load testchamber BSP for PlayerMove");

    const auto fl = world.trace_hull({0.0f, -120.0f, 128.0f}, {0.0f, -120.0f, -256.0f}, 1u);
    const gsr::Vec3 spawn_eye_yup = gsr::physics::BspCollisionWorld::goldsrc_to_yup(
        {fl.end_pos.x, fl.end_pos.y, fl.end_pos.z + 28.0f}
    );

    // 1. Smooth 0.4s PM_Duck transition + duck-tap cancel
    {
        gsr::physics::PlayerMove pm;
        pm.spawn_at_yup(spawn_eye_yup, 0.0f);
        gsr::physics::MoveCommand cmd{};
        pm.step(world, cmd, 0.05f);
        const float stand_eye_y = pm.eye_position_yup().y;

        cmd.crouch = true;
        pm.step(world, cmd, 0.10f); // 100ms into 400ms transition
        expect(pm.is_in_duck() && !pm.is_crouching(),
               "v0.10.4: PM_Duck enters smooth in_duck transition before full crouch");
        const float mid_eye_y = pm.eye_position_yup().y;
        expect(mid_eye_y < stand_eye_y - 0.5f && mid_eye_y > stand_eye_y - 32.0f,
               "v0.10.4: PM_Duck smoothly interpolates eye height mid-transition");

        // Complete the 0.4s duck transition
        for (int i = 0; i < 8; ++i) pm.step(world, cmd, 0.05f);
        expect(pm.is_crouching() && !pm.is_in_duck(),
               "v0.10.4: PM_Duck completes full Hull-3 crouch after 0.4s");
        expect(std::abs((stand_eye_y - pm.eye_position_yup().y) - 34.0f) < 1.5f,
               "v0.10.4: crouched camera rests ~34u below standing eye (floor+30 vs floor+64)");
    }

    // 2. CS 1.6 fuser2 consecutive jump stamina penalty & decay
    {
        gsr::physics::PlayerMove pm;
        gsr::physics::MoveParams params{};
        params.cs_movement = true;
        pm.set_params(params);
        pm.spawn_at_yup(spawn_eye_yup, 0.0f);

        gsr::physics::MoveCommand cmd{};
        pm.step(world, cmd, 0.05f);

        cmd.jump = true;
        pm.step(world, cmd, 0.016f);
        const float first_jump_vz = pm.velocity_goldsrc().z;
        expect(pm.last_events().jumped && pm.fuser2_ms() >= 1200.0f,
               "v0.10.4: first CS jump sets fuser2_ms jump stamina timer (~1315.8ms)");

        // Let player land while releasing jump (< 1.3s total flight ~0.67s so fuser2_ms is still > 500ms!)
        cmd.jump = false;
        for (int i = 0; i < 55 && !pm.is_on_ground(); ++i) {
            pm.step(world, cmd, 0.016f);
        }
        expect(pm.is_on_ground() && pm.fuser2_ms() > 300.0f,
               "v0.10.4: player lands with active remaining fuser2_ms stamina");

        cmd.jump = true;
        pm.step(world, cmd, 0.016f);
        const float second_jump_vz = pm.velocity_goldsrc().z;
        expect(pm.last_events().jumped && second_jump_vz < first_jump_vz - 20.0f,
               "v0.10.4: consecutive CS jump receives authentic fuser2 vertical velocity penalty");
    }

    // 3. PM_CheckFalling fall damage curve (safe <= 580 ups, progressive > 580 ups)
    {
        gsr::physics::PlayerMove pm;
        pm.spawn_at_yup({spawn_eye_yup.x, 260.0f, spawn_eye_yup.z}, 0.0f);
        // Accelerate downward inside 320u room ceiling to > 750 ups before hitting floor
        pm.add_velocity_goldsrc({0.0f, 0.0f, -520.0f});
        gsr::physics::MoveCommand cmd{};
        float got_fall_dmg = 0.0f;
        bool landed = false;
        for (int i = 0; i < 90; ++i) {
            pm.step(world, cmd, 0.016f);
            if (pm.last_events().landed) {
                landed = true;
                got_fall_dmg = pm.last_events().fall_damage;
                break;
            }
        }
        expect(landed && got_fall_dmg > 15.0f,
               "v0.10.4: PM_CheckFalling computes positive GoldSrc fall damage above 580 ups impact");
    }

    // 4. PM_TraceTexture -> MaterialSurfaceMap + FireBullets3 trace_wall_exit_goldsrc
    {
        const std::string hit_tex = world.trace_texture(
            {0.0f, -120.0f, fl.end_pos.z + 8.0f},
            {0.0f, -120.0f, fl.end_pos.z - 64.0f}
        );
        expect(!hit_tex.empty(), "v0.10.4: BspCollisionWorld::trace_texture returns floor BSP miptex name");

        gsr::formats::MaterialSurfaceMap mat_map;
        (void)mat_map.load_materials_txt("M " + hit_tex + "\n");
        expect(mat_map.classify(hit_tex) == gsr::formats::kCharTexMetal,
               "v0.10.4: MaterialSurfaceMap classifies traced BSP floor texture");

        gsr::physics::BspCollisionWorld pen_world;
        expect(pen_world.load_from_bsp30(bsp).ok(), "v0.10.4: load BSP for trace_wall_exit_goldsrc");
        gsr::physics::DynamicSolidBox wall20{};
        wall20.entity_id = 888;
        wall20.mins_goldsrc = {40.0f, -180.0f, fl.end_pos.z - 36.0f};
        wall20.maxs_goldsrc = {60.0f,  -60.0f, fl.end_pos.z + 64.0f}; // 20u thick along X
        pen_world.set_dynamic_solids({wall20});

        gsr::Vec3 exit_pos{}, exit_nrm{};
        float thickness = 0.0f;
        const bool ok_thin = pen_world.trace_wall_exit_goldsrc(
            {40.0f, -120.0f, fl.end_pos.z + 10.0f}, {1.0f, 0.0f, 0.0f}, 36.0f,
            exit_pos, exit_nrm, thickness
        );
        expect(ok_thin && thickness >= 18.0f && thickness <= 26.0f && exit_pos.x >= 59.5f,
               "v0.10.4: trace_wall_exit_goldsrc finds exact exit face and ~20u thickness");

        const bool ok_too_thick = pen_world.trace_wall_exit_goldsrc(
            {40.0f, -120.0f, fl.end_pos.z + 10.0f}, {1.0f, 0.0f, 0.0f}, 12.0f,
            exit_pos, exit_nrm, thickness
        );
        expect(!ok_too_thick, "v0.10.4: trace_wall_exit_goldsrc rejects wall thicker than max_thickness");
    }

    // 5. Engine slime/lava & 12s drowning hazard damage ticks
    {
        gsr::runtime::Engine eng;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.load_default_testchamber = true;
        expect(eng.initialize(cfg).ok(), "v0.10.4: initialize Engine for water/slime/drown test");
        expect(eng.player_health() == 100, "v0.10.4: player starts at 100 HP");

        // Submerge player completely in a deep water volume (-512..512, Z:-64..256) and step > 12.5s -> drown damage!
        auto& mut_col = const_cast<gsr::physics::BspCollisionWorld&>(eng.collision());
        mut_col.set_water_volumes({
            gsr::physics::VolumeBox{{-512.0f, -512.0f, -64.0f}, {512.0f, 512.0f, 256.0f}, gsr::physics::kContentsWater}
        });
        gsr::physics::MoveCommand float_idle{};
        for (int i = 0; i < 260; ++i) {
            eng.step_player(float_idle, 0.05f); // 13.0s underwater (> 12.0s air supply; step_player clamps dt<=0.05s)
        }
        const int hp_after_drown = eng.player_health();
        expect(eng.player().water_level() == 3 && hp_after_drown < 100,
               "v0.10.4: 12s full submersion (water_level == 3) triggers GoldSrc drowning damage ticks");

        // Switch volume to kContentsLava -> rapid lava hazard burn damage!
        mut_col.set_water_volumes({
            gsr::physics::VolumeBox{{-512.0f, -512.0f, -64.0f}, {512.0f, 512.0f, 256.0f}, gsr::physics::kContentsLava}
        });
        for (int i = 0; i < 24; ++i) {
            eng.step_player(float_idle, 0.05f);
        }
        expect(eng.player().water_type() == gsr::physics::kContentsLava && eng.player_health() < hp_after_drown - 10,
               "v0.10.4: kContentsLava applies rapid GoldSrc lava burn damage ticks");
        eng.shutdown();
    }
}

void test_v0104_npc_studio_hitgroups_vehicles_and_turrets() {
    // 1. HL1 NPC 7-hitgroup Studio OBB multipliers (HEAD 4x, STOMACH 1.25x, Leg 0.75x)
    {
        gsr::formats::BspWorldMesh mesh{};
        mesh.entities.push_back(gsr::formats::BspEntityData{
            "monster_human_grunt",
            {
                {"classname", "monster_human_grunt"},
                {"origin", "200 0 0"},
                {"angle", "180"}
            }
        });
        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh, false, true);
        expect(sim.npc_count() == 1u, "v0.10.4: spawned monster_human_grunt for OBB hitgroup test");

        // NPC origin_goldsrc is at feet {200, 0, 0} (height 72):
        // Head OBB around Z ~ +62, Stomach around Z ~ +33, Legs around Z ~ +14
        const auto head_hit = sim.raycast_npc_hitbox({0.0f, 0.0f, 62.0f}, {300.0f, 0.0f, 62.0f});
        expect(head_hit.hit && head_hit.hitgroup == gsr::formats::kHitGroupHead &&
               std::abs(head_hit.damage_multiplier - 4.0f) < 0.01f,
               "v0.10.4: NPC head raycast hits kHitGroupHead with 4.0x GoldSrc damage multiplier");

        const auto stomach_hit = sim.raycast_npc_hitbox({0.0f, 0.0f, 33.0f}, {300.0f, 0.0f, 33.0f});
        expect(stomach_hit.hit && stomach_hit.hitgroup == gsr::formats::kHitGroupStomach &&
               std::abs(stomach_hit.damage_multiplier - 1.25f) < 0.01f,
               "v0.10.4: NPC stomach raycast hits kHitGroupStomach with 1.25x multiplier");

        const auto leg_hit = sim.raycast_npc_hitbox({0.0f, -6.0f, 14.0f}, {300.0f, -6.0f, 14.0f});
        expect(leg_hit.hit &&
               (leg_hit.hitgroup == gsr::formats::kHitGroupLeftLeg || leg_hit.hitgroup == gsr::formats::kHitGroupRightLeg) &&
               std::abs(leg_hit.damage_multiplier - 0.75f) < 0.01f,
               "v0.10.4: NPC leg raycast hits leg OBB with 0.75x multiplier");
    }

    // 2. Controllable func_tracktrain + func_traincontrols (forward gears 1..4, stop 0, reverse -1, dismount)
    {
        gsr::formats::BspWorldMesh mesh{};
        mesh.vertices.resize(6);

        gsr::formats::BspSubmodelSpan sm_train{};
        sm_train.model_index = 1u;
        sm_train.first_vertex = 0u;
        sm_train.vertex_count = 3u;
        sm_train.mins_goldsrc = {-48.0f, -32.0f, 0.0f};
        sm_train.maxs_goldsrc = { 48.0f,  32.0f, 16.0f};
        mesh.submodels.push_back(sm_train);

        gsr::formats::BspSubmodelSpan sm_ctrl{};
        sm_ctrl.model_index = 2u;
        sm_ctrl.first_vertex = 3u;
        sm_ctrl.vertex_count = 3u;
        sm_ctrl.mins_goldsrc = {-32.0f, -32.0f, 16.0f};
        sm_ctrl.maxs_goldsrc = { 32.0f,  32.0f, 72.0f};
        mesh.submodels.push_back(sm_ctrl);

        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt1"}, {"target", "pt2"}, {"origin", "0 0 8"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt2"}, {"target", "pt3"}, {"origin", "240 0 8"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt3"}, {"origin", "480 0 8"}}});
        mesh.entities.push_back({
            "func_tracktrain",
            {
                {"classname", "func_tracktrain"},
                {"model", "*1"},
                {"targetname", "tram1"},
                {"target", "pt1"},
                {"speed", "0"},
                {"maxspeed", "200"}
            }
        });
        mesh.entities.push_back({
            "func_traincontrols",
            {
                {"classname", "func_traincontrols"},
                {"model", "*2"},
                {"target", "tram1"}
            }
        });

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);

        const gsr::Vec3 p_org{0.0f, 0.0f, 52.0f};
        const gsr::Vec3 p_eye = gsr::physics::BspCollisionWorld::goldsrc_to_yup({0.0f, 0.0f, 80.0f});
        const gsr::Vec3 look_fwd{1.0f, 0.0f, 0.0f};

        // Mount via +use while standing inside func_traincontrols
        sim.step(p_org, p_eye, look_fwd, true, 0.05f);
        expect(sim.is_controlling_vehicle() && sim.controlled_vehicle_gear() == 0,
               "v0.10.4: +use inside func_traincontrols mounts controllable func_tracktrain in neutral gear 0");

        // Tap W twice -> gear 1 -> gear 2, advance forward along track
        gsr::world::VehicleControlInput vin{};
        vin.forward = 1.0f;
        sim.set_vehicle_control_input(vin);
        sim.step(p_org, p_eye, look_fwd, false, 0.05f);
        expect(sim.controlled_vehicle_gear() == 1, "v0.10.4: W tap shifts func_tracktrain to gear 1");

        vin.forward = 0.0f;
        sim.set_vehicle_control_input(vin);
        auto rider_pos = [&]() -> gsr::Vec3 {
            const gsr::Vec3 ofs = sim.entity_offset_by_targetname("tram1");
            return {p_org.x + ofs.x, p_org.y + ofs.y, p_org.z + ofs.z};
        };
        for (int i = 0; i < 20; ++i) sim.step(rider_pos(), p_eye, look_fwd, false, 0.05f);
        const float fwd_x = sim.entity_offset_by_targetname("tram1").x;
        expect(fwd_x > 25.0f, "v0.10.4: controllable func_tracktrain advances forward along path_track");

        // Tap S twice (gear 1 -> 0 -> -1 reverse, respecting 0.26s gear shift debounce) and verify reverse travel!
        vin.forward = -1.0f;
        sim.set_vehicle_control_input(vin);
        sim.step(rider_pos(), p_eye, look_fwd, false, 0.05f); // -> gear 0
        vin.forward = 0.0f;
        sim.set_vehicle_control_input(vin);
        for (int i = 0; i < 6; ++i) sim.step(rider_pos(), p_eye, look_fwd, false, 0.05f); // 0.30s > 0.26s debounce
        vin.forward = -1.0f;
        sim.set_vehicle_control_input(vin);
        sim.step(rider_pos(), p_eye, look_fwd, false, 0.05f); // -> gear -1
        expect(sim.controlled_vehicle_gear() == -1, "v0.10.4: S shifts func_tracktrain into reverse gear -1");

        vin.forward = 0.0f;
        sim.set_vehicle_control_input(vin);
        for (int i = 0; i < 12; ++i) sim.step(rider_pos(), p_eye, look_fwd, false, 0.05f);
        expect(sim.entity_offset_by_targetname("tram1").x < fwd_x - 8.0f,
               "v0.10.4: func_tracktrain reverses backward along previous path_track node");

        // Jump dismounts cleanly
        vin.jump_pressed = true;
        sim.set_vehicle_control_input(vin);
        sim.step(rider_pos(), p_eye, look_fwd, false, 0.05f);
        expect(!sim.is_controlling_vehicle(), "v0.10.4: jump dismounts controllable func_tracktrain");
    }

    // 3. Controllable free-steering func_vehicle + func_vehiclecontrols
    {
        const auto bsp = gsr::formats::generate_testchamber_bsp30();
        gsr::physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp).ok(), "v0.10.4: load BSP for func_vehicle");
        const auto fl = col.trace_hull({0.0f, -120.0f, 128.0f}, {0.0f, -120.0f, -256.0f}, 1u);
        const float fz = fl.end_pos.z - 36.0f;

        gsr::formats::BspWorldMesh mesh{};
        mesh.vertices.resize(6);
        gsr::formats::BspSubmodelSpan sm_veh{};
        sm_veh.model_index = 1u;
        sm_veh.first_vertex = 0u;
        sm_veh.vertex_count = 3u;
        sm_veh.mins_goldsrc = {-32.0f, -144.0f, fz + 2.0f};
        sm_veh.maxs_goldsrc = { 32.0f,  -96.0f, fz + 24.0f};
        mesh.submodels.push_back(sm_veh);

        gsr::formats::BspSubmodelSpan sm_vctrl{};
        sm_vctrl.model_index = 2u;
        sm_vctrl.first_vertex = 3u;
        sm_vctrl.vertex_count = 3u;
        sm_vctrl.mins_goldsrc = {-32.0f, -144.0f, fz + 24.0f};
        sm_vctrl.maxs_goldsrc = { 32.0f,  -96.0f, fz + 84.0f};
        mesh.submodels.push_back(sm_vctrl);

        mesh.entities.push_back({
            "func_vehicle",
            {
                {"classname", "func_vehicle"},
                {"model", "*1"},
                {"targetname", "jeep1"},
                {"speed", "240"},
                {"acceleration", "5"}
            }
        });
        mesh.entities.push_back({
            "func_vehiclecontrols",
            {
                {"classname", "func_vehiclecontrols"},
                {"model", "*2"},
                {"target", "jeep1"}
            }
        });

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        const gsr::Vec3 p_org{0.0f, -120.0f, fz + 48.0f};
        const gsr::Vec3 p_eye = gsr::physics::BspCollisionWorld::goldsrc_to_yup({0.0f, -120.0f, fz + 76.0f});
        sim.step(p_org, p_eye, {1.0f, 0.0f, 0.0f}, true, 0.05f, &col);
        expect(sim.is_controlling_vehicle(), "v0.10.4: +use mounts CS 1.6 func_vehicle");

        gsr::world::VehicleControlInput vin{};
        vin.forward = 1.0f;
        vin.right = 1.0f; // steer right while accelerating
        sim.set_vehicle_control_input(vin);
        for (int i = 0; i < 18; ++i) {
            sim.step(p_org, p_eye, {1.0f, 0.0f, 0.0f}, false, 0.05f, &col);
        }
        const gsr::Vec3 vofs = sim.entity_offset_by_targetname("jeep1");
        const float vyaw = sim.entity_yaw_by_targetname("jeep1");
        expect((std::abs(vofs.x) + std::abs(vofs.y)) > 10.0f && std::abs(vyaw) > 0.05f,
               "v0.10.4: func_vehicle accelerates and steers yaw cleanly across BSP floor");
    }

    // 4. Mounted Weapons / Turrets (func_tank, func_tankrocket) mount, aim clamping & fire event
    {
        gsr::formats::BspWorldMesh mesh{};
        mesh.vertices.resize(3);
        gsr::formats::BspSubmodelSpan sm_tank{};
        sm_tank.model_index = 1u;
        sm_tank.first_vertex = 0u;
        sm_tank.vertex_count = 3u;
        sm_tank.mins_goldsrc = {40.0f, -16.0f, 24.0f};
        sm_tank.maxs_goldsrc = {80.0f,  16.0f, 56.0f};
        mesh.submodels.push_back(sm_tank);

        // spawnflags 32 = SF_TANK_CANCONTROL
        mesh.entities.push_back({
            "func_tankrocket",
            {
                {"classname", "func_tankrocket"},
                {"model", "*1"},
                {"targetname", "turret_rpg"},
                {"spawnflags", "32"},
                {"yawrange", "45"},
                {"pitchrange", "30"},
                {"firerate", "4"},
                {"iMagnitude", "120"},
                {"barrel", "32"}
            }
        });

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        const gsr::Vec3 p_org{0.0f, 0.0f, 36.0f};
        const gsr::Vec3 p_eye = gsr::physics::BspCollisionWorld::goldsrc_to_yup({0.0f, 0.0f, 64.0f});
        // Look at turret (+X in GoldSrc -> +X in Y-up) and press +use
        sim.step(p_org, p_eye, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        expect(sim.is_controlling_turret(), "v0.10.4: +use mounts controllable func_tankrocket");

        // Aim 20 deg right (within 45 deg yawrange) and hold primary fire
        gsr::world::VehicleControlInput tin{};
        tin.fire_pressed = true;
        sim.set_vehicle_control_input(tin);
        const gsr::Vec3 aim_look = gsr::physics::BspCollisionWorld::goldsrc_to_yup(
            {std::cos(0.35f), -std::sin(0.35f), 0.0f}
        );
        sim.step(p_org, p_eye, aim_look, false, 0.10f);
        const auto shots = sim.take_turret_fire_events();
        expect(!shots.empty() &&
               shots[0].kind == gsr::world::TankWeaponKind::Rocket &&
               shots[0].player_controlled &&
               shots[0].damage >= 100.0f,
               "v0.10.4: mounted func_tankrocket rotates toward aim and emits Rocket TurretFireEvent");
    }
}

void test_v0104_cs_gunplay_wallbang_backstab_nvg_and_round_reset() {
    // 1. ModArsenal 2D KickBack + punchangle spring, crouch spread tightening & grenade pin-pull hold
    {
        gsr::world::ModArsenal ars;
        ars.configure(gsr::world::ModProfile::CounterStrike, gsr::world::build_cstrike_weapon_catalog());
        ars.reset_loadout(1u);
        std::string aux;
        gsr::world::ModFireEvent ev_stand{}, ev_crouch{};
        const auto first_shots = [&](std::string_view gun) {
            expect(ars.give_weapon(gun, true), "v0.10.4: give weapon");
            // Let draw cooldown elapse
            for (int i = 0; i < 20; ++i) (void)ars.step(false, false, false, 0.0f, true, 0.05f, ev_stand, aux, false);
            // Measure first-shot crouch spread vs standing spread on identical fresh state
            gsr::world::ModArsenal ars_crouch = ars;
            expect(ars.step(true, false, false, 0.0f, true, 0.016f, ev_stand, aux, false), "v0.10.4: fires standing");
            expect(ars_crouch.step(true, false, false, 0.0f, true, 0.016f, ev_crouch, aux, true), "v0.10.4: fires crouched");
        };
        first_shots("weapon_usp");
        expect(ev_crouch.spread < ev_stand.spread * 0.85f, "v0.10.4: crouching tightens CS 1.6 pistol spread");
        first_shots("weapon_ak47");
        expect(ev_crouch.spread == ev_stand.spread, "#145: rifles are as accurate standing as ducked, like in the original");
        expect(ars.active_def() != nullptr && ars.active_def()->penetration_power == 2u,
               "v0.10.4: AK-47 carries authentic CS 1.6 penetration_power=2");

        // Fire 6 sustained rounds on AK-47 -> accumulate vertical + lateral 2D KickBack punchangle
        for (int i = 0; i < 60; ++i) {
            (void)ars.step(true, false, false, 0.0f, true, 0.016f, ev_stand, aux, false);
        }
        const gsr::Vec2 peak_punch = ars.punch_angle_deg();
        expect(peak_punch.x > 1.2f && std::abs(peak_punch.y) > 0.05f,
               "v0.10.4: sustained AK-47 spray builds 2D vertical + lateral KickBack punchangle");

        // Release trigger -> PM_DropPunchAngle spring decays back to zero
        for (int i = 0; i < 80; ++i) {
            (void)ars.step(false, false, false, 0.0f, true, 0.02f, ev_stand, aux, false);
        }
        expect(std::abs(ars.punch_angle_deg().x) < 0.05f && std::abs(ars.punch_angle_deg().y) < 0.05f,
               "v0.10.4: PM_DropPunchAngle decays punchangle smoothly back to zero");

        // Grenade pin-pull hold-and-release: holding LMB pulls pin without throwing; releasing LMB throws!
        expect(ars.give_weapon("weapon_hegrenade", true), "v0.10.4: give weapon_hegrenade");
        for (int i = 0; i < 20; ++i) (void)ars.step(false, false, false, 0.0f, true, 0.05f, ev_stand, aux, false);

        gsr::world::ModFireEvent ev_gren{};
        const bool thrown_on_press = ars.step(true, false, false, 0.0f, true, 0.05f, ev_gren, aux, false);
        expect(!thrown_on_press && ars.is_grenade_pin_pulled(),
               "v0.10.4: holding primary fire on CS grenade pulls pin and holds throw");
        const bool thrown_while_held = ars.step(true, false, false, 0.0f, true, 0.25f, ev_gren, aux, false);
        expect(!thrown_while_held && ars.is_grenade_pin_pulled(),
               "v0.10.4: continuing to hold primary fire keeps grenade cooked in hand");
        const bool thrown_on_release = ars.step(false, false, false, 0.0f, true, 0.05f, ev_gren, aux, false);
        expect(thrown_on_release && ev_gren.is_grenade && !ars.is_grenade_pin_pulled(),
               "v0.10.4: releasing primary fire throws pin-pulled CS grenade");
    }

    // 2. CsRoundManager objective payouts ($3500 bomb, +$800 T bomb-planted bonus, $3600 hostage)
    {
        gsr::world::CsRoundManager rm;
        rm.reset();
        (void)rm.step(3.5f, true, true); // End freeze time -> Live
        expect(rm.plant_bomb(), "v0.10.4: plant bomb transitions round to BombPlanted");
        expect(rm.defuse_bomb(), "v0.10.4: defuse bomb ends round for CTs");
        const auto& ev = rm.last_event();
        // CT defuse win = $3500; T first loss ($1400) + bomb-planted team bonus ($800) = $2200!
        expect(ev.ct_won && ev.ct_money_award == 3500 && ev.t_money_award == 2200,
               "v0.10.4: BombDefused pays CTs $3500 and Ts $1400 + $800 bomb-planted bonus ($2200)");

        gsr::world::CsRoundManager rm_hostage;
        rm_hostage.reset();
        (void)rm_hostage.step(3.5f, true, true, true);
        expect(rm_hostage.force_round_end(true, "All Hostages Rescued!", gsr::world::CsRoundEndReason::AllHostagesRescued),
               "v0.10.4: force_round_end AllHostagesRescued");
        expect(rm_hostage.last_event().ct_money_award == 3600,
               "v0.10.4: AllHostagesRescued pays CTs $3600");
    }

    // 3. C4 defuse wall-occlusion rejection
    {
        const auto bsp = gsr::formats::generate_testchamber_bsp30();
        gsr::physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp).ok(), "v0.10.4: load BSP for C4 wall-occlusion test");

        gsr::world::CsMatchSystem match;
        gsr::formats::BspWorldMesh mesh{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1u;
        sm.mins_goldsrc = {-128.0f, -200.0f, -64.0f};
        sm.maxs_goldsrc = { 128.0f,    0.0f, 128.0f};
        mesh.submodels.push_back(sm);
        std::vector<gsr::formats::BspEntityData> ents{
            {"func_bomb_target", {{"classname", "func_bomb_target"}, {"model", "*1"}}}
        };
        match.load_from_bsp_entities(ents, mesh);
        match.reset_bomb_state(true);

        gsr::world::CsMatchEvents ev{};
        for (int i = 0; i < 40 && !match.c4_planted(); ++i) {
            ev.clear();
            match.step_player_c4({0.0f, -120.0f, 36.0f}, gsr::world::kCsTeamT, true, false, false, 0.1f, ev, &col, true);
        }
        expect(match.c4_planted(), "v0.10.4: C4 planted at (0, -120)");

        // Place a solid 16u wall between C4 (x=0) and CT defuser (x=48, within 96u range!)
        gsr::physics::DynamicSolidBox wall{};
        wall.entity_id = 901;
        wall.mins_goldsrc = {16.0f, -180.0f, -64.0f};
        wall.maxs_goldsrc = {32.0f,  -60.0f, 128.0f};
        col.set_dynamic_solids({wall});

        ev.clear();
        match.step_player_c4({48.0f, -120.0f, 36.0f}, gsr::world::kCsTeamCT, false, true, true, 0.5f, ev, &col, true);
        expect(!match.bomb_state().defusing_active && match.bomb_state().defuse_progress == 0.0f,
               "v0.10.4: CT cannot defuse C4 through an occluding solid wall");

        // Remove wall -> clear LOS -> defusal starts immediately! (step 5 * 0.1s = 0.5s since step_player_c4 clamps dt<=0.1s)
        col.set_dynamic_solids({});
        for (int i = 0; i < 5; ++i) {
            ev.clear();
            match.step_player_c4({48.0f, -120.0f, 36.0f}, gsr::world::kCsTeamCT, false, true, true, 0.1f, ev, &col, true);
        }
        expect(match.bomb_state().defusing_active && match.bomb_state().defuse_progress > 0.05f,
               "v0.10.4: CT begins defusing C4 once unobstructed LOS exists");
    }

    // 4. End-to-end Engine CS 1.6: FireBullets3 wallbanging, Knife 3x backstab, NightVision buy/toggle & Inter-Round Breakable Reset
    {
        gsr::runtime::Engine eng;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.load_default_testchamber = false;
        expect(eng.initialize(cfg).ok(), "v0.10.4: initialize Engine for CS 1.6 combat & reset tests");

        // Activate Counter-Strike mod profile via registered liblist.gam
        const std::string liblist = "game \"Counter-Strike\"\ngamedir \"cstrike\"\n";
        eng.register_external_asset("liblist.gam", std::vector<gsr::u8>(liblist.begin(), liblist.end()));
        eng.refresh_mod_from_assets();
        expect(eng.mod_arsenal().is_active(), "v0.10.4: Counter-Strike ModArsenal activated");

        expect(eng.load_bundled_testchamber().ok(), "v0.10.4: load testchamber in CS mode");
        (void)eng.execute_command("mp_freezetime 0");
        // Advance past initial freeze time so round is Live
        for (int i = 0; i < 40; ++i) {
            gsr::physics::MoveCommand idle{};
            eng.step_player(idle, 0.1f);
        }

        // 4a. NightVision purchase (`buy nvgs`, $1250) + `nightvision` toggle
        eng.mod_arsenal().set_money(5000);
        expect(!eng.has_nightvision() && !eng.is_nightvision_on(), "v0.10.4: NVG initially unowned");
        (void)eng.execute_command("buy nvgs");
        expect(eng.has_nightvision() && eng.mod_arsenal().money() == 3750,
               "v0.10.4: `buy nvgs` purchases NightVision Goggles for $1250");
        (void)eng.execute_command("nightvision");
        expect(eng.is_nightvision_on(), "v0.10.4: `nightvision` command toggles NVG on");
        (void)eng.execute_command("nightvision");
        expect(!eng.is_nightvision_on(), "v0.10.4: `nightvision` command toggles NVG off");

        // 4b. FireBullets3 wallbanging through a dynamic breakable/wall into an enemy T bot
        (void)eng.execute_command("bot_stop 1");
        (void)eng.execute_command("bot_freeze 1");
        (void)eng.execute_command("bot_add_t");
        expect(!eng.cs_match().bots().empty(), "v0.10.4: spawned T bot for backstab test");

        const gsr::Vec3 p_org = eng.player().origin_goldsrc();
        const float floor_z = p_org.z - 36.0f;
        // Teleport T bot 140u directly along +X in GoldSrc (yaw=pi/2 in Vulkan camera space faces +X!)
        eng.cs_match().teleport_bot(0u, {p_org.x + 140.0f, p_org.y, floor_z + 36.0f}, 0.0f);

        // Inject a 16u thick solid wall at p_org.x + 60..76 via a non-breakable static dynamic solid on world_sim?
        // Even better: test chamber already supports dynamic solids; let's test Knife 3x backstab first while unobstructed!
        expect(eng.mod_arsenal().give_weapon("weapon_knife", true), "v0.10.4: equip weapon_knife");
        for (int i = 0; i < 20; ++i) {
            gsr::physics::MoveCommand idle{};
            eng.step_player(idle, 0.05f);
        }

        // Place T bot 44u in front of player along +X, ALSO facing +X (yaw_rad = 0.0f -> back turned to player!)
        eng.cs_match().teleport_bot(0u, {p_org.x + 44.0f, p_org.y, p_org.z}, 0.0f);
        {
            // In player_move / engine_combat: camera yaw = -pi/2 faces +X in GoldSrc? Let's check player eye -> target yaw!
            // Vulkan Y-up forward for yaw: fx = sin(yaw), fz = -cos(yaw) -> GoldSrc (fx, -fz, fy) = (sin(yaw), cos(yaw), 0).
            // So yaw = +pi/2 gives GoldSrc forward = (+1, 0, 0)!
            gsr::physics::MoveCommand stab{};
            stab.yaw = 1.5707963f;
            stab.pitch = 0.0f;
            stab.alt_fire = true;
            eng.step_player(stab, 0.02f);
        }
        expect(!eng.cs_match().bots()[0].alive,
               "v0.10.4: CS 1.6 knife alt-fire backstab deals 3x (195) instant lethal damage from behind");

        // Respawn a fresh T bot facing TOWARD the player (yaw_rad = pi -> facing -X) -> front stab = 65 dmg (survives!)
        (void)eng.execute_command("bot_kick");
        (void)eng.execute_command("bot_add_t");
        for (int i = 0; i < 30; ++i) {
            gsr::physics::MoveCommand idle{};
            idle.yaw = 1.5707963f;
            eng.step_player(idle, 0.05f);
        }
        eng.cs_match().teleport_bot(0u, {p_org.x + 44.0f, p_org.y, p_org.z}, 3.1415926f);
        {
            gsr::physics::MoveCommand front_stab{};
            front_stab.yaw = 1.5707963f;
            front_stab.alt_fire = true;
            eng.step_player(front_stab, 0.02f);
        }
        expect(eng.cs_match().bots()[0].alive &&
               std::abs(eng.cs_match().bots()[0].health - 35.0f) < 1.0f,
               "v0.10.4: CS 1.6 knife frontal alt-fire deals standard 65 damage (35 HP remaining)");

        // 4c. Inter-round map entity reset (`WorldSimulation::reset_for_new_round`)
        const gsr::u32 intact_initial = eng.world_sim().intact_breakable_count();
        if (intact_initial > 0u) {
            for (const auto& bx : eng.world_sim().collect_solid_boxes()) {
                (void)eng.world_sim().damage_entity(bx.entity_id, 500.0f);
            }
            expect(eng.world_sim().intact_breakable_count() < intact_initial,
                   "v0.10.4: shattered testchamber breakable mid-round");
            eng.reset_cs_round_spawn(false);
            expect(eng.world_sim().intact_breakable_count() == intact_initial,
                   "v0.10.4: reset_cs_round_spawn restores shattered map breakables for the new CS round");
        }

        eng.shutdown();
    }

    // 5. End-to-End FireBullets3 BSP Solid-Wall Penetration Test (24u static BSP pillar Y:[336..360] at X=96)
    {
        gsr::runtime::Engine eng;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.load_default_testchamber = false;
        expect(eng.initialize(cfg).ok(), "v0.10.4: initialize Engine for FireBullets3 BSP pillar wallbang test");

        const std::string liblist = "game \"Counter-Strike\"\ngamedir \"cstrike\"\n";
        eng.register_external_asset("liblist.gam", std::vector<gsr::u8>(liblist.begin(), liblist.end()));
        eng.refresh_mod_from_assets();
        expect(eng.load_bundled_testchamber().ok(), "v0.10.4: load testchamber for BSP pillar wallbang test");
        (void)eng.execute_command("mp_freezetime 0");
        (void)eng.execute_command("bot_stop 1");
        (void)eng.execute_command("bot_freeze 1");
        for (int i = 0; i < 40; ++i) {
            gsr::physics::MoveCommand idle{};
            eng.step_player(idle, 0.05f);
        }

        // Move player to (96, 280, 36) -> eye Y-up = (96, 64, -280), facing +Y (yaw = 0.0f).
        // Between Y=280 and Y=400 at X=96 stands the 24u solid BSP worldspawn pillar_right (X:[64..128], Y:[336..360], Z:[0..144]).
        const_cast<gsr::physics::PlayerMove&>(eng.player()).spawn_at_yup({96.0f, 64.0f, -280.0f}, 0.0f);
        (void)eng.execute_command("bot_add_t");
        eng.cs_match().teleport_bot(0u, {96.0f, 400.0f, 36.0f}, -1.5707963f);

        // Verify Hull-0 ray is genuinely blocked by the 24u solid BSP pillar
        const auto pillar_tr = eng.collision().trace_hull({96.0f, 280.0f, 56.0f}, {96.0f, 400.0f, 56.0f}, 0u);
        expect(pillar_tr.fraction < 0.60f, "v0.10.4: 24u solid BSP pillar blocks direct line-of-sight to T bot");

        // 5a. Fire M3 Shotgun (penetration_power = 0) -> blocked completely by the 24u solid BSP pillar!
        expect(eng.mod_arsenal().give_weapon("weapon_m3", true), "v0.10.4: equip weapon_m3 (0 penetration)");
        for (int i = 0; i < 20; ++i) {
            gsr::physics::MoveCommand idle{};
            idle.yaw = 0.0f;
            eng.step_player(idle, 0.05f);
        }
        eng.cs_match().teleport_bot(0u, {96.0f, 400.0f, 36.0f}, -1.5707963f);
        {
            gsr::physics::MoveCommand fire_sg{};
            fire_sg.yaw = 0.0f;
            fire_sg.fire = true;
            eng.step_player(fire_sg, 0.02f);
        }
        expect(eng.cs_match().bots()[0].alive &&
               std::abs(eng.cs_match().bots()[0].health - 100.0f) < 0.01f,
               "v0.10.4: 0-penetration M3 shotgun pellets are stopped by 24u solid BSP pillar");

        // 5b. Switch to AWP (penetration_power = 3, zoomed for pinpoint accuracy) and fire through the 24u solid BSP pillar!
        expect(eng.mod_arsenal().give_weapon("weapon_awp", true), "v0.10.4: equip weapon_awp (penetration_power=3)");
        for (int i = 0; i < 30; ++i) {
            gsr::physics::MoveCommand idle{};
            idle.yaw = 0.0f;
            eng.step_player(idle, 0.05f);
        }
        // Toggle sniper scope so AWP spread is near-zero
        {
            gsr::physics::MoveCommand scope{};
            scope.yaw = 0.0f;
            scope.alt_fire = true;
            eng.step_player(scope, 0.02f);
            scope.alt_fire = false;
            for (int i = 0; i < 8; ++i) eng.step_player(scope, 0.05f);
        }
        const gsr::u32 decals_before = eng.active_decal_count();
        eng.cs_match().teleport_bot(0u, {96.0f, 400.0f, 36.0f}, -1.5707963f);
        {
            gsr::physics::MoveCommand fire_awp{};
            fire_awp.yaw = 0.0f;
            fire_awp.fire = true;
            eng.step_player(fire_awp, 0.02f);
        }
        expect(eng.cs_match().bots()[0].health < 100.0f,
               "v0.10.4: FireBullets3 AWP shot penetrates 24u solid BSP pillar and damages T bot behind it");
        expect(eng.active_decal_count() >= decals_before + 2u,
               "v0.10.4: FireBullets3 wallbang spawns both entry and exit decals on penetrated BSP pillar");

        eng.shutdown();
    }
}

} // namespace

void run_v0104_batch3_physics_vehicles_tests() {
    test_v0104_sv_physics_and_3axis_push();
    test_v0104_pmove_duck_fuser2_fall_materials_and_hazards();
    test_v0104_npc_studio_hitgroups_vehicles_and_turrets();
}

void run_v0104_batch3_cs_gunplay_tests() {
    test_v0104_cs_gunplay_wallbang_backstab_nvg_and_round_reset();
}
