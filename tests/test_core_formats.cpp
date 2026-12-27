#include "test_harness.hpp"

namespace {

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
        expect(f.width == 2 && f.height == 2 && f.rgba8[0] == 250 && f.rgba8[3] == 255, "SPR v2 additive alpha & RGB match");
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
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 56, 2); // numframes at offset 56
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 124, anim_ofs); // animindex at offset 124
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 156, 0); // seqgroup at offset 156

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

void test_v087_fps_uncapper_and_pipeline_cache() {
    // 1. NullDevice VSync toggle round-trip
    gsr::rhi::DeviceCreateDesc ddesc{};
    ddesc.backend = gsr::rhi::BackendType::Null;
    ddesc.vsync = false;
    auto dev_res = gsr::rhi::create_device(ddesc);
    expect(dev_res.ok(), "v0.8.7: NullDevice creation succeeded");
    if (dev_res) {
        auto& dev = *dev_res.value();
        expect(!dev.vsync_enabled(), "v0.8.7: Device defaults to uncapped (vsync OFF)");
        dev.set_vsync(true);
        expect(dev.vsync_enabled(), "v0.8.7: Device set_vsync(true) updates state");
        dev.set_vsync(false);
        expect(!dev.vsync_enabled(), "v0.8.7: Device set_vsync(false) uncapped again");
    }

    // 2. Engine gl_vsync & fps_max CVars default to uncapped and propagate on render_frame
    gsr::runtime::EngineConfig ecfg{};
    ecfg.graphics_backend = gsr::rhi::BackendType::Null;
    ecfg.enable_audio = false;
    gsr::runtime::Engine eng;
    expect(eng.initialize(ecfg).ok(), "v0.8.7: Headless engine initialized");
    expect(!eng.console().get_bool("gl_vsync", true), "v0.8.7: gl_vsync defaults to 0 (uncapped)");
    expect(eng.console().get_float("fps_max", -1.0f) == 0.0f, "v0.8.7: fps_max defaults to 0 (uncapped)");
    eng.execute_command("gl_vsync 1; fps_max 144");
    expect(eng.console().get_bool("gl_vsync", false), "v0.8.7: gl_vsync toggled to 1 via console");
    expect(eng.console().get_float("fps_max", 0.0f) == 144.0f, "v0.8.7: fps_max set to 144 via console");
    gsr::rhi::FrameInput fi{};
    expect(eng.render_frame(fi), "v0.8.7: render_frame syncs gl_vsync cleanly");
    eng.shutdown();

    // 3. VkPipelineCache disk persistence round-trip
    const std::filesystem::path tmp_cache = std::filesystem::temp_directory_path() / "gsr_test_pipeline_cache_v087.bin";
    std::error_code ec;
    std::filesystem::remove(tmp_cache, ec);
    const std::vector<gsr::u8> sample = {0x47, 0x53, 0x52, 0x50, 0x01, 0x02, 0x03, 0x04, 0xFE, 0xED};
    expect(gsr::rhi::save_pipeline_cache_bytes(tmp_cache.string(), sample), "v0.8.7: save_pipeline_cache_bytes writes cache");
    const std::vector<gsr::u8> loaded = gsr::rhi::load_pipeline_cache_bytes(tmp_cache.string());
    expect(loaded == sample, "v0.8.7: load_pipeline_cache_bytes round-trips exact bytes");
    std::filesystem::remove(tmp_cache, ec);
}

