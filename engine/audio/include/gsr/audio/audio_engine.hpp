#pragma once

#include "gsr/audio/audio_dsp.hpp"
#include "gsr/audio/wav.hpp"
#include "gsr/core/types.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::audio {

enum class AudioBackendType {
    Auto,
    Native,
    Null
};

// Authentic GoldSrc entity sound channels (`CHAN_*`).
enum SoundChannel : u8 {
    kChanAuto   = 0,
    kChanWeapon = 1,
    kChanVoice  = 2,
    kChanItem   = 3,
    kChanBody   = 4,
    kChanStream = 5,
    kChanStatic = 6
};

// Authentic GoldSrc sound flags (`SND_*`).
enum SoundFlags : u32 {
    kSndNone        = 0u,
    kSndChangeVol   = (1u << 0),
    kSndChangePitch = (1u << 1),
    kSndStop        = (1u << 2),
    kSndSpawning    = (1u << 3)
};

struct SoundPlayDesc {
    std::string clip_name;
    Vec3 position_yup{};
    bool spatial = false;
    f32 volume = 1.0f;
    f32 pitch = 1.0f;
    f32 min_distance = 72.0f;
    f32 max_distance = 1100.0f;
    // Must be true to loop; embedded WAV 'cue ' loop_start_sample is honored only when loop == true
    // so one-shot playback of cue-marked WAVs (e.g. bot/weapon SFX) never leaks an infinite voice.
    bool loop = false;
    i32 entity_id = 0;
    u8 channel = kChanAuto;
    u32 flags = kSndNone;
    f32 start_fraction = 0.0f;
    f32 end_fraction = 1.0f;
};

using PlayDesc = SoundPlayDesc;

// Cross-platform low-latency 3D spatial audio mixer & output engine.
// Uses native AAudio on Android, WinMM waveOut on Windows, CoreAudio AudioQueue on macOS,
// dynamic ALSA on Linux, and an always-available headless Null mixer for deterministic CI.
class AudioEngine {
public:
    static constexpr u32 kOutputSampleRate = 44100;
    static constexpr u32 kMaxVoices = 32;
    static constexpr std::size_t kMaxVoiceSpeakers = 8;
    static constexpr std::size_t kRetiredClipsReserve = 256;
    static constexpr std::size_t kVoiceQueueCapacity = 96000; // 0.5s at 192 kHz

    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool initialize(AudioBackendType backend = AudioBackendType::Auto);
    void shutdown();

    void register_builtin_clips();
    void register_clip(std::string key, SoundClip clip, bool is_builtin = false);
    bool load_wav_bytes(std::string key, std::span<const u8> wav_bytes);
    bool load_audio_bytes(std::string key, std::span<const u8> audio_bytes);
    void clear_external_clips();
    [[nodiscard]] bool has_clip(std::string_view key) const;
    // Only a file with a mark for it repeats. The sounds of a map are not told apart in any other way.
    [[nodiscard]] bool clip_repeats(std::string_view key) const;
    [[nodiscard]] f32 clip_duration_seconds(std::string_view key) const;

    void set_master_volume(f32 volume) noexcept;
    [[nodiscard]] f32 master_volume() const noexcept { return master_volume_.load(std::memory_order_relaxed); }
    void set_muted(bool muted) noexcept { muted_.store(muted, std::memory_order_relaxed); }
    [[nodiscard]] bool is_muted() const noexcept { return muted_.load(std::memory_order_relaxed); }
    void set_voice_scale(f32 scale) noexcept;
    [[nodiscard]] f32 voice_scale() const noexcept { return voice_scale_.load(std::memory_order_relaxed); }

    // GoldSrc `room_type` (0..28) environmental DSP reverb & underwater low-pass filter
    void set_room_type(u8 room_type) noexcept;
    [[nodiscard]] u8 room_type() const noexcept { return room_type_.load(std::memory_order_relaxed); }
    void set_underwater_muffle(bool muffled) noexcept { underwater_muffle_.store(muffled, std::memory_order_relaxed); }
    [[nodiscard]] bool is_underwater_muffled() const noexcept { return underwater_muffle_.load(std::memory_order_relaxed); }

    // Dedicated Music / MP3 soundtrack bus (`MP3Volume`, `mp3` / `cd` commands)
    void set_music_volume(f32 volume) noexcept;
    [[nodiscard]] f32 music_volume() const noexcept { return music_volume_.load(std::memory_order_relaxed); }
    bool play_music_bytes(std::span<const u8> audio_bytes, bool loop = false);
    bool play_music_clip(std::string_view key, bool loop = false);
    void stop_music();
    void set_music_paused(bool paused) noexcept { music_paused_.store(paused, std::memory_order_relaxed); }
    [[nodiscard]] bool is_music_paused() const noexcept { return music_paused_.load(std::memory_order_relaxed); }
    [[nodiscard]] bool is_music_playing() const;

    void update_listener(Vec3 pos_yup, f32 yaw_rad, f32 pitch_rad);

