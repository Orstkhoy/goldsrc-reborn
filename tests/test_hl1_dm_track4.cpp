#include "test_harness.hpp"

#include <chrono>
#include <thread>

void run_track4_tests() {
    using namespace gsr;

    // 1. (hl1) Physical HL1 DM Projectiles (RPG, Crossbow, M203, HandGrenade) & Gauss/Egon Beams
    {
        world::CsMatchSystem cm;
        cm.set_deathmatch_mode(true);
        cm.set_bot_quota(2, world::kCsTeamNone);

        physics::BspCollisionWorld empty_col;
        world::CsMatchEvents ev{};

        // Spawn RPG rocket toward distant position (no frame-0 instant damage)
        const Vec3 start_g{0.0f, 0.0f, 36.0f};
        const Vec3 target_g{600.0f, 0.0f, 36.0f};
        auto& bots = const_cast<std::vector<world::CsBot>&>(cm.bots());
        expect(bots.size() == 2u, "track4: bot_quota 2 creates 2 bots");
        bots[0].pos_g = start_g;
        bots[0].health = 100.0f;
        bots[1].pos_g = target_g;
        bots[1].health = 100.0f;

        cm.spawn_dm_projectile(world::DmProjectileKind::RpgRocket, start_g, {1.0f, 0.0f, 0.0f},
                               bots[0].id, bots[0].team, bots[0].name, &empty_col);
        expect(cm.dm_projectiles().size() == 1u, "track4: RPG spawns physical in-flight projectile");
        expect(bots[1].health == 100.0f, "track4: RPG has no frame-0 instant hit at range");

        // Step rocket until impact (~0.5s at 1200 u/s to cover 600u)
        for (int i = 0; i < 40; ++i) {
            cm.step_dm_projectiles(empty_col, {2000.0f, 2000.0f, 36.0f}, false, 0.02f, ev);
            if (cm.dm_projectiles().empty()) break;
        }
        expect(cm.dm_projectiles().empty(), "track4: RPG rocket detonated on arrival");
        expect(bots[1].health < 100.0f, "track4: RPG splash damaged target bot");
        expect(!ev.he_explosion_positions_g.empty(), "track4: RPG emitted explosion FX event");

        // Crossbow bolt & M203 contact grenade & Hand grenade (3.0s fuse)
        cm.spawn_dm_projectile(world::DmProjectileKind::CrossbowBolt, start_g, {1.0f, 0.0f, 0.0f},
                               bots[0].id, bots[0].team, bots[0].name, &empty_col);
        cm.spawn_dm_projectile(world::DmProjectileKind::M203Grenade, start_g, {1.0f, 0.0f, 0.25f},
                               bots[0].id, bots[0].team, bots[0].name, &empty_col);
        cm.spawn_dm_projectile(world::DmProjectileKind::HandGrenade, start_g, {1.0f, 0.0f, 0.2f},
                               bots[0].id, bots[0].team, bots[0].name, &empty_col);
        expect(cm.dm_projectiles().size() == 3u, "track4: Crossbow/M203/HandGrenade spawn physical projectiles");
        // Verify M203 gravity arc drops velocity z over one step
        const f32 prev_vz = cm.dm_projectiles()[1].vel_g.z;
        cm.step_dm_projectiles(empty_col, {2000.0f, 2000.0f, 36.0f}, false, 0.02f, ev);
        expect(cm.dm_projectiles()[1].vel_g.z < prev_vz, "track4: M203 arcs downward under gravity");

        // Gauss & Egon visible energy beams
        cm.emit_dm_beam(start_g, {1.0f, 0.0f, 0.0f}, 1200.0f, false, true, bots[0].id, &empty_col, ev);
        cm.emit_dm_beam(start_g, {0.0f, 1.0f, 0.0f}, 1000.0f, true, false, bots[0].id, &empty_col, ev);
        expect(cm.dm_beams().size() == 2u, "track4: Gauss and Egon emit visible DmBeamSegment entries");
        expect(!cm.dm_beams()[0].is_egon && cm.dm_beams()[1].is_egon, "track4: Gauss/Egon beam flags accurate");
        cm.step_dm_beams(0.25f);
        expect(cm.dm_beams().empty(), "track4: DmBeamSegment expires after TTL");
    }

    // 2. (hl2) Crossfire airstrike button -> trigger_dm_crossfire_siren -> BUNKER_RUSH
    {
        world::CsMatchSystem cm;
        cm.set_deathmatch_mode(true);
        cm.set_bot_quota(2, world::kCsTeamNone);

        ai::HazardVolume hv{};
        hv.is_shelter = true;
        hv.mins_g = {200.0f, -200.0f, -16.0f};
        hv.maxs_g = {500.0f, 200.0f, 160.0f};
        cm.set_dm_hazards({hv});

        auto& bots = const_cast<std::vector<world::CsBot>&>(cm.bots());
        bots[0].pos_g = {0.0f, 0.0f, 36.0f};
        bots[1].pos_g = {-50.0f, 0.0f, 36.0f};
        cm.trigger_dm_crossfire_siren({350.0f, 0.0f, 36.0f}, {380.0f, 0.0f, 36.0f}, 14.0f);

        physics::BspCollisionWorld empty_col;
        world::CsMatchEvents ev{};
        cm.step_bots(empty_col, {2000.0f, 2000.0f, 36.0f}, {2000.0f, 2000.0f, 64.0f},
                     world::kCsTeamNone, false, false, 0.05f, ev);
        expect(bots[0].tactical_intent == world::BotTacticalIntent::BunkerRush,
               "track4: crossfire siren switches bot to BUNKER_RUSH");
    }

    // 3. (hl3) HL1 DM wall chargers (func_healthcharger / func_recharge) channel HP & HEV
    {
        world::CsMatchSystem cm;
        cm.set_deathmatch_mode(true);
        cm.set_bot_quota(2, world::kCsTeamNone);

        auto& bots = const_cast<std::vector<world::CsBot>&>(cm.bots());
        bots[0].pos_g = {0.0f, 0.0f, 36.0f};
        bots[0].health = 40.0f;
        bots[0].armor = 100.0f;

        bots[1].pos_g = {500.0f, 0.0f, 36.0f};
        bots[1].health = 100.0f;
        bots[1].armor = 20.0f;

        world::DmChargerStation hp_ch{101, true, {24.0f, 0.0f, 36.0f}, {0.0f, -16.0f, 40.0f}, 50.0f};
        world::DmChargerStation ap_ch{102, false, {524.0f, 0.0f, 36.0f}, {500.0f, -16.0f, 40.0f}, 50.0f};
        cm.set_dm_chargers({hp_ch, ap_ch});

        world::CsMatchEvents ev{};
        for (int i = 0; i < 20; ++i) {
            cm.step_bot_charger_use(bots[0], 0.05f, ev); // 1.0s total -> +12 HP
            cm.step_bot_charger_use(bots[1], 0.05f, ev); // 1.0s total -> +10 AP
        }
        expect(bots[0].health >= 51.0f, "track4: injured bot channels HP from func_healthcharger");
        expect(bots[1].armor >= 29.0f, "track4: low-HEV bot channels armor from func_recharge");
        expect(!ev.bot_charger_drains.empty(), "track4: charger channeling emits bot_charger_drains");
        expect(cm.dm_chargers()[0].remaining_juice < 40.0f, "track4: health charger juice depleted");
        expect(cm.dm_chargers()[1].remaining_juice <= 40.0f, "track4: suit charger juice depleted");
    }

    // 4. (hl4) NetServer with 4 live bots replicates into NetClient & processes client hits
    {
        net::NetServer server;
        net::ServerConfig scfg{};
        scfg.port = 0;
        scfg.max_players = 4;
        scfg.tickrate = 60.0f;
        scfg.hostname = "Track4 Bot Test";
        scfg.map_name = "crossfire";
        scfg.spawn_eye_yup = {0.0f, 64.0f, 0.0f};
        scfg.spawn_yaw = 0.0f;

        const auto started = server.start(scfg);
        expect(static_cast<bool>(started) && started.value(), "track4: NetServer started on ephemeral port");
        if (!started || !started.value()) return;

        std::vector<net::PlayerNetState> test_bots;
        for (int i = 1; i <= 4; ++i) {
            net::PlayerNetState bs{};
            bs.slot = static_cast<u8>(net::kBotSlotBase + i);
            bs.active = true;
            // Bot 1 directly in front of client spawn (GoldSrc +Y = Y-up -Z when yaw=0)
            bs.origin_goldsrc = (i == 1) ? Vec3{0.0f, 160.0f, 36.0f} : Vec3{static_cast<f32>(i * 120), 200.0f, 36.0f};
            bs.health = 100;
            bs.armor = 0;
            bs.flags = net::kStateAlive;
            bs.name = "Bot_" + std::to_string(i);
            bs.model_name = "gordon";
            test_bots.push_back(bs);
        }
        server.set_bot_states(test_bots);
        expect(server.config().bot_count == 4u, "track4: server bot_count updated to 4");

        net::NetClient client;
        const auto addr = net::NetAddress::loopback(server.bound_port());
        f64 now = 1.0;
        const auto conn_res = client.connect(addr, "HumanTester", now);
        expect(static_cast<bool>(conn_res) && conn_res.value(), "track4: NetClient initiated connect");

        physics::BspCollisionWorld empty_col;
        for (int i = 0; i < 80; ++i) {
            now += 1.0 / 60.0;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            server.tick(empty_col, now, 1.0f / 60.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            client.poll(now);
            if (client.state() == net::ClientConnState::Connected && client.bot_states().size() == 4u) {
                break;
            }
        }
        expect(client.state() == net::ClientConnState::Connected, "track4: NetClient connected");
        expect(client.bot_states().size() == 4u, "track4: NetClient received all 4 replicated bots");
        const auto remote = client.sample_remote_players(now);
        expect(remote.size() == 4u, "track4: sample_remote_players includes all 4 replicated bots");

        // Fire from client straight down GoldSrc +Y (Y-up -Z, yaw=0, pitch=0) at Bot 1
        // Use default-equipped Handgun9mm so fire executes on frame 0 without draw cooldown.
        physics::MoveCommand fire_cmd{};
        fire_cmd.yaw = 0.0f;
        fire_cmd.pitch = 0.0f;
        fire_cmd.fire = true;

        bool got_bot_hit = false;
        for (int i = 0; i < 80; ++i) {
            now += 1.0 / 60.0;
            client.send_user_cmd(fire_cmd, static_cast<u8>(world::WeaponId::Handgun9mm), 1.0f / 60.0f, now);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            server.tick(empty_col, now, 1.0f / 60.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            client.poll(now);
            const auto hits = server.take_bot_hit_events();
            for (const auto& h : hits) {
                if (h.bot_id == 1 && h.damage > 0.0f) {
                    got_bot_hit = true;
                }
            }
            if (got_bot_hit) break;
        }
        expect(got_bot_hit, "track4: remote client weapon fire hits replicated server bot 1");
        server.stop();
    }
}
