#include "gsr/audio/audio_engine.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <thread>

#if defined(__ANDROID__)
#include <aaudio/AAudio.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#elif defined(__APPLE__)
#include <AudioToolbox/AudioQueue.h>
#elif defined(__linux__)
#include <dlfcn.h>
#endif

namespace gsr::audio {

// =============================================================================
// Platform-Native Low-Latency Audio Backends
// =============================================================================

#if defined(__ANDROID__)

struct AudioEngine::NativeBackend {
    AAudioStream* stream = nullptr;
    AudioEngine* owner = nullptr;
    std::atomic<bool> needs_reopen{false};

    static void error_callback(AAudioStream*, void* user_data, aaudio_result_t) {
        if (auto* self = static_cast<NativeBackend*>(user_data)) {
            self->needs_reopen.store(true, std::memory_order_release);
        }
    }

    static aaudio_data_callback_result_t data_callback(
        AAudioStream*, void* user_data, void* audio_data, int32_t num_frames
    ) {
        auto* self = static_cast<NativeBackend*>(user_data);
        if (self && self->owner && audio_data && num_frames > 0) {
            if (!self->owner->is_initialized()) {
                std::memset(audio_data, 0, static_cast<std::size_t>(num_frames) * 2u * sizeof(f32));
            } else {
                self->owner->mix_stereo_f32(static_cast<f32*>(audio_data), static_cast<std::size_t>(num_frames));
            }
        }
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    bool start(AudioEngine* engine) {
        owner = engine;
        AAudioStreamBuilder* builder = nullptr;
        if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK || !builder) return false;
        AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
        AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
        AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setSampleRate(builder, static_cast<int32_t>(kOutputSampleRate));
        AAudioStreamBuilder_setChannelCount(builder, 2);
        AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
        needs_reopen.store(false, std::memory_order_relaxed);
        AAudioStreamBuilder_setDataCallback(builder, &data_callback, this);
        AAudioStreamBuilder_setErrorCallback(builder, &error_callback, this);

        const aaudio_result_t open_res = AAudioStreamBuilder_openStream(builder, &stream);
        AAudioStreamBuilder_delete(builder);
        if (open_res != AAUDIO_OK || !stream) {
            stream = nullptr;
            return false;
        }
        if (AAudioStream_getFormat(stream) != AAUDIO_FORMAT_PCM_FLOAT ||
            AAudioStream_getChannelCount(stream) != 2) {
            AAudioStream_close(stream);
            stream = nullptr;
            return false;
        }
        const int32_t actual_rate = AAudioStream_getSampleRate(stream);
        if (actual_rate >= 8000 && actual_rate <= 192000) {
            engine->output_sample_rate_.store(static_cast<u32>(actual_rate), std::memory_order_relaxed);
        }
        if (AAudioStream_requestStart(stream) != AAUDIO_OK) {
            AAudioStream_close(stream);
            stream = nullptr;
            return false;
        }
        return true;
    }

    void stop() {
        if (stream) {
            AAudioStream_requestStop(stream);
            AAudioStream_close(stream);
            stream = nullptr;
        }
    }

    bool reopen_if_needed(AudioEngine* engine) {
        if (!needs_reopen.exchange(false, std::memory_order_acq_rel)) return true;
        stop();
        if (!start(engine)) {
            needs_reopen.store(true, std::memory_order_release);
            return false;
        }
        return true;
    }

    static const char* name() noexcept { return "Android AAudio"; }
};

#elif defined(_WIN32)

struct AudioEngine::NativeBackend {
    static constexpr int kBufCount = 3;
    static constexpr std::size_t kFramesPerBuf = 1024;

    HWAVEOUT hwo = nullptr;
    HANDLE event = nullptr;
    std::atomic<bool> running{false};
    std::atomic<bool> needs_reopen{false};
    std::thread thread;
    AudioEngine* owner = nullptr;

    std::array<WAVEHDR, kBufCount> headers{};
    std::array<std::vector<i16>, kBufCount> pcm_bufs;

    bool start(AudioEngine* engine) {
        owner = engine;
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!event) return false;

        WAVEFORMATEX wfx{};
        wfx.wFormatTag = WAVE_FORMAT_PCM;
        wfx.nChannels = 2;
        wfx.nSamplesPerSec = kOutputSampleRate;
        wfx.wBitsPerSample = 16;
        wfx.nBlockAlign = static_cast<WORD>(wfx.nChannels * (wfx.wBitsPerSample / 8));
        wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

        if (waveOutOpen(&hwo, WAVE_MAPPER, &wfx, reinterpret_cast<DWORD_PTR>(event), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
            CloseHandle(event);
            event = nullptr;
            hwo = nullptr;
            return false;
        }

        for (int i = 0; i < kBufCount; ++i) {
            pcm_bufs[static_cast<std::size_t>(i)].assign(kFramesPerBuf * 2u, 0);
            auto& hdr = headers[static_cast<std::size_t>(i)];
            std::memset(&hdr, 0, sizeof(hdr));
            hdr.lpData = reinterpret_cast<LPSTR>(pcm_bufs[static_cast<std::size_t>(i)].data());
            hdr.dwBufferLength = static_cast<DWORD>(kFramesPerBuf * 2u * sizeof(i16));
            if (waveOutPrepareHeader(hwo, &hdr, sizeof(hdr)) != MMSYSERR_NOERROR) {
                for (int j = 0; j < i; ++j) {
                    waveOutUnprepareHeader(hwo, &headers[static_cast<std::size_t>(j)], sizeof(WAVEHDR));
                }
                waveOutClose(hwo);
                hwo = nullptr;
                CloseHandle(event);
                event = nullptr;
                return false;
            }
            hdr.dwFlags |= WHDR_DONE;
        }

        needs_reopen.store(false, std::memory_order_relaxed);
        running.store(true, std::memory_order_release);
        thread = std::thread([this]() { run_loop(); });
        return true;
    }

    void run_loop() {
        std::vector<f32> mix_buf(kFramesPerBuf * 2u, 0.0f);
        int consecutive_errors = 0;
        while (running.load(std::memory_order_acquire)) {
            bool queued = false;
            bool fatal_error = false;
            for (int i = 0; i < kBufCount; ++i) {
                auto& hdr = headers[static_cast<std::size_t>(i)];
                if ((hdr.dwFlags & WHDR_DONE) != 0) {
                    owner->mix_stereo_f32(mix_buf.data(), kFramesPerBuf);
                    auto& dst = pcm_bufs[static_cast<std::size_t>(i)];
                    for (std::size_t s = 0; s < dst.size(); ++s) {
                        const f32 sample = std::isfinite(mix_buf[s]) ? std::clamp(mix_buf[s], -1.0f, 1.0f) : 0.0f;
                        dst[s] = static_cast<i16>(sample * 32767.0f);
                    }
                    hdr.dwFlags &= ~WHDR_DONE;
                    if (waveOutWrite(hwo, &hdr, sizeof(hdr)) != MMSYSERR_NOERROR) {
                        hdr.dwFlags |= WHDR_DONE;
                        if (++consecutive_errors >= 10) {
                            fatal_error = true;
                            break;
                        }
                    } else {
                        consecutive_errors = 0;
                        queued = true;
                    }
                }
            }
            if (fatal_error) {
                needs_reopen.store(true, std::memory_order_release);
                running.store(false, std::memory_order_release);
                break;
            }
            if (!queued) {
                WaitForSingleObject(event, 20);
            }
        }
    }

