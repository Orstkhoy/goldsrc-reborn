#pragma once

#include "gsr/core/types.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace gsr::net {

inline constexpr u32 kVoiceSampleRate = 16000u;
inline constexpr std::size_t kVoiceFrameSamples = 320u; // 20 ms at 16 kHz
inline constexpr std::size_t kMaxVoicePacketSamples = 1600u; // 100 ms upper bound per UDP packet

struct VoiceCodecState {
    i32 predictor = 0;
    i32 step_index = 0;
};

namespace detail {

inline constexpr std::array<i32, 16> kImaIndexTable = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

inline constexpr std::array<i32, 89> kImaStepTable = {
    7,     8,     9,     10,    11,    12,    13,    14,
    16,    17,    19,    21,    23,    25,    28,    31,
    34,    37,    41,    45,    50,    55,    60,    66,
    73,    80,    88,    97,    107,   118,   130,   143,
    157,   173,   190,   209,   230,   253,   279,   307,
    337,   371,   408,   449,   494,   544,   598,   658,
    724,   796,   876,   963,   1060,  1166,  1282,  1411,
    1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,
    3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,
    7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767
};

inline constexpr std::size_t kVoiceAdpcmHeaderBytes = 3u;
inline constexpr u8 kVoiceAdpcmOddFlag = 0x80u;
inline constexpr u8 kVoiceAdpcmIndexMask = 0x7Fu;

} // namespace detail

// Exact encoded byte length for `sample_count` 16-bit PCM samples:
// 3-byte self-sync header (i16 predictor + u8 step_index/odd-flag) + ceil(sample_count / 2) nibble bytes.
[[nodiscard]] inline constexpr std::size_t voice_adpcm_encoded_bytes(std::size_t sample_count) noexcept {
    return (sample_count == 0u) ? 0u : (detail::kVoiceAdpcmHeaderBytes + ((sample_count + 1u) / 2u));
}

// Clean-room IMA-ADPCM encoder (4:1 compression). Prepends a 3-byte predictor + step_index
// header so every UDP packet is independently decodable even under packet loss.
[[nodiscard]] inline std::vector<u8> encode_voice_adpcm(std::span<const i16> pcm_samples, VoiceCodecState& state) {
    if (pcm_samples.empty()) {
        return {};
    }

    state.predictor = std::clamp(state.predictor, -32768, 32767);
    state.step_index = std::clamp(state.step_index, 0, 88);

    std::vector<u8> out;
    out.reserve(voice_adpcm_encoded_bytes(pcm_samples.size()));

    const u16 pred_u16 = static_cast<u16>(static_cast<i16>(state.predictor));
    const u8 odd_bit = ((pcm_samples.size() & 1u) != 0u) ? detail::kVoiceAdpcmOddFlag : 0u;
    out.push_back(static_cast<u8>(pred_u16 & 0xFFu));
    out.push_back(static_cast<u8>((pred_u16 >> 8u) & 0xFFu));
    out.push_back(static_cast<u8>(state.step_index & 0x7F) | odd_bit);

    u8 packed = 0u;
    bool has_low_nibble = false;

    for (const i16 sample : pcm_samples) {
        i32 step = detail::kImaStepTable[static_cast<std::size_t>(state.step_index)];
        i32 diff = static_cast<i32>(sample) - state.predictor;

        u8 code = 0u;
        if (diff < 0) {
            code = 8u;
            diff = -diff;
        }

        i32 vpdiff = step >> 3;
        if (diff >= step) {
            code |= 4u;
            diff -= step;
            vpdiff += step;
        }
        step >>= 1;
        if (diff >= step) {
            code |= 2u;
            diff -= step;
            vpdiff += step;
        }
        step >>= 1;
        if (diff >= step) {
            code |= 1u;
            vpdiff += step;
        }

        if ((code & 8u) != 0u) {
            state.predictor -= vpdiff;
        } else {
            state.predictor += vpdiff;
        }
        state.predictor = std::clamp(state.predictor, -32768, 32767);
        state.step_index = std::clamp(state.step_index + detail::kImaIndexTable[code], 0, 88);

        if (!has_low_nibble) {
            packed = static_cast<u8>(code & 0x0Fu);
            has_low_nibble = true;
        } else {
            packed |= static_cast<u8>((code & 0x0Fu) << 4u);
            out.push_back(packed);
            packed = 0u;
            has_low_nibble = false;
        }
    }

    if (has_low_nibble) {
        out.push_back(packed);
    }

    return out;
}

// Clean-room IMA-ADPCM decoder for self-contained UDP voice frames.
[[nodiscard]] inline std::vector<i16> decode_voice_adpcm(std::span<const u8> encoded) {
    if (encoded.size() <= detail::kVoiceAdpcmHeaderBytes) {
        return {};
    }

    const u16 pred_u16 = static_cast<u16>(encoded[0]) | (static_cast<u16>(encoded[1]) << 8u);
    i32 predictor = static_cast<i32>(static_cast<i16>(pred_u16));
    const bool has_odd_tail = (encoded[2] & detail::kVoiceAdpcmOddFlag) != 0u;
    i32 step_index = std::clamp<i32>(static_cast<i32>(encoded[2] & detail::kVoiceAdpcmIndexMask), 0, 88);

    const std::size_t payload_bytes = encoded.size() - detail::kVoiceAdpcmHeaderBytes;
    const std::size_t total_samples = payload_bytes * 2u - (has_odd_tail ? 1u : 0u);

    std::vector<i16> out;
    out.reserve(total_samples);

    auto decode_nibble = [&](u8 code) {
        const i32 step = detail::kImaStepTable[static_cast<std::size_t>(step_index)];
        i32 vpdiff = step >> 3;
        if ((code & 4u) != 0u) vpdiff += step;
        if ((code & 2u) != 0u) vpdiff += step >> 1;
        if ((code & 1u) != 0u) vpdiff += step >> 2;

        if ((code & 8u) != 0u) {
            predictor -= vpdiff;
        } else {
            predictor += vpdiff;
        }
        predictor = std::clamp(predictor, -32768, 32767);
        step_index = std::clamp(step_index + detail::kImaIndexTable[code & 0x0Fu], 0, 88);
        out.push_back(static_cast<i16>(predictor));
    };

    for (std::size_t i = detail::kVoiceAdpcmHeaderBytes; i < encoded.size(); ++i) {
        const u8 byte = encoded[i];
        decode_nibble(static_cast<u8>(byte & 0x0Fu));
        if (out.size() < total_samples) {
            decode_nibble(static_cast<u8>((byte >> 4u) & 0x0Fu));
        }
    }

    return out;
}

} // namespace gsr::net
