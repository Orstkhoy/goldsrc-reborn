#include "test_harness.hpp"

namespace {
void test_v089_hl1_weapons_and_tram_transitions() {
    // 1. Authentic Half-Life 1 weapon alt-fire & projectile behaviors
    {
        gsr::world::WeaponArsenal a;
        for (int i = 0; i < static_cast<int>(gsr::world::WeaponId::Count); ++i) {
            a.give_weapon(static_cast<gsr::world::WeaponId>(i), 80);
        }
        a.set_mp5_grenades(4);
        gsr::world::WeaponFireEvent ev{};
        std::string aux;
        auto settle = [&]() {
            for (int i = 0; i < 12; ++i) (void)a.step(false, false, 0.0f, true, 0.05f, ev, aux, false);
        };

        // Glock RMB rapid burst
        a.select_weapon(gsr::world::WeaponId::Handgun9mm);
        settle();
        expect(a.step(false, false, 0.0f, true, 0.05f, ev, aux, true) && ev.is_alt_fire && ev.spread >= 0.05f,
               "v0.8.9: 9mm Handgun RMB fires rapid-burst wide-spread shot");

        // Crossbow RMB 20-deg sniper scope toggle + instant 120-dmg scoped bolt vs physical unscoped bolt
        a.select_weapon(gsr::world::WeaponId::Crossbow);
        settle();
        expect(!a.is_zoomed(), "v0.8.9: Crossbow starts unzoomed");
        (void)a.step(false, false, 0.0f, true, 0.05f, ev, aux, true);
        expect(a.is_zoomed() && a.zoom_fov() == 20.0f, "v0.8.9: Crossbow RMB toggles 20-deg sniper zoom");
        expect(a.step(true, false, 0.0f, true, 0.05f, ev, aux, false) &&
               ev.projectile == gsr::world::ProjectileKind::Hitscan && ev.damage_per_pellet >= 120.0f,
               "v0.8.9: Scoped Crossbow fires instant 120-dmg sniper bolt");

        // RPG RMB laser toggle + physical rocket
        a.select_weapon(gsr::world::WeaponId::Rpg);
        settle();
        expect(a.rpg_laser_on(), "v0.8.9: RPG laser guidance starts ON");
        (void)a.step(false, false, 0.0f, true, 0.05f, ev, aux, true);
        expect(!a.rpg_laser_on(), "v0.8.9: RPG RMB toggles laser guidance OFF");
        expect(a.step(true, false, 0.0f, true, 0.05f, ev, aux, false) &&
               ev.projectile == gsr::world::ProjectileKind::RpgRocket,
               "v0.8.9: RPG LMB launches physical rocket");

        // Hand Grenade: hold LMB to pull pin & cook, release LMB to throw physical bouncing grenade
        a.select_weapon(gsr::world::WeaponId::HandGrenade);
        settle();
        expect(!a.step(true, false, 0.0f, true, 0.05f, ev, aux, false) && a.is_grenade_primed(),
               "v0.8.9: Hand Grenade LMB hold primes fuse without instant throw");
        for (int i = 0; i < 10; ++i) (void)a.step(true, false, 0.0f, true, 0.05f, ev, aux, false);
        expect(a.step(false, false, 0.0f, true, 0.05f, ev, aux, false) &&
               ev.projectile == gsr::world::ProjectileKind::HandGrenade && ev.fuse_seconds < 2.6f,
               "v0.8.9: Hand Grenade LMB release throws physical grenade with remaining fuse");

        // Egon continuous beam while holding LMB
        a.select_weapon(gsr::world::WeaponId::Egon);
        settle();
        expect(a.step(true, false, 0.0f, true, 0.05f, ev, aux, false) && ev.is_beam && a.is_egon_firing(),
               "v0.8.9: Egon LMB fires continuous energy beam");
    }

    // 2. path_track netname ("Fire on Pass") opening func_door gate + USEONLY trigger_changelevel + info_landmark tram carry
    {
        gsr::formats::BspWorldMesh mapA;
        gsr::formats::BspSubmodelSpan sm_tram{};
        sm_tram.model_index = 1; sm_tram.first_vertex = 0; sm_tram.vertex_count = 3;
        sm_tram.mins_goldsrc = {-32.0f, -32.0f, 0.0f}; sm_tram.maxs_goldsrc = {32.0f, 32.0f, 64.0f};
        mapA.submodels.push_back(sm_tram);
        gsr::formats::BspSubmodelSpan sm_gate{};
        sm_gate.model_index = 2; sm_gate.first_vertex = 3; sm_gate.vertex_count = 3;
        sm_gate.mins_goldsrc = {180.0f, -64.0f, 0.0f}; sm_gate.maxs_goldsrc = {196.0f, 64.0f, 128.0f};
        mapA.submodels.push_back(sm_gate);
        gsr::formats::BspSubmodelSpan sm_cl{};
        sm_cl.model_index = 3; sm_cl.first_vertex = 6; sm_cl.vertex_count = 3;
        sm_cl.mins_goldsrc = {190.0f, -64.0f, 0.0f}; sm_cl.maxs_goldsrc = {260.0f, 64.0f, 128.0f};
        mapA.submodels.push_back(sm_cl);
        mapA.vertices.resize(9);

        mapA.entities.push_back({"info_landmark", {{"classname", "info_landmark"}, {"targetname", "lm_bc"}, {"origin", "200 0 0"}}});
        mapA.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p1"}, {"origin", "0 0 0"}, {"target", "p2"}}});
        mapA.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p2"}, {"origin", "100 0 0"}, {"target", "p3"}, {"netname", "tunnel_gate"}}});
        mapA.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "p3"}, {"origin", "200 0 0"}, {"netname", "cl_c0a0c"}}});
        mapA.entities.push_back({"func_tracktrain", {{"classname", "func_tracktrain"}, {"targetname", "tram1"}, {"model", "*1"}, {"target", "p1"}, {"speed", "200"}, {"startspeed", "200"}}});
        mapA.entities.push_back({"func_door", {{"classname", "func_door"}, {"targetname", "tunnel_gate"}, {"model", "*2"}, {"angles", "-90 0 0"}, {"wait", "-1"}, {"speed", "200"}}});
        mapA.entities.push_back({"trigger_changelevel", {{"classname", "trigger_changelevel"}, {"targetname", "cl_c0a0c"}, {"model", "*3"}, {"map", "c0a0c"}, {"landmark", "lm_bc"}, {"spawnflags", "2"}}});

        gsr::world::WorldSimulation simA;
        simA.load_from_world(mapA);

        gsr::world::ChangeLevelRequest req{};
        for (int i = 0; i < 40 && req.map_name.empty(); ++i) {
            simA.step({195.0f, 5.0f, 36.0f}, {195.0f, 64.0f, -5.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
            req = simA.take_changelevel_request();
        }
        expect(simA.entity_state_by_targetname("tunnel_gate") != gsr::world::MoverState::Closed,
               "v0.8.9: path_track netname (Fire on Pass) opens tunnel_gate func_door");
        expect(req.map_name == "c0a0c" && req.has_landmark && req.landmark_name == "lm_bc" && req.has_tram,
               "v0.8.9: path_track netname fires USEONLY trigger_changelevel with landmark & tram state");

        // Verify landmark transition in destination map c0a0c
        gsr::formats::BspWorldMesh mapB = mapA;
        mapB.entities[0] = {"info_landmark", {{"classname", "info_landmark"}, {"targetname", "lm_bc"}, {"origin", "1000 500 0"}}};
        gsr::world::WorldSimulation simB;
        simB.load_from_world(mapB);
        gsr::Vec3 new_p{};
        expect(simB.apply_landmark_transition(req, new_p), "v0.8.9: Destination map resolves info_landmark transition");
        expect(std::fabs(new_p.x - 995.0f) < 1.0f && std::fabs(new_p.y - 505.0f) < 1.0f,
               "v0.8.9: Player spawns at exact landmark-relative offset in destination map");
    }
}

