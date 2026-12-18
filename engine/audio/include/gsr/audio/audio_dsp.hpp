#pragma once

#include "gsr/audio/wav.hpp"
#include "gsr/core/types.hpp"

#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace gsr::audio {

// GoldSrc `room_type` / `env_sound` environmental DSP presets (0..28).
enum GoldSrcRoomType : u8 {
    kRoomOff           = 0,
    kRoomGeneric       = 1,
    kRoomMetalSmall    = 2,
    kRoomMetalMedium   = 3,
    kRoomMetalLarge    = 4,
    kRoomTunnelSmall   = 5,
    kRoomTunnelMedium  = 6,
    kRoomTunnelLarge   = 7,
    kRoomChamberSmall  = 8,
    kRoomChamberMedium = 9,
    kRoomChamberLarge  = 10,
    kRoomBrightSmall   = 11,
    kRoomBrightMedium  = 12,
    kRoomBrightLarge   = 13,
    kRoomWater1        = 14,
    kRoomWater2        = 15,
    kRoomWater3        = 16,
    kRoomConcreteSmall = 17,
    kRoomConcreteMed   = 18,
    kRoomConcreteLarge = 19,
    kRoomBig1          = 20,
    kRoomBig2          = 21,
    kRoomBig3          = 22,
    kRoomCavernSmall   = 23,
    kRoomCavernMedium  = 24,
    kRoomCavernLarge   = 25,
    kRoomWeirdo1       = 26,
    kRoomWeirdo2       = 27,
    kRoomWeirdo3       = 28,
    kMaxRoomType       = 28
};

[[nodiscard]] std::string_view goldsrc_room_type_name(u8 room_type) noexcept;

// Clean-room Schroeder-Moorer stereo environmental reverb + 2-pole underwater low-pass filter
// modeling GoldSrc's 29 `SXROOM_*` acoustic presets (`snd_dsp.c`).
class RoomReverbDsp {
public:
    RoomReverbDsp();

    void reset() noexcept;
    void configure(u8 room_type, bool underwater_muffle, u32 sample_rate);

    [[nodiscard]] u8 room_type() const noexcept { return room_type_; }
    [[nodiscard]] bool underwater_muffle() const noexcept { return underwater_muffle_; }

    // Processes interleaved stereo float32 frames in-place.
    void process_stereo(f32* interleaved_lr, std::size_t frame_count) noexcept;

private:
    struct CombLine {
        std::vector<f32> buf;
        std::size_t idx = 0;
        f32 filter_store = 0.0f;

        void resize_and_clear(std::size_t len);
        void clear() noexcept;
        [[nodiscard]] f32 process(f32 input, f32 feedback, f32 damp) noexcept;
    };

    struct AllpassLine {
        std::vector<f32> buf;
        std::size_t idx = 0;

        void resize_and_clear(std::size_t len);
        void clear() noexcept;
        [[nodiscard]] f32 process(f32 input, f32 feedback) noexcept;
    };

    u8 room_type_ = 0;
    bool underwater_muffle_ = false;
    u32 sample_rate_ = 44100;

    f32 wet_gain_ = 0.0f;
    f32 dry_gain_ = 1.0f;
    f32 feedback_ = 0.0f;
    f32 damp_ = 0.25f;
    f32 cross_stereo_ = 0.18f;
    f32 mod_depth_ = 0.0f;
    f32 mod_phase_ = 0.0f;

    std::vector<f32> predelay_l_;
    std::vector<f32> predelay_r_;
    std::size_t predelay_idx_ = 0;

    std::array<CombLine, 4> combs_l_{};
    std::array<CombLine, 4> combs_r_{};
    std::array<AllpassLine, 2> allpass_l_{};
    std::array<AllpassLine, 2> allpass_r_{};

    // 2-pole stereo low-pass underwater muffle state
    f32 lpf_a_ = 0.12f;
    f32 lpf_l1_ = 0.0f;
    f32 lpf_l2_ = 0.0f;
    f32 lpf_r1_ = 0.0f;
    f32 lpf_r2_ = 0.0f;
};

// Clean-room ISO/IEC 11172-3 & 13818-3 MPEG-1/2/2.5 Audio Layer I/II/III (.mp3) decoder.
[[nodiscard]] Result<SoundClip> decode_mp3(std::span<const u8> bytes);

// Unified audio buffer decoder: dispatches RIFF/WAVE (PCM, IEEE Float, MS ADPCM, IMA ADPCM)
// or MPEG Audio (.mp3, with or without ID3v2/ID3v1 tags).
[[nodiscard]] Result<SoundClip> decode_audio_bytes(std::span<const u8> bytes);

} // namespace gsr::audio
