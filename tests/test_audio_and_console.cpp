#include "test_harness.hpp"

#include "gsr/audio/audio_dsp.hpp"
#include "gsr/ui/vgui_options_menus.hpp"

namespace {

// Synthesizes a clean-room Microsoft ADPCM (format tag 0x0002) mono RIFF/WAVE buffer.
std::vector<gsr::u8> make_synthetic_ms_adpcm_wav() {
    using namespace gsr;
    std::vector<u8> out;
    auto push_tag = [&](const char t[4]) {
        out.insert(out.end(), t, t + 4);
    };

    // Single MS ADPCM block: 7-byte mono header + 32 nibble bytes = 39 bytes (66 samples)
    constexpr u16 kBlockAlign = 39u;
    constexpr u16 kSamplesPerBlock = 66u;
    std::vector<u8> data_blk(kBlockAlign, 0u);
    data_blk[0] = 0u; // predictor index 0 -> coeff (256, 0)
    write_le<u16>(data_blk, 1, 128u);  // initial delta
    write_le<i16>(data_blk, 3, 1800);  // sample 1 (s1)
    write_le<i16>(data_blk, 5, 900);   // sample 2 (s2)
    for (std::size_t i = 7; i < kBlockAlign; ++i) {
        data_blk[i] = (i & 1u) ? 0x2Eu : 0x3Du; // alternating +2/-2/+3/-3 nibbles
    }

    // Standard 50-byte MS ADPCM fmt payload (18 base + 2 samplesPerBlock + 2 numCoef + 7*4 coefs)
    std::vector<u8> fmt(50u, 0u);
    write_le<u16>(fmt, 0, 0x0002u);    // WAVE_FORMAT_ADPCM
    write_le<u16>(fmt, 2, 1u);         // mono
    write_le<u32>(fmt, 4, 22050u);     // sample rate
    write_le<u32>(fmt, 8, 11025u);     // avg bytes/sec
    write_le<u16>(fmt, 12, kBlockAlign);
    write_le<u16>(fmt, 14, 4u);        // 4 bits per sample
    write_le<u16>(fmt, 16, 32u);       // cbSize = 32
    write_le<u16>(fmt, 18, kSamplesPerBlock);
    // Note: wav.cpp reads samples_per_block at +20 and num_coeff at +22 if fmt_payload >= 22;
    // with num_coeff = 0 it uses kMsAdpcmDefaultCoeffs cleanly.

    push_tag("RIFF");
    append_le<u32>(out, static_cast<u32>(4u + (8u + fmt.size()) + (8u + data_blk.size()) + 1u));
    push_tag("WAVE");
    push_tag("fmt ");
    append_le<u32>(out, static_cast<u32>(fmt.size()));
    out.insert(out.end(), fmt.begin(), fmt.end());
    push_tag("data");
    append_le<u32>(out, static_cast<u32>(data_blk.size()));
    out.insert(out.end(), data_blk.begin(), data_blk.end());
    out.push_back(0u); // pad odd chunk
    return out;
}

// Synthesizes a clean-room IMA / DVI ADPCM (format tag 0x0011) mono RIFF/WAVE buffer.
std::vector<gsr::u8> make_synthetic_ima_adpcm_wav() {
    using namespace gsr;
    std::vector<u8> out;
    auto push_tag = [&](const char t[4]) {
        out.insert(out.end(), t, t + 4);
    };

    // Single IMA ADPCM block: 4-byte mono header + 32 nibble bytes = 36 bytes (65 samples)
    constexpr u16 kBlockAlign = 36u;
    constexpr u16 kSamplesPerBlock = 65u;
    std::vector<u8> data_blk(kBlockAlign, 0u);
    write_le<i16>(data_blk, 0, 1200); // initial predictor
    data_blk[2] = 24u;                // initial step index (0..88)
    data_blk[3] = 0u;
    for (std::size_t i = 4; i < kBlockAlign; ++i) {
        data_blk[i] = (i & 1u) ? 0xB3u : 0xC4u; // alternating positive/negative step nibbles
    }

    std::vector<u8> fmt(20u, 0u);
    write_le<u16>(fmt, 0, 0x0011u);   // WAVE_FORMAT_IMA_ADPCM
    write_le<u16>(fmt, 2, 1u);        // mono
    write_le<u32>(fmt, 4, 22050u);    // sample rate
    write_le<u32>(fmt, 8, 11025u);    // avg bytes/sec
    write_le<u16>(fmt, 12, kBlockAlign);
    write_le<u16>(fmt, 14, 4u);       // 4 bits per sample
    write_le<u16>(fmt, 16, 2u);       // cbSize = 2
    write_le<u16>(fmt, 18, kSamplesPerBlock);

    push_tag("RIFF");
    append_le<u32>(out, static_cast<u32>(4u + (8u + fmt.size()) + (8u + data_blk.size())));
    push_tag("WAVE");
    push_tag("fmt ");
    append_le<u32>(out, static_cast<u32>(fmt.size()));
    out.insert(out.end(), fmt.begin(), fmt.end());
    push_tag("data");
    append_le<u32>(out, static_cast<u32>(data_blk.size()));
    out.insert(out.end(), data_blk.begin(), data_blk.end());
    return out;
}

// Synthesizes a clean-room ISO/IEC 11172-3 MPEG-1 Layer III 128 kbps 44.1 kHz mono stream
// (with a leading 10+16 byte ID3v2 tag) valid for Apple AudioToolbox, Windows msacm32,
// Linux libmpg123, ffmpeg, and the built-in portable MP3 frame decoder.
std::vector<gsr::u8> make_synthetic_mp3_stream(std::size_t frame_count = 8u) {
    using namespace gsr;
    // Pre-verified 24-byte MPEG-1 Layer III frame prefix (header + 17B mono side-info + 3B table-1 Huffman data)
    static constexpr u8 kFramePrefix[24] = {
        255, 251, 144, 196, 0, 0, 0, 40,
        5, 124, 0, 132, 32, 0, 5, 0,
        175, 128, 16, 132, 0, 33, 8, 64
    };
    constexpr std::size_t kFrameBytes = 417u; // (144 * 128000) / 44100 = 417

    std::vector<u8> stream;
    // Prepend minimal ID3v2.3 header (10-byte header + 16-byte padding)
    const u8 id3[26] = {
        'I', 'D', '3', 3, 0, 0, 0, 0, 0, 16,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
    };
    stream.insert(stream.end(), std::begin(id3), std::end(id3));

    std::vector<u8> frame(kFrameBytes, 0u);
    std::memcpy(frame.data(), kFramePrefix, sizeof(kFramePrefix));
    for (std::size_t i = 0; i < frame_count; ++i) {
        stream.insert(stream.end(), frame.begin(), frame.end());
    }
    return stream;
}

// Minimal BSP v30 with an `env_sound` zone near spawn for spatial room_type verification.
std::vector<gsr::u8> make_batch5_env_sound_bsp30() {
    using namespace gsr;
    const std::string entities =
        "{\n"
        "\"classname\" \"worldspawn\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"info_player_start\"\n"
        "\"origin\" \"0 0 36\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"env_sound\"\n"
        "\"origin\" \"0 0 48\"\n"
        "\"radius\" \"256\"\n"
        "\"roomtype\" \"18\"\n"
        "}\n";

    std::vector<u8> ent_lump(entities.begin(), entities.end());
    ent_lump.push_back(0u);

    std::vector<u8> planes(20u, 0u);
    write_le<f32>(planes, 8, 1.0f);
    write_le<i32>(planes, 16, 2);

    const std::vector<u8> miptex = make_synthetic_miptex("CONCRETE", 16, 16, 140, 140, 140);
    std::vector<u8> tex_lump;
    append_le<u32>(tex_lump, 1u);
    append_le<i32>(tex_lump, 8);
    tex_lump.insert(tex_lump.end(), miptex.begin(), miptex.end());

    std::vector<u8> verts;
    const f32 quad[4][3] = {
        {-256.0f, -256.0f, 0.0f},
        { 256.0f, -256.0f, 0.0f},
        { 256.0f,  256.0f, 0.0f},
        {-256.0f,  256.0f, 0.0f}
    };
    for (const auto& q : quad) {
        append_le<f32>(verts, q[0]);
        append_le<f32>(verts, q[1]);
        append_le<f32>(verts, q[2]);
    }

    std::vector<u8> edges;
    for (u16 e = 0; e < 5; ++e) {
        append_le<u16>(edges, e == 0 ? 0u : static_cast<u16>(e - 1u));
        append_le<u16>(edges, e == 0 ? 0u : static_cast<u16>(e % 4u));
    }
    std::vector<u8> surfedges;
    for (i32 se = 1; se <= 4; ++se) append_le<i32>(surfedges, se);

    std::vector<u8> texinfo(40u, 0u);
    write_le<f32>(texinfo, 0, 0.0625f);
    write_le<f32>(texinfo, 20, 0.0625f);

    std::vector<u8> faces(20u, 0u);
    write_le<i32>(faces, 4, 0);
    write_le<i16>(faces, 8, 4);
    faces[12] = 0u;
    faces[13] = 255u;
    faces[14] = 255u;
    faces[15] = 255u;
    write_le<i32>(faces, 16, -1);

    std::vector<u8> nodes(24u, 0u);
    write_le<i16>(nodes, 4, -2);
    write_le<i16>(nodes, 6, -1);

    std::vector<u8> leaves(28u * 2u, 0u);
    write_le<i32>(leaves, 0, -2); // leaf 0 solid
    write_le<i32>(leaves, 28, -1); // leaf 1 empty
    write_le<u16>(leaves, 28 + 22, 1u);

    std::vector<u8> marksurf;
    append_le<u16>(marksurf, 0u);

    std::vector<u8> clipnodes(8u, 0u);
    write_le<i16>(clipnodes, 4, -1);
    write_le<i16>(clipnodes, 6, -2);

    std::vector<u8> models(64u, 0u);
    write_le<f32>(models, 0, -256.0f);
    write_le<f32>(models, 4, -256.0f);
    write_le<f32>(models, 8, -16.0f);
    write_le<f32>(models, 12, 256.0f);
    write_le<f32>(models, 16, 256.0f);
    write_le<f32>(models, 20, 256.0f);
    write_le<i32>(models, 52, 1);
    write_le<i32>(models, 60, 1);

    std::vector<u8> bsp(4u + 15u * 8u, 0u);
    write_le<i32>(bsp, 0, 30);
    auto put_lump = [&](std::size_t idx, const std::vector<u8>& data) {
        while ((bsp.size() & 3u) != 0u) bsp.push_back(0u);
        write_le<i32>(bsp, 4u + idx * 8u, static_cast<i32>(bsp.size()));
        write_le<i32>(bsp, 8u + idx * 8u, static_cast<i32>(data.size()));
        bsp.insert(bsp.end(), data.begin(), data.end());
    };
    put_lump(0, ent_lump);
    put_lump(1, planes);
    put_lump(2, tex_lump);
    put_lump(3, verts);
    put_lump(5, nodes);
    put_lump(6, texinfo);
    put_lump(7, faces);
    put_lump(9, clipnodes);
    put_lump(10, leaves);
    put_lump(11, marksurf);
    put_lump(12, edges);
    put_lump(13, surfedges);
    put_lump(14, models);
    return bsp;
}

void test_v0104_audio_channels_dsp_adpcm_and_mp3() {
    using namespace gsr;

    // 1. MS ADPCM & IMA ADPCM RIFF/WAVE decoders + MP3 decoder
    const auto ms_wav = make_synthetic_ms_adpcm_wav();
    const auto ms_res = audio::decode_wav(ms_wav);
    expect(ms_res.ok() && ms_res.value().valid() && ms_res.value().frame_count() == 66u,
           "v0.10.4 Batch 5: decode_wav decodes Microsoft ADPCM (0x0002) mono block");

    const auto ima_wav = make_synthetic_ima_adpcm_wav();
    const auto ima_res = audio::decode_wav(ima_wav);
    expect(ima_res.ok() && ima_res.value().valid() && ima_res.value().frame_count() == 65u,
           "v0.10.4 Batch 5: decode_wav decodes IMA/DVI ADPCM (0x0011) mono block");

    const auto mp3_bytes = make_synthetic_mp3_stream(8u);
    const auto mp3_res = audio::decode_mp3(mp3_bytes);
    expect(mp3_res.ok() && mp3_res.value().valid() && mp3_res.value().frame_count() >= 4000u,
           "v0.10.4 Batch 5: decode_mp3 decodes ID3v2 + MPEG-1 Layer III frames cleanly");

    // 2. CHAN_* Entity-tracked channels & SND_STOP / SND_CHANGE_VOL / SND_CHANGE_PITCH / start..end slicing
    audio::AudioEngine ae;
    expect(ae.initialize(audio::AudioBackendType::Null),
           "v0.10.4 Batch 5: AudioEngine initializes Null backend cleanly");

    audio::SoundClip long_tone{};
    long_tone.sample_rate = 44100u;
    long_tone.channels = 1u;
    long_tone.samples.resize(44100u, 0);
    for (std::size_t i = 0; i < long_tone.samples.size(); ++i) {
        long_tone.samples[i] = static_cast<i16>(std::sin(static_cast<f32>(i) * 0.1f) * 14000.0f);
    }
    ae.register_clip("test/tone1s.wav", long_tone);

    audio::PlayDesc p1{};
    p1.clip_name = "test/tone1s.wav";
    p1.entity_id = 42;
    p1.channel = audio::kChanWeapon;
    p1.volume = 0.8f;
    const u32 h1 = ae.play(p1);
    expect(h1 != 0u && ae.active_voice_count() == 1u,
           "v0.10.4 Batch 5: Playing entity 42 CHAN_WEAPON allocates 1 active voice");

    // Second shot on same (entity 42, CHAN_WEAPON) replaces h1 instead of stacking
    const u32 h2 = ae.play(p1);
    expect(h2 != 0u && h2 != h1 && !ae.is_voice_active(h1) && ae.active_voice_count() == 1u,
           "v0.10.4 Batch 5: Same entity + CHAN_WEAPON replaces existing voice cleanly");

    // Different channel (CHAN_VOICE) on same entity coexists
    audio::PlayDesc pv = p1;
    pv.channel = audio::kChanVoice;
    const u32 hv = ae.play(pv);
    expect(hv != 0u && ae.active_voice_count() == 2u,
           "v0.10.4 Batch 5: Same entity on CHAN_VOICE coexists alongside CHAN_WEAPON");

    // SND_CHANGE_VOL + SND_CHANGE_PITCH modifies in-place without spawning a 3rd voice
    audio::PlayDesc mod = p1;
    mod.flags = audio::kSndChangeVol | audio::kSndChangePitch;
    mod.volume = 0.25f;
    mod.pitch = 1.35f;
    const u32 h_mod = ae.play(mod);
    expect(h_mod == h2 && ae.active_voice_count() == 2u,
           "v0.10.4 Batch 5: SND_CHANGE_VOL | SND_CHANGE_PITCH updates live voice in-place");

    // SND_STOP stops matching entity + channel
    audio::PlayDesc stp = p1;
    stp.flags = audio::kSndStop;
    (void)ae.play(stp);
    expect(!ae.is_voice_active(h2) && ae.is_voice_active(hv) && ae.active_voice_count() == 1u,
           "v0.10.4 Batch 5: SND_STOP halts only matching entity + channel");
    ae.stop_all();

    // Sub-clip [start_fraction, end_fraction] playback (10% span of 1s clip = 4,410 frames)
    audio::PlayDesc sliced{};
    sliced.clip_name = "test/tone1s.wav";
    sliced.start_fraction = 0.20f;
    sliced.end_fraction = 0.30f;
    const u32 hs = ae.play(sliced);
    expect(hs != 0u, "v0.10.4 Batch 5: Sub-slice VOX clip starts cleanly");
    std::vector<f32> mix_buf(6000u * 2u, 0.0f);
    ae.mix_stereo_f32(mix_buf.data(), 6000u);
    expect(!ae.is_voice_active(hs),
           "v0.10.4 Batch 5: Sub-slice VOX clip stops automatically at end_fraction");

    // 3. GoldSrc `room_type` (0..28) environmental reverb tail & underwater 2-pole LPF
    expect(audio::goldsrc_room_type_name(0u) == "Off" &&
           audio::goldsrc_room_type_name(7u) == "Tunnel Large" &&
           !audio::goldsrc_room_type_name(28u).empty(),
           "v0.10.4 Batch 5: All 0..28 GoldSrc room_type DSP presets are populated");

    audio::SoundClip burst{};
    burst.sample_rate = 44100u;
    burst.channels = 1u;
    burst.samples.assign(512u, 16000);
    ae.register_clip("test/burst.wav", burst);

    ae.set_room_type(18u); // Tunnel Large
    (void)ae.play({"test/burst.wav", {}, false, 0.9f, 1.0f});
    std::vector<f32> head(1024u * 2u, 0.0f);
    std::vector<f32> tail(4096u * 2u, 0.0f);
    ae.mix_stereo_f32(head.data(), 1024u); // exhaust dry 512-sample burst
    ae.mix_stereo_f32(tail.data(), 4096u); // measure reverb wet tail
    f32 tail_energy = 0.0f;
    for (f32 v : tail) tail_energy += std::abs(v);
    expect(tail_energy > 1.0f,
           "v0.10.4 Batch 5: room_type 18 Schroeder-Moorer DSP emits audible stereo reverb tail");

    // Underwater LPF attenuation on high-frequency 11 kHz tone
    ae.stop_all();
    ae.set_room_type(0u);
    audio::SoundClip hf{};
    hf.sample_rate = 44100u;
    hf.channels = 1u;
    hf.samples.resize(4096u);
    for (std::size_t i = 0; i < hf.samples.size(); ++i) {
        hf.samples[i] = static_cast<i16>(std::sin(static_cast<f32>(i) * 1.5707963f) * 18000.0f);
    }
    ae.register_clip("test/hf11k.wav", hf);

    ae.set_underwater_muffle(false);
    (void)ae.play({"test/hf11k.wav", {}, false, 0.9f, 1.0f});
    std::vector<f32> dry_hf(1024u * 2u, 0.0f);
    ae.mix_stereo_f32(dry_hf.data(), 1024u);
    f32 dry_rms = 0.0f;
    for (std::size_t i = 256u; i < dry_hf.size(); ++i) dry_rms += dry_hf[i] * dry_hf[i];

    ae.stop_all();
    ae.set_underwater_muffle(true);
    (void)ae.play({"test/hf11k.wav", {}, false, 0.9f, 1.0f});
    std::vector<f32> wet_hf(1024u * 2u, 0.0f);
    ae.mix_stereo_f32(wet_hf.data(), 1024u);
    f32 wet_rms = 0.0f;
    for (std::size_t i = 256u; i < wet_hf.size(); ++i) wet_rms += wet_hf[i] * wet_hf[i];
    expect(wet_rms < dry_rms * 0.25f,
           "v0.10.4 Batch 5: Underwater 2-pole low-pass filter strongly attenuates 11 kHz audio");
    ae.set_underwater_muffle(false);

    // 4. Dedicated `MP3Volume` Music Bus
    ae.set_music_volume(0.75f);
    expect(ae.play_music_bytes(mp3_bytes, true) && ae.is_music_playing(),
           "v0.10.4 Batch 5: Dedicated music bus decodes and loops MP3 bytes");
    std::vector<f32> music_out(1024u * 2u, 0.0f);
    ae.mix_stereo_f32(music_out.data(), 1024u);
    f32 music_peak = 0.0f;
    for (f32 v : music_out) music_peak = std::max(music_peak, std::abs(v));
    expect(music_peak > 0.01f,
           "v0.10.4 Batch 5: Dedicated music bus mixes non-zero stereo frames scaled by MP3Volume");
    ae.set_music_paused(true);
    expect(ae.is_music_paused(), "v0.10.4 Batch 5: Music bus supports pause");
    ae.stop_music();
    expect(!ae.is_music_playing(), "v0.10.4 Batch 5: stop_music clears music stream");
    ae.shutdown();
}

void test_v0104_sentences_env_sound_vgui_menus_and_console_ux() {
    using namespace gsr;

    // 1. Rich GoldSrc `sentences.txt` VOX modifier parser
    const auto toks = runtime::Engine::parse_goldsrc_sentence_tokens(
        "fvox/(p120 v80) powermove_on(s10 e90), weapon_pickup. hgrunt/alert!(p140 t25)"
    );
    expect(toks.size() == 3u,
           "v0.10.4 Batch 5: parse_goldsrc_sentence_tokens extracts 3 VOX words");
    if (toks.size() == 3u) {
        expect(toks[0].clip_path == "fvox/powermove_on.wav" &&
               std::abs(toks[0].pitch - 1.20f) < 1e-3f &&
               std::abs(toks[0].volume - 0.80f) < 1e-3f &&
               std::abs(toks[0].start_frac - 0.10f) < 1e-3f &&
               std::abs(toks[0].end_frac - 0.90f) < 1e-3f &&
               std::abs(toks[0].pause_after_s - 0.25f) < 1e-3f,
               "v0.10.4 Batch 5: First sentence token preserves folder sticky (p120 v80), word (s10 e90), and comma 0.25s pause");
        expect(toks[1].clip_path == "fvox/weapon_pickup.wav" &&
               std::abs(toks[1].pause_after_s - 0.50f) < 1e-3f,
               "v0.10.4 Batch 5: Second sentence token inherits fvox/ folder and period 0.50s pause");
        expect(toks[2].clip_path == "hgrunt/alert.wav" &&
               std::abs(toks[2].pitch - 1.40f) < 1e-3f &&
               std::abs(toks[2].time_compress - 0.25f) < 1e-3f,
               "v0.10.4 Batch 5: Third sentence token switches folder to hgrunt/ and parses (p140 t25)");
    }

    // 2. Engine runtime verification: env_sound -> room_type, MOTD, hud_fastswitch 0, mp3/cd, speak, console UX
    const auto temp_dir = std::filesystem::temp_directory_path() / "gsr_v0104_batch5_test";
    std::error_code ec;
    std::filesystem::remove_all(temp_dir, ec);
    std::filesystem::create_directories(temp_dir / "valve" / "maps", ec);
    {
        std::ofstream cfg_f(temp_dir / "valve" / "batch5_auto.cfg", std::ios::binary);
        cfg_f << "cl_showfps 1\n";
    }

    runtime::Engine eng;
    runtime::EngineConfig cfg{};
    cfg.base_path = temp_dir;
    cfg.game_dir = "valve";
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_gpu_validation = false;
    cfg.enable_audio = true;
    auto init_res = eng.initialize(cfg);
    expect(init_res.ok(), "v0.10.4 Batch 5: Headless Engine initializes cleanly");
    if (!init_res) return;

    // Register synthetic MOTD, sentences.txt, and MP3 soundtrack
    const std::string motd_html = "<html><body><h1>BLACK MESA BRIEFING</h1><br>Sector C Anomalous Materials</body></html>";
    eng.register_external_asset(
        "maps/batch5_env.txt",
        std::vector<u8>(motd_html.begin(), motd_html.end())
    );
    const std::string sent_txt = "HEV_TEST fvox/(p115 v85) bell, powermove_on.\n";
    eng.register_external_asset(
        "sound/sentences.txt",
        std::vector<u8>(sent_txt.begin(), sent_txt.end())
    );
    const auto mp3_track = make_synthetic_mp3_stream(8u);
    eng.register_external_asset("media/half-life01.mp3", mp3_track);

    const auto bsp_bytes = make_batch5_env_sound_bsp30();
    auto load_res = eng.load_bsp_memory(bsp_bytes, {}, "batch5_env.bsp");
    expect(load_res.ok(), "v0.10.4 Batch 5: Engine loads synthetic env_sound BSP30");

    // MOTD auto-loaded & stripped HTML tags cleanly
    expect(eng.motd_dialog().visible && !eng.motd_dialog().lines.empty() &&
           eng.motd_dialog().lines.front().find("BLACK MESA BRIEFING") != std::string::npos,
           "v0.10.4 Batch 5: Map MOTD auto-loads maps/<stem>.txt and strips HTML tags");
    bool started_dummy = false;
    expect(eng.handle_vgui_dialog_key(false, true, false, false, false, started_dummy) &&
           !eng.motd_dialog().visible,
           "v0.10.4 Batch 5: Pressing Enter dismisses MOTD briefing dialog");

    // Stepping player inside `env_sound` zone activates `room_type 18`
    physics::MoveCommand idle_cmd{};
    eng.step_player(idle_cmd, 0.02f);
    expect(eng.world_sim().has_active_room_type() &&
           eng.world_sim().active_room_type() == 18u &&
           eng.audio().room_type() == 18u &&
           eng.console().get_int("room_type", 0) == 18,
           "v0.10.4 Batch 5: Stepping inside env_sound radius updates live room_type DSP to 18");

    // `cd loop 2` -> `media/Half-Life01.mp3` & `speak !HEV_TEST`
    (void)eng.execute_command("cd loop 2");
    expect(eng.audio().is_music_playing(),
           "v0.10.4 Batch 5: 'cd loop 2' resolves and plays media/Half-Life01.mp3 on music bus");
    (void)eng.execute_command("mp3 stop");
    expect(!eng.audio().is_music_playing(),
           "v0.10.4 Batch 5: 'mp3 stop' halts soundtrack playback");
    expect(eng.enqueue_sentence_or_vox("!HEV_TEST", eng.player().eye_position_yup(), 0.85f, false, 1),
           "v0.10.4 Batch 5: enqueue_sentence_or_vox resolves !HEV_TEST from loaded sentences.txt");

    // `hud_fastswitch 0` two-step bucket preview + `+attack` confirm without wasting ammo
    eng.weapons().reset_deathmatch_loadout();
    eng.select_weapon(world::WeaponId::Crowbar);
    const int pistol_clip_before = eng.weapons().slot(world::WeaponId::Handgun9mm).clip;
    (void)eng.execute_command("hud_fastswitch 0");
    (void)eng.execute_command("slot2");
    expect(eng.is_fastswitch_preview_open() &&
           eng.fastswitch_preview_bucket() == 1 &&
           eng.weapons().active_weapon() == world::WeaponId::Crowbar,
           "v0.10.4 Batch 5: hud_fastswitch 0 opens slot 2 preview without switching immediately");

    physics::MoveCommand confirm_cmd{};
    confirm_cmd.fire = true;
    eng.step_player(confirm_cmd, 0.02f);
    expect(!eng.is_fastswitch_preview_open() &&
           eng.weapons().active_weapon() == world::WeaponId::Handgun9mm &&
           eng.weapons().slot(world::WeaponId::Handgun9mm).clip == pistol_clip_before,
           "v0.10.4 Batch 5: +attack confirms fastswitch preview weapon without firing a bullet");
    eng.step_player(idle_cmd, 0.02f); // release fire latch
    (void)eng.execute_command("hud_fastswitch 1");

    // Crosshair CVars + VGUI2 Multi-Tab Options Dialog
    (void)eng.execute_command("openoptions 0");
    expect(eng.options_dialog().visible && eng.is_any_vgui_dialog_open(),
           "v0.10.4 Batch 5: 'openoptions 0' opens VGUI2 Multi-Tab Options dialog");
    eng.adjust_options_dialog_row(1, -2); // MP3Volume 0.80 -> 0.70
    eng.options_dialog().active_tab = 2;  // Mouse & Crosshair
    eng.adjust_options_dialog_row(3, +3); // crosshair_size: auto -> large
    eng.adjust_options_dialog_row(4, +1); // crosshair_color: 50 250 50 -> 250 50 50
    eng.options_dialog().active_tab = 3;  // Multiplayer & HUD
    eng.options_dialog().focused_field = 1;
    eng.options_dialog().player_name = "Gordon";
    (void)eng.handle_vgui_dialog_char('_');
    (void)eng.handle_vgui_dialog_char('X');
    eng.apply_options_dialog_to_cvars();
    expect(eng.console().get_string("name", "") == "Gordon_X" &&
           eng.console().get_string("cl_crosshair_size", "") == "large" &&
           eng.console().get_string("cl_crosshair_color", "") == "250 50 50" &&
           std::abs(eng.console().get_float("MP3Volume", 0.0f) - 0.70f) < 0.02f,
           "v0.10.4 Batch 5: VGUI2 Options dialog edits and applies Audio, Crosshair, and Multiplayer CVars");

    // Console UX: scrollback, argument Tab-completion (`exec`, `mp3`), `condump`, and `clear`
    eng.toggle_console_overlay();
    for (int i = 0; i < 25; ++i) {
        eng.console().print("Log line #" + std::to_string(i));
    }
    eng.console_scroll(7);
    expect(eng.console_scroll_offset() == 7,
           "v0.10.4 Batch 5: console_scroll increments scrollback offset cleanly");

    eng.console_clear_input();
    for (char c : std::string_view("exec batch5_a")) eng.console_append_char(c);
    expect(!eng.compute_console_autocomplete_hint().empty(),
           "v0.10.4 Batch 5: compute_console_autocomplete_hint previews argument match");
    eng.console_autocomplete_input();
    expect(eng.console_input() == "exec batch5_auto.cfg",
           "v0.10.4 Batch 5: Tab-completion completes 'exec <prefix>' from mounted VFS .cfg files");

    rhi::FrameInput frame{};
    frame.time_seconds = 0.5f;
    frame.camera_position = eng.loaded_world_info().spawn_position;
    expect(eng.render_frame(frame),
           "v0.10.4 Batch 5: Engine renders Options dialog, custom crosshair, and scrolled console overlay");
    eng.options_dialog().visible = false;

    (void)eng.execute_command("condump batch5_dump.txt");
    expect(eng.vfs().exists("batch5_dump.txt"),
           "v0.10.4 Batch 5: 'condump' writes console log to VFS mod directory");

    (void)eng.execute_command("clear");
    expect(eng.console().history().empty() && eng.console_scroll_offset() == 0,
           "v0.10.4 Batch 5: 'clear' empties console history and resets scroll offset");

    // 3. Counter-Strike 1.6 Team -> Class Select & Z/X/C Radio Commands + Allied Bot Response
    const std::string cs_liblist = "game \"Counter-Strike\"\ngamedir \"cstrike\"\nfallback_dir \"valve\"\n";
    eng.register_external_asset("liblist.gam", std::vector<u8>(cs_liblist.begin(), cs_liblist.end()));
    eng.refresh_mod_from_assets();
    expect(eng.get_key_binding("z") == "radio1" &&
           eng.get_key_binding("x") == "radio2" &&
           eng.get_key_binding("c") == "radio3",
           "v0.10.4 Batch 5: CS mode binds Z/X/C to radio1/radio2/radio3 without breaking HL1 defaults");

    eng.toggle_team_menu();
    eng.team_menu_select(2); // Counter-Terrorists
    expect(!eng.is_team_menu_open() && eng.is_class_menu_open(),
           "v0.10.4 Batch 5: Selecting a CS team closes Team Menu and opens CS Class Menu");
    (void)eng.execute_command("menuselect 3"); // SAS
    expect(!eng.is_class_menu_open() && eng.console().get_string("cl_model", "") == "sas",
           "v0.10.4 Batch 5: Selecting CS CT Class 3 sets cl_model to 'sas'");

    (void)eng.cs_match().add_bot(world::kCsTeamCT, world::kCsTeamCT, true);
    (void)eng.execute_command("radio1");
    expect(eng.is_radio_menu_open() && eng.active_radio_menu_page() == 1,
           "v0.10.4 Batch 5: 'radio1' opens CS 1.6 Radio Commands menu");
    expect(eng.render_frame(frame),
           "v0.10.4 Batch 5: HUD renders CS Radio menu cleanly");
    (void)eng.execute_command("menuselect 1"); // "Cover Me!"
    expect(!eng.is_radio_menu_open(),
           "v0.10.4 Batch 5: Selecting radio command 1 dispatches callout and closes radio menu");
    bool found_radio_log = false;
    for (const auto& hline : eng.console().history()) {
        if (hline.find("[RADIO]") != std::string::npos && hline.find("Cover Me!") != std::string::npos) {
            found_radio_log = true;
            break;
        }
    }
    expect(found_radio_log,
           "v0.10.4 Batch 5: CS radio command prints '[RADIO] <player>: Cover Me!'");

    eng.shutdown();
    std::filesystem::remove_all(temp_dir, ec);
}

// The gates of c1a0 unlock with two short clanks. The map does not say that they play once, only their files do.
void test_map_sounds_repeat_only_with_a_mark() {
    using namespace gsr;
    const std::string ents =
        "{\n\"classname\" \"worldspawn\"\n}\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 -300 36\"\n}\n"
        "{\n\"classname\" \"ambient_generic\"\n\"origin\" \"0 0 64\"\n\"message\" \"buttons/blip1.wav\"\n\"health\" \"10\"\n}\n"
        "{\n\"classname\" \"ambient_generic\"\n\"origin\" \"0 0 64\"\n\"message\" \"buttons/blip1.wav\"\n\"health\" \"10\"\n"
        "\"targetname\" \"clank\"\n\"spawnflags\" \"16\"\n}\n"
        "{\n\"classname\" \"ambient_generic\"\n\"origin\" \"0 0 64\"\n\"message\" \"ambience/test_hum.wav\"\n\"health\" \"10\"\n"
        "\"targetname\" \"hum\"\n\"spawnflags\" \"16\"\n}\n";
    auto bsp = formats::generate_testchamber_bsp30();
    write_le<i32>(bsp, 4u, static_cast<i32>(bsp.size())); // Lump 0 holds the entities
    write_le<i32>(bsp, 8u, static_cast<i32>(ents.size() + 1u));
    bsp.insert(bsp.end(), ents.begin(), ents.end());
    bsp.push_back('\0');

    runtime::Engine eng;
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_audio = true;
    cfg.enable_gpu_validation = false;
    cfg.load_default_testchamber = false;
    expect(eng.initialize(cfg).ok() && eng.load_bsp_memory(bsp, {}, "sounds.bsp").ok(), "map sounds: the test map loads");
    audio::SoundClip hum{};
    hum.sample_rate = 22050u;
    hum.channels = 1u;
    hum.samples.assign(2205u, static_cast<i16>(3000));
    hum.looping = true;
    eng.audio().register_clip("ambience/test_hum.wav", hum);

    const auto playing_after = [&eng](f32 seconds) {
        std::vector<f32> out(4800u * 2u, 0.0f);
        for (int i = static_cast<int>(seconds * 10.0f); i > 0; --i) eng.audio().mix_stereo_f32(out.data(), 4800u);
        return eng.audio().active_voice_count();
    };
    const auto fire = [&eng](const char* name) {
        eng.world_sim().fire_target(name);
        eng.step_player({}, 0.01f);
        return eng.audio().active_voice_count();
    };
    expect(eng.audio().active_voice_count() == 1u, "map sounds: one plays from the start");
    expect(playing_after(3.0f) == 0u, "map sounds: without a mark it does not repeat");
    expect(fire("clank") == 1u, "map sounds: a trigger starts one");
    expect(playing_after(3.0f) == 0u, "map sounds: and it does not repeat either");
    expect(fire("hum") == 1u && playing_after(3.0f) == 1u, "map sounds: with a mark it goes on");
    expect(fire("hum") == 0u, "map sounds: until the next trigger");
    eng.shutdown();
}

} // namespace

void run_audio_tests() {
    test_v0104_audio_channels_dsp_adpcm_and_mp3();
    test_map_sounds_repeat_only_with_a_mark();
}

void run_vgui_console_tests() {
    test_v0104_sentences_env_sound_vgui_menus_and_console_ux();
}
