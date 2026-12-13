#pragma once

#include <algorithm>
#include <cmath>

#include "gsr/core/types.hpp"
#include "gsr/physics/bsp_collision.hpp"

#include <cmath>

namespace gsr::physics {

struct MoveCommand {
    f32 forward = 0.0f; // [-1, +1]
    f32 right = 0.0f;   // [-1, +1]
    f32 up = 0.0f;      // [-1, +1] (used in noclip/water)
    f32 yaw = 0.0f;     // Vulkan camera yaw (radians)
    f32 pitch = 0.0f;   // Vulkan camera pitch (radians)
    bool jump = false;
    bool crouch = false;
    bool sprint = false;
    bool use = false;   // E / Use button for buttons & doors
    bool fire = false;     // Primary attack (fire weapon / swing crowbar)
    bool alt_fire = false; // Secondary attack (SPAS-12 double-barrel, MP5 grenade, Gauss blast)
    bool reload = false;   // Manual reload
};

struct MoveParams {
    f32 gravity = 800.0f;
    f32 max_speed = 320.0f;
    f32 friction = 4.0f;
    f32 accelerate = 10.0f;
    f32 air_accelerate = 10.0f;

    // v0.8.16 Authentic Mod-Driven Movement (CS 1.6 vs Half-Life 1)
    bool cs_movement = false;
    bool frozen = false;
    bool auto_bhop = false;
    f32 weapon_max_speed = 250.0f;
    f32 walk_speed_ratio = 0.52f;
    f32 crouch_speed_ratio = 0.34f;
    f32 sv_accelerate = 10.0f;
    f32 sv_airaccelerate = 10.0f;
    f32 sv_friction = 4.0f;
    f32 sv_stopspeed = 100.0f;
    f32 sv_gravity = 800.0f;
    f32 sv_stepsize = 18.0f;
};

using PlayerMoveParams = MoveParams;

struct MoveEvents {
    bool jumped = false;
    bool long_jumped = false;
    bool landed = false;
    f32 land_speed = 0.0f;
    bool footstep = false;
    bool ladder_step = false;
    bool water_step = false;
    bool entered_water = false;
    bool exited_water = false;
};

using PlayerMoveEvents = MoveEvents;

// Classic GoldSrc / Half-Life 1 & Counter-Strike 1.6 player movement (pm_shared-inspired).
// Supports ground friction, 18-unit step-up stairs, wall sliding, crouching,
// air-strafing / bunnyhopping, water swimming, ladder climbing, CS silent walk /
// landing stamina / freezetime, and Walk <-> Noclip.
class PlayerMove {
public:
    void spawn_at_yup(Vec3 eye_pos_yup, f32 yaw_rad) noexcept;
    void teleport_to_yup(Vec3 eye_pos_yup) noexcept;
    void translate_goldsrc(Vec3 delta_goldsrc) noexcept;
    void add_velocity_goldsrc(Vec3 delta_goldsrc) noexcept {
        velocity_.x += delta_goldsrc.x;
        velocity_.y += delta_goldsrc.y;
        velocity_.z += delta_goldsrc.z;
    }
    void apply_trigger_push_goldsrc(Vec3 push_vel_goldsrc, f32 dt, bool once_impulse) noexcept {
        const f32 speed = std::sqrt(
            push_vel_goldsrc.x * push_vel_goldsrc.x +
            push_vel_goldsrc.y * push_vel_goldsrc.y +
            push_vel_goldsrc.z * push_vel_goldsrc.z);
        if (speed <= 1e-4f) return;
        if (push_vel_goldsrc.z > 20.0f) {
            on_ground_ = false;
        }
        if (once_impulse) {
            velocity_.x += push_vel_goldsrc.x;
            velocity_.y += push_vel_goldsrc.y;
            velocity_.z += push_vel_goldsrc.z;
            return;
        }
        const f32 inv = 1.0f / speed;
        const Vec3 dir{push_vel_goldsrc.x * inv, push_vel_goldsrc.y * inv, push_vel_goldsrc.z * inv};
        const f32 cur_proj = velocity_.x * dir.x + velocity_.y * dir.y + velocity_.z * dir.z;
        const f32 needed = speed - cur_proj;
        if (needed > 0.0f) {
            const f32 add = std::min(needed, std::max(speed * std::clamp(dt, 0.0f, 0.05f) * 3.5f, 1.0f));
            velocity_.x += dir.x * add;
            velocity_.y += dir.y * add;
            velocity_.z += dir.z * add;
        }
    }
    void restore_state_goldsrc(Vec3 origin_g, Vec3 vel_g, bool noclip, bool crouching) noexcept {
        origin_ = origin_g;
        velocity_ = vel_g;
        noclip_ = noclip;
        crouching_ = crouching;
        eye_height_ = crouching ? 12.0f : 28.0f;
        on_ground_ = false;
        on_ladder_ = false;
        water_level_ = 0;
        step_distance_ = 0.0f;
        last_events_ = {};
        ladder_detach_timer_ = 0.0f;
        longjump_cooldown_ = 0.0f;
        stamina_timer_ = 0.0f;
        prev_jump_ = false;
        base_velocity_ = {0.0f, 0.0f, 0.0f};
        gravity_scale_ = 1.0f;
    }
    void set_base_velocity_goldsrc(Vec3 v) noexcept {
        if (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)) {
            base_velocity_ = v;
        }
    }
    [[nodiscard]] Vec3 base_velocity_goldsrc() const noexcept { return base_velocity_; }
    void clear_base_velocity() noexcept { base_velocity_ = {0.0f, 0.0f, 0.0f}; }
    void set_gravity_scale(f32 scale) noexcept {
        gravity_scale_ = (std::isfinite(scale) && scale >= 0.05f && scale <= 4.0f) ? scale : 1.0f;
    }
    [[nodiscard]] f32 gravity_scale() const noexcept { return gravity_scale_; }
    bool resolve_moving_solid_push(const BspCollisionWorld& world, Vec3 mover_delta_goldsrc) noexcept;
    void set_params(const MoveParams& params) noexcept { params_ = params; }
    [[nodiscard]] const MoveParams& params() const noexcept { return params_; }
    void step(const BspCollisionWorld& world, const MoveCommand& cmd, f32 dt) noexcept;

