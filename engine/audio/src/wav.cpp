#include "gsr/audio/wav.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gsr::audio {

namespace {

template <typename T>
T read_le(const u8* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(T));
    return v;
}

bool tag_eq(const u8* p, const char tag[4]) noexcept {
    return p[0] == static_cast<u8>(tag[0]) &&
           p[1] == static_cast<u8>(tag[1]) &&
           p[2] == static_cast<u8>(tag[2]) &&
           p[3] == static_cast<u8>(tag[3]);
}

i16 float_to_i16(f32 x) noexcept {
    if (!std::isfinite(x)) {
        return 0;
    }
    const f32 c = std::clamp(x, -1.0f, 1.0f);
    return static_cast<i16>(c * 32767.0f);
}

// Deterministic fast hash noise in [-1, 1]
f32 hash_noise(u32 n) noexcept {
    n = (n << 13u) ^ n;
    const u32 m = (n * (n * n * 15731u + 789221u) + 1376312589u) & 0x7fffffffu;
    return 1.0f - static_cast<f32>(m) / 1073741824.0f;
}

} // namespace

Result<SoundClip> decode_wav(std::span<const u8> bytes) {
    if (bytes.size() < 44) {
        return Error{"WAV buffer too small (< 44 bytes)"};
    }
    if (!tag_eq(bytes.data(), "RIFF") || !tag_eq(bytes.data() + 8, "WAVE")) {
        return Error{"Missing RIFF/WAVE header"};
    }

    bool has_fmt = false;
    bool has_data = false;
    u16 audio_format = 0;
    u16 channels = 0;
    u32 sample_rate = 0;
    u16 bits_per_sample = 0;
    std::span<const u8> pcm_data;

    bool has_cue = false;
    u32 cue_sample_offset = 0;

    std::size_t ofs = 12;
    while (ofs <= bytes.size() && bytes.size() - ofs >= 8) {
        const u8* chunk = bytes.data() + ofs;
        const u32 chunk_size = read_le<u32>(chunk + 4);
        ofs += 8;
        const std::size_t remaining = bytes.size() - ofs;
        const std::size_t avail = std::min<std::size_t>(chunk_size, remaining);
        const u8* payload = bytes.data() + ofs;

        if (tag_eq(chunk, "fmt ") && avail >= 16) {
            audio_format    = read_le<u16>(payload + 0);
            channels        = read_le<u16>(payload + 2);
            sample_rate     = read_le<u32>(payload + 4);
            bits_per_sample = read_le<u16>(payload + 14);
            has_fmt = true;
        } else if (tag_eq(chunk, "data")) {
            if (static_cast<std::size_t>(chunk_size) > remaining) {
                return Error{"WAV data chunk truncated beyond buffer size"};
            }
            pcm_data = std::span<const u8>(payload, avail);
            has_data = true;
        } else if (tag_eq(chunk, "cue ") && avail >= 28) {
            // GoldSrc WAV loop marker: dwCuePoints (4 bytes) followed by 24-byte CuePoint structs.
            // dwSampleOffset sits at offset +20 inside the first CuePoint (payload + 24).
            const u32 cue_count = read_le<u32>(payload + 0);
            if (cue_count >= 1) {
                cue_sample_offset = read_le<u32>(payload + 24);
                has_cue = true;
            }
        }

        // RIFF chunks are word-aligned (padded to even byte boundary)
        const std::size_t chunk_len = static_cast<std::size_t>(chunk_size);
        const std::size_t pad = static_cast<std::size_t>(chunk_size & 1u);
        if (chunk_len >= remaining || remaining - chunk_len <= pad) {
            break;
        }
        ofs += chunk_len + pad;
    }

    if (!has_fmt || !has_data) {
        return Error{"WAV missing required fmt or data chunk"};
    }
    if (audio_format != 1) {
        return Error{"Only uncompressed PCM WAV (format 1) is supported"};
    }
    if (channels != 1 && channels != 2) {
        return Error{"Only mono or stereo WAV is supported"};
    }
    if (bits_per_sample != 8 && bits_per_sample != 16) {
        return Error{"Only 8-bit or 16-bit PCM WAV is supported"};
    }
    if (sample_rate < 4000 || sample_rate > 192000) {
        return Error{"WAV sample rate out of valid range"};
    }

    constexpr std::size_t kMaxDecodedPcmBytes = 128u * 1024u * 1024u;

    SoundClip clip{};
    clip.sample_rate = sample_rate;
    clip.channels = channels;

    if (bits_per_sample == 8) {
        const std::size_t sample_count = (pcm_data.size() / channels) * channels;
        if (sample_count > kMaxDecodedPcmBytes / sizeof(i16)) {
            return Error{"WAV decoded PCM exceeds 128 MB limit"};
        }
        clip.samples.resize(sample_count);
        for (std::size_t i = 0; i < sample_count; ++i) {
            const int centered = static_cast<int>(pcm_data[i]) - 128;
            clip.samples[i] = static_cast<i16>(centered * 256);
        }
    } else {
        const std::size_t bytes_per_frame = static_cast<std::size_t>(channels) * 2u;
        const std::size_t frames = pcm_data.size() / bytes_per_frame;
        const std::size_t sample_count = frames * channels;
        if (sample_count > kMaxDecodedPcmBytes / sizeof(i16)) {
            return Error{"WAV decoded PCM exceeds 128 MB limit"};
        }
        clip.samples.resize(sample_count);
        for (std::size_t i = 0; i < sample_count; ++i) {
            clip.samples[i] = read_le<i16>(pcm_data.data() + i * 2u);
        }
    }

    if (!clip.valid()) {
        return Error{"WAV contains zero PCM frames"};
    }

    if (has_cue) {
        clip.looping = true;
        clip.loop_start_sample = static_cast<u32>(std::min<std::size_t>(cue_sample_offset, clip.frame_count() - 1u));
    }

    return clip;
}

