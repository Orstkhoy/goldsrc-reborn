#include "test_harness.hpp"

#include "gsr/ai/personality.hpp"
#include "gsr/audio/audio_dsp.hpp"
#include <filesystem>
#include <fstream>
#include "gsr/formats/bsp30.hpp"
#include "gsr/net/server.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/rhi/rhi_device.hpp"
#include "gsr/runtime/engine.hpp"
#include "gsr/ui/hud_renderer.hpp"
#include "gsr/world/cs_match.hpp"
#include "gsr/world/mod_weapons.hpp"
#include "gsr/world/world_simulation.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace {

using namespace gsr;

// Minimal BSP30 binary with a solid floor below z = 0 (z < 0 => CONTENTS_SOLID, z >= 0 => CONTENTS_EMPTY)
// and an optional solid vertical wall slab x in [wall_min_x, wall_max_x] when has_wall == true.
std::vector<u8> make_floor_and_optional_wall_bsp30(bool has_wall = false, f32 wall_min_x = 100.0f, f32 wall_max_x = 116.0f) {
    struct BspHeader {
        i32 version;
        struct { i32 offset; i32 length; } lumps[15];
    };
    struct BspPlaneRaw { f32 normal[3]; f32 dist; i32 type; };
    struct BspNodeRaw { i32 planenum; i16 children[2]; i16 mins[3]; i16 maxs[3]; u16 first_face; u16 num_faces; };
    struct BspLeafRaw { i32 contents; i32 visofs; i16 mins[3]; i16 maxs[3]; u16 first_mark; u16 num_mark; u8 ambient[4]; };
    struct BspClipNodeRaw { i32 planenum; i16 children[2]; };
    struct BspModelRaw { f32 mins[3]; f32 maxs[3]; f32 origin[3]; i32 headnode[4]; i32 visleafs; i32 first_face; i32 num_faces; };

    std::vector<u8> buf(sizeof(BspHeader), 0u);
    auto append_lump = [&](BspHeader& hdr, int idx, const void* data, std::size_t size) {
        hdr.lumps[idx].offset = static_cast<i32>(buf.size());
        hdr.lumps[idx].length = static_cast<i32>(size);
        const auto* p = static_cast<const u8*>(data);
        buf.insert(buf.end(), p, p + size);
    };

    BspHeader hdr{};
    hdr.version = 30;

    BspPlaneRaw planes[5]{
        {{0.0f, 0.0f, 1.0f}, 0.0f, 2},        // plane 0: z = 0 floor (Hull 0 point)
        {{1.0f, 0.0f, 0.0f}, wall_min_x, 0},  // plane 1: x = wall_min_x
        {{1.0f, 0.0f, 0.0f}, wall_max_x, 0},  // plane 2: x = wall_max_x
        {{0.0f, 0.0f, 1.0f}, 36.0f, 2},       // plane 3: z = 36 floor (Hull 1 standing center)
        {{0.0f, 0.0f, 1.0f}, 18.0f, 2},       // plane 4: z = 18 floor (Hull 3 crouched center)
    };
    append_lump(hdr, 1 /*LUMP_PLANES*/, planes, sizeof(planes));

    BspNodeRaw nodes[3]{};
    nodes[0].planenum = 0;
    nodes[0].children[0] = has_wall ? 1 : -2;
    nodes[0].children[1] = -3;
    nodes[1].planenum = 1;
    nodes[1].children[0] = 2;
    nodes[1].children[1] = -2;
    nodes[2].planenum = 2;
    nodes[2].children[0] = -2;
    nodes[2].children[1] = -3;
    append_lump(hdr, 5 /*LUMP_NODES*/, nodes, sizeof(nodes));

    BspClipNodeRaw clips[5]{};
    clips[0].planenum = 3; // Hull 1 standing floor at z = 36
    clips[0].children[0] = has_wall ? 1 : -1;
    clips[0].children[1] = -2;
    clips[1].planenum = 1;
    clips[1].children[0] = 2;
    clips[1].children[1] = -1;
    clips[2].planenum = 2;
    clips[2].children[0] = -1;
    clips[2].children[1] = -2;
    clips[3].planenum = 4; // Hull 3 crouched floor at z = 18
    clips[3].children[0] = has_wall ? 1 : -1;
    clips[3].children[1] = -2;
    clips[4].planenum = 0; // Hull 2 fallback
    clips[4].children[0] = -1;
    clips[4].children[1] = -2;
    append_lump(hdr, 9 /*LUMP_CLIPNODES*/, clips, sizeof(clips));

    BspLeafRaw leafs[3]{};
    leafs[0].contents = -2;
    leafs[1].contents = -1;
    leafs[2].contents = -2;
    append_lump(hdr, 10 /*LUMP_LEAFS*/, leafs, sizeof(leafs));

    BspModelRaw mdl{};
    mdl.mins[0] = -4096.0f; mdl.mins[1] = -4096.0f; mdl.mins[2] = -512.0f;
    mdl.maxs[0] =  4096.0f; mdl.maxs[1] =  4096.0f; mdl.maxs[2] = 2048.0f;
    mdl.headnode[0] = 0; mdl.headnode[1] = 0; mdl.headnode[2] = 4; mdl.headnode[3] = 3;
    append_lump(hdr, 14 /*LUMP_MODELS*/, &mdl, sizeof(mdl));

    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    return buf;
}

