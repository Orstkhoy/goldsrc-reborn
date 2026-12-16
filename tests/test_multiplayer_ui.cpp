#include "test_harness.hpp"

namespace {

void test_multiplayer_udp_loopback() {
    // 1. BitWriter / BitReader quantization round-trip
    gsr::net::BitWriter bw;
    bw.write_vec3_coord({123.5f, -456.25f, 78.875f});
    bw.write_angle16(1.2345f);
    bw.write_string("GoldSrc Reborn");
    gsr::net::BitReader br(bw.span());
    const gsr::Vec3 v = br.read_vec3_coord();
    const gsr::f32 ang = br.read_angle16();
    const std::string str = br.read_string();
    expect(br.ok(), "BitReader parses quantized multiplayer packet cleanly");
    expect(std::fabs(v.x - 123.5f) < 0.15f && std::fabs(v.y + 456.25f) < 0.15f && std::fabs(v.z - 78.875f) < 0.15f,
           "Coord quantization preserves 1/8 unit precision");
    expect(std::fabs(ang - 1.2345f) < 0.002f && str == "GoldSrc Reborn", "Angle16 and string round-trip accurately");

    // 2. NetChannel multi-fragment reassembly (> 2400 bytes across 3 UDP fragments)
    {
        gsr::net::UdpSocket s_a, s_b;
        expect(s_a.open_ephemeral() && s_b.open_ephemeral(), "Loopback UDP sockets open cleanly");
        gsr::net::NetChannel ch_a, ch_b;
        ch_a.reset(gsr::net::NetAddress::loopback(s_b.local_port()), 0.0);
        ch_b.reset(gsr::net::NetAddress::loopback(s_a.local_port()), 0.0);

        std::vector<gsr::u8> big(2600u);
        for (std::size_t i = 0; i < big.size(); ++i) big[i] = static_cast<gsr::u8>((i * 37u) & 0xFFu);
        ch_a.queue_reliable(big);
        ch_a.transmit(s_a, 0.01);

        std::array<gsr::u8, 2048> pkt{};
        std::vector<gsr::u8> assembled;
        bool got = false;
        for (int tries = 0; tries < 20 && !got; ++tries) {
            gsr::net::NetAddress src{};
            const std::size_t n = s_b.recv_from(src, pkt);
            if (n > 0 && ch_b.process_packet(std::span<const gsr::u8>(pkt.data(), n), 0.02, assembled)) {
                got = true;
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        expect(got && assembled == big, "NetChannel transparently fragments & reassembles 2600-byte reliable payload");
    }

    // 3. Full 2-client authoritative NetServer + A2S_INFO + 30+ delta snapshots + hitscan frag + chat + disconnect
    const auto bsp = gsr::formats::generate_testchamber_bsp30();
    gsr::physics::BspCollisionWorld collision;
    auto col_res = collision.load_from_bsp30(bsp);
    expect(col_res && col_res.value(), "Collision world loads for multiplayer server test");

    gsr::net::NetServer server;
    gsr::net::ServerConfig scfg{};
    scfg.port = 0; // Ephemeral port for zero CI conflicts
    scfg.max_players = 8;
    scfg.tickrate = 60.0f;
    scfg.hostname = "CI Loopback Arena";
    scfg.map_name = "gsr_testchamber.bsp";
    scfg.spawn_eye_yup = {0.0f, 68.0f, 280.0f};
    auto sres = server.start(scfg);
    expect(sres && sres.value() && server.bound_port() != 0, "NetServer binds ephemeral UDP port");

    const gsr::net::NetAddress srv_addr = gsr::net::NetAddress::loopback(server.bound_port());

    // Query A2S_INFO
    gsr::net::LanScanner scanner;
    expect(scanner.query_a2s_info(srv_addr, 0.0), "LanScanner sends standard A2S_INFO query");
    for (int i = 0; i < 15 && scanner.results().empty(); ++i) {
        server.tick(collision, static_cast<gsr::f64>(i) * 0.016, 0.016f);
        scanner.poll(static_cast<gsr::f64>(i) * 0.016 + 0.002);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(!scanner.results().empty() &&
               scanner.results()[0].hostname == "CI Loopback Arena" &&
               scanner.results()[0].is_goldsrc_a2s,
           "NetServer responds to standard GoldSrc/Source A2S_INFO server browser query");

    gsr::net::NetClient c1, c2;
    expect(c1.connect(srv_addr, "Freeman", 0.0) && c2.connect(srv_addr, "Shephard", 0.0),
           "Two UDP clients initiate connection handshake");

    gsr::f64 sim_t = 0.0;
    for (int tick = 0; tick < 20 && !(c1.is_connected() && c2.is_connected()); ++tick) {
        sim_t += 0.02;
        server.tick(collision, sim_t, 0.02f);
        c1.poll(sim_t);
        c2.poll(sim_t);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(c1.is_connected() && c2.is_connected(), "Both clients complete UDP handshake with server");
    expect(server.connected_player_count() == 2u, "Server tracks 2 connected players");

    // Exchange 35 delta snapshots while Client 1 runs forward and sends reliable chat
    c1.send_chat("Hello Black Mesa");
    bool got_chat = false;
    gsr::Vec3 c1_initial_pos{};
    bool captured_initial = false;

    for (int tick = 0; tick < 40; ++tick) {
        sim_t += 0.02;
        gsr::physics::MoveCommand mc1{};
        mc1.forward = (tick >= 5 && tick < 25) ? 1.0f : 0.0f;
        mc1.yaw = 0.0f;
        gsr::physics::MoveCommand mc2{};
        mc2.yaw = 0.0f;

        c1.send_user_cmd(mc1, static_cast<gsr::u8>(gsr::world::WeaponId::Magnum357), 0.02f, sim_t);
        c2.send_user_cmd(mc2, static_cast<gsr::u8>(gsr::world::WeaponId::Handgun9mm), 0.02f, sim_t);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        server.tick(collision, sim_t, 0.02f);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        c1.poll(sim_t);
        c2.poll(sim_t);

        if (!captured_initial && c1.local_player_state() != nullptr) {
            c1_initial_pos = c1.local_player_state()->origin_goldsrc;
            captured_initial = true;
        }
        for (const auto& ch : c2.take_chat_events()) {
            if (ch.sender_name == "Freeman" && ch.text == "Hello Black Mesa") {
                got_chat = true;
            }
        }
    }

    expect(c1.snapshots_received() >= 30u && c2.snapshots_received() >= 30u,
           "Clients exchange 30+ delta-compressed snapshots cleanly");
    expect(got_chat, "Reliable chat message replicates from Client 1 to Client 2");

    const auto c2_sees = c2.sample_remote_players(sim_t);
    expect(c2_sees.size() == 1u && c2_sees[0].name == "Freeman", "Client 2 interpolates Client 1 as remote player");
    const gsr::f32 moved_dist = std::hypot(
        c2_sees[0].origin_goldsrc.x - c1_initial_pos.x,
        c2_sees[0].origin_goldsrc.y - c1_initial_pos.y
    );
    expect(moved_dist > 20.0f, "Client 1 movement replicates to Client 2 over delta snapshots");

    // Aim Client 1 directly at Client 2 and fire lethal .357 Magnum shots to verify lag-comp hitscan & killfeed!
    bool got_kill = false;
    for (int shot = 0; shot < 8 && !got_kill; ++shot) {
        const auto c1_remotes = c1.sample_remote_players(sim_t);
        const auto* c1_self = c1.local_player_state();
        if (c1_remotes.empty() || !c1_self) break;
        const gsr::Vec3 eye1_y = gsr::physics::BspCollisionWorld::goldsrc_to_yup(
            {c1_self->origin_goldsrc.x, c1_self->origin_goldsrc.y, c1_self->origin_goldsrc.z + 28.0f}
        );
        const gsr::Vec3 target_y = c1_remotes[0].origin_yup;
        const gsr::f32 dx = target_y.x - eye1_y.x;
        const gsr::f32 dy = target_y.y - eye1_y.y;
        const gsr::f32 dz = target_y.z - eye1_y.z;
        const gsr::f32 yaw = std::atan2(dx, -dz);
        const gsr::f32 pitch = std::atan2(dy, std::hypot(dx, dz));

        // Alternate fire pulse + cooldown frames (Magnum fire_interval = 0.68s)
        for (int step = 0; step < 40; ++step) {
            sim_t += 0.02;
            gsr::physics::MoveCommand mc1{};
            mc1.yaw = yaw;
            mc1.pitch = pitch;
            mc1.fire = (step == 0);
            gsr::physics::MoveCommand mc2{};
            c1.send_user_cmd(mc1, static_cast<gsr::u8>(gsr::world::WeaponId::Magnum357), 0.02f, sim_t);
            c2.send_user_cmd(mc2, static_cast<gsr::u8>(gsr::world::WeaponId::Handgun9mm), 0.02f, sim_t);
            server.tick(collision, sim_t, 0.02f);
            c1.poll(sim_t);
            c2.poll(sim_t);
            for (const auto& kf : c2.take_kill_events()) {
                if (kf.killer_name == "Freeman" && kf.victim_name == "Shephard") {
                    got_kill = true;
                }
            }
            if (got_kill) break;
        }
    }
    expect(got_kill, "Server-authoritative hitscan gunfire frags remote player and broadcasts KillFeedEvent");

    // Clean disconnect
    c2.disconnect();
    for (int i = 0; i < 10; ++i) {
        sim_t += 0.02;
        server.tick(collision, sim_t, 0.02f);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(server.connected_player_count() == 1u, "Server cleanly removes disconnected client");
    c1.disconnect();
    server.stop();

    // 4. Listen-server Engine integration smoke test
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.load_default_testchamber = true;
    expect(engine.initialize(cfg) && engine.host_lan_server(0, 8, "Engine Listen Test"),
           "Engine boots listen server via host_lan_server");
    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 12; ++i) {
        engine.step_player(idle, 0.02f);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(engine.is_multiplayer_connected(), "Listen server auto-connects local Engine client");
    engine.set_scoreboard_visible(true);
    engine.tick_once();
    engine.shutdown();
}

void test_v0813_upgraded_multiplayer() {
    // 1. v0.8.14+ Friends & InviteCode codec roots
    {
        const auto parsed = gsr::net::NetAddress::parse("192.168.1.42:27015");
        expect(parsed.has_value(), "Parsed IPv4 address for InviteCode");
        const std::string code = gsr::net::encode_invite_code(parsed->ipv4_host, parsed->port, 0x0813u);
        expect(code.rfind("GSR-", 0) == 0, "InviteCode starts with GSR- prefix");
        gsr::net::NetAddress decoded{};
        gsr::u16 token = 0;
        expect(gsr::net::decode_invite_code(code, decoded, token), "InviteCode decodes validly");
        expect(decoded.ipv4_host == parsed->ipv4_host && decoded.port == parsed->port && token == 0x0813u,
                   "InviteCode round-trips IP, port, and token");

        // Corrupt a character -> parity check must fail
        std::string bad = code;
        bad.back() = (bad.back() == '0') ? '1' : '0';
        expect(!gsr::net::decode_invite_code(bad, decoded, token), "InviteCode rejects tampered parity");

        gsr::net::LocalFriendService fs("acc-1", "Gordon", "gordon");
        gsr::net::FriendProfile fp{"acc-2", "Barney", "barney", gsr::net::FriendPresence::Online, "", ""};
        expect(fs.add_friend(fp), "LocalFriendService adds friend");
        expect(fs.friends().size() == 1u, "LocalFriendService stores friend");
        gsr::net::LobbyInvite inv{};
        inv.invite_code = code;
        inv.map_name = "crossfire.bsp";
        expect(fs.send_invite("acc-2", inv), "LocalFriendService sends invite to known friend");
        expect(!fs.sent_invites().empty(), "LocalFriendService tracks sent invite");
        fs.receive_invite(inv);
        expect(!fs.pending_invites().empty(), "LocalFriendService tracks inbound pending invite");
        expect(fs.remove_friend("acc-2"), "LocalFriendService removes friend");
    }

    // 2. Upgraded NetServer & NetClient: Challenge-response, sv_password, TDM teams, anti-telefrag spawns, RCON, MapChange, NetGraph
    {
        gsr::physics::BspCollisionWorld empty_world{};
        gsr::net::NetServer srv;
        gsr::net::ServerConfig cfg{};
        cfg.port = 0; // ephemeral port
        cfg.max_players = 4;
        cfg.hostname = "GSR v0.8.13 TDM Test";
        cfg.map_name = "crossfire.bsp";
        cfg.game_mode = gsr::net::GameMode::TeamDeathmatch;
        cfg.frag_limit = 5;
        cfg.time_limit_seconds = 300.0f;
        cfg.friendly_fire = false;
        cfg.password = "lambda";
        cfg.rcon_password = "admin123";
        cfg.map_cycle = {"crossfire.bsp", "boot_camp.bsp"};

        auto sres = srv.start(cfg);
        expect(static_cast<bool>(sres), "v0.8.13 TDM NetServer starts on ephemeral port");
        srv.set_spawn_points({
            {{-128.0f, 68.0f, 0.0f}, 0.0f, gsr::net::TeamId::Red},
            {{ 128.0f, 68.0f, 0.0f}, 3.14f, gsr::net::TeamId::Blue},
        });
        const gsr::u16 port = srv.bound_port();
        const auto addr = gsr::net::NetAddress::loopback(port);

        // Wrong password must be rejected
        gsr::net::NetClient bad_cli;
        expect(static_cast<bool>(bad_cli.connect(addr, "Intruder", 1.0, "wrongpw")), "Bad client initiates handshake");
        for (int i = 0; i < 25; ++i) {
            const gsr::f64 t = 1.0 + i * 0.02;
            srv.tick(empty_world, t, 0.02f);
            bad_cli.poll(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(!bad_cli.is_connected(), "Wrong sv_password is rejected");

        // Two valid clients connect with challenge-response + correct password
        gsr::net::NetClient c1, c2;
        c1.set_interp_delay(0.06f);
        expect(static_cast<bool>(c1.connect(addr, "Freeman", 2.0, "lambda", "gordon")), "Client 1 connects");
        expect(static_cast<bool>(c2.connect(addr, "Shephard", 2.0, "lambda", "helmet")), "Client 2 connects");

        gsr::physics::MoveCommand idle{};
        for (int i = 0; i < 40; ++i) {
            const gsr::f64 t = 2.0 + i * 0.02;
            srv.tick(empty_world, t, 0.02f);
            c1.poll(t);
            c2.poll(t);
            if (c1.is_connected()) c1.send_user_cmd(idle, 1, 0.02f, t);
            if (c2.is_connected()) c2.send_user_cmd(idle, 1, 0.02f, t);
            if (c1.is_connected() && c2.is_connected() && c1.snapshots_received() >= 2u && c2.snapshots_received() >= 2u) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(c1.is_connected() && c2.is_connected(), "Both valid clients connected via challenge-response");
        expect(srv.connected_player_count() == 2u, "Server reports 2 connected players");
        expect(c1.match_state().game_mode == gsr::net::GameMode::TeamDeathmatch, "Client received TDM MatchNetState");
        expect(c1.net_graph_stats().interp_ms >= 59.0f && c1.net_graph_stats().interp_ms <= 61.0f,
                   "NetGraph reports configured cl_interp");

        // Verify TDM auto-balance assigned different teams
        const auto* p1 = c1.local_player_state();
        const auto* p2 = c2.local_player_state();
        expect(p1 != nullptr && p2 != nullptr, "Both clients have local player state");
        if (p1 && p2) {
            expect(p1->team != p2->team, "TDM auto-balances players onto opposite teams");
        }

        // Verify RCON status & MapChange broadcast
        c1.send_rcon("admin123", "status");
        srv.trigger_map_change("boot_camp.bsp");
        for (int i = 0; i < 25; ++i) {
            const gsr::f64 t = 2.6 + i * 0.02;
            srv.tick(empty_world, t, 0.02f);
            c1.poll(t);
            c2.poll(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto rcon_replies = c1.take_rcon_replies();
        expect(!rcon_replies.empty(), "Authenticated RCON returns status reply");
        const auto mc = c2.take_map_change_event();
        expect(mc.has_value() && mc->map_name == "boot_camp.bsp", "Client received MapChange broadcast");

        // Verify Spectator mode toggle
        c2.send_spectate(true);
        for (int i = 0; i < 30; ++i) {
            const gsr::f64 t = 3.0 + i * 0.02;
            c2.send_user_cmd(idle, 1, 0.02f, t);
            srv.tick(empty_world, t, 0.02f);
            c2.poll(t);
            if (const auto* sp2 = c2.local_player_state();
                sp2 && (sp2->flags & gsr::net::kStateSpectating) != 0u) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (const auto* sp2 = c2.local_player_state()) {
            expect((sp2->flags & gsr::net::kStateSpectating) != 0u, "Spectator flag replicated to client");
        }

        c1.disconnect();
        c2.disconnect();
        srv.stop();
    }
}

void test_v0814_universal_mod_and_cs_weapons() {
    // 1. liblist.gam parser & mod auto-detection
    {
        const std::string cs_liblist =
            "// Counter-Strike liblist.gam\n"
            "game \"Counter-Strike\"\n"
            "type \"multiplayer_only\"\n"
            "mpentity \"info_player_deathmatch\"\n"
            "gamedll \"dlls\\mp.dll\"\n"
            "gamedll_linux \"dlls/cs.so\"\n"
            "fallback_dir \"valve\"\n";
        const auto m = gsr::formats::parse_liblist_gam(cs_liblist, "cstrike");
        expect(m.kind == gsr::formats::ModKind::CounterStrike, "liblist.gam detects Counter-Strike");
        expect(m.game_title == "Counter-Strike", "liblist.gam reads game title");
        expect(m.fallback_dir == "valve", "liblist.gam reads fallback_dir");

        const auto ws = gsr::formats::parse_weapon_script(
            "weapon_ak47",
            "weapon 640 640hud1 0 0 170 45\nammo 640 640hud7 24 72 24 24\nzoom 640 ch_sniper 0 0 256 256\n"
        );
        expect(ws.classname == "weapon_ak47" && ws.has_zoom_sprite, "weapon_*.txt parses sprites & zoom");
    }

    // 2. find_mdl_sequence helper
    {
        gsr::formats::Mdl10Model mdl{};
        mdl.sequences.push_back({"idle1", 30.0f, 10, true, false, {}, {}});
        mdl.sequences.push_back({"reload_unsil", 30.0f, 30, false, false, {}, {{12, 5004, "weapons/m4a1_clipout.wav"}}});
        mdl.sequences.push_back({"shoot1", 30.0f, 12, false, false, {}, {}});
        expect(gsr::formats::find_mdl_sequence(mdl, {"reload_unsil", "reload"}) == 1, "find_mdl_sequence exact match");
        expect(gsr::formats::find_mdl_sequence(mdl, {"shoot"}) == 2, "find_mdl_sequence substring match");
        expect(mdl.sequences[1].events.size() == 1u && mdl.sequences[1].events[0].event == 5004,
               "MdlAnimEvent stores 5004 sound trigger");
    }

    // 3. Counter-Strike 1.6 catalog, ModArsenal (buy, silencer, burst, dual zoom, knife), & generic mod auto-discovery
    {
        const auto cs_cat = gsr::world::discover_mod_weapons(
            gsr::world::ModProfile::CounterStrike,
            {"models/v_ak47.mdl", "models/v_m4a1.mdl", "models/v_awp.mdl", "models/v_usp.mdl", "models/v_glock18.mdl", "models/v_knife.mdl", "models/v_customlaser.mdl"},
            {"weapon_ak47", "weapon_m4a1", "weapon_awp", "weapon_customlaser"},
            {"weapons/ak47-1.wav", "weapons/customlaser-1.wav"}
        );
        expect(cs_cat.size() >= 6u, "CS weapon discovery builds catalog + custom weapons");

        gsr::world::ModArsenal arsenal;
        arsenal.configure(gsr::world::ModProfile::CounterStrike, gsr::world::build_cstrike_weapon_catalog());
        arsenal.reset_loadout(2u); // CT -> Knife + USP
        expect(arsenal.active_def() != nullptr, "CT starts with active weapon");
        expect(arsenal.money() == 800, "CS starts with $800");

        // Buy AK-47 on T team
        arsenal.set_money(3100);
        expect(arsenal.buy_weapon("weapon_ak47", 1u), "T buys AK-47 for $2500");
        expect(arsenal.money() == 600, "Cash deducted to $600 after AK-47 buy");
        expect(arsenal.active_def()->classname == "weapon_ak47", "Purchased AK-47 auto-equipped");

        // Verify AWP dual zoom (90 -> 40 -> 15 -> 90)
        expect(arsenal.give_weapon("weapon_awp", true), "Equip AWP");
        gsr::world::ModFireEvent fev{};
        std::string aux;
        for (int i = 0; i < 30; ++i) { (void)arsenal.step(false, false, false, 0.0f, true, 0.02f, fev, aux); }
        (void)arsenal.step(false, false, true, 0.0f, true, 0.016f, fev, aux);
        expect(arsenal.zoom_fov() > 35.0f && arsenal.zoom_fov() < 45.0f, "AWP stage 1 zoom (~40 FOV)");
        for (int i = 0; i < 20; ++i) { (void)arsenal.step(false, false, false, 0.0f, true, 0.02f, fev, aux); }
        (void)arsenal.step(false, false, true, 0.0f, true, 0.02f, fev, aux);
        expect(arsenal.zoom_fov() > 10.0f && arsenal.zoom_fov() < 20.0f, "AWP stage 2 zoom (~15 FOV)");

        // Verify USP silencer toggle
        expect(arsenal.give_weapon("weapon_usp", true), "Equip USP");
        expect(!arsenal.is_silenced(), "USP starts unsilenced");
        for (int i = 0; i < 20; ++i) { (void)arsenal.step(false, false, false, 0.0f, true, 0.02f, fev, aux); }
        (void)arsenal.step(false, false, true, 0.0f, true, 0.016f, fev, aux);
        for (int i = 0; i < 120; ++i) {
            (void)arsenal.step(false, false, false, 0.0f, true, 0.02f, fev, aux);
        }
        expect(arsenal.is_silenced(), "USP silencer attached after animation");

        // Verify Generic GoldSrc mod auto-discovery
        const auto gen_cat = gsr::world::discover_mod_weapons(
            gsr::world::ModProfile::GenericGoldSrc,
            {"models/v_wrench.mdl", "models/v_m249.mdl"},
            {"weapon_wrench", "weapon_m249"},
            {"weapons/m249_fire1.wav"}
        );
        expect(gen_cat.size() == 2u, "Generic GoldSrc mod discovers 2 weapons from v_*.mdl");
    }

    // 4. CS Round Manager (Freeze -> Live -> BombPlanted -> Defuse -> CT Win)
    {
        gsr::world::CsRoundManager rm;
        expect(rm.is_freeze_time(), "CS round starts in FreezeTime");
        (void)rm.step(3.5f, true, true);
        expect(rm.is_live(), "CS round transitions to Live after FreezeTime");
        expect(rm.plant_bomb(), "C4 bomb plants during Live round");
        expect(rm.is_bomb_planted(), "CS round enters BombPlanted phase");
        expect(rm.defuse_bomb(), "CT defuses C4 bomb");
        expect(rm.is_round_end() && rm.state().ct_score == 1, "Defusal awards round to CT");
    }
}

void test_v0815_original_hl1_and_cs_ui() {
    using namespace gsr;

    // 1. VGUI2 ClientScheme.res parsing for both HL1 and CS 1.6
    const auto hl_scheme = formats::default_vgui_scheme(false);
    const auto cs_scheme = formats::parse_client_scheme_res(
        "Scheme { Colors { \"ControlBG\" \"76 88 68 255\" \"BorderBright\" \"136 145 128 255\" } }",
        true
    );
    expect(!hl_scheme.is_cstrike, "v0.8.15 UI: !hl_scheme.is_cstrike");
    expect(cs_scheme.is_cstrike, "v0.8.15 UI: cs_scheme.is_cstrike");
    expect(cs_scheme.window_bg.g > cs_scheme.window_bg.r, "v0.8.15 UI: cs_scheme.window_bg.g > cs_scheme.window_bg.r"); // Olive green dominant

    // 2. GameMenu.res Valve KeyValues parsing & localization
    const std::string gm_res = R"(
        "GameMenu"
        {
            "1" { "label" "#GameUI_GameMenu_ResumeGame" "command" "ResumeGame" "OnlyInGame" "1" }
            "2" { "label" "#GameUI_GameMenu_NewGame" "command" "OpenNewGameDialog" }
            "3" { "label" "#GameUI_GameMenu_FindServers" "command" "OpenServerBrowser" }
            "4" { "label" "#GameUI_GameMenu_Options" "command" "OpenOptionsDialog" }
            "5" { "label" "#GameUI_GameMenu_Quit" "command" "Quit" }
        }
    )";
    const auto gm = formats::parse_game_menu_res(gm_res);
    expect(gm.size() == 5u, "v0.8.15 UI: gm.size() == 5u");
    if (gm.size() == 5u) {
        expect(gm[0].label == "Resume Game", "v0.8.15 UI: gm[0].label == 'Resume Game'");
        expect(gm[0].only_in_game, "v0.8.15 UI: gm[0].only_in_game");
        expect(gm[2].label == "Find Servers", "v0.8.15 UI: gm[2].label == 'Find Servers'");
        expect(gm[4].command == "Quit", "v0.8.15 UI: gm[4].command == 'Quit'");
    }

    // 3. BackgroundLayout.txt + synthetic 2x2 TGA stitching
    auto make_tga = [](u16 w, u16 h, u8 r, u8 g, u8 b) {
        std::vector<u8> out(18u + static_cast<std::size_t>(w) * h * 4u, 0u);
        out[2] = 2u; // Uncompressed TrueColor
        out[12] = static_cast<u8>(w & 0xFFu);
        out[13] = static_cast<u8>((w >> 8) & 0xFFu);
        out[14] = static_cast<u8>(h & 0xFFu);
        out[15] = static_cast<u8>((h >> 8) & 0xFFu);
        out[16] = 32u;
        out[17] = 0x20u; // top-left origin
        for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
            out[18u + i * 4u + 0] = b;
            out[18u + i * 4u + 1] = g;
            out[18u + i * 4u + 2] = r;
            out[18u + i * 4u + 3] = 255u;
        }
        return out;
    };
    const auto tiles = formats::parse_background_layout(
        "resolution 800 600\n"
        "resource/background/800_1_a_loading.tga scaled 0 0\n"
        "resource/background/800_1_b_loading.tga scaled 4 0\n"
    );
    expect(tiles.size() == 2u, "v0.8.15 UI: tiles.size() == 2u");
    const auto tile_a = make_tga(4, 4, 200, 120, 40);
    const auto tile_b = make_tga(4, 4, 40, 160, 220);
    auto stitched = formats::stitch_background_tiles(tiles, [&](std::string_view p) {
        return (p.find("_a_") != std::string_view::npos) ? tile_a : tile_b;
    });
    expect(stitched.ok(), "v0.8.15 UI: stitched.ok()");
    if (stitched.ok()) {
        expect(stitched.value().width == 8u, "v0.8.15 UI: stitched.value().width == 8u");
        expect(stitched.value().height == 4u, "v0.8.15 UI: stitched.value().height == 4u");
    }

    // 4. sprites/hud.txt + synthetic SPR2 atlas builder
    auto make_spr2 = [](u32 w, u32 h) {
        std::vector<u8> b;
        auto push_i32 = [&](i32 v) {
            for (int i = 0; i < 4; ++i) b.push_back(static_cast<u8>((static_cast<u32>(v) >> (i * 8)) & 0xFFu));
        };
        auto push_u16 = [&](u16 v) {
            b.push_back(static_cast<u8>(v & 0xFFu));
            b.push_back(static_cast<u8>((v >> 8) & 0xFFu));
        };
        push_i32(static_cast<i32>(formats::kSprMagicIdsp));
        push_i32(2); // version
        push_i32(0); // type
        push_i32(1); // tex_format = Additive
        push_i32(0); // bounding_radius (float bits)
        push_i32(static_cast<i32>(w));
        push_i32(static_cast<i32>(h));
        push_i32(1); // num_frames
        push_i32(0); // beam_length
        push_i32(0); // sync_type
        push_u16(256u); // palette colors
        for (u32 i = 0; i < 256u; ++i) {
            b.push_back(static_cast<u8>(i));
            b.push_back(static_cast<u8>(i));
            b.push_back(static_cast<u8>(i));
        }
        push_i32(0); // single frame group
        push_i32(0); push_i32(0); // origin
        push_i32(static_cast<i32>(w));
        push_i32(static_cast<i32>(h));
        for (u32 i = 0; i < w * h; ++i) b.push_back(220u);
        return b;
    };
    const auto hud_defs = formats::parse_hud_sprite_defs(
        "2\n"
        "number_0 640 640hud7 0 0 16 16\n"
        "cross 640 640hud7 16 0 16 16\n"
    );
    expect(hud_defs.size() == 2u, "v0.8.15 UI: hud_defs.size() == 2u");
    const auto spr_bytes = make_spr2(32, 16);
    auto spr_atlas = formats::build_hud_sprite_atlas(hud_defs, [&](std::string_view) { return spr_bytes; });
    expect(spr_atlas.ok(), "v0.8.15 UI: spr_atlas.ok()");
    if (spr_atlas.ok()) {
        expect(spr_atlas.value().find("number_0") != nullptr, "v0.8.15 UI: spr_atlas.value().find('number_0') != nullptr");
        expect(spr_atlas.value().find("cross") != nullptr, "v0.8.15 UI: spr_atlas.value().find('cross') != nullptr");
    }

    // 5. End-to-end Engine + HudRenderer multi-texture batch verification
    runtime::Engine engine;
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.load_default_testchamber = true;
    expect(engine.initialize(cfg).ok(), "v0.8.15 UI: engine.initialize(cfg).ok()");

    const std::string liblist = "game \"Counter-Strike\"\ngamedir \"cstrike\"\n";
    engine.register_external_asset("liblist.gam", std::vector<u8>(liblist.begin(), liblist.end()));
    engine.register_external_asset("resource/gamemenu.res", std::vector<u8>(gm_res.begin(), gm_res.end()));
    const std::string bg_txt = "resolution 800 600\nresource/background/800_1_a_loading.tga scaled 0 0\n";
    engine.register_external_asset("resource/backgroundlayout.txt", std::vector<u8>(bg_txt.begin(), bg_txt.end()));
    engine.register_external_asset("resource/background/800_1_a_loading.tga", tile_a);
    const std::string htxt = "2\nnumber_0 640 640hud7 0 0 16 16\ncross 640 640hud7 16 0 16 16\n";
    engine.register_external_asset("sprites/hud.txt", std::vector<u8>(htxt.begin(), htxt.end()));
    engine.register_external_asset("sprites/640hud7.spr", spr_bytes);
    engine.refresh_mod_from_assets();

    expect(engine.vgui_scheme().is_cstrike, "v0.8.15 UI: engine.vgui_scheme().is_cstrike");
    expect(engine.hud().has_background_texture(), "v0.8.15 UI: engine.hud().has_background_texture()");
    expect(engine.hud().has_hud_sprites(), "v0.8.15 UI: engine.hud().has_hud_sprites()");
    expect(engine.game_menu_entries().size() == 5u, "v0.8.15 UI: engine.game_menu_entries().size() == 5u");

    // Verify categorized CS 1.6 Buy Menu (B -> 4 Rifles -> 1) + Team Select (M -> 1 Terrorist)
    engine.mod_arsenal().set_money(16000);
    engine.toggle_buy_menu();
    expect(engine.is_buy_menu_open(), "v0.8.15 UI: engine.is_buy_menu_open()");
    expect(engine.buy_menu_select_number(4), "v0.8.15 UI: engine.buy_menu_select_number(4)"); // Rifles category
    expect(engine.buy_menu_select_number(1), "v0.8.15 UI: engine.buy_menu_select_number(1)"); // Buy first rifle
    expect(!engine.is_buy_menu_open(), "v0.8.15 UI: !engine.is_buy_menu_open()");

    engine.toggle_team_menu();
    expect(engine.is_team_menu_open(), "v0.8.15 UI: engine.is_team_menu_open()");
    engine.team_menu_select(1); // Switch to Terrorist
    expect(!engine.is_team_menu_open(), "v0.8.15 UI: !engine.is_team_menu_open()");

    // Verify multi-texture HudRenderer batches include Background + HudSprites + Font
    rhi::FrameInput fi{};
    ui::MainMenuState mm{};
    mm.visible = true;
    mm.in_game = false;
    mm.is_cstrike = true;
    mm.items = {"New Game", "Options", "Quit"};
    engine.set_main_menu_state(mm);
    expect(engine.render_frame(fi), "v0.8.15 UI: engine.render_frame(fi)");
    bool saw_bg = false;
    for (const auto& b : engine.hud().batches()) {
        if (b.texture == ui::HudTexSlot::Background) saw_bg = true;
    }
    expect(saw_bg, "v0.8.15 UI: saw_bg");
    engine.shutdown();
}

void test_v0816_core_engine_upgrades() {
    using namespace gsr;

    // Helper: synthesize a valid 16-bit mono PCM WAV in memory
    auto make_wav = [](u32 sample_count = 64) {
        std::vector<u8> wav(44u + sample_count * 2u, 0u);
        auto w32 = [&](std::size_t off, u32 v) {
            wav[off + 0] = static_cast<u8>(v & 0xFFu);
            wav[off + 1] = static_cast<u8>((v >> 8) & 0xFFu);
            wav[off + 2] = static_cast<u8>((v >> 16) & 0xFFu);
            wav[off + 3] = static_cast<u8>((v >> 24) & 0xFFu);
        };
        auto w16 = [&](std::size_t off, u16 v) {
            wav[off + 0] = static_cast<u8>(v & 0xFFu);
            wav[off + 1] = static_cast<u8>((v >> 8) & 0xFFu);
        };
        std::memcpy(wav.data() + 0, "RIFF", 4);
        w32(4, 36u + sample_count * 2u);
        std::memcpy(wav.data() + 8, "WAVEfmt ", 8);
        w32(16, 16u);
        w16(20, 1u);   // PCM
        w16(22, 1u);   // Mono
        w32(24, 22050u);
        w32(28, 44100u);
        w16(32, 2u);
        w16(34, 16u);
        std::memcpy(wav.data() + 36, "data", 4);
        w32(40, sample_count * 2u);
        for (u32 i = 0; i < sample_count; ++i) {
            w16(44u + i * 2u, static_cast<u16>((i & 1u) ? 4000 : 0));
        }
        return wav;
    };

    // 1. CS 1.6 per-weapon max_speed, zoomed sniper speed, drop_active, and select_last_weapon
    {
        world::ModArsenal arsenal;
        arsenal.configure(world::ModProfile::CounterStrike, world::build_cstrike_weapon_catalog());
        arsenal.reset_loadout(2u); // CT: Knife + USP

        auto check_speed = [&](std::string_view cls, f32 expected) {
            expect(arsenal.give_weapon(cls, true), (std::string("v0.8.16: give ") + std::string(cls)).c_str());
            expect(std::abs(arsenal.active_max_speed() - expected) < 0.5f,
                   (std::string("v0.8.16: max_speed for ") + std::string(cls)).c_str());
        };
        check_speed("weapon_knife", 250.0f);
        check_speed("weapon_usp", 250.0f);
        check_speed("weapon_scout", 260.0f);
        check_speed("weapon_m4a1", 230.0f);
        check_speed("weapon_mp5navy", 230.0f);
        check_speed("weapon_ak47", 221.0f);
        check_speed("weapon_awp", 210.0f);
        check_speed("weapon_m249", 220.0f);

        // Zoomed sniper speed = 150
        expect(arsenal.give_weapon("weapon_awp", true), "v0.8.16: equip AWP for zoom speed");
        world::ModFireEvent fev{};
        std::string aux;
        for (int i = 0; i < 30; ++i) { (void)arsenal.step(false, false, false, 0.0f, true, 0.02f, fev, aux); }
        (void)arsenal.step(false, false, true, 0.0f, true, 0.016f, fev, aux);
        expect(std::abs(arsenal.active_max_speed() - 150.0f) < 0.5f, "v0.8.16: zoomed AWP max_speed == 150");

        // lastinv + drop_active
        expect(arsenal.give_weapon("weapon_usp", true), "v0.8.16: switch to USP");
        expect(arsenal.select_last_weapon(), "v0.8.16: select_last_weapon switches back to AWP");
        expect(arsenal.active_def() != nullptr && arsenal.active_def()->classname == "weapon_awp", "v0.8.16: active is AWP");
        expect(arsenal.drop_active(), "v0.8.16: drop AWP succeeds");
        expect(arsenal.active_def() != nullptr && arsenal.active_def()->classname != "weapon_awp", "v0.8.16: AWP dropped");
        expect(arsenal.select_slot(3u), "v0.8.16: select knife");
        expect(!arsenal.drop_active(), "v0.8.16: cannot drop knife");
    }

    // 2. CsRoundManager economy ($3250 win, $1400..$3400 loss streak) & configurable timers
    {
        world::CsRoundManager rm;
        rm.set_freeze_time(2.0f);
        rm.set_round_time(60.0f);
        rm.set_c4_timer(35.0f);
        rm.reset();
        expect(rm.is_freeze_time(), "v0.8.16: starts in freeze time");
        expect(rm.step(2.1f, true, true) && rm.last_event().freeze_ended && rm.is_live(),
               "v0.8.16: freeze_ended transition to Live");

        // T loses 5 consecutive rounds -> loss bonus escalates $1400, $1900, $2400, $2900, $3400
        const int expected_loss[5] = {1400, 1900, 2400, 2900, 3400};
        for (int r = 0; r < 5; ++r) {
            expect(rm.step(0.1f, true, false), "v0.8.16: round ends when T eliminated");
            expect(rm.last_event().round_ended && rm.last_event().ct_won, "v0.8.16: CT won event");
            expect(rm.last_event().ct_money_award == 3250, "v0.8.16: winner gets $3250");
            expect(rm.last_event().t_money_award == expected_loss[r], "v0.8.16: loser gets CS 1.6 streak bonus");
            expect(rm.step(5.0f, true, false) && rm.last_event().new_round_started && rm.is_freeze_time(),
                   "v0.8.16: new_round_started after RoundEnd");
            (void)rm.step(2.1f, true, true); // enter Live
        }
    }

    // 3. PlayerMove CS 1.6 movement: frozen, silent walk (Shift), weapon speed cap
    {
        runtime::Engine tmp_eng;
        runtime::EngineConfig tmp_cfg{};
        tmp_cfg.graphics_backend = rhi::BackendType::Null;
        tmp_cfg.enable_audio = false;
        expect(tmp_eng.initialize(tmp_cfg).ok(), "v0.8.16: init engine for CS movement test");
        expect(tmp_eng.load_bundled_testchamber().ok(), "v0.8.16: load testchamber for CS movement test");
        const auto& world = tmp_eng.collision();

        physics::PlayerMove pm;
        pm.spawn_at_yup(tmp_eng.loaded_world_info().spawn_position, 0.0f);
        physics::PlayerMoveParams mp{};
        mp.cs_movement = true;
        mp.frozen = true;
        mp.weapon_max_speed = 210.0f;
        pm.set_params(mp);

        physics::MoveCommand cmd{};
        cmd.forward = 1.0f;
        cmd.jump = true;
        for (int i = 0; i < 20; ++i) pm.step(world, cmd, 0.016f);
        expect(pm.horizontal_speed_ups() < 0.1f, "v0.8.16: frozen player has zero horizontal speed");

        // Unfreeze and test Shift silent walk (no footsteps, speed capped at 210 * 0.52 = 109.2)
        mp.frozen = false;
        pm.set_params(mp);
        cmd.jump = false;
        cmd.sprint = true;
        bool any_footstep = false;
        for (int i = 0; i < 60; ++i) {
            pm.step(world, cmd, 0.016f);
            if (pm.last_events().footstep) any_footstep = true;
        }
        expect(!any_footstep, "v0.8.16: CS Shift silent walk suppresses footsteps");
        expect(pm.horizontal_speed_ups() <= 115.0f && pm.horizontal_speed_ups() >= 80.0f,
               "v0.8.16: CS Shift silent walk caps speed at ~52% weapon speed");
    }

    // 4. Engine: play_sound_auto fallbacks, auto-exec server.cfg, CS 0 armor, commands/CVars
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = true;
        expect(engine.initialize(cfg).ok(), "v0.8.16: engine init");

        // Register CS liblist.gam + server.cfg + fallback WAVs
        const std::string liblist = "game \"Counter-Strike\"\ngamedir \"cstrike\"\n";
        engine.register_external_asset("liblist.gam", {liblist.begin(), liblist.end()});
        const std::string srv_cfg = "mp_startmoney 2400\nmp_freezetime 2\nsv_gravity 750\n";
        engine.register_external_asset("server.cfg", {srv_cfg.begin(), srv_cfg.end()});
        engine.register_external_asset("sound/weapons/usp1.wav", make_wav());
        engine.register_external_asset("sound/weapons/m4a1-1.wav", make_wav());
        engine.register_external_asset("sound/weapons/ak47-2.wav", make_wav());

        engine.refresh_mod_from_assets();
        expect(engine.player_armor() == 0, "v0.8.16: CS spawns with 0 armor");
        expect(engine.mod_arsenal().money() == 2400, "v0.8.16: server.cfg mp_startmoney applied");
        expect(std::abs(engine.console().get_float("sv_gravity", 800.0f) - 750.0f) < 0.5f,
               "v0.8.16: server.cfg sv_gravity applied");

        // Smart WAV fallbacks via play_sound_auto / ensure_sound_loaded
        expect(engine.ensure_sound_loaded("sound\\Weapons\\USP_UNSIL-1.WAV"),
               "v0.8.16: usp_unsil-1.wav falls back to usp1.wav");
        expect(engine.ensure_sound_loaded("weapons/m4a1_unsil-1.wav"),
               "v0.8.16: m4a1_unsil-1.wav falls back to m4a1-1.wav");
        expect(engine.ensure_sound_loaded("weapons/ak47-1.wav"),
               "v0.8.16: ak47-1.wav falls back to ak47-2.wav");
        expect(engine.play_sound_auto({"weapons/usp_unsil-1.wav", {}, false, 0.8f, 1.0f}) != 0u,
               "v0.8.16: play_sound_auto plays auto-loaded fallback clip");

        // impulse 101 in CS requires sv_cheats 1
        engine.execute_command("impulse 101");
        expect(engine.mod_arsenal().money() == 2400, "v0.8.16: impulse 101 blocked when sv_cheats 0");
        engine.execute_command("sv_cheats 1; impulse 101");
        expect(engine.mod_arsenal().money() == 16000, "v0.8.16: impulse 101 grants $16000 when sv_cheats 1");

        // alias, bind, autobuy, drop, lastinv, kill, and CVars
        engine.execute_command("alias eco_buy \"buy deagle; buy vest\"");
        engine.execute_command("eco_buy");
        expect(engine.player_armor() == 100, "v0.8.16: alias executed buy vest");
        engine.execute_command("bind g drop");
        engine.execute_command("autobuy");
        expect(engine.drop_active_weapon(), "v0.8.16: Engine::drop_active_weapon drops primary");
        expect(engine.console().find_cvar("mp_c4timer") != nullptr, "v0.8.16: mp_c4timer registered");
        expect(engine.console().find_cvar("cl_crosshair_color") != nullptr, "v0.8.16: cl_crosshair_color registered");
        expect(engine.console().find_cvar("hud_fastswitch") != nullptr, "v0.8.16: hud_fastswitch registered");

        // Load testchamber in CS mode and verify death -> round end -> spawn reset
        expect(engine.load_bundled_testchamber().ok(), "v0.8.16: load testchamber in CS mode");
        expect(engine.player_armor() == 0, "v0.8.16: CS map load initializes armor to 0");
        physics::MoveCommand idle{};
        for (int i = 0; i < 60; ++i) engine.step_player(idle, 0.05f); // finish 2s freeze time -> Live
        expect(engine.cs_round().is_live(), "v0.8.16: CS round is Live");
        const int money_before_death = engine.mod_arsenal().money();
        engine.execute_command("kill");
        expect(engine.is_player_dead(), "v0.8.16: kill command kills player");
        // Advance past RoundEnd (4s) -> new round starts & resets spawn/health/alive!
        for (int i = 0; i < 120; ++i) engine.step_player(idle, 0.05f);
        expect(!engine.is_player_dead() && engine.player_health() == 100,
               "v0.8.16: new CS round resets dead player to alive 100 HP");
        expect(engine.mod_arsenal().money() == std::min(16000, money_before_death + 1400),
               "v0.8.16: round loss awards $1400");

        engine.shutdown();
    }
}

void test_v0817_bots_objectives_and_voice() {
    // 1. CsMatchSystem: BSP Objectives, C4 Plant/Defuse, Hostages, Dropped Weapons, Grenades & Offline Bots
    {
        gsr::world::CsMatchSystem match;
        gsr::formats::BspWorldMesh bsp{};
        auto add_sm = [&](gsr::u32 idx, gsr::Vec3 mn, gsr::Vec3 mx) {
            gsr::formats::BspSubmodelSpan sm{};
            sm.model_index = idx;
            sm.mins_goldsrc = mn;
            sm.maxs_goldsrc = mx;
            bsp.submodels.push_back(sm);
        };
        add_sm(1u, { 200.0f,  200.0f,   0.0f}, { 400.0f,  400.0f, 128.0f}); // *1 bomb site A
        add_sm(2u, {-400.0f, -400.0f,   0.0f}, {-200.0f, -200.0f, 128.0f}); // *2 CT buyzone
        add_sm(3u, {-400.0f,  200.0f,   0.0f}, {-200.0f,  400.0f, 128.0f}); // *3 rescue zone

        std::vector<gsr::formats::BspEntityData> ents;
        {
            gsr::formats::BspEntityData e{};
            e.classname = "func_bomb_target";
            e.kv["model"] = "*1";
            ents.push_back(e);
        }
        {
            gsr::formats::BspEntityData e{};
            e.classname = "func_buyzone";
            e.kv["model"] = "*2";
            e.kv["team"] = "2";
            ents.push_back(e);
        }
        {
            gsr::formats::BspEntityData e{};
            e.classname = "func_hostage_rescue";
            e.kv["model"] = "*3";
            ents.push_back(e);
        }
        {
            gsr::formats::BspEntityData e{};
            e.classname = "hostage_entity";
            e.kv["origin"] = "0 0 36";
            ents.push_back(e);
        }
        {
            gsr::formats::BspEntityData e{};
            e.classname = "info_player_start";
            e.kv["origin"] = "-300 -300 36";
            ents.push_back(e);
        }
        {
            gsr::formats::BspEntityData e{};
            e.classname = "info_player_deathmatch";
            e.kv["origin"] = "300 -300 36";
            ents.push_back(e);
        }

        match.load_from_bsp_entities(ents, bsp);
        expect(match.has_bomb_sites(), "v0.8.17: parsed func_bomb_target from BSP entities");
        expect(match.has_hostages() && match.hostages().size() == 1u, "v0.8.17: parsed hostage_entity from BSP entities");
        expect(match.is_in_bomb_site({300.0f, 300.0f, 36.0f}), "v0.8.17: bomb site volume detection works");
        expect(match.is_in_buyzone({-300.0f, -300.0f, 36.0f}, gsr::world::kCsTeamCT), "v0.8.17: CT buyzone detection works");
        expect(!match.is_in_buyzone({300.0f, 300.0f, 36.0f}, gsr::world::kCsTeamCT), "v0.8.17: outside buyzone returns false");

        // C4 Plant (3.2s) & Defuse with Kit (5.0s)
        match.set_c4_timer_duration(45.0f);
        match.reset_bomb_state(true);
        expect(match.player_has_c4(), "v0.8.17: Terrorist receives C4");
        gsr::world::CsMatchEvents ev{};
        bool planted = false;
        for (int i = 0; i < 40; ++i) {
            ev.clear();
            match.step_player_c4({300.0f, 300.0f, 36.0f}, gsr::world::kCsTeamT, true, false, false, 0.1f, ev);
            if (ev.bomb_planted) { planted = true; break; }
        }
        expect(planted && match.c4_planted(), "v0.8.17: C4 plants after 3.2s inside bomb site");

        bool defused = false;
        for (int i = 0; i < 60; ++i) {
            ev.clear();
            match.step_player_c4({300.0f, 300.0f, 36.0f}, gsr::world::kCsTeamCT, false, true, true, 0.1f, ev);
            if (ev.bomb_defused) { defused = true; break; }
        }
        expect(defused && !match.c4_planted(), "v0.8.17: CT defuses planted C4 with kit in 5.0s");

        // Hostage Use -> Follow -> Rescue Zone
        gsr::physics::BspCollisionWorld empty_col;
        ev.clear();
        expect(match.try_use_hostage({24.0f, 0.0f, 36.0f}, gsr::world::kCsTeamCT, ev), "v0.8.17: CT uses hostage with E");
        bool all_rescued = false;
        int total_reward = 0;
        for (int i = 0; i < 120; ++i) {
            ev.clear();
            match.step_hostages({-300.0f, 300.0f, 36.0f}, empty_col, 0.1f, ev);
            total_reward += ev.hostage_rescued_reward;
            if (ev.all_hostages_rescued) { all_rescued = true; break; }
        }
        expect(all_rescued && total_reward >= 1000, "v0.8.17: Hostage follows CT into rescue zone and awards $1000");

        // Dropped Weapon & Pickup
        match.drop_weapon("weapon_ak47", "AK-47", "models/w_ak47.mdl", {0.0f, 0.0f, 16.0f}, 30, 90, false, 0.0f);
        expect(match.dropped_weapons().size() == 1u, "v0.8.17: drop_weapon spawns world pickup");
        ev.clear();
        const auto picked = match.try_pickup_weapons({4.0f, 0.0f, 20.0f}, gsr::world::kCsTeamCT, false, true, 0.1f, ev);
        expect(picked.size() == 1u && picked[0].classname == "weapon_ak47", "v0.8.17: walking over dropped primary picks it up");

        // Smoke Grenade LOS blocking
        match.throw_grenade(gsr::world::CsGrenade::Kind::Smoke, {0.0f, 0.0f, 40.0f}, {1.0f, 0.0f, 0.0f}, gsr::world::kCsTeamCT, -1);
        for (int i = 0; i < 30; ++i) {
            ev.clear();
            match.step_grenades(empty_col, {-200.0f, 0.0f, 40.0f}, {1.0f, 0.0f, 0.0f}, 0.1f, ev);
        }
        expect(!match.grenades().empty() && match.grenades()[0].detonated, "v0.8.17: Smoke grenade deploys smoke cloud");
        const gsr::Vec3 sp = match.grenades()[0].pos_g;
        expect(match.is_line_blocked_by_smoke({sp.x - 200.0f, sp.y, sp.z}, {sp.x + 200.0f, sp.y, sp.z}),
               "v0.8.17: Deployed smoke blocks bot line of sight");

        // Offline CS Bots: quota, difficulty, combat raycast, damage & killfeed
        match.set_bot_difficulty(2);
        match.set_bot_quota(6, gsr::world::kCsTeamCT);
        expect(match.bots().size() == 6u, "v0.8.17: bot_quota spawns 6 balanced CS bots");
        expect(match.alive_t_bots() > 0 && match.alive_ct_bots() > 0, "v0.8.17: bots split across CT and T teams");

        // Find a T bot and eliminate it via raycast + damage_bot
        gsr::i32 target_t_id = -1;
        gsr::Vec3 target_t_pos{};
        for (const auto& b : match.bots()) {
            if (b.team == gsr::world::kCsTeamT && b.alive) {
                target_t_id = b.id;
                target_t_pos = b.pos_g;
                break;
            }
        }
        expect(target_t_id > 0, "v0.8.17: found living Terrorist bot");
        const auto rh = match.raycast_hit_bot_or_hostage(
            {target_t_pos.x - 100.0f, target_t_pos.y, target_t_pos.z + 24.0f},
            {target_t_pos.x + 100.0f, target_t_pos.y, target_t_pos.z + 24.0f},
            gsr::world::kCsTeamCT,
            false
        );
        expect(rh.hit && !rh.is_hostage && rh.target_id > 0, "v0.8.17: hitscan raycast hits enemy bot");
        ev.clear();
        const bool bot_killed = match.damage_bot(rh.target_id, 250.0f, rh.headshot, "Player", "M4A1", ev);
        expect(bot_killed && !ev.kill_feed.empty(), "v0.8.17: lethal bot damage emits killfeed entry");
        expect(match.kick_bots("all") == 6, "v0.8.17: bot_kick removes all offline bots");
    }

    // 2. Multiplayer Voice Chat: IMA-ADPCM 4:1 Codec + UDP Loopback Relay + AudioEngine Voice Mixer
    {
        std::vector<gsr::i16> sine_pcm(gsr::net::kVoiceFrameSamples);
        for (std::size_t i = 0; i < sine_pcm.size(); ++i) {
            const double ph = 2.0 * 3.14159265358979323846 * 440.0 * static_cast<double>(i) / 16000.0;
            sine_pcm[i] = static_cast<gsr::i16>(std::sin(ph) * 14000.0);
        }
        gsr::net::VoiceCodecState enc_state{};
        const auto encoded = gsr::net::encode_voice_adpcm(sine_pcm, enc_state);
        expect(encoded.size() == 3u + sine_pcm.size() / 2u, "v0.8.17: IMA-ADPCM encodes 320 samples to 163 bytes (~4:1)");
        const auto decoded = gsr::net::decode_voice_adpcm(encoded);
        expect(decoded.size() == sine_pcm.size(), "v0.8.17: IMA-ADPCM decodes exact sample count");

        gsr::physics::BspCollisionWorld empty_world;
        gsr::net::NetServer srv;
        gsr::net::ServerConfig cfg{};
        cfg.port = 0;
        cfg.max_players = 4;
        cfg.hostname = "VoiceTest";
        cfg.map_name = "de_dust2.bsp";
        cfg.voice_enabled = true;
        cfg.alltalk = true;
        expect(static_cast<bool>(srv.start(cfg)), "v0.8.17: Voice NetServer starts");
        const auto addr = gsr::net::NetAddress::loopback(srv.bound_port());

        gsr::net::NetClient c1, c2;
        expect(static_cast<bool>(c1.connect(addr, "Speaker", 1.0)), "v0.8.17: Voice client 1 connects");
        expect(static_cast<bool>(c2.connect(addr, "Listener", 1.0)), "v0.8.17: Voice client 2 connects");
        for (int i = 0; i < 60 && !(c1.is_connected() && c2.is_connected()); ++i) {
            const gsr::f64 t = 1.0 + i * 0.02;
            srv.tick(empty_world, t, 0.02f);
            c1.poll(t);
            c2.poll(t);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(c1.is_connected() && c2.is_connected(), "v0.8.17: Voice clients connected");

        c1.send_voice_pcm(sine_pcm);
        decltype(c2.consume_voice_packets()) vpkts;
        for (int i = 0; i < 60; ++i) {
            const gsr::f64 t = 2.0 + i * 0.02;
            srv.tick(empty_world, t, 0.02f);
            c1.poll(t);
            c2.poll(t);
            auto batch = c2.consume_voice_packets();
            if (!batch.empty()) {
                vpkts = std::move(batch);
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        expect(!vpkts.empty() && vpkts[0].pcm_16k.size() == sine_pcm.size(),
               "v0.8.17: Listener client received relayed ADPCM voice packet");
        const auto speakers = c2.active_voice_speakers();
        expect(!speakers.empty() && speakers[0] == "Speaker",
               "v0.8.17: Active voice speakers list tracks talking player name");

        // AudioEngine voice playback mixer
        if (!vpkts.empty()) {
            gsr::audio::AudioEngine audio;
            audio.set_voice_scale(1.0f);
            audio.push_voice_pcm(vpkts[0].pcm_16k);
            std::vector<gsr::f32> mix_buf(512u * 2u, 0.0f);
            audio.mix_stereo_f32(mix_buf.data(), 512u);
            gsr::f32 peak = 0.0f;
            for (gsr::f32 sample : mix_buf) {
                peak = std::max(peak, std::abs(sample));
            }
            expect(peak > 0.05f, "v0.8.17: AudioEngine mixes resampled voice PCM into stereo output");
        }

        c1.disconnect();
        c2.disconnect();
        srv.stop();
    }

    // 3. HUD Objective Icons, Plant/Defuse Progress Bar, Radar Blips & Voice Indicators
    {
        gsr::ui::HudRenderer hud;
        hud.begin_frame(1280.0f, 720.0f);
        gsr::ui::HudStatusState st{};
        st.is_cstrike = true;
        st.in_buyzone = true;
        st.in_bomb_site = true;
        st.has_c4 = true;
        st.has_defuse_kit = true;
        st.action_progress = 0.65f;
        st.action_progress_label = "PLANTING C4...";
        st.hostages_remaining = 3;
        st.hostages_rescued = 1;
        st.voice_transmitting = true;
        st.voice_speakers = {"Speaker"};
        st.radar_blips.push_back({120.0f, -80.0f, 0u});
        st.radar_blips.push_back({300.0f, 150.0f, 1u});
        hud.draw_goldsrc_hud(st);
        expect(!hud.vertices().empty() && !hud.batches().empty(),
               "v0.8.17: HudRenderer renders CS objective icons, progress bar, radar blips & voice badges");
    }
}

void test_v0818_gameplay_fixes() {
    // 1. Auto-BHop is OFF by default (edge-triggered jump) and toggleable via MoveParams::auto_bhop.
    {
        const auto bsp_bytes = gsr::formats::generate_testchamber_bsp30();
        auto world_res = gsr::formats::build_bsp30_world(bsp_bytes);
        gsr::physics::BspCollisionWorld col;
        auto col_res = col.load_from_bsp30(bsp_bytes);
        expect(world_res.ok() && col_res.ok() && col_res.value(), "v0.8.18: testchamber collision built");

        gsr::physics::MoveParams mp{};
        expect(!mp.auto_bhop, "v0.8.18: MoveParams::auto_bhop defaults to false");

        gsr::physics::PlayerMove pm;
        pm.set_params(mp);
        pm.spawn_at_yup(world_res.value().spawn_position, world_res.value().spawn_yaw_radians);
        pm.set_noclip(false);

        gsr::physics::MoveCommand idle{};
        for (int i = 0; i < 60; ++i) pm.step(col, idle, 1.0f / 60.0f);
        expect(pm.is_on_ground(), "v0.8.18: player settles on ground");

        // Press and hold jump: first frame launches player upward.
        gsr::physics::MoveCommand hold_jump{};
        hold_jump.jump = true;
        pm.step(col, hold_jump, 1.0f / 60.0f);
        expect(!pm.is_on_ground() && pm.velocity_goldsrc().z > 150.0f,
               "v0.8.18: initial jump press launches player upward");

        // Keep holding jump through landing + 15+ extra frames: must NOT auto-rejump!
        int ground_frames_while_holding = 0;
        for (int i = 0; i < 120; ++i) {
            pm.step(col, hold_jump, 1.0f / 60.0f);
            if (pm.is_on_ground()) ++ground_frames_while_holding;
        }
        expect(ground_frames_while_holding >= 10,
               "v0.8.18: holding Space does NOT auto-bhop when auto_bhop=false");

        // Release jump for 1 frame, then press again -> jumps normally!
        pm.step(col, idle, 1.0f / 60.0f);
        pm.step(col, hold_jump, 1.0f / 60.0f);
        expect(!pm.is_on_ground() && pm.velocity_goldsrc().z > 150.0f,
               "v0.8.18: releasing and re-pressing Space jumps normally");

        // Enable auto_bhop: holding jump across landing DOES auto-rejump!
        mp.auto_bhop = true;
        pm.set_params(mp);
        int air_peaks = 0;
        bool was_falling = false;
        for (int i = 0; i < 180; ++i) {
            const float prev_vz = pm.velocity_goldsrc().z;
            pm.step(col, hold_jump, 1.0f / 60.0f);
            if (prev_vz < -10.0f) was_falling = true;
            if (was_falling && pm.velocity_goldsrc().z > 150.0f) {
                ++air_peaks;
                was_falling = false;
            }
        }
        expect(air_peaks >= 1, "v0.8.18: sv_autobunnyhopping=1 re-enables holding Space to bhop");
    }

    // 2. C4 removed from ModArsenal after planting + C4 cannot fire bullets.
    {
        gsr::world::ModArsenal arsenal;
        arsenal.configure(gsr::world::ModProfile::CounterStrike, gsr::world::build_cstrike_weapon_catalog());
        arsenal.reset_loadout(1u); // Terrorist: Knife + Glock
        expect(arsenal.give_weapon("weapon_c4", true), "v0.8.18: give and select weapon_c4");
        expect(arsenal.active_def() != nullptr && arsenal.active_def()->classname == "weapon_c4",
               "v0.8.18: weapon_c4 is active");

        // Primary fire on C4 must NOT fire a hitscan bullet.
        gsr::world::ModFireEvent fire_ev{};
        std::string sound_ev;
        const bool fired = arsenal.step(true, false, false, 0.0f, true, 1.0f / 60.0f, fire_ev, sound_ev);
        expect(!fired, "v0.8.18: weapon_c4 cannot fire hitscan bullets");

        // Remove C4 after planting -> no longer owned, switches to best remaining weapon.
        expect(arsenal.remove_weapon("weapon_c4"), "v0.8.18: remove_weapon removes weapon_c4");
        expect(arsenal.active_def() != nullptr && arsenal.active_def()->classname != "weapon_c4",
               "v0.8.18: active weapon switches away from C4 after planting");
        expect(!arsenal.remove_weapon("weapon_c4"), "v0.8.18: weapon_c4 is no longer owned after removal");
    }

    // 3. C4 lethal blast radius (1750u) & Gaussian falloff damage.
    {
        gsr::world::CsMatchSystem match;
        gsr::formats::BspWorldMesh bsp{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1u;
        sm.mins_goldsrc = {-128.0f, -128.0f, -64.0f};
        sm.maxs_goldsrc = { 128.0f,  128.0f, 128.0f};
        bsp.submodels.push_back(sm);
        std::vector<gsr::formats::BspEntityData> ents;
        gsr::formats::BspEntityData e{};
        e.classname = "func_bomb_target";
        e.kv["model"] = "*1";
        ents.push_back(e);
        match.load_from_bsp_entities(ents, bsp);
        match.set_c4_timer_duration(10.0f);
        match.reset_bomb_state(true);

        gsr::world::CsMatchEvents ev{};
        bool planted = false;
        for (int i = 0; i < 40; ++i) {
            ev.clear();
            match.step_player_c4({0.0f, 0.0f, 36.0f}, gsr::world::kCsTeamT, true, false, false, 0.1f, ev);
            if (ev.bomb_planted) { planted = true; break; }
        }
        expect(planted && match.c4_planted(), "v0.8.18: player plants C4 in bombsite");

        // Detonate C4 with player at 450u distance: must deal lethal (>= 100) blast damage!
        bool exploded = false;
        float blast_dmg = 0.0f;
        for (int i = 0; i < 120; ++i) {
            ev.clear();
            match.step_player_c4({450.0f, 0.0f, 36.0f}, gsr::world::kCsTeamT, false, false, false, 0.1f, ev);
            if (ev.bomb_exploded) {
                exploded = true;
                blast_dmg = ev.player_damage;
                break;
            }
        }
        expect(exploded, "v0.8.18: C4 detonates when timer expires");
        expect(blast_dmg >= 100.0f, "v0.8.18: C4 blast deals lethal >= 100 damage at 450u distance");
    }

    // 4. Engine CVars: sv_autobunnyhopping=0 default, cl_righthand=1 default.
    {
        gsr::runtime::Engine eng;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.load_default_testchamber = false;
        expect(eng.initialize(cfg).ok(), "v0.8.18: Engine initializes cleanly on Null RHI");
        expect(!eng.console().get_bool("sv_autobunnyhopping", true),
               "v0.8.18: sv_autobunnyhopping defaults to 0");
        expect(eng.console().get_bool("cl_righthand", false),
               "v0.8.18: cl_righthand defaults to 1 (right-handed)");
        eng.console().set_cvar("cl_righthand", "0");
        expect(!eng.console().get_bool("cl_righthand", true),
               "v0.8.18: cl_righthand toggles cleanly to 0 (left-handed)");
    }
}

void test_v0819_audit_fixes() {
    // 1. Exact ammo preservation on weapon pickup (no infinite ammo exploit) & reject duplicate buy.
    {
        gsr::world::ModArsenal arsenal;
        arsenal.configure(gsr::world::ModProfile::CounterStrike, gsr::world::build_cstrike_weapon_catalog());
        arsenal.reset_loadout(1u);
        expect(arsenal.give_weapon_with_ammo("weapon_ak47", 7, 13, true), "v0.8.19: give_weapon_with_ammo equips AK-47");
        const auto* slot = arsenal.active_slot_state();
        expect(slot != nullptr && slot->clip == 7 && slot->reserve == 13,
               "v0.8.19: dropped weapon pickup preserves exact clip=7 reserve=13");

        arsenal.set_money(10000);
        expect(!arsenal.buy_weapon("weapon_ak47", 1u), "v0.8.19: re-buying already owned AK-47 is rejected");
        expect(arsenal.money() == 10000, "v0.8.19: cash unchanged when duplicate buy rejected");
    }

    // 2. Hostage map timeout awards Terrorist win.
    {
        gsr::world::CsRoundManager rm;
        rm.set_freeze_time(0.0f);
        rm.set_round_time(30.0f);
        rm.reset();
        bool ended = false;
        for (int i = 0; i < 100; ++i) {
            if (rm.step(0.5f, true, true, true) && rm.last_event().round_ended) {
                ended = true;
                break;
            }
        }
        expect(ended && !rm.last_event().ct_won, "v0.8.19: hostage map timeout awards Terrorist victory");
    }

    // 3. C4 planting requires being on_ground.
    {
        gsr::world::CsMatchSystem match;
        gsr::formats::BspWorldMesh bsp{};
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1u;
        sm.mins_goldsrc = {-128.0f, -128.0f, -64.0f};
        sm.maxs_goldsrc = { 128.0f,  128.0f, 128.0f};
        bsp.submodels.push_back(sm);
        std::vector<gsr::formats::BspEntityData> ents;
        gsr::formats::BspEntityData e{};
        e.classname = "func_bomb_target";
        e.kv["model"] = "*1";
        ents.push_back(e);
        match.load_from_bsp_entities(ents, bsp);
        match.reset_bomb_state(true);

        gsr::world::CsMatchEvents ev{};
        for (int i = 0; i < 40; ++i) {
            ev.clear();
            match.step_player_c4({0.0f, 0.0f, 36.0f}, gsr::world::kCsTeamT, true, false, false, 0.1f, ev, nullptr, false);
        }
        expect(!match.c4_planted(), "v0.8.19: airborne player cannot plant C4");
    }

    // 4. Multi-speaker voice mixing API works cleanly.
    {
        gsr::audio::AudioEngine audio;
        std::vector<gsr::i16> tone_a(320, 4000);
        std::vector<gsr::i16> tone_b(320, 4000);
        audio.push_voice_pcm(tone_a.data(), tone_a.size(), 16000u, 1u);
        audio.push_voice_pcm(tone_b.data(), tone_b.size(), 16000u, 2u);
        std::vector<gsr::f32> out(640, 0.0f);
        audio.mix_stereo_f32(out.data(), 320);
        float peak = 0.0f;
        for (float v : out) peak = std::max(peak, std::abs(v));
        expect(peak > 0.15f, "v0.8.19: AudioEngine mixes multiple simultaneous voice speakers");
    }
}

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

    // 3. RelayFriendService identity, friends persistence & deep-link invite parsing
    {
        net::RelayFriendService fs("Lecha");
        const std::string orig_id = fs.identity().account_id;
        expect(fs.send_friend_request("Alyx#2004"), "v0.9.3: send_friend_request adds friend");
        expect(fs.save_to_disk(tmp_dir), "v0.9.3: RelayFriendService saves identity & friends");

        net::RelayFriendService fs2("Other");
        expect(fs2.load_from_disk(tmp_dir), "v0.9.3: RelayFriendService reloads from disk");
        expect(fs2.identity().account_id == orig_id, "v0.9.3: persisted account_id matches");
        expect(fs2.friends().size() == 1u && fs2.friends()[0].account_id == "Alyx#2004",
               "v0.9.3: persisted friend graph matches");

        const u16 tok = net::derive_invite_token("secret", 27015u, 42u);
        const std::string code = net::encode_invite_code(0xC0A80132u, 27015u, tok);
        const std::string link = net::format_invite_link(code);
        net::NetAddress decoded_addr{};
        u16 decoded_tok = 0;
        expect(net::parse_invite_link(link, decoded_addr, decoded_tok),
               "v0.9.3: goldsrc-reborn://join/ deep link parses cleanly");
        expect(decoded_addr.port == 27015u && decoded_tok == tok,
               "v0.9.3: deep link port and signed token round-trip");
    }

    // 4. Server browser filtering & sorting
    {
        ui::ServerBrowserDialogState sb{};
        sb.rows = {
            {"1.1.1.1:27015", "Alpha", "cstrike", "de_dust2", 12, 16, 4, 85, false, false, ""},
            {"2.2.2.2:27015", "Beta",  "cstrike", "de_inferno", 16, 16, 0, 25, true, false, ""},
            {"3.3.3.3:27015", "Gamma", "cstrike", "de_dust2", 4, 16, 2, 30, false, false, ""},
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
            expect(engine.server_browser_dialog().visible, "v0.9.3: Server Browser dialog opens");
            expect(engine.render_frame(fi), "v0.9.3: render_frame succeeds with Server Browser dialog");

            engine.open_friends_dialog(0);
            expect(engine.friends_dialog().visible, "v0.9.3: Friends dialog opens");
            expect(engine.render_frame(fi), "v0.9.3: render_frame succeeds with Friends dialog");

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
        expect(hud.font_atlas().width == 512u && hud.font_atlas().height == 256u,
               "v0.9.6: HudRenderer builds 512x256 smooth anti-aliased font atlas");

        gsr::ui::LauncherState st{};
        st.visible = true;
        st.active_tab = gsr::ui::LauncherTab::Library;
        st.version_label = "v0.9.6";
        st.backend_name = "DirectX 12";
        st.games = {
            {"valve", "Half-Life", "/games/valve", 125},
            {"cstrike", "Counter-Strike 1.6", "/games/cstrike", 42},
        };
        st.friends = {
            {"Alex#4821", "Alex", "IN GAME | de_dust2", "de_dust2", "127.0.0.1:27015", 3},
        };
        st.gfx_left = {{"RENDERER", "DIRECTX 12", true}, {"RESOLUTION", "1920x1080", false}};
        st.gfx_right = {{"TEXTURE FILTER", "LINEAR", false}, {"SHOW FPS", "ON", false}};

        hud.begin_frame(1280.0f, 720.0f);
        hud.draw_launcher(st);
        expect(!hud.vertices().empty(), "v0.9.6: Modern Launcher Library tab emits vertices");

        // Hit-test sidebar tabs (Library, Friends, Graphics, Bug Report)
        expect(hud.hit_test_launcher(st, 80.0f, 130.0f).kind == gsr::ui::LauncherHitKind::TabLibrary,
               "v0.9.6: Launcher Library sidebar tab hit-tests cleanly");
        expect(hud.hit_test_launcher(st, 80.0f, 178.0f).kind == gsr::ui::LauncherHitKind::TabFriends,
               "v0.9.6: Launcher Friends sidebar tab hit-tests cleanly");
        expect(hud.hit_test_launcher(st, 80.0f, 226.0f).kind == gsr::ui::LauncherHitKind::TabGraphics,
               "v0.9.6: Launcher Graphics sidebar tab hit-tests cleanly");
        expect(hud.hit_test_launcher(st, 80.0f, 274.0f).kind == gsr::ui::LauncherHitKind::TabBugReport,
               "v0.9.6: Launcher Bug Report sidebar tab hit-tests cleanly");

        // Render Friends, Graphics, and Bug Report tabs cleanly
        st.active_tab = gsr::ui::LauncherTab::Friends;
        hud.begin_frame(1280.0f, 720.0f);
        hud.draw_launcher(st);
        expect(!hud.vertices().empty(), "v0.9.6: Modern Launcher Friends tab renders cleanly");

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

} // namespace

void run_multiplayer_ui_tests() {
    test_multiplayer_udp_loopback();
    test_v0813_upgraded_multiplayer();
    test_v0814_universal_mod_and_cs_weapons();
    test_v0815_original_hl1_and_cs_ui();
    test_v0816_core_engine_upgrades();
    test_v0817_bots_objectives_and_voice();
    test_v0818_gameplay_fixes();
    test_v0819_audit_fixes();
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
}