SoundClip synth_footstep(SurfaceMaterial mat, u32 variant) {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const u32 frames = (mat == SurfaceMaterial::Water) ? 4400u : 2400u;
    clip.samples.resize(frames);

    const u32 seed = 1013u + variant * 7919u + static_cast<u32>(mat) * 313u;
    f32 lp = 0.0f;
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        const f32 env = std::exp(-t * ((mat == SurfaceMaterial::Water) ? 14.0f : 34.0f));
        const f32 n = hash_noise(seed + i);
        lp = lp * 0.72f + n * 0.28f;

        f32 s = 0.0f;
        switch (mat) {
            case SurfaceMaterial::Concrete:
                s = (lp * 0.65f + std::sin(2.0f * math::kPi * (115.0f - t * 380.0f) * t) * 0.45f) * env * 0.55f;
                break;
            case SurfaceMaterial::Metal:
            case SurfaceMaterial::Grate:
                s = (n * 0.35f +
                     std::sin(2.0f * math::kPi * 520.0f * t) * 0.35f +
                     std::sin(2.0f * math::kPi * 890.0f * t) * 0.25f) * env * 0.52f;
                break;
            case SurfaceMaterial::Ladder:
                s = (std::sin(2.0f * math::kPi * 680.0f * t) * 0.45f +
                     std::sin(2.0f * math::kPi * 1120.0f * t) * 0.25f + lp * 0.25f) * env * 0.50f;
                break;
            case SurfaceMaterial::Water: {
                const f32 bubble = std::sin(2.0f * math::kPi * (280.0f + 420.0f * t) * t);
                s = (n * 0.50f + bubble * 0.30f) * env * 0.55f;
                break;
            }
        }
        clip.samples[i] = float_to_i16(s);
    }
    return clip;
}

SoundClip synth_jump() {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const u32 frames = 2600;
    clip.samples.resize(frames);
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        const f32 env = std::exp(-t * 24.0f);
        const f32 freq = 140.0f + t * 520.0f;
        const f32 s = (std::sin(2.0f * math::kPi * freq * t) * 0.40f + hash_noise(991u + i) * 0.12f) * env * 0.45f;
        clip.samples[i] = float_to_i16(s);
    }
    return clip;
}

SoundClip synth_land(SurfaceMaterial mat) {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const u32 frames = 3600;
    clip.samples.resize(frames);
    f32 lp = 0.0f;
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        const f32 env = std::exp(-t * 20.0f);
        lp = lp * 0.80f + hash_noise(4001u + i) * 0.20f;
        const f32 thud = std::sin(2.0f * math::kPi * std::max(45.0f, 120.0f - t * 420.0f) * t);
        const f32 clang = (mat == SurfaceMaterial::Metal || mat == SurfaceMaterial::Grate)
                              ? std::sin(2.0f * math::kPi * 440.0f * t) * 0.25f
                              : 0.0f;
        clip.samples[i] = float_to_i16((thud * 0.60f + lp * 0.45f + clang) * env * 0.65f);
    }
    return clip;
}

