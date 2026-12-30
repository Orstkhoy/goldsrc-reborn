#pragma once

#include <algorithm>
#include <cmath>
#include <functional>

#include "gsr/core/types.hpp"
#include "gsr/physics/bsp_collision.hpp"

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
    bool use = false;      // E / Use button for buttons, doors, vehicles & turrets
    bool fire = false;     // Primary attack (fire weapon / swing crowbar / fire turret)
    bool alt_fire = false; // Secondary attack (SPAS-12 double-barrel, MP5 grenade, Gauss blast, zoom)
    bool reload = false;   // Manual reload
};

// What the zones of a map (trigger_push, func_conveyor, trigger_gravity, func_friction) do to a player in one tick.
struct ZoneEffects {
    // Sideways, a speed on top of the player's own while they are inside. Upwards, an acceleration that works against gravity.
    Vec3 push_goldsrc{};
    f32 gravity_scale = 0.0f; // 0 when there is no such zone. The last one counts until the player gets into another one.
    f32 friction_scale = 1.0f;
};
class PlayerMove;
// Asked before every tick. The player, the server, and a client that repeats its commands must all use the same one.
using ZoneQuery = std::function<ZoneEffects(const PlayerMove&)>;

struct MoveParams {
    f32 gravity = 800.0f;
    f32 max_speed = 320.0f;
    f32 friction = 4.0f;
    f32 accelerate = 10.0f;
    f32 air_accelerate = 10.0f;

    // Authentic Mod-Driven Movement (CS 1.6 vs Half-Life 1)
    bool cs_movement = false;
    bool frozen = false;
    bool auto_bhop = false;
    f32 weapon_max_speed = 250.0f;
    f32 walk_speed_ratio = 0.52f;
    f32 crouch_speed_ratio = 0.333f;
    f32 sv_accelerate = 10.0f;
    f32 sv_airaccelerate = 10.0f;
    f32 sv_friction = 4.0f;
    f32 sv_stopspeed = 100.0f;
    f32 sv_gravity = 800.0f;
    f32 sv_stepsize = 18.0f;
    // HL1 Shift key mode (ignored in CS 1.6 where Shift is always silent walk):
    // 0 = Off / Vanilla Always-Run, 1 = Shift to Walk (0.52x), 2 = Shift to Sprint (1.35x if sv_allow_sprint)
    int hl1_shift_mode = 0;
    bool sv_allow_sprint = false;
};

using PlayerMoveParams = MoveParams;

struct MoveEvents {
    bool jumped = false;
    bool long_jumped = false;
    bool landed = false;
    f32 land_speed = 0.0f;
    f32 fall_damage = 0.0f; // GoldSrc PM_CheckFalling / CS_PlayerFallDamage (> 580 ups threshold)
    bool footstep = false;
    bool ladder_step = false;
    bool water_step = false;
    bool entered_water = false;
    bool exited_water = false;
};

using PlayerMoveEvents = MoveEvents;

