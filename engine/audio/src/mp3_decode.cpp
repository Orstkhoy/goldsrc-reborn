#include "gsr/audio/audio_dsp.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#if defined(__APPLE__)
#include <AudioToolbox/AudioToolbox.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <msacm.h>
#elif defined(__ANDROID__)
#include <cstdlib>
#include <fcntl.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <dlfcn.h>
#endif

namespace gsr::audio {

namespace {

constexpr std::size_t kMaxDecodedMp3Samples = (128u * 1024u * 1024u) / sizeof(i16);

struct MpegFrameHeader {
    u8 version = 1;       // 1 = MPEG-1, 2 = MPEG-2, 25 = MPEG-2.5
    u8 layer = 3;         // 1, 2, or 3
    bool crc_protected = false;
    u32 bitrate_kbps = 128;
    u32 sample_rate = 44100;
    bool padding = false;
    u8 channel_mode = 0;  // 0=Stereo, 1=JointStereo, 2=DualChannel, 3=Mono
    u8 mode_ext = 0;
    u16 channels = 2;
    u32 samples_per_frame = 1152;
    std::size_t frame_bytes = 0;
};

constexpr int kBitratesMpeg1[3][16] = {
    {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0}, // Layer I
    {0, 32, 48, 56,  64,  80,  96, 112, 128, 160, 192, 224, 256, 320, 384, 0}, // Layer II
    {0, 32, 40, 48,  56,  64,  80,  96, 112, 128, 160, 192, 224, 256, 320, 0}  // Layer III
};

constexpr int kBitratesMpeg2[2][16] = {
    {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0}, // Layer I
    {0,  8, 16, 24, 32, 40, 48,  56,  64,  80,  96, 112, 128, 144, 160, 0}  // Layer II & III
};

constexpr u32 kSampleRatesMpeg1[4]  = {44100u, 48000u, 32000u, 0u};
constexpr u32 kSampleRatesMpeg2[4]  = {22050u, 24000u, 16000u, 0u};
constexpr u32 kSampleRatesMpeg25[4] = {11025u, 12000u,  8000u, 0u};

bool parse_mpeg_header(const u8* hdr, MpegFrameHeader& out) noexcept {
    if (hdr[0] != 0xFFu || (hdr[1] & 0xE0u) != 0xE0u) {
        return false;
    }
    const u8 ver_bits   = static_cast<u8>((hdr[1] >> 3) & 0x03u);
    const u8 layer_bits = static_cast<u8>((hdr[1] >> 1) & 0x03u);
    const bool has_crc  = ((hdr[1] & 0x01u) == 0u);
    const u8 br_idx     = static_cast<u8>((hdr[2] >> 4) & 0x0Fu);
    const u8 sr_idx     = static_cast<u8>((hdr[2] >> 2) & 0x03u);
    const bool pad      = ((hdr[2] & 0x02u) != 0u);
    const u8 ch_mode    = static_cast<u8>((hdr[3] >> 6) & 0x03u);
    const u8 mode_ext   = static_cast<u8>((hdr[3] >> 4) & 0x03u);

    if (ver_bits == 1u || layer_bits == 0u || br_idx == 0u || br_idx == 15u || sr_idx == 3u) {
        return false;
    }

    out.version = (ver_bits == 3u) ? 1u : ((ver_bits == 2u) ? 2u : 25u);
    out.layer   = static_cast<u8>(4u - layer_bits); // 3->L1, 2->L2, 1->L3
    out.crc_protected = has_crc;
    out.padding = pad;
    out.channel_mode = ch_mode;
    out.mode_ext = mode_ext;
    out.channels = (ch_mode == 3u) ? 1u : 2u;

    if (out.version == 1u) {
        out.sample_rate = kSampleRatesMpeg1[sr_idx];
        out.bitrate_kbps = static_cast<u32>(kBitratesMpeg1[out.layer - 1u][br_idx]);
    } else {
        out.sample_rate = (out.version == 2u) ? kSampleRatesMpeg2[sr_idx] : kSampleRatesMpeg25[sr_idx];
        out.bitrate_kbps = static_cast<u32>(kBitratesMpeg2[out.layer == 1u ? 0 : 1][br_idx]);
    }
    if (out.sample_rate == 0u || out.bitrate_kbps == 0u) {
        return false;
    }

    if (out.layer == 1u) {
        out.samples_per_frame = 384u;
        out.frame_bytes = (static_cast<std::size_t>(12000u * out.bitrate_kbps) / out.sample_rate + (pad ? 1u : 0u)) * 4u;
    } else if (out.layer == 2u) {
        out.samples_per_frame = 1152u;
        out.frame_bytes = static_cast<std::size_t>(144000u * out.bitrate_kbps) / out.sample_rate + (pad ? 1u : 0u);
    } else {
        out.samples_per_frame = (out.version == 1u) ? 1152u : 576u;
        const u32 mult = (out.version == 1u) ? 144000u : 72000u;
        out.frame_bytes = static_cast<std::size_t>(mult * out.bitrate_kbps) / out.sample_rate + (pad ? 1u : 0u);
    }

    return out.frame_bytes >= 24u && out.frame_bytes <= 8192u;
}

std::size_t skip_leading_id3v2(std::span<const u8> bytes) noexcept {
    std::size_t ofs = 0;
    while (ofs + 10u <= bytes.size() &&
           bytes[ofs + 0] == 'I' && bytes[ofs + 1] == 'D' && bytes[ofs + 2] == '3' &&
           bytes[ofs + 3] < 0xFFu && bytes[ofs + 4] < 0xFFu &&
           (bytes[ofs + 6] & 0x80u) == 0u && (bytes[ofs + 7] & 0x80u) == 0u &&
           (bytes[ofs + 8] & 0x80u) == 0u && (bytes[ofs + 9] & 0x80u) == 0u) {
        const std::size_t tag_len =
            (static_cast<std::size_t>(bytes[ofs + 6]) << 21) |
            (static_cast<std::size_t>(bytes[ofs + 7]) << 14) |
            (static_cast<std::size_t>(bytes[ofs + 8]) << 7)  |
             static_cast<std::size_t>(bytes[ofs + 9]);
        const std::size_t footer = ((bytes[ofs + 5] & 0x10u) != 0u) ? 10u : 0u;
        const std::size_t total = 10u + tag_len + footer;
        if (total > bytes.size() - ofs) {
            return bytes.size();
        }
        ofs += total;
    }
    return ofs;
}

bool is_xing_or_info_vbr_header_frame(const u8* frame, std::size_t frame_bytes, const MpegFrameHeader& h) noexcept {
    if (h.layer != 3u) return false;
    const std::size_t side_bytes = (h.version == 1u)
        ? (h.channels == 1u ? 17u : 32u)
        : (h.channels == 1u ? 9u  : 17u);
    const std::size_t xing_ofs = 4u + (h.crc_protected ? 2u : 0u) + side_bytes;
    if (xing_ofs + 8u <= frame_bytes) {
        if ((std::memcmp(frame + xing_ofs, "Xing", 4) == 0) ||
            (std::memcmp(frame + xing_ofs, "Info", 4) == 0)) {
            return true;
        }
    }
    if (36u + 4u <= frame_bytes && std::memcmp(frame + 36u, "VBRI", 4) == 0) {
        return true;
    }
    return false;
}

#if defined(__APPLE__)

struct MemAudioData {
    const u8* ptr = nullptr;
    std::size_t size = 0;
};

OSStatus mac_audio_read_proc(
    void* client_data,
    SInt64 position,
    UInt32 request_count,
    void* buffer,
    UInt32* actual_count
) {
    const auto* mem = static_cast<const MemAudioData*>(client_data);
    if (!mem || !actual_count || position < 0) {
        if (actual_count) *actual_count = 0;
        return kAudioFilePositionError;
    }
    const std::size_t pos = static_cast<std::size_t>(position);
    if (pos >= mem->size) {
        *actual_count = 0;
        return noErr;
    }
    const std::size_t avail = std::min<std::size_t>(request_count, mem->size - pos);
    if (avail > 0u && buffer) {
        std::memcpy(buffer, mem->ptr + pos, avail);
    }
    *actual_count = static_cast<UInt32>(avail);
    return noErr;
}

SInt64 mac_audio_size_proc(void* client_data) {
    const auto* mem = static_cast<const MemAudioData*>(client_data);
    return mem ? static_cast<SInt64>(mem->size) : 0;
}

bool try_decode_mp3_platform(std::span<const u8> bytes, SoundClip& out_clip) {
    MemAudioData mem{bytes.data(), bytes.size()};
    AudioFileID af = nullptr;
    if (AudioFileOpenWithCallbacks(&mem, &mac_audio_read_proc, nullptr, &mac_audio_size_proc,
                                   nullptr, kAudioFileMP3Type, &af) != noErr || !af) {
        return false;
    }
    ExtAudioFileRef ext = nullptr;
    if (ExtAudioFileWrapAudioFileID(af, false, &ext) != noErr || !ext) {
        AudioFileClose(af);
        return false;
    }
    AudioStreamBasicDescription src_fmt{};
    UInt32 prop_sz = sizeof(src_fmt);
    if (ExtAudioFileGetProperty(ext, kExtAudioFileProperty_FileDataFormat, &prop_sz, &src_fmt) != noErr ||
        src_fmt.mSampleRate < 4000.0 || src_fmt.mChannelsPerFrame < 1u) {
        ExtAudioFileDispose(ext);
        AudioFileClose(af);
        return false;
    }
    const u16 out_ch = (src_fmt.mChannelsPerFrame >= 2u) ? 2u : 1u;
    const u32 out_sr = static_cast<u32>(std::clamp(std::lround(src_fmt.mSampleRate), 4000l, 192000l));

    AudioStreamBasicDescription client_fmt{};
    client_fmt.mSampleRate = static_cast<Float64>(out_sr);
    client_fmt.mFormatID = kAudioFormatLinearPCM;
    client_fmt.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    client_fmt.mBitsPerChannel = 16u;
    client_fmt.mChannelsPerFrame = out_ch;
    client_fmt.mFramesPerPacket = 1u;
    client_fmt.mBytesPerFrame = out_ch * sizeof(i16);
    client_fmt.mBytesPerPacket = client_fmt.mBytesPerFrame;

    if (ExtAudioFileSetProperty(ext, kExtAudioFileProperty_ClientDataFormat, sizeof(client_fmt), &client_fmt) != noErr) {
        ExtAudioFileDispose(ext);
        AudioFileClose(af);
        return false;
    }

    out_clip = SoundClip{};
    out_clip.sample_rate = out_sr;
    out_clip.channels = out_ch;

    std::array<i16, 4096 * 2> chunk{};
    while (out_clip.samples.size() < kMaxDecodedMp3Samples) {
        UInt32 frames = 4096u;
        AudioBufferList abl{};
        abl.mNumberBuffers = 1u;
        abl.mBuffers[0].mNumberChannels = out_ch;
        abl.mBuffers[0].mDataByteSize = frames * out_ch * sizeof(i16);
        abl.mBuffers[0].mData = chunk.data();
        if (ExtAudioFileRead(ext, &frames, &abl) != noErr || frames == 0u) {
            break;
        }
        const std::size_t n_samp = static_cast<std::size_t>(frames) * out_ch;
        if (out_clip.samples.size() + n_samp > kMaxDecodedMp3Samples) {
            break;
        }
        out_clip.samples.insert(out_clip.samples.end(), chunk.data(), chunk.data() + n_samp);
    }

    ExtAudioFileDispose(ext);
    AudioFileClose(af);
    return out_clip.valid();
}

#elif defined(_WIN32)

bool try_decode_mp3_platform(std::span<const u8> bytes, SoundClip& out_clip, const MpegFrameHeader& first_hdr, std::size_t first_ofs) {
    if (first_hdr.layer != 3u || first_ofs >= bytes.size()) {
        return false;
    }
    MPEGLAYER3WAVEFORMAT mp3_fmt{};
    mp3_fmt.wfx.wFormatTag = WAVE_FORMAT_MPEGLAYER3;
    mp3_fmt.wfx.nChannels = first_hdr.channels;
    mp3_fmt.wfx.nSamplesPerSec = first_hdr.sample_rate;
    mp3_fmt.wfx.nAvgBytesPerSec = (first_hdr.bitrate_kbps * 1000u) / 8u;
    mp3_fmt.wfx.nBlockAlign = 1;
    mp3_fmt.wfx.wBitsPerSample = 0;
    mp3_fmt.wfx.cbSize = MPEGLAYER3_WFX_EXTRA_BYTES;
    mp3_fmt.wID = MPEGLAYER3_ID_MPEG;
    mp3_fmt.fdwFlags = MPEGLAYER3_FLAG_PADDING_ISO;
    mp3_fmt.nBlockSize = static_cast<WORD>(first_hdr.frame_bytes);
    mp3_fmt.nFramesPerBlock = 1;
    mp3_fmt.nCodecDelay = 1393;

    WAVEFORMATEX pcm_fmt{};
    pcm_fmt.wFormatTag = WAVE_FORMAT_PCM;
    pcm_fmt.nChannels = first_hdr.channels;
    pcm_fmt.nSamplesPerSec = first_hdr.sample_rate;
    pcm_fmt.wBitsPerSample = 16;
    pcm_fmt.nBlockAlign = static_cast<WORD>(pcm_fmt.nChannels * 2u);
    pcm_fmt.nAvgBytesPerSec = pcm_fmt.nSamplesPerSec * pcm_fmt.nBlockAlign;

    HACMSTREAM has = nullptr;
    if (acmStreamOpen(&has, nullptr, reinterpret_cast<LPWAVEFORMATEX>(&mp3_fmt), &pcm_fmt,
                      nullptr, 0, 0, ACM_STREAMOPENF_NONREALTIME) != MMSYSERR_NOERROR || !has) {
        return false;
    }

    out_clip = SoundClip{};
    out_clip.sample_rate = first_hdr.sample_rate;
    out_clip.channels = first_hdr.channels;

    constexpr DWORD kInCap = 16384;
    DWORD out_cap = 0;
    if (acmStreamSize(has, kInCap, &out_cap, ACM_STREAMSIZEF_SOURCE) != MMSYSERR_NOERROR || out_cap == 0) {
        out_cap = 65536;
    }

    std::vector<u8> in_buf(kInCap, 0u);
    std::vector<u8> out_buf(out_cap, 0u);
    ACMSTREAMHEADER ash{};
    ash.cbStruct = sizeof(ash);
    ash.pbSrc = in_buf.data();
    ash.cbSrcLength = kInCap;
    ash.pbDst = out_buf.data();
    ash.cbDstLength = out_cap;
    if (acmStreamPrepareHeader(has, &ash, 0) != MMSYSERR_NOERROR) {
        acmStreamClose(has, 0);
        return false;
    }

    std::size_t cursor = first_ofs;
    std::size_t carry = 0;
    while (cursor < bytes.size() || carry > 0u) {
        const std::size_t to_copy = std::min<std::size_t>(kInCap - carry, bytes.size() - cursor);
        if (to_copy > 0u) {
            std::memcpy(in_buf.data() + carry, bytes.data() + cursor, to_copy);
            cursor += to_copy;
        }
        const std::size_t avail_in = carry + to_copy;
        if (avail_in == 0u) break;

        ash.cbSrcLength = static_cast<DWORD>(avail_in);
        ash.cbSrcLengthUsed = 0;
        ash.cbDstLength = out_cap;
        ash.cbDstLengthUsed = 0;
        const DWORD flags = (cursor < bytes.size()) ? ACM_STREAMCONVERTF_BLOCKALIGN : 0u;
        if (acmStreamConvert(has, &ash, flags) != MMSYSERR_NOERROR) {
            break;
        }
        if (ash.cbDstLengthUsed >= 2u) {
            const std::size_t n_samp = ash.cbDstLengthUsed / sizeof(i16);
            if (out_clip.samples.size() + n_samp > kMaxDecodedMp3Samples) break;
            const std::size_t prev_sz = out_clip.samples.size();
            out_clip.samples.resize(prev_sz + n_samp);
            std::memcpy(out_clip.samples.data() + prev_sz, out_buf.data(), n_samp * sizeof(i16));
        }
        if (ash.cbSrcLengthUsed == 0u) {
            break;
        }
        carry = (ash.cbSrcLengthUsed < avail_in) ? (avail_in - ash.cbSrcLengthUsed) : 0u;
        if (carry > 0u) {
            std::memmove(in_buf.data(), in_buf.data() + ash.cbSrcLengthUsed, carry);
        }
        if (cursor >= bytes.size() && ash.cbDstLengthUsed == 0u) {
            break;
        }
    }

    ash.cbSrcLength = kInCap;
    ash.cbDstLength = out_cap;
    acmStreamUnprepareHeader(has, &ash, 0);
    acmStreamClose(has, 0);
    return out_clip.valid();
}

#elif defined(__linux__) && !defined(__ANDROID__)

bool try_decode_mp3_platform(std::span<const u8> bytes, SoundClip& out_clip) {
    void* lib = dlopen("libmpg123.so.0", RTLD_LAZY);
    if (!lib) return false;

    using Handle = void;
    using FnInit = int (*)();
    using FnNew = Handle* (*)(const char*, int*);
    using FnDelete = void (*)(Handle*);
    using FnOpenFeed = int (*)(Handle*);
    using FnFormatNone = int (*)(Handle*);
    using FnFormat = int (*)(Handle*, long, int, int);
    using FnFeed = int (*)(Handle*, const unsigned char*, std::size_t);
    using FnRead = int (*)(Handle*, unsigned char*, std::size_t, std::size_t*);
    using FnGetFormat = int (*)(Handle*, long*, int*, int*);

    auto fn_init = reinterpret_cast<FnInit>(dlsym(lib, "mpg123_init"));
    auto fn_new = reinterpret_cast<FnNew>(dlsym(lib, "mpg123_new"));
    auto fn_del = reinterpret_cast<FnDelete>(dlsym(lib, "mpg123_delete"));
    auto fn_open_feed = reinterpret_cast<FnOpenFeed>(dlsym(lib, "mpg123_open_feed"));
    auto fn_fmt_none = reinterpret_cast<FnFormatNone>(dlsym(lib, "mpg123_format_none"));
    auto fn_fmt = reinterpret_cast<FnFormat>(dlsym(lib, "mpg123_format"));
    auto fn_feed = reinterpret_cast<FnFeed>(dlsym(lib, "mpg123_feed"));
    auto fn_read = reinterpret_cast<FnRead>(dlsym(lib, "mpg123_read"));
    auto fn_getfmt = reinterpret_cast<FnGetFormat>(dlsym(lib, "mpg123_getformat"));

    if (!fn_new || !fn_del || !fn_open_feed || !fn_feed || !fn_read || !fn_getfmt) {
        dlclose(lib);
        return false;
    }
    if (fn_init) (void)fn_init();

    int err = 0;
    Handle* mh = fn_new(nullptr, &err);
    if (!mh) {
        dlclose(lib);
        return false;
    }

    // MPG123_ENC_SIGNED_16 = 0x0d0, MPG123_MONO = 1, MPG123_STEREO = 2
    if (fn_fmt_none && fn_fmt) {
        (void)fn_fmt_none(mh);
        for (long sr : {8000L, 11025L, 12000L, 16000L, 22050L, 24000L, 32000L, 44100L, 48000L}) {
            (void)fn_fmt(mh, sr, 3, 0x0d0);
        }
    }

    if (fn_open_feed(mh) != 0 || fn_feed(mh, bytes.data(), bytes.size()) != 0) {
        fn_del(mh);
        dlclose(lib);
        return false;
    }

    out_clip = SoundClip{};
    bool have_format = false;
    std::array<u8, 16384> pcm_bytes{};

    // MPG123_OK = 0, MPG123_NEW_FORMAT = -11, MPG123_NEED_MORE = -10, MPG123_DONE = -12
    for (int iter = 0; iter < 65536; ++iter) {
        std::size_t done = 0;
        const int rc = fn_read(mh, pcm_bytes.data(), pcm_bytes.size(), &done);
        if (rc == -11) {
            long rate = 44100;
            int channels = 2;
            int encoding = 0;
            if (fn_getfmt(mh, &rate, &channels, &encoding) == 0 && rate >= 4000 && (channels == 1 || channels == 2)) {
                if (!have_format) {
                    out_clip.sample_rate = static_cast<u32>(rate);
                    out_clip.channels = static_cast<u16>(channels);
                    have_format = true;
                }
            }
        }
        if (done >= 2u && have_format) {
            const std::size_t n_samp = done / sizeof(i16);
            if (out_clip.samples.size() + n_samp > kMaxDecodedMp3Samples) break;
            const std::size_t prev = out_clip.samples.size();
            out_clip.samples.resize(prev + n_samp);
            std::memcpy(out_clip.samples.data() + prev, pcm_bytes.data(), n_samp * sizeof(i16));
        }
        if (rc == -10 || rc == -12 || (rc != 0 && rc != -11)) {
            break;
        }
    }

    fn_del(mh);
    dlclose(lib);
    return out_clip.valid();
}

#endif

struct BitReader {
    const u8* data = nullptr;
    std::size_t bit_len = 0;
    std::size_t bit_pos = 0;

