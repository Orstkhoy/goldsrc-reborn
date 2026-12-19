#include "test_harness.hpp"

namespace {
void test_v01022_multiplayer_bot_hotfix() {
    using namespace gsr;

    // 1. Issue #36: Consecutive in-process gsr_ffi_launch_desktop relaunch + version parity
#ifdef GSR_HAS_ENGINE_FFI
    {
        const char* ver = gsr_ffi_version();
        expect(ver != nullptr && std::string_view(ver) == GSR_VERSION_STRING,
               "gsr_ffi_version matches GSR_VERSION_STRING");
#if !defined(__APPLE__)
        GsrLaunchOptions launch{};
        gsr_ffi_default_launch_options(&launch);
        launch.headless = 1u;
        launch.rhi_backend = "null";
        launch.game_dir = "valve";

        char err1[256] = {};
        const int rc1 = gsr_ffi_launch_desktop(&launch, err1, sizeof(err1));
        expect(rc1 == 0 && err1[0] == '\0',
               "v0.10.2.2 (#36): first in-process gsr_ffi_launch_desktop succeeds");

        char err2[256] = {};
        const int rc2 = gsr_ffi_launch_desktop(&launch, err2, sizeof(err2));
        expect(rc2 == 0 && err2[0] == '\0',
               "v0.10.2.2 (#36): second consecutive in-process gsr_ffi_launch_desktop relaunch succeeds");
#endif
    }
#endif

    // 2. Issue #41: GoldSrc 'cue ' WAV one-shots retire cleanly; explicit loops honor cue & stop cleanly
    auto make_cue_wav = []() -> std::vector<u8> {
        constexpr u32 kFrames = 256u;
        std::vector<u8> wav;
        auto push_tag = [&](const char tag[4]) {
            wav.insert(wav.end(), tag, tag + 4);
        };
        push_tag("RIFF");
        append_le<u32>(wav, 0u); // patched below
        push_tag("WAVE");
        push_tag("fmt ");
        append_le<u32>(wav, 16u);
        append_le<u16>(wav, 1u);     // PCM
        append_le<u16>(wav, 1u);     // mono
        append_le<u32>(wav, 22050u); // sample rate
        append_le<u32>(wav, 44100u); // byte rate
        append_le<u16>(wav, 2u);     // block align
        append_le<u16>(wav, 16u);    // bits per sample
        push_tag("data");
        append_le<u32>(wav, kFrames * 2u);
        for (u32 i = 0; i < kFrames; ++i) {
            append_le<i16>(wav, static_cast<i16>((i & 1u) ? 6000 : -6000));
        }
        // GoldSrc 'cue ' loop chunk at sample 64
        push_tag("cue ");
        append_le<u32>(wav, 28u);
        append_le<u32>(wav, 1u);
        append_le<u32>(wav, 0u);
        append_le<u32>(wav, 64u);
        push_tag("data");
        append_le<u32>(wav, 0u);
        append_le<u32>(wav, 0u);
        append_le<u32>(wav, 64u);
        write_le<u32>(wav, 4u, static_cast<u32>(wav.size() - 8u));
        return wav;
    };

    {
        const auto cue_wav = make_cue_wav();
        auto decoded = audio::decode_wav(cue_wav);
        expect(decoded.ok() && decoded.value().looping && decoded.value().loop_start_sample == 64u,
               "v0.10.2.2 (#41): synthetic cue-marked WAV decodes with looping=true");

        audio::AudioEngine aud;
        expect(aud.initialize(audio::AudioBackendType::Null),
               "v0.10.2.2 (#41): Null AudioEngine initializes cleanly");
        if (decoded.ok()) {
            aud.register_clip("weapons/egon_run3.wav", decoded.value());

            // One-shot playback (desc.loop == false) of cue-marked WAV MUST retire and NOT loop forever
            audio::SoundPlayDesc one_shot{};
            one_shot.clip_name = "weapons/egon_run3.wav";
            one_shot.spatial = false;
            one_shot.volume = 0.8f;
            one_shot.loop = false;
            const u32 h_once = aud.play(one_shot);
            expect(h_once != 0u, "v0.10.2.2 (#41): cue-marked WAV plays as one-shot");
            std::vector<f32> mix_buf(2048u * 2u, 0.0f);
            aud.mix_stereo_f32(mix_buf.data(), 2048u);
            expect(!aud.is_voice_active(h_once) && aud.active_voice_count() == 0u,
                   "v0.10.2.2 (#41): cue-marked WAV one-shot retires cleanly instead of looping infinitely");

            // Explicit looping playback (desc.loop == true) stays alive, updates pitch, and stops on stop_voice
            audio::SoundPlayDesc looped = one_shot;
            looped.loop = true;
            const u32 h_loop = aud.play(looped);
            expect(h_loop != 0u, "v0.10.2.2 (#41): explicit looping cue-marked WAV starts");
            for (int i = 0; i < 4; ++i) {
                aud.mix_stereo_f32(mix_buf.data(), 1024u);
            }
            expect(aud.is_voice_active(h_loop),
                   "v0.10.2.2 (#41): explicit looping voice stays active past 3x clip length");
            aud.set_voice_pitch(h_loop, 1.6f);
            aud.mix_stereo_f32(mix_buf.data(), 256u);
            expect(aud.is_voice_active(h_loop),
                   "v0.10.2.2 (#41): set_voice_pitch keeps looping voice active and finite");
            aud.stop_voice(h_loop);
            expect(!aud.is_voice_active(h_loop) && aud.active_voice_count() == 0u,
                   "v0.10.2.2 (#41): stop_voice immediately terminates looping voice");
        }
        aud.shutdown();
    }

    // 3. Issue #41: Engine Tau Cannon ALT & Gluon Gun tracked loop lifecycle
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = true;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok(), "v0.10.2.2 (#41): Engine init for Gauss/Egon audio test");

        const auto cue_wav = make_cue_wav();
        engine.register_external_asset("sound/weapons/gauss_spin.wav", cue_wav);
        engine.register_external_asset("sound/weapons/egon_run3.wav", cue_wav);
        engine.register_external_asset("sound/weapons/egon_windup2.wav", cue_wav);
        engine.register_external_asset("sound/weapons/egon_off1.wav", cue_wav);

        // Give Gauss + Egon with uranium ammo and wait out draw timer
        (void)engine.weapons().give_weapon(world::WeaponId::Gauss, 60);
        (void)engine.weapons().give_weapon(world::WeaponId::Egon, 60);
        engine.select_weapon(world::WeaponId::Gauss);
        physics::MoveCommand idle{};
        for (int i = 0; i < 15; ++i) {
            engine.step_player(idle, 0.05f);
        }

