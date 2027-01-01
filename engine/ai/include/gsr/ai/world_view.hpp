#pragma once

#include "gsr/core/types.hpp"

#include <cstdint>
#include <span>

namespace gsr::ai {

// Button bitmask matching GoldSrc movement/action inputs.
namespace ButtonBits {
inline constexpr u32 kNone      = 0u;
inline constexpr u32 kAttack    = 1u << 0;
inline constexpr u32 kJump      = 1u << 1;
inline constexpr u32 kDuck      = 1u << 2;
inline constexpr u32 kUse       = 1u << 3;
inline constexpr u32 kReload    = 1u << 4;
inline constexpr u32 kAttack2   = 1u << 5;
inline constexpr u32 kWalk      = 1u << 6; // Shift-walk (silent footsteps / IN_RUN)
inline constexpr u32 kRun       = kWalk;   // GoldSrc IN_RUN alias
} // namespace ButtonBits

enum class SoundKind : u8 {
    FootstepRun = 0,
    FootstepWalk,
    GunshotRifle,
    GunshotSniper,
    GunshotSuppressed,
    Reload,
    DoorMove,
    GlassBreak,
    C4Beep,
    Explosion,
    VoiceCallout
};

struct SoundEvent {
    Vec3 origin_g{};         // GoldSrc Z-up world position
    i32 source_entity_id = -1;
    u8 source_team = 0;      // 0 = FFA/neutral, 1 = T, 2 = CT
    SoundKind kind = SoundKind::FootstepRun;
    f32 base_radius = 850.0f;
    f32 timestamp_s = 0.0f;
};

struct SmokeVolume {
    Vec3 center_g{};
    f32 radius = 144.0f;
    f32 density = 1.0f;      // 0..1
};

struct HazardVolume {
    Vec3 mins_g{};
    Vec3 maxs_g{};
    f32 severity = 1.0f;     // 1.0 = trigger_hurt/lava, 2.0 = crossfire airstrike
    bool is_shelter = false; // true = safe bunker node override
};

struct BotTargetView {
    i32 entity_id = -1;
    u8 team = 0;
    bool alive = false;
    bool crouched = false;
    bool muzzle_flashing = false;
    Vec3 origin_g{};         // 36 units above the feet in GoldSrc Z-up, also when crouched
    Vec3 velocity_g{};
    f32 height = 0.0f;       // Of a body that is no player's. Then `origin_g` is its middle
    f32 health = 100.0f;
    f32 armor = 0.0f;
    f32 weapon_threat = 1.0f; // 0.3 melee .. 2.0 AWP/RPG
    f32 light_level = -1.0f;  // 0..1 from R_LightPoint when >= 0; negative falls back to world.sample_light_level()
    i32 frags = 0;
    i32 kill_streak = 0;
};

struct PickupView {
    i32 entity_id = -1;
    Vec3 origin_g{};
    bool available = true;
    bool is_charger = false; // func_healthcharger / func_recharge (channeling penalty)
    f32 health_value = 0.0f;
    f32 armor_value = 0.0f;
    f32 weapon_value = 0.0f;
    f32 ammo_value = 0.0f;
    u8 weapon_slot = 255u;         // Matches world::WeaponId (0..10), or 255 if non-weapon/non-ammo
    bool is_ammo = false;          // True for ammo_* boxes vs weapon_* pickups
    f32 respawn_remaining_s = 0.0f;
};

struct RayTraceResult {
    bool hit = false;
    bool start_solid = false;
    f32 fraction = 1.0f;
    Vec3 end_pos_g{};
    Vec3 plane_normal_g{};
    i32 hit_entity_id = -1;
};

struct MotorOutput {
    f32 yaw_deg = 0.0f;
    f32 pitch_deg = 0.0f;
    f32 forward_move = 0.0f; // -1..+1
    f32 side_move = 0.0f;    // -1..+1
    u32 buttons = ButtonBits::kNone;
    i32 desired_weapon_slot = -1;
    bool stealth_walk = false;
    bool crouch_cover = false;
    bool interact_obstacle = false; // true for +use (kEdgeDoor) or attack (kEdgeBreakable)
    bool air_strafing = false;
    bool long_jumping = false;
};

// Read-only world abstraction implemented by CsMatchSystem / WorldSimulation or unit-test mocks.
class IAIWorldView {
public:
    virtual ~IAIWorldView() = default;

    [[nodiscard]] virtual f32 time_seconds() const noexcept = 0;
    [[nodiscard]] virtual RayTraceResult trace_line(Vec3 start_g, Vec3 end_g, i32 ignore_entity_id = -1) const noexcept = 0;
    [[nodiscard]] virtual RayTraceResult trace_hull(Vec3 start_g, Vec3 end_g, bool crouched) const noexcept = 0;
    [[nodiscard]] virtual i32 count_walls_between(Vec3 a_g, Vec3 b_g) const noexcept = 0;
    [[nodiscard]] virtual f32 sample_light_level(Vec3 pos_g) const noexcept = 0; // 0..1
    [[nodiscard]] virtual std::span<const SmokeVolume> smoke_volumes() const noexcept = 0;
    [[nodiscard]] virtual std::span<const HazardVolume> hazard_volumes() const noexcept = 0;
};

} // namespace gsr::ai
