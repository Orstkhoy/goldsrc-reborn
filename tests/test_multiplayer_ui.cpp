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

        const std::string s1 = gsr::net::generate_ephemeral_room_secret();
        const std::string s2 = gsr::net::generate_ephemeral_room_secret();
        expect(s1.size() == 64u && s2.size() == 64u && s1 != s2,
               "Stateless ephemeral room secret generates 256-bit distinct hex secrets");
        const gsr::u16 derived = gsr::net::derive_invite_token(s1, parsed->port, 7u);
        expect(derived != 0u, "Stateless derive_invite_token produces non-zero 16-bit token");
        const std::string deep_link = gsr::net::format_invite_link(code);
        gsr::net::NetAddress link_addr{};
        gsr::u16 link_tok = 0;
        expect(gsr::net::parse_invite_link(deep_link, link_addr, link_tok) &&
               link_addr.ipv4_host == parsed->ipv4_host && link_tok == 0x0813u,
               "Stateless parse_invite_link decodes goldsrc-reborn://join/ link");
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
        const auto death_guns = engine.cs_match().dropped_weapons().size();
        expect(death_guns >= 1u, "#111: player death drops the best held gun");
        for (int i = 0; i < 20; ++i) engine.step_player(idle, 0.05f);
        expect(engine.cs_match().dropped_weapons().size() == death_guns,
               "#111: dead player standing on dropped guns never picks them up");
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

} // namespace
void run_multiplayer_ui_v09_tests();
void run_v0104_batch3_cs_gunplay_tests();
void run_v0104_batch5_vgui_console_tests();
void run_multiplayer_ui_tests() {
    test_multiplayer_udp_loopback();
    test_v0813_upgraded_multiplayer();
    test_v0814_universal_mod_and_cs_weapons();
    test_v0815_original_hl1_and_cs_ui();
    test_v0816_core_engine_upgrades();
    test_v0817_bots_objectives_and_voice();
    test_v0818_gameplay_fixes();
    test_v0819_audit_fixes();
    run_multiplayer_ui_v09_tests();
    run_v0104_batch3_cs_gunplay_tests();
    run_v0104_batch5_vgui_console_tests();
}