    // Plays a registered clip (or stops/updates matching entity+channel when SND_* flags are set).
    u32 play(const SoundPlayDesc& desc);
    void set_voice_pitch(u32 handle, f32 pitch);
    void set_voice_volume(u32 handle, f32 volume);
    void stop_entity_channel(i32 entity_id, u8 channel);
    [[nodiscard]] bool is_voice_active(u32 handle) const;
    void stop_voice(u32 handle);
    void stop_all();
    [[nodiscard]] u32 active_voice_count() const;

    // Enqueues mono 16-bit PCM voice chat audio (resampled to mixer output rate, bounded to ~0.5s).
    void push_voice_pcm(std::span<const i16> mono_pcm, u32 sample_rate = 16000u, f32 volume = 1.0f);
    void push_voice_pcm(const i16* samples, std::size_t count, u32 sample_rate, u8 speaker_slot = 0u, f32 volume = 1.0f);

    // Thread-safe real-time stereo float32 mixer (interleaved L, R in [-1, 1]).
    // Called by native audio callbacks and directly testable in unit tests.
    void mix_stereo_f32(f32* out_interleaved, std::size_t frame_count);

    [[nodiscard]] std::string backend_name() const {
        std::scoped_lock lock(mutex_);
        return backend_name_;
    }
    [[nodiscard]] bool is_initialized() const noexcept { return initialized_.load(std::memory_order_acquire); }
    [[nodiscard]] u32 output_sample_rate() const noexcept { return output_sample_rate_.load(std::memory_order_relaxed); }

private:
    struct ClipEntry {
        std::shared_ptr<const SoundClip> clip;
        bool is_builtin = false;
    };

    struct Voice {
        bool active = false;
        u32 handle = 0;
        i32 entity_id = 0;
        u8 channel = kChanAuto;
        std::string clip_key;
        std::shared_ptr<const SoundClip> clip;
        f64 cursor = 0.0;
        std::size_t end_frame = 0;
        f32 volume = 1.0f;
        f32 pitch = 1.0f;
        bool spatial = false;
        bool loop = false;
        Vec3 position_yup{};
        f32 min_distance = 72.0f;
        f32 max_distance = 1100.0f;
    };

    struct MusicStream {
        bool active = false;
        bool loop = false;
        f64 cursor = 0.0;
        std::shared_ptr<const SoundClip> clip;
    };

    struct VoiceRingBuffer {
        std::vector<f32> data;
        std::size_t head = 0;
        std::size_t tail = 0;
        std::size_t count = 0;

        void init(std::size_t cap) {
            data.assign(cap, 0.0f);
            head = 0;
            tail = 0;
            count = 0;
        }
        void clear() noexcept {
            head = 0;
            tail = 0;
            count = 0;
        }
        [[nodiscard]] bool empty() const noexcept { return count == 0; }
        [[nodiscard]] std::size_t size() const noexcept { return count; }
        void push_overwrite(f32 sample) noexcept {
            if (data.empty()) return;
            if (count == data.size()) {
                head = (head + 1u) % data.size();
                --count;
            }
            data[tail] = sample;
            tail = (tail + 1u) % data.size();
            ++count;
        }
        f32 pop_front() noexcept {
            if (count == 0 || data.empty()) return 0.0f;
            const f32 v = data[head];
            head = (head + 1u) % data.size();
            --count;
            return v;
        }
        void drop_front(std::size_t n) noexcept {
            const std::size_t d = (n < count) ? n : count;
            if (d == 0 || data.empty()) return;
            head = (head + d) % data.size();
            count -= d;
        }
    };

    struct VoiceSpeakerStream {
        VoiceRingBuffer pcm_queue;
        f64 resample_phase = 0.0;
        f32 last_sample = 0.0f;
        bool has_last_sample = false;
    };

    struct NativeBackend;
    void maybe_reopen_backend();

    static std::string normalize_key(std::string_view key);

    std::atomic<bool> initialized_{false};
    std::atomic<u32> output_sample_rate_{kOutputSampleRate};
    std::string backend_name_ = "Null";
    std::atomic<f32> master_volume_{0.8f};
    std::atomic<bool> muted_{false};
    std::atomic<f32> voice_scale_{1.0f};
    std::atomic<u8> room_type_{0u};
    std::atomic<bool> underwater_muffle_{false};
    std::atomic<f32> music_volume_{0.8f};
    std::atomic<bool> music_paused_{false};

    mutable std::mutex mutex_;
    std::unordered_map<std::string, ClipEntry> clips_;
    std::vector<Voice> voices_;
    MusicStream music_;
    RoomReverbDsp reverb_dsp_;
    std::vector<std::shared_ptr<const SoundClip>> retired_clips_;
    u32 next_handle_ = 1;

    Vec3 listener_pos_{0.0f, 64.0f, 0.0f};
    Vec3 listener_right_{1.0f, 0.0f, 0.0f};

    std::array<VoiceSpeakerStream, kMaxVoiceSpeakers> voice_speakers_{};

    std::mutex backend_mutex_;
    std::unique_ptr<NativeBackend> native_;
};

} // namespace gsr::audio