    void stop() {
        running.store(false, std::memory_order_release);
        if (event) SetEvent(event);
        if (thread.joinable()) thread.join();
        if (hwo) {
            waveOutReset(hwo);
            for (int i = 0; i < kBufCount; ++i) {
                waveOutUnprepareHeader(hwo, &headers[static_cast<std::size_t>(i)], sizeof(WAVEHDR));
            }
            waveOutClose(hwo);
            hwo = nullptr;
        }
        if (event) {
            CloseHandle(event);
            event = nullptr;
        }
    }

    bool reopen_if_needed(AudioEngine* engine) {
        if (!needs_reopen.exchange(false, std::memory_order_acq_rel)) return true;
        stop();
        if (!start(engine)) {
            needs_reopen.store(true, std::memory_order_release);
            return false;
        }
        return true;
    }

    static const char* name() noexcept { return "Windows WaveOut"; }
};

#elif defined(__APPLE__)

struct AudioEngine::NativeBackend {
    static constexpr int kBufCount = 3;
    static constexpr UInt32 kFramesPerBuf = 1024u;

    AudioQueueRef queue = nullptr;
    std::array<AudioQueueBufferRef, kBufCount> buffers{};
    AudioEngine* owner = nullptr;
    std::atomic<bool> running{false};

    static void aq_callback(void* user_data, AudioQueueRef q, AudioQueueBufferRef buf) {
        auto* self = static_cast<NativeBackend*>(user_data);
        if (!self || !buf || !buf->mAudioData) return;
        const UInt32 byte_cap = buf->mAudioDataBytesCapacity;
        const std::size_t frames = byte_cap / (2u * sizeof(f32));
        if (!self->running.load(std::memory_order_acquire) || !self->owner || !self->owner->is_initialized()) {
            std::memset(buf->mAudioData, 0, byte_cap);
            buf->mAudioDataByteSize = byte_cap;
            if (self->running.load(std::memory_order_acquire)) {
                (void)AudioQueueEnqueueBuffer(q, buf, 0, nullptr);
            }
            return;
        }
        self->owner->mix_stereo_f32(static_cast<f32*>(buf->mAudioData), frames);
        buf->mAudioDataByteSize = static_cast<UInt32>(frames * 2u * sizeof(f32));
        (void)AudioQueueEnqueueBuffer(q, buf, 0, nullptr);
    }

    bool start(AudioEngine* engine) {
        owner = engine;
        AudioStreamBasicDescription fmt{};
        fmt.mSampleRate = static_cast<Float64>(kOutputSampleRate);
        fmt.mFormatID = kAudioFormatLinearPCM;
        fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
        fmt.mBytesPerPacket = 2u * sizeof(f32);
        fmt.mFramesPerPacket = 1u;
        fmt.mBytesPerFrame = 2u * sizeof(f32);
        fmt.mChannelsPerFrame = 2u;
        fmt.mBitsPerChannel = 32u;

        if (AudioQueueNewOutput(&fmt, &aq_callback, this, nullptr, nullptr, 0, &queue) != noErr || !queue) {
            queue = nullptr;
            return false;
        }

        const UInt32 buf_bytes = kFramesPerBuf * 2u * sizeof(f32);
        running.store(true, std::memory_order_release);
        for (int i = 0; i < kBufCount; ++i) {
            if (AudioQueueAllocateBuffer(queue, buf_bytes, &buffers[static_cast<std::size_t>(i)]) != noErr ||
                !buffers[static_cast<std::size_t>(i)]) {
                stop();
                return false;
            }
            std::memset(buffers[static_cast<std::size_t>(i)]->mAudioData, 0, buf_bytes);
            buffers[static_cast<std::size_t>(i)]->mAudioDataByteSize = buf_bytes;
            if (AudioQueueEnqueueBuffer(queue, buffers[static_cast<std::size_t>(i)], 0, nullptr) != noErr) {
                stop();
                return false;
            }
        }
        if (AudioQueueStart(queue, nullptr) != noErr) {
            stop();
            return false;
        }
        return true;
    }

    void stop() {
        running.store(false, std::memory_order_release);
        if (queue) {
            (void)AudioQueueStop(queue, true);
            (void)AudioQueueDispose(queue, true);
            queue = nullptr;
        }
        buffers.fill(nullptr);
    }

    bool reopen_if_needed(AudioEngine*) noexcept { return true; }

    static const char* name() noexcept { return "macOS CoreAudio"; }
};

#elif defined(__linux__)

struct AudioEngine::NativeBackend {
    static constexpr std::size_t kFramesPerBuf = 1024;
    using SndPcm = void;
    using FnOpen = int (*)(SndPcm**, const char*, int, int);
    using FnClose = int (*)(SndPcm*);
    using FnSetParams = int (*)(SndPcm*, int, int, unsigned int, unsigned int, int, unsigned int);
    using FnWriteI = long (*)(SndPcm*, const void*, unsigned long);
    using FnPrepare = int (*)(SndPcm*);
    using FnDrop = int (*)(SndPcm*);
    using FnResume = int (*)(SndPcm*);

    void* lib = nullptr;
    SndPcm* pcm = nullptr;
    FnClose fn_close = nullptr;
    FnWriteI fn_writei = nullptr;
    FnPrepare fn_prepare = nullptr;
    FnDrop fn_drop = nullptr;
    FnResume fn_resume = nullptr;

    std::atomic<bool> running{false};
    std::atomic<bool> needs_reopen{false};
    std::thread thread;
    AudioEngine* owner = nullptr;

