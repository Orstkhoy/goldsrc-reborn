#include "gsr/audio/audio_engine.hpp"
#include "gsr/audio/wav.hpp"
#include "gsr/core/cvar.hpp"
#include "gsr/core/job_system.hpp"
#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/core/vfs.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/mdl10.hpp"
#include "gsr/formats/spr.hpp"
#include "gsr/formats/test_map_gen.hpp"
#include "gsr/formats/tga.hpp"
#include "gsr/formats/wad3.hpp"
#include "gsr/net/bitbuf.hpp"
#include "gsr/net/client.hpp"
#include "gsr/net/netchan.hpp"
#include "gsr/net/server.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"
#include "gsr/runtime/engine.hpp"
#include "gsr/ui/hud_renderer.hpp"
#include "gsr/world/world_simulation.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

void expect(bool condition, const char* expr) {
    if (!condition) {
        std::cerr << "[FAIL] " << expr << "\n";
        ++g_failures;
    }
}

template <typename T>
void append_le(std::vector<gsr::u8>& buf, T value) {
    const std::size_t ofs = buf.size();
    buf.resize(ofs + sizeof(T));
    std::memcpy(buf.data() + ofs, &value, sizeof(T));
}

template <typename T>
void write_le(std::vector<gsr::u8>& buf, std::size_t offset, T value) {
    std::memcpy(buf.data() + offset, &value, sizeof(T));
}

std::vector<gsr::u8> make_synthetic_miptex(const char* name, gsr::u32 w, gsr::u32 h, gsr::u8 r, gsr::u8 g, gsr::u8 b) {
    std::vector<gsr::u8> data(40, 0);
    const std::size_t nlen = std::min<std::size_t>(std::strlen(name), 15);
    std::memcpy(data.data(), name, nlen);
    write_le<gsr::u32>(data, 16, w);
    write_le<gsr::u32>(data, 20, h);

    const gsr::u32 mip0_ofs = 40;
    const gsr::u32 mip0_sz = w * h;
    const gsr::u32 mip1_ofs = mip0_ofs + mip0_sz;
    const gsr::u32 mip1_sz = std::max(1u, w / 2) * std::max(1u, h / 2);
    const gsr::u32 mip2_ofs = mip1_ofs + mip1_sz;
    const gsr::u32 mip2_sz = std::max(1u, w / 4) * std::max(1u, h / 4);
    const gsr::u32 mip3_ofs = mip2_ofs + mip2_sz;
    const gsr::u32 mip3_sz = std::max(1u, w / 8) * std::max(1u, h / 8);

    write_le<gsr::u32>(data, 24, mip0_ofs);
    write_le<gsr::u32>(data, 28, mip1_ofs);
    write_le<gsr::u32>(data, 32, mip2_ofs);
    write_le<gsr::u32>(data, 36, mip3_ofs);

    data.resize(mip3_ofs + mip3_sz, 1u);
    append_le<gsr::u16>(data, 256u);
    for (int i = 0; i < 256; ++i) {
        data.push_back(i == 1 ? r : 0u);
        data.push_back(i == 1 ? g : 0u);
        data.push_back(i == 1 ? b : 0u);
    }
    return data;
}

void test_job_system() {
    gsr::core::JobSystem jobs(2);
    std::atomic<int> counter{0};
    for (int i = 0; i < 64; ++i) {
        jobs.enqueue([&counter]() { counter.fetch_add(1, std::memory_order_relaxed); });
    }
    jobs.wait_idle();
    expect(counter.load() == 64, "JobSystem executed all 64 tasks");
}

void test_cvar_and_console() {
    gsr::core::Console con;
    con.register_cvar("sv_gravity", "800", "Gravity");
    con.register_cvar("r_pvs", "1", "PVS");
    int ping_count = 0;
    con.register_command("ping", [&](const std::vector<std::string>&) { ++ping_count; });

    const std::string cfg =
        "// GoldSrc test config\n"
        "sv_gravity 200; r_pvs 0 // low gravity!\n"
        "ping\n";
    const gsr::u32 ran = con.execute_config(cfg);
    expect(ran == 2, "Console executed 2 non-comment lines");
    expect(std::fabs(con.get_float("sv_gravity") - 200.0f) < 1e-3f, "CVar sv_gravity updated to 200");
    expect(!con.get_bool("r_pvs", true), "CVar r_pvs updated to false");
    expect(ping_count == 1, "Console command callback invoked");
}

void test_vfs_priority() {
    const auto tmp_root = std::filesystem::temp_directory_path() / "gsr_vfs_test";
    const auto base_dir = tmp_root / "valve";
    const auto mod_dir = tmp_root / "cstrike";

    std::error_code ec;
    std::filesystem::remove_all(tmp_root, ec);
    std::filesystem::create_directories(base_dir, ec);
    std::filesystem::create_directories(mod_dir, ec);

    { std::ofstream f(base_dir / "config.cfg", std::ios::binary); f << "base"; }
    { std::ofstream f(mod_dir / "config.cfg", std::ios::binary); f << "override"; }

    gsr::core::Vfs vfs;
    vfs.mount_directory(base_dir, 0);
    vfs.mount_directory(mod_dir, 10);

    expect(vfs.exists("config.cfg"), "VFS finds config.cfg");
    auto res = vfs.read_file("config.cfg");
    expect(res.ok(), "VFS reads config.cfg");
    if (res) {
        std::string content(res.value().begin(), res.value().end());
        expect(content == "override", "VFS respects higher-priority mod mount");
    }
    std::filesystem::remove_all(tmp_root, ec);
}

void test_wad3_decode() {
    const auto miptex = make_synthetic_miptex("{GRATE01", 16, 16, 200, 120, 40);
    std::vector<gsr::u8> wad;
    wad.insert(wad.end(), {'W', 'A', 'D', '3'});
    append_le<gsr::i32>(wad, 1);
    append_le<gsr::i32>(wad, static_cast<gsr::i32>(12 + miptex.size()));
    wad.insert(wad.end(), miptex.begin(), miptex.end());

    append_le<gsr::u32>(wad, 12u);
    append_le<gsr::u32>(wad, static_cast<gsr::u32>(miptex.size()));
    append_le<gsr::u32>(wad, static_cast<gsr::u32>(miptex.size()));
    wad.push_back(gsr::formats::kWad3TypeMiptex);
    wad.push_back(0u); wad.push_back(0u); wad.push_back(0u);
    const std::size_t name_ofs = wad.size();
    wad.resize(name_ofs + 16, 0);
    std::memcpy(wad.data() + name_ofs, "{GRATE01", 8);

    auto decoded = gsr::formats::decode_wad3_textures(wad);
    expect(decoded.ok() && decoded.value().size() == 1, "WAD3 decoded 1 synthetic texture");
    if (decoded) {
        const auto& t = decoded.value()[0];
        expect(t.alpha_masked && t.rgba8[0] == 200, "WAD3 alpha-masked texture RGB decoded cleanly");
    }
}

void test_tga_and_spr2_decoders() {
    // 1. TGA
    std::vector<gsr::u8> tga(18, 0);
    tga[2] = 2; tga[12] = 2; tga[14] = 1; tga[16] = 24; tga[17] = 0x20;
    tga.insert(tga.end(), {10, 20, 30, 40, 50, 60});
    auto tga_res = gsr::formats::decode_tga(tga);
    expect(tga_res.ok() && tga_res.value().rgba8[0] == 30, "TGA decoder converts BGR->RGBA cleanly");

    // 2. SPR v2 ("IDSP", Additive format, 1 frame of 2x2 pixels)
    std::vector<gsr::u8> spr(40, 0);
    write_le<gsr::u32>(spr, 0, gsr::formats::kSprMagicIdsp);
    write_le<gsr::i32>(spr, 4, gsr::formats::kSprVersionGoldSrc);
    write_le<gsr::i32>(spr, 12, static_cast<gsr::i32>(gsr::formats::SprTexFormat::Additive));
    write_le<gsr::i32>(spr, 20, 2);
    write_le<gsr::i32>(spr, 24, 2);
    write_le<gsr::i32>(spr, 28, 1); // 1 frame
    append_le<gsr::u16>(spr, 256u);
    for (int i = 0; i < 256; ++i) {
        spr.push_back(i == 5 ? 250u : 0u);
        spr.push_back(i == 5 ? 180u : 0u);
        spr.push_back(i == 5 ? 60u : 0u);
    }
    append_le<gsr::i32>(spr, 0); // single frame (group=0)
    append_le<gsr::i32>(spr, 0); append_le<gsr::i32>(spr, 0);
    append_le<gsr::i32>(spr, 2); append_le<gsr::i32>(spr, 2);
    spr.insert(spr.end(), {5, 5, 5, 5});

    auto spr_res = gsr::formats::parse_spr2(spr);
    expect(spr_res.ok() && spr_res.value().frames.size() == 1, "SPR v2 decoder parses additive sprite");
    if (spr_res) {
        const auto& f = spr_res.value().frames[0];
        expect(f.width == 2 && f.height == 2 && f.rgba8[0] == 250 && f.rgba8[3] == 250, "SPR v2 additive alpha & RGB match");
    }
}

