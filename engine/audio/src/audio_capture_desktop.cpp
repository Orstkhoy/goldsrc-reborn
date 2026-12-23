#include "gsr/audio/audio_capture.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#elif defined(__APPLE__)
#include <AudioToolbox/AudioToolbox.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <dlfcn.h>
#endif

namespace gsr::audio {

namespace {
constexpr std::size_t kCaptureChunkSamples = 320u; // 20 ms @ 16 kHz
constexpr std::size_t kMaxRingSamples = 16000u;    // 1.0 s bounded ring
} // namespace

#if defined(_WIN32)

struct AudioCaptureDevice::Impl {
    static constexpr std::size_t kNumBuffers = 6u;
    HWAVEIN hwi = nullptr;
    bool active = false;
    std::array<WAVEHDR, kNumBuffers> hdrs{};
    std::array<std::array<i16, kCaptureChunkSamples>, kNumBuffers> bufs{};

    bool start() {
        stop();
        WAVEFORMATEX wfx{};
        wfx.wFormatTag = WAVE_FORMAT_PCM;
        wfx.nChannels = 1;
        wfx.nSamplesPerSec = 16000;
        wfx.wBitsPerSample = 16;
        wfx.nBlockAlign = 2;
        wfx.nAvgBytesPerSec = 32000;

        if (::waveInOpen(&hwi, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR || hwi == nullptr) {
            hwi = nullptr;
            return false;
        }
        for (std::size_t i = 0; i < kNumBuffers; ++i) {
            std::memset(&hdrs[i], 0, sizeof(WAVEHDR));
            hdrs[i].lpData = reinterpret_cast<LPSTR>(bufs[i].data());
            hdrs[i].dwBufferLength = static_cast<DWORD>(kCaptureChunkSamples * sizeof(i16));
            if (::waveInPrepareHeader(hwi, &hdrs[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR ||
                ::waveInAddBuffer(hwi, &hdrs[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                stop();
                return false;
            }
        }
        if (::waveInStart(hwi) != MMSYSERR_NOERROR) {
            stop();
            return false;
        }
        active = true;
        return true;
    }

    void stop() {
        active = false;
        if (hwi != nullptr) {
            ::waveInStop(hwi);
            ::waveInReset(hwi);
            for (auto& h : hdrs) {
                if ((h.dwFlags & WHDR_PREPARED) != 0) {
                    ::waveInUnprepareHeader(hwi, &h, sizeof(WAVEHDR));
                }
                std::memset(&h, 0, sizeof(WAVEHDR));
            }
            ::waveInClose(hwi);
            hwi = nullptr;
        }
    }

    void drain(std::vector<i16>& out) {
        if (!active || hwi == nullptr) return;
        for (std::size_t i = 0; i < kNumBuffers; ++i) {
            auto& h = hdrs[i];
            if ((h.dwFlags & WHDR_DONE) != 0) {
                const std::size_t samples = std::min<std::size_t>(h.dwBytesRecorded / sizeof(i16), kCaptureChunkSamples);
                if (samples > 0u && out.size() + samples <= 4800u) {
                    out.insert(out.end(), bufs[i].begin(), bufs[i].begin() + static_cast<std::ptrdiff_t>(samples));
                }
                h.dwBytesRecorded = 0;
                h.dwFlags &= ~WHDR_DONE;
                (void)::waveInAddBuffer(hwi, &h, sizeof(WAVEHDR));
            }
        }
    }
};

#elif defined(__APPLE__)

struct AudioCaptureDevice::Impl {
    static constexpr std::size_t kNumBuffers = 4u;
    AudioQueueRef queue = nullptr;
    std::array<AudioQueueBufferRef, kNumBuffers> buffers{};
    bool active = false;
    std::mutex mu;
    std::vector<i16> ring;

    static void input_cb(
        void* user_data,
        AudioQueueRef q,
        AudioQueueBufferRef buf,
        const AudioTimeStamp*,
        UInt32 num_packets,
        const AudioStreamPacketDescription*
    ) {
        auto* self = static_cast<Impl*>(user_data);
        if (self != nullptr && buf != nullptr && buf->mAudioDataByteSize >= 2u) {
            const std::size_t count = (num_packets > 0u)
                ? static_cast<std::size_t>(num_packets)
                : static_cast<std::size_t>(buf->mAudioDataByteSize / sizeof(i16));
            const auto* ptr = static_cast<const i16*>(buf->mAudioData);
            std::scoped_lock lk(self->mu);
            if (self->ring.size() + count > kMaxRingSamples) {
                const std::size_t drop = (self->ring.size() + count) - kMaxRingSamples;
                if (drop < self->ring.size()) {
                    self->ring.erase(self->ring.begin(), self->ring.begin() + static_cast<std::ptrdiff_t>(drop));
                } else {
                    self->ring.clear();
                }
            }
            self->ring.insert(self->ring.end(), ptr, ptr + count);
        }
        if (self != nullptr && self->active && q != nullptr && buf != nullptr) {
            (void)AudioQueueEnqueueBuffer(q, buf, 0, nullptr);
        }
    }

    bool start() {
        stop();
        AudioStreamBasicDescription fmt{};
        fmt.mSampleRate = 16000.0;
        fmt.mFormatID = kAudioFormatLinearPCM;
        fmt.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
        fmt.mBytesPerPacket = 2;
        fmt.mFramesPerPacket = 1;
        fmt.mBytesPerFrame = 2;
        fmt.mChannelsPerFrame = 1;
        fmt.mBitsPerChannel = 16;

        if (AudioQueueNewInput(&fmt, &Impl::input_cb, this, nullptr, kCFRunLoopCommonModes, 0, &queue) != noErr ||
            queue == nullptr) {
            queue = nullptr;
            return false;
        }
        active = true;
        for (std::size_t i = 0; i < kNumBuffers; ++i) {
            if (AudioQueueAllocateBuffer(queue, static_cast<UInt32>(kCaptureChunkSamples * sizeof(i16)), &buffers[i]) != noErr ||
                AudioQueueEnqueueBuffer(queue, buffers[i], 0, nullptr) != noErr) {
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
        active = false;
        if (queue != nullptr) {
            (void)AudioQueueStop(queue, true);
            (void)AudioQueueDispose(queue, true);
            queue = nullptr;
        }
        buffers.fill(nullptr);
        std::scoped_lock lk(mu);
        ring.clear();
    }

    void drain(std::vector<i16>& out) {
        std::scoped_lock lk(mu);
        if (ring.empty()) return;
        const std::size_t take = std::min<std::size_t>(ring.size(), 4800u);
        out.insert(out.end(), ring.begin(), ring.begin() + static_cast<std::ptrdiff_t>(take));
        ring.erase(ring.begin(), ring.begin() + static_cast<std::ptrdiff_t>(take));
    }
};

#elif defined(__linux__) && !defined(__ANDROID__)

struct AudioCaptureDevice::Impl {
    using snd_pcm_t = void;
    using snd_pcm_sframes_t = long;
    using snd_pcm_uframes_t = unsigned long;

    using FnOpen      = int (*)(snd_pcm_t**, const char*, int, int);
    using FnClose     = int (*)(snd_pcm_t*);
    using FnSetParams = int (*)(snd_pcm_t*, int, int, unsigned int, unsigned int, int, unsigned int);
    using FnReadi     = snd_pcm_sframes_t (*)(snd_pcm_t*, void*, snd_pcm_uframes_t);
    using FnPrepare   = int (*)(snd_pcm_t*);
    using FnRecover   = int (*)(snd_pcm_t*, int, int);

    void* lib = nullptr;
    snd_pcm_t* pcm = nullptr;
    FnOpen fn_open = nullptr;
    FnClose fn_close = nullptr;
    FnSetParams fn_set_params = nullptr;
    FnReadi fn_readi = nullptr;
    FnPrepare fn_prepare = nullptr;
    FnRecover fn_recover = nullptr;
    bool active = false;

    bool ensure_loaded() {
        if (lib != nullptr) return true;
        lib = ::dlopen("libasound.so.2", RTLD_LAZY);
        if (lib == nullptr) return false;
        fn_open       = reinterpret_cast<FnOpen>(::dlsym(lib, "snd_pcm_open"));
        fn_close      = reinterpret_cast<FnClose>(::dlsym(lib, "snd_pcm_close"));
        fn_set_params = reinterpret_cast<FnSetParams>(::dlsym(lib, "snd_pcm_set_params"));
        fn_readi      = reinterpret_cast<FnReadi>(::dlsym(lib, "snd_pcm_readi"));
        fn_prepare    = reinterpret_cast<FnPrepare>(::dlsym(lib, "snd_pcm_prepare"));
        fn_recover    = reinterpret_cast<FnRecover>(::dlsym(lib, "snd_pcm_recover"));
        if (!fn_open || !fn_close || !fn_set_params || !fn_readi || !fn_prepare) {
            ::dlclose(lib);
            lib = nullptr;
            return false;
        }
        return true;
    }

    bool start() {
        stop();
        if (!ensure_loaded()) return false;
        // SND_PCM_STREAM_CAPTURE = 1, SND_PCM_NONBLOCK = 1
        if (fn_open(&pcm, "default", 1, 1) < 0 || pcm == nullptr) {
            pcm = nullptr;
            return false;
        }
        // SND_PCM_FORMAT_S16_LE = 2, SND_PCM_ACCESS_RW_INTERLEAVED = 3, 1 ch, 16000 Hz, soft_resample=1, 40ms latency
        if (fn_set_params(pcm, 2, 3, 1u, 16000u, 1, 40000u) < 0) {
            fn_close(pcm);
            pcm = nullptr;
            return false;
        }
        (void)fn_prepare(pcm);
        active = true;
        return true;
    }

    void stop() {
        active = false;
        if (pcm != nullptr && fn_close != nullptr) {
            fn_close(pcm);
            pcm = nullptr;
        }
    }

    ~Impl() {
        stop();
        if (lib != nullptr) {
            ::dlclose(lib);
            lib = nullptr;
        }
    }

    void drain(std::vector<i16>& out) {
        if (!active || pcm == nullptr || fn_readi == nullptr) return;
        std::array<i16, kCaptureChunkSamples> tmp{};
        for (int iter = 0; iter < 8 && out.size() + kCaptureChunkSamples <= 4800u; ++iter) {
            const snd_pcm_sframes_t got = fn_readi(pcm, tmp.data(), static_cast<snd_pcm_uframes_t>(tmp.size()));
            if (got > 0) {
                out.insert(out.end(), tmp.begin(), tmp.begin() + got);
            } else if (got == -11) { // -EAGAIN
                break;
            } else {
                if (fn_recover != nullptr && fn_recover(pcm, static_cast<int>(got), 1) >= 0) {
                    continue;
                }
                break;
            }
        }
    }
};

#else

struct AudioCaptureDevice::Impl {
    bool start() { return false; }
    void stop() {}
    bool active = false;
    void drain(std::vector<i16>&) {}
};

#endif

AudioCaptureDevice::AudioCaptureDevice() : impl_(std::make_unique<Impl>()) {}
AudioCaptureDevice::~AudioCaptureDevice() { stop(); }

bool AudioCaptureDevice::start() {
    return impl_ && impl_->start();
}

void AudioCaptureDevice::stop() {
    if (impl_) {
        impl_->stop();
    }
}

bool AudioCaptureDevice::is_capturing() const noexcept {
    return impl_ && impl_->active;
}

void AudioCaptureDevice::drain_pcm_16k(std::vector<i16>& out_samples) {
    if (impl_) {
        impl_->drain(out_samples);
    }
}

} // namespace gsr::audio