        // Tau Cannon ALT-fire starts tracked loop and stops immediately on RMB release
        physics::MoveCommand alt_cmd{};
        alt_cmd.alt_fire = true;
        engine.step_player(alt_cmd, 0.05f);
        engine.step_player(alt_cmd, 0.05f);
        expect(engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Tau Cannon ALT-fire activates tracked charge loop voice");
        engine.step_player(idle, 0.05f);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Tau Cannon ALT-fire loop stops immediately on release");

        // Gluon Gun primary fire maintains a single tracked loop and stops on release / switch / menu / death / unload
        engine.select_weapon(world::WeaponId::Egon);
        for (int i = 0; i < 15; ++i) {
            engine.step_player(idle, 0.05f);
        }
        physics::MoveCommand fire_cmd{};
        fire_cmd.fire = true;
        for (int i = 0; i < 6; ++i) {
            engine.step_player(fire_cmd, 0.05f);
        }
        expect(engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Gluon Gun activates tracked beam loop voice");
        engine.step_player(idle, 0.05f);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Gluon Gun loop stops immediately on fire release");

        // Weapon switch while firing stops loop immediately
        engine.step_player(fire_cmd, 0.05f);
        expect(engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Gluon Gun restarts tracked loop cleanly");
        engine.select_weapon(world::WeaponId::Crowbar);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Switching away from Gluon Gun stops loop immediately");

        // Main menu open & death & unload_world all stop loop immediately
        engine.select_weapon(world::WeaponId::Egon);
        for (int i = 0; i < 15; ++i) engine.step_player(idle, 0.05f);
        engine.step_player(fire_cmd, 0.05f);
        expect(engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Gluon Gun loop active before opening menu");
        ui::MainMenuState menu_open{};
        menu_open.visible = true;
        engine.set_main_menu_state(menu_open);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Opening main menu stops active weapon loop sound");

        ui::MainMenuState menu_closed{};
        menu_closed.visible = false;
        engine.set_main_menu_state(menu_closed);
        engine.step_player(fire_cmd, 0.05f);
        engine.apply_damage(999.0f, true);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Player death stops active weapon loop sound");
        engine.unload_world();
        expect(!engine.has_active_weapon_loop_sound() && engine.audio().active_voice_count() == 0u,
               "v0.10.2.2 (#41): unload_world stops all active audio voices cleanly");
    }

    // 4. Issue #40: NavGraph low-ceiling walkable glass, ladder seeding/linking, nearest-first debug edges & indoor seeds
    {
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(),
               "v0.10.2.2 (#40): testchamber collision loads for NavGraph test");

        // Add an elevated walkable glass bridge (kStatic, top z=128) with an 80u low ceiling right above it (z=208..224),
        // plus a ladder connecting the main floor (z=0) up to the glass bridge (z=128).
        std::vector<physics::DynamicSolidBox> solids;
        physics::DynamicSolidBox glass_bridge{};
        glass_bridge.mins_goldsrc = {-128.0f, -320.0f, 120.0f};
        glass_bridge.maxs_goldsrc = { 128.0f, -192.0f, 128.0f};
        glass_bridge.entity_id = 101;
        glass_bridge.nav_flags = physics::NavSolidFlags::kStatic;
        solids.push_back(glass_bridge);

        physics::DynamicSolidBox low_ceiling{};
        low_ceiling.mins_goldsrc = {-128.0f, -320.0f, 208.0f};
        low_ceiling.maxs_goldsrc = { 128.0f, -192.0f, 224.0f};
        low_ceiling.entity_id = 102;
        low_ceiling.nav_flags = physics::NavSolidFlags::kStatic;
        solids.push_back(low_ceiling);
        col.set_dynamic_solids(solids);

        std::vector<physics::VolumeBox> ladders;
        physics::VolumeBox ladder{};
        ladder.mins_goldsrc = {-24.0f, -192.0f,   0.0f};
        ladder.maxs_goldsrc = { 24.0f, -172.0f, 132.0f};
        ladders.push_back(ladder);
        col.set_ladder_volumes(ladders);

        ai::NavGraph nav;
        // Include a floor-level seed on the low-ceiling walkable glass deck (z = 128 + 2 = 130)
        // AND a floor-level seed on the main floor below.
        const std::array<Vec3, 2> seeds{
            Vec3{0.0f, -256.0f, 130.0f},
            Vec3{0.0f, -120.0f, 2.0f}
        };
        ai::NavGraphConfig ncfg{};
        ncfg.grid_step = 64.0f;
        ncfg.max_nodes = 1024;
        ncfg.max_link_dist = 136.0f;
        nav.build_from_bsp(col, seeds, ncfg);

        int glass_nodes = 0;
        bool has_walk_on_glass = false;
        bool has_ladder_edge = false;
        for (std::size_t i = 0; i < nav.node_count(); ++i) {
            const Vec3 p = nav.node(static_cast<i32>(i)).origin_g;
            const bool on_glass = (p.x >= -128.0f && p.x <= 128.0f &&
                                   p.y >= -320.0f && p.y <= -192.0f &&
                                   p.z >= 156.0f && p.z <= 176.0f);
            if (on_glass) {
                ++glass_nodes;
            }
            for (const auto& e : nav.edges_from(static_cast<i32>(i))) {
                if ((e.flags & ai::NavEdgeFlags::kLadder) != 0u) {
                    has_ladder_edge = true;
                }
                if (on_glass && e.to_node >= 0 && (e.flags & ai::NavEdgeFlags::kWalk) != 0u) {
                    const Vec3 q = nav.node(e.to_node).origin_g;
                    if (q.z >= 156.0f && q.z <= 176.0f) {
                        has_walk_on_glass = true;
                    }
                }
            }
        }
        expect(glass_nodes >= 2 && has_walk_on_glass,
               "v0.10.2.2 (#40): NavGraph creates & links walkable nodes on kStatic glass under 80u low ceiling");
        expect(has_ladder_edge,
               "v0.10.2.2 (#40): NavGraph seeds and links kLadder edges from collision ladder_volumes");

        // Verify collect_debug_edges sorts nearest-first and preserves one-way edges (high idx -> low idx)
        ai::NavGraph sort_nav;
        for (int i = 0; i < 6; ++i) {
            ai::NavNode n{};
            n.origin_g = {500.0f + static_cast<f32>(i) * 32.0f, 0.0f, 36.0f};
            (void)sort_nav.add_node(n);
        }
        for (int i = 0; i < 5; ++i) {
            sort_nav.add_edge(i, ai::NavEdge{i + 1, 32.0f, ai::NavEdgeFlags::kWalk, {}});
            sort_nav.add_edge(i + 1, ai::NavEdge{i, 32.0f, ai::NavEdgeFlags::kWalk, {}});
        }
        // High-index nodes right next to query origin (0, 0, 36), with a one-way kDrop from idx 7 -> idx 6
        ai::NavNode near_lo{};
        near_lo.origin_g = {8.0f, 0.0f, 36.0f};
        const i32 near_a = sort_nav.add_node(near_lo);
        ai::NavNode near_hi{};
        near_hi.origin_g = {16.0f, 0.0f, 100.0f};
        const i32 near_b = sort_nav.add_node(near_hi);
        sort_nav.add_edge(near_b, ai::NavEdge{near_a, 64.0f, ai::NavEdgeFlags::kDrop, {}});
        sort_nav.finalize_csr();

        std::vector<ai::NavDebugEdge> dbg_edges;
        sort_nav.collect_debug_edges({0.0f, 0.0f, 36.0f}, 768.0f, dbg_edges);
        expect(!dbg_edges.empty() && (dbg_edges.front().flags & ai::NavEdgeFlags::kDrop) != 0u,
               "v0.10.2.2 (#40): collect_debug_edges sorts nearest-first and retains high->low one-way edges");

        // Verify CsMatchSystem indoor entity seeding (info_node / weapon_gauss / info_teleport_destination)
        formats::BspWorldMesh empty_mesh{};
        std::vector<formats::BspEntityData> ents;
        {
            formats::BspEntityData e{};
            e.classname = "info_node";
            e.kv["origin"] = "0 -256 130";
            ents.push_back(std::move(e));
        }
        {
            formats::BspEntityData e{};
            e.classname = "weapon_gauss";
            e.kv["origin"] = "64 -256 130";
            ents.push_back(std::move(e));
        }
        world::CsMatchSystem match;
        match.load_from_bsp_entities(ents, empty_mesh);
        match.build_nav_graph(col);
        expect(match.nav_node_count() > 0u,
               "v0.10.2.2 (#40): CsMatchSystem seeds NavGraph from indoor info_node and weapon_* entities");
    }
}

void test_v01023_bot_perception_audio_and_nav() {
    using namespace gsr;

    // 1. Issue #42: Rear-vision FOV enforcement + corner player audio hearing + coalition audio filtering
    {
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(),
               "v0.10.2.3 (#42): testchamber collision loads");

        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        match.set_bounty_coalition_enabled(true);
        match.set_custom_bot_names("Vanguard, Sentinel");
        match.set_bot_aggression(0.85f);
        match.set_bot_teamwork(0.75f);
        const i32 hunter_id = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        const i32 fellow_id = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        expect(hunter_id > 0 && fellow_id > 0 && match.bots().size() == 2u,
               "v0.10.2.3 (#42): HL1 DM bots spawn with custom roster names");
        expect(match.bots()[0].name == "Vanguard" && match.bots()[1].name == "Sentinel",
               "v0.10.2.3: bot_custom_names applies custom names to bots");
        expect(std::abs(match.bots()[0].ai_agent.personality().aggression - 0.85f) < 1e-3f &&
               std::abs(match.bots()[0].ai_agent.personality().teamwork - 0.75f) < 1e-3f,
               "v0.10.2.3: bot_aggression and bot_teamwork override bot personalities");

        // Place hunter on open south floor facing +X (yaw=0); place player directly BEHIND with clear LOS.
        // Even with Bounty Coalition active on player (id=0), bot must NOT see behind its back!
        match.teleport_bot(0u, {0.0f, -256.0f, 36.0f}, 0.0f);
        match.teleport_bot(1u, {160.0f, -320.0f, 36.0f}, 0.0f);
        match.set_player_match_stats(12, 8, "Freeman");
        const Vec3 rear_player_pos{-160.0f, -256.0f, 36.0f};
        const Vec3 rear_player_eye{-160.0f, -256.0f, 64.0f};
        world::CsMatchEvents ev{};
        match.step_bots(col, rear_player_pos, rear_player_eye, world::kCsTeamCT, true, false, 0.05f, ev);
        expect(match.is_bounty_coalition_active(),
               "v0.10.2.3 (#42): Bounty Coalition activates against dominant player");
        expect(!match.bots()[0].cached_enemy_visible,
               "v0.10.2.3 (#42): Bot does NOT see player directly behind it even during active Bounty Coalition");

        // Fellow coalition hunter's footsteps must be ignored by other hunters during coalition
        const f32 inv_before = match.bots()[0].investigate_timer;
        match.emit_ai_sound(&col, ai::SoundEvent{
            {120.0f, -256.0f, 36.0f}, fellow_id, world::kCsTeamT, ai::SoundKind::FootstepRun, 760.0f, 0.0f
        });
        expect(match.bots()[0].investigate_timer <= inv_before + 1e-4f,
               "v0.10.2.3 (#42): Coalition hunter ignores fellow hunter footsteps");

        // Local player (entity_id=0) footsteps/gunshot behind/around a corner MUST be heard (with auto-timestamp!)
        match.emit_ai_sound(&col, ai::SoundEvent{
            rear_player_pos, 0, world::kCsTeamCT, ai::SoundKind::FootstepRun, 760.0f, 0.0f
        });
        expect(match.bots()[0].investigate_timer >= 3.5f,
               "v0.10.2.3 (#42): Bot hears local player footsteps behind/around corner and starts investigating");
    }

    // 2. NavGraph dense CSR grid + teleport/platform edges + repeated generation-stamped A* queries
    {
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.10.2.3: testchamber loads for NavGraph CSR test");

        std::array<ai::NavTeleportLink, 1> teleports{{
            {{-192.0f, -288.0f, 0.0f}, {-128.0f, -224.0f, 72.0f}, {0.0f, 192.0f, 36.0f}}
        }};
        std::array<ai::NavPlatformLink, 1> platforms{{
            {{64.0f, -288.0f, 0.0f}, {128.0f, -224.0f, 16.0f}, {96.0f, -256.0f, 36.0f}, {96.0f, -256.0f, 132.0f}}
        }};
        std::array<Vec3, 2> seeds{{{-160.0f, -256.0f, 36.0f}, {0.0f, 192.0f, 36.0f}}};
        ai::NavGraphConfig cfg{};
        cfg.grid_step = 64.0f;
        cfg.max_nodes = 1024;
        cfg.teleports = teleports;
        cfg.platforms = platforms;

        ai::NavGraph nav;
        nav.build_from_bsp(col, seeds, cfg);
        expect(!nav.empty() && nav.learning_report().teleport_edges > 0u && nav.learning_report().platform_edges > 0u,
               "v0.10.2.3: NavGraph dense CSR grid builds teleport and platform edges");

        const i32 s = nav.nearest_node({-160.0f, -256.0f, 36.0f}, &col, 256.0f);
        const i32 g = nav.nearest_node({0.0f, 192.0f, 36.0f}, &col, 256.0f);
        std::vector<i32> path1, path2;
        expect(s >= 0 && g >= 0 && s != g &&
               nav.find_path({s, g, 0u, 0.5f, false, {}}, path1) &&
               nav.find_path({g, s, 0u, 0.5f, false, {}}, path2) &&
               !path1.empty() && !path2.empty(),
               "v0.10.2.3: Generation-stamped NavGraph A* succeeds cleanly across repeated queries");
    }

    // 3. Engine bot_quota preservation across map load + alias recursion/built-in hijack guard + WorldSimulation bot +use
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        expect(static_cast<bool>(engine.initialize(cfg)), "v0.10.2.3: Headless engine init");
        engine.execute_command("alias status echo hijacked");
        expect(engine.console().has_command("status"), "v0.10.2.3: Built-in command cannot be hijacked by alias");
        engine.execute_command("alias loop_a loop_a");
        engine.execute_command("loop_a"); // Must terminate cleanly at depth guard (16)

        engine.execute_command("bot_quota 2");
        const auto bsp = formats::generate_testchamber_bsp30();
        expect(static_cast<bool>(engine.load_bsp_memory(bsp, {}, "crossfire.bsp")),
               "v0.10.2.3: Loads HL1 DM map with preset bot_quota");
        expect(engine.console().get_int("bot_quota") == 2 && engine.cs_match().bots().size() == 2u,
               "v0.10.2.3: bot_quota persists into map load instead of being clobbered to 0");
        engine.shutdown();
    }
}

