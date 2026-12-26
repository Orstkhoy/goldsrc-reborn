#include "test_harness.hpp"

void test_v0103_mdl10_layered_blends_and_p_model_merge() {
    using namespace gsr;

    // 1. Verify third-person weapon candidate resolution prefers p_*.mdl over w_*.mdl (HL1 & CS 1.6)
    {
        const auto mp5_cands = runtime::Engine::resolve_held_weapon_model_candidates("weapon_9mmar", "models/w_9mmar.mdl");
        expect(!mp5_cands.empty() && mp5_cands.front() == "models/p_9mmar.mdl",
               "v0.10.3: HL1 weapon_9mmar prefers models/p_9mmar.mdl over w_9mmar.mdl");

        const auto ak_cands = runtime::Engine::resolve_held_weapon_model_candidates("weapon_ak47", "models/w_ak47.mdl");
        expect(!ak_cands.empty() && ak_cands.front() == "models/p_ak47.mdl",
               "v0.10.3: CS weapon_ak47 prefers models/p_ak47.mdl over w_ak47.mdl");

        const auto knife_cands = runtime::Engine::resolve_held_weapon_model_candidates("weapon_knife", "");
        expect(!knife_cands.empty() && knife_cands.front() == "models/p_knife.mdl",
               "v0.10.3: CS weapon_knife resolves models/p_knife.mdl");

        const auto gren_cands = runtime::Engine::resolve_held_weapon_model_candidates("weapon_handgrenade", "models/w_grenade.mdl");
        expect(!gren_cands.empty() && gren_cands.front() == "models/p_grenade.mdl",
               "v0.10.3: HL1 weapon_handgrenade prefers models/p_grenade.mdl");
    }

    // 2. Build a 4-bone humanoid MDL v10 (Pelvis -> L Thigh, Pelvis -> Spine -> Bip01 R Hand)
    //    Seq 0 ("run", looping, 1 blend, 2 frames @ 10 fps): moves L Thigh X from 0 -> 20
    //    Seq 1 ("ref_shoot_mp5", non-looping, 2 blends, 2 frames @ 10 fps):
    //      - Blend 0 (down): Spine Z = -10, R Hand X = 10 -> 18 (recoil)
    //      - Blend 1 (up):   Spine Z = +10, R Hand X = 10 -> 18 (recoil)
    std::vector<u8> mdl(244, 0);
    write_le<u32>(mdl, 0, formats::kMdlMagicIdst);
    write_le<i32>(mdl, 4, formats::kMdlVersionGoldSrc);
    std::memcpy(mdl.data() + 8, "models/player.mdl", 17);

    const i32 bone_ofs = static_cast<i32>(mdl.size());
    mdl.resize(mdl.size() + 4 * 112, 0);
    auto set_bone = [&](int idx, const char* name, i32 parent, f32 tx, f32 ty, f32 tz) {
        const std::size_t bo = static_cast<std::size_t>(bone_ofs) + static_cast<std::size_t>(idx) * 112u;
        std::memcpy(mdl.data() + bo, name, std::min<std::size_t>(std::strlen(name), 31u));
        write_le<i32>(mdl, bo + 32, parent);
        write_le<f32>(mdl, bo + 64 + 0, tx);
        write_le<f32>(mdl, bo + 64 + 4, ty);
        write_le<f32>(mdl, bo + 64 + 8, tz);
        for (int c = 0; c < 6; ++c) {
            write_le<f32>(mdl, bo + 88 + static_cast<std::size_t>(c) * 4u, 1.0f);
        }
    };
    set_bone(0, "Bip01 Pelvis", -1, 0.0f, 0.0f, 0.0f);
    set_bone(1, "Bip01 L Thigh", 0, 0.0f, 0.0f, -10.0f);
    set_bone(2, "Bip01 Spine",   0, 0.0f, 0.0f, 12.0f);
    set_bone(3, "Bip01 R Hand",  2, 10.0f, -6.0f, 0.0f);

    // Seq 0 anim data (1 blend x 4 bones = 48 bytes header)
    const i32 anim0_ofs = static_cast<i32>(mdl.size());
    mdl.resize(mdl.size() + 4 * 12, 0);
    // Bone 1 (L Thigh) channel 0 (tx): [0, 20]
    const u16 b1_tx_rel = static_cast<u16>(mdl.size() - (static_cast<std::size_t>(anim0_ofs) + 1u * 12u));
    write_le<u16>(mdl, static_cast<std::size_t>(anim0_ofs) + 1u * 12u + 0u, b1_tx_rel);
    mdl.push_back(2u); mdl.push_back(2u);
    append_le<i16>(mdl, 0); append_le<i16>(mdl, 20);

    // Seq 1 anim data (2 blends x 4 bones = 96 bytes header)
    const i32 anim1_ofs = static_cast<i32>(mdl.size());
    mdl.resize(mdl.size() + 8 * 12, 0);
    // Blend 0, Bone 2 (Spine) channel 2 (tz delta = -10 => 12 - 10 = 2)
    {
        const std::size_t entry = static_cast<std::size_t>(anim1_ofs) + (0u * 4u + 2u) * 12u;
        write_le<u16>(mdl, entry + 4u, static_cast<u16>(mdl.size() - entry));
        mdl.push_back(2u); mdl.push_back(2u);
        append_le<i16>(mdl, -10); append_le<i16>(mdl, -10);
    }
    // Blend 0, Bone 3 (R Hand) channel 0 (tx delta = [0, +8] => 10 -> 18)
    {
        const std::size_t entry = static_cast<std::size_t>(anim1_ofs) + (0u * 4u + 3u) * 12u;
        write_le<u16>(mdl, entry + 0u, static_cast<u16>(mdl.size() - entry));
        mdl.push_back(2u); mdl.push_back(2u);
        append_le<i16>(mdl, 0); append_le<i16>(mdl, 8);
    }
    // Blend 1, Bone 2 (Spine) channel 2 (tz delta = +10 => 12 + 10 = 22)
    {
        const std::size_t entry = static_cast<std::size_t>(anim1_ofs) + (1u * 4u + 2u) * 12u;
        write_le<u16>(mdl, entry + 4u, static_cast<u16>(mdl.size() - entry));
        mdl.push_back(2u); mdl.push_back(2u);
        append_le<i16>(mdl, 10); append_le<i16>(mdl, 10);
    }
    // Blend 1, Bone 3 (R Hand) channel 0 (tx delta = [0, +8] => 10 -> 18)
    {
        const std::size_t entry = static_cast<std::size_t>(anim1_ofs) + (1u * 4u + 3u) * 12u;
        write_le<u16>(mdl, entry + 0u, static_cast<u16>(mdl.size() - entry));
        mdl.push_back(2u); mdl.push_back(2u);
        append_le<i16>(mdl, 0); append_le<i16>(mdl, 8);
    }

    const i32 seq_ofs = static_cast<i32>(mdl.size());
    mdl.resize(mdl.size() + 2 * 176, 0);
    // Seq 0: "run"
    std::memcpy(mdl.data() + seq_ofs, "run", 3);
    write_le<f32>(mdl, static_cast<std::size_t>(seq_ofs) + 32, 10.0f);
    write_le<i32>(mdl, static_cast<std::size_t>(seq_ofs) + 36, 1); // looping
    write_le<i32>(mdl, static_cast<std::size_t>(seq_ofs) + 56, 2);
    write_le<i32>(mdl, static_cast<std::size_t>(seq_ofs) + 120, 1); // numblends = 1
    write_le<i32>(mdl, static_cast<std::size_t>(seq_ofs) + 124, anim0_ofs);
    // Seq 1: "ref_shoot_mp5" (non-looping, 2 blends)
    const std::size_t seq1 = static_cast<std::size_t>(seq_ofs) + 176u;
    std::memcpy(mdl.data() + seq1, "ref_shoot_mp5", 13);
    write_le<f32>(mdl, seq1 + 32, 10.0f);
    write_le<i32>(mdl, seq1 + 36, 0); // non-looping
    write_le<i32>(mdl, seq1 + 56, 2);
    write_le<i32>(mdl, seq1 + 120, 2); // numblends = 2
    write_le<i32>(mdl, seq1 + 124, anim1_ofs);

    // 3 vertices: v0 skinned to bone 1 (L Thigh), v1 skinned to bone 2 (Spine), v2 skinned to bone 3 (R Hand)
    const i32 vert_ofs = static_cast<i32>(mdl.size());
    for (int i = 0; i < 3; ++i) {
        append_le<f32>(mdl, 0.0f); append_le<f32>(mdl, 0.0f); append_le<f32>(mdl, 0.0f);
    }
    const i32 norm_ofs = static_cast<i32>(mdl.size());
    for (int i = 0; i < 3; ++i) {
        append_le<f32>(mdl, 0.0f); append_le<f32>(mdl, 0.0f); append_le<f32>(mdl, 1.0f);
    }
    const i32 vinfo_ofs = static_cast<i32>(mdl.size());
    mdl.insert(mdl.end(), {1u, 2u, 3u});

    const i32 tri_ofs = static_cast<i32>(mdl.size());
    append_le<i16>(mdl, 3);
    for (u16 i = 0; i < 3; ++i) {
        append_le<u16>(mdl, i); append_le<u16>(mdl, i);
        append_le<i16>(mdl, 0); append_le<i16>(mdl, 0);
    }
    append_le<i16>(mdl, 0);

    const i32 mesh_ofs = static_cast<i32>(mdl.size());
    append_le<i32>(mdl, 1); append_le<i32>(mdl, tri_ofs);
    append_le<i32>(mdl, 0); append_le<i32>(mdl, 3); append_le<i32>(mdl, 0);

    const i32 model_ofs = static_cast<i32>(mdl.size());
    mdl.resize(mdl.size() + 112, 0);
    write_le<i32>(mdl, static_cast<std::size_t>(model_ofs) + 72, 1);
    write_le<i32>(mdl, static_cast<std::size_t>(model_ofs) + 76, mesh_ofs);
    write_le<i32>(mdl, static_cast<std::size_t>(model_ofs) + 80, 3);
    write_le<i32>(mdl, static_cast<std::size_t>(model_ofs) + 84, vinfo_ofs);
    write_le<i32>(mdl, static_cast<std::size_t>(model_ofs) + 88, vert_ofs);
    write_le<i32>(mdl, static_cast<std::size_t>(model_ofs) + 92, 3);
    write_le<i32>(mdl, static_cast<std::size_t>(model_ofs) + 96, vinfo_ofs);
    write_le<i32>(mdl, static_cast<std::size_t>(model_ofs) + 100, norm_ofs);

    const i32 bp_ofs = static_cast<i32>(mdl.size());
    mdl.resize(mdl.size() + 76, 0);
    write_le<i32>(mdl, static_cast<std::size_t>(bp_ofs) + 64, 1);
    write_le<i32>(mdl, static_cast<std::size_t>(bp_ofs) + 72, model_ofs);

    write_le<i32>(mdl, 140, 4); write_le<i32>(mdl, 144, bone_ofs);
    write_le<i32>(mdl, 164, 2); write_le<i32>(mdl, 168, seq_ofs);
    write_le<i32>(mdl, 204, 1); write_le<i32>(mdl, 208, bp_ofs);

    auto player_res = formats::parse_mdl10(mdl);
    expect(player_res.ok() && player_res.value().sequences.size() == 2u &&
           player_res.value().sequences[1].num_blends == 2u,
           "v0.10.3: Multi-blend humanoid MDL parses num_blends == 2");
    if (!player_res) return;

    std::vector<formats::MdlVertex> posed_verts;
    std::vector<formats::MdlBoneMatrix> parent_bones;
    // Gait at t = 0.05s (mid-stride: L Thigh X == 10.0), Upper shoot at t = 0.0s (frame 0: R Hand X == 10.0, NOT clamped to 18.0!),
    // Pitch blend = 0.5 (level: Spine Z == 0.5 * 2 + 0.5 * 22 = 12.0 -> Y-up pos[1] == 12.0, NOT stuck at blend 0 = 2.0!)
    formats::evaluate_mdl10_layered_pose(
        player_res.value(),
        0u, 0.05f,
        1u, 0.0f,
        0.5f,
        false,
        posed_verts,
        &parent_bones
    );
    expect(posed_verts.size() == 3u && parent_bones.size() == 4u,
           "v0.10.3: evaluate_mdl10_layered_pose outputs posed vertices and bone matrices");
    expect(std::fabs(posed_verts[0].pos[0] - 10.0f) < 1e-3f,
           "v0.10.3: Lower-body gait layer drives L Thigh X to mid-stride 10.0");
    expect(std::fabs(posed_verts[1].pos[1] - 12.0f) < 1e-3f,
           "v0.10.3: Multi-blend pitch 0.5 interpolates Spine Y-up height to level 12.0 (instead of blend-0 2.0)");
    expect(std::fabs(posed_verts[2].pos[0] - 10.0f) < 1e-3f,
           "v0.10.3: Dedicated 0.0s upper action timer starts shoot sequence at frame 0 (X == 10.0)");

    // Verify upward pitch (1.0 -> Spine Y == 22.0) and mid-shot recoil (upper_t = 0.05s -> R Hand X == 14.0)
    formats::evaluate_mdl10_layered_pose(
        player_res.value(), 0u, 0.05f, 1u, 0.05f, 1.0f, false, posed_verts, &parent_bones
    );
    expect(std::fabs(posed_verts[1].pos[1] - 22.0f) < 1e-3f &&
           std::fabs(posed_verts[2].pos[0] - 14.0f) < 1e-3f,
           "v0.10.3: Upper-body pitch 1.0 & recoil timer advance independently of gait");

    // 3. Build a synthetic models/p_9mmar.mdl attachment with bone 0 = "Bip01 R Hand" and child bone 1 = "muzzle" (+12 X)
    //    and verify STUDIO_MERGE places muzzle directly at parent R Hand (14, -6, 22 GoldSrc -> X=26, Y=22, Z=6 in Y-up)!
    formats::Mdl10Model p_weapon{};
    p_weapon.name = "models/p_9mmar.mdl";
    p_weapon.bones.push_back(formats::MdlBone{"Bip01 R Hand", -1, {0, 0, 0, 0, 0, 0}, {1, 1, 1, 1, 1, 1}});
    p_weapon.bones.push_back(formats::MdlBone{"gun_muzzle",    0, {12.0f, 0.0f, 0.0f, 0, 0, 0}, {1, 1, 1, 1, 1, 1}});
    p_weapon.skinned_verts.push_back(formats::MdlSkinnedVertexRef{{0, 0, 0}, {0, 0, 1}, {0, 0}, 0u, 0u, false});
    p_weapon.skinned_verts.push_back(formats::MdlSkinnedVertexRef{{0, 0, 0}, {0, 0, 1}, {0, 0}, 1u, 1u, false});

    std::vector<formats::MdlVertex> merged_verts;
    const bool merged_ok = formats::evaluate_mdl10_merged_pose(
        p_weapon, player_res.value(), parent_bones, merged_verts
    );
    expect(merged_ok && merged_verts.size() == 2u,
           "v0.10.3: evaluate_mdl10_merged_pose binds p_*.mdl Bip01 R Hand to player skeleton");
    if (merged_ok) {
        // Parent R Hand in GoldSrc space is (14, -6, 22) -> Y-up (14, 22, 6); muzzle adds +12 X -> (26, 22, 6)
        expect(std::fabs(merged_verts[0].pos[0] - 14.0f) < 1e-3f &&
               std::fabs(merged_verts[0].pos[1] - 22.0f) < 1e-3f &&
               std::fabs(merged_verts[0].pos[2] - 6.0f) < 1e-3f,
               "v0.10.3: Merged p_*.mdl grip vertex matches exact evaluated Bip01 R Hand coordinates");
        expect(std::fabs(merged_verts[1].pos[0] - 26.0f) < 1e-3f &&
               std::fabs(merged_verts[1].pos[1] - 22.0f) < 1e-3f,
               "v0.10.3: Merged p_*.mdl child muzzle bone inherits parent hand transform + local offset");
    }

    Vec3 hand_yup{};
    expect(formats::find_mdl10_hand_anchor_yup(player_res.value(), parent_bones, hand_yup) &&
           std::fabs(hand_yup.x - 14.0f) < 1e-3f && std::fabs(hand_yup.y - 22.0f) < 1e-3f,
           "v0.10.3: find_mdl10_hand_anchor_yup extracts right-hand fallback anchor");
}

