#include "gsr/ai/human_motor.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>

namespace gsr::ai {

namespace {

inline f32 wrap_angle_deg(f32 a) noexcept {
    if (!std::isfinite(a)) return 0.0f;
    return std::remainder(a, 360.0f);
}

inline f32 dist3d(Vec3 a, Vec3 b) noexcept {
    const f32 dx = a.x - b.x;
    const f32 dy = a.y - b.y;
    const f32 dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

inline f32 rand_gaussian_approx(u32& state) noexcept {
    u32 x = (state == 0u) ? 0x12345678u : state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    const f32 u1 = static_cast<f32>(x & 0xFFFFu) / 65535.0f;
    const f32 u2 = static_cast<f32>((x >> 16) & 0xFFFFu) / 65535.0f;
    return (u1 + u2 - 1.0f) * 1.414f;
}

} // namespace

void LookArbiter::submit(Vec3 point_g, LookPriority prio, f32 expire_time_s) noexcept {
    if (!active_.valid || static_cast<u8>(prio) >= static_cast<u8>(active_.priority)) {
        active_.point_g = point_g;
        active_.priority = prio;
        active_.expire_time_s = expire_time_s;
        active_.valid = true;
    }
}

bool LookArbiter::resolve(f32 now_s, Vec3& out_point_g, LookPriority& out_prio) noexcept {
    if (!active_.valid || now_s > active_.expire_time_s) {
        active_.valid = false;
        return false;
    }
    out_point_g = active_.point_g;
    out_prio = active_.priority;
    return true;
}

void HumanMotor::reset(f32 init_yaw_deg, f32 init_pitch_deg) noexcept {
    yaw_deg_ = wrap_angle_deg(init_yaw_deg);
    pitch_deg_ = std::clamp(init_pitch_deg, -89.0f, 89.0f);
    yaw_vel_dps_ = 0.0f;
    pitch_vel_dps_ = 0.0f;
    ou_yaw_deg_ = 0.0f;
    ou_pitch_deg_ = 0.0f;
    comp_pitch_deg_ = 0.0f;
    comp_yaw_deg_ = 0.0f;
    last_aim_error_deg_ = 0.0f;
    air_strafe_phase_ = 0.0f;
    bhop_cooldown_s_ = 0.0f;
    lag_ring_ = {};
    lag_head_ = 0;
    lag_count_ = 0;
    lag_target_id_ = -1;
    stuck_ = {};
}

void HumanMotor::push_target_sample(Vec3 target_pos_g, f32 now_s, i32 target_id) noexcept {
    if (target_id >= 0 && lag_target_id_ != target_id) {
        lag_ring_ = {};
        lag_head_ = 0;
        lag_count_ = 0;
        lag_target_id_ = target_id;
    }
    if (lag_count_ > 0) {
        const auto& last = lag_ring_[(lag_head_ + kLagBufferSize - 1u) % kLagBufferSize];
        if (now_s >= last.time_s && now_s - last.time_s < kLagSampleGapS) return;
    }
    lag_ring_[lag_head_] = {target_pos_g, now_s};
    lag_head_ = (lag_head_ + 1u) % kLagBufferSize;
    if (lag_count_ < kLagBufferSize) {
        ++lag_count_;
    }
}

Vec3 HumanMotor::sample_lagged_target(f32 now_s, f32 lag_s, Vec3 fallback_pos_g) const noexcept {
    if (lag_count_ == 0) return fallback_pos_g;
    const f32 target_time = now_s - std::max(0.0f, lag_s);

    const TargetSample* best = nullptr;
    f32 best_err = 1e9f;
    for (std::size_t i = 0; i < lag_count_; ++i) {
        const auto& s = lag_ring_[i];
        const f32 err = std::abs(s.time_s - target_time);
        if (err < best_err) {
            best_err = err;
            best = &s;
        }
    }
    return best ? best->pos_g : fallback_pos_g;
}

void HumanMotor::step_aim(
    const BotPersonality& personality,
    Vec3 eye_pos_g,
    Vec3 desired_look_g,
    f32 recoil_pitch_deg,
    f32 recoil_yaw_deg,
    f32 dt_s,
    u32& rng_state
) noexcept {
    const f32 dt = std::clamp(dt_s, 0.001f, 0.05f);
    const Vec3 d = math::sub(desired_look_g, eye_pos_g);
    const f32 horiz = std::sqrt(d.x * d.x + d.y * d.y);
    if (horiz < 1e-4f && std::abs(d.z) < 1e-4f) {
        return;
    }

    const f32 raw_yaw = std::atan2(d.y, d.x) * (180.0f / math::kPi);
    const f32 raw_pitch = std::clamp(-std::atan2(d.z, std::max(1e-3f, horiz)) * (180.0f / math::kPi), -89.0f, 89.0f);

    // Ornstein-Uhlenbeck smooth micro-sway (theta = 2.2 Hz, smooth continuous hand tremor)
    constexpr f32 kOuTheta = 2.2f;
    const f32 ou_sigma = personality.micro_sway_deg * std::sqrt(2.0f * kOuTheta);
    const f32 sqrt_dt = std::sqrt(dt);
    ou_yaw_deg_ += -kOuTheta * ou_yaw_deg_ * dt + ou_sigma * sqrt_dt * rand_gaussian_approx(rng_state);
    ou_pitch_deg_ += -kOuTheta * ou_pitch_deg_ * dt + ou_sigma * 0.75f * sqrt_dt * rand_gaussian_approx(rng_state);
    const f32 sway_cap = std::max(0.15f, personality.micro_sway_deg * 2.2f);
    ou_yaw_deg_ = std::clamp(ou_yaw_deg_, -sway_cap, sway_cap);
    ou_pitch_deg_ = std::clamp(ou_pitch_deg_, -sway_cap, sway_cap);

    // Delayed recoil pull-down (human lags behind kick by ~90 ms)
    const f32 rec_alpha = std::clamp(dt * 10.0f, 0.0f, 1.0f);
    comp_pitch_deg_ += ((-recoil_pitch_deg * personality.recoil_comp_gain) - comp_pitch_deg_) * rec_alpha;
    comp_yaw_deg_ += ((-recoil_yaw_deg * personality.recoil_comp_gain) - comp_yaw_deg_) * rec_alpha;

    const f32 target_yaw = wrap_angle_deg(raw_yaw + ou_yaw_deg_ + comp_yaw_deg_);
    const f32 target_pitch = std::clamp(raw_pitch + ou_pitch_deg_ + comp_pitch_deg_, -89.0f, 89.0f);

    const f32 err_yaw = wrap_angle_deg(target_yaw - yaw_deg_);
    const f32 err_pitch = target_pitch - pitch_deg_;
    last_aim_error_deg_ = std::sqrt(err_yaw * err_yaw + err_pitch * err_pitch);

    // Semi-implicit Euler critically-damped spring controller
    const f32 wn = std::clamp(personality.spring_omega, 5.0f, 20.0f);
    const f32 zeta = std::clamp(personality.spring_zeta, 0.78f, 1.05f);
    const f32 wn2 = wn * wn;
    const f32 damp = 2.0f * zeta * wn;

    yaw_vel_dps_ += (wn2 * err_yaw - damp * yaw_vel_dps_) * dt;
    pitch_vel_dps_ += (wn2 * err_pitch - damp * pitch_vel_dps_) * dt;

    const f32 max_spd = std::max(120.0f, personality.max_turn_dps);
    yaw_vel_dps_ = std::clamp(yaw_vel_dps_, -max_spd, max_spd);
    pitch_vel_dps_ = std::clamp(pitch_vel_dps_, -max_spd * 0.85f, max_spd * 0.85f);

    yaw_deg_ = wrap_angle_deg(yaw_deg_ + yaw_vel_dps_ * dt);
    pitch_deg_ = std::clamp(pitch_deg_ + pitch_vel_dps_ * dt, -89.0f, 89.0f);
}

bool HumanMotor::counter_strafe_ready(Vec3 velocity_g, WeaponClass wclass) noexcept {
    const f32 v_xy = std::sqrt(velocity_g.x * velocity_g.x + velocity_g.y * velocity_g.y);
    switch (wclass) {
        case WeaponClass::Sniper:    return v_xy <= 20.0f;
        case WeaponClass::SmgRifle:  return v_xy <= 35.0f;
        case WeaponClass::Pistol:    return v_xy <= 95.0f;
        case WeaponClass::Shotgun:
        case WeaponClass::Explosive:
        case WeaponClass::Melee:     return true;
    }
    return true;
}

LeadAimResult HumanMotor::compute_lead_aim(
    const LeadAimRequest& req,
    const IAIWorldView* world,
    i32 self_entity_id
) noexcept {
    LeadAimResult out{};
    out.aim_point_g = req.target_pos_g;

    if (req.zoomed_hitscan || req.projectile_speed <= 1.0f) {
        return out;
    }

    // 2-iteration velocity-lead intercept solver
    f32 t = dist3d(req.shooter_eye_g, req.target_pos_g) / req.projectile_speed;
    Vec3 predicted = req.target_pos_g;
    for (int iter = 0; iter < 2; ++iter) {
        predicted = {
            req.target_pos_g.x + req.target_vel_g.x * t,
            req.target_pos_g.y + req.target_vel_g.y * t,
            req.target_pos_g.z + req.target_vel_g.z * t
        };
        t = dist3d(req.shooter_eye_g, predicted) / req.projectile_speed;
    }

    // Explosive feet/surface splash bias + gravity arc (e.g., 800 u/s MP5 grenades)
    if (req.blast_radius > 0.0f) {
        predicted.z -= 18.0f;
    }
    const Vec3 unlifted_target = predicted;
    if (req.gravity > 0.0f) {
        predicted.z += 0.5f * req.gravity * t * t;
    }

    out.aim_point_g = predicted;
    out.flight_time_s = t;

    // Mandatory muzzle-to-target self-splash guard (< 1.15 * blast_radius)
    if (req.blast_radius > 0.0f) {
        const f32 safe_dist = req.blast_radius * 1.15f;
        if (dist3d(req.shooter_eye_g, unlifted_target) < safe_dist) {
            out.self_splash_danger = true;
        } else if (world != nullptr) {
            const auto tr = world->trace_line(req.shooter_eye_g, unlifted_target, self_entity_id);
            if (tr.hit && dist3d(req.shooter_eye_g, tr.end_pos_g) < safe_dist) {
                out.self_splash_danger = true;
            }
        }
    }
    return out;
}

bool HumanMotor::execute_long_jump(
    BotDifficulty difficulty,
    bool has_longjump,
    bool on_ground,
    Vec3 velocity_g,
    Vec3 move_dir_g,
    MotorOutput& in_out_cmd
) noexcept {
    if (static_cast<u8>(difficulty) < static_cast<u8>(BotDifficulty::Hard) || !has_longjump) {
        return false;
    }

    const f32 horiz_dir = std::sqrt(move_dir_g.x * move_dir_g.x + move_dir_g.y * move_dir_g.y);
    if (horiz_dir > 1e-3f) {
        in_out_cmd.yaw_deg = std::atan2(move_dir_g.y, move_dir_g.x) * (180.0f / math::kPi);
    }

    const f32 speed_xy = std::sqrt(velocity_g.x * velocity_g.x + velocity_g.y * velocity_g.y);
    if (on_ground) {
        in_out_cmd.forward_move = 1.0f;
        in_out_cmd.side_move = 0.0f;
        in_out_cmd.buttons &= ~ButtonBits::kWalk;
        if (speed_xy >= 90.0f || horiz_dir > 1e-3f) {
            // GoldSrc Long Jump Module: IN_DUCK | IN_JUMP while moving forward
            in_out_cmd.buttons |= (ButtonBits::kDuck | ButtonBits::kJump);
            in_out_cmd.long_jumping = true;
            return true;
        }
    } else {
        // Tuck feet mid-air to maximize ledge clearance
        in_out_cmd.buttons |= ButtonBits::kDuck;
        in_out_cmd.forward_move = 0.25f;
        in_out_cmd.long_jumping = true;
        return true;
    }
    return false;
}

void HumanMotor::air_strafe(
    BotDifficulty difficulty,
    bool on_ground,
    bool open_rotation,
    bool narrow_corridor,
    Vec3 velocity_g,
    f32 desired_yaw_deg,
    f32 dt_s,
    MotorOutput& in_out_cmd
) noexcept {
    if (static_cast<u8>(difficulty) < static_cast<u8>(BotDifficulty::Hard) ||
        !open_rotation || narrow_corridor) {
        return;
    }

    const f32 dt = std::clamp(dt_s, 0.001f, 0.05f);
    bhop_cooldown_s_ = std::max(0.0f, bhop_cooldown_s_ - dt);
    const f32 speed_xy = std::sqrt(velocity_g.x * velocity_g.x + velocity_g.y * velocity_g.y);

    if (on_ground) {
        if (speed_xy >= 180.0f && bhop_cooldown_s_ <= 0.0f) {
            in_out_cmd.buttons |= ButtonBits::kJump;
            in_out_cmd.forward_move = 1.0f;
            in_out_cmd.air_strafing = true;
            // Expert bots chain bhops immediately; Hard bots have a brief human timing gap
            bhop_cooldown_s_ = (difficulty == BotDifficulty::Expert) ? 0.02f : 0.14f;
        }
        return;
    }

    // Airborne: release forward_move and pair yaw turn with matching side_move for GoldSrc air-accel.
    in_out_cmd.forward_move = 0.0f;
    const f32 dyaw = wrap_angle_deg(desired_yaw_deg - in_out_cmd.yaw_deg);
    if (std::abs(dyaw) > 1.5f) {
        const f32 max_air_turn = (difficulty == BotDifficulty::Expert) ? 180.0f : 130.0f;
        const f32 step = std::clamp(dyaw, -max_air_turn * dt, max_air_turn * dt);
        in_out_cmd.yaw_deg = wrap_angle_deg(in_out_cmd.yaw_deg + step);
        in_out_cmd.side_move = (dyaw > 0.0f) ? -1.0f : 1.0f;
    } else {
        // Gentle alternating wiggle air-strafe to maintain momentum on straight open rotations
        air_strafe_phase_ += dt * 4.5f;
        const f32 sign = (std::sin(air_strafe_phase_) >= 0.0f) ? 1.0f : -1.0f;
        in_out_cmd.side_move = sign;
        in_out_cmd.yaw_deg = wrap_angle_deg(in_out_cmd.yaw_deg - sign * 28.0f * dt);
    }
    in_out_cmd.air_strafing = true;
}

void HumanMotor::apply_tactical_movement(
    const TacticalMoveContext& ctx,
    MotorOutput& in_out_cmd
) noexcept {
    // 1. Long-jump edge traversal (Hard/Expert + has_longjump)
    if ((ctx.edge_flags & NavEdgeFlags::kLongJump) != 0u) {
        if (execute_long_jump(
                ctx.difficulty, ctx.has_longjump, ctx.on_ground,
                ctx.velocity_g, ctx.move_dir_g, in_out_cmd)) {
            return;
        }
        // Fallback for lower skill or missing module: standard jump
        if (ctx.on_ground) {
            in_out_cmd.buttons |= ButtonBits::kJump;
        }
    }

    // 2. Interactive obstacle edges: doors (+use) and breakable glass/vents (shoot)
    if ((ctx.edge_flags & NavEdgeFlags::kDoor) != 0u && ctx.dist_to_obstacle <= 72.0f) {
        in_out_cmd.buttons |= ButtonBits::kUse;
        in_out_cmd.interact_obstacle = true;
    }
    if ((ctx.edge_flags & NavEdgeFlags::kBreakable) != 0u && ctx.dist_to_obstacle <= 128.0f) {
        in_out_cmd.buttons |= ButtonBits::kAttack;
        in_out_cmd.interact_obstacle = true;
    }

    // 3. Crouch-cover during reloads when near a waist-high half_cover node
    if (ctx.reloading && ctx.near_half_cover) {
        in_out_cmd.crouch_cover = true;
        in_out_cmd.buttons |= ButtonBits::kDuck;
    }

    // 4. Stealth-walk (IN_RUN / reduced move speed) when flanking near an LKP
    if (ctx.near_lkp_flank && !ctx.reloading) {
        in_out_cmd.stealth_walk = true;
        in_out_cmd.buttons |= ButtonBits::kRun;
        in_out_cmd.forward_move *= 0.52f;
        in_out_cmd.side_move *= 0.52f;
        return;
    }

    // 5. Skill-gated air-strafe / bunnyhop assist on open rotations
    if (ctx.open_rotation && (ctx.edge_flags & NavEdgeFlags::kNarrow) == 0u) {
        air_strafe(
            ctx.difficulty, ctx.on_ground, ctx.open_rotation, false,
            ctx.velocity_g, ctx.desired_yaw_deg, ctx.dt_s, in_out_cmd
        );
    }
}

void HumanMotor::update_stuck_watchdog(
    Vec3 current_pos_g,
    bool wants_to_move,
    f32 dt_s,
    MotorOutput& in_out_cmd
) noexcept {
    stuck_.request_replan = false;
    if (!wants_to_move) {
        stuck_.stage = StuckStage::None;
        stuck_.window_elapsed_s = 0.0f;
        stuck_.stage_timer_s = 0.0f;
        stuck_.anchor_pos_g = current_pos_g;
        return;
    }

    if (stuck_.window_elapsed_s <= 0.0f && stuck_.stage == StuckStage::None) {
        stuck_.anchor_pos_g = current_pos_g;
    }

    stuck_.window_elapsed_s += dt_s;
    const f32 moved = dist3d(current_pos_g, stuck_.anchor_pos_g);

    // Clear stuck state once meaningful progress resumes (> 24u).
    if (moved >= 24.0f) {
        stuck_.stage = StuckStage::None;
        stuck_.window_elapsed_s = 0.0f;
        stuck_.stage_timer_s = 0.0f;
        stuck_.anchor_pos_g = current_pos_g;
        return;
    }

    // Escalate if progress < 14u over 0.45s
    if (stuck_.stage == StuckStage::None && stuck_.window_elapsed_s >= 0.45f) {
        if (moved < 14.0f) {
            stuck_.stage = StuckStage::FeelerStrafe;
            stuck_.stage_timer_s = 0.0f;
            stuck_.strafe_sign = -stuck_.strafe_sign;
        } else {
            stuck_.window_elapsed_s = 0.0f;
            stuck_.anchor_pos_g = current_pos_g;
        }
    }

    if (stuck_.stage != StuckStage::None) {
        stuck_.stage_timer_s += dt_s;
        switch (stuck_.stage) {
            case StuckStage::FeelerStrafe:
                in_out_cmd.side_move = stuck_.strafe_sign * 0.9f;
                if (stuck_.stage_timer_s >= 0.45f) {
                    stuck_.stage = StuckStage::DuckJump;
                    stuck_.stage_timer_s = 0.0f;
                }
                break;
            case StuckStage::DuckJump:
                in_out_cmd.buttons |= (ButtonBits::kJump | ButtonBits::kDuck);
                in_out_cmd.forward_move = 0.8f;
                if (stuck_.stage_timer_s >= 0.45f) {
                    stuck_.stage = StuckStage::BackStep;
                    stuck_.stage_timer_s = 0.0f;
                }
                break;
            case StuckStage::BackStep:
                in_out_cmd.forward_move = -0.85f;
                in_out_cmd.side_move = -stuck_.strafe_sign * 0.7f;
                if (stuck_.stage_timer_s >= 0.45f) {
                    stuck_.stage = StuckStage::ReplanBlacklist;
                    stuck_.stage_timer_s = 0.0f;
                    stuck_.request_replan = true;
                }
                break;
            case StuckStage::ReplanBlacklist:
                stuck_.request_replan = true;
                stuck_.stage = StuckStage::None;
                stuck_.window_elapsed_s = 0.0f;
                stuck_.anchor_pos_g = current_pos_g;
                break;
            case StuckStage::None:
                break;
        }
    }
}

Vec3 HumanMotor::compute_separation(
    Vec3 self_pos_g,
    std::span<const Vec3> teammate_positions_g,
    bool in_narrow_corridor,
    f32 min_dist
) noexcept {
    if (in_narrow_corridor || teammate_positions_g.empty() || min_dist <= 1.0f) {
        return {};
    }
    Vec3 push{};
    for (const Vec3& mate : teammate_positions_g) {
        const f32 dx = self_pos_g.x - mate.x;
        const f32 dy = self_pos_g.y - mate.y;
        const f32 dz = std::abs(self_pos_g.z - mate.z);
        if (dz > 64.0f) continue;
        const f32 d = std::sqrt(dx * dx + dy * dy);
        if (d > 1e-3f && d < min_dist) {
            const f32 w = (min_dist - d) / min_dist;
            push.x += (dx / d) * w;
            push.y += (dy / d) * w;
        }
    }
    return push;
}

} // namespace gsr::ai
