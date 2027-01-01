#pragma once

#include "gsr/ai/nav_graph.hpp"
#include "gsr/ai/personality.hpp"
#include "gsr/ai/world_view.hpp"
#include "gsr/core/types.hpp"

#include <array>
#include <cstdint>

namespace gsr::ai {

enum class LookPriority : u8 {
    PathForward = 0,
    CornerPreAim = 1,
    SoundInvestigate = 2,
    LastKnownThreat = 3,
    ActiveCombat = 4,
    UrgentDamage = 5
};

struct LookTarget {
    Vec3 point_g{};
    LookPriority priority = LookPriority::PathForward;
    f32 expire_time_s = 0.0f;
    bool valid = false;
};

// Priority-based LookArbiter: prevents staring at the next waypoint while moving.
class LookArbiter {
public:
    void reset() noexcept { active_ = {}; }
    void submit(Vec3 point_g, LookPriority prio, f32 expire_time_s) noexcept;
    [[nodiscard]] bool resolve(f32 now_s, Vec3& out_point_g, LookPriority& out_prio) noexcept;

private:
    LookTarget active_{};
};

enum class StuckStage : u8 {
    None = 0,
    FeelerStrafe = 1,
    DuckJump = 2,
    BackStep = 3,
    ReplanBlacklist = 4
};

struct StuckRecoveryState {
    StuckStage stage = StuckStage::None;
    Vec3 anchor_pos_g{};
    f32 window_elapsed_s = 0.0f;
    f32 stage_timer_s = 0.0f;
    f32 strafe_sign = 1.0f;
    bool request_replan = false;
};

struct LeadAimRequest {
    Vec3 shooter_eye_g{};
    Vec3 target_pos_g{};
    Vec3 target_vel_g{};
    f32 projectile_speed = 0.0f; // 0 = hitscan (no lead)
    f32 gravity = 0.0f;          // e.g., 800.0f for MP5 grenades
    f32 blast_radius = 0.0f;     // > 0 enables feet/splash bias + self-splash guard
    bool zoomed_hitscan = false; // Crossbow zoomed = instant hitscan
};

struct LeadAimResult {
    Vec3 aim_point_g{};
    f32 flight_time_s = 0.0f;
    bool self_splash_danger = false;
};

struct TacticalMoveContext {
    BotDifficulty difficulty = BotDifficulty::Normal;
    u16 edge_flags = NavEdgeFlags::kWalk;
    bool has_longjump = false;
    bool on_ground = true;
    bool open_rotation = false;
    bool near_lkp_flank = false;
    bool reloading = false;
    bool near_half_cover = false;
    f32 dist_to_obstacle = 999.0f;
    Vec3 velocity_g{};
    Vec3 move_dir_g{};
    f32 desired_yaw_deg = 0.0f;
    f32 dt_s = 0.016f;
};

class HumanMotor {
public:
    static constexpr std::size_t kLagBufferSize = 24;
    static constexpr f32 kLagSampleGapS = 0.015f; // So the ring holds 0.36 s, also at 240 frames per second

    void reset(f32 init_yaw_deg = 0.0f, f32 init_pitch_deg = 0.0f) noexcept;

    // Records target position into the tracking-lag ring buffer.
    void push_target_sample(Vec3 target_pos_g, f32 now_s, i32 target_id = -1) noexcept;

    // Samples lagged target position (human visual-motor latency 60-160 ms).
    [[nodiscard]] Vec3 sample_lagged_target(f32 now_s, f32 lag_s, Vec3 fallback_pos_g) const noexcept;

    // Steps critically-damped spring aim + OU micro-sway + delayed recoil compensation.
    void step_aim(
        const BotPersonality& personality,
        Vec3 eye_pos_g,
        Vec3 desired_look_g,
        f32 recoil_pitch_deg,
        f32 recoil_yaw_deg,
        f32 dt_s,
        u32& rng_state
    ) noexcept;

    // CS counter-strafe gate: true if horizontal speed is low enough for accurate rifle fire.
    [[nodiscard]] static bool counter_strafe_ready(Vec3 velocity_g, WeaponClass wclass) noexcept;

    // 2-iteration velocity-lead intercept solver + ballistic arc + mandatory self-splash guard.
    [[nodiscard]] static LeadAimResult compute_lead_aim(
        const LeadAimRequest& req,
        const IAIWorldView* world = nullptr,
        i32 self_entity_id = -1
    ) noexcept;

    // Executes GoldSrc long-jump module (IN_DUCK | IN_JUMP) for Hard/Expert bots with has_longjump.
    [[nodiscard]] bool execute_long_jump(
        BotDifficulty difficulty,
        bool has_longjump,
        bool on_ground,
        Vec3 velocity_g,
        Vec3 move_dir_g,
        MotorOutput& in_out_cmd
    ) noexcept;

    // Skill-gated GoldSrc air-strafe & bunnyhop assist on open rotations (Hard/Expert only).
    void air_strafe(
        BotDifficulty difficulty,
        bool on_ground,
        bool open_rotation,
        bool narrow_corridor,
        Vec3 velocity_g,
        f32 desired_yaw_deg,
        f32 dt_s,
        MotorOutput& in_out_cmd
    ) noexcept;

    // Applies kEdgeLongJump, kEdgeDoor (+use), kEdgeBreakable (attack), stealth_walk, crouch_cover & air_strafe.
    void apply_tactical_movement(
        const TacticalMoveContext& ctx,
        MotorOutput& in_out_cmd
    ) noexcept;

    // Tiered stuck-recovery watchdog (< 12-16u progress over 0.45s).
    void update_stuck_watchdog(
        Vec3 current_pos_g,
        bool wants_to_move,
        f32 dt_s,
        MotorOutput& in_out_cmd
    ) noexcept;

    // Computes teammate separation vector (suppressed to 0 in narrow corridors/vents).
    [[nodiscard]] static Vec3 compute_separation(
        Vec3 self_pos_g,
        std::span<const Vec3> teammate_positions_g,
        bool in_narrow_corridor,
        f32 min_dist = 44.0f
    ) noexcept;

    [[nodiscard]] f32 yaw_deg() const noexcept { return yaw_deg_; }
    [[nodiscard]] f32 pitch_deg() const noexcept { return pitch_deg_; }
    [[nodiscard]] f32 aim_error_deg() const noexcept { return last_aim_error_deg_; }
    [[nodiscard]] const StuckRecoveryState& stuck_state() const noexcept { return stuck_; }

private:
    struct TargetSample {
        Vec3 pos_g{};
        f32 time_s = -100.0f;
    };

    f32 yaw_deg_ = 0.0f;
    f32 pitch_deg_ = 0.0f;
    f32 yaw_vel_dps_ = 0.0f;
    f32 pitch_vel_dps_ = 0.0f;

    // Ornstein-Uhlenbeck smooth hand tremor (1-3 Hz, never white noise)
    f32 ou_yaw_deg_ = 0.0f;
    f32 ou_pitch_deg_ = 0.0f;

    // Delayed recoil pull-down state
    f32 comp_pitch_deg_ = 0.0f;
    f32 comp_yaw_deg_ = 0.0f;
    f32 last_aim_error_deg_ = 0.0f;

    // Air-strafe / bunnyhop phase state
    f32 air_strafe_phase_ = 0.0f;
    f32 bhop_cooldown_s_ = 0.0f;

    std::array<TargetSample, kLagBufferSize> lag_ring_{};
    std::size_t lag_head_ = 0;
    std::size_t lag_count_ = 0;
    i32 lag_target_id_ = -1;

    StuckRecoveryState stuck_{};
};

} // namespace gsr::ai