    bool start(AudioEngine* engine) {
        owner = engine;
        lib = dlopen("libasound.so.2", RTLD_LAZY);
        if (!lib) return false;

        auto fn_open = reinterpret_cast<FnOpen>(dlsym(lib, "snd_pcm_open"));
        auto fn_set_params = reinterpret_cast<FnSetParams>(dlsym(lib, "snd_pcm_set_params"));
        fn_close = reinterpret_cast<FnClose>(dlsym(lib, "snd_pcm_close"));
        fn_writei = reinterpret_cast<FnWriteI>(dlsym(lib, "snd_pcm_writei"));
        fn_prepare = reinterpret_cast<FnPrepare>(dlsym(lib, "snd_pcm_prepare"));
        fn_drop = reinterpret_cast<FnDrop>(dlsym(lib, "snd_pcm_drop"));
        fn_resume = reinterpret_cast<FnResume>(dlsym(lib, "snd_pcm_resume"));
        if (!fn_open || !fn_set_params || !fn_close || !fn_writei || !fn_prepare) {
            dlclose(lib);
            lib = nullptr;
            return false;
        }

        if (fn_open(&pcm, "default", 0, 0) < 0 || !pcm) {
            dlclose(lib);
            lib = nullptr;
            return false;
        }
        if (fn_set_params(pcm, 2, 3, 2, kOutputSampleRate, 1, 40000) < 0) {
            fn_close(pcm);
            pcm = nullptr;
            dlclose(lib);
            lib = nullptr;
            return false;
        }

        needs_reopen.store(false, std::memory_order_relaxed);
        running.store(true, std::memory_order_release);
        thread = std::thread([this]() {
            std::vector<f32> mix_buf(kFramesPerBuf * 2u, 0.0f);
            std::vector<i16> pcm_buf(kFramesPerBuf * 2u, 0);
            int consecutive_errors = 0;
            while (running.load(std::memory_order_acquire)) {
                owner->mix_stereo_f32(mix_buf.data(), kFramesPerBuf);
                for (std::size_t i = 0; i < pcm_buf.size(); ++i) {
                    const f32 sample = std::isfinite(mix_buf[i]) ? std::clamp(mix_buf[i], -1.0f, 1.0f) : 0.0f;
                    pcm_buf[i] = static_cast<i16>(sample * 32767.0f);
                }

                std::size_t frame_offset = 0;
                std::size_t frames_left = kFramesPerBuf;
                bool fatal_error = false;
                while (frames_left > 0 && running.load(std::memory_order_acquire)) {
                    const long written = fn_writei(pcm, pcm_buf.data() + frame_offset * 2u, frames_left);
                    if (written > 0) {
                        const std::size_t done = std::min<std::size_t>(static_cast<std::size_t>(written), frames_left);
                        frame_offset += done;
                        frames_left -= done;
                        consecutive_errors = 0;
                    } else if (written == 0) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    } else {
                        if (written == -ENODEV) { fatal_error = true; break; }
                        if (written == -EINTR) continue;
                        if (written == -ESTRPIPE) {
                            int res = fn_resume ? fn_resume(pcm) : -ENOSYS;
                            while (res == -EAGAIN && running.load(std::memory_order_acquire)) {
                                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                                res = fn_resume(pcm);
                            }
                            if (res < 0) res = fn_prepare(pcm);
                            if (res < 0) {
                                if (res == -ENODEV || ++consecutive_errors >= 10) { fatal_error = true; break; }
                                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                            }
                            continue;
                        }
                        const int prep_res = fn_prepare(pcm);
                        if (prep_res < 0) {
                            if (prep_res == -ENODEV || ++consecutive_errors >= 10) { fatal_error = true; break; }
                            std::this_thread::sleep_for(std::chrono::milliseconds(20));
                            break;
                        }
                        if (++consecutive_errors >= 10) { fatal_error = true; break; }
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                }
                if (fatal_error) {
                    needs_reopen.store(true, std::memory_order_release);
                    running.store(false, std::memory_order_release);
                    break;
                }
            }
        });
        return true;
    }

    void stop() {
        running.store(false, std::memory_order_release);
        if (pcm && fn_drop) fn_drop(pcm);
        if (thread.joinable()) thread.join();
        if (pcm) {
            if (fn_close) fn_close(pcm);
            pcm = nullptr;
        }
        if (lib) {
            dlclose(lib);
            lib = nullptr;
        }
    }

    bool reopen_if_needed(AudioEngine* engine) {
        if (!needs_reopen.exchange(false, std::memory_order_acq_rel)) return true;
        stop();
        if (!start(engine)) {
            needs_reopen.store(true, std::memory_order_release);
            return false;
        }
        return true;
    }