void test_animated_mdl10_rle_and_slerp() {
    // Synthetic MDL v10 with 1 bone, 1 sequence (2 frames, 10 fps) with RLE X-translation delta +10 on frame 1!
    std::vector<gsr::u8> mdl(244, 0);
    write_le<gsr::u32>(mdl, 0, gsr::formats::kMdlMagicIdst);
    write_le<gsr::i32>(mdl, 4, gsr::formats::kMdlVersionGoldSrc);
    std::memcpy(mdl.data() + 8, "models/anim_prop.mdl", 20);

    // Bone (112 bytes): parent=-1, scale[0]=1.0
    const gsr::i32 bone_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 112, 0);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bone_ofs) + 32, -1);
    write_le<gsr::f32>(mdl, static_cast<std::size_t>(bone_ofs) + 88, 1.0f); // scale[0] = 1.0

    // RLE Animation entry (mstudioanim_t = 12 bytes) + X-pos RLE stream right after it (offset = 12)
    const gsr::i32 anim_ofs = static_cast<gsr::i32>(mdl.size());
    append_le<gsr::u16>(mdl, 12u); // channel 0 (tx) relative offset = 12
    for (int c = 1; c < 6; ++c) append_le<gsr::u16>(mdl, 0u);
    // RLE header: valid=2, total=2, values = [0, 20]
    mdl.push_back(2u);
    mdl.push_back(2u);
    append_le<gsr::i16>(mdl, 0);
    append_le<gsr::i16>(mdl, 20);

    // Sequence descriptor (176 bytes): fps=10, numframes=2, animindex=anim_ofs, seqgroup=0
    const gsr::i32 seq_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 176, 0);
    std::memcpy(mdl.data() + seq_ofs, "idle", 4);
    write_le<gsr::f32>(mdl, static_cast<std::size_t>(seq_ofs) + 32, 10.0f);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 36, 1); // looping
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 52, 2); // 2 frames
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 100, anim_ofs);

    // Geometry: 3 verts, 3 norms, 1 tri strip
    const gsr::i32 vert_ofs = static_cast<gsr::i32>(mdl.size());
    const gsr::f32 vs[3][3] = {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}};
    for (const auto& v : vs) {
        append_le<gsr::f32>(mdl, v[0]); append_le<gsr::f32>(mdl, v[1]); append_le<gsr::f32>(mdl, v[2]);
    }
    const gsr::i32 norm_ofs = static_cast<gsr::i32>(mdl.size());
    for (int i = 0; i < 3; ++i) {
        append_le<gsr::f32>(mdl, 0.0f); append_le<gsr::f32>(mdl, 0.0f); append_le<gsr::f32>(mdl, 1.0f);
    }
    const gsr::i32 vinfo_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.insert(mdl.end(), {0, 0, 0});

    const gsr::i32 tri_ofs = static_cast<gsr::i32>(mdl.size());
    append_le<gsr::i16>(mdl, 3);
    for (gsr::u16 i = 0; i < 3; ++i) {
        append_le<gsr::u16>(mdl, i); append_le<gsr::u16>(mdl, i);
        append_le<gsr::i16>(mdl, 0); append_le<gsr::i16>(mdl, 0);
    }
    append_le<gsr::i16>(mdl, 0);

    const gsr::i32 mesh_ofs = static_cast<gsr::i32>(mdl.size());
    append_le<gsr::i32>(mdl, 1); append_le<gsr::i32>(mdl, tri_ofs);
    append_le<gsr::i32>(mdl, 0); append_le<gsr::i32>(mdl, 3); append_le<gsr::i32>(mdl, 0);

    const gsr::i32 model_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 112, 0);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 72, 1);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 76, mesh_ofs);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 80, 3);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 84, vinfo_ofs);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 88, vert_ofs);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 92, 3);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 96, vinfo_ofs);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 100, norm_ofs);

    const gsr::i32 bp_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 76, 0);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bp_ofs) + 64, 1);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bp_ofs) + 72, model_ofs);

    write_le<gsr::i32>(mdl, 140, 1); write_le<gsr::i32>(mdl, 144, bone_ofs);
    write_le<gsr::i32>(mdl, 164, 1); write_le<gsr::i32>(mdl, 168, seq_ofs);
    write_le<gsr::i32>(mdl, 204, 1); write_le<gsr::i32>(mdl, 208, bp_ofs);

    auto res = gsr::formats::parse_mdl10(mdl);
    expect(res.ok(), "Animated MDL v10 parses cleanly");
    if (res) {
        std::vector<gsr::formats::MdlVertex> pose_t0, pose_mid;
        gsr::formats::evaluate_mdl10_pose(res.value(), 0u, 0.0f, pose_t0);
        gsr::formats::evaluate_mdl10_pose(res.value(), 0u, 0.05f, pose_mid); // Halfway between frame 0 (x=0) and frame 1 (x=20)
        expect(std::fabs(pose_t0[0].pos[0] - 0.0f) < 1e-3f, "MDL frame 0 RLE pose X == 0");
        expect(std::fabs(pose_mid[0].pos[0] - 10.0f) < 1e-3f, "MDL interpolated mid-frame X == 10");
    }
}

void test_bsp_pvs_decompression() {
    // Two visible leaves (leaf 1 and leaf 2); leaf 1 sees ONLY leaf 1 (bit 0 = 1, bit 1 = 0)
    gsr::formats::BspPvsData pvs{};
    pvs.planes.push_back({{1.0f, 0.0f, 0.0f}, 0.0f});
    pvs.nodes.push_back({0, {-2, -3}}); // x >= 0 -> leaf 1 (-2 => -( -2 + 1 ) = 1); x < 0 -> leaf 2
    pvs.leaves.resize(3);
    pvs.leaves[1] = {-1, 0, 0, 1}; // vis_ofs = 0, marksurface[0] = face 0
    pvs.leaves[2] = {-1, 1, 1, 1}; // vis_ofs = 1, marksurface[1] = face 1
    pvs.marksurfaces = {0, 1};
    pvs.visibility = {0x01u, 0x02u}; // Leaf 1 sees only leaf 1; leaf 2 sees only leaf 2
    pvs.texture_count = 1;
    pvs.face_indices = {0, 1, 2, 3, 4, 5};
    pvs.face_spans = {
        {0, 0, 3, false, false},
        {0, 3, 3, false, false}
    };

    const gsr::i32 leaf = pvs.find_leaf_yup({50.0f, 0.0f, 0.0f});
    expect(leaf == 1, "PVS find_leaf_yup resolves leaf 1 for x > 0");

    std::vector<gsr::u32> out_idx;
    std::vector<gsr::formats::BspDrawBatch> out_batches;
    expect(pvs.build_visible_geometry(leaf, out_idx, out_batches), "PVS build_visible_geometry succeeds");
    expect(out_idx.size() == 3 && out_idx[0] == 0, "PVS culled unseen leaf 2 face (kept only 3 indices from leaf 1)");
}

void test_bundled_testchamber_and_physics() {
    const auto bsp_bytes = gsr::formats::generate_testchamber_bsp30();
    expect(bsp_bytes.size() > 4096, "Generated gsr_testchamber.bsp is non-trivial");

    auto world_res = gsr::formats::build_bsp30_world(bsp_bytes);
    expect(world_res.ok(), "Bundled gsr_testchamber.bsp parses cleanly into world mesh");

    gsr::physics::BspCollisionWorld col;
    auto col_res = col.load_from_bsp30(bsp_bytes);
    expect(col_res.ok() && col_res.value(), "Bundled gsr_testchamber.bsp builds valid BSP ClipNode collision world");

    gsr::physics::PlayerMove pm;
    pm.spawn_at_yup(world_res.value().spawn_position, world_res.value().spawn_yaw_radians);
    pm.set_noclip(false);

    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 60; ++i) pm.step(col, idle, 1.0f / 60.0f);
    expect(pm.is_on_ground(), "Player lands on test chamber floor under gravity");

    gsr::physics::MoveCommand jump_cmd{};
    jump_cmd.jump = true;
    pm.step(col, jump_cmd, 1.0f / 60.0f);
    expect(!pm.is_on_ground() && pm.velocity_goldsrc().z > 200.0f, "Jump lifts player off floor");

    // Verify Engine v0.4.0 boots testchamber, skybox, sprites, and CVar commands cleanly on Null RHI
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.load_default_testchamber = true;
    expect(engine.initialize(cfg).ok(), "Engine v0.4.2 initializes on Null RHI");
    expect(engine.loaded_world_info().sprite_count >= 2, "Testchamber emits glowing sprites");
    expect(std::fabs(engine.console().get_float("default_fov") - 90.0f) < 1e-3f, "default_fov initializes to 90");
    expect(std::fabs(engine.console().get_float("sensitivity") - 1.0f) < 1e-3f, "sensitivity initializes to 1.0");
    expect(!engine.console().get_bool("m_invert_y", true), "m_invert_y initializes to false");
    expect(engine.execute_command("sv_gravity 250; r_pvs 1; default_fov 105; sensitivity 1.5; m_invert_y 1; status"), "Engine console executes chained commands");
    expect(std::fabs(engine.console().get_float("sv_gravity") - 250.0f) < 1e-3f, "Engine sv_gravity CVar updated");
    expect(std::fabs(engine.console().get_float("default_fov") - 105.0f) < 1e-3f, "Engine default_fov CVar updated");
    expect(std::fabs(engine.console().get_float("sensitivity") - 1.5f) < 1e-3f, "Engine sensitivity CVar updated");
    expect(engine.console().get_bool("m_invert_y", false), "Engine m_invert_y CVar updated");
    engine.tick_once();
    engine.shutdown();
}

