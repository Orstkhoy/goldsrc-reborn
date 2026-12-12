#pragma once

#include "gsr/core/types.hpp"

#include <cstddef>
#include <span>
#include <vector>

namespace gsr::audio {

// Decoded PCM16 audio clip (mono or interleaved stereo) with optional GoldSrc WAV 'cue ' loop point.
struct SoundClip {
    u32 sample_rate = 22050;
    u16 channels = 1;
    std::vector<i16> samples;
    bool looping = false;
    u32 loop_start_sample = 0; // Frame index where loop wraps back

    [[nodiscard]] std::size_t frame_count() const noexcept {
        return (channels > 0) ? (samples.size() / static_cast<std::size_t>(channels)) : 0u;
    }

    [[nodiscard]] bool valid() const noexcept {
        return sample_rate > 0 && (channels == 1 || channels == 2) && frame_count() > 0;
    }
};

// Decodes a RIFF/WAVE PCM file (8-bit unsigned or 16-bit signed, mono or stereo).
// Recognizes GoldSrc 'cue ' chunks to automatically set looping + loop_start_sample.
[[nodiscard]] Result<SoundClip> decode_wav(std::span<const u8> bytes);

// Clean-room procedural retro sci-fi sound effects for built-in testchamber & missing-asset fallbacks.
enum class SurfaceMaterial {
    Concrete,
    Metal,
    Grate,
    Water,
    Ladder
};

[[nodiscard]] SoundClip synth_footstep(SurfaceMaterial mat, u32 variant = 0);
[[nodiscard]] SoundClip synth_jump();
[[nodiscard]] SoundClip synth_land(SurfaceMaterial mat);
[[nodiscard]] SoundClip synth_water_splash();
[[nodiscard]] SoundClip synth_button_beep();
[[nodiscard]] SoundClip synth_door_slide();
[[nodiscard]] SoundClip synth_teleport();
[[nodiscard]] SoundClip synth_ambient_hum();
[[nodiscard]] SoundClip synth_crowbar_swing();
[[nodiscard]] SoundClip synth_crowbar_hit();
[[nodiscard]] SoundClip synth_gunshot(f32 punch = 1.0f, f32 tail_seconds = 0.28f, u32 seed = 100);
[[nodiscard]] SoundClip synth_reload_click();
[[nodiscard]] SoundClip synth_pickup_chime(bool medkit = false);
[[nodiscard]] SoundClip synth_breakable_shatter(bool glass = false);
[[nodiscard]] SoundClip synth_player_pain();

} // namespace gsr::audio