void test_v0104_core_spine_and_input() {
    using namespace gsr;

    // 1. Shared GoldSrc Math: AngleVectors <-> VectorAngles, QuaternionSlerp, Mat3x4, BoxOnPlaneSide
    {
        Vec3 fwd{}, right{}, up{};
        math::angle_vectors_goldsrc({30.0f, 120.0f, 0.0f}, &fwd, &right, &up);
        expect(std::fabs(math::length(fwd) - 1.0f) < 1e-4f &&
               std::fabs(math::dot(fwd, right)) < 1e-4f &&
               std::fabs(math::dot(fwd, up)) < 1e-4f,
               "v0.10.4: angle_vectors_goldsrc produces orthonormal basis");
        const Vec3 roundtrip_ang = math::vector_angles_goldsrc(fwd);
        expect(std::fabs(roundtrip_ang.x - 30.0f) < 1e-2f &&
               std::fabs(roundtrip_ang.y - 120.0f) < 1e-2f,
               "v0.10.4: vector_angles_goldsrc inverts angle_vectors_goldsrc accurately");

        const auto q0 = math::quat_from_euler_rad(0.0f, 0.0f, 0.0f);
        const auto q1 = math::quat_from_euler_rad(0.0f, 0.0f, math::kPi * 0.5f);
        const auto qm = math::quat_slerp(q0, q1, 0.5f);
        const auto m_mid = math::mat3x4_from_quat_pos(qm, {10.0f, 20.0f, 30.0f});
        const Vec3 p_world = math::mat3x4_transform_point(m_mid, {10.0f, 0.0f, 0.0f});
        const Vec3 p_local = math::mat3x4_inverse_transform_point(m_mid, p_world);
        expect(std::fabs(p_world.x - (10.0f + 10.0f * 0.70710678f)) < 1e-2f &&
               std::fabs(p_world.y - (20.0f + 10.0f * 0.70710678f)) < 1e-2f &&
               std::fabs(p_local.x - 10.0f) < 1e-3f &&
               std::fabs(p_local.y) < 1e-3f &&
               std::fabs(p_local.z) < 1e-3f,
               "v0.10.4: quat_slerp + Mat3x4 forward/inverse point transforms match 45-deg Z rotation");

        const auto m_child = math::mat3x4_from_quat_pos(q0, {5.0f, 0.0f, 0.0f});
        const auto m_cat = math::mat3x4_concat(m_mid, m_child);
        const Vec3 p_cat = math::mat3x4_transform_point(m_cat, {5.0f, 0.0f, 0.0f});
        expect(math::distance(p_cat, p_world) < 1e-3f,
               "v0.10.4: mat3x4_concat composes parent-child bone transforms identically");

        expect(math::box_on_plane_side({10.0f, -5.0f, -5.0f}, {20.0f, 5.0f, 5.0f}, {1.0f, 0.0f, 0.0f}, 4.0f) == 1 &&
               math::box_on_plane_side({-20.0f, -5.0f, -5.0f}, {-10.0f, 5.0f, 5.0f}, {1.0f, 0.0f, 0.0f}, 4.0f) == 2 &&
               math::box_on_plane_side({-2.0f, -5.0f, -5.0f}, {12.0f, 5.0f, 5.0f}, {1.0f, 0.0f, 0.0f}, 4.0f) == 3,
               "v0.10.4: box_on_plane_side classifies front (1), back (2), and straddling (3) boxes");
    }

    // 2. Flagged CVars (FCVAR_ARCHIVE, FCVAR_CHEAT, FCVAR_PROTECTED, bounds clamping, change callbacks) & Cbuf / wait
    {
        core::Console con;
        con.register_cvar("sv_cheats", "0", "Cheats", core::FCVAR_SERVER);
        con.register_cvar_bounded("volume", "0.8", 0.0f, 1.0f, "Master volume", core::FCVAR_ARCHIVE);
        con.register_cvar("rcon_password", "secret123", "RCON", core::FCVAR_PROTECTED);
        con.register_cvar("test_cheat_var", "1", "Cheat var", core::FCVAR_CHEAT);

        int cb_fires = 0;
        f32 last_vol = -1.0f;
        con.set_cvar_change_callback("volume", [&](const core::CVar& cv, std::string_view) {
            ++cb_fires;
            last_vol = cv.float_value;
        });

        con.execute_line("volume 2.5");
        expect(std::fabs(con.get_float("volume") - 1.0f) < 1e-4f && cb_fires == 1 && std::fabs(last_vol - 1.0f) < 1e-4f,
               "v0.10.4: Bounded CVar clamps out-of-range values and fires change callback outside mutex");

        con.execute_line("test_cheat_var 5");
        expect(con.get_int("test_cheat_var") == 1,
               "v0.10.4: FCVAR_CHEAT blocks interactive console modification when sv_cheats is 0");
        con.execute_line("sv_cheats 1; test_cheat_var 5");
        expect(con.get_int("test_cheat_var") == 5,
               "v0.10.4: FCVAR_CHEAT allows modification when sv_cheats is 1");

        const std::string archived = con.serialize_archived_cvars();
        expect(archived.find("volume \"1\"") != std::string::npos &&
               archived.find("rcon_password") == std::string::npos,
               "v0.10.4: serialize_archived_cvars exports FCVAR_ARCHIVE and omits FCVAR_PROTECTED secrets");

        int step_counter = 0;
        con.register_command("inc_step", [&](const std::vector<std::string>&) { ++step_counter; });
        con.execute_line("inc_step; wait; inc_step; wait 2; inc_step");
        expect(step_counter == 1 && con.has_pending_cbuf(),
               "v0.10.4: `wait` defers subsequent statements on the same console line into Cbuf");
        con.cbuf_execute();
        expect(step_counter == 2 && con.cbuf_wait_frames() == 1u,
               "v0.10.4: Next frame cbuf_execute runs second command and honors `wait 2` countdown");
        con.cbuf_execute();
        expect(step_counter == 2,
               "v0.10.4: `wait 2` holds execution for the intermediate frame");
        con.cbuf_execute();
        expect(step_counter == 3 && !con.has_pending_cbuf(),
               "v0.10.4: Final deferred statement executes cleanly once wait countdown reaches zero");

        const auto ac = con.autocomplete("test_ch");
        expect(ac.size() == 1u && ac[0] == "test_cheat_var",
               "v0.10.4: Console::autocomplete matches registered CVars and commands");
    }

    // 3. VFS GoldSrc Search Chain (_downloads > _addon > _hd > mod > valve > platform), Custom .pak, Writable Layer & Mixed-Case Map/Asset Load
    {
        const auto tmp_root = std::filesystem::temp_directory_path() / "gsr_v0104_vfs_chain";
        std::error_code ec;
        std::filesystem::remove_all(tmp_root, ec);
        std::filesystem::create_directories(tmp_root / "valve" / "Sound" / "Weapons", ec);
        std::filesystem::create_directories(tmp_root / "cstrike" / "MAPS", ec);
        std::filesystem::create_directories(tmp_root / "cstrike_hd" / "models", ec);
        std::filesystem::create_directories(tmp_root / "cstrike_downloads" / "maps", ec);
        std::filesystem::create_directories(tmp_root / "platform" / "resource", ec);

        auto write_str = [](const std::filesystem::path& p, std::string_view s) {
            std::ofstream f(p, std::ios::binary);
            f.write(s.data(), static_cast<std::streamsize>(s.size()));
        };
        write_str(tmp_root / "cstrike" / "liblist.gam", "game \"Counter-Strike\"\nfallback_dir \"valve\"\n");
        write_str(tmp_root / "cstrike_hd" / "models" / "Player.mdl", "hd_mdl");
        write_str(tmp_root / "platform" / "resource" / "TrackerScheme.res", "platform_res");
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        {
            std::ofstream mf(tmp_root / "cstrike" / "MAPS" / "DE_Dust2_CaseTest.BSP", std::ios::binary);
            mf.write(reinterpret_cast<const char*>(bsp_bytes.data()), static_cast<std::streamsize>(bsp_bytes.size()));
        }

        // Write a custom non-numbered addon_extra.pak inside cstrike/
        {
            const std::string payload = "custom_pak_ok";
            const u32 data_ofs = 12u;
            const u32 dir_ofs = data_ofs + static_cast<u32>(payload.size());
            std::vector<u8> pak{'P', 'A', 'C', 'K'};
            auto push_u32 = [&](u32 v) {
                pak.push_back(static_cast<u8>(v & 0xFFu));
                pak.push_back(static_cast<u8>((v >> 8u) & 0xFFu));
                pak.push_back(static_cast<u8>((v >> 16u) & 0xFFu));
                pak.push_back(static_cast<u8>((v >> 24u) & 0xFFu));
            };
            push_u32(dir_ofs);
            push_u32(64u);
            pak.insert(pak.end(), payload.begin(), payload.end());
            const std::size_t base = pak.size();
            pak.resize(base + 56u, 0u);
            const char* ename = "gfx/CustomPak.txt";
            std::memcpy(pak.data() + base, ename, std::strlen(ename));
            push_u32(data_ofs);
            push_u32(static_cast<u32>(payload.size()));
            std::ofstream pf(tmp_root / "cstrike" / "addon_extra.pak", std::ios::binary);
            pf.write(reinterpret_cast<const char*>(pak.data()), static_cast<std::streamsize>(pak.size()));
        }

        core::Vfs vfs;
        const auto mounted = vfs.mount_goldsrc_search_chain(tmp_root, "cstrike", "valve");
        expect(mounted.size() >= 4u, "v0.10.4: mount_goldsrc_search_chain mounts _downloads, _hd, mod, valve, and platform");
        expect(vfs.exists("models/player.mdl") && vfs.exists("resource/trackerscheme.res") && vfs.exists("gfx/custompak.txt"),
               "v0.10.4: VFS resolves _hd, platform, and non-numbered custom .pak case-insensitively");

        const std::string cfg_out = "bind \"space\" \"+jump\"\n";
        expect(vfs.write_file("userconfig.cfg", std::span<const u8>(reinterpret_cast<const u8*>(cfg_out.data()), cfg_out.size())).ok(),
               "v0.10.4: VFS writable layer writes userconfig.cfg into primary mod root");
        expect(!vfs.write_file("../escape.cfg", std::span<const u8>(reinterpret_cast<const u8*>(cfg_out.data()), cfg_out.size())).ok(),
               "v0.10.4: VFS writable layer blocks .. path traversal");

        // 4. End-to-End Engine `map` mixed-case POSIX load + `bind` / `+/-` hold action movement & custom rebind
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.base_path = tmp_root;
        cfg.game_dir = "cstrike";
        expect(engine.initialize(cfg).ok(), "v0.10.4: Engine initializes on multi-dir mod root");
        (void)engine.set_game_folder(tmp_root / "cstrike");

        expect(engine.execute_command("map de_dust2_casetest") && engine.has_loaded_world(),
               "v0.10.4: `map` command loads mixed-case MAPS/DE_Dust2_CaseTest.BSP on POSIX via VFS");

        // Switch to testchamber with mp_freezetime 0 and verify `bind` + `+forward` / `-forward` + `mwheeldown` jump pulse
        engine.console().set_cvar("mp_freezetime", "0");
        expect(engine.load_bundled_testchamber().ok(), "v0.10.4: Load testchamber for keybind movement verification");
        physics::MoveCommand settle_cmd{};
        for (int i = 0; i < 10; ++i) engine.step_player(settle_cmd, 0.02f);
        const Vec3 pos0 = engine.player().origin_goldsrc();

        engine.execute_command("bind x \"+forward\"");
        expect(engine.handle_key_event("x", true), "v0.10.4: Pressing newly bound key 'x' dispatches +forward");
        physics::MoveCommand empty_cmd{};
        for (int i = 0; i < 12; ++i) {
            engine.step_player(empty_cmd, 0.02f);
        }
        const Vec3 pos1 = engine.player().origin_goldsrc();
        const f32 moved_dist = std::hypot(pos1.x - pos0.x, pos1.y - pos0.y);
        expect(moved_dist > 10.0f,
               "v0.10.4: Bound +forward key moves player through Engine::step_player without hardcoded OS MoveCommand");

        expect(engine.handle_key_event("x", false), "v0.10.4: Releasing bound key 'x' dispatches -forward");
        engine.execute_command("unbind x");
        expect(engine.get_key_binding("x").empty() && !engine.handle_key_event("x", true),
               "v0.10.4: `unbind` removes binding so key press no longer fires action");

        for (int i = 0; i < 10; ++i) engine.step_player(empty_cmd, 0.02f);
        // Scroll-wheel +jump pulse (CS 1.6 mwheeldown bhop bind!)
        engine.execute_command("bind mwheeldown \"+jump\"");
        expect(engine.handle_mouse_wheel(-1), "v0.10.4: Mouse wheel down fires bound +jump");
        engine.step_player(empty_cmd, 0.02f);
        expect(engine.player().velocity_goldsrc().z > 50.0f,
               "v0.10.4: Scroll-wheel +jump bind triggers jump impulse and auto-releases after step_player");

        engine.shutdown();
        std::filesystem::remove_all(tmp_root, ec);
    }
}