void test_wav_decoder_and_3d_audio_mixer() {
    // Construct a synthetic 16-bit mono PCM WAV with a GoldSrc 'cue ' loop marker at sample 64
    constexpr gsr::u32 kFrames = 256;
    std::vector<gsr::u8> wav;
    auto push_tag = [&](const char tag[4]) {
        for (int i = 0; i < 4; ++i) wav.push_back(static_cast<gsr::u8>(tag[i]));
    };
    push_tag("RIFF");
    append_le<gsr::u32>(wav, 0u); // patched below
    push_tag("WAVE");

    // fmt chunk (16 bytes)
    push_tag("fmt ");
    append_le<gsr::u32>(wav, 16u);
    append_le<gsr::u16>(wav, 1u);     // PCM
    append_le<gsr::u16>(wav, 1u);     // Mono
    append_le<gsr::u32>(wav, 22050u); // Sample rate
    append_le<gsr::u32>(wav, 44100u); // Byte rate
    append_le<gsr::u16>(wav, 2u);     // Block align
    append_le<gsr::u16>(wav, 16u);    // Bits per sample

    // data chunk (kFrames * 2 bytes of full-scale positive tone)
    push_tag("data");
    append_le<gsr::u32>(wav, kFrames * 2u);
    for (gsr::u32 i = 0; i < kFrames; ++i) {
        const gsr::i16 s = static_cast<gsr::i16>(20000.0f * std::sin(static_cast<gsr::f32>(i) * 0.25f));
        append_le<gsr::i16>(wav, s);
    }

    // GoldSrc cue chunk (4 + 24 = 28 bytes, dwSampleOffset = 64)
    push_tag("cue ");
    append_le<gsr::u32>(wav, 28u);
    append_le<gsr::u32>(wav, 1u); // 1 cue point
    append_le<gsr::u32>(wav, 0u); // dwName
    append_le<gsr::u32>(wav, 64u); // dwPosition
    push_tag("data");              // fccChunk
    append_le<gsr::u32>(wav, 0u);  // dwChunkStart
    append_le<gsr::u32>(wav, 0u);  // dwBlockStart
    append_le<gsr::u32>(wav, 64u); // dwSampleOffset

    write_le<gsr::u32>(wav, 4, static_cast<gsr::u32>(wav.size() - 8u));

    auto clip_res = gsr::audio::decode_wav(wav);
    expect(clip_res.ok(), "WAV decoder parses PCM16 + GoldSrc cue chunk");
    if (clip_res) {
        const auto& c = clip_res.value();
        expect(c.sample_rate == 22050u && c.channels == 1u && c.frame_count() == kFrames, "WAV metadata matches");
        expect(c.looping && c.loop_start_sample == 64u, "GoldSrc cue loop point detected at sample 64");
    }

    // Verify 3D stereo panning & distance attenuation on headless Null mixer
    gsr::audio::AudioEngine audio;
    expect(audio.initialize(gsr::audio::AudioBackendType::Null), "AudioEngine initializes on Null backend");
    expect(audio.load_wav_bytes("sound/test/tone.wav", wav), "AudioEngine registers WAV bytes");
    audio.set_master_volume(1.0f);
    audio.update_listener({0.0f, 64.0f, 0.0f}, 0.0f, 0.0f); // Facing -Z, right is +X

    gsr::audio::SoundPlayDesc desc{};
    desc.clip_name = "test/tone.wav";
    desc.position_yup = {200.0f, 64.0f, 0.0f}; // Directly to listener's RIGHT (+X)
    desc.spatial = true;
    desc.volume = 1.0f;
    desc.max_distance = 1000.0f;
    expect(audio.play(desc) != 0, "AudioEngine plays spatial voice");

    std::vector<gsr::f32> mix(512 * 2, 0.0f);
    audio.mix_stereo_f32(mix.data(), 512);
    gsr::f32 energy_l = 0.0f, energy_r = 0.0f;
    for (std::size_t i = 0; i < 512; ++i) {
        energy_l += mix[i * 2 + 0] * mix[i * 2 + 0];
        energy_r += mix[i * 2 + 1] * mix[i * 2 + 1];
    }
    expect(energy_r > 0.01f && energy_r > energy_l * 4.0f, "3D spatial mixer pans sound strongly to right ear");
    audio.shutdown();
}

void test_interactive_world_water_and_ladders() {
    // 1. GoldSrc dynamic lightstyles
    const auto ls0 = gsr::world::evaluate_goldsrc_lightstyles(0.0f);
    const auto ls1 = gsr::world::evaluate_goldsrc_lightstyles(0.2f);
    expect(std::fabs(ls0[0] - 1.0f) < 1e-4f, "Lightstyle 0 stays steady 1.0");
    expect(std::fabs(ls0[10] - ls1[10]) > 0.1f, "Lightstyle 10 (fluorescent flicker) animates over time");

    // 2. Boot upgraded v0.5.0 testchamber with door, button, ladder, water, teleporter, and ambient hum
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.load_default_testchamber = true;
    expect(engine.initialize(cfg).ok(), "Engine v0.5.0 boots testchamber cleanly");
    expect(engine.loaded_world_info().interactive_entity_count >= 3, "Testchamber spawns button, door, and teleporter");
    expect(!engine.world_sim().water_volumes().empty(), "Testchamber registers swimmable func_water volume");
    expect(!engine.world_sim().ladder_volumes().empty(), "Testchamber registers climbable func_ladder volume");
    expect(!engine.world_sim().ambient_emitters().empty(), "Testchamber registers ambient_generic emitter");

    // 3. Trigger door via console command `ent_fire chamber_door`
    expect(engine.world_sim().entity_state_by_targetname("chamber_door") == gsr::world::MoverState::Closed, "Blast door starts closed");
    expect(engine.execute_command("ent_fire chamber_door"), "ent_fire command succeeds");
    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 40; ++i) engine.step_player(idle, 1.0f / 60.0f);
    const auto door_state = engine.world_sim().entity_state_by_targetname("chamber_door");
    expect(door_state == gsr::world::MoverState::Opening || door_state == gsr::world::MoverState::Open,
           "Blast door opens smoothly when triggered");

    // 4. Water swimming physics test (place player inside cooling basin X=-340, Y=0, Z=36 -> Y-up (-340, 64, 0))
    gsr::physics::PlayerMove pm = engine.player();
    pm.spawn_at_yup({-340.0f, 64.0f, 0.0f}, 0.0f);
    pm.set_noclip(false);
    pm.step(engine.collision(), idle, 1.0f / 60.0f);
    expect(pm.water_level() >= 2, "Player detects waist-deep cooling tank water volume");
    const gsr::f32 water_z0 = pm.origin_goldsrc().z;
    gsr::physics::MoveCommand swim_up{};
    swim_up.jump = true;
    for (int i = 0; i < 12; ++i) pm.step(engine.collision(), swim_up, 1.0f / 60.0f);
    expect(pm.origin_goldsrc().z > water_z0 + 5.0f, "Player swims upward with Jump buoyancy in water");

    // 5. Ladder climbing physics test (place player against ladder at X=200, Y=192, Z=36 -> Y-up (200, 64, -192))
    pm.spawn_at_yup({200.0f, 64.0f, -192.0f}, 0.0f);
    const gsr::f32 z_before = pm.origin_goldsrc().z;
    gsr::physics::MoveCommand climb{};
    climb.forward = 1.0f;
    climb.pitch = 0.6f; // Look up while climbing
    for (int i = 0; i < 20; ++i) pm.step(engine.collision(), climb, 1.0f / 60.0f);
    expect(pm.origin_goldsrc().z > z_before + 15.0f, "Player climbs func_ladder upward cleanly");

    engine.shutdown();
}

void test_goldsrc_compat_bridges_and_2d_hud() {
    // 1. Parse classic GoldSrc sprites/hud.txt format
    const std::string sample_hud_txt =
        "3\n"
        "// Classic Half-Life HUD sprite layout\n"
        "number_0  640 640hud7   0   0  20 24\n"
        "cross     640 640hud7 176  72  24 24\n"
        "suit_full 640 640hud7  40  25  40 40\n";
    const auto defs = gsr::ui::parse_hud_txt(sample_hud_txt);
    expect(defs.size() == 3 && defs[1].name == "cross" && defs[1].x == 176 && defs[1].width == 24,
           "sprites/hud.txt parser decodes GoldSrc HUD definitions cleanly");

#if defined(GSR_TEST_GAME_LIB_PATH)
    // 2. Dynamically load clean-room synthetic server + client shared library into Engine!
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.load_default_testchamber = false;
    cfg.server_library_path = GSR_TEST_GAME_LIB_PATH;
    cfg.client_library_path = GSR_TEST_GAME_LIB_PATH;

    expect(engine.initialize(cfg).ok(), "Engine v0.6.0 initializes with ServerBridge + ClientBridge");
    expect(engine.server_bridge().is_loaded(), "ServerBridge loaded synthetic game shared library");
    expect(engine.client_bridge().is_loaded(), "ClientBridge loaded synthetic client shared library");
    expect(engine.client_bridge().registered_user_msg_hooks() >= 1, "ClientBridge registered Health UserMsg hook");

    auto map_res = engine.load_bundled_testchamber();
    expect(map_res.ok(), "Engine activates BSP map inside ServerBridge");
    expect(engine.server_bridge().active_edict_count() >= 5, "ServerBridge spawned BSP entities into edict pool");
    expect(engine.server_bridge().precached_model_count() >= 1 &&
           engine.server_bridge().precached_sound_count() >= 1,
           "ServerBridge precached models and sounds from game DLL");

    gsr::physics::MoveCommand idle{};
    for (int i = 0; i < 10; ++i) {
        engine.step_player(idle, 1.0f / 60.0f);
        engine.tick_once();
    }

    expect(std::fabs(engine.console().get_float("test_game_ticks") - 10.0f) < 1e-3f,
           "ServerBridge ran exactly 10 pfnStartFrame game ticks");
    expect(std::fabs(engine.console().get_float("test_game_trace_hit") - 1.0f) < 1e-3f,
           "ServerBridge pfnThink -> pfnTraceLine hit BSP floor cleanly");
    expect(std::fabs(engine.console().get_float("test_client_hp") - 85.0f) < 1e-3f,
           "ServerBridge -> ClientBridge Health UserMessage (85) delivered cleanly");
    expect(engine.hud().vertices().size() > 60,
           "2D HUD renderer + ClientBridge HUD_Redraw emitted Vulkan 2D quads");

    engine.shutdown();
    expect(!engine.server_bridge().is_loaded() && !engine.client_bridge().is_loaded(),
           "ServerBridge and ClientBridge unloaded cleanly on shutdown");
#endif
}