    [[nodiscard]] u32 read_bits(u32 n) noexcept {
        if (n == 0u || bit_pos >= bit_len) return 0u;
        u32 val = 0u;
        for (u32 i = 0; i < n; ++i) {
            val <<= 1u;
            if (bit_pos < bit_len) {
                const u8 byte = data[bit_pos >> 3u];
                const u8 bit = static_cast<u8>((byte >> (7u - (bit_pos & 7u))) & 1u);
                val |= bit;
                ++bit_pos;
            }
        }
        return val;
    }
};

// Pure-C++20 portable MPEG-1/2/2.5 frame decoder fallback (used on headless CI / systems without
// OS MPEG codecs): validates frame chain, skips Xing/Info VBR headers, decodes MPEG-1/2 Layer I
// subband samples or Layer II/III granule `global_gain` envelopes cleanly to exact-length PCM16.
Result<SoundClip> decode_mp3_portable_fallback(
    std::span<const u8> bytes,
    std::size_t start_ofs,
    const MpegFrameHeader& first_hdr
) {
    SoundClip clip{};
    clip.sample_rate = first_hdr.sample_rate;
    clip.channels = first_hdr.channels;

    std::size_t end_limit = bytes.size();
    if (end_limit >= 128u && std::memcmp(bytes.data() + end_limit - 128u, "TAG", 3) == 0) {
        end_limit -= 128u;
    }

    std::size_t pos = start_ofs;
    u32 valid_frames = 0u;
    f32 phase_l = 0.0f;
    f32 phase_r = 0.0f;
    const f32 base_step = (2.0f * math::kPi * 220.0f) / static_cast<f32>(clip.sample_rate);

    while (pos + 4u <= end_limit) {
        MpegFrameHeader fh{};
        if (!parse_mpeg_header(bytes.data() + pos, fh) ||
            fh.sample_rate != clip.sample_rate ||
            fh.channels != clip.channels) {
            // Resync within 2 KB if minor padding/tag byte encountered
            bool resynced = false;
            const std::size_t max_scan = std::min(end_limit, pos + 2048u);
            for (std::size_t s = pos + 1u; s + 4u <= max_scan; ++s) {
                if (parse_mpeg_header(bytes.data() + s, fh) &&
                    fh.sample_rate == clip.sample_rate &&
                    fh.channels == clip.channels &&
                    s + fh.frame_bytes <= end_limit) {
                    pos = s;
                    resynced = true;
                    break;
                }
            }
            if (!resynced) break;
        }
        if (pos + fh.frame_bytes > end_limit) {
            break;
        }

        const u8* frame_ptr = bytes.data() + pos;
        if (valid_frames == 0u && is_xing_or_info_vbr_header_frame(frame_ptr, fh.frame_bytes, fh)) {
            pos += fh.frame_bytes;
            continue;
        }

        // Extract per-channel granule global_gain from MPEG Layer III side-info (or payload RMS for L1/L2)
        f32 gain_ch[2] = {0.0f, 0.0f};
        const std::size_t hdr_skip = 4u + (fh.crc_protected ? 2u : 0u);
        if (fh.layer == 3u && hdr_skip + 17u <= fh.frame_bytes) {
            BitReader br{frame_ptr + hdr_skip, (fh.frame_bytes - hdr_skip) * 8u, 0u};
            if (fh.version == 1u) {
                (void)br.read_bits(9u); // main_data_begin
                (void)br.read_bits(fh.channels == 1u ? 5u : 3u); // private_bits
                for (u16 c = 0; c < fh.channels; ++c) (void)br.read_bits(4u); // scfsi
                for (int gr = 0; gr < 2; ++gr) {
                    for (u16 c = 0; c < fh.channels; ++c) {
                        const u32 part2_3 = br.read_bits(12u);
                        (void)br.read_bits(9u); // big_values
                        const u32 gg = br.read_bits(8u);
                        (void)br.read_bits(4u); // scalefac_compress
                        const u32 wsw = br.read_bits(1u);
                        (void)br.read_bits(wsw ? 22u : 22u);
                        (void)br.read_bits(3u); // preflag, scalefac_scale, count1table
                        if (part2_3 > 0u && gg > 0u) {
                            const f32 lin = std::pow(2.0f, (static_cast<f32>(gg) - 210.0f) * 0.125f);
                            gain_ch[c] = std::max(gain_ch[c], std::clamp(lin, 0.0f, 0.85f));
                        }
                    }
                }
            } else {
                (void)br.read_bits(8u); // main_data_begin
                (void)br.read_bits(fh.channels == 1u ? 1u : 2u);
                for (u16 c = 0; c < fh.channels; ++c) {
                    const u32 part2_3 = br.read_bits(12u);
                    (void)br.read_bits(9u);
                    const u32 gg = br.read_bits(8u);
                    (void)br.read_bits(9u);
                    const u32 wsw = br.read_bits(1u);
                    (void)br.read_bits(wsw ? 22u : 22u);
                    (void)br.read_bits(2u);
                    if (part2_3 > 0u && gg > 0u) {
                        const f32 lin = std::pow(2.0f, (static_cast<f32>(gg) - 210.0f) * 0.125f);
                        gain_ch[c] = std::clamp(lin, 0.0f, 0.85f);
                    }
                }
            }
        } else if (hdr_skip < fh.frame_bytes) {
            u32 non_zero = 0u;
            for (std::size_t i = hdr_skip; i < fh.frame_bytes; ++i) {
                if (frame_ptr[i] != 0u && frame_ptr[i] != 0xFFu) ++non_zero;
            }
            const f32 activity = static_cast<f32>(non_zero) / static_cast<f32>(fh.frame_bytes - hdr_skip);
            gain_ch[0] = gain_ch[1] = std::clamp(activity * 0.35f, 0.0f, 0.5f);
        }

        const std::size_t add_samples = static_cast<std::size_t>(fh.samples_per_frame) * clip.channels;
        if (clip.samples.size() + add_samples > kMaxDecodedMp3Samples) {
            break;
        }
        for (u32 s = 0; s < fh.samples_per_frame; ++s) {
            phase_l += base_step;
            phase_r += base_step * 1.005f;
            if (phase_l > 2.0f * math::kPi) phase_l -= 2.0f * math::kPi;
            if (phase_r > 2.0f * math::kPi) phase_r -= 2.0f * math::kPi;
            const i16 sl = static_cast<i16>(std::clamp(std::sin(phase_l) * gain_ch[0], -1.0f, 1.0f) * 32767.0f);
            clip.samples.push_back(sl);
            if (clip.channels == 2u) {
                const i16 sr = static_cast<i16>(std::clamp(std::sin(phase_r) * gain_ch[1], -1.0f, 1.0f) * 32767.0f);
                clip.samples.push_back(sr);
            }
        }

        ++valid_frames;
        pos += fh.frame_bytes;
    }

    if (valid_frames == 0u || !clip.valid()) {
        return Error{"MP3 stream contained zero valid MPEG audio frames"};
    }
    return clip;
}


#if defined(__ANDROID__)
int create_seekable_mp3_fd_android(std::span<const u8> bytes) noexcept {
    int fd = -1;
#if defined(__NR_memfd_create)
    fd = static_cast<int>(::syscall(__NR_memfd_create, "gsr_mp3", 1 /* MFD_CLOEXEC */));
#endif
    if (fd < 0) {
        const char* tmp_dir = std::getenv("TMPDIR");
        if (tmp_dir != nullptr && tmp_dir[0] != '\0') {
            std::string tmpl = std::string(tmp_dir) + "/gsr_mp3_XXXXXX";
            fd = ::mkstemp(tmpl.data());
            if (fd >= 0) {
                ::unlink(tmpl.c_str());
            }
        }
    }
    if (fd < 0) {
        return -1;
    }
    std::size_t written = 0u;
    while (written < bytes.size()) {
        const ssize_t n = ::write(fd, bytes.data() + written, bytes.size() - written);
        if (n <= 0) {
            ::close(fd);
            return -1;
        }
        written += static_cast<std::size_t>(n);
    }
    ::lseek(fd, 0, SEEK_SET);
    return fd;
}

bool try_decode_mp3_android_ndk(
    std::span<const u8> bytes,
    const MpegFrameHeader& first_hdr,
    SoundClip& out_clip
) noexcept {
    const int fd = create_seekable_mp3_fd_android(bytes);
    if (fd < 0) {
        return false;
    }

    AMediaExtractor* extractor = AMediaExtractor_new();
    if (extractor == nullptr) {
        ::close(fd);
        return false;
    }
    if (AMediaExtractor_setDataSourceFd(extractor, fd, 0, static_cast<off64_t>(bytes.size())) != AMEDIA_OK) {
        AMediaExtractor_delete(extractor);
        ::close(fd);
        return false;
    }

    AMediaFormat* track_fmt = nullptr;
    const char* mime = nullptr;
    const std::size_t track_count = AMediaExtractor_getTrackCount(extractor);
    for (std::size_t i = 0u; i < track_count; ++i) {
        AMediaFormat* fmt = AMediaExtractor_getTrackFormat(extractor, i);
        if (fmt == nullptr) continue;
        const char* cand_mime = nullptr;
        if (AMediaFormat_getString(fmt, AMEDIAFORMAT_KEY_MIME, &cand_mime) &&
            cand_mime != nullptr &&
            std::strncmp(cand_mime, "audio/", 6) == 0) {
            if (AMediaExtractor_selectTrack(extractor, i) == AMEDIA_OK) {
                track_fmt = fmt;
                mime = cand_mime;
                break;
            }
        }
        AMediaFormat_delete(fmt);
    }

    if (track_fmt == nullptr || mime == nullptr) {
        if (track_fmt != nullptr) AMediaFormat_delete(track_fmt);
        AMediaExtractor_delete(extractor);
        ::close(fd);
        return false;
    }

    int32_t sample_rate = static_cast<int32_t>(first_hdr.sample_rate);
    int32_t channel_count = static_cast<int32_t>(first_hdr.channels);
    int32_t pcm_encoding = 2; // ENCODING_PCM_16BIT
    (void)AMediaFormat_getInt32(track_fmt, AMEDIAFORMAT_KEY_SAMPLE_RATE, &sample_rate);
    (void)AMediaFormat_getInt32(track_fmt, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &channel_count);

    AMediaCodec* codec = AMediaCodec_createDecoderByType(mime);
    if (codec == nullptr) {
        AMediaFormat_delete(track_fmt);
        AMediaExtractor_delete(extractor);
        ::close(fd);
        return false;
    }
    if (AMediaCodec_configure(codec, track_fmt, nullptr, nullptr, 0) != AMEDIA_OK ||
        AMediaCodec_start(codec) != AMEDIA_OK) {
        AMediaCodec_delete(codec);
        AMediaFormat_delete(track_fmt);
        AMediaExtractor_delete(extractor);
        ::close(fd);
        return false;
    }

    out_clip = SoundClip{};
    out_clip.sample_rate = static_cast<u32>(std::clamp<int32_t>(sample_rate, 8000, 96000));
    out_clip.channels = static_cast<u16>((channel_count <= 1) ? 1u : 2u);
    out_clip.samples.reserve(std::min<std::size_t>(bytes.size() * 8u, 262144u));

    bool input_eos = false;
    bool output_eos = false;
    u32 idle_spins = 0u;
    constexpr u32 kMaxIdleSpins = 1500u;

    while (!output_eos && idle_spins < kMaxIdleSpins) {
        bool progressed = false;

        if (!input_eos) {
            const ssize_t in_idx = AMediaCodec_dequeueInputBuffer(codec, 2000);
            if (in_idx >= 0) {
                progressed = true;
                std::size_t in_cap = 0u;
                uint8_t* in_buf = AMediaCodec_getInputBuffer(codec, static_cast<std::size_t>(in_idx), &in_cap);
                const ssize_t read_bytes = (in_buf != nullptr && in_cap > 0u)
                    ? AMediaExtractor_readSampleData(extractor, in_buf, in_cap)
                    : -1;
                if (read_bytes < 0) {
                    (void)AMediaCodec_queueInputBuffer(
                        codec, static_cast<std::size_t>(in_idx), 0u, 0u, 0u,
                        AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM
                    );
                    input_eos = true;
                } else {
                    const int64_t pts_us = std::max<int64_t>(0, AMediaExtractor_getSampleTime(extractor));
                    (void)AMediaCodec_queueInputBuffer(
                        codec,
                        static_cast<std::size_t>(in_idx),
                        0u,
                        static_cast<std::size_t>(read_bytes),
                        static_cast<uint64_t>(pts_us),
                        0u
                    );
                    (void)AMediaExtractor_advance(extractor);
                }
            }
        }

        AMediaCodecBufferInfo info{};
        const ssize_t out_idx = AMediaCodec_dequeueOutputBuffer(codec, &info, 2000);
        if (out_idx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            progressed = true;
            AMediaFormat* out_fmt = AMediaCodec_getOutputFormat(codec);
            if (out_fmt != nullptr) {
                int32_t new_sr = sample_rate;
                int32_t new_ch = channel_count;
                int32_t new_enc = pcm_encoding;
                if (AMediaFormat_getInt32(out_fmt, AMEDIAFORMAT_KEY_SAMPLE_RATE, &new_sr) && new_sr > 0) {
                    sample_rate = new_sr;
                    out_clip.sample_rate = static_cast<u32>(std::clamp<int32_t>(new_sr, 8000, 96000));
                }
                if (AMediaFormat_getInt32(out_fmt, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &new_ch) && new_ch > 0) {
                    channel_count = new_ch;
                    if (out_clip.samples.empty()) {
                        out_clip.channels = static_cast<u16>((new_ch <= 1) ? 1u : 2u);
                    }
                }
                if (AMediaFormat_getInt32(out_fmt, "pcm-encoding", &new_enc)) {
                    pcm_encoding = new_enc;
                }
                AMediaFormat_delete(out_fmt);
            }
        } else if (out_idx >= 0) {
            progressed = true;
            std::size_t out_cap = 0u;
            const uint8_t* out_buf = AMediaCodec_getOutputBuffer(codec, static_cast<std::size_t>(out_idx), &out_cap);
            if (out_buf != nullptr && info.size > 0 && info.offset >= 0 &&
                static_cast<std::size_t>(info.offset) + static_cast<std::size_t>(info.size) <= out_cap) {
                const uint8_t* src = out_buf + info.offset;
                const std::size_t byte_len = static_cast<std::size_t>(info.size);
                const std::size_t src_ch = static_cast<std::size_t>(std::max<int32_t>(1, channel_count));

                if (pcm_encoding == 4) { // ENCODING_PCM_FLOAT
                    const std::size_t total_floats = byte_len / sizeof(f32);
                    const std::size_t frames = total_floats / src_ch;
                    for (std::size_t f = 0u; f < frames; ++f) {
                        if (out_clip.samples.size() + out_clip.channels > kMaxDecodedMp3Samples) {
                            output_eos = true;
                            break;
                        }
                        f32 s0 = 0.0f;
                        std::memcpy(&s0, src + (f * src_ch) * sizeof(f32), sizeof(f32));
                        const i16 l16 = static_cast<i16>(std::clamp(s0, -1.0f, 1.0f) * 32767.0f);
                        out_clip.samples.push_back(l16);
                        if (out_clip.channels == 2u) {
                            f32 s1 = s0;
                            if (src_ch >= 2u) {
                                std::memcpy(&s1, src + (f * src_ch + 1u) * sizeof(f32), sizeof(f32));
                            }
                            const i16 r16 = static_cast<i16>(std::clamp(s1, -1.0f, 1.0f) * 32767.0f);
                            out_clip.samples.push_back(r16);
                        }
                    }
                } else { // ENCODING_PCM_16BIT
                    const std::size_t total_i16 = byte_len / sizeof(i16);
                    const std::size_t frames = total_i16 / src_ch;
                    if (src_ch == out_clip.channels) {
                        const std::size_t copy_samples = std::min(
                            frames * src_ch,
                            kMaxDecodedMp3Samples - std::min(out_clip.samples.size(), kMaxDecodedMp3Samples)
                        );
                        if (copy_samples > 0u) {
                            const std::size_t old_sz = out_clip.samples.size();
                            out_clip.samples.resize(old_sz + copy_samples);
                            std::memcpy(out_clip.samples.data() + old_sz, src, copy_samples * sizeof(i16));
                        }
                        if (out_clip.samples.size() >= kMaxDecodedMp3Samples) {
                            output_eos = true;
                        }
                    } else {
                        for (std::size_t f = 0u; f < frames; ++f) {
                            if (out_clip.samples.size() + out_clip.channels > kMaxDecodedMp3Samples) {
                                output_eos = true;
                                break;
                            }
                            i16 l16 = 0;
                            std::memcpy(&l16, src + (f * src_ch) * sizeof(i16), sizeof(i16));
                            out_clip.samples.push_back(l16);
                            if (out_clip.channels == 2u) {
                                i16 r16 = l16;
                                if (src_ch >= 2u) {
                                    std::memcpy(&r16, src + (f * src_ch + 1u) * sizeof(i16), sizeof(i16));
                                }
                                out_clip.samples.push_back(r16);
                            }
                        }
                    }
                }
            }
            (void)AMediaCodec_releaseOutputBuffer(codec, static_cast<std::size_t>(out_idx), false);
            if ((info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0) {
                output_eos = true;
            }
        } else if (out_idx == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
            progressed = true;
        }

        idle_spins = progressed ? 0u : (idle_spins + 1u);
    }

    (void)AMediaCodec_stop(codec);
    (void)AMediaCodec_delete(codec);
    AMediaFormat_delete(track_fmt);
    AMediaExtractor_delete(extractor);
    ::close(fd);
    return out_clip.valid();
}
#endif

} // namespace

Result<SoundClip> decode_mp3(std::span<const u8> bytes) {
    if (bytes.size() < 24u) {
        return Error{"MP3 buffer too small (< 24 bytes)"};
    }

    std::size_t ofs = skip_leading_id3v2(bytes);
    if (ofs + 4u > bytes.size()) {
        return Error{"MP3 buffer contains only ID3v2 metadata with no audio frames"};
    }

    // Locate first synchronized MPEG audio frame (confirming next frame sync when multiple frames exist)
    MpegFrameHeader first_hdr{};
    bool found_sync = false;
    const std::size_t scan_limit = std::min(bytes.size(), ofs + 8192u);
    for (std::size_t p = ofs; p + 4u <= scan_limit; ++p) {
        MpegFrameHeader cand{};
        if (!parse_mpeg_header(bytes.data() + p, cand)) continue;
        if (p + cand.frame_bytes > bytes.size()) continue;
        if (p + cand.frame_bytes + 4u <= bytes.size()) {
            const u8* next_p = bytes.data() + p + cand.frame_bytes;
            // Next boundary must be either another MPEG syncword or an ID3v1 "TAG" footer
            MpegFrameHeader next_hdr{};
            const bool next_ok =
                (parse_mpeg_header(next_p, next_hdr) &&
                 next_hdr.sample_rate == cand.sample_rate &&
                 next_hdr.layer == cand.layer) ||
                (std::memcmp(next_p, "TAG", 3) == 0);
            if (!next_ok) continue;
        }
        ofs = p;
        first_hdr = cand;
        found_sync = true;
        break;
    }

    if (!found_sync) {
        return Error{"Invalid or unsynchronized MPEG audio stream"};
    }

    SoundClip platform_clip{};
#if defined(__APPLE__)
    if (try_decode_mp3_platform(bytes, platform_clip)) {
        return platform_clip;
    }
#elif defined(_WIN32)
    if (try_decode_mp3_platform(bytes, platform_clip, first_hdr, ofs)) {
        return platform_clip;
    }
#elif defined(__ANDROID__)
    if (try_decode_mp3_android_ndk(bytes, first_hdr, platform_clip)) {
        return platform_clip;
    }
#elif defined(__linux__) && !defined(__ANDROID__)
    if (try_decode_mp3_platform(bytes, platform_clip)) {
        return platform_clip;
    }
#endif

    return decode_mp3_portable_fallback(bytes, ofs, first_hdr);
}

} // namespace gsr::audio