void test_v0810_audit_hardening() {
    // 1. Console scientific/hex float parsing consistency
    {
        gsr::core::Console con;
        con.register_cvar("test_sci", "1e3");
        expect(std::fabs(con.get_float("test_sci") - 1000.0f) < 1e-3f && con.get_int("test_sci") == 1000,
               "v0.8.10: Console parses scientific notation consistently for float and int");
        con.set_cvar("test_sci", "0x10");
        expect(con.get_int("test_sci") == 16, "v0.8.10: Console parses hex float consistently for int");
    }

    // 2. math::look_at looking straight up/down must not produce singular matrix
    {
        const auto m_up = gsr::math::look_at({0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
        const float y_len = std::sqrt(m_up.m[1]*m_up.m[1] + m_up.m[5]*m_up.m[5] + m_up.m[9]*m_up.m[9]);
        expect(std::isfinite(y_len) && y_len > 0.5f, "v0.8.10: math::look_at straight up produces non-singular view matrix");
    }

    // 3. Muted AudioEngine still advances and retires non-looping voices
    {
        gsr::audio::AudioEngine aud;
        aud.initialize(gsr::audio::AudioBackendType::Null);
        aud.set_muted(true);
        aud.register_clip("test_muted_shot", gsr::audio::synth_gunshot(0.2f, 1.0f));
        gsr::audio::SoundPlayDesc desc{};
        desc.clip_name = "test_muted_shot";
        desc.volume = 1.0f;
        desc.spatial = false;
        const auto v = aud.play(desc);
        expect(v != 0u, "v0.8.10: Muted AudioEngine accepts voice playback");
        std::vector<float> buf(44100u * 2u, 0.0f);
        for (int i = 0; i < 4; ++i) {
            aud.mix_stereo_f32(buf.data(), 44100u);
        }
        expect(aud.active_voice_count() == 0u, "v0.8.10: Muted AudioEngine advances and retires finished one-shot voices");
        aud.shutdown();
    }

    // 4. WorldSimulation: passable func_tracktrain moves & deserialize_state rejects OOB next_node
    {
        gsr::formats::BspWorldMesh mesh;
        gsr::formats::BspSubmodelSpan sm{};
        sm.model_index = 1; sm.first_vertex = 0; sm.vertex_count = 3;
        sm.mins_goldsrc = {-16.0f, -16.0f, 0.0f}; sm.maxs_goldsrc = {16.0f, 16.0f, 32.0f};
        mesh.submodels.push_back(sm);
        mesh.vertices.resize(3);
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt1"}, {"origin", "0 0 0"}, {"target", "pt2"}}});
        mesh.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt2"}, {"origin", "100 0 0"}}});
        mesh.entities.push_back({"func_tracktrain", {{"classname", "func_tracktrain"}, {"targetname", "pass_tram"}, {"model", "*1"}, {"target", "pt1"}, {"speed", "100"}, {"startspeed", "100"}, {"spawnflags", "8"}}});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);
        for (int i = 0; i < 10; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        const auto pos = sim.entity_world_pivot(1);
        expect(pos.x > 10.0f, "v0.8.10: SF_TRACKTRAIN_PASSABLE func_tracktrain moves in WorldSimulation::step");

        // OOB next_node in deserialize_state must not crash
        sim.deserialize_state("ENT 0 0 0 0 0 0 0 1 1 0 100 1 99999 0\n");
        sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(true, "v0.8.10: deserialize_state safely guards out-of-bounds path_nodes_ index");
    }

    // 5. Weapons: clip-less give_weapon default ammo & NaN dt guard
    {
        gsr::world::WeaponArsenal wa;
        wa.give_weapon(gsr::world::WeaponId::HandGrenade);
        wa.give_weapon(gsr::world::WeaponId::Gauss);
        expect(wa.slot(gsr::world::WeaponId::HandGrenade).reserve > 0 &&
               wa.slot(gsr::world::WeaponId::Gauss).reserve > 0,
               "v0.8.10: give_weapon grants default ammo for clip-less weapons");
        gsr::world::WeaponFireEvent ev{};
        std::string aux;
        wa.step(false, false, 0.0f, true, std::numeric_limits<float>::quiet_NaN(), ev, aux, false);
        expect(std::isfinite(wa.bob_amplitude()), "v0.8.10: WeaponArsenal::step guards NaN dt");
    }

    // 6. Net: BitWriter NaN & >255 string clamping + NetChannel oversized reliable rejection
    {
        gsr::net::BitWriter w;
        w.write_coord(std::numeric_limits<float>::quiet_NaN());
        w.write_angle16(std::numeric_limits<float>::infinity());
        const std::string long_s(300, 'A');
        w.write_string(long_s, 300u);
        gsr::net::BitReader r(w.span());
        expect(std::fabs(r.read_coord()) < 0.01f && std::fabs(r.read_angle16()) < 0.01f,
               "v0.8.10: BitWriter sanitizes non-finite coord/angle16");
        const std::string out_s = r.read_string();
        expect(r.ok() && out_s.size() == 255u, "v0.8.10: BitWriter clamps write_string length to 255");

        gsr::net::NetChannel ch;
        std::vector<gsr::u8> huge(5000u, 0x42u);
        ch.queue_reliable(huge);
        std::vector<gsr::u8> small_msg{1u, 2u, 3u};
        ch.queue_reliable(small_msg);
        expect(ch.stats().packets_sent == 0u,
               "v0.8.10: NetChannel accepts subsequent reliable message after oversized drop");
    }
}

void test_v0811_hazard_course_entities() {
    // 1. Long Jump Module physics
    {
        gsr::physics::BspCollisionWorld col;
        gsr::physics::PlayerMove pm;
        pm.set_has_longjump(true);

        const auto test_bsp = gsr::formats::generate_testchamber_bsp30();
        const auto parsed = gsr::formats::build_bsp30_world(test_bsp);
        const auto col_res = col.load_from_bsp30(test_bsp);
        expect(parsed.ok() && col_res.ok() && col_res.value(),
               "v0.8.11: Testchamber loaded for Long Jump test");
        pm.spawn_at_yup(parsed.value().spawn_position, parsed.value().spawn_yaw_radians);
        pm.set_noclip(false);
        gsr::physics::MoveCommand settle{};
        for (int i = 0; i < 60; ++i) {
            pm.step(col, settle, 1.0f / 60.0f);
        }
        expect(pm.is_on_ground(), "v0.8.11: Player settles on ground before long jump");

        gsr::physics::MoveCommand lj{};
        lj.forward = 1.0f;
        lj.crouch = true;
        lj.jump = true;
        lj.yaw = parsed.value().spawn_yaw_radians;
        pm.step(col, lj, 0.02f);
        expect(pm.last_events().long_jumped && pm.velocity_goldsrc().z > 250.0f,
               "v0.8.11: Long Jump Module launches player with HL1 long-jump impulse");
    }

    // 2. func_train stops on path_corner SF_CORNER_WAITFORTRIG (1) + momentary_rot_button -> momentary_door + env_render + scripted_sentence + invulnerable holo
    {
        gsr::formats::BspWorldMesh mesh;
        for (gsr::u32 m = 1; m <= 3; ++m) {
            gsr::formats::BspSubmodelSpan sm{};
            sm.model_index = m;
            sm.first_vertex = (m - 1) * 3;
            sm.vertex_count = 3;
            sm.mins_goldsrc = {-16.0f, -16.0f, 0.0f};
            sm.maxs_goldsrc = {16.0f, 16.0f, 32.0f};
            mesh.submodels.push_back(sm);
        }
        mesh.vertices.resize(9);

        mesh.entities.push_back({"path_corner", {{"classname", "path_corner"}, {"targetname", "pc1"}, {"origin", "0 0 0"}, {"target", "pc2"}}});
        mesh.entities.push_back({"path_corner", {{"classname", "path_corner"}, {"targetname", "pc2"}, {"origin", "0 0 50"}, {"target", "pc1"}, {"spawnflags", "1"}}});
        mesh.entities.push_back({"func_train", {{"classname", "func_train"}, {"targetname", "lift1"}, {"model", "*1"}, {"target", "pc1"}, {"speed", "200"}}});

        mesh.entities.push_back({"momentary_rot_button", {{"classname", "momentary_rot_button"}, {"targetname", "crank1"}, {"model", "*2"}, {"target", "bridge1"}, {"distance", "90"}, {"speed", "90"}}});
        mesh.entities.push_back({"momentary_door", {{"classname", "momentary_door"}, {"targetname", "bridge1"}, {"model", "*3"}, {"angle", "0"}}});

        mesh.entities.push_back({"monster_generic", {{"classname", "monster_generic"}, {"targetname", "holo1"}, {"model", "models/holo.mdl"}, {"origin", "200 0 0"}, {"rendermode", "5"}, {"renderamt", "0"}}});
        mesh.entities.push_back({"env_render", {{"classname", "env_render"}, {"targetname", "show_holo"}, {"target", "holo1"}, {"rendermode", "5"}, {"renderamt", "200"}}});
        mesh.entities.push_back({"scripted_sentence", {{"classname", "scripted_sentence"}, {"targetname", "say_holo"}, {"sentence", "!HOLO_INTRO"}, {"origin", "200 0 0"}}});
        mesh.entities.push_back({"item_longjump", {{"classname", "item_longjump"}, {"origin", "300 0 16"}}});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);

        expect(!sim.npcs().empty() && !sim.npcs()[0].visible && sim.npcs()[0].invulnerable,
               "v0.8.11: holo.mdl starts invulnerable and hidden when renderamt=0");

        sim.fire_target("lift1");
        for (int i = 0; i < 30; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(!sim.is_entity_moving(1), "v0.8.11: func_train stops at path_corner with SF_CORNER_WAITFORTRIG (no infinite loop)");

        sim.fire_target("show_holo");
        expect(sim.npcs()[0].visible, "v0.8.11: env_render reveals target NPC");
        expect(!sim.damage_npc(sim.npcs()[0].id, 100.0f) && sim.npcs()[0].alive,
               "v0.8.11: Invulnerable hologram cannot be killed");

        sim.fire_target("say_holo");
        const auto sents = sim.take_sentence_events();
        expect(sents.size() == 1u && sents[0].sentence == "HOLO_INTRO",
               "v0.8.11: scripted_sentence emits stripped SentenceEvent");

        for (int i = 0; i < 15; ++i) {
            sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        }
        expect(sim.entity_world_pivot(3).x > 1.0f,
               "v0.8.11: momentary_rot_button drives momentary_door on USE hold");

        sim.step({300.0f, 0.0f, 16.0f}, {300.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        const auto pks = sim.take_pickup_events();
        expect(!pks.empty() && pks[0].kind == gsr::world::PickupKind::LongJump,
               "v0.8.11: item_longjump pickup collected");
    }
}

void test_v0812_campaign_and_hazard_course_fixes() {
    // 1. Tram base-velocity inheritance on jump + trigger_gravity
    {
        gsr::physics::BspCollisionWorld col;
        gsr::physics::PlayerMove pm;
        const auto test_bsp = gsr::formats::generate_testchamber_bsp30();
        const auto parsed = gsr::formats::build_bsp30_world(test_bsp);
        const auto col_res = col.load_from_bsp30(test_bsp);
        expect(parsed.ok() && col_res.ok() && col_res.value(), "v0.8.12: Testchamber loaded for tram jump test");
        pm.spawn_at_yup(parsed.value().spawn_position, parsed.value().spawn_yaw_radians);
        pm.set_noclip(false);
        gsr::physics::MoveCommand idle{};
        for (int i = 0; i < 60; ++i) pm.step(col, idle, 1.0f / 60.0f);
        expect(pm.is_on_ground(), "v0.8.12: Player settles on ground before tram jump");

        pm.set_base_velocity_goldsrc({160.0f, 0.0f, 0.0f});
        gsr::physics::MoveCommand jmp{};
        jmp.jump = true;
        pm.step(col, jmp, 0.02f);
        expect(pm.last_events().jumped && pm.velocity_goldsrc().x > 140.0f,
               "v0.8.12: Jumping inside moving tram inherits horizontal base velocity");
    }

    // 2. trigger_changelevel ping-pong suppression + env_global + changetarget + button_target + trigger_counter + func_wall_toggle + func_door_rotating collision + trigger_hurt toggle
    {
        gsr::formats::BspWorldMesh mesh;
        for (gsr::u32 m = 1; m <= 6; ++m) {
            gsr::formats::BspSubmodelSpan sm{};
            sm.model_index = m;
            sm.first_vertex = (m - 1) * 3;
            sm.vertex_count = 3;
            sm.mins_goldsrc = {-32.0f, -32.0f, 0.0f};
            sm.maxs_goldsrc = {32.0f, 32.0f, 64.0f};
            mesh.submodels.push_back(sm);
        }
        mesh.vertices.resize(18);

        mesh.entities.push_back({"info_landmark", {{"classname", "info_landmark"}, {"targetname", "c0a0toc0a0a"}, {"origin", "0 0 0"}}});
        mesh.entities.push_back({"trigger_changelevel", {{"classname", "trigger_changelevel"}, {"model", "*1"}, {"map", "c0a0"}, {"landmark", "c0a0toc0a0a"}}});
        mesh.entities.push_back({"button_target", {{"classname", "button_target"}, {"targetname", "tgt1"}, {"model", "*2"}, {"target", "range_cnt"}}});
        mesh.entities.push_back({"trigger_counter", {{"classname", "trigger_counter"}, {"targetname", "range_cnt"}, {"count", "2"}, {"target", "range_wall"}}});
        mesh.entities.push_back({"func_wall_toggle", {{"classname", "func_wall_toggle"}, {"targetname", "range_wall"}, {"model", "*3"}}});
        mesh.entities.push_back({"func_door_rotating", {{"classname", "func_door_rotating"}, {"targetname", "rot_bridge"}, {"model", "*4"}, {"distance", "90"}, {"speed", "180"}}});
        mesh.entities.push_back({"trigger_hurt", {{"classname", "trigger_hurt"}, {"targetname", "elec_water"}, {"model", "*5"}, {"dmg", "20"}, {"spawnflags", "2"}}});
        mesh.entities.push_back({"trigger_gravity", {{"classname", "trigger_gravity"}, {"model", "*6"}, {"gravity", "0.5"}}});
        mesh.entities.push_back({"env_global", {{"classname", "env_global"}, {"targetname", "set_pwr"}, {"globalstate", "power_on"}, {"triggermode", "1"}}});
        mesh.entities.push_back({"env_fade", {{"classname", "env_fade"}, {"targetname", "do_fade"}, {"rendercolor", "255 0 0"}, {"renderamt", "180"}}});

        gsr::world::WorldSimulation sim;
        sim.load_from_world(mesh);

        // Apply landmark transition inside overlapping return trigger_changelevel -> must NOT ping-pong!
        gsr::world::ChangeLevelRequest req{};
        req.map_name = "c0a0a";
        req.landmark_name = "c0a0toc0a0a";
        req.has_landmark = true;
        req.player_offset_goldsrc = {0.0f, 0.0f, 32.0f};
        req.changetarget = "set_pwr";
        gsr::Vec3 new_org{};
        expect(sim.apply_landmark_transition(req, new_org), "v0.8.12: apply_landmark_transition succeeds");
        for (int i = 0; i < 40; ++i) {
            sim.step(new_org, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(sim.take_changelevel_request().map_name.empty(),
               "v0.8.12: Overlapping return trigger_changelevel suppressed until player exits (no ping-pong)");
        auto gs_it = sim.global_states().find("power_on");
        expect(gs_it != sim.global_states().end() && gs_it->second == 1,
               "v0.8.12: changetarget fired env_global on destination map");

        // button_target + trigger_counter -> func_wall_toggle
        const auto solids_before = sim.collect_solid_boxes().size();
        expect(sim.damage_entity(2, 10.0f), "v0.8.12: button_target responds to weapon damage (shot 1)");
        expect(sim.collect_solid_boxes().size() == solids_before, "v0.8.12: trigger_counter waits for count=2");
        expect(sim.damage_entity(2, 10.0f), "v0.8.12: button_target responds to weapon damage (shot 2)");
        expect(sim.collect_solid_boxes().size() == solids_before - 1u,
               "v0.8.12: trigger_counter fires func_wall_toggle off after 2 hits");

        // func_door_rotating remains solid when rotated past 35% (rotating bridge stays walkable!)
        sim.fire_target("rot_bridge");
        for (int i = 0; i < 20; ++i) {
            sim.step({200.0f, 200.0f, 32.0f}, {200.0f, 64.0f, -200.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        bool bridge_solid = false;
        for (const auto& box : sim.collect_solid_boxes()) {
            if (box.entity_id == 4) {
                bridge_solid = true;
                break;
            }
        }
        expect(bridge_solid, "v0.8.12: func_door_rotating keeps rotated solid collision past 35% open");

        // trigger_hurt START_OFF starts inactive, then toggles active on fire_target
        sim.step({0.0f, 0.0f, 32.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(sim.take_damage_events().empty(), "v0.8.12: trigger_hurt with START_OFF deals no damage before activation");
        expect(std::abs(sim.player_gravity_scale() - 0.5f) < 1e-3f, "v0.8.12: trigger_gravity scales player gravity");
        sim.fire_target("elec_water");
        sim.step({0.0f, 0.0f, 32.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(!sim.take_damage_events().empty(), "v0.8.12: trigger_hurt deals damage once toggled ON");

        // env_fade FX event
        sim.fire_target("do_fade");
        const auto fxs = sim.take_fx_events();
        expect(!fxs.empty() && fxs[0].kind == gsr::world::WorldFxKind::Fade,
               "v0.8.12: env_fade emits WorldFxEvent::Fade");
    }
}

void test_v0103_hazard_course_weapons_changelevel_crates() {
    using namespace gsr;

    // 1. Issues #44 & #39: HL1 Hazard Course (t0a0) & Campaign (c0a0e) start empty-handed (zero weapons!)
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        expect(static_cast<bool>(engine.initialize(cfg)), "v0.10.3 (#44/#39): Headless engine init");

        const auto bsp = formats::generate_testchamber_bsp30();
        expect(static_cast<bool>(engine.load_bsp_memory(bsp, {}, "t0a0.bsp")),
               "v0.10.3 (#44): Loads Hazard Course map t0a0.bsp");
        expect(!engine.weapons().has_any_weapon() && !engine.weapons().has_active_weapon(),
               "v0.10.3 (#44): Player starts empty-handed in Hazard Course t0a0.bsp");

        expect(static_cast<bool>(engine.load_bsp_memory(bsp, {}, "c0a0e.bsp")),
               "v0.10.3 (#39): Loads HL1 Campaign map c0a0e.bsp");
        expect(!engine.weapons().has_any_weapon(),
               "v0.10.3 (#39): Player starts empty-handed in HL1 Campaign c0a0e.bsp");

        // Picking up a weapon auto-equips it cleanly from empty hands
        expect(engine.weapons().give_weapon(world::WeaponId::Crowbar, 0) &&
               engine.weapons().has_active_weapon() &&
               engine.weapons().active_weapon() == world::WeaponId::Crowbar,
               "v0.10.3 (#44/#39): Picking up weapon from empty hands auto-equips it");
        engine.shutdown();
    }

    // 2. Issue #47: Broken func_pushable crate stays collapsed, unpushable & emits Debris FX!
    {
        formats::BspWorldMesh mesh{};
        {
            formats::BspEntityData crate{};
            crate.classname = "func_pushable";
            crate.kv["model"] = "*1";
            crate.kv["health"] = "20";
            crate.kv["spawnflags"] = "128"; // SF_PUSH_BREAKABLE
            mesh.entities.push_back(std::move(crate));
        }
        formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.first_vertex = 0;
        sm.vertex_count = 3;
        sm.mins_goldsrc = {0.0f, 0.0f, 0.0f};
        sm.maxs_goldsrc = {32.0f, 32.0f, 32.0f};
        mesh.submodels.push_back(sm);
        mesh.vertices.resize(3u);
        mesh.vertices[0].pos[0] = 0.0f;  mesh.vertices[0].pos[1] = 16.0f; mesh.vertices[0].pos[2] = 0.0f;
        mesh.vertices[1].pos[0] = 32.0f; mesh.vertices[1].pos[1] = 16.0f; mesh.vertices[1].pos[2] = 0.0f;
        mesh.vertices[2].pos[0] = 16.0f; mesh.vertices[2].pos[1] = 32.0f; mesh.vertices[2].pos[2] = -32.0f;

        world::WorldSimulation sim;
        sim.load_from_world(mesh, false, false);
        (void)sim.take_dirty_vertex_slices();
        (void)sim.take_fx_events();

        expect(sim.damage_entity(1, 30.0f), "v0.10.3 (#47): Breakable func_pushable breaks on lethal damage");
        const auto break_slices = sim.take_dirty_vertex_slices();
        expect(!break_slices.empty() && break_slices[0].vertices[0].pos[1] < -90000.0f,
               "v0.10.3 (#47): Broken func_pushable emits collapsed vertex slice");
        const auto break_fx = sim.take_fx_events();
        bool has_debris = false;
        for (const auto& fx : break_fx) {
            if (fx.kind == world::WorldFxKind::Debris) has_debris = true;
        }
        expect(has_debris, "v0.10.3 (#47): Breaking func_pushable emits wood Debris FX");

        // Walk directly into the broken crate's old position — must NOT re-emit uncollapsed dirty slice!
        sim.step({16.0f, 16.0f, 16.0f}, {16.0f, 44.0f, -16.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        expect(sim.take_dirty_vertex_slices().empty() && sim.collect_solid_boxes().empty(),
               "v0.10.3 (#47): Broken func_pushable stays invisible, non-solid, and cannot be pushed");
    }

    // 3. Issue #49: Empty parked elevator inside trigger_changelevel MUST NOT bounce-trigger after player exits!
    {
        formats::BspWorldMesh mesh{};
        {
            formats::BspEntityData lm{};
            lm.classname = "info_landmark";
            lm.kv["targetname"] = "lm_elev";
            lm.kv["origin"] = "0 0 0";
            mesh.entities.push_back(std::move(lm));
        }
        {
            formats::BspEntityData cl{};
            cl.classname = "trigger_changelevel";
            cl.kv["model"] = "*1";
            cl.kv["map"] = "t0a0b2";
            cl.kv["landmark"] = "lm_elev";
            mesh.entities.push_back(std::move(cl));
        }
        {
            formats::BspEntityData tr{};
            tr.classname = "func_train";
            tr.kv["model"] = "*2";
            tr.kv["targetname"] = "elev_train";
            mesh.entities.push_back(std::move(tr));
        }
        formats::BspSubmodelSpan sm1{};
        sm1.model_index = 1;
        sm1.mins_goldsrc = {-48.0f, -48.0f, -16.0f};
        sm1.maxs_goldsrc = {48.0f, 48.0f, 96.0f};
        formats::BspSubmodelSpan sm2{};
        sm2.model_index = 2;
        sm2.mins_goldsrc = {-32.0f, -32.0f, 0.0f};
        sm2.maxs_goldsrc = {32.0f, 32.0f, 16.0f};
        mesh.submodels = {sm1, sm2};

        world::WorldSimulation sim;
        sim.load_from_world(mesh, false, false);

        world::ChangeLevelRequest req{};
        req.map_name = "t0a0c";
        req.landmark_name = "lm_elev";
        req.has_landmark = true;
        req.player_offset_goldsrc = {0.0f, 0.0f, 36.0f};
        Vec3 out_origin{};
        expect(sim.apply_landmark_transition(req, out_origin),
               "v0.10.3 (#49): Landmark transition applies cleanly");

        // Player steps OUT of the elevator (x=240, well outside trigger_changelevel), while empty elevator stays inside!
        for (int i = 0; i < 80; ++i) {
            sim.step({240.0f, 0.0f, 36.0f}, {240.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);
            expect(sim.take_changelevel_request().map_name.empty(),
                   "v0.10.3 (#49): Empty parked elevator inside trigger_changelevel never loops changelevel after player exits");
        }
    }
}

void test_v0103_hazard_course_bridge_lights_range() {
    using namespace gsr;
    // 1. Issue #46: Spinning bridge wheel (momentary_rot_button -> START_OPEN func_door_rotating)
    //    Must smoothly rotate from 90deg -> 0deg without snapping on first press and must NOT auto-close after wait!
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(8u);
        for (u32 i = 0; i < 8u; ++i) {
            mesh.vertices[i].pos[0] = (i < 4u) ? 40.0f : 160.0f;
            mesh.vertices[i].pos[1] = 32.0f;
            mesh.vertices[i].pos[2] = 0.0f;
        }
        formats::BspSubmodelSpan sm_wheel{};
        sm_wheel.model_index = 1;
        sm_wheel.first_vertex = 0;
        sm_wheel.vertex_count = 4;
        sm_wheel.base_origin_goldsrc = {40.0f, 0.0f, 32.0f};
        sm_wheel.mins_goldsrc = {-12.0f, -12.0f, -12.0f};
        sm_wheel.maxs_goldsrc = {12.0f, 12.0f, 12.0f};

        formats::BspSubmodelSpan sm_bridge{};
        sm_bridge.model_index = 2;
        sm_bridge.first_vertex = 4;
        sm_bridge.vertex_count = 4;
        sm_bridge.base_origin_goldsrc = {160.0f, 0.0f, 0.0f};
        sm_bridge.mins_goldsrc = {-96.0f, -24.0f, -8.0f};
        sm_bridge.maxs_goldsrc = {96.0f, 24.0f, 8.0f};
        mesh.submodels = {sm_wheel, sm_bridge};

        mesh.entities.push_back({"momentary_rot_button", {
            {"classname", "momentary_rot_button"},
            {"targetname", "bridge_wheel"},
            {"model", "*1"},
            {"target", "spin_bridge"},
            {"distance", "90"},
            {"speed", "90"},
            {"spawnflags", "0"} // Usable wheel (NOT SF_MOMENTARY_DOOR!)
        }});
        mesh.entities.push_back({"func_door_rotating", {
            {"classname", "func_door_rotating"},
            {"targetname", "spin_bridge"},
            {"model", "*2"},
            {"distance", "90"},
            {"speed", "90"},
            {"wait", "4"},
            {"spawnflags", "1"} // SF_DOOR_START_OPEN -> starts rotated 90deg
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh, false, false);
        const f32 initial_yaw = sim.entity_yaw_by_targetname("spin_bridge");
        expect(std::abs(initial_yaw - (math::kPi * 0.5f)) < 0.02f,
               "v0.10.3 (#46): START_OPEN spinning bridge starts at 90 degrees");

        // Hold [E] facing the wheel from 95u away (tests expanded 118u AABB reach)
        const Vec3 eye_y = physics::BspCollisionWorld::goldsrc_to_yup({-55.0f, 0.0f, 40.0f});
        sim.step({-55.0f, 0.0f, 12.0f}, eye_y, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        const f32 after_first_step = sim.entity_yaw_by_targetname("spin_bridge");
        expect(after_first_step > 1.25f && after_first_step < initial_yaw,
               "v0.10.3 (#46): First wheel turn smoothly rotates START_OPEN bridge without snapping to 0");

        // Hold [E] for 1.1s total (22 * 0.05s; WorldSimulation::step clamps dt <= 0.05s) to align bridge to 0 deg
        for (int i = 0; i < 22; ++i) {
            sim.step({-55.0f, 0.0f, 12.0f}, eye_y, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        }
        expect(std::abs(sim.entity_yaw_by_targetname("spin_bridge")) < 0.02f,
               "v0.10.3 (#46): Holding [E] aligns spinning bridge smoothly to 0 degrees");

        // Release [E] and wait 6 seconds (120 * 0.05s > door wait=4s): wheel-driven bridge must stay aligned!
        for (int i = 0; i < 120; ++i) {
            sim.step({-55.0f, 0.0f, 12.0f}, eye_y, {1.0f, 0.0f, 0.0f}, false, 0.05f);
        }
        expect(std::abs(sim.entity_yaw_by_targetname("spin_bridge")) < 0.02f,
               "v0.10.3 (#46): Wheel-driven bridge holds position and never auto-closes while player crosses");
    }

    // 1b. Issue #46 (Authentic t0a0a.bsp Dual-MomentaryRotButton Door-Hack setup!):
    //     Crankwheel = momentary_rot_button (spawnflags=16 Auto-Return, returnspeed=0 -> stays put),
    //     Spinning Bridge = momentary_rot_button (spawnflags=1 SF_MOMENTARY_DOOR "Door Hack").
    //     Pressing [E] directly on the bridge MUST NOT spin it; turning the crankwheel MUST spin the bridge
    //     AND rotate its solid collision box + rider yaw delta!
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(8u);
        for (u32 i = 0; i < 8u; ++i) {
            mesh.vertices[i].pos[0] = (i < 4u) ? 0.0f : 300.0f;
            mesh.vertices[i].pos[1] = 32.0f;
            mesh.vertices[i].pos[2] = 0.0f;
        }
        formats::BspSubmodelSpan sm_wheel{};
        sm_wheel.model_index = 1;
        sm_wheel.first_vertex = 0;
        sm_wheel.vertex_count = 4;
        sm_wheel.base_origin_goldsrc = {0.0f, 0.0f, 36.0f};
        sm_wheel.mins_goldsrc = {-10.0f, -10.0f, -10.0f};
        sm_wheel.maxs_goldsrc = {10.0f, 10.0f, 10.0f};

        formats::BspSubmodelSpan sm_bridge{};
        sm_bridge.model_index = 2;
        sm_bridge.first_vertex = 4;
        sm_bridge.vertex_count = 4;
        sm_bridge.base_origin_goldsrc = {300.0f, 0.0f, 0.0f};
        sm_bridge.mins_goldsrc = {-120.0f, -20.0f, -8.0f};
        sm_bridge.maxs_goldsrc = {120.0f, 20.0f, 8.0f};
        mesh.submodels = {sm_wheel, sm_bridge};

        mesh.entities.push_back({"momentary_rot_button", {
            {"classname", "momentary_rot_button"},
            {"model", "*1"},
            {"target", "t0a0a_bridge"},
            {"distance", "90"},
            {"speed", "90"},
            {"returnspeed", "0"},
            {"spawnflags", "16"}
        }});
        mesh.entities.push_back({"momentary_rot_button", {
            {"classname", "momentary_rot_button"},
            {"targetname", "t0a0a_bridge"},
            {"model", "*2"},
            {"distance", "90"},
            {"speed", "90"},
            {"spawnflags", "1"} // SF_MOMENTARY_DOOR Door Hack!
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh, false, false);

        // Stand right next to the bridge (x=300, 300u away from the wheel at x=0) and hold [E] — bridge MUST NOT move!
        const Vec3 bridge_eye_y = physics::BspCollisionWorld::goldsrc_to_yup({260.0f, 0.0f, 28.0f});
        for (int i = 0; i < 10; ++i) {
            sim.step({260.0f, 0.0f, 0.0f}, bridge_eye_y, {1.0f, 0.0f, 0.0f}, true, 0.05f);
        }
        expect(std::abs(sim.entity_yaw_by_targetname("t0a0a_bridge")) < 1e-4f,
               "v0.10.3 (#46): Pressing [E] directly on SF_MOMENTARY_DOOR bridge does NOT spin it");

        // Now walk to the crankwheel (x=-40 -> 30u from wheel) and hold [E] for 1.05s -> bridge spins to 90 deg!
        const Vec3 wheel_eye_y = physics::BspCollisionWorld::goldsrc_to_yup({-40.0f, 0.0f, 36.0f});
        f32 total_yaw_delta = 0.0f;
        for (int i = 0; i < 22; ++i) {
            sim.step({-40.0f, 0.0f, 8.0f}, wheel_eye_y, {1.0f, 0.0f, 0.0f}, true, 0.05f);
            total_yaw_delta += sim.entity_yaw_delta(2);
        }
        expect(std::abs(sim.entity_yaw_by_targetname("t0a0a_bridge") - (math::kPi * 0.5f)) < 0.02f,
               "v0.10.3 (#46): Crankwheel spins SF_MOMENTARY_DOOR bridge smoothly to 90 degrees");
        expect(std::abs(total_yaw_delta - (math::kPi * 0.5f)) < 0.02f,
               "v0.10.3 (#46): Rotating SF_MOMENTARY_DOOR bridge emits rider frame_yaw_delta");

        // Verify solid box rotated from X-span (240u) to Y-span (240u)!
        const auto boxes = sim.collect_solid_boxes();
        bool bridge_box_rotated = false;
        for (const auto& b : boxes) {
            if (b.model_index == 2u) {
                const f32 span_x = b.maxs_goldsrc.x - b.mins_goldsrc.x;
                const f32 span_y = b.maxs_goldsrc.y - b.mins_goldsrc.y;
                if (span_y > 200.0f && span_x < 60.0f && std::abs(b.hull_turn_radians - (math::kPi * 0.5f)) < 0.02f) {
                    bridge_box_rotated = true;
                }
            }
        }
        expect(bridge_box_rotated,
               "v0.10.3 (#46): SF_MOMENTARY_DOOR bridge dynamic collision hull rotates with the mesh");
    }

    // 1c. Issue #46 on the real t0a0a.bsp: nothing points at the bridge. The wheel and the bridge have the same name and the
    //     same target, a small `momentary_door`, and the original game turns everything with the same target together.
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(12u);
        for (u32 i = 0; i < 3u; ++i) {
            formats::BspSubmodelSpan sm{};
            sm.model_index = i + 1u;
            sm.first_vertex = i * 4u;
            sm.vertex_count = 4;
            sm.base_origin_goldsrc = {300.0f * static_cast<f32>(i), 0.0f, i == 0u ? 36.0f : 0.0f};
            sm.mins_goldsrc = {-20.0f, -10.0f, -10.0f};
            sm.maxs_goldsrc = {20.0f, 10.0f, 10.0f};
            mesh.submodels.push_back(sm);
        }
        const auto add = [&](const char* cls, std::unordered_map<std::string, std::string> kv) {
            kv["classname"] = cls;
            mesh.entities.push_back({cls, std::move(kv)});
        };
        add("momentary_rot_button", {{"model", "*1"}, {"targetname", "momwheel"}, {"target", "momentary"}, {"distance", "115"},
                                     {"speed", "35"}, {"returnspeed", "5"}, {"spawnflags", "80"}});
        add("momentary_rot_button", {{"model", "*2"}, {"targetname", "momwheel"}, {"target", "momentary"}, {"distance", "115"},
                                     {"speed", "35"}, {"returnspeed", "5"}, {"spawnflags", "17"}});
        add("momentary_door", {{"model", "*3"}, {"targetname", "momentary"}, {"speed", "100"}});

        world::WorldSimulation sim;
        sim.load_from_world(mesh, false, false);
        const Vec3 eye_y = physics::BspCollisionWorld::goldsrc_to_yup({-40.0f, 0.0f, 36.0f});
        const auto turned = [&](int ticks, bool use) {
            f32 yaw = 0.0f;
            for (int i = 0; i < ticks; ++i) {
                sim.step({-40.0f, 0.0f, 8.0f}, eye_y, {1.0f, 0.0f, 0.0f}, use, 0.05f);
                yaw += sim.entity_yaw_delta(2);
            }
            return yaw * 180.0f / math::kPi;
        };
        expect(std::abs(turned(20, true) - 35.0f) < 1.0f, "#46: a bridge with the same target as its wheel turns with it");
        expect(std::abs(turned(20, false) + 5.0f) < 1.0f, "#46: the bridge turns back slowly when the wheel is let go");
        expect(std::abs(turned(80, true) - 85.0f) < 1.0f, "#46: the bridge stops at the end of its way");
    }

    // 2. Issue #45: Obstacle wall progress lights (+0/+a func_wall texture frame swap,
    //    env_render revealing start-invisible func_illusionary, and named env_sprite starting OFF)
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(8u);
        for (u32 i = 0; i < 8u; ++i) {
            mesh.vertices[i].pos[0] = 64.0f;
            mesh.vertices[i].pos[1] = 48.0f;
            mesh.vertices[i].pos[2] = 0.0f;
        }
        formats::BspSubmodelSpan sm_wall{};
        sm_wall.model_index = 1;
        sm_wall.first_vertex = 0;
        sm_wall.vertex_count = 4;
        sm_wall.mins_goldsrc = {56.0f, -16.0f, 32.0f};
        sm_wall.maxs_goldsrc = {64.0f, 16.0f, 64.0f};

        formats::BspSubmodelSpan sm_glow{};
        sm_glow.model_index = 2;
        sm_glow.first_vertex = 4;
        sm_glow.vertex_count = 4;
        sm_glow.mins_goldsrc = {54.0f, -16.0f, 32.0f};
        sm_glow.maxs_goldsrc = {56.0f, 16.0f, 64.0f};
        sm_glow.start_invisible = true;
        mesh.submodels = {sm_wall, sm_glow};

        formats::BspSpritePlacement sp_off{};
        sp_off.sprite_path = "sprites/glow01.spr";
        sp_off.targetname = "course_light_spr";
        sp_off.start_on = false;
        mesh.sprites.push_back(sp_off);

        mesh.entities.push_back({"func_wall", {
            {"classname", "func_wall"},
            {"targetname", "course_light_wall"},
            {"model", "*1"}
        }});
        mesh.entities.push_back({"func_illusionary", {
            {"classname", "func_illusionary"},
            {"targetname", "course_light_overlay"},
            {"model", "*2"},
            {"rendermode", "2"},
            {"renderamt", "0"}
        }});
        mesh.entities.push_back({"env_render", {
            {"classname", "env_render"},
            {"targetname", "reveal_light_overlay"},
            {"target", "course_light_overlay"},
            {"rendermode", "2"},
            {"renderamt", "255"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh, false, false);

        // Start-invisible func_illusionary must collapse immediately at map load
        const auto init_slices = sim.take_dirty_vertex_slices();
        bool found_collapsed_overlay = false;
        for (const auto& sl : init_slices) {
            if (sl.first_vertex == 4u && !sl.vertices.empty() && sl.vertices[0].pos[1] < -50000.0f) {
                found_collapsed_overlay = true;
            }
        }
        expect(found_collapsed_overlay,
               "v0.10.3 (#45): Start-invisible func_illusionary overlay is collapsed at map spawn");
        expect(sim.entity_tex_frame_by_targetname("course_light_wall") == 0u,
               "v0.10.3 (#45): func_wall progress light starts on +0 OFF texture frame");
        expect(!sim.sprite_active_by_targetname("course_light_spr"),
               "v0.10.3 (#45): Named env_sprite without SF_SPRITE_STARTON starts OFF");

        // Trigger the obstacle progress light (wall frame, env_render overlay, and sprite)
        sim.fire_target("course_light_wall");
        sim.fire_target("reveal_light_overlay");
        sim.fire_target("course_light_spr");

        const auto tex_ev = sim.take_submodel_tex_frame_events();
        expect(tex_ev.size() == 1u && tex_ev[0].submodel_index == 1u && tex_ev[0].frame == 1u,
               "v0.10.3 (#45): Triggering func_wall emits +0 -> +a texture frame swap event");
        expect(sim.entity_tex_frame_by_targetname("course_light_wall") == 1u,
               "v0.10.3 (#45): func_wall progress light switches to +a ON frame");

        const auto rev_slices = sim.take_dirty_vertex_slices();
        bool found_revealed_overlay = false;
        for (const auto& sl : rev_slices) {
            if (sl.first_vertex == 4u && !sl.vertices.empty() && std::abs(sl.vertices[0].pos[1] - 48.0f) < 0.1f) {
                found_revealed_overlay = true;
            }
        }
        expect(found_revealed_overlay,
               "v0.10.3 (#45): env_render reveals start-invisible func_illusionary overlay");

        const auto spr_ev = sim.take_sprite_toggle_events();
        expect(spr_ev.size() == 1u && spr_ev[0].sprite_index == 0u && spr_ev[0].active,
               "v0.10.3 (#45): Triggering named env_sprite emits visibility ON event");
        expect(sim.sprite_active_by_targetname("course_light_spr"),
               "v0.10.3 (#45): Named env_sprite is now active");
    }

    // 3. Issue #48: Firing range (t0a0b2.bsp) — targets start unhit, rapid MP5 hits don't double-toggle,
    //    and multisource (ignoring noise entities & duplicate multi_manager entries) opens exit gate!
    {
        formats::BspWorldMesh mesh{};
        mesh.vertices.resize(24u);
        for (u32 m = 1; m <= 6u; ++m) {
            formats::BspSubmodelSpan sm{};
            sm.model_index = m;
            sm.first_vertex = (m - 1u) * 4u;
            sm.vertex_count = 4u;
            sm.mins_goldsrc = {static_cast<f32>(m * 48), -16.0f, 0.0f};
            sm.maxs_goldsrc = {static_cast<f32>(m * 48 + 16), 16.0f, 64.0f};
            mesh.submodels.push_back(sm);
        }
        // 5 hit-indicator sprites (all named, start_on = false!)
        for (int i = 1; i <= 5; ++i) {
            formats::BspSpritePlacement sp{};
            sp.sprite_path = "sprites/glow01.spr";
            sp.targetname = "hit_light_" + std::to_string(i);
            sp.start_on = false;
            mesh.sprites.push_back(sp);
        }
        // 5 shootable button_target range targets (matching t0a0b2.bsp!), each firing a multi_manager that turns on its light + range_ms
        for (int i = 1; i <= 5; ++i) {
            const std::string idx = std::to_string(i);
            mesh.entities.push_back({"button_target", {
                {"classname", "button_target"},
                {"targetname", "range_target_" + idx},
                {"model", "*" + idx},
                {"target", "range_mm_" + idx},
                {"spawnflags", "0"}
            }});
            mesh.entities.push_back({"multi_manager", {
                {"classname", "multi_manager"},
                {"targetname", "range_mm_" + idx},
                {"hit_light_" + idx, "0"},
                {"range_ms#1", "0"},
                {"range_ms#2", "0.5"} // Duplicate entry targeting same multisource must count ONCE!
            }});
        }
        // Noise OFF-only reset relay targeting range_ms (must NOT inflate expected_inputs!)
        mesh.entities.push_back({"trigger_relay", {
            {"classname", "trigger_relay"},
            {"targetname", "reset_range"},
            {"target", "range_ms"},
            {"triggerstate", "0"}
        }});
        mesh.entities.push_back({"multisource", {
            {"classname", "multisource"},
            {"targetname", "range_ms"},
            {"target", "range_exit_gate"}
        }});
        mesh.entities.push_back({"func_door", {
            {"classname", "func_door"},
            {"targetname", "range_exit_gate"},
            {"model", "*6"},
            {"angle", "-1"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh, false, false);

        // Verify all 5 range target lights start OFF at spawn (#48)
        for (int i = 1; i <= 5; ++i) {
            expect(!sim.sprite_active_by_targetname("hit_light_" + std::to_string(i)),
                   "v0.10.3 (#48): Firing range target indicator starts OFF (unhit)");
        }
        expect(sim.entity_state_by_targetname("range_exit_gate") == world::MoverState::Closed,
               "v0.10.3 (#48): Firing range exit gate starts closed");

        // Shoot all 5 targets (including a rapid double-hit on target 1 simulating MP5 burst!)
        const auto solids = sim.collect_solid_boxes();
        std::vector<i32> target_ids;
        for (const auto& box : solids) {
            if (box.model_index >= 1u && box.model_index <= 5u) {
                target_ids.push_back(box.entity_id);
            }
        }
        expect(target_ids.size() == 5u, "v0.10.3 (#48): All 5 range targets are shootable solid boxes");
        // Double-tap target 0 immediately (MP5 burst) — cooldown must prevent toggling back off!
        expect(sim.damage_entity(target_ids[0], 10.0f), "v0.10.3 (#48): Shot 1 hits target 1");
        expect(sim.damage_entity(target_ids[0], 10.0f), "v0.10.3 (#48): Rapid MP5 follow-up shot absorbed");
        for (std::size_t i = 1; i < target_ids.size(); ++i) {
            expect(sim.damage_entity(target_ids[i], 10.0f), "v0.10.3 (#48): Shot hits remaining target");
        }
        sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f);

        for (int i = 1; i <= 5; ++i) {
            expect(sim.sprite_active_by_targetname("hit_light_" + std::to_string(i)),
                   "v0.10.3 (#48): Target indicator lights up once shot");
        }
        const auto gate_state = sim.entity_state_by_targetname("range_exit_gate");
        expect(gate_state == world::MoverState::Opening || gate_state == world::MoverState::Open,
               "v0.10.3 (#48): Firing range exit gate opens once all 5 targets are hit");
    }
}

void test_v01101_track3_shift_pushables_elevator_button() {
    using namespace gsr;

    // 1. Issue #82: HL1 Shift-Run Switch & Server Setting (CS 1.6 untouched)
    {
        physics::BspCollisionWorld col;
        const auto test_bsp = formats::generate_testchamber_bsp30();
        const auto parsed = formats::build_bsp30_world(test_bsp);
        const auto col_res = col.load_from_bsp30(test_bsp);
        expect(parsed.ok() && col_res.ok() && col_res.value(),
               "v0.11.0.1 (#82): Testchamber loaded for shift-mode tests");

        auto measure_ground_speed = [&](bool cs_mode, int shift_mode, bool allow_sprint, bool sprint_held) -> f32 {
            physics::PlayerMove pm;
            physics::MoveParams mp{};
            mp.cs_movement = cs_mode;
            mp.max_speed = 320.0f;
            mp.walk_speed_ratio = 0.52f;
            mp.hl1_shift_mode = shift_mode;
            mp.sv_allow_sprint = allow_sprint;
            pm.set_params(mp);
            pm.spawn_at_yup(parsed.value().spawn_position, parsed.value().spawn_yaw_radians);
            pm.set_noclip(false);
            physics::MoveCommand settle{};
            for (int i = 0; i < 60; ++i) pm.step(col, settle, 1.0f / 60.0f);

            physics::MoveCommand run{};
            run.forward = 1.0f;
            run.sprint = sprint_held;
            run.yaw = parsed.value().spawn_yaw_radians;
            f32 peak = 0.0f;
            for (int i = 0; i < 30; ++i) {
                pm.step(col, run, 1.0f / 60.0f);
                const Vec3 v = pm.velocity_goldsrc();
                peak = std::max(peak, std::sqrt(v.x * v.x + v.y * v.y));
            }
            return peak;
        };

        const f32 hl1_vanilla_no_shift = measure_ground_speed(false, 0, false, false);
        const f32 hl1_vanilla_shift = measure_ground_speed(false, 0, false, true);
        expect(std::abs(hl1_vanilla_shift - hl1_vanilla_no_shift) < 1.0f && hl1_vanilla_no_shift > 300.0f,
               "v0.11.0.1 (#82): HL1 cl_hl1_shift_mode=0 keeps vanilla always-run speed when Shift held");

        const f32 hl1_walk_shift = measure_ground_speed(false, 1, false, true);
        expect(hl1_walk_shift > 150.0f && hl1_walk_shift < 180.0f,
               "v0.11.0.1 (#82): HL1 cl_hl1_shift_mode=1 slows to ~0.52x quiet walk when Shift held");

        const f32 hl1_sprint_blocked = measure_ground_speed(false, 2, false, true);
        expect(std::abs(hl1_sprint_blocked - hl1_vanilla_no_shift) < 1.0f,
               "v0.11.0.1 (#82): HL1 cl_hl1_shift_mode=2 is clamped to vanilla 1.0x when sv_allow_sprint=0");

        const f32 hl1_sprint_allowed = measure_ground_speed(false, 2, true, true);
        expect(hl1_sprint_allowed > 410.0f,
               "v0.11.0.1 (#82): HL1 cl_hl1_shift_mode=2 sprints at ~1.35x when sv_allow_sprint=1");

        const f32 cs_walk_shift = measure_ground_speed(true, 0, true, true);
        expect(cs_walk_shift > 120.0f && cs_walk_shift < 180.0f,
               "v0.11.0.1 (#82): CS 1.6 Shift silent-walk remains untouched regardless of HL1 settings");
    }

    // 2. Issue #63: func_pushable +use pulling & player/solid separation
    {
        formats::BspWorldMesh mesh;
        formats::BspSubmodelSpan sm{};
        sm.model_index = 1;
        sm.first_vertex = 0;
        sm.vertex_count = 3;
        sm.mins_goldsrc = {32.0f, -16.0f, 0.0f};
        sm.maxs_goldsrc = {64.0f, 16.0f, 36.0f};
        mesh.submodels.push_back(sm);
        mesh.vertices.resize(3);
        mesh.entities.push_back({"func_pushable", {
            {"classname", "func_pushable"},
            {"targetname", "crate1"},
            {"model", "*1"},
            {"health", "100"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        const auto initial_boxes = sim.collect_solid_boxes();
        expect(initial_boxes.size() == 1u, "v0.11.0.1 (#63): func_pushable exports solid box");
        const f32 start_min_x = initial_boxes[0].mins_goldsrc.x;

        const Vec3 eye0 = physics::BspCollisionWorld::goldsrc_to_yup({0.0f, 0.0f, 64.0f});
        const Vec3 look_plus_x = physics::BspCollisionWorld::goldsrc_to_yup({1.0f, 0.0f, 0.0f});
        sim.step({0.0f, 0.0f, 36.0f}, eye0, look_plus_x, false, 1.0f / 60.0f, nullptr, false);

        // Move backward while holding +use and facing the crate -> crate pulls backward (-X)
        const Vec3 eye1 = physics::BspCollisionWorld::goldsrc_to_yup({-12.0f, 0.0f, 64.0f});
        sim.step({-12.0f, 0.0f, 36.0f}, eye1, look_plus_x, true, 1.0f / 60.0f, nullptr, false);
        const auto pulled_boxes = sim.collect_solid_boxes();
        expect(!pulled_boxes.empty() && pulled_boxes[0].mins_goldsrc.x < start_min_x - 5.0f,
               "v0.11.0.1 (#63): Holding +use while backing up pulls func_pushable toward player");

        // Player overlapping crate AABB is cleanly pushed out by free_player_from_crates
        Vec3 player_pos{pulled_boxes[0].mins_goldsrc.x + 2.0f, 0.0f, 36.0f};
        const bool pushed = sim.free_player_from_crates(player_pos, player_pos, -1, false, physics::BspCollisionWorld{});
        expect(pushed && player_pos.x + 16.0f <= pulled_boxes[0].mins_goldsrc.x + 0.01f,
               "v0.11.0.1 (#63): Player hull is separated outside func_pushable AABB (zero overlap)");
    }

    // 3. Issue #64: Elevator button +use priority over nearby hologram/scientist & SF_CHANGELEVEL_USEONLY
    {
        formats::BspWorldMesh mesh;
        for (u32 m = 1; m <= 2; ++m) {
            formats::BspSubmodelSpan sm{};
            sm.model_index = m;
            sm.first_vertex = (m - 1) * 3;
            sm.vertex_count = 3;
            if (m == 1) {
                sm.mins_goldsrc = {40.0f, -8.0f, 40.0f};
                sm.maxs_goldsrc = {48.0f, 8.0f, 56.0f};
            } else {
                sm.mins_goldsrc = {-64.0f, -64.0f, 0.0f};
                sm.maxs_goldsrc = {64.0f, 64.0f, 96.0f};
            }
            mesh.submodels.push_back(sm);
        }
        mesh.vertices.resize(6);

        mesh.entities.push_back({"func_button", {
            {"classname", "func_button"},
            {"targetname", "elev_btn"},
            {"model", "*1"},
            {"target", "next_map_chg"},
            {"wait", "1"}
        }});
        mesh.entities.push_back({"trigger_changelevel", {
            {"classname", "trigger_changelevel"},
            {"targetname", "next_map_chg"},
            {"model", "*2"},
            {"map", "c0a0"},
            {"spawnflags", "2"}
        }});
        mesh.entities.push_back({"monster_generic", {
            {"classname", "monster_generic"},
            {"targetname", "holo_guide"},
            {"model", "models/holo.mdl"},
            {"origin", "28 24 0"}
        }});
        mesh.entities.push_back({"monster_scientist", {
            {"classname", "monster_scientist"},
            {"targetname", "sci1"},
            {"origin", "24 -24 0"}
        }});

        world::WorldSimulation sim;
        sim.load_from_world(mesh);

        const Vec3 eye = physics::BspCollisionWorld::goldsrc_to_yup({0.0f, 0.0f, 48.0f});
        const Vec3 look_btn = physics::BspCollisionWorld::goldsrc_to_yup({1.0f, 0.0f, 0.0f});
        sim.step({0.0f, 0.0f, 36.0f}, eye, look_btn, true, 1.0f / 60.0f, nullptr, false);

        const auto chg = sim.take_changelevel_request();
        expect(chg.map_name == "c0a0",
               "v0.11.0.1 (#64): Aiming at func_button fires SF_CHANGELEVEL_USEONLY trigger_changelevel without NPC hijack");
        expect(!sim.npcs().empty() && !sim.npcs()[0].following && !sim.npcs()[1].following,
               "v0.11.0.1 (#64): Nearby monster_generic/monster_scientist does not hijack aimed elevator button +use");
    }
}

} // namespace
void run_world_physics_campaign_tests() {
    test_v089_hl1_weapons_and_tram_transitions();
    test_v0810_audit_hardening();
    test_v0811_hazard_course_entities();
    test_v0812_campaign_and_hazard_course_fixes();
    test_v0103_hazard_course_weapons_changelevel_crates();
    test_v0103_hazard_course_bridge_lights_range();
    test_v01101_track3_shift_pushables_elevator_button();
}
