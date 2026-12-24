#include "test_harness.hpp"

namespace {
void test_v0820_bots_and_graphics() {
    using namespace gsr;

    // 1. Bot model variants, weapon worldmodels, animation states, reload, sound alert & BSP NavGraph
    {
        world::CsMatchSystem match;
        formats::BspWorldMesh dummy_mesh{};
        std::vector<formats::BspEntityData> ents;
        auto add_spawn = [&](const char* cls, f32 x, f32 y, f32 z) {
            formats::BspEntityData e{};
            e.classname = cls;
            e.kv["origin"] = std::to_string(x) + " " + std::to_string(y) + " " + std::to_string(z);
            ents.push_back(std::move(e));
        };
        for (int i = 0; i < 4; ++i) {
            add_spawn("info_player_start", -200.0f + i * 64.0f, 0.0f, 40.0f);
            add_spawn("info_player_deathmatch", 200.0f + i * 64.0f, 0.0f, 40.0f);
        }
        match.load_from_bsp_entities(ents, dummy_mesh);
        match.set_bot_difficulty(2);
        match.set_bot_quota(6, world::kCsTeamCT);
        expect(match.bots().size() == 6u, "v0.8.20: bot_quota spawns 6 bots");

        bool saw_distinct_variants = false;
        u8 first_var = match.bots().empty() ? 0u : match.bots()[0].model_variant;
        for (const auto& b : match.bots()) {
            if (b.model_variant != first_var) saw_distinct_variants = true;
            expect(!b.weapon_worldmodel.empty(), "v0.8.20: bot has non-empty weapon_worldmodel");
            expect(b.max_clip > 0 && b.clip > 0, "v0.8.20: bot starts with loaded magazine");
        }
        expect(saw_distinct_variants, "v0.8.20: bots receive round-robin model variants (0..3)");

        // Test BSP NavGraph flood-fill & A* pathfinding on the real bundled testchamber BSP
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.8.20: testchamber BSP loads into collision world");
        match.build_nav_graph(col);
        expect(match.nav_node_count() > 0u, "v0.8.20: build_nav_graph generates walkable nav nodes");
        std::vector<Vec3> path;
        const bool found = match.find_nav_path({-200.0f, 0.0f, 40.0f}, {200.0f, 0.0f, 40.0f}, path);
        expect(found && !path.empty(), "v0.8.20: A* find_nav_path returns path between spawns");

        // Test sound awareness alert
        match.alert_sound({0.0f, 0.0f, 40.0f}, world::kCsTeamCT, 1200.0f);
        bool any_alerted = false;
        for (const auto& b : match.bots()) {
            if (b.team == world::kCsTeamT && b.investigate_timer > 0.0f) {
                any_alerted = true;
                break;
            }
        }
        expect(any_alerted, "v0.8.20: alert_sound triggers enemy bot investigation");

        // Test dead bot state & death_timer advance
        world::CsMatchEvents ev{};
        const i32 target_id = match.bots()[0].id;
        const bool killed = match.damage_bot(target_id, 500.0f, true, "Tester", "AK-47", ev, 1.0f, world::kCsTeamCT, &col);
        expect(killed, "v0.8.20: lethal headshot kills bot");
        expect(match.bots()[0].anim_state == world::CsBotAnimState::Dead, "v0.8.20: killed bot enters Dead anim_state");
    }

    // 2. Graphics Settings CVars & Engine live wiring (r_fullscreen, r_texture_filter, r_anisotropy, r_overbright, r_dynamic)
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok(), "v0.8.20: engine initializes cleanly");
        expect(engine.console().find_cvar("r_fullscreen") != nullptr, "v0.8.20: r_fullscreen CVar registered");
        expect(engine.console().find_cvar("r_texture_filter") != nullptr, "v0.8.20: r_texture_filter CVar registered");
        expect(engine.console().find_cvar("r_anisotropy") != nullptr, "v0.8.20: r_anisotropy CVar registered");
        expect(engine.console().find_cvar("r_overbright") != nullptr, "v0.8.20: r_overbright CVar registered");
        expect(engine.console().find_cvar("r_dynamic") != nullptr, "v0.8.20: r_dynamic CVar registered");

        engine.execute_command("r_fullscreen 1");
        engine.execute_command("r_texture_filter 0");
        engine.execute_command("r_anisotropy 16");
        engine.execute_command("r_overbright 2.20");
        engine.execute_command("r_dynamic 0");
        expect(engine.console().get_bool("r_fullscreen", false), "v0.8.20: r_fullscreen toggles to 1");
        expect(!engine.console().get_bool("r_texture_filter", true), "v0.8.20: r_texture_filter toggles to 0 (nearest)");
        expect(engine.console().get_float("r_anisotropy", 0.0f) == 16.0f, "v0.8.20: r_anisotropy sets to 16");
        expect(engine.console().get_float("r_overbright", 0.0f) > 2.1f, "v0.8.20: r_overbright updates live");
        expect(!engine.console().get_bool("r_dynamic", true), "v0.8.20: r_dynamic toggles to 0");

        rhi::FrameInput fi{};
        fi.time_seconds = 0.05f;
        expect(engine.render_frame(fi), "v0.8.20: render_frame succeeds with updated graphics settings");
        engine.shutdown();
    }
}