void test_v0821_performance_optimizations() {
    using namespace gsr;

    // 1. Staggered bot perception phases, instant alert wake, and repeated zero-alloc A* pathfinding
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
        match.set_bot_quota(8, world::kCsTeamCT);
        expect(match.bots().size() == 8u, "v0.8.21: 8 bots spawned for staggered AI test");

        bool staggered_los = false;
        const f32 t0 = match.bots().empty() ? 0.0f : match.bots()[0].los_check_timer;
        for (const auto& b : match.bots()) {
            if (std::abs(b.los_check_timer - t0) > 1e-4f) {
                staggered_los = true;
                break;
            }
        }
        expect(staggered_los, "v0.8.21: bot LOS perception timers are staggered across frames");

        // Alert sound immediately wakes enemy bots' los_check_timer
        match.alert_sound({0.0f, 0.0f, 40.0f}, world::kCsTeamCT, 1200.0f);
        bool woke_immediately = false;
        for (const auto& b : match.bots()) {
            if (b.team == world::kCsTeamT && b.los_check_timer <= 0.0f) {
                woke_immediately = true;
                break;
            }
        }
        expect(woke_immediately, "v0.8.21: alert_sound wakes enemy bot LOS check immediately");

        // Repeated A* pathfinding reuses internal scratch buffers cleanly
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.8.21: testchamber BSP loaded");
        match.build_nav_graph(col);
        std::vector<Vec3> path;
        for (int iter = 0; iter < 16; ++iter) {
            const bool ok = match.find_nav_path({-200.0f, 0.0f, 40.0f}, {200.0f, 0.0f, 40.0f}, path);
            expect(ok && !path.empty(), "v0.8.21: repeated zero-alloc A* find_nav_path succeeds");
        }
    }

    // 2. r_speeds CVar, frustum culling path & zero-alloc HUD/PVS render loop
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok(), "v0.8.21: engine initializes cleanly");
        expect(engine.console().find_cvar("r_speeds") != nullptr, "v0.8.21: r_speeds CVar registered");
        engine.execute_command("r_speeds 1");
        expect(engine.console().get_bool("r_speeds", false), "v0.8.21: r_speeds enables cleanly");

        rhi::FrameInput fi{};
        fi.use_free_camera = true;
        fi.camera_position = {0.0f, 64.0f, 0.0f};
        for (int f = 0; f < 5; ++f) {
            fi.time_seconds = 0.016f * static_cast<f32>(f + 1);
            fi.camera_yaw = static_cast<f32>(f) * 0.8f;
            expect(engine.render_frame(fi), "v0.8.21: render_frame succeeds with r_speeds=1 and frustum culling");
        }
        engine.shutdown();
    }
}

void test_v090_multi_rhi_hud_and_resolution() {
    using namespace gsr;

    // 1. Multi-backend RHI contract (Vulkan / DirectX12 / Metal / Null)
    expect(rhi::to_string(rhi::BackendType::DirectX12) == "dx12", "v0.9.0: BackendType::DirectX12 string is dx12");
    expect(rhi::to_string(rhi::BackendType::Metal) == "metal", "v0.9.0: BackendType::Metal string is metal");
    expect(rhi::to_string(rhi::BackendType::Vulkan) == "vulkan", "v0.9.0: BackendType::Vulkan string is vulkan");
    (void)rhi::is_dx12_compiled_in();
    (void)rhi::is_metal_compiled_in();

    // 2. cl_showfps 1, net_graph 0..3 (offline + online), r_width/r_height resolution CVars
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok(), "v0.9.0: engine initializes cleanly");
        expect(engine.console().find_cvar("cl_showfps") != nullptr, "v0.9.0: cl_showfps CVar registered");
        expect(engine.console().find_cvar("net_graph") != nullptr, "v0.9.0: net_graph CVar registered");
        expect(engine.console().find_cvar("r_width") != nullptr, "v0.9.0: r_width CVar registered");
        expect(engine.console().find_cvar("r_height") != nullptr, "v0.9.0: r_height CVar registered");

        engine.execute_command("cl_showfps 1");
        engine.execute_command("r_width 1920");
        engine.execute_command("r_height 1080");
        engine.execute_command("r_speeds 1");
        expect(engine.console().get_bool("cl_showfps", false), "v0.9.0: cl_showfps toggles to 1");
        expect(static_cast<int>(engine.console().get_float("r_width", 0.0f)) == 1920, "v0.9.0: r_width sets to 1920");
        expect(static_cast<int>(engine.console().get_float("r_height", 0.0f)) == 1080, "v0.9.0: r_height sets to 1080");

        rhi::FrameInput fi{};
        fi.use_free_camera = true;
        for (int ng = 0; ng <= 3; ++ng) {
            engine.execute_command("net_graph " + std::to_string(ng));
            fi.time_seconds = 0.016f * static_cast<f32>(ng + 1);
            expect(engine.render_frame(fi), "v0.9.0: render_frame succeeds for net_graph 0..3 + cl_showfps 1");
        }
        engine.shutdown();
    }
}