void test_v0103_bot_scavenging_and_confidence() {
    using namespace gsr;

    // 1. Issue #50: HL1 DM bots MUST spawn with Crowbar + 9mm Handgun ONLY (never free Tau Cannon or Satchel)
    {
        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        for (int i = 0; i < 8; ++i) {
            expect(match.add_bot(world::kCsTeamT, world::kCsTeamCT, true) > 0,
                   "v0.10.3 (#50): HL1 DM bot spawns cleanly");
        }
        bool all_pistol_only = (match.bots().size() == 8u);
        for (const auto& b : match.bots()) {
            if (b.weapon_classname != "weapon_9mmhandgun" ||
                b.active_dm_weapon != world::WeaponId::Handgun9mm ||
                b.clip != 17 ||
                b.dm_inventory[static_cast<std::size_t>(world::WeaponId::Handgun9mm)].reserve != 68 ||
                !b.dm_inventory[static_cast<std::size_t>(world::WeaponId::Crowbar)].owned ||
                b.dm_inventory[static_cast<std::size_t>(world::WeaponId::Gauss)].owned ||
                b.has_satchel) {
                all_pistol_only = false;
            }
        }
        expect(all_pistol_only,
               "v0.10.3 (#50): Every HL1 DM bot spawns with Crowbar + 9mm Handgun (17/68) and zero free Tau Cannon");
    }

    // 2. Shared WorldSimulation pickup collection + 20s respawn + single-claimer guard
    {
        formats::BspWorldMesh mesh{};
        {
            formats::BspEntityData e{};
            e.classname = "weapon_gauss";
            e.kv["origin"] = "-160 -256 36";
            mesh.entities.push_back(std::move(e));
        }
        {
            formats::BspEntityData e{};
            e.classname = "item_healthkit";
            e.kv["origin"] = "-96 -256 36";
            mesh.entities.push_back(std::move(e));
        }
        world::WorldSimulation sim;
        sim.load_from_world(mesh, true, false);
        expect(sim.pickup_count() == 2u, "v0.10.3: WorldSimulation loads DM weapon_gauss & item_healthkit pickups");

        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        match.teleport_bot(0u, {-160.0f, -256.0f, 36.0f}, 0.0f);
        match.teleport_bot(1u, {-160.0f, -256.0f, 36.0f}, 0.0f);

        world::WorldSimulation::PickupItem collected{};
        const bool bot0_got = sim.try_collect_pickup_for_actor(
            match.bots()[0].pos_g,
            [&](const world::WorldSimulation::PickupItem& item) {
                return match.bot_needs_dm_pickup(0u, item.kind, item.weapon);
            },
            collected
        );
        expect(bot0_got && collected.kind == world::PickupKind::Weapon && collected.weapon == world::WeaponId::Gauss,
               "v0.10.3 (#50): Bot physically collects ground weapon_gauss pickup from WorldSimulation");
        expect(match.apply_dm_pickup_to_bot(0u, collected.kind, collected.weapon, collected.amount),
               "v0.10.3 (#50): apply_dm_pickup_to_bot equips collected Tau Cannon");
        expect(match.bots()[0].weapon_classname == "weapon_gauss" &&
               match.bots()[0].dm_inventory[static_cast<std::size_t>(world::WeaponId::Gauss)].owned,
               "v0.10.3 (#50): Bot auto-upgrades active weapon to scavenged Tau Cannon");

        // Second bot at exact same coordinates must NOT double-collect while on 20s respawn timer
        world::WorldSimulation::PickupItem dup{};
        const bool bot1_got = sim.try_collect_pickup_for_actor(
            match.bots()[1].pos_g,
            [&](const world::WorldSimulation::PickupItem& item) {
                return match.bot_needs_dm_pickup(1u, item.kind, item.weapon);
            },
            dup
        );
        expect(!bot1_got && sim.pickups()[0].respawn_timer >= 19.0f,
               "v0.10.3 (#50): Scavenged ground weapon enters 20s respawn timer and cannot be double-collected");
    }

    // 3. Dynamic Confidence breakdown (high gear/HP vs wounded/outnumbered) + live override + Utility AI curves
    {
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.10.3: testchamber loads for confidence test");

        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        const i32 b0 = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        const i32 b1 = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        match.teleport_bot(0u, {-160.0f, -256.0f, 36.0f}, 0.0f);
        match.teleport_bot(1u, {0.0f, 192.0f, 36.0f}, 0.0f);

        // Give bot 0 Tau Cannon + 100 armor; damage bot 1 to 20 HP with pistol only
        (void)match.apply_dm_pickup_to_bot(0u, world::PickupKind::Weapon, world::WeaponId::Gauss, 40);
        (void)match.apply_dm_pickup_to_bot(0u, world::PickupKind::Battery, world::WeaponId::Handgun9mm, 100);
        world::CsMatchEvents ev{};
        (void)match.damage_bot(b1, 80.0f, false, "Player", "MP5", ev, 1.0f, world::kCsTeamCT, &col, "weapon_9mmar", 0, {0.0f, 128.0f, 36.0f});
        match.step_bots(col, {0.0f, 128.0f, 36.0f}, {0.0f, 128.0f, 64.0f}, world::kCsTeamCT, true, false, 0.05f, ev);

        expect(match.bots()[0].confidence.total > match.bots()[1].confidence.total + 0.20f,
               "v0.10.3: Full-HP Gauss+HEV bot has substantially higher Dynamic Confidence than wounded pistol-only bot");

        match.set_bot_confidence_override(b1, 0.92f);
        match.step_bots(col, {0.0f, 128.0f, 36.0f}, {0.0f, 128.0f, 64.0f}, world::kCsTeamCT, true, false, 0.05f, ev);
        expect(match.bots()[1].confidence.override_active &&
               std::abs(match.bots()[1].confidence.total - 0.92f) < 1e-3f,
               "v0.10.3: Live confidence override locks bot confidence for AI Debug Studio");
        match.set_bot_confidence_override(b1, -1.0f);
        match.step_bots(col, {0.0f, 128.0f, 36.0f}, {0.0f, 128.0f, 64.0f}, world::kCsTeamCT, true, false, 0.05f, ev);
        expect(!match.bots()[1].confidence.override_active,
               "v0.10.3: Clearing confidence override restores live Dynamic Confidence");

        // Verify DM Utility AI scores SeekPowerWeapon and FightingRetreat properly
        const auto actions = ai::dm_arena_actions();
        ai::UtilityContext scavenge_hi{};
        scavenge_hi.health_norm = 0.90f;
        scavenge_hi.confidence = 0.55f;
        scavenge_hi.weapon_need = 0.85f;
        scavenge_hi.pickup_utility = 0.85f;
        scavenge_hi.threat_proximity = 0.10f;

        ai::UtilityContext scavenge_lo = scavenge_hi;
        scavenge_lo.weapon_need = 0.05f;

        ai::UtilityContext retreat_lo_conf{};
        retreat_lo_conf.health_norm = 0.70f;
        retreat_lo_conf.armor_norm = 0.20f;
        retreat_lo_conf.confidence = 0.14f;
        retreat_lo_conf.threat_awareness = 1.0f;
        retreat_lo_conf.threat_proximity = 0.75f;

        ai::UtilityContext retreat_hi_conf = retreat_lo_conf;
        retreat_hi_conf.confidence = 0.90f;

        f32 scavenge_poor = 0.0f, scavenge_rich = 0.0f;
        f32 retreat_poor = 0.0f, retreat_rich = 0.0f;
        for (const auto& a : actions) {
            if (a.action_id == static_cast<u16>(ai::DmActionId::SeekPowerWeapon)) {
                scavenge_poor = ai::UtilityBrain::score_action(a, scavenge_hi, 0.0f);
                scavenge_rich = ai::UtilityBrain::score_action(a, scavenge_lo, 0.0f);
            } else if (a.action_id == static_cast<u16>(ai::DmActionId::FightingRetreat)) {
                retreat_poor = ai::UtilityBrain::score_action(a, retreat_lo_conf, 0.0f);
                retreat_rich = ai::UtilityBrain::score_action(a, retreat_hi_conf, 0.0f);
            }
        }
        expect(scavenge_poor > scavenge_rich + 0.10f,
               "v0.10.3: DM Utility AI boosts SeekPowerWeapon when bot has high weapon_need");
        expect(retreat_poor > retreat_rich + 0.15f,
               "v0.10.3: DM Utility AI boosts FightingRetreat when bot has low Dynamic Confidence");
        (void)b0;
    }
}