void test_bsp_tjunction_newell_winding() {
    // Construct a minimal BSP v30 containing a 5-vertex GoldSrc CW floor quad whose first 3
    // vertices poly[0]=(0,0,0), poly[1]=(64,0,0), poly[2]=(128,0,0) are strictly COLINEAR (T-junction!).
    // Before v0.6.1, cross(p1-p0, p2-p0) == 0 caused flip_winding=false and back-face culled the wall!
    constexpr std::size_t kHdr = 4 + gsr::formats::kBspLumpCount * 8;
    std::vector<gsr::u8> bsp(kHdr, 0);
    write_le<gsr::i32>(bsp, 0, gsr::formats::kBspVersionGoldSrc);
    auto write_lump = [&](gsr::formats::BspLumpType t, const std::vector<gsr::u8>& d) {
        while ((bsp.size() & 3u) != 0) bsp.push_back(0);
        const std::size_t idx = static_cast<std::size_t>(t);
        write_le<gsr::i32>(bsp, 4 + idx * 8, static_cast<gsr::i32>(bsp.size()));
        write_le<gsr::i32>(bsp, 4 + idx * 8 + 4, static_cast<gsr::i32>(d.size()));
        bsp.insert(bsp.end(), d.begin(), d.end());
    };

    // Plane 0: normal=(0,0,1), dist=0, type=2 (+Z floor)
    std::vector<gsr::u8> planes;
    append_le<gsr::f32>(planes, 0.0f); append_le<gsr::f32>(planes, 0.0f); append_le<gsr::f32>(planes, 1.0f);
    append_le<gsr::f32>(planes, 0.0f); append_le<gsr::i32>(planes, 2);
    write_lump(gsr::formats::BspLumpType::Planes, planes);

    // 5 vertices in GoldSrc CLOCKWISE order looking down from +Z, with T-junction at v1=(64,0,0):
    // v0=(0,0,0) -> v1=(64,0,0) -> v2=(128,0,0) -> v3=(128,-128,0) -> v4=(0,-128,0)
    // Wait: (0,0)->(64,0)->(128,0)->(128,-128)->(0,-128) is CW from +Z (area normal = -Z)!
    const gsr::f32 verts_arr[5][3] = {
        {0.0f, 0.0f, 0.0f}, {64.0f, 0.0f, 0.0f}, {128.0f, 0.0f, 0.0f},
        {128.0f, -128.0f, 0.0f}, {0.0f, -128.0f, 0.0f}
    };
    std::vector<gsr::u8> verts;
    for (const auto& v : verts_arr) {
        append_le<gsr::f32>(verts, v[0]); append_le<gsr::f32>(verts, v[1]); append_le<gsr::f32>(verts, v[2]);
    }
    write_lump(gsr::formats::BspLumpType::Vertices, verts);

    // Edges (edge 0 dummy, edges 1..5 connect v0->v1->v2->v3->v4->v0)
    std::vector<gsr::u8> edges;
    append_le<gsr::u16>(edges, 0u); append_le<gsr::u16>(edges, 0u);
    for (gsr::u16 i = 0; i < 5; ++i) {
        append_le<gsr::u16>(edges, i);
        append_le<gsr::u16>(edges, static_cast<gsr::u16>((i + 1) % 5));
    }
    write_lump(gsr::formats::BspLumpType::Edges, edges);

    std::vector<gsr::u8> se;
    for (gsr::i32 i = 1; i <= 5; ++i) append_le<gsr::i32>(se, i);
    write_lump(gsr::formats::BspLumpType::SurfEdges, se);

    // TexInfo 0
    std::vector<gsr::u8> ti;
    append_le<gsr::f32>(ti, 1.0f); append_le<gsr::f32>(ti, 0.0f); append_le<gsr::f32>(ti, 0.0f); append_le<gsr::f32>(ti, 0.0f);
    append_le<gsr::f32>(ti, 0.0f); append_le<gsr::f32>(ti, 1.0f); append_le<gsr::f32>(ti, 0.0f); append_le<gsr::f32>(ti, 0.0f);
    append_le<gsr::i32>(ti, 0); append_le<gsr::i32>(ti, 1);
    write_lump(gsr::formats::BspLumpType::TexInfo, ti);

    // Face 0: planenum=0, side=0 (+Z), firstedge=0, numedges=5, texinfo=0
    std::vector<gsr::u8> faces;
    append_le<gsr::u16>(faces, 0u); append_le<gsr::i16>(faces, 0);
    append_le<gsr::i32>(faces, 0); append_le<gsr::i16>(faces, 5);
    append_le<gsr::i16>(faces, 0);
    faces.insert(faces.end(), {255u, 255u, 255u, 255u});
    append_le<gsr::i32>(faces, -1);
    write_lump(gsr::formats::BspLumpType::Faces, faces);

    auto world_res = gsr::formats::build_bsp30_world(bsp);
    expect(world_res.ok() && world_res.value().indices.size() >= 6, "T-junction BSP face builds cleanly");
    if (world_res) {
        const auto& w = world_res.value();
        gsr::f32 sum_ny = 0.0f;
        for (std::size_t i = 0; i + 2 < w.indices.size(); i += 3) {
            const auto& a = w.vertices[w.indices[i + 0]];
            const auto& b = w.vertices[w.indices[i + 1]];
            const auto& c = w.vertices[w.indices[i + 2]];
            const gsr::Vec3 e1{b.pos[0] - a.pos[0], b.pos[1] - a.pos[1], b.pos[2] - a.pos[2]};
            const gsr::Vec3 e2{c.pos[0] - a.pos[0], c.pos[1] - a.pos[1], c.pos[2] - a.pos[2]};
            sum_ny += gsr::math::cross(e1, e2).y; // GoldSrc +Z maps to Vulkan +Y!
        }
        expect(sum_ny > 100.0f, "T-junction CW face flipped via Newell normal to outward Vulkan CCW (+Y)");
    }
}

void test_math() {
    const auto proj = gsr::math::perspective_vk(60.0f * gsr::math::kPi / 180.0f, 16.0f / 9.0f, 0.1f, 64.0f);
    expect(proj.at(1, 1) < 0.0f, "Vulkan perspective flips Y axis");
    expect(proj.at(2, 3) < 0.0f, "Right-handed perspective sets w = -z");

    // Verify Android Vulkan pre-rotation (+90 deg maps clip (0, -1) top -> (+1, 0) buffer right)
    const auto rot90 = gsr::math::rotate_z(gsr::math::kPi * 0.5f);
    const gsr::f32 bx = rot90.at(0, 0) * 0.0f + rot90.at(1, 0) * (-1.0f);
    const gsr::f32 by = rot90.at(0, 1) * 0.0f + rot90.at(1, 1) * (-1.0f);
    expect(std::fabs(bx - 1.0f) < 1e-4f && std::fabs(by) < 1e-4f, "Vulkan ROTATE_90 pre-rotation maps top->+X");
}