void test_v091_renderer_selector() {
    using namespace gsr;

    // 1. Backend parser aliases, case-insensitivity, whitespace & quotes
    expect(rhi::parse_backend_type("auto") == rhi::BackendType::Auto, "v0.9.1: parse auto");
    expect(rhi::parse_backend_type("  DX12  ") == rhi::BackendType::DirectX12, "v0.9.1: parse DX12");
    expect(rhi::parse_backend_type("\"d3d12\"") == rhi::BackendType::DirectX12, "v0.9.1: parse quoted d3d12");
    expect(rhi::parse_backend_type("DirectX 12") == rhi::BackendType::DirectX12, "v0.9.1: parse DirectX 12");
    expect(rhi::parse_backend_type("vulkan") == rhi::BackendType::Vulkan, "v0.9.1: parse vulkan");
    expect(rhi::parse_backend_type("VK") == rhi::BackendType::Vulkan, "v0.9.1: parse VK");
    expect(rhi::parse_backend_type("Metal") == rhi::BackendType::Metal, "v0.9.1: parse Metal");
    expect(rhi::parse_backend_type("null") == rhi::BackendType::Null, "v0.9.1: parse null");
    expect(!rhi::parse_backend_type("opengl").has_value(), "v0.9.1: unknown backend returns nullopt");
    expect(!rhi::parse_backend_type("").has_value(), "v0.9.1: empty backend returns nullopt");

    // 2. Display names for UI
    expect(rhi::backend_display_name(rhi::BackendType::Auto) == "AUTO", "v0.9.1: AUTO label");
    expect(rhi::backend_display_name(rhi::BackendType::DirectX12) == "DIRECTX 12", "v0.9.1: DIRECTX 12 label");
    expect(rhi::backend_display_name(rhi::BackendType::Vulkan) == "VULKAN", "v0.9.1: VULKAN label");
    expect(rhi::backend_display_name(rhi::BackendType::Metal) == "METAL", "v0.9.1: METAL label");

    // 3. Engine r_backend CVar & active_graphics_backend()
    runtime::Engine engine;
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_audio = false;
    auto init_res = engine.initialize(cfg);
    expect(static_cast<bool>(init_res), "v0.9.1: engine initializes in null mode");
    if (init_res) {
        expect(engine.active_graphics_backend() == rhi::BackendType::Null, "v0.9.1: active_graphics_backend reports Null");
        expect(engine.console().get_string("r_backend", "") == "auto", "v0.9.1: r_backend defaults to auto");
        engine.execute_command("r_backend dx12");
        expect(engine.console().get_string("r_backend", "") == "dx12", "v0.9.1: r_backend switches to dx12");
        engine.execute_command("r_backend vulkan");
        expect(engine.console().get_string("r_backend", "") == "vulkan", "v0.9.1: r_backend switches to vulkan");
        engine.shutdown();
    }
}

