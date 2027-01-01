#pragma once

#include "gsr/ai/personality.hpp"
#include "gsr/ai/world_view.hpp"
#include "gsr/core/types.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace gsr::ai {

struct ThreatMemory {
    i32 entity_id = -1;
    u8 team = 0;
    Vec3 last_known_pos_g{};
    Vec3 last_known_vel_g{};
    f32 last_seen_time_s = -100.0f;
    f32 first_seen_time_s = -100.0f;
    f32 visible_since_s = -100.0f; // Without a break
    f32 awareness = 0.0f;        // 0..1: >= 0.45 triggers orient turn, >= 1.0 + foveal unlocks fire
    bool visible_now = false;
    bool in_fovea = false;
    bool reaction_ready = false; // True once reaction_s elapsed after initial detection
    f32 threat_score = 0.0f;
};

struct HeardSound {
    Vec3 estimated_pos_g{};      // Jittered by distance/azimuth uncertainty
    f32 timestamp_s = -100.0f;
    f32 priority = 0.0f;
    SoundKind kind = SoundKind::FootstepRun;
    i32 source_entity_id = -1;
};

struct PerceptionConfig {
    f32 half_view_deg = 0.0f;            // 0 = by the difficulty. 180 and more = all around
    f32 vertical_fov_scale = 0.65f;      // Elliptical FOV ratio
    f32 fovea_half_angle_deg = 24.0f;    // Central sharp vision cone
    f32 min_vis_dist = 512.0f;
    f32 max_vis_dist = 3072.0f;
    f32 lkp_memory_s = 3.2f;
    f32 vel_extrap_beta = 1.1f;          // Damped velocity extrapolation decay (1/s)
    f32 max_extrap_s = 0.90f;
    f32 corner_preaim_offset = 18.0f;
    f32 target_switch_margin = 1.35f;    // Hysteresis multiplier
    f32 min_target_lock_s = 0.65f;
};

class PerceptionSystem {
public:
    static constexpr std::size_t kMaxThreats = 8;
    static constexpr std::size_t kMaxSounds = 8;

    void reset() noexcept;

    // Vision tick (~10 Hz staggered): evaluates 3-point LOS, elliptical FOV, lightmap, smoke, awareness.
    void update_vision(
        const IAIWorldView& world,
        const BotPersonality& personality,
        i32 self_entity_id,
        u8 self_team,
        bool is_ffa,
        Vec3 eye_pos_g,
        f32 eye_yaw_deg,
        f32 eye_pitch_deg,
        std::span<const BotTargetView> candidates,
        f32 dt_s,
        i32 bounty_target_id = -1,
        f32 coalition_truce_factor = 1.0f,
        const PerceptionConfig& cfg = {}
    );

    // Hearing bus ingestion: wall-attenuated radius + single-sampled azimuth/distance Gaussian jitter.
    void process_sound(
        const IAIWorldView& world,
        const BotPersonality& personality,
        i32 self_entity_id,
        u8 self_team,
        bool is_ffa,
        Vec3 self_pos_g,
        const SoundEvent& evt,
        u32& rng_state
    );

    // Injects a delayed squad radio / blackboard threat report.
    void ingest_shared_threat(i32 entity_id, u8 team, Vec3 pos_g, f32 timestamp_s, f32 awareness_boost = 0.50f);

    // Selects primary target with hysteresis (1.35x switch margin + 0.65s lock).
    [[nodiscard]] const ThreatMemory* select_primary_target(f32 now_s, const PerceptionConfig& cfg = {});

    // Returns true if self_pos_g is within radius of a recent non-visible enemy LKP (for stealth_walk).
    [[nodiscard]] bool is_near_lkp(
        Vec3 self_pos_g,
        f32 now_s,
        f32 radius = 512.0f,
        f32 max_age_s = 4.0f
    ) const noexcept;

    // Returns damped velocity-extrapolated LKP position for a threat.
    [[nodiscard]] static Vec3 extrapolate_lkp(
        const ThreatMemory& tm,
        f32 now_s,
        const PerceptionConfig& cfg = {}
    ) noexcept;

    // Computes smoke chord attenuation (returns < 0.12 for hard occlusion).
    [[nodiscard]] static f32 compute_smoke_attenuation(
        Vec3 start_g,
        Vec3 end_g,
        std::span<const SmokeVolume> smokes
    ) noexcept;

    // Computes wall-attenuated effective hearing radius: R_eff = R_0 * M_h * max(0, 1 - 0.28 * n_walls).
    [[nodiscard]] static f32 effective_hearing_radius(
        SoundKind kind,
        f32 base_radius,
        f32 hearing_multiplier,
        i32 wall_count
    ) noexcept;

    [[nodiscard]] std::span<const ThreatMemory> threats() const noexcept {
        return std::span<const ThreatMemory>(threats_.data(), threat_count_);
    }
    [[nodiscard]] const HeardSound* strongest_recent_sound(f32 now_s, f32 max_age_s = 3.0f) const noexcept;
    [[nodiscard]] i32 locked_target_id() const noexcept { return locked_target_id_; }

private:
    std::array<ThreatMemory, kMaxThreats> threats_{};
    std::size_t threat_count_ = 0;

    std::array<HeardSound, kMaxSounds> sounds_{};
    std::size_t sound_count_ = 0;

    i32 locked_target_id_ = -1;
    f32 lock_until_s_ = -100.0f;
};

} // namespace gsr::ai