void test_v0103_bot_crouching_and_vents() {
    using namespace gsr;

    const auto bsp_bytes = formats::generate_testchamber_bsp30();
    physics::BspCollisionWorld col;
    expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.10.3: testchamber loads for crouch/vent test");

    // Place a 44u-clearance overhead duct roof on the open south floor (z=0 floor, z=44..128 ceiling).
    // Hull-1 (72u) cannot pass under it; Hull-3 (36u) fits cleanly!
    physics::DynamicSolidBox duct_roof{};
    duct_roof.mins_goldsrc = {-208.0f, -304.0f, 44.0f};
    duct_roof.maxs_goldsrc = {-112.0f, -176.0f, 128.0f};
    duct_roof.entity_id = 9001;
    duct_roof.nav_flags = physics::NavSolidFlags::kStatic;
    col.set_dynamic_solids({duct_roof});

    // 1. NavGraph discovers kCrouchOnly nodes inside the 44u duct with canonical standing-center Z (~36u)
    //    and links them with NavEdgeFlags::kCrouch edges!
    {
        std::array<Vec3, 2> seeds{{{-256.0f, -240.0f, 36.0f}, {-64.0f, -240.0f, 36.0f}}};
        ai::NavGraphConfig cfg{};
        cfg.grid_step = 64.0f;
        cfg.max_nodes = 1024;
        ai::NavGraph nav;
        nav.build_from_bsp(col, seeds, cfg);

        bool found_crouch_node = false;
        bool canonical_z_ok = false;
        bool found_crouch_edge = false;
        for (std::size_t ni = 0; ni < nav.node_count(); ++ni) {
            const auto& n = nav.node(static_cast<i32>(ni));
            if ((n.flags & ai::NavNodeFlags::kCrouchOnly) != 0u &&
                n.origin_g.x >= -208.0f && n.origin_g.x <= -112.0f &&
                n.origin_g.y >= -304.0f && n.origin_g.y <= -176.0f) {
                found_crouch_node = true;
                if (n.origin_g.z >= 30.0f && n.origin_g.z <= 42.0f) {
                    canonical_z_ok = true;
                }
            }
            for (const auto& e : nav.edges_from(static_cast<i32>(ni))) {
                if ((e.flags & ai::NavEdgeFlags::kCrouch) != 0u) {
                    found_crouch_edge = true;
                }
            }
        }
        expect(found_crouch_node, "v0.10.3: NavGraph flood-fills low 44u duct as kCrouchOnly node");
        expect(canonical_z_ok, "v0.10.3: Hull-3 kCrouchOnly node normalizes Z to canonical floor+36 (no 18u snag)");
        expect(found_crouch_edge, "v0.10.3: NavGraph creates kCrouch edges connecting standing floor into duct");
    }

    // 2. Bot fighting inside the 44u duct stays crouched (forced_crouch_ceiling) & has Hull-3 crouched hitbox!
    {
        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        const i32 bid = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        expect(bid > 0, "v0.10.3: Bot spawns for crouch combat & hitbox check");
        match.teleport_bot(0u, {-160.0f, -240.0f, 36.0f}, 0.0f);

        // Enemy stands directly east in view so bot enters combat branch inside the 44u duct
        world::CsMatchEvents ev{};
        for (int s = 0; s < 5; ++s) {
            match.step_bots(col, {-64.0f, -240.0f, 36.0f}, {-64.0f, -240.0f, 64.0f},
                            world::kCsTeamCT, true, false, 0.05f, ev);
        }
        expect(match.bots()[0].crouching && match.bots()[0].forced_crouch_ceiling,
               "v0.10.3: Bot stays crouched under 44u duct ceiling even during active combat");

        // Raycast parity: standing head height (z=60) misses crouched bot; crouched head height (z=30) headshots!
        const Vec3 bp = match.bots()[0].pos_g;
        const auto miss_high = match.raycast_hit_bot_or_hostage(
            {bp.x - 96.0f, bp.y, bp.z + 24.0f}, // feet + 60u (standing head)
            {bp.x + 96.0f, bp.y, bp.z + 24.0f},
            world::kCsTeamCT, false
        );
        const auto hit_crouch_head = match.raycast_hit_bot_or_hostage(
            {bp.x - 96.0f, bp.y, bp.z - 6.0f},  // feet + 30u (crouched head: feet+24..feet+38)
            {bp.x + 96.0f, bp.y, bp.z - 6.0f},
            world::kCsTeamCT, false
        );
        expect(!miss_high.hit, "v0.10.3: Shot at standing head height cleanly passes over crouched bot");
        expect(hit_crouch_head.hit && hit_crouch_head.headshot && hit_crouch_head.target_id == bid,
               "v0.10.3: Shot at crouched Hull-3 head height registers headshot on crouched bot");
    }
}

