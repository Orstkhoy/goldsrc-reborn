#pragma once

#include "gsr/core/types.hpp"

#include <memory>
#include <vector>

namespace gsr::audio {

// Zero-dependency cross-platform 16 kHz 16-bit mono PCM microphone capture for multiplayer voice chat:
// - Windows: Win32 waveIn (winmm)
// - Linux:   Dynamic ALSA capture via dlopen("libasound.so.2")
// - macOS:   AudioToolbox AudioQueueNewInput
// - Android: Handled by Kotlin VoiceCaptureManager -> Engine::push_local_voice_pcm (no-op here)
class AudioCaptureDevice {
public:
    AudioCaptureDevice();
    ~AudioCaptureDevice();

    AudioCaptureDevice(const AudioCaptureDevice&) = delete;
    AudioCaptureDevice& operator=(const AudioCaptureDevice&) = delete;

    // Opens the default OS microphone at 16 kHz mono S16_LE and begins non-blocking capture.
    // Returns false gracefully on headless machines or when no microphone is available.
    bool start();
    void stop();

    [[nodiscard]] bool is_capturing() const noexcept;

    // Appends newly captured 16 kHz mono PCM samples (up to 4800 samples per call) to `out_samples`.
    void drain_pcm_16k(std::vector<i16>& out_samples);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace gsr::audio