void test_weapons_damage_pickups_and_breakables() {
    // 1. Verify procedural 3D weapon viewmodel meshes for all 5 weapons
    for (gsr::u32 i = 0; i < static_cast<gsr::u32>(gsr::world::WeaponId::Count); ++i) {
        const auto id = static_cast<gsr::world::WeaponId>(i);
        const auto vm = gsr::world::build_procedural_viewmodel(id);
        expect(!vm.vertices.empty() && !vm.indices.empty(), "Procedural 3D viewmodel has valid geometry");
        expect(vm.texture.width == 64 && vm.texture.height == 16, "Procedural 3D viewmodel has valid RGBA texture");
    }

    // 2. Verify WeaponArsenal firing, clip decrement, reloading, and weapon switching
    gsr::world::WeaponArsenal arsenal;
    expect(arsenal.active_weapon() == gsr::world::WeaponId::Handgun9mm, "Default active weapon is 9mm Handgun");
    const int initial_clip = arsenal.slot(gsr::world::WeaponId::Handgun9mm).clip;
    expect(initial_clip == 17, "9mm Handgun starts with 17-round magazine");

    gsr::world::WeaponFireEvent fev{};
    std::string aux;
    const bool fired = arsenal.step(true, false, 0.0f, true, 0.016f, fev, aux);
    expect(fired && !fev.melee && fev.pellets == 1, "9mm Handgun fires a live hitscan round");
    expect(arsenal.slot(gsr::world::WeaponId::Handgun9mm).clip == initial_clip - 1, "Firing decrements clip");

    // Manual reload
    arsenal.step(false, true, 0.0f, true, 0.016f, fev, aux);
    expect(arsenal.is_reloading(), "Reload button triggers active reload timer");
    expect(aux == "weapons/reload1.wav", "Reload emits reload sound");
    for (int i = 0; i < 40; ++i) {
        arsenal.step(false, false, 0.0f, true, 0.05f, fev, aux);
    }
    expect(!arsenal.is_reloading(), "Reload finishes cleanly");
    expect(arsenal.slot(gsr::world::WeaponId::Handgun9mm).clip == 17, "Magazine refills to 17 after reload");

    // 3. Full Engine combat integration: breakables, damage/HEV, healthkit, death/respawn, impulse 101
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.load_default_testchamber = true;
    auto init_res = engine.initialize(cfg);
    expect(init_res && init_res.value(), "Engine initializes for v0.7.0 combat test");

    expect(engine.world_sim().intact_breakable_count() >= 1u, "Testchamber contains an intact func_breakable crate");
    expect(engine.world_sim().pickup_count() >= 3u, "Testchamber contains healthkit, battery & shotgun pickups");

    // Test HEV armor absorption (50 dmg -> 40 absorbed by 20 suit, 10 HP lost -> 90 HP, 5 HEV)
    engine.apply_damage(50.0f, false);
    expect(engine.player_health() == 90, "HEV suit absorbs 80% of 50 damage leaving 90 HP");
    expect(engine.player_armor() == 5, "HEV suit drops from 25 to 5 after absorbing 40 damage");

    // Test death & respawn
    engine.apply_damage(200.0f, true);
    expect(engine.is_player_dead() && engine.player_health() == 0, "Fatal damage puts player in dead state");
    gsr::physics::MoveCommand respawn_cmd{};
    respawn_cmd.jump = true;
    engine.step_player(respawn_cmd, 0.016f);
    expect(!engine.is_player_dead() && engine.player_health() == 100, "Jump respawns player at 100 HP");

    // Test impulse 101 grants full arsenal & 100 HEV
    engine.execute_command("impulse 101");
    expect(engine.player_armor() == 100, "impulse 101 refills HEV suit to 100");
    expect(engine.weapons().slot(gsr::world::WeaponId::Shotgun).owned, "impulse 101 grants Shotgun");
    expect(engine.weapons().slot(gsr::world::WeaponId::Mp5).owned, "impulse 101 grants MP5");

    // Aim directly at the func_breakable crate center GoldSrc (-128, -136, 24) from spawn and shatter it with .357 Magnum!
    engine.select_weapon(gsr::world::WeaponId::Magnum357);
    gsr::physics::MoveCommand idle_cmd{};
    for (int i = 0; i < 8; ++i) {
        engine.step_player(idle_cmd, 0.05f); // Finish 0.22s draw animation
    }
    const auto eye_y = engine.player().eye_position_yup();
    const gsr::Vec3 crate_y{-128.0f, 24.0f, 136.0f}; // GoldSrc (-128, -136, 24) -> Vulkan Y-up
    const gsr::f32 dx = crate_y.x - eye_y.x;
    const gsr::f32 dy = crate_y.y - eye_y.y;
    const gsr::f32 dz = crate_y.z - eye_y.z;
    const gsr::f32 horiz = std::sqrt(dx * dx + dz * dz);
    gsr::physics::MoveCommand shoot_cmd{};
    shoot_cmd.yaw = std::atan2(dx, -dz);
    shoot_cmd.pitch = std::atan2(dy, horiz);
    shoot_cmd.fire = true;
    engine.step_player(shoot_cmd, 0.016f);
    expect(engine.world_sim().intact_breakable_count() == 0u, ".357 Magnum shot shatters func_breakable crate");

    engine.tick_once();
    engine.shutdown();
}

void test_v070_hardening_regressions() {
    // 1. VFS path traversal, colon/drive-letter rejection, and case-insensitive lookup
    {
        const auto root = std::filesystem::temp_directory_path() / "gsr_v070_vfs_hardening_test";
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root / "Maps");
        {
            std::ofstream f(root / "Maps" / "MixedCase.cfg", std::ios::binary);
            f << "sv_gravity 600\n";
        }
        gsr::core::Vfs vfs;
        vfs.mount_directory(root, 0);
        expect(!vfs.exists("../secret.cfg"), "VFS rejects leading '..' traversal");
        expect(!vfs.exists("Maps/../../secret.cfg"), "VFS rejects nested '..' traversal above root");
        expect(!vfs.exists("C:secret.cfg"), "VFS rejects Windows drive-relative path");
        expect(!vfs.exists("Maps/C:secret.cfg"), "VFS rejects colon/drive segment inside path");
        expect(vfs.exists("maps/mixedcase.cfg"), "VFS resolves mixed-case path case-insensitively");
        auto read_ci = vfs.read_file("MAPS/MIXEDCASE.CFG");
        expect(read_ci.ok() && !read_ci.value().empty(), "VFS reads mixed-case file case-insensitively");
        std::filesystem::remove_all(root);
    }

    // 2. CVar NaN/Inf rejection, unclosed quote rejection, HL1 bind "\" "+use", recursion guard, callback re-registration
    {
        gsr::core::Console con;
        con.register_cvar("test_f", "10", "test float");
        con.set_cvar("test_f", "nan");
        expect(std::isfinite(con.get_float("test_f", 1.0f)) && con.get_float("test_f", 1.0f) == 0.0f,
               "CVar rejects NaN float string");
        con.set_cvar("test_f", "inf");
        expect(std::isfinite(con.get_float("test_f", 1.0f)) && con.get_float("test_f", 1.0f) == 0.0f,
               "CVar rejects Inf float string");

        expect(!con.execute_line("test_f \"unterminated"), "Console rejects line with unclosed quote");

        std::vector<std::string> captured_bind;
        con.register_command("bind", [&](const std::vector<std::string>& args) {
            captured_bind = args;
        }, "test bind");
        expect(con.execute_line("bind \"\\\" \"+use\""), "Console executes HL1 bind \"\\\" \"+use\"");
        expect(captured_bind.size() == 3u && captured_bind[1] == "\\" && captured_bind[2] == "+use",
               "Console parses HL1 backslash bind cleanly");

        int cycle_calls = 0;
        con.register_command("self_exec", [&](const std::vector<std::string>&) {
            ++cycle_calls;
            (void)con.execute_config("self_exec\n");
        }, "cycle test");
        (void)con.execute_config("self_exec\n");
        expect(cycle_calls > 0 && cycle_calls <= 16, "Console recursion guard stops infinite exec cycles");

        bool rereg_ok = false;
        con.register_command("mut_cmd", [&](const std::vector<std::string>&) {
            con.register_command("mut_cmd", [&](const std::vector<std::string>&) {}, "replaced");
            rereg_ok = true;
        }, "re-register self");
        expect(con.execute_line("mut_cmd") && rereg_ok, "Console command callback survives self-re-registration");
    }

    // 3. TGA descriptor bit 4 (0x10) horizontal flip
    {
        std::vector<gsr::u8> tga(18u + 2u * 3u, 0u);
        tga[2] = 2u;   // Uncompressed TrueColor
        tga[12] = 2u;  // width = 2
        tga[14] = 1u;  // height = 1
        tga[16] = 24u; // 24 bpp
        tga[17] = 0x30u; // top-origin (0x20) + right-to-left horizontal flip (0x10)
        // Pixel 0 in file (rightmost): BGR = (0, 0, 255) -> Red
        tga[18] = 0u; tga[19] = 0u; tga[20] = 255u;
        // Pixel 1 in file (leftmost): BGR = (255, 0, 0) -> Blue
        tga[21] = 255u; tga[22] = 0u; tga[23] = 0u;
        auto img = gsr::formats::decode_tga(tga);
        expect(img.ok() && img.value().width == 2u && img.value().height == 1u, "TGA with 0x10 horizontal flip decodes");
        if (img) {
            // Leftmost output pixel x=0 should be Blue (0,0,255), rightmost x=1 should be Red (255,0,0)
            expect(img.value().rgba8[0] == 0u && img.value().rgba8[2] == 255u &&
                   img.value().rgba8[4] == 255u && img.value().rgba8[6] == 0u,
                   "TGA horizontal flip reverses scanline pixels accurately");
        }
    }

    // 4. SPR v2 rejects pal_count > 256 & WAV handles 0xFFFFFFFF RIFF chunk without overflow/hang
    {
        std::vector<gsr::u8> bad_spr(42u + 300u * 3u, 0u);
        write_le<gsr::u32>(bad_spr, 0u, gsr::formats::kSprMagicIdsp);
        write_le<gsr::i32>(bad_spr, 4u, gsr::formats::kSprVersionGoldSrc);
        write_le<gsr::i32>(bad_spr, 28u, 1);
        write_le<gsr::u16>(bad_spr, 40u, 300u); // > 256
        expect(!gsr::formats::parse_spr2(bad_spr).ok(), "SPR v2 rejects pal_count > 256");

        std::vector<gsr::u8> bad_wav(20u, 0u);
        std::memcpy(bad_wav.data() + 0, "RIFF", 4);
        write_le<gsr::u32>(bad_wav, 4u, 12u);
        std::memcpy(bad_wav.data() + 8, "WAVE", 4);
        std::memcpy(bad_wav.data() + 12, "JUNK", 4);
        write_le<gsr::u32>(bad_wav, 16u, 0xFFFFFFFFu);
        expect(!gsr::audio::decode_wav(bad_wav).ok(), "WAV decoder rejects 0xFFFFFFFF chunk without overflow");
    }

    // 5. AudioEngine mix_stereo_f32 safe against OOB loop_start_sample and NaN pitch
    {
        gsr::audio::AudioEngine audio;
        expect(audio.initialize(gsr::audio::AudioBackendType::Null), "Null audio initializes for hardening test");
        gsr::audio::SoundClip clip{};
        clip.sample_rate = 22050u;
        clip.channels = 1u;
        clip.samples = {8192, -8192, 16384, -16384};
        clip.looping = true;
        clip.loop_start_sample = 9999u; // Out-of-bounds loop start!
        audio.register_clip("bad_loop.wav", clip);

        gsr::audio::SoundPlayDesc desc{};
        desc.clip_name = "bad_loop.wav";
        desc.volume = 1.0f;
        desc.pitch = std::numeric_limits<gsr::f32>::quiet_NaN();
        desc.loop = true;
        (void)audio.play(desc);

        std::vector<gsr::f32> mix(128u, 0.0f);
        audio.mix_stereo_f32(mix.data(), 64u);
        bool all_finite = true;
        for (gsr::f32 s : mix) {
            if (!std::isfinite(s)) {
                all_finite = false;
                break;
            }
        }
        expect(all_finite, "AudioEngine::mix_stereo_f32 handles OOB loop_start_sample and NaN pitch safely");
        audio.shutdown();
    }

    // 6. BSP PVS NaN guard, Physics NaN dt + mid-air uncrouch no-climb, WeaponArsenal::slot bounds, Engine staged BSP load
    {
        const gsr::f32 nan_v = std::numeric_limits<gsr::f32>::quiet_NaN();
        gsr::formats::BspPvsData pvs{};
        pvs.planes.push_back({{1.0f, 0.0f, 0.0f}, 0.0f});
        pvs.nodes.push_back({0, {-2, -3}});
        pvs.leaves.resize(3u);
        pvs.leaves[1].vis_ofs = 0;
        pvs.visibility = {0x01u};
        pvs.visleaf_count = std::numeric_limits<gsr::u32>::max();
        expect(pvs.find_leaf_yup({nan_v, 0.0f, 0.0f}) == 0, "BspPvsData::find_leaf_yup returns 0 on NaN");
        expect(pvs.decompress_pvs(1).size() == 1u, "BspPvsData::decompress_pvs clamps untrusted visleaf_count");

        const auto tc_bytes = gsr::formats::generate_testchamber_bsp30();
        gsr::physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(tc_bytes).ok(), "Testchamber collision loads for physics hardening");
        gsr::physics::PlayerMove pm;
        pm.spawn_at_yup({0.0f, 160.0f, 0.0f}, 0.0f);
        pm.set_noclip(false);
        gsr::physics::MoveCommand cmd{};
        pm.step(col, cmd, nan_v);
        expect(std::isfinite(pm.eye_position_yup().y), "PlayerMove::step ignores NaN dt");

        cmd.crouch = true;
        pm.step(col, cmd, 1.0f / 60.0f);
        const gsr::f32 y_air_crouch = pm.eye_position_yup().y;
        cmd.crouch = false;
        pm.step(col, cmd, 1.0f / 60.0f);
        expect(pm.eye_position_yup().y <= y_air_crouch + 4.0f, "Mid-air uncrouch does not teleport upward by +18u");

        gsr::world::WeaponArsenal arsenal;
        expect(arsenal.slot(gsr::world::WeaponId::Count).owned == arsenal.slot(gsr::world::WeaponId::Crowbar).owned,
               "WeaponArsenal::slot clamps out-of-range WeaponId safely");

        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok() && engine.collision().valid(), "Engine boots with valid collision");
        const std::vector<gsr::u8> corrupt_bsp(32u, 0xFFu);
        expect(!engine.load_bsp_memory(corrupt_bsp, {}, "corrupt.bsp").ok(), "Corrupt BSP returns error");
        expect(engine.collision().valid(), "Failed load_bsp_memory preserves active collision world");

        engine.toggle_console_overlay();
        expect(engine.is_console_overlay_open(), "Console overlay opens cleanly");
        for (char c : std::string("sv_gravity 450")) {
            engine.console_append_char(c);
        }
        engine.console_append_char('9');
        engine.console_backspace();
        engine.console_submit_input();
        expect(std::fabs(engine.console().get_float("sv_gravity", 800.0f) - 450.0f) < 0.01f,
               "Engine console input helpers append, backspace, and execute command cleanly");
        engine.shutdown();
    }
}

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