void test_v0104_formats_contracts() {
    using namespace gsr;

    // 1. WAD3 TYP_QPIC (0x42), TYP_FONT (0x46 qfont_t), and decals.wad Index-Alpha Miptex
    {
        // Build QPIC (2x2: pixel 0 = idx 1, pixel 1 = idx 255 transparent)
        std::vector<u8> qpic;
        append_le<u32>(qpic, 2u);
        append_le<u32>(qpic, 2u);
        qpic.insert(qpic.end(), {1u, 255u, 1u, 1u});
        append_le<u16>(qpic, 2u);
        qpic.insert(qpic.end(), {0u, 0u, 0u, 240u, 180u, 40u});

        // Build QFONT (256x16, 1 row, row_height 12, glyph 'A' @ offset 8 width 7)
        std::vector<u8> qfont(16u + 256u * 4u, 0u);
        write_le<u32>(qfont, 0u, 256u);
        write_le<u32>(qfont, 4u, 16u);
        write_le<u32>(qfont, 8u, 1u);
        write_le<u32>(qfont, 12u, 12u);
        write_le<u16>(qfont, 16u + static_cast<std::size_t>('A') * 4u + 0u, 8u);
        write_le<u16>(qfont, 16u + static_cast<std::size_t>('A') * 4u + 2u, 7u);
        qfont.resize(qfont.size() + 256u * 16u, 0u); // index 0 = transparent in qfont
        qfont[1040u + 8u] = 1u;                      // lit glyph pixel at 'A'
        append_le<u16>(qfont, 256u);
        for (int i = 0; i < 256; ++i) {
            qfont.push_back(i == 1 ? 250u : 0u);
            qfont.push_back(i == 1 ? 200u : 0u);
            qfont.push_back(i == 1 ? 100u : 0u);
        }

        std::vector<u8> gfx_wad{'W', 'A', 'D', '3'};
        append_le<i32>(gfx_wad, 2);
        const u32 qpic_ofs = 12u;
        const u32 qfont_ofs = qpic_ofs + static_cast<u32>(qpic.size());
        const u32 dir_ofs = qfont_ofs + static_cast<u32>(qfont.size());
        append_le<i32>(gfx_wad, static_cast<i32>(dir_ofs));
        gfx_wad.insert(gfx_wad.end(), qpic.begin(), qpic.end());
        gfx_wad.insert(gfx_wad.end(), qfont.begin(), qfont.end());

        auto push_wad_entry = [&](u32 ofs, u32 sz, u8 type, const char* name) {
            append_le<u32>(gfx_wad, ofs);
            append_le<u32>(gfx_wad, sz);
            append_le<u32>(gfx_wad, sz);
            gfx_wad.push_back(type);
            gfx_wad.push_back(0u);
            gfx_wad.push_back(0u);
            gfx_wad.push_back(0u);
            const std::size_t b = gfx_wad.size();
            gfx_wad.resize(b + 16u, 0u);
            std::memcpy(gfx_wad.data() + b, name, std::min<std::size_t>(15u, std::strlen(name)));
        };
        push_wad_entry(qpic_ofs, static_cast<u32>(qpic.size()), formats::kWad3TypeQpic, "CONBACK");
        push_wad_entry(qfont_ofs, static_cast<u32>(qfont.size()), formats::kWad3TypeFont, "CONCHARS");

        const auto pics = formats::decode_wad3_textures(gfx_wad);
        expect(pics.ok() && pics.value().size() == 1u &&
               pics.value()[0].rgba8[0] == 240u && pics.value()[0].rgba8[3] == 255u &&
               pics.value()[0].rgba8[7] == 0u,
               "v0.10.4: WAD3 TYP_QPIC (0x42) decodes palette RGB and index-255 transparency");

        const auto fonts = formats::decode_wad3_fonts(gfx_wad);
        expect(fonts.ok() && fonts.value().size() == 1u &&
               fonts.value()[0].row_height == 12u &&
               fonts.value()[0].glyphs[static_cast<std::size_t>('A')].start_offset == 8u &&
               fonts.value()[0].glyphs[static_cast<std::size_t>('A')].char_width == 7u &&
               fonts.value()[0].atlas.rgba8[8u * 4u + 3u] == 255u &&
               fonts.value()[0].atlas.rgba8[0u * 4u + 3u] == 0u,
               "v0.10.4: WAD3 TYP_FONT (0x46 qfont_t) decodes 256-glyph metrics and alpha bitmap");

        // Decals.wad index-alpha miptex: palette[255] = tint RGB (64, 32, 16), pixel index = coverage alpha (192)
        auto decal_mip = make_synthetic_miptex("{SHOT1", 8, 8, 0, 0, 0);
        decal_mip[40] = 192u;
        const std::size_t pal255 = decal_mip.size() - 3u;
        decal_mip[pal255 + 0] = 64u;
        decal_mip[pal255 + 1] = 32u;
        decal_mip[pal255 + 2] = 16u;
        const auto dec_tex = formats::decode_goldsrc_miptex(decal_mip, true);
        expect(dec_tex.ok() &&
               dec_tex.value().rgba8[0] == 64u &&
               dec_tex.value().rgba8[1] == 32u &&
               dec_tex.value().rgba8[2] == 16u &&
               dec_tex.value().rgba8[3] == 192u,
               "v0.10.4: decals.wad index-alpha miptex uses palette[255] RGB tint and index coverage alpha");
    }

    // 2. SPR v2 SPR_GROUP cumulative intervals & SPR_ANGLED 8-sector directional frames
    {
        std::vector<u8> spr(40u, 0u);
        write_le<u32>(spr, 0u, formats::kSprMagicIdsp);
        write_le<i32>(spr, 4u, formats::kSprVersionGoldSrc);
        write_le<i32>(spr, 8u, static_cast<i32>(formats::SprOrientation::Oriented));
        write_le<i32>(spr, 12u, static_cast<i32>(formats::SprTexFormat::Additive));
        write_le<f32>(spr, 16u, 24.0f);
        write_le<i32>(spr, 20u, 2);
        write_le<i32>(spr, 24u, 2);
        write_le<i32>(spr, 28u, 2); // 2 logical groups: group 0 = SPR_GROUP(2), group 1 = SPR_ANGLED(8)
        append_le<u16>(spr, 16u);
        for (int c = 0; c < 16; ++c) {
            spr.push_back(static_cast<u8>(c * 10));
            spr.push_back(0u);
            spr.push_back(0u);
        }
        auto push_spr_frame = [&](u8 pix_idx) {
            append_le<i32>(spr, -1);
            append_le<i32>(spr, 1);
            append_le<i32>(spr, 2);
            append_le<i32>(spr, 2);
            spr.insert(spr.end(), {pix_idx, pix_idx, pix_idx, pix_idx});
        };
        // Group 0: SPR_GROUP (1) with 2 sub-frames, cumulative intervals [0.10, 0.35]
        append_le<i32>(spr, 1);
        append_le<i32>(spr, 2);
        append_le<f32>(spr, 0.10f);
        append_le<f32>(spr, 0.35f);
        push_spr_frame(1u);
        push_spr_frame(2u);
        // Group 1: SPR_ANGLED (2) with 8 directional frames
        append_le<i32>(spr, 2);
        for (u8 a = 0; a < 8u; ++a) {
            push_spr_frame(static_cast<u8>(3u + a));
        }

        const auto spr_res = formats::parse_spr2(spr);
        expect(spr_res.ok() && spr_res.value().frames.size() == 10u && spr_res.value().groups.size() == 2u,
               "v0.10.4: parse_spr2 decodes SPR_GROUP + SPR_ANGLED multi-frame sprite");
        if (spr_res) {
            const auto& sm = spr_res.value();
            expect(formats::select_spr2_frame(sm, 0u, 0.05f) == 0u &&
                   formats::select_spr2_frame(sm, 0u, 0.20f) == 1u &&
                   formats::select_spr2_frame(sm, 0u, 0.40f) == 0u,
                   "v0.10.4: select_spr2_frame honors cumulative SPR_GROUP intervals and loops cleanly");
            expect(formats::select_spr2_frame(sm, 1u, 0.0f, 0.0f) == 2u &&
                   formats::select_spr2_frame(sm, 1u, 0.0f, 90.0f) == 4u &&
                   formats::select_spr2_frame(sm, 1u, 0.0f, 180.0f) == 6u &&
                   formats::select_spr2_frame(sm, 1u, 0.0f, -45.0f) == 9u,
                   "v0.10.4: select_spr2_frame maps 8-way SPR_ANGLED viewer azimuth sectors");
        }
    }

    // 3. Auxiliary Game Formats: materials.txt, titles.txt, skill.cfg
    {
        formats::MaterialSurfaceMap mats;
        mats.load_materials_txt(
            "// Valve materials.txt sample\n"
            "M C1A0_LABFLR1\n"
            "W CRATE02B\n"
            "Y GLASS_BRIGHT99\n"
        );
        expect(mats.classify("+0C1A0_LABFLR1_EXTRA") == formats::kCharTexMetal &&
               mats.classify("~crate02b") == formats::kCharTexWood &&
               mats.classify("{GLASS_BRIGHT99") == formats::kCharTexGlass &&
               mats.classify("{grate_catwalk") == formats::kCharTexGrate &&
               mats.classify("plain_wall") == formats::kCharTexConcrete,
               "v0.10.4: MaterialSurfaceMap strips prefixes to 12-char key and falls back to clean-room keywords");

        formats::TitleMessageTable titles;
        titles.parse(
            "$position -1 0.65\n"
            "$effect 2\n"
            "$color 255 160 0\n"
            "$color2 255 255 255\n"
            "$fadein 0.02\n"
            "$holdtime 3.5\n"
            "C0A0TITLE\n"
            "{\n"
            "BLACK MESA INBOUND\n"
            "}\n"
        );
        const auto* tmsg = titles.find("c0a0title");
        expect(tmsg != nullptr && tmsg->effect == 2 &&
               tmsg->color1[0] == 255u && tmsg->color1[1] == 160u &&
               std::fabs(tmsg->hold_time - 3.5f) < 1e-4f &&
               tmsg->text == "BLACK MESA INBOUND",
               "v0.10.4: TitleMessageTable parses $effect/$color/$holdtime state and message block");

        formats::SkillTable skills;
        skills.parse("sk_hgrunt_health1 \"40\"\nsk_hgrunt_health2 \"55\"\nsk_hgrunt_health3 \"95\"\n");
        expect(std::fabs(skills.get("sk_hgrunt_health", 1) - 40.0f) < 1e-4f &&
               std::fabs(skills.get("sk_hgrunt_health", 2) - 55.0f) < 1e-4f &&
               std::fabs(skills.get("sk_hgrunt_health", 3) - 95.0f) < 1e-4f,
               "v0.10.4: SkillTable resolves Easy (1), Normal (2), and Hard (3) tuning variables");
    }

    // 4. Full MDL v10 Hitboxes + Per-Bone OBB Raycaster, Attachments, Bone Controllers (0..3 + Mouth 4), Bodygroups & Skin Families
    {
        std::vector<u8> mdl(244u, 0u);
        write_le<u32>(mdl, 0u, formats::kMdlMagicIdst);
        write_le<i32>(mdl, 4u, formats::kMdlVersionGoldSrc);
        std::memcpy(mdl.data() + 8u, "sentry_turret.mdl", 17u);
        write_le<f32>(mdl, 76u, 0.0f); write_le<f32>(mdl, 80u, 0.0f); write_le<f32>(mdl, 84u, 36.0f); // eyeposition

        // 2 bones: bone 0 = "base" (origin 0,0,0; ZR controller = 0), bone 1 = "head" (parent 0, Z=+32; YR controller = 1)
        const i32 bone_ofs = static_cast<i32>(mdl.size());
        mdl.resize(mdl.size() + 2u * 112u, 0u);
        auto init_bone = [&](std::size_t idx, const char* name, i32 parent, Vec3 rest_pos, int ctrl_chan, i32 ctrl_idx) {
            const std::size_t b = static_cast<std::size_t>(bone_ofs) + idx * 112u;
            std::memcpy(mdl.data() + b, name, std::strlen(name));
            write_le<i32>(mdl, b + 32u, parent);
            for (int c = 0; c < 6; ++c) {
                write_le<i32>(mdl, b + 40u + static_cast<std::size_t>(c) * 4u, (c == ctrl_chan) ? ctrl_idx : -1);
                write_le<f32>(mdl, b + 88u + static_cast<std::size_t>(c) * 4u, 1.0f);
            }
            write_le<f32>(mdl, b + 64u, rest_pos.x);
            write_le<f32>(mdl, b + 68u, rest_pos.y);
            write_le<f32>(mdl, b + 72u, rest_pos.z);
        };
        init_bone(0u, "turret_base", -1, {0.0f, 0.0f, 0.0f}, 5, 0); // channel 5 = ZR -> controller 0
        init_bone(1u, "turret_head",  0, {0.0f, 0.0f, 32.0f}, 4, 1); // channel 4 = YR -> controller 1 (mouth)

        // 2 bone controllers (24B each): [0] = bone 0 ZR RLOOP [-180..180] index 0; [1] = bone 1 YR [0..30] index 4 (mouth)
        const i32 bc_ofs = static_cast<i32>(mdl.size());
        mdl.resize(mdl.size() + 2u * 24u, 0u);
        write_le<i32>(mdl, static_cast<std::size_t>(bc_ofs) + 0u, 0);
        write_le<i32>(mdl, static_cast<std::size_t>(bc_ofs) + 4u, formats::kStudioCtrlZR | formats::kStudioCtrlRLoop);
        write_le<f32>(mdl, static_cast<std::size_t>(bc_ofs) + 8u, -180.0f);
        write_le<f32>(mdl, static_cast<std::size_t>(bc_ofs) + 12u, 180.0f);
        write_le<i32>(mdl, static_cast<std::size_t>(bc_ofs) + 20u, 0);

        const std::size_t bc1 = static_cast<std::size_t>(bc_ofs) + 24u;
        write_le<i32>(mdl, bc1 + 0u, 1);
        write_le<i32>(mdl, bc1 + 4u, formats::kStudioCtrlYR);
        write_le<f32>(mdl, bc1 + 8u, 0.0f);
        write_le<f32>(mdl, bc1 + 12u, 30.0f);
        write_le<i32>(mdl, bc1 + 20u, 4);

        // 2 hitboxes (32B each): [0] Chest on bone 0; [1] Head on bone 1 extruded forward (+10..+24 along bone X!)
        const i32 hb_ofs = static_cast<i32>(mdl.size());
        mdl.resize(mdl.size() + 2u * 32u, 0u);
        auto write_hb = [&](std::size_t idx, i32 bone, i32 grp, Vec3 bmin, Vec3 bmax) {
            const std::size_t h = static_cast<std::size_t>(hb_ofs) + idx * 32u;
            write_le<i32>(mdl, h + 0u, bone);
            write_le<i32>(mdl, h + 4u, grp);
            write_le<f32>(mdl, h + 8u, bmin.x);  write_le<f32>(mdl, h + 12u, bmin.y); write_le<f32>(mdl, h + 16u, bmin.z);
            write_le<f32>(mdl, h + 20u, bmax.x); write_le<f32>(mdl, h + 24u, bmax.y); write_le<f32>(mdl, h + 28u, bmax.z);
        };
        write_hb(0u, 0, formats::kHitGroupChest, {-8.0f, -8.0f, 0.0f}, {8.0f, 8.0f, 24.0f});
        write_hb(1u, 1, formats::kHitGroupHead,  {10.0f, -5.0f, -5.0f}, {24.0f, 5.0f, 5.0f});

        // 1 attachment (88B): "muzzle" on bone 1 at local (+20, 0, 0)
        const i32 att_ofs = static_cast<i32>(mdl.size());
        mdl.resize(mdl.size() + 88u, 0u);
        std::memcpy(mdl.data() + att_ofs, "muzzle", 6u);
        write_le<i32>(mdl, static_cast<std::size_t>(att_ofs) + 36u, 1);
        write_le<f32>(mdl, static_cast<std::size_t>(att_ofs) + 40u, 20.0f);
        write_le<f32>(mdl, static_cast<std::size_t>(att_ofs) + 52u, 1.0f);

        // 1 idle sequence (176B)
        const i32 seq_ofs = static_cast<i32>(mdl.size());
        mdl.resize(mdl.size() + 176u, 0u);
        std::memcpy(mdl.data() + seq_ofs, "idle", 4u);
        write_le<f32>(mdl, static_cast<std::size_t>(seq_ofs) + 32u, 15.0f);
        write_le<i32>(mdl, static_cast<std::size_t>(seq_ofs) + 36u, 1);
        write_le<i32>(mdl, static_cast<std::size_t>(seq_ofs) + 56u, 1);
        write_le<i32>(mdl, static_cast<std::size_t>(seq_ofs) + 120u, 1);

        // 2 textures (80B headers + 2x2 indexed + 256*3 palette) & 2 skin families (numskinref=1, numskinfamilies=2 -> [0, 1])
        const i32 tex_hdr_ofs = static_cast<i32>(mdl.size());
        mdl.resize(mdl.size() + 2u * 80u, 0u);
        for (int ti = 0; ti < 2; ++ti) {
            const i32 px_ofs = static_cast<i32>(mdl.size());
            mdl.insert(mdl.end(), {0u, 0u, 0u, 0u});
            for (int c = 0; c < 256; ++c) {
                mdl.push_back(ti == 0 ? 40u : 220u);
                mdl.push_back(80u);
                mdl.push_back(ti == 0 ? 220u : 40u);
            }
            const std::size_t th = static_cast<std::size_t>(tex_hdr_ofs) + static_cast<std::size_t>(ti) * 80u;
            const char* tn = (ti == 0) ? "team_blue.bmp" : "team_red.bmp";
            std::memcpy(mdl.data() + th, tn, std::strlen(tn));
            write_le<i32>(mdl, th + 68u, 2);
            write_le<i32>(mdl, th + 72u, 2);
            write_le<i32>(mdl, th + 76u, px_ofs);
        }
        const i32 skin_ofs = static_cast<i32>(mdl.size());
        append_le<u16>(mdl, 0u); // family 0 -> tex 0
        append_le<u16>(mdl, 1u); // family 1 -> tex 1

        // 1 bodypart with 2 submodels: submodel 0 (1 tri = 3 indices), submodel 1 (2 tris = 6 indices)
        const i32 vert_ofs = static_cast<i32>(mdl.size());
        for (int v = 0; v < 4; ++v) {
            append_le<f32>(mdl, static_cast<f32>(v)); append_le<f32>(mdl, 0.0f); append_le<f32>(mdl, 0.0f);
        }
        const i32 norm_ofs = static_cast<i32>(mdl.size());
        for (int v = 0; v < 4; ++v) {
            append_le<f32>(mdl, 0.0f); append_le<f32>(mdl, 0.0f); append_le<f32>(mdl, 1.0f);
        }
        const i32 vinfo_ofs = static_cast<i32>(mdl.size());
        mdl.insert(mdl.end(), {1u, 1u, 1u, 1u});

        const i32 tri0_ofs = static_cast<i32>(mdl.size());
        append_le<i16>(mdl, 3);
        for (u16 k = 0; k < 3; ++k) {
            append_le<u16>(mdl, k); append_le<u16>(mdl, k); append_le<i16>(mdl, 0); append_le<i16>(mdl, 0);
        }
        append_le<i16>(mdl, 0);

        const i32 tri1_ofs = static_cast<i32>(mdl.size());
        append_le<i16>(mdl, 4); // strip of 4 verts = 2 triangles (6 indices)
        for (u16 k = 0; k < 4; ++k) {
            append_le<u16>(mdl, k); append_le<u16>(mdl, k); append_le<i16>(mdl, 0); append_le<i16>(mdl, 0);
        }
        append_le<i16>(mdl, 0);

        const i32 mesh0_ofs = static_cast<i32>(mdl.size());
        append_le<i32>(mdl, 1); append_le<i32>(mdl, tri0_ofs); append_le<i32>(mdl, 0); append_le<i32>(mdl, 3); append_le<i32>(mdl, 0);
        const i32 mesh1_ofs = static_cast<i32>(mdl.size());
        append_le<i32>(mdl, 2); append_le<i32>(mdl, tri1_ofs); append_le<i32>(mdl, 0); append_le<i32>(mdl, 4); append_le<i32>(mdl, 0);

        const i32 models_ofs = static_cast<i32>(mdl.size());
        mdl.resize(mdl.size() + 2u * 112u, 0u);
        for (int smi = 0; smi < 2; ++smi) {
            const std::size_t mo = static_cast<std::size_t>(models_ofs) + static_cast<std::size_t>(smi) * 112u;
            const char* smn = (smi == 0) ? "single_barrel" : "twin_barrel";
            std::memcpy(mdl.data() + mo, smn, std::strlen(smn));
            write_le<i32>(mdl, mo + 72u, 1);
            write_le<i32>(mdl, mo + 76u, smi == 0 ? mesh0_ofs : mesh1_ofs);
            write_le<i32>(mdl, mo + 80u, 4);
            write_le<i32>(mdl, mo + 84u, vinfo_ofs);
            write_le<i32>(mdl, mo + 88u, vert_ofs);
            write_le<i32>(mdl, mo + 92u, 4);
            write_le<i32>(mdl, mo + 96u, vinfo_ofs);
            write_le<i32>(mdl, mo + 100u, norm_ofs);
        }

        const i32 bp_ofs = static_cast<i32>(mdl.size());
        mdl.resize(mdl.size() + 76u, 0u);
        std::memcpy(mdl.data() + bp_ofs, "turret_gun", 10u);
        write_le<i32>(mdl, static_cast<std::size_t>(bp_ofs) + 64u, 2);
        write_le<i32>(mdl, static_cast<std::size_t>(bp_ofs) + 68u, 1);
        write_le<i32>(mdl, static_cast<std::size_t>(bp_ofs) + 72u, models_ofs);

        write_le<i32>(mdl, 72u, static_cast<i32>(mdl.size()));
        write_le<i32>(mdl, 140u, 2); write_le<i32>(mdl, 144u, bone_ofs);
        write_le<i32>(mdl, 148u, 2); write_le<i32>(mdl, 152u, bc_ofs);
        write_le<i32>(mdl, 156u, 2); write_le<i32>(mdl, 160u, hb_ofs);
        write_le<i32>(mdl, 164u, 1); write_le<i32>(mdl, 168u, seq_ofs);
        write_le<i32>(mdl, 180u, 2); write_le<i32>(mdl, 184u, tex_hdr_ofs);
        write_le<i32>(mdl, 192u, 1); write_le<i32>(mdl, 196u, 2); write_le<i32>(mdl, 200u, skin_ofs);
        write_le<i32>(mdl, 204u, 1); write_le<i32>(mdl, 208u, bp_ofs);
        write_le<i32>(mdl, 212u, 1); write_le<i32>(mdl, 216u, att_ofs);

        const auto parsed_res = formats::parse_mdl10(mdl);
        expect(parsed_res.ok(), "v0.10.4: Full 244B-header Studio MDL v10 parses cleanly");
        if (parsed_res) {
            const auto& tm = parsed_res.value();
            expect(tm.bone_controllers.size() == 2u && tm.hitboxes.size() == 2u &&
                   tm.attachments.size() == 1u && tm.num_skin_families == 2u &&
                   tm.bodyparts.size() == 1u && tm.bodyparts[0].submodels.size() == 2u,
                   "v0.10.4: MDL v10 populates bone_controllers, hitboxes, attachments, skin_families, and bodyparts");

            // Runtime bodygroup + skin family selection without re-parsing
            const i32 body1 = formats::calc_mdl10_body_value(tm, 0, 0u, 1);
            std::vector<formats::MdlMeshBatch> active_batches;
            formats::select_mdl10_body_batches(tm, body1, 1, active_batches);
            expect(body1 == 1 && tm.batches.size() == 1u && tm.batches[0].index_count == 3u &&
                   active_batches.size() == 1u && active_batches[0].index_count == 6u &&
                   active_batches[0].texture_index == 1u,
                   "v0.10.4: select_mdl10_body_batches switches submodel geometry and skin family in O(1)");

            // Rotate controller 0 by +90 deg around GoldSrc Z, mouth 4 neutral (0)
            formats::MdlControllerValues ctrl{};
            ctrl.controllers[0] = formats::MdlControllerValues::encode_value(tm.bone_controllers[0], 90.0f);
            ctrl.mouth = formats::MdlControllerValues::encode_value(tm.bone_controllers[1], 0.0f);

            std::vector<formats::MdlVertex> verts;
            std::vector<formats::MdlBoneMatrix> bones;
            formats::evaluate_mdl10_pose(tm, 0u, 0.0f, verts, 0.5f, &ctrl, &bones);

            Vec3 muzzle_g{}, muzzle_fwd{};
            expect(formats::evaluate_mdl10_attachment_goldsrc(tm, bones, 0u, muzzle_g, &muzzle_fwd) &&
                   std::fabs(muzzle_g.x) < 0.5f &&
                   std::fabs(muzzle_g.y - 20.0f) < 0.5f &&
                   std::fabs(muzzle_g.z - 32.0f) < 0.5f &&
                   std::fabs(muzzle_fwd.y - 1.0f) < 0.05f,
                   "v0.10.4: +90 deg RLOOP bone controller swings attachment 0 from (+20,0,32) to (0,+20,32)");

            // Per-bone OBB raycast in GoldSrc world space (entity at (100, 200, 0), yaw = 0):
            // Rotated head hitbox now occupies world (100 +/- 5, 200 + 10..24, 32 +/- 5)!
            const auto head_hit = formats::raycast_mdl10_hitboxes_goldsrc(
                tm, bones, Vec3{100.0f, 200.0f, 0.0f}, 0.0f,
                Vec3{50.0f, 218.0f, 32.0f}, Vec3{150.0f, 218.0f, 32.0f}
            );
            const auto unrot_miss = formats::raycast_mdl10_hitboxes_goldsrc(
                tm, bones, Vec3{100.0f, 200.0f, 0.0f}, 0.0f,
                Vec3{118.0f, 150.0f, 32.0f}, Vec3{118.0f, 250.0f, 32.0f}
            );
            expect(head_hit.hit && head_hit.hitgroup == formats::kHitGroupHead &&
                   std::fabs(formats::hitgroup_damage_multiplier_goldsrc(head_hit.hitgroup) - 4.0f) < 1e-4f &&
                   !unrot_miss.hit,
                   "v0.10.4: Per-bone OBB raycast hits controller-rotated HITGROUP_HEAD (4x) and misses unrotated space");

            // Mouth controller (index 4 = 64 -> +30 deg YR pitch: +X tilts downward in GoldSrc Z by -20*sin(30) = -10 -> Z = 22)
            ctrl.mouth = 64u;
            formats::evaluate_mdl10_pose(tm, 0u, 0.0f, verts, 0.5f, &ctrl, &bones);
            Vec3 pitched_muzzle{};
            expect(formats::evaluate_mdl10_attachment_goldsrc(tm, bones, 0u, pitched_muzzle) &&
                   std::fabs(pitched_muzzle.z - 22.0f) < 0.6f,
                   "v0.10.4: Mouth bone controller (index 4) pitches head bone and attachment cleanly");
        }
    }

    // 5. BSP v30 Leaf ambient_level[4], 64-Style 4-Layer Lightmap Restaging, R_LightPoint, and +0..+2 / +a / -0..-1 / scroll*
    {
        auto bsp = formats::generate_testchamber_bsp30();
        const auto hdr_res = formats::parse_bsp30_header(bsp);
        expect(hdr_res.ok(), "v0.10.4: parse_bsp30_header succeeds for Batch 2 BSP lighting test");
        if (hdr_res) {
            const auto& hdr = hdr_res.value();
            // Append 2 synthetic 28B dleaf_t records (leaf 0 solid, leaf 1 empty with bounds + ambient_level[4])
            const i32 syn_leaves_ofs = static_cast<i32>(bsp.size());
            bsp.resize(bsp.size() + 2u * 28u, 0u);
            write_le<i32>(bsp, static_cast<std::size_t>(syn_leaves_ofs) + 0u, -2); // CONTENTS_SOLID
            const std::size_t leaf1 = static_cast<std::size_t>(syn_leaves_ofs) + 28u;
            write_le<i32>(bsp, leaf1 + 0u, -1); // CONTENTS_EMPTY
            write_le<i32>(bsp, leaf1 + 4u, -1);
            write_le<i16>(bsp, leaf1 + 8u, -256);
            write_le<i16>(bsp, leaf1 + 14u, 256);
            bsp[leaf1 + 24u] = 15u;  // AMBIENT_WATER
            bsp[leaf1 + 25u] = 90u;  // AMBIENT_SKY
            bsp[leaf1 + 26u] = 30u;  // AMBIENT_SLIME
            bsp[leaf1 + 27u] = 200u; // AMBIENT_LAVA
            write_le<i32>(bsp, 4u + 10u * 8u, syn_leaves_ofs);
            write_le<i32>(bsp, 4u + 10u * 8u + 4u, 56);

            // Locate an upward-facing floor face in model 0 (normal.z > 0.5)
            const std::size_t planes_ofs = static_cast<std::size_t>(hdr.lumps[1].offset);
            const std::size_t faces_ofs  = static_cast<std::size_t>(hdr.lumps[7].offset);
            const std::size_t num_faces  = static_cast<std::size_t>(hdr.lumps[7].length) / 20u;
            std::size_t floor_fi = num_faces;
            for (std::size_t fi = 0; fi < num_faces; ++fi) {
                u16 pnum = 0; i16 side = 0;
                std::memcpy(&pnum, bsp.data() + faces_ofs + fi * 20u + 0u, 2u);
                std::memcpy(&side, bsp.data() + faces_ofs + fi * 20u + 2u, 2u);
                f32 nz = 0.0f;
                std::memcpy(&nz, bsp.data() + planes_ofs + static_cast<std::size_t>(pnum) * 20u + 8u, 4u);
                if (side != 0) nz = -nz;
                if (nz > 0.7f) {
                    floor_fi = fi;
                    break;
                }
            }
            expect(floor_fi < num_faces, "v0.10.4: Located upward-facing floor face in testchamber BSP");

            // Append 2-layer lighting data: layer 0 (style 0) = RGB(60, 60, 60), layer 1 (style 32 switchable!) = RGB(140, 80, 20)
            constexpr std::size_t kLayerPixels = 65u * 65u;
            const i32 new_lump_ofs = static_cast<i32>(bsp.size());
            // First test different block sizes by finding floor_fi's exact lightmap size after initial build!
            const auto probe_world = formats::build_bsp30_world(bsp);
            u32 floor_lm_px = 65u * 65u;
            Vec3 floor_sample_pt{0.0f, 0.0f, 32.0f};
            if (probe_world) {
                for (const auto& rec : probe_world.value().face_light_records) {
                    if (rec.face_index == floor_fi && rec.lm_w > 0u && rec.lm_h > 0u) {
                        floor_lm_px = static_cast<u32>(rec.lm_w) * static_cast<u32>(rec.lm_h);
                        floor_sample_pt = {
                            (rec.mins_goldsrc.x + rec.maxs_goldsrc.x) * 0.5f,
                            (rec.mins_goldsrc.y + rec.maxs_goldsrc.y) * 0.5f,
                            rec.maxs_goldsrc.z + 24.0f
                        };
                        break;
                    }
                }
            }
            const std::size_t actual_px = std::max<std::size_t>(1u, floor_lm_px);
            for (std::size_t p = 0; p < actual_px; ++p) {
                bsp.push_back(60u); bsp.push_back(60u); bsp.push_back(60u);
            }
            for (std::size_t p = 0; p < actual_px; ++p) {
                bsp.push_back(140u); bsp.push_back(80u); bsp.push_back(20u);
            }
            // Pad extra pixels in case any other face existed
            for (std::size_t p = 0; p < kLayerPixels; ++p) {
                bsp.push_back(0u); bsp.push_back(0u); bsp.push_back(0u);
            }
            write_le<i32>(bsp, 4u + 8u * 8u, new_lump_ofs);
            write_le<i32>(bsp, 4u + 8u * 8u + 4u, static_cast<i32>(bsp.size()) - new_lump_ofs);
            for (std::size_t fi = 0; fi < num_faces; ++fi) {
                const std::size_t fb = faces_ofs + fi * 20u;
                if (fi == floor_fi) {
                    bsp[fb + 12u] = 0u;   // style 0 (normal)
                    bsp[fb + 13u] = 32u;  // style 32 (switchable named light > 11!)
                    bsp[fb + 14u] = 255u;
                    bsp[fb + 15u] = 255u;
                    write_le<i32>(bsp, fb + 16u, 0);
                } else {
                    bsp[fb + 12u] = 255u;
                    write_le<i32>(bsp, fb + 16u, -1);
                }
            }

            auto world_res = formats::build_bsp30_world(bsp);
            expect(world_res.ok(), "v0.10.4: 64-style 2-layer lit BSP builds cleanly");
            if (world_res) {
                auto& wm = world_res.value();
                expect(wm.pvs.leaves.size() > 1u &&
                       wm.pvs.leaves[1].ambient_level[0] == 15u &&
                       wm.pvs.leaves[1].ambient_level[1] == 90u &&
                       wm.pvs.leaves[1].ambient_level[3] == 200u,
                       "v0.10.4: dleaf_t ambient_level[4] parsed accurately");

                std::array<f32, formats::kMaxGoldSrcLightstyles> scales{};
                scales.fill(1.0f);
                const auto lit_on = formats::sample_bsp30_light_point_goldsrc(wm, floor_sample_pt, scales);
                expect(lit_on.hit_floor &&
                       std::fabs(lit_on.ambient_rgb.x - (200.0f / 255.0f)) < 0.02f &&
                       std::fabs(lit_on.ambient_rgb.y - (140.0f / 255.0f)) < 0.02f &&
                       std::fabs(lit_on.ambient_rgb.z - (80.0f / 255.0f)) < 0.02f,
                       "v0.10.4: R_LightPoint samples composited style 0 + style 32 floor lightmap (200,140,80)");

                // Switch style 32 OFF ("a" -> 0.0f) and restage dynamic lightmap atlas!
                scales[32] = formats::evaluate_goldsrc_lightstyle_scale("a", 0.0f);
                const u32 restaged = formats::restage_bsp30_dynamic_lightmaps(wm, scales);
                const auto lit_off = formats::sample_bsp30_light_point_goldsrc(wm, floor_sample_pt, scales);
                expect(restaged == 1u &&
                       std::fabs(lit_off.ambient_rgb.x - (60.0f / 255.0f)) < 0.02f &&
                       std::fabs(lit_off.ambient_rgb.y - (60.0f / 255.0f)) < 0.02f &&
                       std::fabs(lit_off.ambient_rgb.z - (60.0f / 255.0f)) < 0.02f,
                       "v0.10.4: Switching lightstyle 32 OFF restages atlas block and updates R_LightPoint to (60,60,60)");
            }
        }

        // Verify texture animation helper (+0..+2 at 5 Hz, +a toggle, -0..-1 random tile, scroll* flag)
        std::vector<formats::BspTextureAnimGroup> anims(6);
        anims[0].primary_frames = {0u, 1u, 2u};
        anims[0].alt_frames = {3u};
        anims[4].is_random_tiled = true;
        anims[4].primary_frames = {4u, 5u};
        expect(formats::resolve_bsp30_animated_texture(anims, 0u, 0.00f, 0u) == 0u &&
               formats::resolve_bsp30_animated_texture(anims, 0u, 0.21f, 0u) == 1u &&
               formats::resolve_bsp30_animated_texture(anims, 0u, 0.41f, 0u) == 2u &&
               formats::resolve_bsp30_animated_texture(anims, 0u, 0.61f, 0u) == 0u &&
               formats::resolve_bsp30_animated_texture(anims, 0u, 0.21f, 1u) == 3u &&
               formats::resolve_bsp30_animated_texture(anims, 4u, 0.00f, 0u, 1u) == 5u,
               "v0.10.4: resolve_bsp30_animated_texture cycles +0..+9 at 5 Hz, toggles +a..+j, and hashes -0..-9");
    }
}

void run_core_formats_contract_tests() {
    test_v0103_mdl10_layered_blends_and_p_model_merge();
    test_v0104_core_spine_and_input();
    test_v0104_formats_contracts();
}