void test_v093_cs16_multiplayer_browser_and_friends() {
    using namespace gsr;

    // 1. ServerListStore favorites & history persistence
    const std::filesystem::path tmp_dir = std::filesystem::temp_directory_path() / "gsr_v093_test_store";
    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
    {
        net::ServerListStore store;
        net::SavedServerEntry fav{};
        fav.address = "192.168.1.50:27015";
        fav.hostname = "Dust2 24/7";
        fav.map_name = "de_dust2";
        fav.game_dir = "cstrike";
        expect(store.add_favorite(fav), "v0.9.3: add_favorite succeeds");
        expect(store.is_favorite("192.168.1.50:27015"), "v0.9.3: is_favorite returns true");
        store.record_history(fav);
        expect(store.save(tmp_dir), "v0.9.3: ServerListStore saves to disk");

        net::ServerListStore loaded;
        expect(loaded.load(tmp_dir), "v0.9.3: ServerListStore loads from disk");
        expect(loaded.favorites().size() == 1u && loaded.favorites()[0].map_name == "de_dust2",
               "v0.9.3: favorite persisted cleanly");
        expect(loaded.history().size() == 1u, "v0.9.3: history persisted cleanly");
        expect(loaded.remove_favorite("192.168.1.50:27015"), "v0.9.3: remove_favorite succeeds");
    }

    // 2. Classic GoldSrc master server reply packet parsing
    {
        std::vector<u8> pkt = {
            0xFF, 0xFF, 0xFF, 0xFF, 0x66, 0x0A,
            192, 168, 1, 10, 0x69, 0x87, // 192.168.1.10:27015
            10, 0, 0, 5, 0x69, 0x88,     // 10.0.0.5:27016
            0, 0, 0, 0, 0, 0             // Sentinel
        };
        const auto addrs = net::MasterServerClient::parse_goldsrc_master_reply(pkt);
        expect(addrs.size() == 2u, "v0.9.3: GoldSrc master parser extracts 2 servers");
        if (addrs.size() == 2u) {
            expect(addrs[0].to_string() == "192.168.1.10:27015", "v0.9.3: first master addr matches");
            expect(addrs[1].to_string() == "10.0.0.5:27016", "v0.9.3: second master addr matches");
        }
    }

    // 3. Stateless Room Code codec, deep-link parsing & password-bypassing loopback room-code join
    {
        const std::string secret = net::generate_ephemeral_room_secret();
        const u16 tok = net::derive_invite_token(secret, 27015u, 42u);
        const std::string code = net::encode_invite_code(0xC0A80132u, 27015u, tok);
        const std::string link = net::format_invite_link(code);
        net::NetAddress decoded_addr{};
        u16 decoded_tok = 0;
        expect(net::parse_invite_link(code, decoded_addr, decoded_tok) &&
               decoded_addr.port == 27015u && decoded_tok == tok,
               "v0.11.4: bare GSR-XXXX-XXXX-XXXXX room code parses cleanly");
        expect(net::parse_invite_link(link, decoded_addr, decoded_tok) &&
               decoded_addr.port == 27015u && decoded_tok == tok,
               "v0.11.4: goldsrc-reborn://join/ deep link parses cleanly");

        // Verify a password-protected NetServer accepts a client joining with a registered stateless room token
        physics::BspCollisionWorld empty_world{};
        net::NetServer srv;
        net::ServerConfig scfg{};
        scfg.port = 0;
        scfg.max_players = 4;
        scfg.hostname = "Room Code Test";
        scfg.map_name = "testchamber.bsp";
        scfg.password = "top_secret_pw";
        expect(static_cast<bool>(srv.start(scfg)), "v0.11.4: password-protected server starts for room code test");
        const u16 room_tok = net::derive_invite_token(secret, srv.bound_port(), 0u);
        srv.register_invite_token(room_tok, 300.0);

        const auto lo = net::NetAddress::loopback(srv.bound_port());
        const std::string room_code = net::encode_invite_code(lo.ipv4_host, lo.port, room_tok);
        net::NetAddress join_addr{};
        u16 join_tok = 0;
        expect(net::parse_invite_link(room_code, join_addr, join_tok), "v0.11.4: loopback room code decodes");

        net::NetClient cli;
        expect(static_cast<bool>(cli.connect(join_addr, "RoomJoiner", 1.0, "#GSRTOK:" + std::to_string(join_tok), "gordon")),
               "v0.11.4: NetClient initiates room-token join");
        double sim_t = 1.0;
        for (int step = 0; step < 30 && !cli.is_connected(); ++step) {
            sim_t += 0.02;
            srv.tick(empty_world, 0.02f, sim_t);
            cli.poll(sim_t);
            srv.tick(empty_world, 0.02f, sim_t + 0.005);
            cli.poll(sim_t + 0.01);
        }
        expect(cli.is_connected(), "v0.11.4: stateless room code bypasses sv_password cleanly");
        cli.disconnect();
        srv.stop();
    }

    // 4. Server browser filtering & sorting
    {
        ui::ServerBrowserDialogState sb{};
        sb.rows = {
            {"1.1.1.1:27015", "Alpha", "cstrike", "de_dust2", 12, 16, 4, 85, false, false},
            {"2.2.2.2:27015", "Beta",  "cstrike", "de_inferno", 16, 16, 0, 25, true, false},
            {"3.3.3.3:27015", "Gamma", "cstrike", "de_dust2", 4, 16, 2, 30, false, false},
        };
        sb.map_filter = "dust2";
        sb.filter_not_full = true;
        sb.filter_no_password = true;
        sb.sort_column = ui::ServerSortColumn::Latency;
        sb.sort_ascending = true;
        std::vector<ui::ServerBrowserRow> out;
        ui::filter_and_sort_server_rows(sb, out);
        expect(out.size() == 2u && out[0].hostname == "Gamma" && out[1].hostname == "Alpha",
               "v0.9.3: server browser filter + latency sort works");
    }

    // 5. Engine VGUI2 dialogs render cleanly on Null backend
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        auto init_res = engine.initialize(cfg);
        expect(static_cast<bool>(init_res), "v0.9.3: engine initializes in null mode");
        if (init_res) {
            expect(static_cast<bool>(engine.load_bundled_testchamber()), "v0.9.3: testchamber loads");
            rhi::FrameInput fi{};
            fi.time_seconds = 0.016f;
            fi.use_free_camera = true;

            engine.open_create_server_dialog();
            expect(engine.create_server_dialog().visible, "v0.9.3: Create Server dialog opens");
            expect(engine.render_frame(fi), "v0.9.3: render_frame succeeds with Create Server dialog");

            engine.open_server_browser_dialog(3);
            expect(engine.server_browser_dialog().visible, "v0.9.3: 4-tab Server Browser dialog opens");
            engine.server_browser_dialog().active_room_code = "GSR-ABCD-EFGH-JKLMN";
            engine.server_browser_dialog().join_code_popup_open = true;
            engine.server_browser_dialog().join_code_input = "GSR-ABCD-EFGH-JKLMN";
            expect(engine.render_frame(fi), "v0.11.4: render_frame succeeds with Server Browser Room Code popup");
            engine.server_browser_dialog().join_code_popup_open = false;

            bool started = false;
            expect(engine.handle_vgui_dialog_key(true, false, false, false, false, started),
                   "v0.9.3: ESC closes active VGUI2 dialog");
            expect(!engine.is_any_vgui_dialog_open(), "v0.9.3: all VGUI2 dialogs closed after ESC");
            engine.shutdown();
        }
    }

    std::filesystem::remove_all(tmp_dir, ec);
}