// Classic GoldSrc / Half-Life 1 & Counter-Strike 1.6 player movement (pm_shared).
// Supports ground friction, 18-unit step-up stairs, wall sliding, 0.4s PM_Duck transition & duck-tap,
// air-strafing / bunnyhopping, fuser2 jump stamina, water/slime/lava swimming, ladder climbing,
// CS silent walk / landing stamina / freezetime, and Walk <-> Noclip.
class PlayerMove {
public:
    void spawn_at_yup(Vec3 eye_pos_yup, f32 yaw_rad) noexcept;
    void teleport_to_yup(Vec3 eye_pos_yup) noexcept;
    void teleport_to_goldsrc(Vec3 origin) noexcept;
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
        prev_origin_ = origin_g;
        velocity_ = vel_g;
        noclip_ = noclip;
        crouching_ = crouching;
        in_duck_ = false;
        duck_time_ms_ = 0.0f;
        eye_height_ = crouching ? 12.0f : 28.0f;
        prev_eye_height_ = eye_height_;
        on_ground_ = false;
        on_ladder_ = false;
        water_level_ = 0;
        water_type_ = kContentsEmpty;
        step_distance_ = 0.0f;
        last_events_ = {};
        ladder_detach_timer_ = 0.0f;
        water_exit_timer_ = 0.0f;
        longjump_cooldown_ = 0.0f;
        stamina_timer_ = 0.0f;
        fuser2_ms_ = 0.0f;
        fall_velocity_ = 0.0f;
        prev_jump_ = false;
        base_velocity_ = {0.0f, 0.0f, 0.0f};
        zone_push_ = {0.0f, 0.0f, 0.0f};
        lift_ = 0.0f;
        ride(0, {});
        friction_scale_ = 1.0f; // The gravity stays: it counts until the next gravity zone, also after a correction
    }
    void set_base_velocity_goldsrc(Vec3 v) noexcept {
        if (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)) {
            base_velocity_ = v;
        }
    }
    [[nodiscard]] Vec3 base_velocity_goldsrc() const noexcept { return base_velocity_; }

    // The brush that carries the player, 0 without one. The engine moves them along with it while they stand on it, and
    // also in the air until they land or leave it. So a jump in a driving tram is the same as a jump on solid ground.
    [[nodiscard]] i32 ride_entity() const noexcept { return ride_entity_; }
    void ride(i32 entity_id, Vec3 velocity_goldsrc) noexcept;
    // The player is not above the brush any more. After a jump, they take its speed along.
    void leave_ride() noexcept;

    void set_gravity_scale(f32 scale) noexcept {
        gravity_scale_ = (std::isfinite(scale) && scale >= 0.05f && scale <= 4.0f) ? scale : 1.0f;
    }
    [[nodiscard]] f32 gravity_scale() const noexcept { return gravity_scale_; }
    void set_friction_scale(f32 scale) noexcept {
        friction_scale_ = (std::isfinite(scale) && scale >= 0.0f && scale <= 4.0f) ? scale : 1.0f;
    }
    [[nodiscard]] f32 friction_scale() const noexcept { return friction_scale_; }
    bool resolve_moving_solid_push(const BspCollisionWorld& world, Vec3 mover_delta_goldsrc) noexcept;
    void set_params(const MoveParams& params) noexcept { params_ = params; }
    [[nodiscard]] const MoveParams& params() const noexcept { return params_; }
    void step(const BspCollisionWorld& world, const MoveCommand& cmd, f32 dt, const ZoneQuery& zones = {}) noexcept;

    void set_noclip(bool enabled) noexcept { noclip_ = enabled; }
    [[nodiscard]] bool is_noclip() const noexcept { return noclip_; }
    void set_has_longjump(bool v) noexcept { has_longjump_ = v; }
    [[nodiscard]] bool has_longjump() const noexcept { return has_longjump_; }
    [[nodiscard]] bool is_on_ground() const noexcept { return on_ground_; }
    [[nodiscard]] bool is_crouching() const noexcept { return crouching_; }
    [[nodiscard]] bool is_in_duck() const noexcept { return in_duck_; }
    [[nodiscard]] f32 duck_time_ms() const noexcept { return duck_time_ms_; }
    [[nodiscard]] f32 eye_height_goldsrc() const noexcept { return eye_height_; }
    [[nodiscard]] bool is_on_ladder() const noexcept { return on_ladder_; }
    [[nodiscard]] i32 water_level() const noexcept { return water_level_; } // 0=dry, 1=feet, 2=waist, 3=submerged
    [[nodiscard]] i32 water_type() const noexcept { return water_type_; }   // kContentsEmpty / Water / Slime / Lava
    [[nodiscard]] f32 stamina_timer() const noexcept { return stamina_timer_; }
    [[nodiscard]] f32 fuser2_ms() const noexcept { return fuser2_ms_; }     // GoldSrc fuser2 jump-stamina timer (0..1315.79 ms)
    [[nodiscard]] f32 fall_velocity() const noexcept { return fall_velocity_; }

    // Computes authentic GoldSrc fall damage for a dry landing at `fall_speed_ups`:
    // 0 below 580 ups, linear up to 100 HP at 1024 ups (`PLAYER_MAX_SAFE_FALL_SPEED`..`PLAYER_FATAL_FALL_SPEED`).
    [[nodiscard]] static constexpr f32 compute_goldsrc_fall_damage(f32 fall_speed_ups) noexcept {
        if (fall_speed_ups <= 580.0f) return 0.0f;
        return (fall_speed_ups - 580.0f) * (100.0f / (1024.0f - 580.0f));
    }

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
    bool start_water_exit(const BspCollisionWorld& world, const MoveCommand& cmd) noexcept;
    void step_water_exit(const BspCollisionWorld& world, f32 dt) noexcept;
    [[nodiscard]] Vec3 ladder_normal(const BspCollisionWorld& world, f32 yaw) const noexcept;
    void step_duck(const BspCollisionWorld& world, const MoveCommand& cmd) noexcept;
    void check_jump(const MoveCommand& cmd, Vec3 fwd_g) noexcept;
    [[nodiscard]] Vec3 take_base_velocity() noexcept;
    void apply_friction(f32 dt) noexcept;
    void accelerate(Vec3 wish_dir, f32 wish_speed, f32 accel, f32 dt) noexcept;
    void air_accelerate(Vec3 wish_dir, f32 wish_speed, f32 accel, f32 dt) noexcept;
    bool fly_move(const BspCollisionWorld& world, f32 dt) noexcept;
    void step_slide_move(const BspCollisionWorld& world, f32 dt) noexcept;
    void categorize_position(const BspCollisionWorld& world) noexcept;
    void enter_zones(const ZoneEffects& zones, f32 dt) noexcept;
    [[nodiscard]] bool is_lifted() const noexcept { return lift_ > effective_gravity() * gravity_scale_; }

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
    Vec3 zone_push_{0.0f, 0.0f, 0.0f}; // of the last tick
    f32 lift_ = 0.0f;                  // upward acceleration by a zone
    bool asks_zones_ = false;
    i32 ride_entity_ = 0;
    Vec3 ride_velocity_{0.0f, 0.0f, 0.0f};
    bool jumped_on_ride_ = false;
    f32 gravity_scale_ = 1.0f;
    f32 friction_scale_ = 1.0f;
    f32 eye_height_ = 28.0f;
    f32 step_distance_ = 0.0f;
    f32 ladder_detach_timer_ = 0.0f;
    f32 water_exit_timer_ = 0.0f; // above 0 while the player climbs out of the water
    Vec3 water_exit_dir_{0.0f, 0.0f, 0.0f};
    bool has_longjump_ = false;
    f32 longjump_cooldown_ = 0.0f;
    f32 stamina_timer_ = 0.0f;
    f32 fuser2_ms_ = 0.0f;
    f32 duck_time_ms_ = 0.0f;
    f32 fall_velocity_ = 0.0f;
    bool prev_jump_ = false;
    bool on_ground_ = false;
    bool crouching_ = false;
    bool in_duck_ = false;
    bool noclip_ = false;
    bool on_ladder_ = false;
    i32 water_level_ = 0;
    i32 water_type_ = kContentsEmpty;
};

} // namespace gsr::physics