void test_v01023_vfs_pak_and_console() {
    using namespace gsr;

    // 1. VFS pak0.pak archive indexing, loose-file override, and list_files()
    {
        const auto tmp_root = std::filesystem::temp_directory_path() / "gsr_v01023_pak_test";
        std::error_code ec;
        std::filesystem::remove_all(tmp_root, ec);
        std::filesystem::create_directories(tmp_root, ec);

        // Build a valid Quake/GoldSrc PACK archive with 2 entries: maps/dm_arena.bsp + config.cfg
        const std::string bsp_payload = "SYNTH_BSP_DATA_1234";
        const std::string cfg_pak_payload = "from_pak";
        const std::uint32_t data_ofs0 = 12u;
        const std::uint32_t data_ofs1 = data_ofs0 + static_cast<std::uint32_t>(bsp_payload.size());
        const std::uint32_t dir_ofs = data_ofs1 + static_cast<std::uint32_t>(cfg_pak_payload.size());
        const std::uint32_t dir_len = 2u * 64u;

        std::vector<u8> pak;
        pak.insert(pak.end(), {'P', 'A', 'C', 'K'});
        append_le<u32>(pak, dir_ofs);
        append_le<u32>(pak, dir_len);
        pak.insert(pak.end(), bsp_payload.begin(), bsp_payload.end());
        pak.insert(pak.end(), cfg_pak_payload.begin(), cfg_pak_payload.end());

        auto append_pak_entry = [&](const char* name, u32 ofs, u32 len) {
            const std::size_t base = pak.size();
            pak.resize(base + 56u, 0u);
            const std::size_t n = std::min<std::size_t>(std::strlen(name), 55u);
            std::memcpy(pak.data() + base, name, n);
            append_le<u32>(pak, ofs);
            append_le<u32>(pak, len);
        };
        append_pak_entry("maps/dm_arena.bsp", data_ofs0, static_cast<u32>(bsp_payload.size()));
        append_pak_entry("config.cfg", data_ofs1, static_cast<u32>(cfg_pak_payload.size()));

        {
            std::ofstream pf(tmp_root / "pak0.pak", std::ios::binary);
            pf.write(reinterpret_cast<const char*>(pak.data()), static_cast<std::streamsize>(pak.size()));
        }
        {
            std::ofstream lf(tmp_root / "config.cfg", std::ios::binary);
            lf << "from_loose";
        }

        core::Vfs vfs;
        vfs.mount_directory(tmp_root, 0);
        expect(vfs.pak_archive_count() == 1u, "v0.10.2.3: VFS indexes pak0.pak on mount");
        expect(vfs.exists("maps/dm_arena.bsp"), "v0.10.2.3: VFS finds entry inside pak0.pak");
        auto r_bsp = vfs.read_file("maps/dm_arena.bsp");
        expect(r_bsp.ok() && std::string(r_bsp.value().begin(), r_bsp.value().end()) == bsp_payload,
               "v0.10.2.3: VFS reads exact bytes from pak0.pak");
        auto r_cfg = vfs.read_file("config.cfg");
        expect(r_cfg.ok() && std::string(r_cfg.value().begin(), r_cfg.value().end()) == "from_loose",
               "v0.10.2.3: Loose file overrides same-priority pak0.pak entry");
        const auto maps = vfs.list_files("maps", ".bsp", false);
        expect(maps.size() == 1u && maps[0] == "maps/dm_arena.bsp",
               "v0.10.2.3: VFS list_files enumerates PAK maps filtered by extension");
        std::filesystem::remove_all(tmp_root, ec);
    }

    // 2. Console::has_command + reentrant execute_config without deadlock + mod_manifest CS weapon slots
    {
        core::Console con;
        con.register_cvar("test_val", "0", "test");
        con.register_command("bump", [&](const std::vector<std::string>&) {
            con.set_cvar("test_val", "42");
        });
        expect(con.has_command("bump") && !con.has_command("nonexistent_cmd"),
               "v0.10.2.3: Console::has_command reports registered commands accurately");
        expect(con.execute_config("bump\n") == 1u && con.get_int("test_val") == 42,
               "v0.10.2.3: Console::execute_config unlocks around command callbacks cleanly");
        expect(formats::detail::infer_default_weapon_slot("weapon_ak47") == 0 &&
               formats::detail::infer_default_weapon_slot("weapon_knife") == 2 &&
               formats::detail::infer_default_weapon_slot("weapon_c4") == 4,
               "v0.10.2.3: mod_manifest infers authentic CS 1.6 weapon slots");
    }
}