void test_v094_bugfix_regressions() {
    // 1. Campaign map detection (blocks bots in HL1 chapters/Hazard Course, allows HL1 DM & CS)
    expect(gsr::runtime::Engine::is_hl1_campaign_map("c0a0.bsp"), "v0.9.4: c0a0 is HL1 campaign");
    expect(gsr::runtime::Engine::is_hl1_campaign_map("maps/c1a0d.bsp"), "v0.9.4: c1a0d is HL1 campaign");
    expect(gsr::runtime::Engine::is_hl1_campaign_map("t0a0.bsp"), "v0.9.4: t0a0 is HL1 campaign");
    expect(!gsr::runtime::Engine::is_hl1_campaign_map("crossfire.bsp"), "v0.9.4: crossfire is HL1 DM");
    expect(!gsr::runtime::Engine::is_hl1_campaign_map("surf_ski_2.bsp"), "v0.9.4: surf_ski_2 is not HL1 campaign");

    // 2. STUDIO_NF_CHROME UVs compute non-zero sphere-mapped coordinates instead of black (0,0)
    {
        gsr::formats::Mdl10Model mdl{};
        gsr::formats::MdlSkinnedVertexRef sv{};
        sv.local_pos = {1.0f, 0.0f, 0.0f};
        sv.local_normal = {0.0f, 0.0f, 1.0f};
        sv.uv = {0.0f, 0.0f};
        sv.chrome = true;
        mdl.skinned_verts.push_back(sv);
        std::vector<gsr::formats::MdlVertex> posed;
        gsr::formats::evaluate_mdl10_pose(mdl, 0u, 0.0f, posed);
        expect(posed.size() == 1u, "v0.9.4: chrome pose outputs 1 vertex");
        if (!posed.empty()) {
            expect(posed[0].uv[0] >= 0.05f && posed[0].uv[0] <= 0.95f &&
                   posed[0].uv[1] >= 0.05f && posed[0].uv[1] <= 0.95f &&
                   (posed[0].uv[0] > 0.1f || posed[0].uv[1] > 0.1f),
                   "v0.9.4: STUDIO_NF_CHROME generates sphere-mapped UVs away from (0,0)");
        }
    }

    // 3. info_target + swept trigger_teleport catches fast surf movement without tunneling
    {
        gsr::formats::BspWorldMesh mesh{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1u;
        sm.mins_goldsrc = {-16.0f, -16.0f, 0.0f};
        sm.maxs_goldsrc = {16.0f, 16.0f, 4.0f};
        mesh.submodels.push_back(sm);

        gsr::formats::BspEntityData dest{};
        dest.classname = "info_target";
        dest.kv["targetname"] = "cage_dest";
        dest.kv["origin"] = "512 256 128";
        dest.kv["angle"] = "90";
        mesh.entities.push_back(dest);

        gsr::formats::BspEntityData trig{};
        trig.classname = "trigger_teleport";
        trig.kv["model"] = "*1";
        trig.kv["target"] = "cage_dest";
        mesh.entities.push_back(trig);

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        // Frame 1: above thin floor trigger
        sim.step({0.0f, 0.0f, 80.0f}, {0.0f, 108.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.016f);
        // Frame 2: tunneled fast below trigger in one frame (high-speed surf fall)
        sim.step({0.0f, 0.0f, -80.0f}, {0.0f, -52.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.016f);
        const auto tps = sim.take_teleport_events();
        expect(!tps.empty(), "v0.9.4: swept trigger_teleport + info_target fires without tunneling");
    }

    // 4. Engine::unload_world() cleanly exits loaded map back to main menu state
    {
        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.enable_audio = false;
        if (engine.initialize(cfg)) {
            expect(static_cast<bool>(engine.load_bundled_testchamber()), "v0.9.4: testchamber loads before unload");
            expect(engine.has_loaded_world(), "v0.9.4: has_world is true while in-game");
            engine.unload_world();
            expect(!engine.has_loaded_world(), "v0.9.4: unload_world returns cleanly to main menu");
            engine.shutdown();
        }
    }
}

void test_v095_launcher_physics_and_hl1_fixes() {
    // 1. High-FPS physics parity: 100 FPS (0.01s) vs 1000 FPS (0.001s) produce identical jump trajectory!
    {
        const auto bsp_bytes = gsr::formats::generate_testchamber_bsp30();
        expect(!bsp_bytes.empty(), "v0.9.5: testchamber BSP builds for FPS parity check");
        if (!bsp_bytes.empty()) {
            gsr::physics::BspCollisionWorld col;
            expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.9.5: collision loads for FPS parity check");
            gsr::physics::PlayerMove pm_100, pm_1000;
            pm_100.spawn_at_yup({0.0f, 80.0f, 0.0f}, 0.0f);
            pm_1000.spawn_at_yup({0.0f, 80.0f, 0.0f}, 0.0f);
            gsr::physics::MoveCommand cmd{};
            cmd.forward = 1.0f;
            for (int f = 0; f < 40; ++f) {
                cmd.jump = (f == 15);
                pm_100.step(col, cmd, 0.01f);
            }
            for (int f = 0; f < 400; ++f) {
                cmd.jump = (f >= 150 && f < 160);
                pm_1000.step(col, cmd, 0.001f);
            }
            const auto o100 = pm_100.origin_goldsrc();
            const auto o1000 = pm_1000.origin_goldsrc();
            expect(std::abs(o100.x - o1000.x) < 1.0f &&
                   std::abs(o100.y - o1000.y) < 1.0f &&
                   std::abs(o100.z - o1000.z) < 1.0f,
                   "v0.9.5: 100 FPS and 1000 FPS player physics match identically");
        }
    }

    // 2. Solid NPC hulls + scientist bodygroup assignment + HEV suit multisource + locked eye scanner sound
    {
        gsr::formats::BspWorldMesh mesh{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1u;
        sm.mins_goldsrc = {0.0f, 0.0f, 0.0f};
        sm.maxs_goldsrc = {16.0f, 16.0f, 16.0f};
        mesh.submodels.push_back(sm);

        gsr::formats::BspEntityData sci0{}, sci1{};
        sci0.classname = "monster_scientist";
        sci0.kv["origin"] = "128 0 0";
        sci0.kv["body"] = "2";
        sci1.classname = "monster_scientist";
        sci1.kv["origin"] = "192 0 0";
        mesh.entities.push_back(sci0);
        mesh.entities.push_back(sci1);

        gsr::formats::BspEntityData ms{};
        ms.classname = "multisource";
        ms.kv["targetname"] = "hev_suit_ms";
        ms.kv["globalstate"] = "suit_equipped";
        mesh.entities.push_back(ms);

        gsr::formats::BspEntityData btn{};
        btn.classname = "func_button";
        btn.kv["model"] = "*1";
        btn.kv["master"] = "hev_suit_ms";
        btn.kv["locked_sound"] = "2";
        mesh.entities.push_back(btn);

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        expect(sim.npcs().size() == 2u, "v0.9.5: 2 scientists loaded");
        if (sim.npcs().size() == 2u) {
            expect(sim.npcs()[0].body == 2, "v0.9.5: explicit scientist bodygroup preserved");
        }
        const auto solids = sim.collect_solid_boxes();
        bool found_npc_solid = false;
        for (const auto& b : solids) {
            if (b.entity_id <= -10000) { found_npc_solid = true; break; }
        }
        expect(found_npc_solid, "v0.9.5: alive NPCs emit solid collision hulls");

        // Pressing locked retinal eye scanner emits locked deny sound
        sim.step({8.0f, 8.0f, 8.0f}, {8.0f, 36.0f, -8.0f}, {1.0f, 0.0f, 0.0f}, true, 0.016f);
        const auto snds = sim.take_sound_events();
        bool played_locked = false;
        for (const auto& se : snds) {
            if (se.sound_path.find("button2.wav") != std::string::npos) { played_locked = true; break; }
        }
        expect(played_locked, "v0.9.5: locked eye scanner plays original deny sound");

        // Setting HEV suit unlocks suit multisource
        sim.set_player_has_suit(true);
        expect(sim.player_has_suit(), "v0.9.5: HEV suit state tracked on WorldSimulation");
    }

    // 3. Neutral Launcher mod discovery (discovers valve & cstrike cleanly)
    {
        const auto tmp = std::filesystem::temp_directory_path() / "gsr_v095_mods_test";
        std::error_code ec;
        std::filesystem::remove_all(tmp, ec);
        std::filesystem::create_directories(tmp / "valve" / "maps", ec);
        std::filesystem::create_directories(tmp / "cstrike" / "maps", ec);
        { std::ofstream f(tmp / "valve" / "liblist.gam"); f << "game \"Half-Life\"\n"; }
        { std::ofstream f(tmp / "cstrike" / "liblist.gam"); f << "game \"Counter-Strike\"\n"; }
        const auto mods = gsr::runtime::Engine::discover_installed_mods(tmp / "valve");
        expect(mods.size() == 2u, "v0.9.5: launcher discovers both valve and cstrike from root");
        if (mods.size() == 2u) {
            expect(mods[0].dir_name == "valve" && mods[1].dir_name == "cstrike",
                   "v0.9.5: launcher orders Half-Life and Counter-Strike cleanly");
        }
        std::filesystem::remove_all(tmp, ec);
    }

    // 4. CS 1.6 Spectator camera mode cycling (ThirdPerson -> FreeLook -> FirstPerson)
    {
        gsr::runtime::Engine engine;
        const auto m0 = engine.spectator_cam_mode();
        engine.cycle_spectator_cam_mode();
        const auto m1 = engine.spectator_cam_mode();
        engine.cycle_spectator_cam_mode();
        const auto m2 = engine.spectator_cam_mode();
        expect(m0 != m1 && m1 != m2 && m0 != m2, "v0.9.5: spectator cycles all 3 camera modes");
    }
}

void test_v096_launcher_friends_and_bug_report() {
    // 1. Upgraded smooth 512x256 anti-aliased font atlas + modern 4-tab Launcher rendering & hit-testing
    {
        gsr::ui::HudRenderer hud;
        expect(hud.font_atlas().width == 1024u && hud.font_atlas().height == 512u,
               "v0.9.6+: HudRenderer builds 1024x512 proportional anti-aliased font atlas");
        expect(hud.measure_text("Settings", 1.0f) < hud.measure_text("SETTINGS", 1.0f),
               "v0.11.1: Proportional mixed-case lowercase glyphs measure narrower than all-caps");

        gsr::ui::LauncherState st{};
        st.visible = true;
        st.active_tab = gsr::ui::LauncherTab::Library;
        st.version_label = "v0.9.6";
        st.backend_name = "DirectX 12";
        st.games = {
            {"valve", "Half-Life", "/games/valve", 125},
            {"cstrike", "Counter-Strike 1.6", "/games/cstrike", 42},
        };
        st.local_display_name = "Lecha";
        st.mp_status_summary = "Hosting 192.168.1.10:27015 (1/16 players)";
        st.active_room_code = "GSR-ABCD-EFGH-JKLMN";
        st.gfx_left = {{"RENDERER", "DIRECTX 12", true}, {"RESOLUTION", "1920x1080", false}};
        st.gfx_right = {{"TEXTURE FILTER", "LINEAR", false}, {"SHOW FPS", "ON", false}};

        hud.begin_frame(1280.0f, 720.0f);
        hud.draw_launcher(st);
        expect(!hud.vertices().empty(), "v0.9.6: Modern Launcher Library tab emits vertices");

        // Hit-test sidebar tabs (Library, Multiplayer, Graphics, Bug Report)
        expect(hud.hit_test_launcher(st, 80.0f, 130.0f).kind == gsr::ui::LauncherHitKind::TabLibrary,
               "v0.9.6: Launcher Library sidebar tab hit-tests cleanly");
        expect(hud.hit_test_launcher(st, 80.0f, 178.0f).kind == gsr::ui::LauncherHitKind::TabMultiplayer,
               "v0.11.4: Launcher Multiplayer sidebar tab hit-tests cleanly");
        expect(hud.hit_test_launcher(st, 80.0f, 226.0f).kind == gsr::ui::LauncherHitKind::TabGraphics,
               "v0.9.6: Launcher Graphics sidebar tab hit-tests cleanly");
        expect(hud.hit_test_launcher(st, 80.0f, 274.0f).kind == gsr::ui::LauncherHitKind::TabBugReport,
               "v0.9.6: Launcher Bug Report sidebar tab hit-tests cleanly");

        // Render Multiplayer, Graphics, and Bug Report tabs cleanly
        st.active_tab = gsr::ui::LauncherTab::Multiplayer;
        hud.begin_frame(1280.0f, 720.0f);
        hud.draw_launcher(st);
        expect(!hud.vertices().empty(), "v0.11.4: Modern Launcher Multiplayer & Room Codes tab renders cleanly");

        st.active_tab = gsr::ui::LauncherTab::Graphics;
        hud.begin_frame(1280.0f, 720.0f);
        hud.draw_launcher(st);
        expect(!hud.vertices().empty(), "v0.9.6: Modern Launcher Graphics tab renders cleanly");

        st.active_tab = gsr::ui::LauncherTab::BugReport;
        hud.begin_frame(1280.0f, 720.0f);
        hud.draw_launcher(st);
        expect(!hud.vertices().empty(), "v0.9.6: Modern Launcher Bug Report tab renders cleanly");
    }

    // 2. Engine diagnostics, pre-filled GitHub Bug URL, and capture_bug_report
    {
        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.enable_audio = false;
        if (engine.initialize(cfg)) {
            expect(engine.active_backend_display_name() == "Null",
                   "v0.9.6: active_backend_display_name reports real active backend");
            const std::string url = engine.build_github_bug_url("Test issue", "v0.9.6");
            expect(url.find("https://github.com/Orstkhoy/goldsrc-reborn/issues/new?template=bug_report.yml") == 0 &&
                   url.find("version=v0.9.6") != std::string::npos,
                   "v0.9.6: build_github_bug_url generates pre-filled GitHub issue URL");
            const auto report_path = engine.capture_bug_report("Unit test diagnostic", "v0.9.6");
            expect(!report_path.empty() && std::filesystem::exists(report_path),
                   "v0.9.6: capture_bug_report writes diagnostic report file");
            std::error_code ec;
            std::filesystem::remove(report_path, ec);
            engine.shutdown();
        }
    }
}

void test_v0961_gameplay_hotfix() {
    // 1. Issue #4: ammo_argrenades / ammo_mp5grenades refills MP5 secondary grenades (up to 10)
    {
        gsr::world::WeaponArsenal arsenal;
        arsenal.set_mp5_grenades(2);
        expect(arsenal.give_mp5_grenades(2), "v0.9.6.1: give_mp5_grenades refills MP5 grenades");
        expect(arsenal.mp5_grenades() == 4, "v0.9.6.1: MP5 grenade count incremented by 2");
        arsenal.set_mp5_grenades(10);
        expect(!arsenal.give_mp5_grenades(2), "v0.9.6.1: give_mp5_grenades returns false when full (10)");

        gsr::formats::BspWorldMesh mesh{};
        gsr::formats::BspEntityData arg{};
        arg.classname = "ammo_argrenades";
        arg.kv["origin"] = "0 0 0";
        mesh.entities.push_back(arg);
        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh, true, false);
        sim.step({0.0f, 0.0f, 0.0f}, {0.0f, 28.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, false, 0.05f);
        const auto pks = sim.take_pickup_events();
        bool got_mp5_nade = false;
        for (const auto& pk : pks) {
            if (pk.kind == gsr::world::PickupKind::Mp5GrenadeAmmo && pk.amount == 2) {
                got_mp5_nade = true;
            }
        }
        expect(got_mp5_nade, "v0.9.6.1: ammo_argrenades emits PickupKind::Mp5GrenadeAmmo (+2)");
    }

    // 2. Issue #3: Deathmatch maps suppress monster_barney (and SF_NOTDEATHMATCH entities) unless mp_allowmonsters=1
    {
        gsr::formats::BspWorldMesh mesh{};
        gsr::formats::BspEntityData barney{};
        barney.classname = "monster_barney";
        barney.kv["origin"] = "352 -1527 -1714";
        mesh.entities.push_back(barney);

        gsr::world::WorldSimulation dm_sim;
        dm_sim.load_from_world(mesh, true, false);
        expect(dm_sim.npc_count() == 0u, "v0.9.6.1: Deathmatch map suppresses monster_barney when mp_allowmonsters=0");

        gsr::world::WorldSimulation sp_sim;
        sp_sim.load_from_world(mesh, false, false);
        expect(sp_sim.npc_count() == 1u, "v0.9.6.1: Singleplayer campaign still spawns monster_barney");
    }

    // 3. Issue #1 & #2: HL1 Deathmatch FFA bot hitscan, pain/death HL1 audio, and rotating DM spawnpoints
    {
        gsr::formats::BspWorldMesh mesh{};
        for (int i = 0; i < 4; ++i) {
            gsr::formats::BspEntityData sp{};
            sp.classname = "info_player_deathmatch";
            sp.kv["origin"] = std::to_string(i * 300) + " 0 36";
            mesh.entities.push_back(sp);
        }
        gsr::world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        match.load_from_world(mesh);
        const gsr::i32 b1 = match.add_bot(gsr::world::kCsTeamCT, gsr::world::kCsTeamCT, true);
        const gsr::i32 b2 = match.add_bot(gsr::world::kCsTeamCT, gsr::world::kCsTeamCT, true);
        expect(b1 > 0 && b2 > 0, "v0.9.6.1: Added DM bots");
        const auto pos1 = match.bots()[0].pos_g;
        const auto pos2 = match.bots()[1].pos_g;
        expect(std::abs(pos1.x - pos2.x) > 10.0f, "v0.9.6.1: DM bots spawn at distinct info_player_deathmatch points");

        // Hitscan raycast hits same-team bot when friendly_fire=true (HL1 DM FFA)
        const auto hit = match.raycast_hit_bot_or_hostage(
            {pos1.x - 100.0f, pos1.y, pos1.z},
            {pos1.x + 100.0f, pos1.y, pos1.z},
            gsr::world::kCsTeamCT,
            true
        );
        expect(hit.hit && hit.target_id == b1, "v0.9.6.1: Hitscan raycast hits HL1 DM bot");

        // Non-lethal damage emits HL1 pain sound; lethal damage kills bot and emits HL1 pain/death sound
        gsr::world::CsMatchEvents ev{};
        const bool k1 = match.damage_bot(b1, 25.0f, false, "Player", "MP5 9MM AR", ev, 0.75f, gsr::world::kCsTeamCT, nullptr);
        expect(!k1 && !ev.sounds.empty() && ev.sounds[0].sound_path == "player/pl_pain2.wav",
               "v0.9.6.1: Non-lethal DM bot hit emits HL1 pain sound");

        ev.clear();
        const bool k2 = match.damage_bot(b1, 150.0f, true, "Player", "MP5 9MM AR", ev, 1.0f, gsr::world::kCsTeamCT, nullptr);
        expect(k2 && !ev.sounds.empty() && ev.sounds[0].sound_path.rfind("player/pl_pain", 0) == 0,
               "v0.9.6.1: Lethal DM bot hit kills bot and emits HL1 sound");

        // Bot auto-respawns individually after 3.0s at a different DM spawnpoint
        gsr::physics::BspCollisionWorld empty_col;
        for (int step = 0; step < 35; ++step) {
            gsr::world::CsMatchEvents sev{};
            match.step_bots(empty_col, {2000.0f, 0.0f, 36.0f}, {2000.0f, 0.0f, 64.0f}, gsr::world::kCsTeamCT, true, false, 0.1f, sev);
        }
        expect(match.bots()[0].alive, "v0.9.6.1: Dead HL1 DM bot auto-respawns after 3s");
        expect(std::abs(match.bots()[0].pos_g.x - pos1.x) > 10.0f,
               "v0.9.6.1: Respawned HL1 DM bot moves to a new spawnpoint");
    }

    // 4. Issue #5: cl_hitmarker defaults to 0 (authentic CS 1.6 / HL1 — no crosshair hitmarker)
    {
        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.enable_audio = false;
        if (engine.initialize(cfg)) {
            expect(engine.console().get_bool("cl_hitmarker", true) == false,
                   "v0.9.6.1: cl_hitmarker defaults to 0 (authentic CS 1.6 HUD)");
            expect(engine.console().get_bool("mp_allowmonsters", true) == false,
                   "v0.9.6.1: mp_allowmonsters defaults to 0");
            engine.shutdown();
        }
    }
}

void test_v0962_multiplayer_hotfix() {
    // 1. Issue #6A: CS 1.6 remote players must resolve CS 1.6 team models (never Gordon)
    {
        const auto ct_models = gsr::runtime::Engine::resolve_remote_player_model_candidates(
            true, gsr::net::TeamId::Blue, 0u, "gordon");
        expect(!ct_models.empty() && ct_models[0] == "models/player/urban/urban.mdl",
               "v0.9.6.2: CS 1.6 CT remote player resolves urban.mdl instead of gordon.mdl");
        for (const auto& p : ct_models) {
            expect(p.find("gordon") == std::string::npos,
                   "v0.9.6.2: CS 1.6 CT candidate list never falls back to gordon.mdl");
        }

        const auto t_models = gsr::runtime::Engine::resolve_remote_player_model_candidates(
            true, gsr::net::TeamId::Red, 1u, "gordon");
        expect(!t_models.empty() && t_models[0] == "models/player/leet/leet.mdl",
               "v0.9.6.2: CS 1.6 T remote player resolves leet.mdl instead of gordon.mdl");

        const auto cs_custom = gsr::runtime::Engine::resolve_remote_player_model_candidates(
            true, gsr::net::TeamId::Blue, 0u, "sas");
        expect(!cs_custom.empty() && cs_custom[0] == "models/player/sas/sas.mdl",
               "v0.9.6.2: CS 1.6 honors explicit team-matching CS model (sas)");

        const auto hl_models = gsr::runtime::Engine::resolve_remote_player_model_candidates(
            false, gsr::net::TeamId::None, 0u, "helmet");
        expect(!hl_models.empty() && hl_models[0] == "models/player/helmet/helmet.mdl",
               "v0.9.6.2: HL1 DM honors explicit cl_model (helmet)");
    }

    // 2. Issue #6B: High-FPS (360 FPS) fixed-step 10ms UserCmd pacing matches 60 FPS server physics
    {
        auto simulate_at_fps = [](int fps) -> gsr::f32 {
            gsr::physics::BspCollisionWorld world{};
            gsr::net::NetServer srv;
            gsr::net::ServerConfig cfg{};
            cfg.port = 0;
            cfg.max_players = 2;
            cfg.hostname = "GSR HighFPS Test";
            cfg.map_name = "cs_assault.bsp";
            cfg.spawn_eye_yup = {0.0f, 100.0f, 0.0f};
            expect(static_cast<bool>(srv.start(cfg)), "v0.9.6.2: High-FPS test server starts");

            gsr::net::NetClient cli;
            const auto addr = gsr::net::NetAddress::loopback(srv.bound_port());
            expect(static_cast<bool>(cli.connect(addr, "Tester", 1.0, "", "urban")), "v0.9.6.2: Client connects");
            for (int i = 0; i < 60 && !cli.is_connected(); ++i) {
                const gsr::f64 t = 1.0 + i * 0.01;
                srv.tick(world, t, 0.01f);
                cli.poll(t);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            expect(cli.is_connected(), "v0.9.6.2: Client connected for FPS parity test");

            gsr::physics::MoveCommand fwd{};
            fwd.forward = 1.0f;
            fwd.yaw = 0.0f;

            constexpr gsr::f32 kNetCmdStep = 0.01f;
            const gsr::f32 frame_dt = 1.0f / static_cast<gsr::f32>(fps);
            gsr::f32 accum = 0.0f;
            gsr::f64 sim_t = 2.0;
            const int total_frames = fps / 2; // 0.50 seconds of real movement
            for (int f = 0; f < total_frames; ++f) {
                sim_t += static_cast<gsr::f64>(frame_dt);
                accum = std::min(accum + frame_dt, kNetCmdStep * 4.0f);
                bool sent_cmd = false;
                while (accum >= kNetCmdStep) {
                    accum -= kNetCmdStep;
                    cli.send_user_cmd(fwd, 1u, kNetCmdStep, sim_t);
                    sent_cmd = true;
                }
                if (sent_cmd) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                srv.tick(world, sim_t, frame_dt);
                cli.poll(sim_t);
            }
            for (int i = 0; i < 20; ++i) {
                sim_t += 0.01;
                srv.tick(world, sim_t, 0.01f);
                cli.poll(sim_t);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            const auto* ls = cli.local_player_state();
            expect(ls != nullptr, "v0.9.6.2: Received local player state after movement");
            const gsr::f32 dist = ls ? std::sqrt(ls->origin_goldsrc.x * ls->origin_goldsrc.x +
                                                 ls->origin_goldsrc.y * ls->origin_goldsrc.y) : 0.0f;
            cli.disconnect();
            srv.stop();
            return dist;
        };

        const gsr::f32 dist_60 = simulate_at_fps(60);
        const gsr::f32 dist_360 = simulate_at_fps(360);
        expect(dist_60 > 40.0f, "v0.9.6.2: 60 FPS multiplayer client moves forward cleanly");
        expect(dist_360 > 40.0f, "v0.9.6.2: 360 FPS multiplayer client moves forward cleanly");
        expect(std::abs(dist_360 - dist_60) < 12.0f,
               "v0.9.6.2: 360 FPS and 60 FPS multiplayer movement displacement match within parity tolerance");
    }
}

void test_v0963_physics_and_map_hotfix() {
    // 1. Issue #11 & #16: trigger_push lifts off floor and caps smoothly at map speed (no 8x runaway)
    {
        gsr::physics::PlayerMove pm;
        pm.spawn_at_yup({0.0f, 100.0f, 0.0f}, 0.0f);
        for (int i = 0; i < 100; ++i) {
            pm.apply_trigger_push_goldsrc({0.0f, 0.0f, 400.0f}, 0.01f, false);
        }
        const gsr::f32 vz = pm.velocity_goldsrc().z;
        expect(vz >= 350.0f && vz <= 405.0f,
               "v0.9.6.3: Continuous trigger_push reaches and caps at authored speed (~400 u/s, no 8x runaway)");
        expect(!pm.is_on_ground(),
               "v0.9.6.3: Upward trigger_push clears on_ground so main-tower booster lifts player");
    }

    // 2. Issue #7: trigger_relay with triggerstate=0 forces trigger_hurt OFF (never toggles back ON)
    {
        gsr::formats::BspWorldMesh w{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.mins_goldsrc = {-64.0f, -64.0f, -64.0f};
        sm.maxs_goldsrc = {64.0f, 64.0f, 64.0f};
        w.submodels.push_back(sm);

        gsr::formats::BspEntityData hurt{};
        hurt.classname = "trigger_hurt";
        hurt.kv = {{"classname", "trigger_hurt"}, {"model", "*1"}, {"targetname", "nuke_hurt"}, {"dmg", "500"}, {"spawnflags", "2"}};
        gsr::formats::BspEntityData relay_on{};
        relay_on.classname = "trigger_relay";
        relay_on.kv = {{"classname", "trigger_relay"}, {"targetname", "nuke_on"}, {"target", "nuke_hurt"}, {"triggerstate", "1"}};
        gsr::formats::BspEntityData relay_off{};
        relay_off.classname = "trigger_relay";
        relay_off.kv = {{"classname", "trigger_relay"}, {"targetname", "nuke_off"}, {"target", "nuke_hurt"}, {"triggerstate", "0"}};
        w.entities = {hurt, relay_on, relay_off};

        gsr::world::WorldSimulation sim;
        sim.load_from_world(w, true, false);
        sim.fire_target("nuke_on");
        sim.step({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 28.0f}, {1.0f, 0.0f, 0.0f}, false, 0.02f, nullptr, false);
        expect(!sim.take_damage_events().empty(), "v0.9.6.3: triggerstate=1 turns trigger_hurt ON");
        sim.fire_target("nuke_off");
        sim.fire_target("nuke_off");
        sim.step({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 28.0f}, {1.0f, 0.0f, 0.0f}, false, 0.6f, nullptr, false);
        expect(sim.take_damage_events().empty(), "v0.9.6.3: triggerstate=0 forces trigger_hurt OFF cleanly");
    }

    // 3. Issue #9: cs_italy chicken hostage_entity is damageable at ground level with no -$1500 penalty
    {
        gsr::formats::BspWorldMesh w{};
        gsr::formats::BspEntityData chick{};
        chick.classname = "hostage_entity";
        chick.kv = {{"classname", "hostage_entity"}, {"origin", "100 0 0"}, {"model", "models/chick.mdl"}};
        w.entities = {chick};

        gsr::world::CsMatchSystem cs;
        cs.load_from_world(w);
        const auto hit = cs.raycast_hit_bot_or_hostage({0.0f, 0.0f, 8.0f}, {200.0f, 0.0f, 8.0f}, gsr::world::kCsTeamCT, true);
        expect(hit.hit && hit.is_hostage, "v0.9.6.3: Ground-level shot hits cs_italy chicken");
        gsr::world::CsMatchEvents mev{};
        const bool killed = cs.damage_hostage(hit.target_id, 25.0f, mev, true);
        expect(killed && mev.cash_delta == 0, "v0.9.6.3: Shooting chicken kills it cleanly with zero hostage penalty");
    }

    // 4. Issue #13: X-axis rotating drop-gate updates collision AABB and clears submodel_index when open
    {
        gsr::formats::BspWorldMesh w{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.base_origin_goldsrc = {0.0f, 0.0f, 0.0f};
        sm.mins_goldsrc = {0.0f, -64.0f, -4.0f};
        sm.maxs_goldsrc = {64.0f, 64.0f, 4.0f};
        w.submodels.push_back(sm);

        gsr::formats::BspEntityData gate{};
        gate.classname = "func_door_rotating";
        gate.kv = {
            {"classname", "func_door_rotating"},
            {"model", "*1"},
            {"targetname", "drop_gate"},
            {"origin", "0 0 0"},
            {"distance", "90"},
            {"speed", "360"},
            {"spawnflags", "128"} // Y-axis trapdoor
        };
        w.entities = {gate};

        gsr::world::WorldSimulation sim;
        sim.load_from_world(w, false, false);
        sim.fire_target("drop_gate");
        for (int i = 0; i < 40; ++i) {
            sim.step({500.0f, 500.0f, 500.0f}, {500.0f, 500.0f, 528.0f}, {1.0f, 0.0f, 0.0f}, false, 0.02f, nullptr, false);
        }
        const auto boxes = sim.collect_solid_boxes();
        expect(!boxes.empty() && boxes[0].model_index == 0u && boxes[0].maxs_goldsrc.x < 10.0f,
               "v0.9.6.3: Open Y-axis drop-gate rotates collision AABB out of doorway and disables static BSP hull");
    }

    // 5. Issue #15: WorldSimulation::check_teleport_overlap detects bot falling into trigger_teleport
    {
        gsr::formats::BspWorldMesh w{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.mins_goldsrc = {-64.0f, -64.0f, -64.0f};
        sm.maxs_goldsrc = {64.0f, 64.0f, 64.0f};
        w.submodels.push_back(sm);

        gsr::formats::BspEntityData tp{};
        tp.classname = "trigger_teleport";
        tp.kv = {{"classname", "trigger_teleport"}, {"model", "*1"}, {"target", "cage_dest"}};
        gsr::formats::BspEntityData dest{};
        dest.classname = "info_teleport_destination";
        dest.kv = {{"classname", "info_teleport_destination"}, {"targetname", "cage_dest"}, {"origin", "500 600 100"}, {"angles", "0 90 0"}};
        w.entities = {tp, dest};

        gsr::world::WorldSimulation sim;
        sim.load_from_world(w, false, false);
        const auto res = sim.check_teleport_overlap({0.0f, 0.0f, 0.0f});
        expect(res.has_value() && std::abs(res->first.x - 500.0f) < 1.0f && std::abs(res->first.y - 600.0f) < 1.0f,
               "v0.9.6.3: Bot overlapping trigger_teleport resolves destination coordinates");
    }
}

void test_v097_multiplayer_and_cs_overhaul() {
    // 1. Issue #8: NetServer enforces CS 1.6 PlayerMoveParams (no HL1 Shift-sprint) & TDM teams
    {
        gsr::physics::BspCollisionWorld col;
        gsr::net::NetServer srv;
        gsr::net::ServerConfig cfg{};
        cfg.port = 0;
        cfg.game_mode = gsr::net::GameMode::TeamDeathmatch;
        cfg.map_name = "de_dust2";
        auto sr = srv.start(cfg);
        expect(static_cast<bool>(sr), "v0.9.7: NetServer starts in CS 1.6 TeamDeathmatch mode");

        gsr::physics::PlayerMoveParams cs_params{};
        cs_params.cs_movement = true;
        cs_params.max_speed = 250.0f;
        cs_params.weapon_max_speed = 250.0f;
        cs_params.sv_accelerate = 5.0f;
        srv.set_move_params(cs_params);

        gsr::net::NetClient cli;
        auto cr = cli.connect(gsr::net::NetAddress::loopback(srv.bound_port()), "Lecha", 0.0, "", "urban");
        expect(static_cast<bool>(cr), "v0.9.7: NetClient connects to CS 1.6 server");

        gsr::f64 t = 0.0;
        for (int i = 0; i < 60 && !cli.is_connected(); ++i) {
            t += 0.016;
            srv.tick(col, t, 0.016f);
            cli.poll(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(cli.is_connected(), "v0.9.7: Client completes handshake");
        if (cli.is_connected()) {
            for (int i = 0; i < 20 && cli.local_player_state() == nullptr; ++i) {
                t += 0.025;
                srv.tick(col, t, 0.025f);
                cli.poll(t);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            const auto* ls = cli.local_player_state();
            expect(ls != nullptr && (ls->team == gsr::net::TeamId::Red || ls->team == gsr::net::TeamId::Blue),
                   "v0.9.7: CS 1.6 multiplayer assigns player to T/CT team (not Spectator/None)");
            cli.send_team_select(gsr::net::TeamId::Blue);
            for (int i = 0; i < 25; ++i) {
                t += 0.016;
                cli.send_user_cmd({}, 0, 0.016f, t);
                srv.tick(col, t, 0.016f);
                cli.poll(t);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            ls = cli.local_player_state();
            expect(ls != nullptr && ls->team == gsr::net::TeamId::Blue,
                   "v0.9.7: TeamSelect switches multiplayer player to CT cleanly");
        }
        cli.disconnect();
        srv.stop();
    }

    // 2. Issue #18: CT Tactical Shield is CT-only in ModArsenal and pairs with any Pistol
    {
        gsr::world::ModArsenal ars;
        ars.configure(gsr::world::ModProfile::CounterStrike, gsr::world::build_cstrike_weapon_catalog());
        ars.set_money(16000);
        expect(!ars.buy_weapon("weapon_shield", 1u), "v0.9.7: Terrorists cannot buy CT Tactical Shield");
        expect(ars.buy_weapon("weapon_shield", 2u), "v0.9.7: Counter-Terrorists can buy Tactical Shield");
        expect(ars.buy_weapon("weapon_deagle", 2u), "v0.9.7: CT can buy a Pistol alongside Tactical Shield");
    }

    // 3. Issue #19: Bot C4 plant completes cleanly via step_bot_plant
    {
        gsr::formats::BspWorldMesh w{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.mins_goldsrc = {-128.0f, -128.0f, -32.0f};
        sm.maxs_goldsrc = {128.0f, 128.0f, 128.0f};
        w.submodels.push_back(sm);

        gsr::formats::BspEntityData site{};
        site.classname = "func_bomb_target";
        site.kv = {{"classname", "func_bomb_target"}, {"model", "*1"}};
        gsr::formats::BspEntityData tsp{};
        tsp.classname = "info_player_deathmatch";
        tsp.kv = {{"classname", "info_player_deathmatch"}, {"origin", "0 0 36"}};
        gsr::formats::BspEntityData ctsp{};
        ctsp.classname = "info_player_start";
        ctsp.kv = {{"classname", "info_player_start"}, {"origin", "20 0 36"}};
        w.entities = {site, tsp, ctsp};

        gsr::world::CsMatchSystem cs;
        cs.load_from_world(w);
        (void)cs.add_bot(gsr::world::kCsTeamT, gsr::world::kCsTeamCT, true);
        cs.reset_bots_for_new_round(false, 0u, gsr::world::kCsTeamCT);
        gsr::physics::BspCollisionWorld empty_col;
        gsr::world::CsMatchEvents mev{};
        bool planted = false;
        for (int i = 0; i < 100; ++i) {
            mev = {};
            cs.step_bots(empty_col, {5000.0f, 5000.0f, 0.0f}, {5000.0f, 5000.0f, 28.0f},
                         gsr::world::kCsTeamCT, false, false, 0.05f, mev);
            if (mev.bomb_planted) { planted = true; break; }
        }
        expect(planted && cs.c4_planted(), "v0.9.7: T bot carrying C4 inside bombsite plants C4 cleanly");
    }
}

void test_v0971_deathmatch_multiplayer_and_spectator_hotfix() {
    using namespace gsr;

    // 1. #21: HL1 Deathmatch starting loadout gives ONLY Crowbar + 9mm Handgun (17/68)
    {
        world::WeaponArsenal wa;
        wa.reset_deathmatch_loadout();
        expect(wa.slot(world::WeaponId::Crowbar).owned, "v0.9.7.1 (#21): DM loadout owns Crowbar");
        expect(wa.slot(world::WeaponId::Handgun9mm).owned, "v0.9.7.1 (#21): DM loadout owns 9mm Handgun");
        expect(wa.slot(world::WeaponId::Handgun9mm).clip == 17, "v0.9.7.1 (#21): DM 9mm clip is 17");
        expect(wa.slot(world::WeaponId::Handgun9mm).reserve == 68, "v0.9.7.1 (#21): DM 9mm reserve is 68");
        expect(!wa.slot(world::WeaponId::Mp5).owned, "v0.9.7.1 (#21): DM loadout does not start with MP5");
        expect(!wa.slot(world::WeaponId::Shotgun).owned, "v0.9.7.1 (#21): DM loadout does not start with Shotgun");
        expect(!wa.slot(world::WeaponId::Rpg).owned, "v0.9.7.1 (#21): DM loadout does not start with RPG");
    }

    // 2. #21 / #50: HL1 Deathmatch bots spawn with authentic HL1 9mm Handgun (never CS USP/Glock) and upgrade via pickups
    {
        world::CsMatchSystem dm;
        dm.set_deathmatch_mode(true);
        for (int i = 0; i < 6; ++i) {
            (void)dm.add_bot(0u, 1u, true);
        }
        for (const auto& b : dm.bots()) {
            expect(b.weapon_name != "USP .45" && b.weapon_name != "Glock 18",
                   "v0.9.7.1 (#21): HL1 DM bot never uses CS USP .45 or Glock 18");
            expect(b.weapon_classname == "weapon_9mmhandgun",
                   "v0.10.3 (#50): HL1 DM bot spawns with authentic 9mm Handgun before scavenging");
        }
        expect(dm.apply_dm_pickup_to_bot(0u, world::PickupKind::Weapon, world::WeaponId::Shotgun, 8) &&
               dm.bots()[0].weapon_classname == "weapon_shotgun",
               "v0.9.7.1 (#21/#50): HL1 DM bots equip scavenged HL1 weapons beyond starter pistol");
    }

    // 3. #22: func_breakable material=7 (matUnbreakableGlass) cannot be broken by damage
    {
        formats::BspWorldMesh mesh{};
        formats::BspEntityData unbreak_glass{};
        unbreak_glass.classname = "func_breakable";
        unbreak_glass.kv["model"] = "*1";
        unbreak_glass.kv["health"] = "10";
        unbreak_glass.kv["material"] = "7"; // matUnbreakableGlass
        mesh.entities.push_back(unbreak_glass);

        formats::BspEntityData normal_glass{};
        normal_glass.classname = "func_breakable";
        normal_glass.kv["model"] = "*2";
        normal_glass.kv["health"] = "10";
        normal_glass.kv["material"] = "0"; // matGlass
        mesh.entities.push_back(normal_glass);

        formats::BspSubmodelSpan sm1{};
        sm1.model_index = 1;
        sm1.mins_goldsrc = {-32.0f, -8.0f, 0.0f};
        sm1.maxs_goldsrc = {32.0f, 8.0f, 64.0f};
        formats::BspSubmodelSpan sm2{};
        sm2.model_index = 2;
        sm2.mins_goldsrc = {64.0f, -8.0f, 0.0f};
        sm2.maxs_goldsrc = {128.0f, 8.0f, 64.0f};
        mesh.submodels = {sm1, sm2};

        world::WorldSimulation sim;
        sim.load_from_world(mesh, true, false);
        expect(sim.intact_breakable_count() == 2u, "v0.9.7.1 (#22): Both glass breakables start intact");
        (void)sim.damage_entity(1, 500.0f);
        expect(sim.intact_breakable_count() == 2u, "v0.9.7.1 (#22): matUnbreakableGlass survives 500 damage");
        (void)sim.damage_entity(2, 50.0f);
        expect(sim.intact_breakable_count() == 1u, "v0.9.7.1 (#22): Normal matGlass still breaks cleanly");
    }

    // 4. #21 + #23: noclip requires sv_cheats 1, and bot_add_t/bot_add_ct are blocked in Half-Life
    {
        runtime::Engine eng;
        runtime::EngineConfig ecfg{};
        ecfg.enable_audio = false;
        expect(static_cast<bool>(eng.initialize(ecfg)), "v0.9.7.1: Headless engine init");
        expect(!eng.is_noclip(), "v0.9.7.1 (#21): noclip starts OFF");
        eng.console().execute_line("noclip");
        expect(!eng.is_noclip(), "v0.9.7.1 (#21): noclip blocked when sv_cheats is 0");
        eng.console().execute_line("sv_cheats 1");
        eng.console().execute_line("noclip");
        expect(eng.is_noclip(), "v0.9.7.1 (#21): noclip allowed when sv_cheats is 1");
        eng.console().execute_line("sv_cheats 0");
        eng.console().execute_line("noclip 0");
        expect(!eng.is_noclip(), "v0.9.7.1 (#21): turning noclip OFF always allowed");

        eng.console().execute_line("bot_add_ct");
        eng.console().execute_line("bot_add_t");
        expect(eng.console().get_float("bot_quota", 0.0f) == 0.0f,
               "v0.9.7.1 (#23): bot_add_ct / bot_add_t blocked in Half-Life (valve)");
        eng.shutdown();
    }

    // 5. #25: Team-tagged spawns keep T and CT apart + apply_external_damage kills host cleanly
    {
        net::NetServer srv;
        net::ServerConfig cfg{};
        cfg.port = 0;
        cfg.max_players = 4;
        cfg.game_mode = net::GameMode::TeamDeathmatch;
        cfg.map_name = "de_dust2.bsp";
        expect(static_cast<bool>(srv.start(cfg)), "v0.9.7.1 (#25): TDM NetServer starts");

        std::vector<net::SpawnPoint> sp;
        sp.push_back({{100.0f, 40.0f, 100.0f}, 0.0f, net::TeamId::Blue});  // CT spawn
        sp.push_back({{-900.0f, 40.0f, -900.0f}, 0.0f, net::TeamId::Red}); // T spawn
        srv.set_spawn_points(sp);

        net::NetClient c1, c2;
        physics::BspCollisionWorld empty_col;
        const u16 port = srv.bound_port();
        expect(static_cast<bool>(c1.connect(net::NetAddress::loopback(port), "T_Player", 0.0)), "v0.9.7.1 (#25): c1 connect");
        expect(static_cast<bool>(c2.connect(net::NetAddress::loopback(port), "CT_Player", 0.0)), "v0.9.7.1 (#25): c2 connect");
        for (int step = 0; step < 50; ++step) {
            const f64 t = static_cast<f64>(step) * 0.02;
            srv.tick(empty_col, t, 0.0f);
            c1.poll(t);
            c2.poll(t);
            if (c1.is_connected() && c2.is_connected()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        expect(c1.is_connected() && c2.is_connected(), "v0.9.7.1 (#25): Both clients connected");
        c1.send_team_select(net::TeamId::Red);
        c2.send_team_select(net::TeamId::Blue);
        for (int step = 50; step < 90; ++step) {
            const f64 t = static_cast<f64>(step) * 0.02;
            srv.tick(empty_col, t, 0.0f);
            c1.poll(t);
            c2.poll(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        const auto* s1 = c1.local_player_state();
        const auto* s2 = c2.local_player_state();
        expect(s1 != nullptr && s2 != nullptr, "v0.9.7.1 (#25): Received local states");
        if (s1 && s2) {
            expect(s1->origin_goldsrc.x < -500.0f, "v0.9.7.1 (#25): Terrorist spawns at T spawn (-900)");
            expect(s2->origin_goldsrc.x > 0.0f, "v0.9.7.1 (#25): Counter-Terrorist spawns at CT spawn (+100)");
        }
        srv.apply_external_damage(c1.local_slot(), 150.0f);
        for (int step = 90; step < 120; ++step) {
            const f64 t = static_cast<f64>(step) * 0.02;
            srv.tick(empty_col, t, 0.0f);
            c1.poll(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        const auto* s1_dead = c1.local_player_state();
        expect(s1_dead != nullptr && (s1_dead->flags & net::kStateAlive) == 0u,
               "v0.9.7.1 (#25): Host dies properly when taking lethal external/bot damage");
        c1.disconnect();
        c2.disconnect();
        srv.stop();
    }
}


void test_v0114_authoritative_mp_relay_and_fastdl() {
    using namespace gsr;

    // 1. Unified 44-weapon NetWeaponId catalog, IEEE CRC32, and path-traversal-proof map sanitizer
    {
        expect(net::net_weapon_id_from_classname("weapon_crowbar", false) == 0u &&
               net::net_weapon_id_from_classname("weapon_hornetgun", false) == 11u &&
               net::net_weapon_id_from_classname("weapon_tripmine", false) == 12u &&
               net::net_weapon_id_from_classname("weapon_snark", false) == 13u,
               "v0.11.4: All 14 HL1 weapons map 1:1 in NetWeaponId (0..13)");
        expect(net::net_weapon_id_from_classname("weapon_knife", true) == 14u &&
               net::net_weapon_id_from_classname("weapon_ak47", true) == 30u &&
               net::net_weapon_id_from_classname("weapon_m4a1", true) == 31u &&
               net::net_weapon_id_from_classname("weapon_awp", true) == 35u &&
               net::net_weapon_id_from_classname("weapon_shield", true) == 42u &&
               net::net_weapon_id_from_classname("weapon_c4", true) == 43u,
               "v0.11.4: All 30 CS 1.6 weapons map uniquely in NetWeaponId (14..43)");
        expect(std::string_view(net::net_weapon_classname(30u)) == "weapon_ak47" &&
               std::string_view(net::net_weapon_classname(12u)) == "weapon_tripmine",
               "v0.11.4: net_weapon_classname round-trips cleanly");

        const std::string_view check_vec = "123456789";
        const u32 crc = net::crc32_ieee(std::span<const u8>(
            reinterpret_cast<const u8*>(check_vec.data()), check_vec.size()));
        expect(crc == 0xCBF43926u, "v0.11.4: crc32_ieee matches standard IEEE 802.3 vector 0xCBF43926");

        expect(net::sanitize_download_map_basename("../etc/passwd").empty(),
               "v0.11.4: map sanitizer rejects ../ traversal");
        expect(net::sanitize_download_map_basename("maps/de_dust2.bsp").empty(),
               "v0.11.4: map sanitizer rejects subdirectory slashes");
        expect(net::sanitize_download_map_basename("C:\\evil.bsp").empty(),
               "v0.11.4: map sanitizer rejects Windows drive/backslash paths");
        expect(net::sanitize_download_map_basename("De_Dust2_2026.BSP") == "de_dust2_2026.bsp",
               "v0.11.4: map sanitizer normalizes valid map basename cleanly");
    }

    // 2. Authoritative CS 1.6 Server Rounds, Economy, BuyRequest -> LoadoutSync & Chunked Map Download
    {
        physics::BspCollisionWorld empty_col;
        net::NetServer srv;
        net::ServerConfig cfg{};
        cfg.port = 0;
        cfg.max_players = 4;
        cfg.game_dir = "cstrike";
        cfg.cs_round_mode = true;
        cfg.cs_freezetime_s = 0.5f;
        cfg.cs_roundtime_s = 90.0f;
        cfg.cs_buytime_s = 60.0f;
        cfg.cs_startmoney = 3500;
        cfg.allow_download = true;
        cfg.map_name = "de_dust2_custom.bsp";

        // In-process UDP RelayForward tunnel socket to verify symmetric-NAT RelayForward (24) end-to-end.
        // It must be the server's configured relay: envelopes from any other address are ignored.
        net::UdpSocket relay_sock;
        expect(static_cast<bool>(relay_sock.bind(0, true)), "v0.11.4: in-test RelayForward UDP socket binds");
        const auto relay_addr = net::NetAddress::loopback(relay_sock.local_port());
        cfg.lan_only = false;
        cfg.master_address = relay_addr;
        expect(static_cast<bool>(srv.start(cfg)), "v0.11.4: CS 1.6 authoritative NetServer starts");

        std::vector<u8> fake_bsp(3500u);
        for (std::size_t i = 0; i < fake_bsp.size(); ++i) {
            fake_bsp[i] = static_cast<u8>((i * 37u + 13u) & 0xFFu);
        }
        const u32 expected_crc = net::crc32_ieee(fake_bsp);
        srv.set_map_binary(fake_bsp);
        srv.set_spawn_points({
            {{-512.0f, 40.0f, 0.0f}, 0.0f, net::TeamId::Red},
            {{ 512.0f, 40.0f, 0.0f}, 3.14f, net::TeamId::Blue},
        });

        const auto srv_addr = net::NetAddress::loopback(srv.bound_port());

        auto pump_relay = [&]() {
            std::array<u8, 2048> rbuf{};
            for (int k = 0; k < 32; ++k) {
                net::NetAddress rsrc{};
                const auto rn = relay_sock.try_recv_from(rsrc, rbuf);
                if (!rn) break;
                net::BitReader rr(std::span<const u8>(rbuf.data(), *rn));
                const u32 magic = rr.read_u32();
                const u8 rtype = rr.read_u8();
                if (!rr.ok() || magic != net::kGsrRelayMagic) continue;
                if (static_cast<net::RelayMsgType>(rtype) == net::RelayMsgType::StunPing) {
                    net::BitWriter pong(16);
                    pong.write_u32(net::kGsrRelayMagic);
                    pong.write_u8(static_cast<u8>(net::RelayMsgType::StunPong));
                    pong.write_u32(rsrc.ipv4_host);
                    pong.write_u16(rsrc.port);
                    (void)relay_sock.send_to(rsrc, pong.span());
                } else if (static_cast<net::RelayMsgType>(rtype) == net::RelayMsgType::RelayForward) {
                    const u32 dst_ip = rr.read_u32();
                    const u16 dst_port = rr.read_u16();
                    const u16 ilen = rr.read_u16();
                    if (!rr.ok() || ilen == 0u || ilen > 1350u) continue;
                    const auto inner = rr.read_bytes(ilen);
                    if (!rr.ok()) continue;
                    net::BitWriter fwd(ilen + 16u);
                    fwd.write_u32(net::kGsrRelayMagic);
                    fwd.write_u8(static_cast<u8>(net::RelayMsgType::RelayForward));
                    fwd.write_u32(rsrc.ipv4_host);
                    fwd.write_u16(rsrc.port);
                    fwd.write_u16(ilen);
                    fwd.write_bytes(inner);
                    (void)relay_sock.send_to(net::NetAddress{dst_ip, dst_port}, fwd.span());
                }
            }
        };

        net::NetClient c_t, c_ct;
        c_t.configure_relay(relay_addr, /*force_tunnel=*/true); // Client 1 tunnels 100% through RelayForward!
        expect(static_cast<bool>(c_t.connect(srv_addr, "T_Buyer", 1.0, "", "leet")), "v0.11.4: Relayed T client connects");
        expect(static_cast<bool>(c_ct.connect(srv_addr, "CT_Buyer", 1.0, "", "urban")), "v0.11.4: Direct CT client connects");

        physics::MoveCommand idle{};
        f64 sim_t = 1.0;
        for (int step = 0; step < 40; ++step) {
            sim_t += 0.02;
            pump_relay();
            srv.tick(empty_col, sim_t, 0.02f);
            pump_relay();
            c_t.poll(sim_t);
            c_ct.poll(sim_t);
            if (c_t.is_connected()) c_t.send_user_cmd(idle, 15u, 0.02f, sim_t);
            if (c_ct.is_connected()) c_ct.send_user_cmd(idle, 16u, 0.02f, sim_t);
            pump_relay();
            if (c_t.is_connected() && c_ct.is_connected()) break;
        }
        expect(c_t.is_connected() && c_t.is_using_relay_tunnel(),
               "v0.11.4: T client completes challenge-response handshake over RelayForward UDP tunnel");
        expect(c_ct.is_connected(), "v0.11.4: CT client connects to CS 1.6 server");
        expect(c_t.server_map_crc32() == expected_crc && c_t.server_map_size_bytes() == 3500u && c_t.server_allows_download(),
               "v0.11.4: S2C_Accept delivers map CRC32 and byte size");

        // Ensure T is Red and CT is Blue, then test authoritative CS 1.6 BuyRequest -> LoadoutSync
        c_t.send_team_select(net::TeamId::Red);
        c_ct.send_team_select(net::TeamId::Blue);
        for (int step = 0; step < 20; ++step) {
            sim_t += 0.02;
            pump_relay();
            srv.tick(empty_col, sim_t, 0.02f);
            pump_relay();
            c_t.poll(sim_t);
            c_ct.poll(sim_t);
        }
        (void)c_t.take_loadout_sync();
        c_t.send_buy_request(net::BuyActionKind::WeaponByClassname, "weapon_ak47");
        c_t.send_buy_request(net::BuyActionKind::Kevlar);
        c_ct.send_buy_request(net::BuyActionKind::DefuseKit);

        // Also test multi-chunk in-band map download over the relayed NetChannel!
        expect(c_t.begin_inband_map_download("de_dust2_custom.bsp", 3500u, expected_crc),
               "v0.11.4: begin_inband_map_download starts 4-chunk transfer");

        std::optional<net::NetLoadoutSync> got_t_loadout;
        std::string dl_filename;
        std::vector<u8> dl_bytes;
        for (int step = 0; step < 60; ++step) {
            sim_t += 0.02;
            c_t.send_user_cmd(idle, 30u, 0.02f, sim_t);
            c_ct.send_user_cmd(idle, 16u, 0.02f, sim_t);
            pump_relay();
            srv.tick(empty_col, sim_t, 0.02f);
            pump_relay();
            c_t.poll(sim_t);
            c_ct.poll(sim_t);
            pump_relay();
            if (auto ls = c_t.take_loadout_sync()) got_t_loadout = std::move(ls);
            if (dl_bytes.empty()) {
                (void)c_t.take_completed_map_download(dl_filename, dl_bytes);
            }
            if (got_t_loadout.has_value() && got_t_loadout->armor == 100u && !dl_bytes.empty()) {
                break;
            }
        }
        expect(got_t_loadout.has_value() && got_t_loadout->money == 350u && got_t_loadout->armor == 100u &&
               got_t_loadout->active_weapon_id == 30u,
               "v0.11.4: Authoritative CS 1.6 buy deducts $2500 AK-47 + $650 Kevlar ($3500 -> $350) and syncs weapon ID 30");
        expect(dl_filename == "de_dust2_custom.bsp" && dl_bytes == fake_bsp,
               "v0.11.4: Multi-chunk UDP map download completes and passes CRC32 byte-for-byte over RelayForward");
        expect(c_t.cs_round_state().phase == net::CsNetRoundPhase::Live ||
               c_t.cs_round_state().phase == net::CsNetRoundPhase::Freeze,
               "v0.11.4: Client receives authoritative CsRoundNetState");

        c_t.disconnect();
        c_ct.disconnect();
        relay_sock.close();
        srv.stop();
    }
}

} // namespace
void run_multiplayer_ui_v09_tests() {
    test_v0820_bots_and_graphics();
    test_v093_cs16_multiplayer_browser_and_friends();
    test_v094_bugfix_regressions();
    test_v095_launcher_physics_and_hl1_fixes();
    test_v096_launcher_friends_and_bug_report();
    test_v0961_gameplay_hotfix();
    test_v0962_multiplayer_hotfix();
    test_v0963_physics_and_map_hotfix();
    test_v097_multiplayer_and_cs_overhaul();
    test_v0971_deathmatch_multiplayer_and_spectator_hotfix();
    test_v0114_authoritative_mp_relay_and_fastdl();
}