    static const char* name() noexcept { return "Linux ALSA"; }
};

#else

struct AudioEngine::NativeBackend {
    bool start(AudioEngine*) { return false; }
    void stop() {}
    bool reopen_if_needed(AudioEngine*) noexcept { return true; }
    static const char* name() noexcept { return "Null"; }
};

#endif

// =============================================================================
// AudioEngine Core & 3D Spatial Mixer
// =============================================================================

AudioEngine::AudioEngine() {
    voices_.resize(kMaxVoices);
    retired_clips_.reserve(kRetiredClipsReserve);
    for (auto& spk : voice_speakers_) {
        spk.pcm_queue.init(kVoiceQueueCapacity);
    }
}

AudioEngine::~AudioEngine() {
    shutdown();
}

std::string AudioEngine::normalize_key(std::string_view key) {
    std::string out;
    out.reserve(key.size());
    for (char c : key) {
        if (c == '\\') c = '/';
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (out.starts_with("sound/")) {
        out.erase(0, 6);
    }
    return out;
}

bool AudioEngine::initialize(AudioBackendType backend) {
    shutdown();
    output_sample_rate_.store(kOutputSampleRate, std::memory_order_relaxed);
    register_builtin_clips();

    initialized_.store(true, std::memory_order_release);

    std::string chosen_name;
    if (backend != AudioBackendType::Null) {
        auto nat = std::make_unique<NativeBackend>();
        if (nat->start(this)) {
            std::scoped_lock block(backend_mutex_);
            native_ = std::move(nat);
            chosen_name = NativeBackend::name();
        } else {
            chosen_name = "Null (Audio device unavailable)";
        }
    } else {
        chosen_name = "Null";
    }

    {
        std::scoped_lock lock(mutex_);
        backend_name_ = chosen_name;
        reverb_dsp_.configure(
            room_type_.load(std::memory_order_relaxed),
            underwater_muffle_.load(std::memory_order_relaxed),
            output_sample_rate_.load(std::memory_order_relaxed)
        );
    }
    core::log_info("Audio", "AudioEngine initialized (" + chosen_name + ", " +
                                std::to_string(output_sample_rate_.load(std::memory_order_relaxed)) +
                                " Hz stereo 3D mixer)");
    return true;
}

void AudioEngine::shutdown() {
    initialized_.store(false, std::memory_order_release);
    {
        std::scoped_lock block(backend_mutex_);
        if (native_) {
            native_->stop();
            native_.reset();
        }
    }
    stop_all();
    stop_music();
    output_sample_rate_.store(kOutputSampleRate, std::memory_order_relaxed);
    std::vector<std::shared_ptr<const SoundClip>> to_free;
    {
        std::scoped_lock lock(mutex_);
        backend_name_ = "Null";
        reverb_dsp_.reset();
        if (!retired_clips_.empty()) {
            for (auto& c : retired_clips_) {
                to_free.push_back(std::move(c));
            }
            retired_clips_.clear();
        }
    }
}

void AudioEngine::register_builtin_clips() {
    register_clip("player/pl_step1.wav", synth_footstep(SurfaceMaterial::Concrete, 0), true);
    register_clip("player/pl_step2.wav", synth_footstep(SurfaceMaterial::Concrete, 1), true);
    register_clip("player/pl_metal1.wav", synth_footstep(SurfaceMaterial::Metal, 0), true);
    register_clip("player/pl_metal2.wav", synth_footstep(SurfaceMaterial::Metal, 1), true);
    register_clip("player/pl_grate1.wav", synth_footstep(SurfaceMaterial::Grate, 0), true);
    register_clip("player/pl_wade1.wav", synth_footstep(SurfaceMaterial::Water, 0), true);
    register_clip("player/pl_ladder1.wav", synth_footstep(SurfaceMaterial::Ladder, 0), true);
    register_clip("player/pl_jump1.wav", synth_jump(), true);
    register_clip("player/pl_land1.wav", synth_land(SurfaceMaterial::Concrete), true);
    register_clip("player/pl_splash1.wav", synth_water_splash(), true);
    register_clip("buttons/blip1.wav", synth_button_beep(), true);
    register_clip("doors/doormove1.wav", synth_door_slide(), true);
    register_clip("debris/beamstart7.wav", synth_teleport(), true);
    register_clip("ambience/labdrone1.wav", synth_ambient_hum(), true);
    register_clip("weapons/cbar_miss1.wav", synth_crowbar_swing(), true);
    register_clip("weapons/cbar_hit1.wav", synth_crowbar_hit(), true);
    register_clip("weapons/pl_gun3.wav", synth_gunshot(0.85f, 0.24f, 11), true);
    register_clip("weapons/357_shot1.wav", synth_gunshot(1.35f, 0.42f, 23), true);
    register_clip("weapons/sbarrel1.wav", synth_gunshot(1.55f, 0.48f, 37), true);
    register_clip("weapons/hks1.wav", synth_gunshot(0.75f, 0.20f, 51), true);
    register_clip("weapons/reload1.wav", synth_reload_click(), true);
    register_clip("items/smallmedkit1.wav", synth_pickup_chime(true), true);
    register_clip("items/gunpickup2.wav", synth_pickup_chime(false), true);
    register_clip("items/suitchargeok1.wav", synth_pickup_chime(true), true);
    register_clip("debris/bustcrate1.wav", synth_breakable_shatter(false), true);
    register_clip("debris/bustglass1.wav", synth_breakable_shatter(true), true);
    register_clip("player/pl_pain2.wav", synth_player_pain(), true);
}

void AudioEngine::register_clip(std::string key, SoundClip clip, bool is_builtin) {
    if (!clip.valid()) return;
    std::string norm = normalize_key(key);
    auto shared_clip = std::make_shared<const SoundClip>(std::move(clip));
    std::vector<std::shared_ptr<const SoundClip>> to_free;
    {
        std::scoped_lock lock(mutex_);
        if (!retired_clips_.empty()) {
            to_free.swap(retired_clips_);
            retired_clips_.reserve(kRetiredClipsReserve);
        }
        auto it = clips_.find(norm);
        if (it != clips_.end()) {
            if (it->second.clip) {
                to_free.push_back(std::move(it->second.clip));
            }
            it->second.clip = std::move(shared_clip);
            it->second.is_builtin = is_builtin;
        } else {
            clips_.emplace(std::move(norm), ClipEntry{std::move(shared_clip), is_builtin});
        }
    }
}

bool AudioEngine::load_wav_bytes(std::string key, std::span<const u8> wav_bytes) {
    auto res = decode_audio_bytes(wav_bytes);
    if (!res) {
        return false;
    }
    register_clip(std::move(key), std::move(res).value(), false);
    return true;
}

bool AudioEngine::load_audio_bytes(std::string key, std::span<const u8> audio_bytes) {
    auto res = decode_audio_bytes(audio_bytes);
    if (!res) {
        return false;
    }
    register_clip(std::move(key), std::move(res).value(), false);
    return true;
}

void AudioEngine::clear_external_clips() {
    std::vector<std::shared_ptr<const SoundClip>> to_free;
    {
        std::scoped_lock lock(mutex_);
        if (!retired_clips_.empty()) {
            to_free.swap(retired_clips_);
            retired_clips_.reserve(kRetiredClipsReserve);
        }
        for (auto it = clips_.begin(); it != clips_.end();) {
            if (!it->second.is_builtin) {
                if (it->second.clip) {
                    to_free.push_back(std::move(it->second.clip));
                }
                it = clips_.erase(it);
            } else {
                ++it;
            }
        }
    }
}

bool AudioEngine::has_clip(std::string_view key) const {
    std::scoped_lock lock(mutex_);
    return clips_.find(normalize_key(key)) != clips_.end();
}

bool AudioEngine::clip_repeats(std::string_view key) const {
    std::scoped_lock lock(mutex_);
    const auto it = clips_.find(normalize_key(key));
    return it != clips_.end() && it->second.clip && it->second.clip->looping;
}

f32 AudioEngine::clip_duration_seconds(std::string_view key) const {
    std::scoped_lock lock(mutex_);
    const auto it = clips_.find(normalize_key(key));
    if (it == clips_.end() || !it->second.clip || it->second.clip->sample_rate == 0u) {
        return 0.0f;
    }
    return static_cast<f32>(it->second.clip->frame_count()) / static_cast<f32>(it->second.clip->sample_rate);
}

void AudioEngine::set_master_volume(f32 volume) noexcept {
    const f32 safe = std::isfinite(volume) ? std::clamp(volume, 0.0f, 1.5f) : 0.0f;
    master_volume_.store(safe, std::memory_order_relaxed);
}

void AudioEngine::set_voice_scale(f32 scale) noexcept {
    const f32 safe = std::isfinite(scale) ? std::clamp(scale, 0.0f, 2.0f) : 0.0f;
    voice_scale_.store(safe, std::memory_order_relaxed);
}

void AudioEngine::set_room_type(u8 room_type) noexcept {
    const u8 clamped = (room_type <= kMaxRoomType) ? room_type : 0u;
    room_type_.store(clamped, std::memory_order_relaxed);
}

void AudioEngine::set_music_volume(f32 volume) noexcept {
    const f32 safe = std::isfinite(volume) ? std::clamp(volume, 0.0f, 1.5f) : 0.0f;
    music_volume_.store(safe, std::memory_order_relaxed);
}

bool AudioEngine::play_music_bytes(std::span<const u8> audio_bytes, bool loop) {
    auto res = decode_audio_bytes(audio_bytes);
    if (!res) {
        return false;
    }
    auto shared_clip = std::make_shared<const SoundClip>(std::move(res).value());
    std::shared_ptr<const SoundClip> old_clip;
    {
        std::scoped_lock lock(mutex_);
        old_clip = std::move(music_.clip);
        music_.clip = std::move(shared_clip);
        music_.cursor = 0.0;
        music_.loop = loop;
        music_.active = true;
    }
    music_paused_.store(false, std::memory_order_relaxed);
    return true;
}

bool AudioEngine::play_music_clip(std::string_view key, bool loop) {
    std::shared_ptr<const SoundClip> old_clip;
    {
        std::scoped_lock lock(mutex_);
        const auto it = clips_.find(normalize_key(key));
        if (it == clips_.end() || !it->second.clip) {
            return false;
        }
        old_clip = std::move(music_.clip);
        music_.clip = it->second.clip;
        music_.cursor = 0.0;
        music_.loop = loop;
        music_.active = true;
    }
    music_paused_.store(false, std::memory_order_relaxed);
    return true;
}

void AudioEngine::stop_music() {
    std::shared_ptr<const SoundClip> old_clip;
    {
        std::scoped_lock lock(mutex_);
        music_.active = false;
        music_.cursor = 0.0;
        old_clip = std::move(music_.clip);
    }
    music_paused_.store(false, std::memory_order_relaxed);
}

bool AudioEngine::is_music_playing() const {
    std::scoped_lock lock(mutex_);
    return music_.active && music_.clip != nullptr;
}

void AudioEngine::maybe_reopen_backend() {
    if (!initialized_.load(std::memory_order_acquire)) return;
    std::scoped_lock block(backend_mutex_);
    if (native_) {
        (void)native_->reopen_if_needed(this);
    }
}

void AudioEngine::update_listener(Vec3 pos_yup, f32 yaw_rad, f32 /*pitch_rad*/) {
    maybe_reopen_backend();
    std::scoped_lock lock(mutex_);
    if (std::isfinite(pos_yup.x) && std::isfinite(pos_yup.y) && std::isfinite(pos_yup.z)) {
        listener_pos_ = pos_yup;
    }
    if (std::isfinite(yaw_rad)) {
        listener_right_ = {std::cos(yaw_rad), 0.0f, std::sin(yaw_rad)};
    }
}

u32 AudioEngine::play(const SoundPlayDesc& desc) {
    maybe_reopen_backend();
    std::vector<std::shared_ptr<const SoundClip>> to_free;
    std::scoped_lock lock(mutex_);
    if (!retired_clips_.empty()) {
        for (auto& c : retired_clips_) {
            to_free.push_back(std::move(c));
        }
        retired_clips_.clear();
    }

    const std::string key = normalize_key(desc.clip_name);

    auto matches_entity_channel = [&](const Voice& v) -> bool {
        if (!v.active) return false;
        if (desc.entity_id != 0 && desc.channel != kChanAuto) {
            if (v.entity_id != desc.entity_id || v.channel != desc.channel) return false;
            if (desc.channel == kChanStatic && !key.empty() && v.clip_key != key) return false;
            return true;
        }
        if (desc.entity_id != 0 && desc.channel == kChanAuto) {
            return v.entity_id == desc.entity_id && (key.empty() || v.clip_key == key);
        }
        return !key.empty() && v.clip_key == key;
    };

    // 1. Handle SND_STOP flag
    if ((desc.flags & kSndStop) != 0u) {
        for (auto& v : voices_) {
            if (matches_entity_channel(v)) {
                v.active = false;
                if (v.clip) to_free.push_back(std::move(v.clip));
            }
        }
        return 0u;
    }

    // 2. Handle SND_CHANGE_VOL / SND_CHANGE_PITCH in-place update without restarting playback cursor
    if ((desc.flags & (kSndChangeVol | kSndChangePitch)) != 0u) {
        for (auto& v : voices_) {
            if (matches_entity_channel(v)) {
                if ((desc.flags & kSndChangeVol) != 0u && std::isfinite(desc.volume)) {
                    v.volume = std::clamp(desc.volume, 0.0f, 2.0f);
                }
                if ((desc.flags & kSndChangePitch) != 0u && std::isfinite(desc.pitch)) {
                    v.pitch = std::clamp(desc.pitch, 0.25f, 4.0f);
                }
                if (desc.spatial && std::isfinite(desc.position_yup.x) &&
                    std::isfinite(desc.position_yup.y) && std::isfinite(desc.position_yup.z)) {
                    v.position_yup = desc.position_yup;
                }
                return v.handle;
            }
        }
        // GoldSrc S_StartDynamicSound: if SND_CHANGE_* finds no active voice, do not start a fresh sound
        return 0u;
    }

    auto it = clips_.find(key);
    if (it == clips_.end() || !it->second.clip) {
        return 0u;
    }

    auto estimate_gain = [this](const Voice& v) -> f32 {
        if (!v.spatial) return v.volume;
        const Vec3 delta{
            v.position_yup.x - listener_pos_.x,
            v.position_yup.y - listener_pos_.y,
            v.position_yup.z - listener_pos_.z
        };
        const f32 dist = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
        if (!std::isfinite(dist) || dist >= v.max_distance) return 0.0f;
        if (dist <= v.min_distance) return v.volume;
        const f32 t = (dist - v.min_distance) / (v.max_distance - v.min_distance);
        const f32 atten = std::clamp(1.0f - t, 0.0f, 1.0f);
        return v.volume * atten * atten;
    };

    // 3. Authentic GoldSrc entity-channel replacement: non-AUTO, non-STATIC channels on a given
    // entity replace any active sound on that (entity_id, channel) pair immediately!
    Voice* slot = nullptr;
    if (desc.entity_id != 0 && desc.channel != kChanAuto && desc.channel != kChanStatic) {
        for (auto& v : voices_) {
            if (v.active && v.entity_id == desc.entity_id && v.channel == desc.channel) {
                slot = &v;
                break;
            }
        }
    }

    if (!slot) {
        for (auto& v : voices_) {
            if (!v.active) {
                slot = &v;
                break;
            }
        }
    }
    if (!slot) {
        f32 min_gain = std::numeric_limits<f32>::max();
        for (auto& v : voices_) {
            if (v.loop) {
                const f32 eff = estimate_gain(v);
                if (eff <= 1e-4f && eff < min_gain) {
                    min_gain = eff;
                    slot = &v;
                }
            }
        }
    }
    if (!slot) {
        f32 min_gain = std::numeric_limits<f32>::max();
        for (auto& v : voices_) {
            if (!v.loop) {
                const f32 eff = estimate_gain(v);
                if (eff < min_gain) {
                    min_gain = eff;
                    slot = &v;
                }
            }
        }
    }
    if (!slot) {
        f32 min_gain = std::numeric_limits<f32>::max();
        for (auto& v : voices_) {
            const f32 eff = estimate_gain(v);
            if (eff < min_gain) {
                min_gain = eff;
                slot = &v;
            }
        }
    }
    if (!slot) {
        slot = &voices_[0];
    }

    const u32 handle = next_handle_++;
    if (next_handle_ == 0u) next_handle_ = 1u;

    if (slot->clip) {
        to_free.push_back(std::move(slot->clip));
    }

    const std::size_t total_frames = it->second.clip->frame_count();
    const f32 s_frac = std::isfinite(desc.start_fraction) ? std::clamp(desc.start_fraction, 0.0f, 0.99f) : 0.0f;
    const f32 e_frac = std::isfinite(desc.end_fraction) ? std::clamp(desc.end_fraction, s_frac + 0.01f, 1.0f) : 1.0f;
    const std::size_t start_frame = std::min<std::size_t>(
        total_frames > 0u ? total_frames - 1u : 0u,
        static_cast<std::size_t>(std::floor(static_cast<f64>(total_frames) * static_cast<f64>(s_frac)))
    );
    const std::size_t end_frame = std::clamp<std::size_t>(
        static_cast<std::size_t>(std::ceil(static_cast<f64>(total_frames) * static_cast<f64>(e_frac))),
        start_frame + 1u,
        std::max<std::size_t>(1u, total_frames)
    );

    slot->active = true;
    slot->handle = handle;
    slot->entity_id = desc.entity_id;
    slot->channel = desc.channel;
    slot->clip_key = key;
    slot->clip = it->second.clip;
    slot->cursor = static_cast<f64>(start_frame);
    slot->end_frame = end_frame;
    slot->volume = std::isfinite(desc.volume) ? std::clamp(desc.volume, 0.0f, 2.0f) : 0.0f;
    slot->pitch = std::isfinite(desc.pitch) ? std::clamp(desc.pitch, 0.25f, 4.0f) : 1.0f;
    slot->spatial = desc.spatial;
    slot->loop = desc.loop;
    slot->position_yup = {
        std::isfinite(desc.position_yup.x) ? desc.position_yup.x : 0.0f,
        std::isfinite(desc.position_yup.y) ? desc.position_yup.y : 0.0f,
        std::isfinite(desc.position_yup.z) ? desc.position_yup.z : 0.0f
    };
    slot->min_distance = std::isfinite(desc.min_distance) ? std::max(1.0f, desc.min_distance) : 72.0f;
    slot->max_distance = std::isfinite(desc.max_distance)
                             ? std::max(slot->min_distance + 1.0f, desc.max_distance)
                             : std::max(slot->min_distance + 1.0f, 1100.0f);

    return handle;
}

void AudioEngine::set_voice_pitch(u32 handle, f32 pitch) {
    if (handle == 0u) return;
    const f32 safe_pitch = std::isfinite(pitch) ? std::clamp(pitch, 0.25f, 4.0f) : 1.0f;
    std::scoped_lock lock(mutex_);
    for (auto& v : voices_) {
        if (v.active && v.handle == handle) {
            v.pitch = safe_pitch;
            break;
        }
    }
}

void AudioEngine::set_voice_volume(u32 handle, f32 volume) {
    if (handle == 0u) return;
    const f32 safe_vol = std::isfinite(volume) ? std::clamp(volume, 0.0f, 2.0f) : 0.0f;
    std::scoped_lock lock(mutex_);
    for (auto& v : voices_) {
        if (v.active && v.handle == handle) {
            v.volume = safe_vol;
            break;
        }
    }
}

void AudioEngine::stop_entity_channel(i32 entity_id, u8 channel) {
    if (entity_id == 0) return;
    std::vector<std::shared_ptr<const SoundClip>> to_free;
    std::scoped_lock lock(mutex_);
    for (auto& v : voices_) {
        if (v.active && v.entity_id == entity_id && (channel == kChanAuto || v.channel == channel)) {
            v.active = false;
            if (v.clip) to_free.push_back(std::move(v.clip));
        }
    }
}

bool AudioEngine::is_voice_active(u32 handle) const {
    if (handle == 0u) return false;
    std::scoped_lock lock(mutex_);
    for (const auto& v : voices_) {
        if (v.active && v.handle == handle) {
            return true;
        }
    }
    return false;
}

void AudioEngine::stop_voice(u32 handle) {
    if (handle == 0) return;
    std::vector<std::shared_ptr<const SoundClip>> to_free;
    std::scoped_lock lock(mutex_);
    if (!retired_clips_.empty()) {
        for (auto& c : retired_clips_) {
            to_free.push_back(std::move(c));
        }
        retired_clips_.clear();
    }
    for (auto& v : voices_) {
        if (v.active && v.handle == handle) {
            v.active = false;
            if (v.clip) {
                to_free.push_back(std::move(v.clip));
            }
        }
    }
}

void AudioEngine::stop_all() {
    std::vector<std::shared_ptr<const SoundClip>> to_free;
    std::scoped_lock lock(mutex_);
    if (!retired_clips_.empty()) {
        for (auto& c : retired_clips_) {
            to_free.push_back(std::move(c));
        }
        retired_clips_.clear();
    }
    for (auto& v : voices_) {
        v.active = false;
        if (v.clip) {
            to_free.push_back(std::move(v.clip));
        }
    }
    for (auto& spk : voice_speakers_) {
        spk.pcm_queue.clear();
        spk.resample_phase = 0.0;
        spk.last_sample = 0.0f;
        spk.has_last_sample = false;
    }
}

void AudioEngine::push_voice_pcm(std::span<const i16> mono_pcm, u32 sample_rate, f32 volume) {
    push_voice_pcm(mono_pcm.data(), mono_pcm.size(), sample_rate, 0u, volume);
}

void AudioEngine::push_voice_pcm(const i16* samples, std::size_t count, u32 sample_rate, u8 speaker_slot, f32 volume) {
    if (!samples || count == 0u) return;
    maybe_reopen_backend();

    const u32 src_rate = std::clamp(sample_rate, 8000u, 192000u);
    const u32 raw_out = output_sample_rate_.load(std::memory_order_relaxed);
    const u32 dst_rate = (raw_out >= 8000u && raw_out <= 192000u) ? raw_out : kOutputSampleRate;
    const f32 safe_vol = std::isfinite(volume) ? std::clamp(volume, 0.0f, 2.0f) : 0.0f;
    constexpr f32 kInvI16 = 1.0f / 32768.0f;

    const f64 step = static_cast<f64>(src_rate) / static_cast<f64>(dst_rate);
    const std::size_t max_queued = static_cast<std::size_t>(dst_rate / 2u);

    std::scoped_lock lock(mutex_);
    auto& spk = voice_speakers_[static_cast<std::size_t>(speaker_slot) % kMaxVoiceSpeakers];

    const f32 prev_sample = spk.has_last_sample ? spk.last_sample : (static_cast<f32>(samples[0]) * kInvI16);
    f64 pos = (spk.has_last_sample && std::isfinite(spk.resample_phase) && spk.resample_phase >= 0.0)
                  ? spk.resample_phase
                  : 0.0;
    const f64 limit = static_cast<f64>(count);

    auto virtual_sample = [samples, prev_sample](std::size_t vidx) -> f32 {
        return (vidx == 0u) ? prev_sample : (static_cast<f32>(samples[vidx - 1u]) * kInvI16);
    };

    while (pos < limit) {
        const std::size_t idx0 = static_cast<std::size_t>(pos);
        const std::size_t idx1 = (idx0 + 1u <= count) ? (idx0 + 1u) : count;
        const f32 frac = static_cast<f32>(pos - static_cast<f64>(idx0));
        const f32 s0 = virtual_sample(idx0);
        const f32 s1 = virtual_sample(idx1);
        spk.pcm_queue.push_overwrite((s0 + (s1 - s0) * frac) * safe_vol);
        pos += step;
    }

    spk.resample_phase = pos - limit;
    spk.last_sample = static_cast<f32>(samples[count - 1u]) * kInvI16;
    spk.has_last_sample = true;

    if (spk.pcm_queue.size() > max_queued) {
        spk.pcm_queue.drop_front(spk.pcm_queue.size() - max_queued);
    }
}

u32 AudioEngine::active_voice_count() const {
    std::scoped_lock lock(mutex_);
    u32 count = 0;
    for (const auto& v : voices_) {
        if (v.active) ++count;
    }
    return count;
}

void AudioEngine::mix_stereo_f32(f32* out_interleaved, std::size_t frame_count) {
    if (!out_interleaved || frame_count == 0) return;
    std::memset(out_interleaved, 0, frame_count * 2u * sizeof(f32));

    const f32 master = muted_.load(std::memory_order_relaxed) ? 0.0f : master_volume_.load(std::memory_order_relaxed);
    const bool silent = (!std::isfinite(master) || master <= 1e-4f);
    const u32 raw_rate = output_sample_rate_.load(std::memory_order_relaxed);
    const u32 safe_rate = (raw_rate >= 8000u && raw_rate <= 192000u) ? raw_rate : kOutputSampleRate;
    const f64 mix_rate = static_cast<f64>(safe_rate);

    std::scoped_lock lock(mutex_);

    auto retire_voice = [this](Voice& v) {
        v.active = false;
        if (v.clip && retired_clips_.size() < retired_clips_.capacity()) {
            retired_clips_.push_back(std::move(v.clip));
        }
    };

    auto advance_voice_silent = [&](Voice& v) {
        const std::size_t total_frames = (v.end_frame > 0u && v.end_frame <= v.clip->frame_count())
                                             ? v.end_frame
                                             : v.clip->frame_count();
        const std::size_t safe_loop_start =
            (static_cast<std::size_t>(v.clip->loop_start_sample) < total_frames)
                ? static_cast<std::size_t>(v.clip->loop_start_sample)
                : 0u;
        const f64 step = (static_cast<f64>(v.clip->sample_rate) * static_cast<f64>(v.pitch)) / mix_rate;
        v.cursor += step * static_cast<f64>(frame_count);
        if (!(v.cursor >= 0.0) || v.cursor >= static_cast<f64>(total_frames)) {
            if (v.loop) {
                const f64 loop_start = static_cast<f64>(safe_loop_start);
                const f64 loop_len = std::max(1.0, static_cast<f64>(total_frames) - loop_start);
                if (!(v.cursor >= loop_start) || !std::isfinite(v.cursor)) {
                    v.cursor = loop_start;
                } else {
                    v.cursor = loop_start + std::fmod(v.cursor - loop_start, loop_len);
                }
                if (!(v.cursor >= 0.0) || v.cursor >= static_cast<f64>(total_frames)) {
                    v.cursor = loop_start;
                }
            } else {
                retire_voice(v);
            }
        }
    };

    if (silent) {
        for (auto& v : voices_) {
            if (!v.active || !v.clip || !v.clip->valid()) continue;
            advance_voice_silent(v);
        }
        for (auto& spk : voice_speakers_) {
            const std::size_t drain = std::min(frame_count, spk.pcm_queue.size());
            if (drain > 0u) spk.pcm_queue.drop_front(drain);
        }
        return;
    }

    for (auto& v : voices_) {
        if (!v.active || !v.clip || !v.clip->valid()) continue;

        f32 gain_l = v.volume * master;
        f32 gain_r = v.volume * master;

        if (v.spatial) {
            const Vec3 delta{
                v.position_yup.x - listener_pos_.x,
                v.position_yup.y - listener_pos_.y,
                v.position_yup.z - listener_pos_.z
            };
            const f32 dist = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
            if (!std::isfinite(dist) || dist >= v.max_distance) {
                advance_voice_silent(v);
                continue;
            }

            f32 atten = 1.0f;
            if (dist > v.min_distance) {
                const f32 t = (dist - v.min_distance) / (v.max_distance - v.min_distance);
                atten = std::clamp(1.0f - t, 0.0f, 1.0f);
                atten *= atten;
            }

            f32 pan = 0.0f;
            if (dist > 1.0f) {
                const Vec3 dir{delta.x / dist, delta.y / dist, delta.z / dist};
                pan = std::clamp(math::dot(dir, listener_right_), -1.0f, 1.0f);
            }

            const f32 angle = (pan * 0.5f + 0.5f) * (math::kPi * 0.5f);
            gain_l = v.volume * master * atten * std::cos(angle) * 1.4142135f;
            gain_r = v.volume * master * atten * std::sin(angle) * 1.4142135f;
        }

        const SoundClip& clip = *v.clip;
        const std::size_t total_frames = (v.end_frame > 0u && v.end_frame <= clip.frame_count())
                                             ? v.end_frame
                                             : clip.frame_count();
        const u32 ch = clip.channels;
        const f64 step = (static_cast<f64>(clip.sample_rate) * static_cast<f64>(v.pitch)) / mix_rate;
        const std::size_t safe_loop_start =
            (static_cast<std::size_t>(clip.loop_start_sample) < total_frames)
                ? static_cast<std::size_t>(clip.loop_start_sample)
                : 0u;
        const f64 loop_start = static_cast<f64>(safe_loop_start);
        const f64 loop_len = std::max(1.0, static_cast<f64>(total_frames) - loop_start);

        for (std::size_t f = 0; f < frame_count; ++f) {
            if (!(v.cursor >= 0.0) || v.cursor >= static_cast<f64>(total_frames)) {
                if (v.loop) {
                    if (!(v.cursor >= loop_start) || !std::isfinite(v.cursor)) {
                        v.cursor = loop_start;
                    } else {
                        v.cursor = loop_start + std::fmod(v.cursor - loop_start, loop_len);
                    }
                    if (!(v.cursor >= 0.0) || v.cursor >= static_cast<f64>(total_frames)) {
                        v.cursor = loop_start;
                    }
                } else {
                    retire_voice(v);
                    break;
                }
            }

            std::size_t idx0 = static_cast<std::size_t>(v.cursor);
            if (idx0 >= total_frames) idx0 = safe_loop_start;
            const std::size_t idx1 = (idx0 + 1u < total_frames) ? (idx0 + 1u) : (v.loop ? safe_loop_start : idx0);
            const f32 frac = std::clamp(static_cast<f32>(v.cursor - static_cast<f64>(idx0)), 0.0f, 1.0f);

            constexpr f32 kInvI16 = 1.0f / 32768.0f;
            f32 sl = 0.0f;
            f32 sr = 0.0f;
            if (ch == 1u) {
                const f32 s0 = static_cast<f32>(clip.samples[idx0]) * kInvI16;
                const f32 s1 = static_cast<f32>(clip.samples[idx1]) * kInvI16;
                sl = sr = s0 + (s1 - s0) * frac;
            } else {
                const f32 l0 = static_cast<f32>(clip.samples[idx0 * 2u + 0u]) * kInvI16;
                const f32 r0 = static_cast<f32>(clip.samples[idx0 * 2u + 1u]) * kInvI16;
                const f32 l1 = static_cast<f32>(clip.samples[idx1 * 2u + 0u]) * kInvI16;
                const f32 r1 = static_cast<f32>(clip.samples[idx1 * 2u + 1u]) * kInvI16;
                sl = l0 + (l1 - l0) * frac;
                sr = r0 + (r1 - r0) * frac;
            }

            out_interleaved[f * 2u + 0u] += sl * gain_l;
            out_interleaved[f * 2u + 1u] += sr * gain_r;
            v.cursor += step;
        }
    }

    // Apply GoldSrc environmental room_type (0..28) reverb & underwater low-pass filter to world SFX
    reverb_dsp_.configure(
        room_type_.load(std::memory_order_relaxed),
        underwater_muffle_.load(std::memory_order_relaxed),
        safe_rate
    );
    reverb_dsp_.process_stereo(out_interleaved, frame_count);

    // Mix dedicated streaming Music / MP3 bus (unaffected by room reverb / underwater muffle)
    if (music_.active && music_.clip && music_.clip->valid() && !music_paused_.load(std::memory_order_relaxed)) {
        const f32 mvol = music_volume_.load(std::memory_order_relaxed);
        const f32 mgain = (std::isfinite(mvol) && mvol > 0.0f) ? (mvol * master) : 0.0f;
        const SoundClip& mclip = *music_.clip;
        const std::size_t total_frames = mclip.frame_count();
        const u32 ch = mclip.channels;
        const f64 step = static_cast<f64>(mclip.sample_rate) / mix_rate;
        constexpr f32 kInvI16 = 1.0f / 32768.0f;

        for (std::size_t f = 0; f < frame_count; ++f) {
            if (!(music_.cursor >= 0.0) || music_.cursor >= static_cast<f64>(total_frames)) {
                if (music_.loop) {
                    music_.cursor = std::fmod(std::max(0.0, music_.cursor), static_cast<f64>(std::max<std::size_t>(1u, total_frames)));
                } else {
                    music_.active = false;
                    if (retired_clips_.size() < retired_clips_.capacity()) {
                        retired_clips_.push_back(std::move(music_.clip));
                    }
                    break;
                }
            }
            const std::size_t idx0 = std::min<std::size_t>(static_cast<std::size_t>(music_.cursor), total_frames - 1u);
            const std::size_t idx1 = (idx0 + 1u < total_frames) ? (idx0 + 1u) : (music_.loop ? 0u : idx0);
            const f32 frac = std::clamp(static_cast<f32>(music_.cursor - static_cast<f64>(idx0)), 0.0f, 1.0f);
            if (mgain > 0.0f) {
                if (ch == 1u) {
                    const f32 s0 = static_cast<f32>(mclip.samples[idx0]) * kInvI16;
                    const f32 s1 = static_cast<f32>(mclip.samples[idx1]) * kInvI16;
                    const f32 s = (s0 + (s1 - s0) * frac) * mgain;
                    out_interleaved[f * 2u + 0u] += s;
                    out_interleaved[f * 2u + 1u] += s;
                } else {
                    const f32 l0 = static_cast<f32>(mclip.samples[idx0 * 2u + 0u]) * kInvI16;
                    const f32 r0 = static_cast<f32>(mclip.samples[idx0 * 2u + 1u]) * kInvI16;
                    const f32 l1 = static_cast<f32>(mclip.samples[idx1 * 2u + 0u]) * kInvI16;
                    const f32 r1 = static_cast<f32>(mclip.samples[idx1 * 2u + 1u]) * kInvI16;
                    out_interleaved[f * 2u + 0u] += (l0 + (l1 - l0) * frac) * mgain;
                    out_interleaved[f * 2u + 1u] += (r0 + (r1 - r0) * frac) * mgain;
                }
            }
            music_.cursor += step;
        }
    }

    // Mix all active streaming multiplayer voice speakers into both L/R channels
    {
        const f32 vscale = voice_scale_.load(std::memory_order_relaxed);
        const f32 voice_gain = (std::isfinite(vscale) && vscale > 0.0f) ? (vscale * master) : 0.0f;
        for (auto& spk : voice_speakers_) {
            if (spk.pcm_queue.empty()) continue;
            const std::size_t voice_frames = std::min(frame_count, spk.pcm_queue.size());
            for (std::size_t f = 0; f < voice_frames; ++f) {
                const f32 vs = spk.pcm_queue.pop_front();
                if (voice_gain > 0.0f) {
                    const f32 scaled = vs * voice_gain;
                    out_interleaved[f * 2u + 0u] += scaled;
                    out_interleaved[f * 2u + 1u] += scaled;
                }
            }
        }
    }

    // Soft-clip output to prevent harsh digital distortion when multiple loud voices overlap
    for (std::size_t i = 0; i < frame_count * 2u; ++i) {
        out_interleaved[i] = std::tanh(out_interleaved[i]);
    }
}

} // namespace gsr::audio
