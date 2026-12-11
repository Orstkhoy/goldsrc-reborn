#pragma once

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
};

// Classic GoldSrc / Half-Life 1 player movement (pm_shared-inspired).
// Supports ground friction, 18-unit step-up stairs, wall sliding, crouching,
// air-strafing / bunnyhopping, and instant Walk <-> Noclip toggling.
class PlayerMove {
public:
    void spawn_at_yup(Vec3 eye_pos_yup, f32 yaw_rad) noexcept;
    void step(const BspCollisionWorld& world, const MoveCommand& cmd, f32 dt) noexcept;

    void set_noclip(bool enabled) noexcept { noclip_ = enabled; }
    [[nodiscard]] bool is_noclip() const noexcept { return noclip_; }
    void set_gravity(f32 gravity) noexcept;
    [[nodiscard]] f32 gravity() const noexcept { return gravity_; }
    [[nodiscard]] bool is_on_ground() const noexcept { return on_ground_; }
    [[nodiscard]] bool is_crouching() const noexcept { return crouching_; }

    [[nodiscard]] Vec3 eye_position_yup() const noexcept;
    [[nodiscard]] f32 horizontal_speed_ups() const noexcept;
    [[nodiscard]] Vec3 origin_goldsrc() const noexcept { return origin_; }
    [[nodiscard]] Vec3 velocity_goldsrc() const noexcept { return velocity_; }

private:
    void step_noclip(const MoveCommand& cmd, f32 dt) noexcept;
    void apply_friction(f32 dt) noexcept;
    void accelerate(Vec3 wish_dir, f32 wish_speed, f32 accel, f32 dt) noexcept;
    void air_accelerate(Vec3 wish_dir, f32 wish_speed, f32 accel, f32 dt) noexcept;
    void fly_move(const BspCollisionWorld& world, f32 dt) noexcept;
    void step_slide_move(const BspCollisionWorld& world, f32 dt) noexcept;
    void categorize_position(const BspCollisionWorld& world) noexcept;

    Vec3 origin_{0.0f, 0.0f, 36.0f}; // GoldSrc Z-up hull center
    Vec3 velocity_{0.0f, 0.0f, 0.0f};
    f32 gravity_ = 800.0f;
    f32 eye_height_ = 28.0f;
    bool on_ground_ = false;
    bool crouching_ = false;
    bool noclip_ = false;
};

} // namespace gsr::physics
