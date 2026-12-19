#include "test_harness.hpp"

#include "gsr/ai/cs_tactical_adapter.hpp"
#include "gsr/ai/nav_graph.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/mdl10.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/world/cs_match.hpp"

#include <cmath>
#include <cstring>
#include <vector>

namespace {

using namespace gsr;

// Build a minimal BSP30 binary with a solid wall slab at x in [split_min, split_max]:
//   x < split_min              => CONTENTS_EMPTY (-1)
//   split_min <= x <= split_max => CONTENTS_SOLID (-2)
//   x > split_max              => CONTENTS_EMPTY (-1)
std::vector<u8> make_wall_bsp30(f32 split_min, f32 split_max) {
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

    BspPlaneRaw planes[2]{
        {{1.0f, 0.0f, 0.0f}, split_min, 0}, // plane 0: x = split_min
        {{1.0f, 0.0f, 0.0f}, split_max, 0}, // plane 1: x = split_max
    };
    append_lump(hdr, 1 /*LUMP_PLANES*/, planes, sizeof(planes));

    // node 0: x >= split_min ? node 1 : leaf 1 (empty)
    // node 1: x >= split_max ? leaf 1 (empty) : leaf 2 (solid)
    BspNodeRaw nodes[2]{};
    nodes[0].planenum = 0;
    nodes[0].children[0] = 1;  // node 1
    nodes[0].children[1] = -2; // leaf 1 (empty)
    nodes[1].planenum = 1;
    nodes[1].children[0] = -2; // leaf 1 (empty)
    nodes[1].children[1] = -3; // leaf 2 (solid)
    append_lump(hdr, 5 /*LUMP_NODES*/, nodes, sizeof(nodes));

    BspClipNodeRaw clips[2]{};
    clips[0].planenum = 0;
    clips[0].children[0] = 1;  // clip 1
    clips[0].children[1] = -1; // CONTENTS_EMPTY
    clips[1].planenum = 1;
    clips[1].children[0] = -1; // CONTENTS_EMPTY
    clips[1].children[1] = -2; // CONTENTS_SOLID
    append_lump(hdr, 9 /*LUMP_CLIPNODES*/, clips, sizeof(clips));

    BspLeafRaw leafs[3]{};
    leafs[0].contents = -2;
    leafs[1].contents = -1;
    leafs[2].contents = -2;
    append_lump(hdr, 10 /*LUMP_LEAFS*/, leafs, sizeof(leafs));

    BspModelRaw mdl{};
    mdl.mins[0] = -1000.0f; mdl.mins[1] = -1000.0f; mdl.mins[2] = -1000.0f;
    mdl.maxs[0] =  1000.0f; mdl.maxs[1] =  1000.0f; mdl.maxs[2] =  1000.0f;
    mdl.headnode[0] = 0; mdl.headnode[1] = 0; mdl.headnode[2] = 0; mdl.headnode[3] = 0;
    append_lump(hdr, 14 /*LUMP_MODELS*/, &mdl, sizeof(mdl));

    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    return buf;
}

void test_cs1_c4_los_range_ground_and_single_defuser_lock() {
    world::CsMatchSystem match;
    physics::BspCollisionWorld empty_col;

    // Register a bomb site at origin
    formats::BspWorldMesh bsp{};
    formats::BspEntityData site{};
    site.classname = "func_bomb_target";
    site.kv["origin"] = "0 0 0";
    bsp.entities.push_back(site);
    match.load_from_world(bsp);

    world::CsMatchEvents ev{};
    match.reset_bomb_state(true);
    for (int i = 0; i < 40 && !match.c4_planted(); ++i) {
        match.step_player_c4({0.0f, 0.0f, 10.0f}, world::kCsTeamT, true, false, false, 0.1f, ev, &empty_col, true);
    }
    expect(match.c4_planted(), "cs1: C4 planted for defuse tests");
    const Vec3 c4p = match.c4_pos_g();

    // 1. Range check: <= 96u allowed, > 96u rejected (tightened from 120u)
    expect(match.can_defuse_c4({c4p.x + 80.0f, c4p.y, c4p.z}, true, &empty_col),
           "cs1: can_defuse_c4 allows <= 96u on ground with clear LOS");
    expect(!match.can_defuse_c4({c4p.x + 110.0f, c4p.y, c4p.z}, true, &empty_col),
           "cs1: can_defuse_c4 rejects > 96u (tightened from 120u)");

    // 2. Ground check: airborne CT cannot defuse
    expect(!match.can_defuse_c4({c4p.x + 40.0f, c4p.y, c4p.z}, false, &empty_col),
           "cs1: can_defuse_c4 rejects airborne defuser");

    // 3. Through-wall check: solid BSP30 wall at x = 40 blocks Hull-0 LOS from CT at x = 80 to C4 at x = 0
    physics::BspCollisionWorld wall_col;
    const std::vector<u8> wall_bytes = make_wall_bsp30(35.0f, 45.0f);
    const auto load_res = wall_col.load_from_bsp30(wall_bytes);
    expect(load_res && wall_col.valid(), "cs1: synthetic wall BSP30 collision world loads");
    expect(!match.can_defuse_c4({c4p.x + 80.0f, c4p.y, c4p.z}, true, &wall_col),
           "cs1: through-wall C4 defusal rejected when Hull-0 LOS is blocked");

    // 4. Single-defuser lock: human CT defuses, second CT cannot steal lock
    match.step_player_c4({c4p.x + 20.0f, c4p.y, c4p.z}, world::kCsTeamCT, false, true, true, 0.1f, ev, &empty_col, true);
    expect(match.defusing_active() && match.defusing_by_player(),
           "cs1: human CT holds active defuser lock");
    expect(match.is_another_defuser_active(999),
           "cs1: CT bot sees human CT holding defuser lock");
    expect(!match.is_another_defuser_active(-1),
           "cs1: human CT is not blocked by own defuser lock");
}

void test_cs2_alive_members_and_1v1_fake_defuse() {
    world::CsMatchSystem match;

    match.set_player_status(world::kCsTeamT, true);
    const i32 ct_id = match.add_bot(world::kCsTeamCT, world::kCsTeamT, true);
    expect(ct_id >= 0, "cs2: added 1 CT bot");
    expect(match.alive_t_bots() == 0, "cs2: 0 alive T bots");
    expect(match.alive_ct_bots() == 1, "cs2: 1 alive CT bot");
    expect(match.alive_t_members() == 1, "cs2: alive_t_members counts live human T player");
    expect(match.alive_ct_members() == 1, "cs2: alive_ct_members counts CT bot");

    // When human T dies, alive_t_members drops to 0
    match.set_player_status(world::kCsTeamT, false);
    expect(match.alive_t_members() == 0, "cs2: alive_t_members drops to 0 when human T dies");

    // Restore live human T and verify 1v1 defuse mindgame can choose FakeDefuse
    match.set_player_status(world::kCsTeamT, true);
    bool saw_fake_defuse = false;
    for (u32 seed = 1u; seed <= 64u; ++seed) {
        u32 rng = seed * 2654435761u;
        const ai::CsDefuseDecision d = ai::evaluate_cs_defuse_mindgame(
            /*c4_remaining_s=*/25.0f,
            /*has_kit=*/true,
            /*alive_t=*/match.alive_t_members(),
            /*alive_ct=*/match.alive_ct_members(),
            /*threat_known_or_heard=*/true,
            /*time_since_last_fake_s=*/30.0f,
            rng
        );
        if (d.plan == ai::CsDefusePlan::FakeDefuse) {
            saw_fake_defuse = true;
            expect(d.fake_duration_s >= 0.7f && d.fake_duration_s <= 1.6f,
                   "cs2: fake-defuse tap duration is ~1.0s");
            break;
        }
    }
    expect(saw_fake_defuse, "cs2: 1v1 with live human T triggers FakeDefuse bait");
}

void test_cs3_hostage_astar_and_no_hostage_ladder_avoidance() {
    ai::NavGraph graph;
    // Build a small nav graph:
    //   0 (start) --[kLadder|kNoHostage]--> 1 (upper) --[walk]--> 3 (goal)
    //   0 (start) --[walk]--> 2 (stairs) --[walk]--> 3 (goal)
    ai::NavNode n0{}; n0.origin_g = {0.0f, 0.0f, 0.0f};
    ai::NavNode n1{}; n1.origin_g = {10.0f, 0.0f, 128.0f};
    ai::NavNode n2{}; n2.origin_g = {0.0f, 200.0f, 64.0f};
    ai::NavNode n3{}; n3.origin_g = {100.0f, 0.0f, 128.0f};
    const i32 id0 = graph.add_node(n0);
    const i32 id1 = graph.add_node(n1);
    const i32 id2 = graph.add_node(n2);
    const i32 id3 = graph.add_node(n3);

    graph.add_edge(id0, ai::NavEdge{id1, 50.0f, static_cast<u16>(ai::NavEdgeFlags::kLadder | ai::NavEdgeFlags::kNoHostage), {}});
    graph.add_edge(id1, ai::NavEdge{id3, 50.0f, 0u, {}});
    graph.add_edge(id0, ai::NavEdge{id2, 200.0f, 0u, {}});
    graph.add_edge(id2, ai::NavEdge{id3, 200.0f, 0u, {}});
    graph.finalize_csr();

    std::vector<i32> bot_path;
    ai::NavPathQuery q_bot{};
    q_bot.start_node = id0;
    q_bot.goal_node = id3;
    q_bot.is_hostage = false;
    expect(graph.find_path(q_bot, bot_path), "cs3: non-hostage bot finds path");
    expect(bot_path.size() >= 3u && bot_path[1] == id1, "cs3: solo bot can take shorter ladder edge");

    std::vector<i32> hostage_path;
    ai::NavPathQuery q_h{};
    q_h.start_node = id0;
    q_h.goal_node = id3;
    q_h.is_hostage = true;
    expect(graph.find_path(q_h, hostage_path), "cs3: hostage A* finds stairs detour");
    expect(hostage_path.size() >= 3u && hostage_path[1] == id2,
           "cs3: hostage/escorting CT avoids kNoHostage/kLadder edge and takes stairs");
}

void test_cs4_reload_durations_reserve_ammo_and_rifle_scavenging() {
    using MS = world::CsMatchSystem;
    expect(std::abs(MS::cs_weapon_reload_duration("weapon_awp") - 3.60f) < 0.01f,
           "cs4: AWP reload duration is 3.60s");
    expect(std::abs(MS::cs_weapon_reload_duration("weapon_m4a1") - 3.05f) < 0.01f,
           "cs4: M4A1 reload duration is 3.05s");
    expect(std::abs(MS::cs_weapon_reload_duration("weapon_ak47") - 2.45f) < 0.01f,
           "cs4: AK-47 reload duration is 2.45s");
    expect(std::abs(MS::cs_weapon_reload_duration("weapon_m249") - 4.70f) < 0.01f,
           "cs4: M249 reload duration is 4.70s");
    expect(MS::is_cs_shotgun_classname("weapon_m3") && MS::is_cs_shotgun_classname("weapon_xm1014"),
           "cs4: m3 and xm1014 use per-shell shotgun reload");
    expect(MS::cs_weapon_tier("weapon_ak47") > MS::cs_weapon_tier("weapon_glock18"),
           "cs4: AK-47 ranks higher than Glock 18");

    // Verify pistol bot scavenges nearby dropped AK-47
    world::CsMatchSystem match;
    physics::BspCollisionWorld empty_col;
    world::CsMatchEvents ev{};
    const i32 b_id = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
    expect(b_id >= 0, "cs4: added T bot for rifle scavenging");
    match.teleport_bot(0u, {0.0f, 0.0f, 36.0f}, 0.0f);
    (void)match.equip_bot_weapon(b_id, "weapon_glock18");
    match.drop_weapon("weapon_ak47", "AK-47", "models/w_ak47.mdl", {200.0f, 0.0f, 12.0f}, 30, 90, false, 0.0f, &empty_col);

    auto& bot_mut = const_cast<world::CsBot&>(match.bots()[0]);
    Vec3 steer_goal{};
    expect(match.try_bot_scavenge_dropped_rifle(bot_mut, &empty_col, ev, steer_goal),
           "cs4: pistol bot spots dropped AK-47 within 420u");
    expect(std::abs(steer_goal.x - 200.0f) < 5.0f,
           "cs4: pistol bot steers toward dropped AK-47");

    // Move bot onto AK-47 and pick it up
    match.teleport_bot(0u, {200.0f, 0.0f, 36.0f}, 0.0f);
    expect(match.try_bot_scavenge_dropped_rifle(bot_mut, &empty_col, ev, steer_goal),
           "cs4: pistol bot picks up dropped AK-47 within pickup radius");
    expect(match.bots()[0].weapon_classname == "weapon_ak47",
           "cs4: bot equipped scavenged AK-47");
    expect(match.bots()[0].clip == 30 && match.bots()[0].reserve_ammo == 90,
           "cs4: scavenged AK-47 transferred clip and finite reserve ammo");
}

void test_cs4_tactical_shield_and_hitgroup_backstab() {
    using MS = world::CsMatchSystem;

    // 7-hitgroup multipliers
    expect(std::abs(MS::apply_cs_hitgroup_and_backstab(10.0f, formats::kHitGroupHead, false, 0.0f, {}, {}) - 40.0f) < 0.01f,
           "hitgroup: Head multiplier is 4.0x");
    expect(std::abs(MS::apply_cs_hitgroup_and_backstab(10.0f, formats::kHitGroupStomach, false, 0.0f, {}, {}) - 12.5f) < 0.01f,
           "hitgroup: Stomach multiplier is 1.25x");
    expect(std::abs(MS::apply_cs_hitgroup_and_backstab(10.0f, formats::kHitGroupChest, false, 0.0f, {}, {}) - 10.0f) < 0.01f,
           "hitgroup: Chest multiplier is 1.0x");
    expect(std::abs(MS::apply_cs_hitgroup_and_backstab(10.0f, formats::kHitGroupLeftLeg, false, 0.0f, {}, {}) - 7.5f) < 0.01f,
           "hitgroup: Leg multiplier is 0.75x");

    // 3.0x rear-arc knife backstab
    const f32 backstab_dmg = MS::apply_cs_hitgroup_and_backstab(
        50.0f, formats::kHitGroupChest, true, /*target_yaw_rad=*/0.0f,
        /*attacker_pos_g=*/{-40.0f, 0.0f, 0.0f}, /*target_pos_g=*/{0.0f, 0.0f, 0.0f});
    expect(std::abs(backstab_dmg - 150.0f) < 0.01f, "knife: rear-arc backstab deals 3.0x damage");

    const f32 front_stab = MS::apply_cs_hitgroup_and_backstab(
        50.0f, formats::kHitGroupChest, true, /*target_yaw_rad=*/0.0f,
        /*attacker_pos_g=*/{40.0f, 0.0f, 0.0f}, /*target_pos_g=*/{0.0f, 0.0f, 0.0f});
    expect(std::abs(front_stab - 50.0f) < 0.01f, "knife: frontal stab deals 1.0x damage");

    // CT Tactical Shield deflection
    world::CsMatchSystem match;
    const i32 ct_id = match.add_bot(world::kCsTeamCT, world::kCsTeamT, true);
    match.teleport_bot(0u, {0.0f, 0.0f, 36.0f}, /*yaw=*/0.0f);
    auto& ct = const_cast<world::CsBot&>(match.bots()[0]);
    ct.has_shield = true;
    ct.shield_closed = true;
    ct.reload_timer = 0.0f;

    world::CsMatchEvents ev{};
    const f32 hp_before = ct.health;
    // Frontal bullet deflected
    (void)match.damage_bot(ct_id, 40.0f, false, "Attacker", "AK-47", ev, 0.775f, world::kCsTeamT, nullptr, "weapon_ak47", -1, {200.0f, 0.0f, 36.0f});
    expect(std::abs(match.bots()[0].health - hp_before) < 0.01f,
           "shield: frontal bullet deflected with 0 HP damage when closed");

    // Rear/flank bullet deals normal damage
    (void)match.damage_bot(ct_id, 40.0f, false, "Attacker", "AK-47", ev, 0.775f, world::kCsTeamT, nullptr, "weapon_ak47", -1, {-200.0f, 0.0f, 36.0f});
    expect(match.bots()[0].health < hp_before,
           "shield: rear/flank bullet deals damage");

    // HE grenade bypasses closed shield even from front
    const f32 hp_after_flank = match.bots()[0].health;
    (void)match.damage_bot(ct_id, 30.0f, false, "Attacker", "HE Grenade", ev, 0.65f, world::kCsTeamT, nullptr, "weapon_hegrenade", -1, {120.0f, 0.0f, 36.0f});
    expect(match.bots()[0].health < hp_after_flank,
           "shield: HE grenade deals damage through front arc");

    // Open shield (reloading/firing) takes frontal damage
    const f32 hp_after_he = match.bots()[0].health;
    ct.shield_closed = false;
    (void)match.damage_bot(ct_id, 25.0f, false, "Attacker", "AK-47", ev, 0.775f, world::kCsTeamT, nullptr, "weapon_ak47", -1, {200.0f, 0.0f, 36.0f});
    expect(match.bots()[0].health < hp_after_he,
           "shield: frontal bullet deals damage when shield is open");
}

} // namespace

void run_cs_tactical_v0105_tests() {
    test_cs1_c4_los_range_ground_and_single_defuser_lock();
    test_cs2_alive_members_and_1v1_fake_defuse();
    test_cs3_hostage_astar_and_no_hostage_ladder_avoidance();
    test_cs4_reload_durations_reserve_ammo_and_rifle_scavenging();
    test_cs4_tactical_shield_and_hitgroup_backstab();
}