void test_starter_menu_and_valve_folder_launcher() {
    // 1. Default startup loads NO test map (boots cleanly into Half-Life Starter Main Menu)
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.enable_audio = false;
    expect(engine.initialize(cfg).ok(), "Engine boots cleanly into Starter Main Menu");
    expect(!engine.has_loaded_world(), "Default startup does NOT auto-load bundled testchamber");

    // 2. Half-Life PC Main Menu rendering & mouse hit-testing
    gsr::ui::MainMenuState menu{};
    menu.visible = true;
    menu.items = {"NEW GAME", "HAZARD COURSE", "SELECT /VALVE/ FOLDER", "QUIT"};
    menu.selected_index = 0;
    engine.set_main_menu_state(menu);
    engine.tick_once();
    expect(!engine.hud().vertices().empty(), "Main Menu renders 2D Vulkan HUD geometry");
    expect(engine.hud().hit_test_main_menu(menu, 120.0f, 240.0f) == 0, "Main Menu hit-tests row 0 (NEW GAME)");
    expect(engine.hud().hit_test_main_menu(menu, 120.0f, 285.0f) == 1, "Main Menu hit-tests row 1 (HAZARD COURSE)");

    // 3. Synthetic /valve/ folder mounting -> New Game (c0a0.bsp) & Hazard Course (t0a0.bsp)
    const auto fake_hl = std::filesystem::temp_directory_path() / "gsr_v081_fake_hl";
    std::filesystem::remove_all(fake_hl);
    std::filesystem::create_directories(fake_hl / "valve" / "maps");
    const auto bsp = gsr::formats::generate_testchamber_bsp30();
    {
        std::ofstream f1(fake_hl / "valve" / "maps" / "c0a0.bsp", std::ios::binary);
        f1.write(reinterpret_cast<const char*>(bsp.data()), static_cast<std::streamsize>(bsp.size()));
        std::ofstream f2(fake_hl / "valve" / "maps" / "t0a0.bsp", std::ios::binary);
        f2.write(reinterpret_cast<const char*>(bsp.data()), static_cast<std::streamsize>(bsp.size()));
    }

    const gsr::u32 map_count = engine.set_game_folder(fake_hl);
    expect(map_count == 2u, "set_game_folder resolves parent Half-Life dir -> valve/ and finds 2 maps");
    auto ng = engine.start_new_game();
    expect(ng && ng.value().map_name == "c0a0.bsp", "start_new_game launches c0a0.bsp");
    auto hc = engine.start_hazard_course();
    expect(hc && hc.value().map_name == "t0a0.bsp", "start_hazard_course launches t0a0.bsp");

    // 4. External SAF changelevel hook for maps not present on local POSIX disk
    engine.execute_command("map c1a0");
    expect(engine.consume_external_changelevel() == "c1a0", "Missing local map queues external changelevel for Android SAF");

    engine.shutdown();
    std::filesystem::remove_all(fake_hl);
}