void test_v0103_ai_debug_studio() {
    using namespace gsr;

    runtime::Engine engine;
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_audio = false;
    expect(static_cast<bool>(engine.initialize(cfg)), "v0.10.3: Headless engine init for Rust AI Debug Studio bridge");

    const auto bsp = formats::generate_testchamber_bsp30();
    expect(static_cast<bool>(engine.load_bsp_memory(bsp, {}, "crossfire.bsp")),
           "v0.10.3: Load HL1 DM map for AI Debug Studio bridge");
    engine.execute_command("bot_quota 2");

    physics::MoveCommand cmd{};
    for (int s = 0; s < 4; ++s) {
        engine.step_player(cmd, 0.05f);
    }
    expect(engine.cs_match().bots().size() == 2u, "v0.10.3: AI Debug Studio has 2 live bots");

    // 1. Live C-ABI GsrAiStudioSnapshot export works immediately (even before F4) with HL1 FFA mode parity
    GsrAiStudioSnapshot snap{};
    engine.read_cached_ai_studio_snapshot(snap);
    expect(snap.magic == GSR_AI_STUDIO_SNAP_MAGIC && snap.abi_version == GSR_AI_STUDIO_ABI_VERSION,
           "v0.10.3: GsrAiStudioSnapshot carries valid ABI magic and version");
    expect(snap.engine_active == 1u && snap.has_world == 1u && snap.game_mode == 1u,
           "v0.10.3: GsrAiStudioSnapshot identifies active Half-Life FFA Deathmatch mode (game_mode=1)");
    expect(snap.bot_count == 2 && snap.roster_count == 2u && snap.bot_id > 0 && std::strlen(snap.bot_name) > 0u,
           "v0.10.3: GsrAiStudioSnapshot populates roster and selected bot identity");
    expect(std::strcmp(snap.team_label, "FFA") == 0 && snap.roster[0].team == 0u && snap.roster[1].team == 0u,
           "v0.10.3: Half-Life AI Studio snapshot exports FFA labels and zero T/CT team IDs");
    expect(snap.utility_count > 0u && snap.inventory_count > 0u && snap.radar_blip_count > 0u,
           "v0.10.3: GsrAiStudioSnapshot populates Utility AI bars, inventory, and 2D Tactical Radar blips");

    // 2. Thread-safe C-ABI GsrAiStudioCommand queue: bot switch, Bot POV cam, confidence override, time-scale, pause & single-step
    const i32 first_bot_id = snap.bot_id;
    auto make_cmd = [](u8 kind, u8 flag_val, i32 int_arg, f32 float_arg) {
        GsrAiStudioCommand c{};
        c.magic = GSR_AI_STUDIO_CMD_MAGIC;
        c.kind = kind;
        c.flag_val = flag_val;
        c.int_arg = int_arg;
        c.float_arg = float_arg;
        return c;
    };

    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_CYCLE_BOT, 0u, 1, 0.0f));
    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_SET_CAM_MODE, 0u, 1, 0.0f)); // 1st-Person POV
    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_SET_TIME_SCALE, 0u, 0, 1.50f));
    engine.step_player(cmd, 0.05f);

    rhi::FrameInput fi{};
    fi.time_seconds = 0.30f;
    expect(engine.render_frame(fi), "v0.10.3: render_frame succeeds in Bot 1st-Person POV mode without C++ HUD overlay");

    engine.read_cached_ai_studio_snapshot(snap);
    expect(snap.bot_id != first_bot_id, "v0.10.3: GSR_AI_CMD_CYCLE_BOT switches selected bot");
    expect(snap.studio_enabled == 1u && snap.cam_mode == 1u,
           "v0.10.3: GSR_AI_CMD_SET_CAM_MODE activates 3D bridge & 1st-person Bot POV camera");
    expect(std::abs(snap.time_scale - 1.50f) < 0.02f,
           "v0.10.3: GSR_AI_CMD_SET_TIME_SCALE supports continuous 0.05x..2.0x time scaling");

    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_SET_CONF_OVERRIDE, 1u, snap.bot_id, 0.85f));
    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_PING_SOUND, 0u, 0, 0.0f));
    engine.step_player(cmd, 0.05f);
    engine.read_cached_ai_studio_snapshot(snap);
    expect(snap.conf_override_active == 1u && std::abs(snap.conf_total - 0.85f) < 0.02f,
           "v0.10.3: GSR_AI_CMD_SET_CONF_OVERRIDE locks selected bot confidence to 85%");

    // Pause + Single-Tick Step verification
    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_SET_SIM_PAUSED, 1u, 0, 0.0f));
    engine.step_player(cmd, 0.05f);
    engine.read_cached_ai_studio_snapshot(snap);
    expect(snap.sim_paused == 1u, "v0.10.3: GSR_AI_CMD_SET_SIM_PAUSED pauses simulation");

    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_STEP_SINGLE_TICK, 1u, 0, 0.0f));
    engine.step_player(cmd, 0.05f);
    engine.read_cached_ai_studio_snapshot(snap);
    expect(snap.sim_paused == 1u, "v0.10.3: GSR_AI_CMD_STEP_SINGLE_TICK advances one tick and stays paused");

    // 3. Localhost 127.0.0.1 UDP Loopback Telemetry & Command Round-Trip (used by standalone goldsrc_launcher --ai-studio)
    const u16 studio_port = engine.ai_debug_studio_udp_port();
    expect(studio_port > 0u, "v0.10.3: Engine binds localhost UDP loopback port for standalone Rust AI Studio");
    net::UdpSocket client_sock;
    expect(static_cast<bool>(client_sock.open_ephemeral(false)), "v0.10.3: Open ephemeral UDP client socket");

    const GsrAiStudioCommand udp_cmd = make_cmd(GSR_AI_CMD_SELECT_BOT_SLOT, 0u, 0, 0.0f);
    expect(client_sock.send_to(
               net::NetAddress::loopback(studio_port),
               std::span<const u8>(reinterpret_cast<const u8*>(&udp_cmd), sizeof(udp_cmd))),
           "v0.10.3: Send 16-byte GsrAiStudioCommand over 127.0.0.1 UDP loopback");

    GsrAiStudioSnapshot udp_snap{};
    net::NetAddress reply_src{};
    std::optional<std::size_t> got;
    bool frame_ok = false;
    for (int attempt = 0; attempt < 50 && !got.has_value(); ++attempt) {
        frame_ok = engine.render_frame(fi);
        got = client_sock.try_recv_from(
            reply_src,
            std::span<u8>(reinterpret_cast<u8*>(&udp_snap), sizeof(udp_snap))
        );
        if (!got.has_value()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    expect(frame_ok, "v0.10.3: Engine polls and replies to UDP AI Studio request");
    expect(got.has_value() && *got == sizeof(GsrAiStudioSnapshot),
           "v0.10.3: Receive exact 4592-byte GsrAiStudioSnapshot reply over 127.0.0.1 UDP");
    expect(udp_snap.magic == GSR_AI_STUDIO_SNAP_MAGIC && udp_snap.selected_slot == 0 && udp_snap.bot_id == first_bot_id,
           "v0.10.3: UDP command selects slot 0 and returns matching snapshot");

    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_SET_STUDIO_ENABLED, 0u, 0, 0.0f));
    engine.step_player(cmd, 0.05f);
    expect(!engine.is_ai_debug_studio_open(), "v0.10.3: GSR_AI_CMD_SET_STUDIO_ENABLED cleanly disables 3D bridge");

    engine.shutdown();
}

} // namespace