SoundClip synth_water_splash() {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const u32 frames = 7200;
    clip.samples.resize(frames);
    f32 lp = 0.0f;
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        const f32 env = std::min(1.0f, t * 45.0f) * std::exp(-t * 8.5f);
        const f32 n = hash_noise(7777u + i);
        lp = lp * 0.62f + n * 0.38f;
        const f32 glug = std::sin(2.0f * math::kPi * (210.0f + std::sin(t * 28.0f) * 90.0f) * t);
        clip.samples[i] = float_to_i16((lp * 0.72f + glug * 0.28f) * env * 0.70f);
    }
    return clip;
}

SoundClip synth_button_beep() {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const u32 frames = 4000;
    clip.samples.resize(frames);
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        const f32 env = std::exp(-t * 16.0f);
        const f32 f = (t < 0.065f) ? 880.0f : 1320.0f;
        const f32 s = (std::sin(2.0f * math::kPi * f * t) * 0.55f +
                       std::sin(2.0f * math::kPi * f * 2.0f * t) * 0.15f) * env * 0.55f;
        clip.samples[i] = float_to_i16(s);
    }
    return clip;
}

SoundClip synth_door_slide() {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const u32 frames = 16500; // ~0.75s hydraulic/steel slide
    clip.samples.resize(frames);
    f32 lp = 0.0f;
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        const f32 dur = static_cast<f32>(frames) / static_cast<f32>(clip.sample_rate);
        const f32 fade_in = std::min(1.0f, t * 14.0f);
        const f32 fade_out = std::min(1.0f, (dur - t) * 10.0f);
        const f32 env = fade_in * fade_out;
        lp = lp * 0.86f + hash_noise(2222u + i) * 0.14f;
        const f32 motor = std::sin(2.0f * math::kPi * 72.0f * t) * 0.35f +
                          std::sin(2.0f * math::kPi * 144.0f * t) * 0.22f;
        clip.samples[i] = float_to_i16((motor + lp * 0.55f) * env * 0.52f);
    }
    return clip;
}

SoundClip synth_teleport() {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const u32 frames = 11025; // 0.5s sci-fi resonance warp
    clip.samples.resize(frames);
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        const f32 env = std::min(1.0f, t * 35.0f) * std::exp(-t * 5.2f);
        const f32 sweep = 240.0f + 980.0f * std::exp(-t * 4.0f);
        const f32 mod = 1.0f + 0.35f * std::sin(2.0f * math::kPi * 32.0f * t);
        const f32 s = (std::sin(2.0f * math::kPi * sweep * t) * 0.50f +
                       std::sin(2.0f * math::kPi * (sweep * 1.5f) * t) * 0.25f) * mod * env * 0.60f;
        clip.samples[i] = float_to_i16(s);
    }
    return clip;
}

SoundClip synth_ambient_hum() {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    // Exact 1.0s seamlessly looping Black Mesa reactor / ventilation hum
    const u32 frames = 22050;
    clip.samples.resize(frames);
    clip.looping = true;
    clip.loop_start_sample = 0;

    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        // Integer Hz harmonics guarantee click-free loop boundary at 1.0s
        const f32 s = std::sin(2.0f * math::kPi * 60.0f * t) * 0.22f +
                      std::sin(2.0f * math::kPi * 120.0f * t) * 0.14f +
                      std::sin(2.0f * math::kPi * 180.0f * t) * 0.06f +
                      std::sin(2.0f * math::kPi * 2.0f * t) * 0.04f * std::sin(2.0f * math::kPi * 90.0f * t);
        clip.samples[i] = float_to_i16(s * 0.45f);
    }
    return clip;
}

SoundClip synth_crowbar_swing() {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const u32 frames = 4400;
    clip.samples.resize(frames);
    f32 lp = 0.0f;
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        const f32 dur = static_cast<f32>(frames) / static_cast<f32>(clip.sample_rate);
        const f32 env = std::sin(math::kPi * std::clamp(t / dur, 0.0f, 1.0f));
        lp = lp * 0.65f + hash_noise(5100u + i) * 0.35f;
        const f32 whoosh = std::sin(2.0f * math::kPi * (320.0f - t * 900.0f) * t) * 0.25f;
        clip.samples[i] = float_to_i16((lp * 0.75f + whoosh) * env * 0.55f);
    }
    return clip;
}

