#pragma once

#include "gsr/core/types.hpp"
#include "gsr/physics/bsp_collision.hpp"

namespace gsr::physics {

// Authentic GoldSrc edict_t::movetype values (progdefs.h / sv_phys.c)
enum class SvMoveType : u8 {
    None          = 0,  // MOVETYPE_NONE: stationary
    Walk          = 3,  // MOVETYPE_WALK: player movement (handled by PlayerMove)
    Step          = 4,  // MOVETYPE_STEP: walking monsters (gravity + friction + 18u stair step)
    Fly           = 5,  // MOVETYPE_FLY: zero-gravity flight with hull slide/stop
    Toss          = 6,  // MOVETYPE_TOSS: gravity + clip-slide along floor until resting (gibs, dropped weapons)
    Push          = 7,  // MOVETYPE_PUSH: unstoppable brush mover (doors, plats, trains, rotating brushes)
    Noclip        = 8,  // MOVETYPE_NOCLIP: unclipped velocity + angular velocity
    FlyMissile    = 9,  // MOVETYPE_FLYMISSILE: zero-gravity projectile (rockets, bolts, lasers)
    Bounce        = 10, // MOVETYPE_BOUNCE: gravity + elastic overbounce reflection (grenades, brass)
    BounceMissile = 11, // MOVETYPE_BOUNCEMISSILE: zero-gravity elastic ricochet
    Follow        = 12  // MOVETYPE_FOLLOW: tracks aiment origin + angles + rotated local offset
};

struct SvPhysEntityState {
    i32 entity_id = -1;
    SvMoveType movetype = SvMoveType::Toss;
    u32 hull_index = 0u; // 0 = point, 1 = human (32x32x72), 2 = large (64x64x64), 3 = crouch/small (32x32x36)

    Vec3 origin_g{};
    Vec3 velocity_g{};
    Vec3 base_velocity_g{};
    Vec3 angles_deg{};    // GoldSrc pitch (X), yaw (Y), roll (Z) in degrees
    Vec3 avelocity_deg{}; // Angular velocity in deg/s

    f32 gravity_scale = 1.0f;
    f32 friction = 1.0f;
    f32 elasticity = 0.50f; // GoldSrc pev->friction / bounce coefficient (0.5 standard grenade, 1.0 full elastic)
    f32 step_size = 18.0f;

    bool on_ground = false;
    i32 ground_entity_id = -1;
    i32 water_level = 0; // 0 = dry, 1 = feet/bottom, 2 = center, 3 = fully submerged
    i32 water_type = kContentsEmpty;

    i32 aiment_id = -1;
    Vec3 follow_offset_g{};
};

struct SvPhysStepResult {
    bool moved = false;
    bool hit_solid = false;
    i32 hit_entity_id = -1;
    Vec3 impact_pos_g{};
    Vec3 impact_normal_g{0.0f, 0.0f, 1.0f};
    f32 impact_speed = 0.0f;
    bool entered_water = false;
    bool exited_water = false;
    bool came_to_rest = false;
};

// Coupled 3-axis (translation + pitch/yaw/roll Euler rotation around `pivot_old_g`) brush mover frame delta
// for GoldSrc `SV_PushRotate` / `SV_PushMove`.
struct BrushMoverTransformDelta {
    Vec3 pivot_old_g{};
    Vec3 translation_g{};
    Vec3 delta_angles_deg{}; // pitch, yaw, roll delta in degrees this step
};

// Advances any non-player GoldSrc entity (`MOVETYPE_TOSS`, `BOUNCE`, `FLY`, `FLYMISSILE`,
// `BOUNCEMISSILE`, `STEP`, `NOCLIP`, `FOLLOW`, `NONE`) by `dt` seconds against `world`.
SvPhysStepResult step_sv_physics_entity(
    const BspCollisionWorld& world,
    SvPhysEntityState& ent,
    f32 sv_gravity,
    f32 dt,
    const SvPhysEntityState* follow_target = nullptr
) noexcept;

// Computes the exact 3D GoldSrc displacement of a rider standing at `point_g` on a brush mover
// undergoing simultaneous 3D translation and 3-axis (pitch/yaw/roll) rotation around `delta.pivot_old_g`.
[[nodiscard]] Vec3 compute_3axis_rider_carry_goldsrc(
    Vec3 point_g,
    const BrushMoverTransformDelta& delta
) noexcept;

// Resolves a standing or swept actor (`io_origin_g`, `hull_index`) overlapped by a moving/rotating
// 3-axis brush solid (`MOVETYPE_PUSH`). Returns true if the actor was pushed cleanly out of solid,
// or false if blocked (crushed/pinched against world geometry, leaving `io_origin_g` at its pre-push safe pose).
bool resolve_3axis_brush_push_goldsrc(
    const BspCollisionWorld& world,
    Vec3& io_origin_g,
    u32 hull_index,
    const BrushMoverTransformDelta& delta,
    bool* out_blocked = nullptr
) noexcept;

} // namespace gsr::physics