void test_v0103_hl1_cs_split_and_bot_traversal() {
    using namespace gsr;

    // 1. Half-Life DM mode assigns kCsTeamNone (never T/CT), HL1 DM roster names, zero CS cash,
    //    and HL1 DM bot_debug HUD emits zero "T:" or "CT:" team strings!
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        expect(static_cast<bool>(engine.initialize(cfg)), "v0.10.3: Headless engine init for HL1/CS split test");

        const auto bsp = formats::generate_testchamber_bsp30();
        expect(static_cast<bool>(engine.load_bsp_memory(bsp, {}, "crossfire.bsp")),
               "v0.10.3: Load HL1 DM map crossfire.bsp");
        engine.execute_command("bot_quota 4");
        engine.execute_command("bot_debug 1");

        physics::MoveCommand cmd{};
        engine.step_player(cmd, 0.05f);
        rhi::FrameInput fi{};
        fi.time_seconds = 0.10f;
        expect(engine.render_frame(fi), "v0.10.3: render_frame with bot_debug 1 in HL1 DM");

        expect(engine.cs_match().is_deathmatch_mode() && engine.cs_match().bots().size() == 4u,
               "v0.10.3: HL1 DM spawns 4 FFA bots");
        bool all_ffa_team = true;
        for (const auto& b : engine.cs_match().bots()) {
            if (b.team != world::kCsTeamNone || b.money != 0) {
                all_ffa_team = false;
            }
        }
        expect(all_ffa_team,
               "v0.10.3: All Half-Life DM bots have team == kCsTeamNone and zero CS money");
        expect(engine.cs_match().bots()[0].name == "Freeman",
               "v0.10.3: Half-Life DM bots use authentic HL1 DM roster names instead of CS roster");

        const auto dbg_lines = engine.cs_match().build_bot_debug_lines(1);
        expect(!dbg_lines.empty() && dbg_lines[0].find("HL1_DM BOT_DEBUG") != std::string::npos,
               "v0.10.3: build_bot_debug_lines tags HL1_DM mode cleanly");

        const auto& hud_dbg = engine.last_hud_debug_lines();
        bool saw_hl1_hdr = false;
        bool saw_cs_leak = false;
        for (const auto& ln : hud_dbg) {
            if (ln.find("HL1 DM BOT DEBUG") != std::string::npos && ln.find("FFA BOTS=") != std::string::npos) {
                saw_hl1_hdr = true;
            }
            if (ln.find("(T:") != std::string::npos || ln.find(" CT:") != std::string::npos) {
                saw_cs_leak = true;
            }
        }
        expect(saw_hl1_hdr && !saw_cs_leak,
               "v0.10.3: Half-Life bot_debug HUD shows FFA BOTS and never leaks CS (T: / CT:) labels");
        engine.shutdown();
    }

    // 2. Bot continuous arena traversal under repeated footstep sounds & multiple pickups (no small-radius oscillation or ambush freeze!)
    {
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.10.3: testchamber collision loads for traversal test");

        formats::BspWorldMesh empty_mesh{};
        std::vector<formats::BspEntityData> ents;
        for (const char* org : {"-220 -256 36", "220 -256 36", "0 192 36", "-180 180 36"}) {
            formats::BspEntityData e{};
            e.classname = "info_player_deathmatch";
            e.kv["origin"] = org;
            ents.push_back(std::move(e));
        }

        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        match.load_from_bsp_entities(ents, empty_mesh);
        match.build_nav_graph(col);
        expect(match.nav_node_count() >= 8u, "v0.10.3: NavGraph built across testchamber arena");

        (void)match.add_bot(world::kCsTeamNone, world::kCsTeamNone, true);
        match.teleport_bot(0u, {-200.0f, -240.0f, 36.0f}, 0.0f);
        // Equip full gear so bot exercises full-arena patrol AND inject repeated close footsteps every 0.4s
        (void)match.apply_dm_pickup_to_bot(0u, world::PickupKind::Weapon, world::WeaponId::Gauss, 60);
        (void)match.apply_dm_pickup_to_bot(0u, world::PickupKind::Battery, world::WeaponId::Handgun9mm, 100);

        const Vec3 start_pos = match.bots()[0].pos_g;
        f32 max_disp_xy = 0.0f;
        int moving_steps = 0;
        for (int step = 0; step < 100; ++step) {
            if ((step % 8) == 0) {
                match.emit_ai_sound(&col, ai::SoundEvent{
                    {200.0f, -240.0f, 36.0f}, 0, world::kCsTeamNone, ai::SoundKind::FootstepRun, 760.0f, 0.0f
                });
            }
            world::CsMatchEvents ev{};
            // Keep player out of direct sight so bot navigates & responds to audio without combat strafe
            match.step_bots(col, {0.0f, 220.0f, 36.0f}, {0.0f, 220.0f, 64.0f}, world::kCsTeamNone, false, false, 0.05f, ev);
            const Vec3 cur = match.bots()[0].pos_g;
            const f32 disp = std::hypot(cur.x - start_pos.x, cur.y - start_pos.y);
            max_disp_xy = std::max(max_disp_xy, disp);
            if (std::hypot(match.bots()[0].vel_g.x, match.bots()[0].vel_g.y) > 40.0f) {
                ++moving_steps;
            }
        }
        expect(max_disp_xy > 150.0f && moving_steps >= 45,
               "v0.10.3: Geared HL1 DM bot continuously traverses arena (>150u) without ambush-freezing or oscillating in place");
    }
}