    void set_noclip(bool enabled) noexcept { noclip_ = enabled; }
    [[nodiscard]] bool is_noclip() const noexcept { return noclip_; }
    void set_has_longjump(bool v) noexcept { has_longjump_ = v; }
    [[nodiscard]] bool has_longjump() const noexcept { return has_longjump_; }
    [[nodiscard]] bool is_on_ground() const noexcept { return on_ground_; }
    [[nodiscard]] bool is_crouching() const noexcept { return crouching_; }
    [[nodiscard]] bool is_on_ladder() const noexcept { return on_ladder_; }
    [[nodiscard]] i32 water_level() const noexcept { return water_level_; } // 0=dry, 1=feet, 2=waist, 3=submerged
    [[nodiscard]] f32 stamina_timer() const noexcept { return stamina_timer_; }

    [[nodiscard]] const MoveEvents& last_events() const noexcept { return last_events_; }
    [[nodiscard]] Vec3 origin_goldsrc() const noexcept { return origin_; }
    [[nodiscard]] Vec3 eye_position_yup() const noexcept;
    [[nodiscard]] f32 horizontal_speed_ups() const noexcept;
    [[nodiscard]] Vec3 velocity_goldsrc() const noexcept { return velocity_; }

private:
    void step_fixed(const BspCollisionWorld& world, const MoveCommand& cmd, f32 dt) noexcept;
    void step_noclip(const MoveCommand& cmd, f32 dt) noexcept;
    void step_ladder_move(const BspCollisionWorld& world, const MoveCommand& cmd, f32 dt) noexcept;
    void step_water_move(const BspCollisionWorld& world, const MoveCommand& cmd, f32 dt) noexcept;
    void check_jump(const MoveCommand& cmd, Vec3 fwd_g) noexcept;
    void apply_friction(f32 dt) noexcept;
    void accelerate(Vec3 wish_dir, f32 wish_speed, f32 accel, f32 dt) noexcept;
    void air_accelerate(Vec3 wish_dir, f32 wish_speed, f32 accel, f32 dt) noexcept;
    void fly_move(const BspCollisionWorld& world, f32 dt) noexcept;
    void step_slide_move(const BspCollisionWorld& world, f32 dt) noexcept;
    void categorize_position(const BspCollisionWorld& world) noexcept;

    [[nodiscard]] f32 effective_gravity() const noexcept {
        return (std::abs(params_.sv_gravity - 800.0f) > 1e-3f) ? params_.sv_gravity : params_.gravity;
    }
    [[nodiscard]] f32 effective_friction() const noexcept {
        return (std::abs(params_.sv_friction - 4.0f) > 1e-3f) ? params_.sv_friction : params_.friction;
    }
    [[nodiscard]] f32 effective_accelerate() const noexcept {
        return (std::abs(params_.sv_accelerate - 10.0f) > 1e-3f) ? params_.sv_accelerate : params_.accelerate;
    }
    [[nodiscard]] f32 effective_air_accelerate() const noexcept {
        return (std::abs(params_.sv_airaccelerate - 10.0f) > 1e-3f) ? params_.sv_airaccelerate : params_.air_accelerate;
    }

    MoveParams params_{};
    MoveEvents last_events_{};
    Vec3 origin_{0.0f, 0.0f, 36.0f}; // GoldSrc Z-up hull center
    Vec3 prev_origin_{0.0f, 0.0f, 36.0f};
    f32 prev_eye_height_ = 28.0f;
    f32 step_accum_ = 0.0f;
    bool pending_jump_ = false;
    Vec3 velocity_{0.0f, 0.0f, 0.0f};
    Vec3 base_velocity_{0.0f, 0.0f, 0.0f};
    f32 gravity_scale_ = 1.0f;
    f32 eye_height_ = 28.0f;
    f32 step_distance_ = 0.0f;
    f32 ladder_detach_timer_ = 0.0f;
    bool has_longjump_ = false;
    f32 longjump_cooldown_ = 0.0f;
    f32 stamina_timer_ = 0.0f;
    bool prev_jump_ = false;
    bool on_ground_ = false;
    bool crouching_ = false;
    bool noclip_ = false;
    bool on_ladder_ = false;
    i32 water_level_ = 0;
};

} // namespace gsr::physics