// #96: Procedural 128x64 blood decal tiles + CS 1.6 bullet tagging velocity slowdown + headshot/kevlar/flesh sounds
void test_issue96_blood_atlas_tagging_and_hit_audio() {
    u32 dw = 0u, dh = 0u;
    const auto rgba = rhi::build_procedural_decal_atlas_rgba8(dw, dh);
    expect(dw == 128u && dh == 128u && rgba.size() == 128u * 128u * 4u,
           "v0.11.4 (#96): Procedural decal atlas expanded to 128x128 RGBA8 (4x4 tiles)");

    auto pixel = [&](u32 x, u32 y) {
        const std::size_t idx = (static_cast<std::size_t>(y) * dw + x) * 4u;
        return std::array<u8, 4>{rgba[idx], rgba[idx + 1u], rgba[idx + 2u], rgba[idx + 3u]};
    };
    const auto blood_std = pixel(80u, 16u);
    const auto blood_hs  = pixel(112u, 16u);
    expect(blood_std[3] >= 180u && blood_std[0] > blood_std[1] * 3u && blood_std[0] > blood_std[2] * 3u,
           "v0.11.2 (#96): Blood decal tile (2,0) has opaque crimson splatter core");
    expect(blood_hs[3] >= 200u && blood_hs[0] > blood_hs[1] * 3u,
           "v0.11.2 (#96): Heavy arterial headshot blood tile (3,0) has opaque crimson core");

    // Verify CS 1.6 bullet tagging slowdown + kevlar/headshot/flesh hit sounds
    world::CsMatchSystem match;
    match.set_deathmatch_mode(false);
    const i32 bid = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
    auto* bot = const_cast<world::CsBot*>(&match.bots().front());
    bot->health = 100.0f;
    bot->armor = 100.0f;
    bot->has_helmet = false;
    bot->vel_g = {220.0f, 0.0f, 0.0f};

    world::CsMatchEvents ev_body{};
    (void)match.damage_bot(bid, 28.0f, false, "Player", "M4A1", ev_body, 0.70f, world::kCsTeamCT);
    expect(bot->vel_g.x < 145.0f && bot->vel_g.x > 60.0f,
           "v0.11.2 (#96): Body hit applies CS 1.6 horizontal tagging velocity slowdown");
    bool saw_kevlar_snd = false;
    for (const auto& s : ev_body.sounds) {
        if (s.sound_path == "player/bhit_kevlar-1.wav") saw_kevlar_snd = true;
    }
    expect(saw_kevlar_snd, "v0.11.2 (#96): Armored body shot plays player/bhit_kevlar-1.wav");

    world::CsMatchEvents ev_hs{};
    (void)match.damage_bot(bid, 30.0f, true, "Player", "USP", ev_hs, 0.50f, world::kCsTeamCT);
    bool saw_hs_snd = false;
    for (const auto& s : ev_hs.sounds) {
        if (s.sound_path.rfind("player/headshot", 0) == 0) saw_hs_snd = true;
    }
    expect(saw_hs_snd, "v0.11.2 (#96): Unhelmeted headshot plays player/headshot1..3.wav");
}