void test_tracktrain_and_train_movement() {
    // 1. Construct a synthetic BspWorldMesh containing:
    //    - A tall hollow func_tracktrain ("tram") following a 90-degree L-shaped path_track (t1 -> t2 -> t3)
    //    - A func_train ("shuttle") shuttling between path_corner c1 <-> c2 with wait pause
    gsr::formats::BspWorldMesh mesh{};
    mesh.vertices.resize(8);
    for (int i = 0; i < 8; ++i) {
        mesh.vertices[static_cast<std::size_t>(i)] = gsr::formats::BspRenderVertex{
            {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}, 0.0f
        };
    }

    // Submodel *1: tall hollow tram cabin (height 96 > 72 -> emits floor slab for standing player)
    mesh.submodels.push_back(gsr::formats::BspSubmodelSpan{
        1u, 0u, 4u, {0.0f, 0.0f, 4.0f}, {-48.0f, -32.0f, 0.0f}, {48.0f, 32.0f, 96.0f}
    });
    // Submodel *2: func_train linear shuttle platform
    mesh.submodels.push_back(gsr::formats::BspSubmodelSpan{
        2u, 4u, 4u, {0.0f, 200.0f, 0.0f}, {-32.0f, -32.0f, 0.0f}, {32.0f, 32.0f, 16.0f}
    });

    mesh.entities.push_back({"path_track", {
        {"targetname", "t1"}, {"target", "t2"}, {"origin", "0 0 0"}
    }});
    mesh.entities.push_back({"path_track", {
        {"targetname", "t2"}, {"target", "t3"}, {"origin", "100 0 0"}, {"speed", "80"}
    }});
    mesh.entities.push_back({"path_track", {
        {"targetname", "t3"}, {"origin", "100 100 0"}
    }});
    mesh.entities.push_back({"func_tracktrain", {
        {"targetname", "tram"}, {"model", "*1"}, {"target", "t1"},
        {"startspeed", "100"}, {"speed", "100"}, {"wheels", "40"}, {"height", "4"}
    }});

    mesh.entities.push_back({"path_corner", {
        {"targetname", "c1"}, {"target", "c2"}, {"origin", "0 200 0"}
    }});
    mesh.entities.push_back({"path_corner", {
        {"targetname", "c2"}, {"target", "c1"}, {"origin", "0 300 0"}, {"wait", "0.2"}
    }});
    mesh.entities.push_back({"func_train", {
        {"targetname", "shuttle"}, {"model", "*2"}, {"target", "c1"}, {"speed", "100"}
    }});

    gsr::world::WorldSimulation sim;
    sim.load_from_world(mesh);

    // Hollow tram cab must expose a 16-unit floor slab (not an all-solid 96-unit wall)
    const auto init_solids = sim.collect_solid_boxes();
    expect(init_solids.size() == 2u, "TrackTrain and Train both emit solid collision boxes");
    if (!init_solids.empty()) {
        const gsr::f32 slab_h = init_solids[0].maxs_goldsrc.z - init_solids[0].mins_goldsrc.z;
        expect(std::fabs(slab_h - 16.0f) < 0.1f, "Hollow func_tracktrain emits 16u floor slab so player fits inside cab");
    }

    // Place a standing player inside the tram cab on its floor slab (feet at z=20 -> origin z=56)
    gsr::Vec3 player_g{0.0f, 0.0f, 56.0f};
    const gsr::i32 tram_id = init_solids.empty() ? -1 : init_solids[0].entity_id;

    bool saw_intermediate_yaw = false;
    bool saw_dirty_slice = false;
    // Step 1.0s straight along +X (20 ticks x 0.05s)
    for (int i = 0; i < 20; ++i) {
        const gsr::Vec3 eye_y = gsr::physics::BspCollisionWorld::goldsrc_to_yup({player_g.x, player_g.y, player_g.z + 28.0f});
        sim.step(player_g, eye_y, {1.0f, 0.0f, 0.0f}, false, 0.05f, tram_id);
        const auto carry = sim.take_platform_carry();
        expect(carry.active, "Standing player receives smooth carry delta on moving func_tracktrain");
        player_g.x += carry.delta_goldsrc.x;
        player_g.y += carry.delta_goldsrc.y;
        player_g.z += carry.delta_goldsrc.z;
        if (!sim.take_dirty_vertex_slices().empty()) {
            saw_dirty_slice = true;
        }
        const gsr::f32 yaw = sim.entity_yaw_deg_by_targetname("tram");
        if (yaw > 5.0f && yaw < 85.0f) {
            saw_intermediate_yaw = true;
        }
    }
    expect(saw_dirty_slice, "Moving tram emits dirty GPU vertex slices");
    expect(player_g.x > 75.0f, "Carried player smoothly advanced along +X with tram");

    // Step another 1.5s around the 90-degree bend to t3 (100, 100, 4)
    for (int i = 0; i < 30; ++i) {
        const gsr::Vec3 eye_y = gsr::physics::BspCollisionWorld::goldsrc_to_yup({player_g.x, player_g.y, player_g.z + 28.0f});
        sim.step(player_g, eye_y, {0.0f, 0.0f, -1.0f}, false, 0.05f, tram_id);
        const auto carry = sim.take_platform_carry();
        if (carry.active) {
            player_g.x += carry.delta_goldsrc.x;
            player_g.y += carry.delta_goldsrc.y;
            player_g.z += carry.delta_goldsrc.z;
        }
        const gsr::f32 yaw = sim.entity_yaw_deg_by_targetname("tram");
        if (yaw > 5.0f && yaw < 85.0f) {
            saw_intermediate_yaw = true;
        }
    }

    gsr::Vec3 tram_end{};
    expect(sim.entity_origin_by_targetname("tram", tram_end), "Found tram origin after transit");
    expect(std::fabs(tram_end.x - 100.0f) < 2.0f && std::fabs(tram_end.y - 100.0f) < 2.0f,
           "func_tracktrain reached final path_track t3 at (100, 100)");
    expect(std::fabs(tram_end.z - 4.0f) < 0.5f, "func_tracktrain preserved height offset (+4)");
    expect(saw_intermediate_yaw, "func_tracktrain bogies smoothly rotated yaw around 90-degree corner");
    expect(std::fabs(player_g.x - 100.0f) < 6.0f && std::fabs(player_g.y - 100.0f) < 6.0f,
           "Standing player stayed smoothly inside tram through the 90-degree turn");

    // Verify named func_train waits until triggered, then moves along path_corner chain c1 -> c2
    gsr::Vec3 shuttle_pos{};
    expect(sim.entity_origin_by_targetname("shuttle", shuttle_pos), "Found func_train shuttle position");
    expect(std::fabs(shuttle_pos.y - 200.0f) < 0.5f, "Named func_train starts stationary until triggered");
    sim.fire_target("shuttle");
    for (int i = 0; i < 10; ++i) {
        sim.step(player_g, {0.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.05f, -1);
    }
    expect(sim.entity_origin_by_targetname("shuttle", shuttle_pos), "Found triggered func_train shuttle position");
    expect(shuttle_pos.y > 240.0f && shuttle_pos.y <= 300.5f, "func_train moved along path_corner chain after trigger");
}

void test_translucent_and_additive_bsp_pass_sorting() {
    // Build a minimal valid BSP v30 binary with 4 brush models:
    //   Model 0 (worldspawn): opaque face
    //   Model *1 (func_wall): rendermode 2, renderamt 128 (translucent glass)
    //   Model *2 (func_illusionary): rendermode 5, renderamt 200 (additive light cone)
    //   Model *3 (func_wall): rendermode 2, renderamt 0 (hidden invisible brush)
    const std::string ent_text =
        "{\n\"classname\" \"worldspawn\"\n}\n"
        "{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 0 36\"\n}\n"
        "{\n\"classname\" \"func_wall\"\n\"model\" \"*1\"\n\"rendermode\" \"2\"\n\"renderamt\" \"128\"\n}\n"
        "{\n\"classname\" \"func_illusionary\"\n\"model\" \"*2\"\n\"rendermode\" \"5\"\n\"renderamt\" \"200\"\n}\n"
        "{\n\"classname\" \"func_wall\"\n\"model\" \"*3\"\n\"rendermode\" \"2\"\n\"renderamt\" \"0\"\n}\n";

    std::vector<gsr::u8> entities_lump(ent_text.begin(), ent_text.end());
    entities_lump.push_back(0u);

    // 1 plane: +Z normal at dist 0
    std::vector<gsr::u8> planes_lump;
    append_le<gsr::f32>(planes_lump, 0.0f);
    append_le<gsr::f32>(planes_lump, 0.0f);
    append_le<gsr::f32>(planes_lump, 1.0f);
    append_le<gsr::f32>(planes_lump, 0.0f);
    append_le<gsr::i32>(planes_lump, 2);

    // 1 embedded texture
    const auto tex0 = make_synthetic_miptex("GLASS_TEST", 16, 16, 180, 220, 255);
    std::vector<gsr::u8> textures_lump;
    append_le<gsr::i32>(textures_lump, 1);
    append_le<gsr::i32>(textures_lump, 8);
    textures_lump.insert(textures_lump.end(), tex0.begin(), tex0.end());

    // 4 vertices forming a 64x64 quad
    std::vector<gsr::u8> verts_lump;
    const gsr::f32 vcoords[4][3] = {
        {0.0f, 0.0f, 0.0f}, {64.0f, 0.0f, 0.0f}, {64.0f, 64.0f, 0.0f}, {0.0f, 64.0f, 0.0f}
    };
    for (int i = 0; i < 4; ++i) {
        append_le<gsr::f32>(verts_lump, vcoords[i][0]);
        append_le<gsr::f32>(verts_lump, vcoords[i][1]);
        append_le<gsr::f32>(verts_lump, vcoords[i][2]);
    }

    // 4 edges + 4 surfedges
    std::vector<gsr::u8> edges_lump;
    const gsr::u16 eidx[5][2] = {{0, 0}, {0, 1}, {1, 2}, {2, 3}, {3, 0}};
    for (int i = 0; i < 5; ++i) {
        append_le<gsr::u16>(edges_lump, eidx[i][0]);
        append_le<gsr::u16>(edges_lump, eidx[i][1]);
    }
    std::vector<gsr::u8> surfedges_lump;
    for (gsr::i32 e = 1; e <= 4; ++e) {
        append_le<gsr::i32>(surfedges_lump, e);
    }

    // 1 texinfo
    std::vector<gsr::u8> texinfo_lump;
    append_le<gsr::f32>(texinfo_lump, 1.0f); append_le<gsr::f32>(texinfo_lump, 0.0f); append_le<gsr::f32>(texinfo_lump, 0.0f); append_le<gsr::f32>(texinfo_lump, 0.0f);
    append_le<gsr::f32>(texinfo_lump, 0.0f); append_le<gsr::f32>(texinfo_lump, 1.0f); append_le<gsr::f32>(texinfo_lump, 0.0f); append_le<gsr::f32>(texinfo_lump, 0.0f);
    append_le<gsr::i32>(texinfo_lump, 0); // miptex
    append_le<gsr::i32>(texinfo_lump, 0); // flags

    // 4 identical faces (one per model 0..3)
    std::vector<gsr::u8> faces_lump;
    for (int f = 0; f < 4; ++f) {
        append_le<gsr::u16>(faces_lump, 0u);  // planenum
        append_le<gsr::i16>(faces_lump, 0);   // side
        append_le<gsr::i32>(faces_lump, 0);   // firstedge
        append_le<gsr::i16>(faces_lump, 4);   // numedges
        append_le<gsr::i16>(faces_lump, 0);   // texinfo
        faces_lump.push_back(0u); faces_lump.push_back(255u); faces_lump.push_back(255u); faces_lump.push_back(255u);
        append_le<gsr::i32>(faces_lump, -1);  // lightofs
    }

    // 4 models (each 64 bytes)
    std::vector<gsr::u8> models_lump;
    for (gsr::i32 m = 0; m < 4; ++m) {
        append_le<gsr::f32>(models_lump, 0.0f); append_le<gsr::f32>(models_lump, 0.0f); append_le<gsr::f32>(models_lump, 0.0f);
        append_le<gsr::f32>(models_lump, 64.0f); append_le<gsr::f32>(models_lump, 64.0f); append_le<gsr::f32>(models_lump, 8.0f);
        append_le<gsr::f32>(models_lump, 0.0f); append_le<gsr::f32>(models_lump, 0.0f); append_le<gsr::f32>(models_lump, 0.0f);
        append_le<gsr::i32>(models_lump, 0); append_le<gsr::i32>(models_lump, 0); append_le<gsr::i32>(models_lump, 0); append_le<gsr::i32>(models_lump, 0);
        append_le<gsr::i32>(models_lump, 0); // visleafs
        append_le<gsr::i32>(models_lump, m); // firstface
        append_le<gsr::i32>(models_lump, 1); // numfaces
    }

    // Assemble BSP30 binary
    std::vector<gsr::u8> bsp(4 + 15 * 8, 0u);
    write_le<gsr::i32>(bsp, 0, gsr::formats::kBspVersionGoldSrc);
    auto write_lump = [&](gsr::formats::BspLumpType lt, const std::vector<gsr::u8>& data) {
        const gsr::i32 ofs = static_cast<gsr::i32>(bsp.size());
        const gsr::i32 len = static_cast<gsr::i32>(data.size());
        bsp.insert(bsp.end(), data.begin(), data.end());
        while ((bsp.size() & 3u) != 0u) bsp.push_back(0u);
        const std::size_t entry_ofs = 4u + static_cast<std::size_t>(lt) * 8u;
        write_le<gsr::i32>(bsp, entry_ofs, ofs);
        write_le<gsr::i32>(bsp, entry_ofs + 4u, len);
    };
    write_lump(gsr::formats::BspLumpType::Entities, entities_lump);
    write_lump(gsr::formats::BspLumpType::Planes, planes_lump);
    write_lump(gsr::formats::BspLumpType::Textures, textures_lump);
    write_lump(gsr::formats::BspLumpType::Vertices, verts_lump);
    write_lump(gsr::formats::BspLumpType::TexInfo, texinfo_lump);
    write_lump(gsr::formats::BspLumpType::Faces, faces_lump);
    write_lump(gsr::formats::BspLumpType::Edges, edges_lump);
    write_lump(gsr::formats::BspLumpType::SurfEdges, surfedges_lump);
    write_lump(gsr::formats::BspLumpType::Models, models_lump);

    auto world_res = gsr::formats::build_bsp30_world(bsp);
    expect(world_res.ok(), "Synthetic translucent/additive BSP30 built cleanly");
    if (!world_res) return;
    const auto& world = world_res.value();

    // Model *3 (renderamt 0) must be hidden -> 3 visible submodel/world quads = 12 vertices, 3 batches
    expect(world.vertices.size() == 12u, "renderamt=0 brush is hidden (3 visible quads = 12 vertices)");
    expect(world.batches.size() == 3u, "Batches split into Opaque, Translucent, and Additive passes");
    if (world.batches.size() == 3u) {
        expect(world.batches[0].blend_mode == gsr::formats::BspBlendMode::Opaque,
               "Batch 0 is Opaque (World Pass 1)");
        expect(world.batches[1].blend_mode == gsr::formats::BspBlendMode::Translucent,
               "Batch 1 is Translucent (rendermode 2, after opaque)");
        expect(world.batches[2].blend_mode == gsr::formats::BspBlendMode::Additive,
               "Batch 2 is Additive (rendermode 5, after translucent)");
    }

    // Verify encoded alpha flags on translucent (30 + 128/255) and additive (40 + 200/255) vertices
    bool found_trans_flag = false;
    bool found_add_flag = false;
    for (const auto& v : world.vertices) {
        if (v.flags >= 30.45f && v.flags <= 30.55f) found_trans_flag = true;
        if (v.flags >= 40.75f && v.flags <= 40.82f) found_add_flag = true;
    }
    expect(found_trans_flag, "Translucent rendermode 2 brush encodes 30.0 + renderamt/255 flag");
    expect(found_add_flag, "Additive rendermode 5 brush encodes 40.0 + renderamt/255 flag");
}

void test_world_pickups_and_impact_feedback() {
    // 1. Verify visible 3D world pickup visuals (model paths + hide while respawning)
    gsr::formats::BspWorldMesh mesh{};
    mesh.entities.push_back({"item_healthkit", {{"origin", "100 0 16"}, {"angle", "90"}}});
    mesh.entities.push_back({"item_battery", {{"origin", "200 0 16"}}});
    mesh.entities.push_back({"weapon_crowbar", {{"origin", "300 0 16"}}});
    mesh.entities.push_back({"ammo_9mmclip", {{"origin", "400 0 16"}}});

    gsr::world::WorldSimulation sim;
    sim.load_from_world(mesh);
    const auto vis = sim.active_pickup_visuals();
    expect(vis.size() == 4u, "WorldSimulation exposes all 4 active 3D pickup visuals");
    if (vis.size() == 4u) {
        expect(vis[0].model_path == "models/w_medkit.mdl", "item_healthkit maps to models/w_medkit.mdl");
        expect(vis[1].model_path == "models/w_battery.mdl", "item_battery maps to models/w_battery.mdl");
        expect(vis[2].model_path == "models/w_crowbar.mdl", "weapon_crowbar maps to models/w_crowbar.mdl");
        expect(vis[3].model_path == "models/w_9mmclip.mdl", "ammo_9mmclip maps to models/w_9mmclip.mdl");
    }

    // Collect the healthkit -> active visuals drop from 4 to 3
    sim.step({100.0f, 0.0f, 36.0f}, {100.0f, 64.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, false, 0.02f);
    expect(sim.active_pickup_visuals().size() == 3u, "Collected pickup hides from 3D world visuals until respawn");

    // 2. Verify bullet impact decals & sparks spawn on trace_hull hit in headless Engine
    gsr::runtime::Engine engine;
    gsr::runtime::EngineConfig cfg{};
    cfg.graphics_backend = gsr::rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.load_default_testchamber = true;
    expect(engine.initialize(cfg).ok(), "Headless Engine initialized with testchamber");
    engine.select_weapon(gsr::world::WeaponId::Handgun9mm);

    gsr::physics::MoveCommand fire_cmd{};
    fire_cmd.fire = true;
    engine.step_player(fire_cmd, 0.02f);
    expect(engine.active_decal_count() >= 1u, "Gunfire trace_hull hit spawns bullet impact decal");
    expect(engine.active_spark_count() >= 1u, "Gunfire trace_hull hit spawns impact spark particles");

    // Step 0.5s with no fire -> brief sparks expire while decal remains visible
    gsr::physics::MoveCommand idle_cmd{};
    for (int i = 0; i < 20; ++i) {
        engine.step_player(idle_cmd, 0.025f);
    }
    expect(engine.active_spark_count() == 0u, "Impact sparks expire cleanly after brief lifetime");
    expect(engine.active_decal_count() >= 1u, "Bullet decal persists after sparks expire");

    engine.shutdown();
}

} // namespace

int main() {
    gsr::core::set_min_log_level(gsr::core::LogLevel::Warn);
    test_job_system();
    test_cvar_and_console();
    test_vfs_priority();
    test_wad3_decode();
    test_tga_and_spr2_decoders();
    test_animated_mdl10_rle_and_slerp();
    test_bsp_pvs_decompression();
    test_bundled_testchamber_and_physics();
    test_wav_decoder_and_3d_audio_mixer();
    test_interactive_world_water_and_ladders();
    test_goldsrc_compat_bridges_and_2d_hud();
    test_bsp_tjunction_newell_winding();
    test_weapons_damage_pickups_and_breakables();
    test_v070_hardening_regressions();
    test_multiplayer_udp_loopback();
    test_starter_menu_and_valve_folder_launcher();
    test_tracktrain_and_train_movement();
    test_translucent_and_additive_bsp_pass_sorting();
    test_world_pickups_and_impact_feedback();
    test_math();

    if (g_failures == 0) {
        std::cout << "[PASS] All goldsrc-reborn v0.8.2 tests passed.\n";
        return 0;
    }
    std::cerr << "[FAIL] " << g_failures << " test assertion(s) failed.\n";
    return 1;
}