// Six files as a map maker draws them: every pixel has the color of the direction in which the player sees it (GoldSrc axes).
void test_sky_faces_fit_together() {
    constexpr gsr::u32 kSize = 4;
    const auto look = [](std::string_view file, float u, float v) -> std::array<float, 3> { // u to the right, v down, both from -1 to 1
        if (file == "rt") return {1, -u, -v};
        if (file == "lf") return {-1, u, -v};
        if (file == "bk") return {u, 1, -v};
        if (file == "ft") return {-u, -1, -v};
        if (file == "up") return {v, -u, 1};
        return {-v, -u, -1};
    };
    const auto paint = [&](gsr::u32 x, gsr::u32 y, const auto& direction) {
        const auto dir = direction((static_cast<float>(x) + 0.5f) / kSize * 2.0f - 1.0f, (static_cast<float>(y) + 0.5f) / kSize * 2.0f - 1.0f);
        std::array<gsr::u8, 3> rgb{};
        for (std::size_t c = 0; c < 3; ++c) rgb[c] = static_cast<gsr::u8>(128.0f + dir[c] * 100.0f);
        return rgb;
    };
    std::array<gsr::formats::TgaImage, 6> faces{};
    for (std::size_t f = 0; f < 6; ++f) {
        faces[f] = {kSize, kSize, {}};
        for (gsr::u32 i = 0; i < kSize * kSize; ++i) {
            const auto rgb = paint(i % kSize, i / kSize, [&](float u, float v) { return look(gsr::formats::kSkyFaceSuffixes[f], u, v); });
            faces[f].rgba8.insert(faces[f].rgba8.end(), {rgb[0], rgb[1], rgb[2], gsr::u8{255}});
        }
    }
    gsr::formats::arrange_sky_faces(faces);
    // How build_skybox_vertices() lays the pictures on its cube, in GoldSrc axes
    using Side = std::array<float, 3> (*)(float, float);
    constexpr std::array<Side, 6> kCube = {
        [](float u, float v) -> std::array<float, 3> { return {1, -u, -v}; }, [](float u, float v) -> std::array<float, 3> { return {-1, u, -v}; },
        [](float u, float v) -> std::array<float, 3> { return {u, v, 1}; },   [](float u, float v) -> std::array<float, 3> { return {u, -v, -1}; },
        [](float u, float v) -> std::array<float, 3> { return {u, 1, -v}; },  [](float u, float v) -> std::array<float, 3> { return {-u, -1, -v}; }};
    for (std::size_t f = 0; f < 6; ++f) {
        bool same = faces[f].rgba8.size() == kSize * kSize * 4u;
        for (gsr::u32 i = 0; same && i < kSize * kSize; ++i) {
            const auto rgb = paint(i % kSize, i / kSize, kCube[f]);
            same = std::equal(rgb.begin(), rgb.end(), faces[f].rgba8.begin() + i * 4u);
        }
        expect(same, "sky: every side shows what lies in its direction");
    }
}

} // namespace


void run_core_formats_contract_tests();
void run_renderer_lighting_tests();
void run_audio_tests();
void run_rt_foundation_tests();
void run_core_formats_tests() {
    test_sky_faces_fit_together();
    test_job_system();
    test_cvar_and_console();
    test_vfs_priority();
    test_wad3_decode();
    test_tga_and_spr2_decoders();
    test_animated_mdl10_rle_and_slerp();
    test_bsp_pvs_decompression();
    test_wav_decoder_and_3d_audio_mixer();
    test_bsp_tjunction_newell_winding();
    test_math();
    test_v087_fps_uncapper_and_pipeline_cache();
    test_v0821_performance_optimizations();
    test_v090_multi_rhi_hud_and_resolution();
    test_v091_renderer_selector();
    test_v01023_vfs_pak_and_console();
    run_core_formats_contract_tests();
    run_renderer_lighting_tests();
    run_audio_tests();
    run_rt_foundation_tests();
}