// #92 & #89: CS 1.6 round-end bot respawn (no PlayerMove snapback to corpse/CT spawn) + strict team spawn separation
void test_issue92_and_89_round_respawn_and_team_spawns() {
    const auto bsp_bytes = make_floor_and_optional_wall_bsp30(false);
    physics::BspCollisionWorld col;
    expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.11.2 (#92/#89): Floor BSP collision builds");

    formats::BspWorldMesh mesh;
    // CT spawns around X = -600, T spawns around X = +600
    mesh.entities.push_back({"info_player_start", {{"classname", "info_player_start"}, {"origin", "-600 0 36"}, {"angles", "0 0 0"}}});
    mesh.entities.push_back({"info_player_start", {{"classname", "info_player_start"}, {"origin", "-600 96 36"}, {"angles", "0 0 0"}}});
    mesh.entities.push_back({"info_player_start", {{"classname", "info_player_start"}, {"origin", "-600 -96 36"}, {"angles", "0 0 0"}}});
    mesh.entities.push_back({"info_player_deathmatch", {{"classname", "info_player_deathmatch"}, {"origin", "600 0 36"}, {"angles", "0 180 0"}}});
    mesh.entities.push_back({"info_player_deathmatch", {{"classname", "info_player_deathmatch"}, {"origin", "600 96 36"}, {"angles", "0 180 0"}}});
    mesh.entities.push_back({"info_player_deathmatch", {{"classname", "info_player_deathmatch"}, {"origin", "600 -96 36"}, {"angles", "0 180 0"}}});

    world::CsMatchSystem match;
    match.set_deathmatch_mode(false);
    match.load_from_world(mesh);
    const i32 ct_id = match.add_bot(world::kCsTeamCT, world::kCsTeamCT, true);
    const i32 t_id  = match.add_bot(world::kCsTeamT,  world::kCsTeamCT, true);
    expect(ct_id > 0 && t_id > 0, "v0.11.2 (#89): Spawned CT and T bots");

    // Verify initial team spawn separation (#89)
    for (const auto& b : match.bots()) {
        if (b.team == world::kCsTeamCT) {
            expect(b.pos_g.x < -400.0f, "v0.11.2 (#89): CT bot spawns exclusively on info_player_start");
        } else {
            expect(b.pos_g.x > 400.0f, "v0.11.2 (#89): T bot spawns exclusively on info_player_deathmatch");
        }
    }

    // Step live ticks so embedded PlayerMove syncs, then simulate T bot pushing onto CT spawn (-580, 12, 36)
    // and CT bot dying at (-590, 0, 36) at end of Round 1 (#92 + #89 reproduction!).
    world::CsMatchEvents ev{};
    match.step_bots(col, {-600.0f, 0.0f, 36.0f}, {-600.0f, 0.0f, 64.0f}, world::kCsTeamCT, true, false, 0.05f, ev);
    for (auto& b : const_cast<std::vector<world::CsBot>&>(match.bots())) {
        if (b.team == world::kCsTeamT) {
            b.pos_g = {-580.0f, 12.0f, 36.0f};
            b.player_move.spawn_at_yup(physics::BspCollisionWorld::goldsrc_to_yup({-580.0f, 12.0f, 64.0f}), 0.0f);
            b.player_move_synced = true;
        } else {
            (void)match.damage_bot(b.id, 500.0f, true, "Terrorist", "AK-47", ev, 1.0f, world::kCsTeamT);
        }
    }

    // Verify CsRoundManager preserves winning team across start_next_round()
    world::CsRoundManager rm;
    rm.configure({0.0f, 105.0f, 45.0f, 1.0f});
    rm.reset();
    (void)rm.force_round_end(true, "Counter-Terrorists Win!");
    expect(rm.last_event().round_ended && rm.last_event().ct_won, "v0.11.2 (#92): CsRoundManager records CT round win");
    (void)rm.step(1.2f, true, true, false); // transitions RoundEnd -> next round
    expect(rm.last_event().new_round_started && rm.last_event().ct_won,
           "v0.11.2 (#92): CsRoundManager preserves ct_won across start_next_round for bot round economy");

    // Reset bots for Round 2 (reserving CT slot 0 for local CT player) and step through FreezeTime -> Live tick 1+
    match.reset_bots_for_new_round(false, 800, world::kCsTeamT, 0, 1, 0u, 0u);
    match.step_bots(col, {-600.0f, 0.0f, 36.0f}, {-600.0f, 0.0f, 64.0f}, world::kCsTeamCT, true, true, 0.05f, ev);
    match.step_bots(col, {-600.0f, 0.0f, 36.0f}, {-600.0f, 0.0f, 64.0f}, world::kCsTeamCT, true, false, 0.05f, ev);

    for (const auto& b : match.bots()) {
        expect(b.alive && b.health == 100.0f, "v0.11.2 (#92): All bots respawn alive with 100 HP on new round");
        if (b.team == world::kCsTeamT) {
            expect(b.pos_g.x > 400.0f,
                   "v0.11.2 (#92/#89): Surviving T bot stays at T spawn after FreezeTime ends (no PlayerMove snapback to CT spawn!)");
        } else {
            expect(b.pos_g.x < -400.0f && std::abs(b.pos_g.y) > 40.0f,
                   "v0.11.2 (#89): Respawned CT bot avoids player's reserved CT slot 0 and spawns on CT side");
        }
    }
}

// #94 & #78: Bot difficulty aliases + Condition-Zero Easy vs Expert curves + crouched chest aim + Bot MP5 M203 projectile
void test_issue94_and_78_bot_difficulty_and_mp5_m203() {
    // 1. Verify Condition-Zero personality difficulty separation
    const auto easy_prof   = ai::build_difficulty_profile(ai::BotDifficulty::Easy);
    const auto expert_prof = ai::build_difficulty_profile(ai::BotDifficulty::Expert);
    expect(easy_prof.base_reaction_min_s >= 0.80f && easy_prof.head_aim_prob <= 0.05f &&
           easy_prof.recoil_comp_gain <= 0.20f,
           "v0.11.2 (#94): Easy (0) difficulty has human-beginner reaction (>=0.80s), <=5% head aim, low recoil comp");
    expect(expert_prof.base_reaction_max_s <= 0.25f && expert_prof.head_aim_prob >= 0.50f &&
           expert_prof.recoil_comp_gain >= 0.80f,
           "v0.11.2 (#94): Expert (3) difficulty retains sharp reaction, head aim, and spray compensation");

    // 2. Verify console aliases bots_difficulty / bots_diffuclty / bot_diff on Engine
    runtime::Engine engine;
    runtime::EngineConfig ecfg{};
    ecfg.graphics_backend = rhi::BackendType::Null;
    ecfg.enable_audio = false;
    (void)engine.initialize(ecfg);
    engine.execute_command("bots_diffuclty 0");
    expect(engine.console().get_int("bot_difficulty", 1) == 0,
           "v0.11.2 (#94): Typo alias bots_diffuclty updates canonical bot_difficulty CVar");
    engine.execute_command("bots_difficulty 2");
    expect(engine.console().get_int("bot_difficulty", 1) == 2,
           "v0.11.2 (#94): Plural alias bots_difficulty updates canonical bot_difficulty CVar");

    // 3. Verify Bot MP5 (weapon_9mmar) alt-fire spawns DmProjectileKind::M203Grenade even outside FFA (#78)
    const auto bsp_bytes = make_floor_and_optional_wall_bsp30(false);
    physics::BspCollisionWorld col;
    (void)col.load_from_bsp30(bsp_bytes);

    world::CsMatchSystem match;
    match.set_deathmatch_mode(false);
    match.set_bot_difficulty(3);
    (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
    auto* bot = const_cast<world::CsBot*>(&match.bots().front());
    bot->pos_g = {0.0f, 0.0f, 36.0f};
    bot->yaw_rad = 0.0f;
    bot->weapon_classname = "weapon_9mmar";
    bot->weapon_name = "9mmAR";
    bot->clip = 50;
    bot->max_clip = 50;
    bot->mp5_grenades = 2;
    bot->alt_fire_cooldown = 0.0f;
    bot->fire_cooldown = 0.0f;
    bot->reaction_timer = 5.0f;

    world::CsMatchEvents ev{};
    for (int i = 0; i < 12 && match.dm_projectiles().empty(); ++i) {
        match.step_bots(col, {360.0f, 0.0f, 36.0f}, {360.0f, 0.0f, 64.0f}, world::kCsTeamCT, true, false, 0.05f, ev);
    }
    expect(!match.dm_projectiles().empty() &&
           match.dm_projectiles().front().kind == world::DmProjectileKind::M203Grenade &&
           match.grenades().empty(),
           "v0.11.2 (#78): Bot weapon_9mmar alt-fire launches 40mm M203Grenade projectile (never CS hand grenade)");
}

// #95: Hostage monster_scientist + body/skin parsing, gunfire fear/cower, CT +use reassurance, PlayerMove rescue, single +$1000 reward
void test_issue95_smart_hostage_fear_and_playermove_rescue() {
    const auto bsp_bytes = make_floor_and_optional_wall_bsp30(false);
    physics::BspCollisionWorld col;
    (void)col.load_from_bsp30(bsp_bytes);

    formats::BspWorldMesh mesh;
    formats::BspSubmodelSpan rz{};
    rz.model_index = 1;
    rz.mins_goldsrc = {220.0f, -64.0f, 0.0f};
    rz.maxs_goldsrc = {320.0f,  64.0f, 96.0f};
    mesh.submodels.push_back(rz);
    mesh.entities.push_back({"func_hostage_rescue", {{"classname", "func_hostage_rescue"}, {"model", "*1"}}});
    mesh.entities.push_back({"monster_scientist", {
        {"classname", "monster_scientist"},
        {"origin", "0 0 0"}, // Floor-authored Z=0 -> must normalize to Hull-1 center Z=36 without sinking!
        {"body", "2"},
        {"skin", "1"}
    }});

    world::CsMatchSystem match;
    match.set_deathmatch_mode(false);
    match.load_from_world(mesh);
    expect(match.hostages().size() == 1u &&
           match.hostages()[0].body == 2 &&
           match.hostages()[0].skin == 1,
           "v0.11.2 (#95): CS monster_scientist hostage parses body and skin submodels");

    // Step once to trigger floor-origin normalization
    world::CsMatchEvents ev{};
    match.step_hostages({-120.0f, 0.0f, 36.0f}, col, 0.05f, ev, true, world::kCsTeamCT);
    expect(match.hostages()[0].origin_g.z >= 35.0f,
           "v0.11.2 (#95): Floor-authored hostage origin normalizes to standing Hull-1 center above floor");

    // Nearby explosion triggers fear -> Cowering state
    match.alert_hostages_threat({30.0f, 0.0f, 36.0f}, 380.0f, 0.90f, &col);
    match.step_hostages({-120.0f, 0.0f, 36.0f}, col, 0.05f, ev, true, world::kCsTeamCT);
    expect(match.hostages()[0].state == world::CsHostageState::Cowering && match.hostages()[0].crouching,
           "v0.11.2 (#95): Nearby explosion drives hostage into Cowering fear state");

    // CT presses +use next to cowering hostage -> calms hostage down and begins Following
    expect(match.try_use_hostage({24.0f, 0.0f, 36.0f}, world::kCsTeamCT, ev),
           "v0.11.2 (#95): CT +use interacts with hostage");
    expect(match.hostages()[0].following_player &&
           match.hostages()[0].state == world::CsHostageState::Following,
           "v0.11.2 (#95): CT +use reassures cowering hostage into Following state");

    // Lead hostage across floor into rescue zone at X = 260 via PlayerMove locomotion
    world::CsMatchEvents rescue_ev{};
    for (int step = 0; step < 80 && !match.hostages()[0].rescued; ++step) {
        match.step_hostages({280.0f, 0.0f, 36.0f}, col, 0.05f, rescue_ev, true, world::kCsTeamCT);
    }
    expect(match.hostages()[0].rescued &&
           match.hostages()[0].state == world::CsHostageState::Rescued &&
           rescue_ev.hostage_rescued_count == 1 &&
           rescue_ev.hostage_rescued_reward == 1000 &&
           rescue_ev.cash_delta == 0,
           "v0.11.2 (#95): Hostage walks into rescue zone via PlayerMove and awards single $1000 rescue reward without double-counting cash_delta");
}

// #37, #38, #65: Tram 1:1 rider carry (no 2x drift), parented tram cabin door + landmark carry, c1a0d glass-blocked HEV suit + boot sequence
void test_issues_37_38_65_hl1_tram_door_and_hev_suit() {
    // 1. #37: Verify PlayerMove standing on a moving platform with translate_goldsrc(carry) and zero grounded base_velocity moves 1:1 (never 2x!)
    {
        const auto bsp_bytes = make_floor_and_optional_wall_bsp30(false);
        physics::BspCollisionWorld col;
        (void)col.load_from_bsp30(bsp_bytes);

        physics::PlayerMove pm;
        pm.spawn_at_yup(physics::BspCollisionWorld::goldsrc_to_yup({0.0f, 0.0f, 64.0f}), 0.0f);
        physics::MoveCommand idle_cmd{};
        const Vec3 tram_carry{10.0f, 0.0f, 0.0f}; // 200 u/s * 0.05s
        pm.translate_goldsrc(tram_carry);
        pm.set_base_velocity_goldsrc({0.0f, 0.0f, 0.0f}); // Grounded on mover: zero base_velocity prevents 2x integration!
        pm.step(col, idle_cmd, 0.05f);
        expect(std::abs(pm.origin_goldsrc().x - 10.0f) < 0.25f,
               "v0.11.2 (#37): Tram rider translates 1:1 with mover delta (no 2x forward push)");
    }

    // 2. #38: Verify func_door enclosed inside func_tracktrain attaches via parent_mover_id and translates with tram
    {
        formats::BspWorldMesh map_e;
        formats::BspSubmodelSpan sm_tram{};
        sm_tram.model_index = 1; sm_tram.first_vertex = 0; sm_tram.vertex_count = 3;
        sm_tram.mins_goldsrc = {-64.0f, -48.0f, 0.0f}; sm_tram.maxs_goldsrc = {64.0f, 48.0f, 96.0f};
        map_e.submodels.push_back(sm_tram);

        formats::BspSubmodelSpan sm_door{};
        sm_door.model_index = 2; sm_door.first_vertex = 3; sm_door.vertex_count = 3;
        sm_door.mins_goldsrc = {48.0f, -24.0f, 4.0f}; sm_door.maxs_goldsrc = {60.0f, 24.0f, 84.0f};
        map_e.submodels.push_back(sm_door);
        map_e.vertices.resize(6);

        map_e.entities.push_back({"info_landmark", {{"classname", "info_landmark"}, {"targetname", "lm_tram"}, {"origin", "0 0 0"}}});
        map_e.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt1"}, {"origin", "0 0 48"}, {"target", "pt2"}}});
        map_e.entities.push_back({"path_track", {{"classname", "path_track"}, {"targetname", "pt2"}, {"origin", "200 0 48"}}});
        map_e.entities.push_back({"func_tracktrain", {{"classname", "func_tracktrain"}, {"targetname", "tram"}, {"model", "*1"}, {"target", "pt1"}, {"speed", "100"}, {"startspeed", "100"}}});
        map_e.entities.push_back({"func_door", {{"classname", "func_door"}, {"targetname", "tram_door"}, {"model", "*2"}, {"speed", "80"}}});

        world::WorldSimulation sim;
        sim.load_from_world(map_e);
        const auto boxes_before = sim.collect_solid_boxes();
        expect(boxes_before.size() == 2u, "v0.11.2 (#38): Both func_tracktrain and enclosed cabin func_door load as solid boxes");

        for (int i = 0; i < 10; ++i) {
            sim.step({0.0f, 0.0f, 84.0f}, {0.0f, 112.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f, nullptr, false);
        }
        const auto boxes_after = sim.collect_solid_boxes();
        const f32 tram_dx = boxes_after[0].mins_goldsrc.x - boxes_before[0].mins_goldsrc.x;
        const f32 door_dx = boxes_after[1].mins_goldsrc.x - boxes_before[1].mins_goldsrc.x;
        expect(tram_dx > 40.0f && std::abs(door_dx - tram_dx) < 1.0f,
               "v0.11.2 (#38): Parented tram cabin door translates in lockstep with moving func_tracktrain");
    }

    // 3. #65: Verify item_suit behind solid glass wall cannot be picked up through glass, and unobstructed pickup emits fvox/bell.wav + HEV_AAx
    {
        const auto wall_bsp = make_floor_and_optional_wall_bsp30(true, 16.0f, 24.0f);
        physics::BspCollisionWorld wall_col;
        (void)wall_col.load_from_bsp30(wall_bsp);

        formats::BspWorldMesh suit_map;
        suit_map.entities.push_back({"item_suit", {{"classname", "item_suit"}, {"origin", "36 0 36"}}});

        world::WorldSimulation sim;
        sim.load_from_world(suit_map);
        sim.set_player_has_suit(false);

        // Player at X = 0 (within 48u sphere of X = 36, but separated by solid glass slab X in [16, 24])
        sim.step({0.0f, 0.0f, 36.0f}, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f, &wall_col, false);
        expect(!sim.player_has_suit() && sim.take_pickup_events().empty(),
               "v0.11.2 (#65): item_suit behind closed pedestal glass is blocked by LOS trace");

        // Player steps inside open pedestal at X = 32 -> picks up HEV suit with fvox/bell.wav + HEV_AAx boot sentence!
        sim.step({32.0f, 0.0f, 36.0f}, {32.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f, &wall_col, false);
        const auto pks = sim.take_pickup_events();
        const auto snds = sim.take_sound_events();
        const auto sents = sim.take_sentence_events();
        expect(sim.player_has_suit() && pks.size() == 1u && pks[0].kind == world::PickupKind::Suit,
               "v0.11.2 (#65): Unobstructed item_suit equips HEV Suit");
        expect(!snds.empty() && snds[0].sound_path == "fvox/bell.wav" &&
               !sents.empty() && sents[0].sentence == "HEV_AAx",
               "v0.11.2 (#65): HEV Suit pickup plays fvox/bell.wav and queues HEV_AAx boot sequence");
    }
}

// #93: Authentic CS 1.6 VGUI2 Buy Menu layout, mouse hit-testing (rows + quick-buy 100..103), and default keybinds
void test_issue93_cs16_vgui_buy_menu_and_mouse_hit_testing() {
    ui::HudRenderer hud;
    hud.begin_frame(1280.0f, 720.0f);

    ui::HudStatusState st{};
    st.is_cstrike = true;
    st.buy_menu_open = true;
    st.buy_menu_title = "Buy Item";
    st.buy_menu_items = {
        "1. Handgun",
        "2. Shotgun",
        "3. Sub-Machine Gun",
        "4. Rifle",
        "5. Machine Gun",
        "6. Primary Weapon Ammo",
        "7. Secondary Weapon Ammo",
        "8. Equipment",
        "0. Cancel"
    };
    st.buy_menu_selected = 3;
    st.buy_preview_name = "Maverick M4A1 Carbine";
    st.buy_preview_price = "$3100";
    st.buy_preview_clip = "30 / 90";
    st.buy_preview_origin = "United States";
    st.buy_preview_caliber = "5.56mm NATO";
    st.buy_preview_rof = "685 rpm";
    st.buy_preview_weight = "3.22 kg";
    st.buy_preview_special = "Silencer";
    hud.draw_goldsrc_hud(st);
    expect(!hud.vertices().empty(), "v0.11.2 (#93): Authentic CS 1.6 VGUI2 Buy Menu emits draw vertices");

    expect(hud.hit_test_cs_buy_menu(st, 320.0f, 160.0f) == 0,
           "v0.11.2 (#93): Buy menu hit-test resolves row 0 (1. Handgun)");
    expect(hud.hit_test_cs_buy_menu(st, 320.0f, 198.0f) == 1,
           "v0.11.2 (#93): Buy menu hit-test resolves row 1 (2. Shotgun)");
    expect(hud.hit_test_cs_buy_menu(st, 320.0f, 558.0f) == 8,
           "v0.11.2 (#93): Buy menu hit-test resolves pinned bottom 0. Cancel button");
    expect(hud.hit_test_cs_buy_menu(st, 300.0f, 600.0f) == 100 &&
           hud.hit_test_cs_buy_menu(st, 488.0f, 600.0f) == 101 &&
           hud.hit_test_cs_buy_menu(st, 676.0f, 600.0f) == 102 &&
           hud.hit_test_cs_buy_menu(st, 864.0f, 600.0f) == 103,
           "v0.11.2 (#93): Buy menu hit-test resolves all 4 Quick-Buy buttons (F1/F2/,/.)");

    // Verify default CS 1.6 buy keybinds (o, ,, ., f1, f2)
    runtime::Engine engine;
    engine.reset_default_key_binds();
    expect(engine.get_key_binding("o") == "buyequip" &&
           engine.get_key_binding(",") == "buyammo1" &&
           engine.get_key_binding(".") == "buyammo2" &&
           engine.get_key_binding("f1") == "autobuy" &&
           engine.get_key_binding("f2") == "rebuy",
           "v0.11.2 (#93): Default CS 1.6 keybinds registered for o, comma, period, F1, and F2");
}


void test_android_vgui_touch_bridge_pak_zip_vfs_and_mp3() {
    // 1. Direct Touch -> VGUI2 6-tab Options dialog pointer/wheel/Escape bridge
    {
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.enable_gpu_validation = false;
        cfg.load_default_testchamber = false;
        cfg.surface.width = 1920u;
        cfg.surface.height = 1080u;

        runtime::Engine eng;
        const auto init_res = eng.initialize(cfg);
        expect(init_res.ok(), "Android Parity: Null-RHI Engine initializes at 1920x1080");
        if (init_res) {
            rhi::FrameInput frame{};
            (void)eng.render_frame(frame);

            eng.open_options_dialog(2); // Video / Ray Tracing tab
            expect(eng.is_any_vgui_dialog_open(),
                   "Android Parity: open_options_dialog(2) opens in-engine VGUI2 Options dialog");
            (void)eng.render_frame(frame);

            const f32 scr_w = static_cast<f32>(std::max<u32>(eng.hud().screen_width(), 1u));
            const f32 scr_h = static_cast<f32>(std::max<u32>(eng.hud().screen_height(), 1u));
            (void)eng.handle_vgui_dialog_mouse_move(0.50f * scr_w, 0.50f * scr_h);
            bool started = false;
            std::string clip;
            (void)eng.handle_vgui_dialog_click(0.50f * scr_w, 0.50f * scr_h, started, clip);
            (void)eng.handle_vgui_dialog_mouse_up();
            (void)eng.handle_vgui_dialog_wheel(-1);

            bool esc_started = false;
            const bool handled_esc = eng.handle_vgui_dialog_key(true, false, false, false, false, esc_started);
            expect(handled_esc && !eng.is_any_vgui_dialog_open(),
                   "Android Parity: Escape closes open VGUI2 Options dialog cleanly after touch interaction");

            // Verify PAK + ZIP HD Pack + External Asset VFS coexistence
            const std::filesystem::path tmp_root =
                std::filesystem::temp_directory_path() / "gsr_android_vfs_coexist_test";
            std::error_code ec;
            std::filesystem::remove_all(tmp_root, ec);
            std::filesystem::create_directories(tmp_root / "valve", ec);

            // Build minimal Quake/GoldSrc PAK ("PACK") containing sound/ambience/test.txt
            {
                const std::string payload = "pak_entry_ok";
                std::vector<u8> pak(12u + payload.size() + 64u, 0u);
                std::memcpy(pak.data(), "PACK", 4u);
                const i32 dir_ofs = static_cast<i32>(12u + payload.size());
                const i32 dir_len = 64;
                std::memcpy(pak.data() + 4u, &dir_ofs, 4u);
                std::memcpy(pak.data() + 8u, &dir_len, 4u);
                std::memcpy(pak.data() + 12u, payload.data(), payload.size());
                const char* entry_name = "sound/ambience/pak_probe.txt";
                std::memcpy(pak.data() + static_cast<std::size_t>(dir_ofs), entry_name, std::strlen(entry_name));
                const i32 file_pos = 12;
                const i32 file_len = static_cast<i32>(payload.size());
                std::memcpy(pak.data() + static_cast<std::size_t>(dir_ofs) + 56u, &file_pos, 4u);
                std::memcpy(pak.data() + static_cast<std::size_t>(dir_ofs) + 60u, &file_len, 4u);

                std::ofstream pf(tmp_root / "valve" / "pak0.pak", std::ios::binary);
                pf.write(reinterpret_cast<const char*>(pak.data()), static_cast<std::streamsize>(pak.size()));
            }

            eng.vfs().mount_directory(tmp_root / "valve", 110);
            const auto pak_read = eng.vfs().read_file("sound/ambience/pak_probe.txt");
            expect(pak_read.ok() && pak_read.value().size() == 12u,
                   "Android Parity: Mounted mod directory automatically indexes and serves pak0.pak entries");

            const std::vector<u8> ext_bytes{'e', 'x', 't'};
            eng.register_external_asset("models/hostage.mdl", ext_bytes);
            const auto ext_read = eng.vfs().read_file("models/hostage.mdl");
            expect(ext_read.ok() && ext_read.value().size() == 3u,
                   "Android Parity: External SAF asset coexists alongside mounted pak0.pak VFS");

            eng.shutdown();
            std::filesystem::remove_all(tmp_root, ec);
        }
    }

    // 2. Clean-room MP3 decoder handles ID3v2 header + valid MPEG-1 Layer III 44.1 kHz 128 kbps stereo frames
    {
        // MPEG-1 Layer III, no CRC, 128 kbps (br_idx=9), 44100 Hz (sr_idx=0), no pad, stereo -> frame_bytes = 417
        std::vector<u8> mp3;
        // 10-byte ID3v2 header with 16-byte payload
        const std::array<u8, 10> id3 = {'I', 'D', '3', 3, 0, 0, 0, 0, 0, 16};
        mp3.insert(mp3.end(), id3.begin(), id3.end());
        mp3.insert(mp3.end(), 16u, 0u);
        for (int f = 0; f < 2; ++f) {
            std::vector<u8> frame(417u, 0x55u);
            frame[0] = 0xFFu;
            frame[1] = 0xFBu; // MPEG-1 (11), Layer III (01), no CRC (1)
            frame[2] = 0x90u; // 128 kbps (1001), 44100 Hz (00), pad=0, priv=0
            frame[3] = 0x00u; // Stereo (00)
            // Zero side-info header bytes so main_data_begin=0 and valid gain bits decode cleanly
            std::fill(frame.begin() + 4, frame.begin() + 36, 0u);
            mp3.insert(mp3.end(), frame.begin(), frame.end());
        }
        const auto dec = audio::decode_mp3(mp3);
        expect(dec.ok() && dec.value().sample_rate == 44100u &&
               dec.value().channels == 2u && dec.value().frame_count() == 2304u,
               "Android Parity: decode_mp3 skips ID3v2 tags and decodes 44.1 kHz stereo MP3 frames");
    }
}


void test_v0114_issue99_issue100_and_all_14_hl1_weapons() {
    // 1. Issue #99: CS 1.6 MDL baked kHitGroupShield (group == 8) & Forearm-to-Torso penetration
    {
        formats::Mdl10Model mdl{};
        mdl.bones.resize(1);
        std::vector<formats::MdlBoneMatrix> bones(1);
        bones[0].mat[0][0] = 1.0f;
        bones[0].mat[1][1] = 1.0f;
        bones[0].mat[2][2] = 1.0f;
        // Outer baked CS 1.6 tactical shield OBB (group 8) in front of chest, plus forearm (group 4) 10u in front of stomach (group 3)
        mdl.hitboxes.push_back({0, formats::kHitGroupShield,   {-22.0f, -14.0f, -18.0f}, {-16.0f, 14.0f, 26.0f}});
        mdl.hitboxes.push_back({0, formats::kHitGroupLeftArm,  {-13.0f,  -8.0f,  -6.0f}, { -9.0f,  8.0f, 10.0f}});
        mdl.hitboxes.push_back({0, formats::kHitGroupStomach,  { -5.0f, -10.0f, -10.0f}, {  6.0f, 10.0f, 10.0f}});
        mdl.hitboxes.push_back({0, formats::kHitGroupChest,    { -5.0f, -10.0f,  10.0f}, {  6.0f, 10.0f, 24.0f}});

        // Unshielded bot (allow_shield_hitbox = false): ray ignores baked group 8 and promotes forearm (10u ahead) to Stomach (1.25x)!
        const auto hit_unshielded = formats::raycast_mdl10_hitboxes_goldsrc(
            mdl, bones, {0.0f, 0.0f, 0.0f}, 0.0f, {-50.0f, 0.0f, 2.0f}, {50.0f, 0.0f, 2.0f}, 0.0f, false
        );
        expect(hit_unshielded.hit && hit_unshielded.hitgroup == formats::kHitGroupStomach,
               "v0.11.4 (#99): unshielded MDL raycast skips baked kHitGroupShield and promotes forearm-in-front-of-stomach");

        // Active tactical shield (allow_shield_hitbox = true): ray strikes group 8 first (0.0x shield block)
        const auto hit_shielded = formats::raycast_mdl10_hitboxes_goldsrc(
            mdl, bones, {0.0f, 0.0f, 0.0f}, 0.0f, {-50.0f, 0.0f, 2.0f}, {50.0f, 0.0f, 2.0f}, 0.0f, true
        );
        expect(hit_shielded.hit && hit_shielded.hitgroup == formats::kHitGroupShield &&
               formats::hitgroup_damage_multiplier_goldsrc(hit_shielded.hitgroup) == 0.0f,
               "v0.11.4 (#99): active tactical shield engages kHitGroupShield 0.0x block");
    }

    // 2. Issue #99: Unarmored leg Kevlar exemption, CS 1.6 range_modifier falloff, dropped silencer/burst & CT item_thighpack
    {
        const auto cat = world::build_cstrike_weapon_catalog();
        f32 ak_rm = 0.0f, deagle_rm = 0.0f, awp_rm = 0.0f;
        for (const auto& w : cat) {
            if (w.classname == "weapon_ak47") ak_rm = w.range_modifier;
            else if (w.classname == "weapon_deagle") deagle_rm = w.range_modifier;
            else if (w.classname == "weapon_awp") awp_rm = w.range_modifier;
        }
        expect(std::abs(awp_rm - 0.99f) < 1e-4f && std::abs(ak_rm - 0.98f) < 1e-4f && std::abs(deagle_rm - 0.81f) < 1e-4f,
               "v0.11.4 (#99): CS 1.6 catalog populates per-weapon flRangeModifier (AWP 0.99, AK-47 0.98, Deagle 0.81)");

        world::CsMatchSystem match;
        const i32 ct_id = match.add_bot(world::kCsTeamCT, world::kCsTeamT, true);
        expect(ct_id >= 0 && !match.bots().empty(), "v0.11.4 (#99): spawn CT bot");
        // Reset bots with high start money so CT bot buys Kevlar + Defuse Kit
        match.reset_bots_for_new_round(true, 16000);
        // Verify leg hit bypasses bot Kevlar (armor unchanged, full leg damage applied)
        const f32 armor_before = match.bots()[0].armor;
        const f32 hp_before = match.bots()[0].health;
        world::CsMatchEvents dev{};
        (void)match.damage_bot(
            match.bots()[0].id, 27.0f, false, "Player", "AK-47", dev,
            0.775f, world::kCsTeamT, nullptr, "weapon_ak47", 0, {}, formats::kHitGroupLeftLeg
        );
        expect(std::abs(match.bots()[0].armor - armor_before) < 1e-3f &&
               std::abs(match.bots()[0].health - (hp_before - 27.0f)) < 1e-3f,
               "v0.11.4 (#99): leg hitgroup (LeftLeg) completely bypasses Kevlar armor");

        // Kill CT bot with defuse kit and verify item_thighpack + silenced M4A1 persistence
        match.drop_weapon("weapon_m4a1", "M4A1", "models/w_m4a1.mdl", {120.0f, 0.0f, 0.0f}, 24, 60, false, 0.0f, nullptr, true, false, false);
        match.drop_weapon("item_thighpack", "Defuse Kit", "models/w_thighpack.mdl", {120.0f, 0.0f, 0.0f}, 0, 0, false, 0.0f, nullptr, false, false, true);
        world::CsMatchEvents pev{};
        const auto picked = match.try_pickup_weapons({120.0f, 0.0f, 0.0f}, world::kCsTeamCT, false, true, 0.1f, pev, false);
        bool got_silenced_m4 = false;
        bool got_kit = false;
        for (const auto& pk : picked) {
            if (pk.classname == "weapon_m4a1" && pk.silenced) got_silenced_m4 = true;
            if (pk.is_defuse_kit) got_kit = true;
        }
        expect(got_silenced_m4 && got_kit,
               "v0.11.4 (#99): dropped silenced M4A1 preserves silencer flag and CT picks up dropped item_thighpack");
    }

    // 2b. Issue #111: dropped guns stay in the world for the whole round
    {
        const auto map_bytes = make_floor_and_optional_wall_bsp30(false);
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(map_bytes).ok(), "#111: build collision");
        auto count_guns = [](const world::CsMatchSystem& m, std::string_view cls) {
            return std::count_if(m.dropped_weapons().begin(), m.dropped_weapons().end(),
                                 [&](const world::DroppedWeapon& d) { return d.classname == cls; });
        };

        // Pistol-round deaths leave the pistol behind
        world::CsMatchSystem pistol_match;
        const i32 victim = pistol_match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        expect(pistol_match.equip_bot_weapon(victim, "weapon_deagle"), "#111: arm bot with a pistol");
        world::CsMatchEvents ev{};
        expect(pistol_match.damage_bot(victim, 500.0f, true, "Player", "AK-47", ev, 1.0f, world::kCsTeamCT, &col, "weapon_ak47"),
               "#111: kill pistol bot");
        expect(count_guns(pistol_match, "weapon_deagle") == 1, "#111: bot killed with a pistol drops it");

        // Upgrading to a rifle swaps guns instead of deleting the old primary
        world::CsMatchSystem swap_match;
        const i32 bot = swap_match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        swap_match.teleport_bot(0u, {0.0f, 0.0f, 36.0f}, 0.0f);
        expect(swap_match.equip_bot_weapon(bot, "weapon_mp5navy"), "#111: arm bot with an SMG");
        swap_match.drop_weapon("weapon_ak47", "AK-47", "models/w_ak47.mdl", {8.0f, 0.0f, 12.0f}, 30, 60, false, 0.0f, &col);
        for (int i = 0; i < 20 && swap_match.bots()[0].weapon_classname != "weapon_ak47"; ++i) {
            swap_match.step_bots(col, {900.0f, 900.0f, 36.0f}, {900.0f, 900.0f, 64.0f}, world::kCsTeamCT, false, false, 0.02f, ev);
        }
        expect(swap_match.bots()[0].weapon_classname == "weapon_ak47", "#111: bot scavenges the dropped AK-47");
        expect(count_guns(swap_match, "weapon_ak47") == 0 && count_guns(swap_match, "weapon_mp5navy") == 1,
               "#111: scavenging bot leaves its replaced SMG on the floor");

        // Dead or spectating players never collect guns, but the drop cooldown keeps ticking
        swap_match.drop_weapon("weapon_awp", "AWP", "models/w_awp.mdl", {300.0f, 0.0f, 0.0f}, 10, 30, false, 0.05f, nullptr);
        const Vec3 on_gun{300.0f, 0.0f, 0.0f};
        expect(swap_match.try_pickup_weapons(on_gun, world::kCsTeamT, false, false, 0.1f, ev, false, false).empty() &&
               count_guns(swap_match, "weapon_awp") == 1, "#111: spectator does not pick up guns");
        expect(swap_match.try_pickup_weapons(on_gun, world::kCsTeamT, false, false, 0.1f, ev).size() == 1u,
               "#111: living player still picks up the gun");
    }

    // 3. Issue #100: Hostage rescue zone hull padding, CT-spawn fallback, escort pull-in & hostage-death win re-check
    {
        const auto map_bytes = make_floor_and_optional_wall_bsp30(false);
        const auto world_res = formats::build_bsp30_world(map_bytes);
        expect(world_res.ok(), "v0.11.4 (#100): build floor BSP");
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(map_bytes).ok(), "v0.11.4 (#100): build collision");

        // Map with NO func_hostage_rescue brush — only info_player_start (CT spawn) + 2 hostage_entity entries!
        std::vector<formats::BspEntityData> ents;
        {
            formats::BspEntityData ct_sp{};
            ct_sp.classname = "info_player_start";
            ct_sp.kv["origin"] = "0 0 36";
            ents.push_back(ct_sp);

            formats::BspEntityData h1{};
            h1.classname = "hostage_entity";
            h1.kv["origin"] = "0 110 36";
            ents.push_back(h1);

            formats::BspEntityData h2{};
            h2.classname = "hostage_entity";
            h2.kv["origin"] = "220 220 36";
            ents.push_back(h2);
        }

        world::CsMatchSystem match;
        match.load_from_bsp_entities(ents, world_res.value());
        expect(match.is_in_rescue_zone({180.0f, 0.0f, 36.0f}),
               "v0.11.4 (#100): CT spawn 260u fallback rescue zone activates when func_hostage_rescue is absent");

        // Escort hostage 1 via +USE and step in CT spawn rescue zone -> hostage 1 rescued!
        world::CsMatchEvents hev{};
        expect(match.try_use_hostage({0.0f, 80.0f, 36.0f}, world::kCsTeamCT, hev),
               "v0.11.4 (#100): CT player escorts hostage 1");
        match.step_hostages({0.0f, 0.0f, 36.0f}, col, 0.1f, hev, true, world::kCsTeamCT);
        expect(hev.hostage_rescued_count == 1 && !hev.all_hostages_rescued,
               "v0.11.4 (#100): hostage 1 rescued via escort pull-in while hostage 2 remains unrescued");

        // If hostage 2 dies after hostage 1 was already rescued, all remaining alive hostages are rescued -> CT wins!
        world::CsMatchEvents kev{};
        expect(match.damage_hostage(1, 500.0f, kev, false), "v0.11.4 (#100): hostage 2 killed");
        expect(kev.all_hostages_rescued,
               "v0.11.4 (#100): killing last unrescued hostage after >=1 rescue triggers all_hostages_rescued");
    }

    // 4. All 14 Half-Life 1 Weapons: Hornetgun (Hivehand), Laser Tripmine & Snark
    {
        static_assert(static_cast<u32>(world::WeaponId::Count) == 14u);
        world::WeaponArsenal ars;
        ars.reset_default_loadout();
        expect(ars.slot(world::WeaponId::Hornetgun).owned &&
               ars.slot(world::WeaponId::Tripmine).owned &&
               ars.slot(world::WeaponId::Snark).owned,
               "v0.11.4 (HL1 Weapons): default loadout owns Hornetgun, Tripmine, and Snark (all 14 HL1 weapons)");

        // Procedural viewmodels exist and generate valid geometry for all 3 new weapons
        for (const auto wid : {world::WeaponId::Hornetgun, world::WeaponId::Tripmine, world::WeaponId::Snark}) {
            const auto vm = world::build_procedural_viewmodel(wid);
            expect(!vm.vertices.empty() && !vm.indices.empty(),
                   "v0.11.4 (HL1 Weapons): non-empty procedural viewmodel mesh");
        }

        // Hivehand primary homing fire + +1 / 0.5s ammo regeneration
        ars.select_weapon(world::WeaponId::Hornetgun);
        world::WeaponFireEvent fev{};
        std::string aux;
        for (int k = 0; k < 6; ++k) {
            (void)ars.step(false, false, 0.0f, true, 0.05f, fev, aux, false);
        }
        expect(ars.step(true, false, 0.0f, true, 0.05f, fev, aux, false) &&
               fev.projectile == world::ProjectileKind::Hornet && !fev.is_alt_fire,
               "v0.11.4 (HL1 Weapons): Hornetgun primary fire emits homing Hornet projectile");
        const int after_shot = ars.slot(world::WeaponId::Hornetgun).reserve;
        expect(after_shot == 7, "v0.11.4 (HL1 Weapons): Hornetgun consumes 1 hornet from 8");
        for (int k = 0; k < 12; ++k) {
            (void)ars.step(false, false, 0.0f, true, 0.05f, fev, aux, false);
        }
        expect(ars.slot(world::WeaponId::Hornetgun).reserve == 8,
               "v0.11.4 (HL1 Weapons): Hornetgun regenerates +1 hornet after 0.5s idle");

        // Engine-level Tripmine wall placement, 2.0s arming, shootable detonation & Snark deployment
        runtime::Engine eng;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.load_default_testchamber = true;
        expect(eng.initialize(cfg).ok(), "v0.11.4 (HL1 Weapons): headless engine init");

        // Aim straight up at high ceiling/sky > 128u away -> Tripmine placement must refund ammo!
        eng.select_weapon(world::WeaponId::Tripmine);
        const int mines_before = eng.weapons().slot(world::WeaponId::Tripmine).reserve;
        physics::MoveCommand cmd{};
        for (int k = 0; k < 12; ++k) {
            eng.step_player(cmd, 0.05f); // settle player to floor & clear weapon draw cooldown
        }
        cmd.pitch = 1.50f; // straight up (ceiling > 128u above eye)
        cmd.fire = true;
        eng.step_player(cmd, 0.05f);
        cmd.fire = false;
        for (int k = 0; k < 12; ++k) {
            eng.step_player(cmd, 0.05f);
        }
        expect(eng.weapons().slot(world::WeaponId::Tripmine).reserve == mines_before &&
               eng.active_projectile_count() == 0u,
               "v0.11.4 (HL1 Weapons): Tripmine refunds ammo when no surface is within 128u reach");

        // Aim straight down at floor (~64u below eye <= 128u) -> Tripmine plants on floor!
        cmd.pitch = -1.50f;
        cmd.fire = true;
        eng.step_player(cmd, 0.05f);
        cmd.fire = false;
        expect(eng.weapons().slot(world::WeaponId::Tripmine).reserve == mines_before - 1 &&
               eng.active_projectile_count() == 1u,
               "v0.11.4 (HL1 Weapons): Tripmine plants onto surface within 128u");

        // Shoot the planted tripmine with 9mm Handgun -> detonates and clears planted mine!
        eng.select_weapon(world::WeaponId::Handgun9mm);
        for (int k = 0; k < 8; ++k) {
            eng.step_player(cmd, 0.05f);
        }
        cmd.fire = true;
        eng.step_player(cmd, 0.05f);
        cmd.fire = false;
        expect(eng.active_projectile_count() == 0u,
               "v0.11.4 (HL1 Weapons): shooting a planted Tripmine detonates and removes it");

        // Throw a live Snark and step 0.5s -> active hopping Snark critter!
        eng.select_weapon(world::WeaponId::Snark);
        for (int k = 0; k < 8; ++k) {
            eng.step_player(cmd, 0.05f);
        }
        cmd.pitch = -0.20f;
        cmd.fire = true;
        eng.step_player(cmd, 0.05f);
        cmd.fire = false;
        for (int k = 0; k < 10; ++k) {
            eng.step_player(cmd, 0.05f);
        }
        expect(eng.active_projectile_count() == 1u,
               "v0.11.4 (HL1 Weapons): Snark deploys and hops across BSP floor");

        eng.shutdown();
    }
}

} // namespace

void run_v0112_gameplay_ai_ui_tests() {
    test_issue96_blood_atlas_tagging_and_hit_audio();
    test_issue92_and_89_round_respawn_and_team_spawns();
    test_issue94_and_78_bot_difficulty_and_mp5_m203();
    test_issue95_smart_hostage_fear_and_playermove_rescue();
    test_issues_37_38_65_hl1_tram_door_and_hev_suit();
    test_issue93_cs16_vgui_buy_menu_and_mouse_hit_testing();
    test_android_vgui_touch_bridge_pak_zip_vfs_and_mp3();
    test_v0114_issue99_issue100_and_all_14_hl1_weapons();
}
