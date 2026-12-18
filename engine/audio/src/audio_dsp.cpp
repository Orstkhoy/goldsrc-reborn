#include "gsr/audio/audio_dsp.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>

namespace gsr::audio {

namespace {

struct RoomPresetSpec {
    const char* name;
    f32 predelay_ms;
    f32 size_scale;
    f32 feedback;
    f32 damp;
    f32 wet;
    f32 dry;
    f32 mod_depth;
};

// 29 authentic GoldSrc `SXROOM_*` acoustic space profiles (`0..28`).
constexpr std::array<RoomPresetSpec, 29> kRoomPresets = {{
    {"Off",              0.0f,  1.00f, 0.00f, 0.30f, 0.00f, 1.00f, 0.00f}, // 0 Off
    {"Generic",          8.0f,  0.80f, 0.52f, 0.35f, 0.18f, 0.96f, 0.00f}, // 1 Generic
    {"Metal Small",      4.0f,  0.48f, 0.68f, 0.08f, 0.28f, 0.92f, 0.00f}, // 2 Metal Small
    {"Metal Medium",     7.0f,  0.72f, 0.75f, 0.10f, 0.33f, 0.90f, 0.00f}, // 3 Metal Medium
    {"Metal Large",     12.0f,  1.05f, 0.81f, 0.12f, 0.38f, 0.88f, 0.00f}, // 4 Metal Large
    {"Tunnel Small",    14.0f,  0.65f, 0.72f, 0.22f, 0.30f, 0.92f, 0.00f}, // 5 Tunnel Small
    {"Tunnel Medium",   22.0f,  0.95f, 0.78f, 0.24f, 0.35f, 0.90f, 0.00f}, // 6 Tunnel Medium
    {"Tunnel Large",    32.0f,  1.30f, 0.83f, 0.26f, 0.40f, 0.88f, 0.00f}, // 7 Tunnel Large
    {"Chamber Small",    6.0f,  0.60f, 0.64f, 0.38f, 0.24f, 0.94f, 0.00f}, // 8 Chamber Small
    {"Chamber Medium",  11.0f,  0.90f, 0.72f, 0.40f, 0.29f, 0.92f, 0.00f}, // 9 Chamber Medium
    {"Chamber Large",   18.0f,  1.25f, 0.79f, 0.42f, 0.35f, 0.90f, 0.00f}, // 10 Chamber Large
    {"Bright Small",     4.0f,  0.52f, 0.66f, 0.05f, 0.26f, 0.94f, 0.00f}, // 11 Bright Small
    {"Bright Medium",    8.0f,  0.82f, 0.74f, 0.06f, 0.31f, 0.92f, 0.00f}, // 12 Bright Medium
    {"Bright Large",    14.0f,  1.15f, 0.80f, 0.08f, 0.36f, 0.90f, 0.00f}, // 13 Bright Large
    {"Underwater 1",    10.0f,  0.85f, 0.76f, 0.72f, 0.42f, 0.78f, 0.02f}, // 14 Water 1
    {"Underwater 2",    16.0f,  1.10f, 0.81f, 0.76f, 0.48f, 0.74f, 0.03f}, // 15 Water 2
    {"Underwater 3",    24.0f,  1.35f, 0.85f, 0.80f, 0.54f, 0.70f, 0.04f}, // 16 Water 3
    {"Concrete Small",   6.0f,  0.58f, 0.62f, 0.32f, 0.22f, 0.94f, 0.00f}, // 17 Concrete Small
    {"Concrete Medium", 12.0f,  0.88f, 0.70f, 0.34f, 0.28f, 0.92f, 0.00f}, // 18 Concrete Medium
    {"Concrete Large",  20.0f,  1.22f, 0.77f, 0.36f, 0.34f, 0.90f, 0.00f}, // 19 Concrete Large
    {"Big 1",           26.0f,  1.45f, 0.84f, 0.30f, 0.38f, 0.88f, 0.00f}, // 20 Big 1
    {"Big 2",           38.0f,  1.75f, 0.87f, 0.32f, 0.43f, 0.86f, 0.00f}, // 21 Big 2
    {"Big 3",           52.0f,  2.10f, 0.90f, 0.34f, 0.48f, 0.84f, 0.00f}, // 22 Big 3
    {"Cavern Small",    28.0f,  1.50f, 0.85f, 0.46f, 0.40f, 0.88f, 0.00f}, // 23 Cavern Small
    {"Cavern Medium",   42.0f,  1.85f, 0.88f, 0.48f, 0.46f, 0.85f, 0.00f}, // 24 Cavern Medium
    {"Cavern Large",    58.0f,  2.25f, 0.91f, 0.50f, 0.52f, 0.82f, 0.00f}, // 25 Cavern Large
    {"Weirdo 1",        18.0f,  1.15f, 0.84f, 0.14f, 0.44f, 0.86f, 0.05f}, // 26 Weirdo 1
    {"Weirdo 2",        30.0f,  1.55f, 0.88f, 0.18f, 0.50f, 0.82f, 0.09f}, // 27 Weirdo 2
    {"Weirdo 3",        45.0f,  1.95f, 0.91f, 0.22f, 0.56f, 0.78f, 0.14f}, // 28 Weirdo 3
}};

// Freeverb-inspired mutually prime comb/allpass base delays at 44.1 kHz
constexpr std::array<u32, 4> kBaseCombFramesL = {1116u, 1188u, 1277u, 1356u};
constexpr std::array<u32, 4> kBaseCombFramesR = {1139u, 1211u, 1300u, 1379u};
constexpr std::array<u32, 2> kBaseAllpassL    = {556u, 441u};
constexpr std::array<u32, 2> kBaseAllpassR    = {579u, 464u};

} // namespace

std::string_view goldsrc_room_type_name(u8 room_type) noexcept {
    const u8 idx = (room_type <= kMaxRoomType) ? room_type : 0u;
    return kRoomPresets[idx].name;
}

void RoomReverbDsp::CombLine::resize_and_clear(std::size_t len) {
    buf.assign(std::max<std::size_t>(16u, len), 0.0f);
    idx = 0;
    filter_store = 0.0f;
}

void RoomReverbDsp::CombLine::clear() noexcept {
    std::fill(buf.begin(), buf.end(), 0.0f);
    idx = 0;
    filter_store = 0.0f;
}

f32 RoomReverbDsp::CombLine::process(f32 input, f32 feedback, f32 damp) noexcept {
    if (buf.empty()) return 0.0f;
    const f32 out = buf[idx];
    filter_store = out * (1.0f - damp) + filter_store * damp;
    // Flush denormals so idle reverb tails never stall FPU pipelines
    if (std::abs(filter_store) < 1e-20f) filter_store = 0.0f;
    buf[idx] = input + filter_store * feedback;
    if (++idx >= buf.size()) idx = 0;
    return out;
}

void RoomReverbDsp::AllpassLine::resize_and_clear(std::size_t len) {
    buf.assign(std::max<std::size_t>(16u, len), 0.0f);
    idx = 0;
}

void RoomReverbDsp::AllpassLine::clear() noexcept {
    std::fill(buf.begin(), buf.end(), 0.0f);
    idx = 0;
}

f32 RoomReverbDsp::AllpassLine::process(f32 input, f32 feedback) noexcept {
    if (buf.empty()) return input;
    const f32 bufout = buf[idx];
    f32 next = input + bufout * feedback;
    if (std::abs(next) < 1e-20f) next = 0.0f;
    buf[idx] = next;
    if (++idx >= buf.size()) idx = 0;
    return bufout - input;
}

RoomReverbDsp::RoomReverbDsp() {
    configure(0u, false, 44100u);
}

void RoomReverbDsp::reset() noexcept {
    std::fill(predelay_l_.begin(), predelay_l_.end(), 0.0f);
    std::fill(predelay_r_.begin(), predelay_r_.end(), 0.0f);
    predelay_idx_ = 0;
    for (auto& c : combs_l_) c.clear();
    for (auto& c : combs_r_) c.clear();
    for (auto& a : allpass_l_) a.clear();
    for (auto& a : allpass_r_) a.clear();
    lpf_l1_ = lpf_l2_ = lpf_r1_ = lpf_r2_ = 0.0f;
    mod_phase_ = 0.0f;
}

void RoomReverbDsp::configure(u8 room_type, bool underwater_muffle, u32 sample_rate) {
    const u8 clamped_room = (room_type <= kMaxRoomType) ? room_type : 0u;
    const u32 safe_rate = std::clamp(sample_rate, 8000u, 192000u);
    if (clamped_room == room_type_ && underwater_muffle == underwater_muffle_ &&
        safe_rate == sample_rate_ && !combs_l_[0].buf.empty()) {
        return;
    }

    room_type_ = clamped_room;
    underwater_muffle_ = underwater_muffle;
    sample_rate_ = safe_rate;

    const auto& p = kRoomPresets[room_type_];
    const f32 rate_scale = static_cast<f32>(safe_rate) / 44100.0f;

    wet_gain_ = p.wet;
    dry_gain_ = p.dry;
    feedback_ = p.feedback;
    damp_ = p.damp;
    mod_depth_ = p.mod_depth;

    const std::size_t pre_frames = std::max<std::size_t>(
        1u, static_cast<std::size_t>(std::lround(p.predelay_ms * 0.001f * static_cast<f32>(safe_rate)))
    );
    predelay_l_.assign(pre_frames, 0.0f);
    predelay_r_.assign(pre_frames, 0.0f);
    predelay_idx_ = 0;

    for (std::size_t i = 0; i < 4u; ++i) {
        combs_l_[i].resize_and_clear(static_cast<std::size_t>(
            std::max(16.0f, static_cast<f32>(kBaseCombFramesL[i]) * rate_scale * p.size_scale)));
        combs_r_[i].resize_and_clear(static_cast<std::size_t>(
            std::max(16.0f, static_cast<f32>(kBaseCombFramesR[i]) * rate_scale * p.size_scale)));
    }
    for (std::size_t i = 0; i < 2u; ++i) {
        allpass_l_[i].resize_and_clear(static_cast<std::size_t>(
            std::max(16.0f, static_cast<f32>(kBaseAllpassL[i]) * rate_scale * std::sqrt(p.size_scale))));
        allpass_r_[i].resize_and_clear(static_cast<std::size_t>(
            std::max(16.0f, static_cast<f32>(kBaseAllpassR[i]) * rate_scale * std::sqrt(p.size_scale))));
    }

    // ~700 Hz 2-pole exponential low-pass cutoff coefficient
    const f32 rc = 1.0f / (2.0f * math::kPi * 700.0f);
    const f32 dt = 1.0f / static_cast<f32>(safe_rate);
    lpf_a_ = std::clamp(dt / (rc + dt), 0.02f, 0.65f);
    lpf_l1_ = lpf_l2_ = lpf_r1_ = lpf_r2_ = 0.0f;
}

void RoomReverbDsp::process_stereo(f32* interleaved_lr, std::size_t frame_count) noexcept {
    if (!interleaved_lr || frame_count == 0u) return;

    const bool apply_reverb = (room_type_ != kRoomOff && wet_gain_ > 1e-4f && !predelay_l_.empty());
    const bool apply_water_lpf = underwater_muffle_ ||
                                 (room_type_ >= kRoomWater1 && room_type_ <= kRoomWater3);
    if (!apply_reverb && !apply_water_lpf) {
        return;
    }

    const f32 mod_step = (2.0f * math::kPi * 1.35f) / static_cast<f32>(std::max(8000u, sample_rate_));

    for (std::size_t f = 0; f < frame_count; ++f) {
        f32 in_l = interleaved_lr[f * 2u + 0u];
        f32 in_r = interleaved_lr[f * 2u + 1u];

        if (apply_reverb) {
            const f32 pd_l = predelay_l_[predelay_idx_];
            const f32 pd_r = predelay_r_[predelay_idx_];
            predelay_l_[predelay_idx_] = in_l * 0.25f;
            predelay_r_[predelay_idx_] = in_r * 0.25f;
            if (++predelay_idx_ >= predelay_l_.size()) predelay_idx_ = 0;

            f32 fb = feedback_;
            if (mod_depth_ > 1e-4f) {
                mod_phase_ += mod_step;
                if (mod_phase_ > 2.0f * math::kPi) mod_phase_ -= 2.0f * math::kPi;
                fb = std::clamp(feedback_ + std::sin(mod_phase_) * mod_depth_ * 0.25f, 0.15f, 0.94f);
            }

            f32 sum_l = 0.0f;
            f32 sum_r = 0.0f;
            for (std::size_t i = 0; i < 4u; ++i) {
                sum_l += combs_l_[i].process(pd_l, fb, damp_);
                sum_r += combs_r_[i].process(pd_r, fb, damp_);
            }
            for (std::size_t i = 0; i < 2u; ++i) {
                sum_l = allpass_l_[i].process(sum_l, 0.5f);
                sum_r = allpass_r_[i].process(sum_r, 0.5f);
            }

            const f32 wet_l = sum_l * (1.0f - cross_stereo_) + sum_r * cross_stereo_;
            const f32 wet_r = sum_r * (1.0f - cross_stereo_) + sum_l * cross_stereo_;
            in_l = in_l * dry_gain_ + wet_l * wet_gain_;
            in_r = in_r * dry_gain_ + wet_r * wet_gain_;
        }

        if (apply_water_lpf) {
            lpf_l1_ += lpf_a_ * (in_l - lpf_l1_);
            lpf_l2_ += lpf_a_ * (lpf_l1_ - lpf_l2_);
            lpf_r1_ += lpf_a_ * (in_r - lpf_r1_);
            lpf_r2_ += lpf_a_ * (lpf_r1_ - lpf_r2_);
            if (std::abs(lpf_l2_) < 1e-20f) lpf_l1_ = lpf_l2_ = 0.0f;
            if (std::abs(lpf_r2_) < 1e-20f) lpf_r1_ = lpf_r2_ = 0.0f;
            in_l = lpf_l2_ * 1.12f;
            in_r = lpf_r2_ * 1.12f;
        }

        interleaved_lr[f * 2u + 0u] = in_l;
        interleaved_lr[f * 2u + 1u] = in_r;
    }
}

Result<SoundClip> decode_audio_bytes(std::span<const u8> bytes) {
    if (bytes.size() >= 12u &&
        bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == 'F' &&
        bytes[8] == 'W' && bytes[9] == 'A' && bytes[10] == 'V' && bytes[11] == 'E') {
        return decode_wav(bytes);
    }
    return decode_mp3(bytes);
}

} // namespace gsr::audio