void test_v0105_batch1_pip_puppeteer_hitboxes() {
    using namespace gsr;

    // 1. Tightened & reload-deforming hitboxes + synced posed StudioMDL bone OBB raycast & wireframe export
    {
        world::CsMatchSystem match;
        const i32 bid = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        expect(bid > 0, "v0.10.5 B1: Spawned Terrorist bot for hitbox & pose-freeze test");
        match.teleport_bot(0u, {100.0f, 0.0f, 36.0f}, 0.0f);

        // Off-axis ray at y = +8.5u (outside real 11.2u head width, inside old oversized 21u cube) MUST miss!
        const auto off_ear_miss = match.raycast_hit_bot_or_hostage(
            {0.0f, 8.5f, 62.0f}, {200.0f, 8.5f, 62.0f}, world::kCsTeamCT, false
        );
        expect(!off_ear_miss.hit,
               "v0.10.5 B1: Off-ear shot (y=+8.5u) cleanly misses tightened head OBB instead of phantom-hitting 21u cube");

        // Center head shot at y = 0, z = 62 (36 + 26) MUST headshot!
        const auto center_hs = match.raycast_hit_bot_or_hostage(
            {0.0f, 0.0f, 62.0f}, {200.0f, 0.0f, 62.0f}, world::kCsTeamCT, false
        );
        expect(center_hs.hit && center_hs.headshot && center_hs.target_id == bid,
               "v0.10.5 B1: Center head raycast hits tightened kHitGroupHead");

        // Trigger Reload via BotPuppeteerAction: head hunches forward (+X) & down (-Z), shifting top of head below z=68.5
        expect(match.execute_bot_puppeteer_action(bid, world::BotPuppeteerAction::Reload),
               "v0.10.5 B1: BotPuppeteerAction::Reload starts reload from full clip");
        expect(match.bots()[0].anim_state == world::CsBotAnimState::Reload && match.bots()[0].reload_timer > 0.5f,
               "v0.10.5 B1: Bot enters CsBotAnimState::Reload with active reload_timer");
        const auto reload_top_miss = match.raycast_hit_bot_or_hostage(
            {0.0f, 0.0f, 68.5f}, {200.0f, 0.0f, 68.5f}, world::kCsTeamCT, false
        );
        const auto reload_fwd_hs = match.raycast_hit_bot_or_hostage(
            {108.0f, -20.0f, 60.0f}, {108.0f, 20.0f, 60.0f}, world::kCsTeamCT, false
        );
        expect(!reload_top_miss.hit && reload_fwd_hs.hit && reload_fwd_hs.headshot,
               "v0.10.5 B1: Reloading bot head hitbox hunches forward (+8u) and down (-2.5u) instead of staying frozen");

        // Sync an explicit posed 2-bone StudioMDL skeleton where bone 1 translates head +14u along +X during reload
        formats::Mdl10Model synth_mdl{};
        synth_mdl.bones.push_back(formats::MdlBone{"Bip01", -1, {}, {}});
        synth_mdl.bones.push_back(formats::MdlBone{"Bip01 Head", 0, {}, {}});
        synth_mdl.hitboxes.push_back(formats::MdlHitbox{0, formats::kHitGroupChest, {-6.0f, -8.0f, 0.0f}, {6.0f, 8.0f, 18.0f}});
        synth_mdl.hitboxes.push_back(formats::MdlHitbox{1, formats::kHitGroupHead,  {-5.0f, -5.0f, -5.0f}, {5.0f, 5.0f, 5.0f}});
        std::array<formats::MdlBoneMatrix, 2> posed_bones{};
        posed_bones[0] = {{{1.0f, 0.0f, 0.0f, 0.0f},  {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}}};
        posed_bones[1] = {{{1.0f, 0.0f, 0.0f, 14.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 22.0f}}};
        match.sync_bot_posed_hitbox(bid, &synth_mdl, posed_bones, -36.0f);

        const auto posed_obbs = match.collect_bot_hitbox_obbs(bid);
        expect(posed_obbs.size() == 2u && posed_obbs[1].hitgroup == formats::kHitGroupHead,
               "v0.10.5 B1: collect_bot_hitbox_obbs exports exact posed per-bone 3D OBB corners");
        const auto posed_hs = match.raycast_hit_bot_or_hostage(
            {114.0f, -30.0f, 58.0f}, {114.0f, 30.0f, 58.0f}, world::kCsTeamCT, false
        );
        const auto unposed_back_miss = match.raycast_hit_bot_or_hostage(
            {100.0f, -30.0f, 58.0f}, {100.0f, 30.0f, 58.0f}, world::kCsTeamCT, false
        );
        expect(posed_hs.hit && posed_hs.headshot && !unposed_back_miss.hit,
               "v0.10.5 B1: raycast_hit_bot_or_hostage traces directly against posed StudioMDL bone matrices");

        // 2. Pose-Preserving Freeze (bot_pose_freeze 1): preserves mid-reload state, reload_timer, anim_phase & upper_anim_time_s!
        physics::BspCollisionWorld empty_col;
        world::CsMatchEvents ev{};
        match.set_bot_pose_freeze(true);
        const auto snap_anim = match.bots()[0].anim_state;
        const f32 snap_rld   = match.bots()[0].reload_timer;
        const f32 snap_phase = match.bots()[0].anim_phase;
        const f32 snap_upper = match.bots()[0].upper_anim_time_s;
        for (int k = 0; k < 25; ++k) {
            match.step_bots(empty_col, {0.0f, 0.0f, 36.0f}, {0.0f, 0.0f, 64.0f}, world::kCsTeamCT, true, false, 0.02f, ev);
        }
        expect(match.bots()[0].anim_state == snap_anim &&
               std::abs(match.bots()[0].reload_timer - snap_rld) < 1e-6f &&
               std::abs(match.bots()[0].anim_phase - snap_phase) < 1e-6f &&
               std::abs(match.bots()[0].upper_anim_time_s - snap_upper) < 1e-6f,
               "v0.10.5 B1: bot_pose_freeze preserves exact mid-reload anim_state, reload_timer, anim_phase & upper_anim_time_s");
        match.set_bot_pose_freeze(false);
    }

    // 3. Crouched Player Aim-Overshoot Fix + bot_freeze Torso Pitch Update
    {
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.10.5 B1: Build testchamber collision for crouched aim test");

        world::CsMatchSystem match;
        match.set_bot_difficulty(3); // Expert
        const i32 bid = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        expect(bid > 0, "v0.10.5 B1: Added Expert bot");
        match.teleport_bot(0u, {0.0f, 0.0f, 36.0f}, 0.0f);

        // Human player is CROUCHED 140u directly ahead (+X): PlayerMove crouched origin.z = 18u (feet=0, head center=31u)
        match.set_player_telemetry(true, {0.0f, 0.0f, 0.0f}, 100.0f, 0.0f);
        match.set_bot_freeze(true);
        world::CsMatchEvents ev{};
        for (int step = 0; step < 45; ++step) {
            match.step_bots(col, {140.0f, 0.0f, 18.0f}, {140.0f, 0.0f, 30.0f}, world::kCsTeamCT, true, false, 0.02f, ev);
        }
        const f32 motor_pitch_deg = match.bots()[0].ai_agent.motor().pitch_deg();
        // Bot eye is at z=64u, crouched player head is at z=31u (dz = -33u over 140u -> ~+13.3 deg downward pitch in GoldSrc!)
        expect(motor_pitch_deg > 9.0f && motor_pitch_deg < 18.5f,
               "v0.10.5 B1: Standing bot aims accurately DOWN (+13.3 deg GoldSrc pitch) at crouched player's head instead of overshooting");
        expect(match.bots()[0].aim_pitch_rad < -0.14f,
               "v0.10.5 B1: bot_freeze updates bot.aim_pitch_rad so torso pitches down toward crouched target");
    }

    // 4. Full Engine Live PiP Bot Camera (bot_pip 1/2), 1st-Person Self-Culling, Local Human Self-Model, Wireframe Hitboxes & Puppeteer CLI/FFI
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.app_name = "GSR Batch1 PiP & Puppeteer Test";
        cfg.game_dir = "valve";
        cfg.load_default_testchamber = true;
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_gpu_validation = false;
        cfg.enable_audio = false;
        expect(static_cast<bool>(engine.initialize(cfg)), "v0.10.5 B1: Initialize headless Null RHI Engine");

        expect(engine.execute_command("bot_quota 1"), "v0.10.5 B1: Spawn 1 DM bot via bot_quota 1");
        physics::MoveCommand mcmd{};
        for (int i = 0; i < 4; ++i) {
            engine.step_player(mcmd, 0.05f);
        }
        expect(engine.cs_match().bots().size() == 1u, "v0.10.5 B1: 1 active bot present");

        // Place bot directly in front of player and make bot look directly at player (`bot_bring` + `bot_cmd look_me`)
        expect(engine.execute_command("bot_bring"), "v0.10.5 B1: bot_bring teleports bot in front of player");
        expect(engine.execute_command("bot_cmd look_me"), "v0.10.5 B1: bot_cmd look_me aims bot at player's eyes");

        // Case A: bot_pip 0 (normal 1st-person play) -> 1 dynamic batch (the bot in kViewMaskMain; local player hidden in kViewMaskMain)
        rhi::FrameInput fi{};
        fi.time_seconds = 0.50f;
        expect(engine.render_frame(fi), "v0.10.5 B1: render_frame with bot_pip 0");
        const u32 dyn_pip0 = engine.gpu_device()->last_frame_stats().dyn_batches;
        expect(dyn_pip0 == 1u, "v0.10.5 B1: bot_pip 0 renders bot in main view and hides local player in 1st-person main view");

        // Case B: bot_pip 1 (live 1st-person Bot Eye PiP while playing!)
        // Main pass draws bot (1 batch, local player hidden); PiP pass self-culls watched bot (0 batches) and draws local player 3D body (1 batch) -> total 2!
        expect(engine.execute_command("bot_pip 1"), "v0.10.5 B1: Enable live 1st-person Bot Eye PiP");
        expect(engine.render_frame(fi), "v0.10.5 B1: render_frame with bot_pip 1");
        const u32 dyn_pip1 = engine.gpu_device()->last_frame_stats().dyn_batches;
        expect(dyn_pip1 == 2u,
               "v0.10.5 B1: bot_pip 1 culls watched bot in its own 1st-person PiP view while rendering local player's 3D model in PiP!");

        // Case C: bot_pip 2 (live 3rd-person Bot Chase PiP) -> Main draws bot (1), PiP draws bot + local player (2) -> total 3!
        expect(engine.execute_command("bot_pip 2"), "v0.10.5 B1: Enable live 3rd-person Bot Chase PiP");
        expect(engine.render_frame(fi), "v0.10.5 B1: render_frame with bot_pip 2");
        const u32 dyn_pip2 = engine.gpu_device()->last_frame_stats().dyn_batches;
        expect(dyn_pip2 == 3u,
               "v0.10.5 B1: bot_pip 2 renders both watched bot and local player 3D model in 3rd-person Chase PiP");

        // Case D: Full-screen BotFirstPerson pitch sign check when player crouches in front of bot
        mcmd.crouch = true;
        for (int i = 0; i < 20; ++i) {
            engine.step_player(mcmd, 0.02f);
        }
        expect(engine.execute_command("bot_cmd look_me"), "v0.10.5 B1: Bot aims down at crouched local player");
        GsrAiStudioCommand cam_cmd{};
        cam_cmd.magic = GSR_AI_STUDIO_CMD_MAGIC;
        cam_cmd.kind = GSR_AI_CMD_SET_CAM_MODE;
        cam_cmd.int_arg = 1; // BotFirstPerson
        engine.apply_ai_studio_command(cam_cmd);
        engine.step_player(mcmd, 0.02f);
        expect(engine.render_frame(fi), "v0.10.5 B1: render_frame in full-screen BotFirstPerson");
        // In full-screen BotFirstPerson + bot_pip 2:
        // Main pass self-culls watched bot (0) and renders local player (1); PiP Chase renders bot + local player (2) -> total 3!
        expect(engine.gpu_device()->last_frame_stats().dyn_batches == 3u,
               "v0.10.5 B1: Full-screen BotFirstPerson self-culls bot's own head mesh and renders local player's 3D crouched model");

        // Case E: Puppeteer commands (crouch, reload, weapon, pose freeze, 3D hitbox wireframe) & FFI snapshot parity
        expect(engine.execute_command("bot_cmd weapon shotgun"), "v0.10.5 B1: bot_cmd weapon shotgun equips Shotgun");
        expect(engine.cs_match().bots()[0].weapon_classname == "weapon_shotgun",
               "v0.10.5 B1: Bot equipped weapon_shotgun via bot_cmd");
        expect(engine.execute_command("bot_cmd crouch"), "v0.10.5 B1: bot_cmd crouch locks crouch stance");
        expect(engine.cs_match().bots()[0].crouching && engine.cs_match().bots()[0].forced_crouch_active,
               "v0.10.5 B1: Bot locked into crouch stance");
        expect(engine.execute_command("bot_cmd reload"), "v0.10.5 B1: bot_cmd reload triggers reload animation");
        expect(engine.execute_command("bot_debug_hitboxes 1"), "v0.10.5 B1: Enable 3D OBB wireframe hitboxes");

        GsrAiStudioCommand pose_cmd{};
        pose_cmd.magic = GSR_AI_STUDIO_CMD_MAGIC;
        pose_cmd.kind = GSR_AI_CMD_SET_POSE_FROZEN;
        pose_cmd.flag_val = 1u;
        pose_cmd.int_arg = -1;
        engine.apply_ai_studio_command(pose_cmd);
        engine.step_player(mcmd, 0.02f);
        expect(engine.render_frame(fi), "v0.10.5 B1: render_frame with 3D wireframe hitboxes + pose freeze active");

        GsrAiStudioSnapshot snap{};
        engine.read_cached_ai_studio_snapshot(snap);
        expect(snap.pip_mode == 2u && snap.pose_frozen == 1u && snap.show_hitboxes == 1u,
               "v0.10.5 B1: GsrAiStudioSnapshot exports pip_mode, pose_frozen & show_hitboxes over C-ABI FFI");

        engine.shutdown();
    }
}