SoundClip synth_crowbar_hit() {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const u32 frames = 5200;
    clip.samples.resize(frames);
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        const f32 env = std::exp(-t * 18.0f);
        const f32 clang = std::sin(2.0f * math::kPi * 620.0f * t) * 0.40f +
                          std::sin(2.0f * math::kPi * 1190.0f * t) * 0.28f +
                          std::sin(2.0f * math::kPi * 1840.0f * t) * 0.16f +
                          hash_noise(6200u + i) * 0.35f * std::exp(-t * 45.0f);
        clip.samples[i] = float_to_i16(clang * env * 0.65f);
    }
    return clip;
}

SoundClip synth_gunshot(f32 punch, f32 tail_seconds, u32 seed) {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const f32 safe_punch = std::isfinite(punch) ? std::clamp(punch, 0.25f, 4.0f) : 1.0f;
    const f32 safe_tail = std::isfinite(tail_seconds) ? std::clamp(tail_seconds, 0.12f, 0.75f) : 0.28f;
    const u32 frames = static_cast<u32>(safe_tail * 22050.0f);
    clip.samples.resize(frames);
    f32 lp = 0.0f;
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        const f32 n = hash_noise(seed * 997u + i);
        lp = lp * 0.70f + n * 0.30f;
        const f32 crack = n * std::exp(-t * 55.0f) * 0.85f;
        const f32 boom = std::sin(2.0f * math::kPi * std::max(40.0f, 180.0f * safe_punch - t * 650.0f) * t) *
                         std::exp(-t * (16.0f / std::max(0.5f, safe_punch))) * 0.65f;
        const f32 tail = lp * std::exp(-t * (10.0f / std::max(0.5f, safe_tail * 3.0f))) * 0.45f;
        clip.samples[i] = float_to_i16((crack + boom + tail) * 0.72f);
    }
    return clip;
}

SoundClip synth_reload_click() {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const u32 frames = 8800;
    clip.samples.resize(frames);
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        f32 s = 0.0f;
        if (t < 0.08f) {
            s = (hash_noise(8100u + i) * 0.5f + std::sin(2.0f * math::kPi * 900.0f * t) * 0.4f) * std::exp(-t * 45.0f);
        } else if (t > 0.22f && t < 0.34f) {
            const f32 lt = t - 0.22f;
            s = (hash_noise(8500u + i) * 0.45f + std::sin(2.0f * math::kPi * 1420.0f * lt) * 0.45f) * std::exp(-lt * 40.0f);
        }
        clip.samples[i] = float_to_i16(s * 0.55f);
    }
    return clip;
}

SoundClip synth_pickup_chime(bool medkit) {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const u32 frames = 6600;
    clip.samples.resize(frames);
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        const f32 env = std::exp(-t * 11.0f);
        const f32 f = medkit ? ((t < 0.09f) ? 660.0f : 990.0f) : ((t < 0.08f) ? 520.0f : 780.0f);
        const f32 s = (std::sin(2.0f * math::kPi * f * t) * 0.55f +
                       std::sin(2.0f * math::kPi * f * 1.5f * t) * 0.20f) * env * 0.55f;
        clip.samples[i] = float_to_i16(s);
    }
    return clip;
}

SoundClip synth_breakable_shatter(bool glass) {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const u32 frames = 9900;
    clip.samples.resize(frames);
    f32 lp = 0.0f;
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        const f32 n = hash_noise(9200u + i);
        lp = lp * 0.78f + n * 0.22f;
        const f32 env = std::exp(-t * (glass ? 9.0f : 13.0f));
        const f32 s = glass
                          ? (n * 0.45f + std::sin(2.0f * math::kPi * 2600.0f * t) * 0.30f +
                             std::sin(2.0f * math::kPi * 3900.0f * t) * 0.22f) * env
                          : (lp * 0.70f + std::sin(2.0f * math::kPi * 120.0f * t) * 0.35f) * env;
        clip.samples[i] = float_to_i16(s * 0.65f);
    }
    return clip;
}

SoundClip synth_player_pain() {
    SoundClip clip{};
    clip.sample_rate = 22050;
    clip.channels = 1;
    const u32 frames = 5500;
    clip.samples.resize(frames);
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(clip.sample_rate);
        const f32 env = std::exp(-t * 14.0f);
        const f32 f = 190.0f - t * 240.0f;
        const f32 s = (std::sin(2.0f * math::kPi * std::max(80.0f, f) * t) * 0.50f +
                       hash_noise(7300u + i) * 0.25f) * env * 0.65f;
        clip.samples[i] = float_to_i16(s);
    }
    return clip;
}

} // namespace gsr::audio