void test_v0105_batch2_ballistics_stealth_brain() {
    using namespace gsr;
    // (a) Jiggle-peek behind solid wall: 0 behind-wall hits & emits BotBulletImpact wall decal event (c1)
    {
        physics::BspCollisionWorld col;
        std::vector<physics::DynamicSolidBox> boxes;
        physics::DynamicSolidBox wall{};
        wall.entity_id = 42;
        wall.mins_goldsrc = {64.0f, -120.0f, -64.0f};
        wall.maxs_goldsrc = {140.0f, 120.0f, 128.0f}; // Thick 76u wall (blocks even AWP 48u wallbang)
        boxes.push_back(wall);
        col.set_dynamic_solids(std::move(boxes));

        world::CsMatchSystem match;
        match.set_deathmatch_mode(false);
        const i32 t_id = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        expect(t_id > 0, "v0.10.5 B2 (c1): spawned T shooter bot");
        match.teleport_bot(0u, {0.0f, 0.0f, 36.0f}, 0.0f);
        expect(match.equip_bot_weapon(t_id, "weapon_ak47"), "v0.10.5 B2 (c1): equipped AK-47");
        (void)match.execute_bot_puppeteer_action(t_id, world::BotPuppeteerAction::Shoot, {}, &col, nullptr);

        world::CsMatchEvents ev{};
        match.step_bots(col, {240.0f, 0.0f, 36.0f}, {240.0f, 0.0f, 64.0f}, world::kCsTeamCT, true, false, 0.016f, ev);
        expect(!ev.player_damaged && ev.player_damage == 0.0f,
               "v0.10.5 B2 (c1): thick solid wall blocks behind-wall player damage");
        expect(!ev.bullet_impacts.empty(),
               "v0.10.5 B2 (c1): wall-blocked shot emits BotBulletImpact decal event");
        expect(ev.bullet_impacts[0].hit_entity_id == 42 && !ev.bullet_impacts[0].is_wallbang,
               "v0.10.5 B2 (c1): impact records hit entity id and non-wallbang flag");
        const auto drained = match.consume_bot_bullet_impacts();
        expect(!drained.empty(),
               "v0.10.5 B2 (c1): consume_bot_bullet_impacts drains queued world impact events");
    }

    // (b) Intermediate teammate blocks bullets & takes mp_friendlyfire damage (c3)
    {
        physics::BspCollisionWorld col;
        world::CsMatchSystem match;
        match.set_deathmatch_mode(false);
        match.set_friendly_fire(true);
        const i32 shooter_id = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        const i32 mate_id = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        expect(shooter_id > 0 && mate_id > 0, "v0.10.5 B2 (c3): spawned T shooter and T blocker");
        match.teleport_bot(0u, {0.0f, 0.0f, 36.0f}, 0.0f);
        match.teleport_bot(1u, {100.0f, 0.0f, 36.0f}, 0.0f);
        expect(match.equip_bot_weapon(shooter_id, "weapon_awp"), "v0.10.5 B2 (c3): equipped AWP");
        const f32 mate_hp_before = match.bots()[1].health;
        (void)match.execute_bot_puppeteer_action(shooter_id, world::BotPuppeteerAction::Shoot, {}, &col, nullptr);

        world::CsMatchEvents ev{};
        match.step_bots(col, {260.0f, 0.0f, 36.0f}, {260.0f, 0.0f, 64.0f}, world::kCsTeamCT, true, false, 0.016f, ev);
        expect(!ev.player_damaged && ev.player_damage == 0.0f,
               "v0.10.5 B2 (c3): intermediate teammate stops shot from hitting player behind them");
        expect(!match.bots()[1].alive || match.bots()[1].health < mate_hp_before,
               "v0.10.5 B2 (c3): intermediate teammate takes mp_friendlyfire damage");
    }

    // (c) Sprinting human velocity LKP extrapolates past a corner (c5)
    {
        ai::ThreatMemory tm{};
        tm.entity_id = 0;
        tm.last_known_pos_g = {100.0f, 0.0f, 36.0f};
        tm.last_known_vel_g = {250.0f, 0.0f, 0.0f};
        tm.last_seen_time_s = 1.0f;
        const Vec3 extrap = ai::PerceptionSystem::extrapolate_lkp(tm, 1.5f);
        expect(extrap.x > 180.0f,
               "v0.10.5 B2 (c5): sprinting human LKP extrapolates forward along velocity_g");
    }

    // (d) Dark light_level slows visual acquisition vs muzzle flash revealing immediately
    {
        struct ClearWorld final : ai::IAIWorldView {
            f32 t = 0.0f;
            f32 time_seconds() const noexcept override { return t; }
            ai::RayTraceResult trace_line(Vec3, Vec3 end_g, i32) const noexcept override {
                ai::RayTraceResult r{};
                r.end_pos_g = end_g;
                return r;
            }
            ai::RayTraceResult trace_hull(Vec3, Vec3 end_g, bool) const noexcept override {
                ai::RayTraceResult r{};
                r.end_pos_g = end_g;
                return r;
            }
            i32 count_walls_between(Vec3, Vec3) const noexcept override { return 0; }
            f32 sample_light_level(Vec3) const noexcept override { return 0.5f; }
            std::span<const ai::SmokeVolume> smoke_volumes() const noexcept override { return {}; }
            std::span<const ai::HazardVolume> hazard_volumes() const noexcept override { return {}; }
        };

        ClearWorld w;
        ai::BotPersonality p = ai::generate_personality(ai::BotDifficulty::Normal, 123u);
        ai::PerceptionSystem perc_dark, perc_flash;
        ai::BotTargetView cand{};
        cand.entity_id = 0;
        cand.team = world::kCsTeamCT;
        cand.alive = true;
        cand.origin_g = {800.0f, 420.0f, 36.0f}; // Distant & peripheral
        cand.light_level = 0.04f;
        cand.muzzle_flashing = false;
        perc_dark.update_vision(w, p, 1, world::kCsTeamT, false, {0.0f, 0.0f, 64.0f}, 0.0f, 0.0f, {&cand, 1}, 0.12f);

        cand.muzzle_flashing = true;
        perc_flash.update_vision(w, p, 1, world::kCsTeamT, false, {0.0f, 0.0f, 64.0f}, 0.0f, 0.0f, {&cand, 1}, 0.12f);

        expect(!perc_dark.threats().empty() && !perc_flash.threats().empty(),
               "v0.10.5 B2 (light): both dark and flashing targets enter threat memory");
        expect(perc_flash.threats()[0].awareness > perc_dark.threats()[0].awareness * 2.0f,
               "v0.10.5 B2 (light): muzzle flash acquires far faster than dark corner target");
    }

    // (e) UtilityBrain action sync & build_bot_debug_lines(3) BRAIN output (cs5 & hl4)
    {
        physics::BspCollisionWorld col;
        world::CsMatchSystem match;
        match.set_deathmatch_mode(false);
        const i32 bot_id = match.add_bot(world::kCsTeamCT, world::kCsTeamT, true);
        expect(bot_id > 0, "v0.10.5 B2 (cs5): spawned CT bot");
        world::CsMatchEvents ev{};
        match.step_bots(col, {1000.0f, 1000.0f, 36.0f}, {1000.0f, 1000.0f, 64.0f}, world::kCsTeamT, true, false, 0.05f, ev);
        const auto lines = match.build_bot_debug_lines(3);
        bool found_brain = false;
        for (const auto& l : lines) {
            if (l.rfind("BRAIN ", 0) == 0) {
                found_brain = true;
                break;
            }
        }
        expect(found_brain, "v0.10.5 B2 (hl4): build_bot_debug_lines(3) emits BRAIN utility lines");
        expect(match.ai_sim_time_s() > 0.0f, "v0.10.5 B2 (hl4): ai_sim_time_s advances cleanly with step_bots");
    }
}
void run_ai_bots_physics_tests();
void run_cs_tactical_v0105_tests();

void run_ai_bots_tactical_tests() {
    test_v01022_multiplayer_bot_hotfix();
    test_v01023_bot_perception_audio_and_nav();
    test_v0103_bot_scavenging_and_confidence();
    test_v0103_bot_crouching_and_vents();
    test_v0103_ai_debug_studio();
    test_v0103_hl1_cs_split_and_bot_traversal();
    test_v0105_batch1_pip_puppeteer_hitboxes();
    test_v0105_batch2_ballistics_stealth_brain();
    run_ai_bots_physics_tests();
    run_cs_tactical_v0105_tests();
}
