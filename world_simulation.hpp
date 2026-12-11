#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/world/weapons.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::world {

enum class BrushEntityKind {
    Door,
    DoorRotating,
    Button,
    Platform,
    Breakable,
    HealthCharger,
    SuitCharger,
    TriggerOnce,
    TriggerMultiple,
    TriggerTeleport,
    TriggerHurt,
    TriggerChangeLevel,
    Train,
    TrackTrain
};

enum class PickupKind {
    Health,
    Battery,
    Weapon,
    Ammo
};

struct PickupEvent {
    PickupKind kind = PickupKind::Health;
    WeaponId weapon = WeaponId::Handgun9mm;
    int amount = 0;
};

struct DamageEvent {
    f32 amount = 0.0f;
    bool bypass_armor = false;
};

enum class MoverState {
    Closed,
    Opening,
    Open,
    Closing
};

struct AmbientEmitter {
    std::string sound_path;
    Vec3 position_yup{};
    f32 volume = 0.6f;
    f32 max_distance = 1000.0f;
};

struct WorldSoundEvent {
    std::string sound_path;
    Vec3 position_yup{};
    f32 volume = 0.85f;
    f32 pitch = 1.0f;
    bool spatial = true;
};

struct TeleportEvent {
    Vec3 dest_eye_yup{};
    f32 dest_yaw_radians = 0.0f;
    bool set_yaw = false;
};

struct DirtyVertexSlice {
    u32 first_vertex = 0;
    std::vector<formats::BspRenderVertex> vertices;
};

struct PlatformCarry {
    bool active = false;
    i32 entity_id = -1;
    Vec3 delta_goldsrc{};
    Vec3 pivot_goldsrc{};
    f32 delta_yaw_radians = 0.0f;
};

struct WorldPickupVisual {
    PickupKind kind = PickupKind::Health;
    WeaponId weapon = WeaponId::Handgun9mm;
    std::string model_path;
    Vec3 origin_yup{};
    f32 yaw_radians = 0.0f;
    bool active = true;
};

// Evaluates the 12 classic Quake/GoldSrc lightstyle animations (0..11) at 10 Hz.
// Returns intensity multipliers where 'm' == 1.0f, 'a' == 0.0f, 'z' == ~2.08f.
[[nodiscard]] std::array<f32, 12> evaluate_goldsrc_lightstyles(f32 time_seconds) noexcept;

// Built-in GoldSrc interactive brush entity & trigger simulator (works standalone without game DLLs).
class WorldSimulation {
public:
    void clear();
    void load_from_world(const formats::BspWorldMesh& mesh);

    // Advances moving brush entities, checks Use/Touch triggers, and emits sound/teleport events.
    void step(
        Vec3 player_origin_goldsrc,
        Vec3 player_eye_yup,
        Vec3 look_dir_yup,
        bool use_pressed,
        f32 dt,
        i32 player_ground_entity_id = -1
    );

    // Triggers all entities whose targetname matches `target`.
    void fire_target(std::string_view target);

    // Deals weapon/melee damage to a brush entity (shatters func_breakable, presses shootable func_button).
    // Returns true if an interactive entity was hit.
    bool damage_entity(i32 entity_id, f32 damage);

    [[nodiscard]] std::vector<physics::DynamicSolidBox> collect_solid_boxes() const;
    [[nodiscard]] const std::vector<physics::VolumeBox>& water_volumes() const noexcept { return water_volumes_; }
    [[nodiscard]] const std::vector<physics::VolumeBox>& ladder_volumes() const noexcept { return ladder_volumes_; }
    [[nodiscard]] const std::vector<AmbientEmitter>& ambient_emitters() const noexcept { return ambients_; }

    [[nodiscard]] std::vector<DirtyVertexSlice> take_dirty_vertex_slices();
    [[nodiscard]] std::vector<WorldSoundEvent> take_sound_events();
    [[nodiscard]] std::vector<TeleportEvent> take_teleport_events();
    [[nodiscard]] std::vector<PickupEvent> take_pickup_events();
    [[nodiscard]] std::vector<DamageEvent> take_damage_events();
    [[nodiscard]] std::string take_changelevel_request();
    [[nodiscard]] PlatformCarry take_platform_carry() noexcept;
    [[nodiscard]] std::vector<WorldPickupVisual> active_pickup_visuals() const;

    [[nodiscard]] u32 interactive_entity_count() const noexcept { return static_cast<u32>(entities_.size()); }
    [[nodiscard]] u32 pickup_count() const noexcept { return static_cast<u32>(pickups_.size()); }
    [[nodiscard]] u32 intact_breakable_count() const noexcept;
    [[nodiscard]] bool has_nearby_usable() const noexcept { return has_nearby_usable_; }
    [[nodiscard]] MoverState entity_state_by_targetname(std::string_view targetname) const noexcept;
    [[nodiscard]] bool entity_origin_by_targetname(std::string_view targetname, Vec3& out_origin_goldsrc) const noexcept;
    [[nodiscard]] f32 entity_yaw_deg_by_targetname(std::string_view targetname) const noexcept;

private:
    struct PickupItem {
        PickupKind kind = PickupKind::Health;
        WeaponId weapon = WeaponId::Handgun9mm;
        int amount = 25;
        Vec3 origin_goldsrc{};
        f32 respawn_timer = 0.0f;
        std::string model_path;
        f32 yaw_radians = 0.0f;
    };
    struct PathNode {
        std::string targetname;
        std::string target;
        std::string altpath;
        std::string message;
        Vec3 origin_goldsrc{};
        f32 speed = 0.0f;
        f32 wait = 0.0f;
        u32 spawnflags = 0;
        bool is_track = true; // true = path_track, false = path_corner
        bool fired_message = false;
    };
    struct TeleportDest {
        std::string targetname;
        Vec3 origin_goldsrc{};
        f32 yaw_radians = 0.0f;
        bool has_angle = false;
    };

    struct BrushEntity {
        i32 id = 0;
        BrushEntityKind kind = BrushEntityKind::Door;
        u32 submodel_index = 0;
        std::string targetname;
        std::string target;
        std::string sound_open;
        std::string sound_close;

        // Geometry & vertex slice cache for live GPU animation
        u32 first_vertex = 0;
        std::vector<formats::BspRenderVertex> base_vertices;
        Vec3 base_mins_goldsrc{};
        Vec3 base_maxs_goldsrc{};
        Vec3 pivot_goldsrc{};

        // Motion parameters
        Vec3 move_dir_goldsrc{0.0f, 0.0f, 1.0f};
        f32 travel_distance = 64.0f; // Units for linear movers, degrees for rotating doors
        f32 speed = 100.0f;
        f32 wait_seconds = 3.5f;
        bool solid = true;
        bool touch_activatable = true;

        // Runtime state
        MoverState state = MoverState::Closed;
        f32 progress = 0.0f; // 0 = closed, 1 = open
        f32 wait_timer = 0.0f;
        f32 cooldown = 0.0f;
        f32 health = 25.0f;
        f32 charger_pool = 50.0f;
        f32 charger_accum = 0.0f;
        f32 hurt_damage = 15.0f;
        bool is_glass = false;
        bool broken = false;
        bool fired_once = false;
        bool dirty = false;

        // Train / TrackTrain state (func_tracktrain + path_track, func_train + path_corner)
        i32 prev_node_idx = -1;
        i32 current_node_idx = -1;
        i32 next_node_idx = -1;
        f32 segment_dist = 0.0f;
        f32 wheels = 50.0f;
        f32 track_height = 4.0f;
        f32 current_speed = 0.0f;
        f32 base_yaw_deg = 0.0f;
        f32 current_yaw_deg = 0.0f;
        Vec3 train_pos_goldsrc{};
        bool no_user_control = false;
        bool train_active = false;
    };

    void activate_entity(BrushEntity& ent);
    void emit_dirty_slice(const BrushEntity& ent);
    void emit_collapsed_slice(const BrushEntity& ent);
    [[nodiscard]] i32 find_path_node(std::string_view name) const noexcept;
    [[nodiscard]] i32 resolve_next_path_node(i32 node_idx) const noexcept;
    [[nodiscard]] Vec3 sample_track_point(i32 prev_idx, i32 curr_idx, i32 next_idx, f32 dist_along) const noexcept;
    void compute_entity_world_aabb(const BrushEntity& ent, Vec3& out_min_g, Vec3& out_max_g, f32& out_floor_top_z) const noexcept;
    [[nodiscard]] Vec3 current_offset_goldsrc(const BrushEntity& ent) const noexcept;
    [[nodiscard]] Vec3 entity_center_yup(const BrushEntity& ent) const noexcept;

    std::vector<BrushEntity> entities_;
    std::vector<PickupItem> pickups_;
    std::vector<TeleportDest> teleport_dests_;
    std::vector<PathNode> path_nodes_;
    std::vector<std::string> auto_targets_;
    bool auto_targets_fired_ = false;
    PlatformCarry pending_carry_{};
    std::vector<physics::VolumeBox> water_volumes_;
    std::vector<physics::VolumeBox> ladder_volumes_;
    std::vector<AmbientEmitter> ambients_;

    std::vector<DirtyVertexSlice> dirty_slices_;
    std::vector<WorldSoundEvent> sound_events_;
    std::vector<TeleportEvent> teleport_events_;
    std::vector<PickupEvent> pickup_events_;
    std::vector<DamageEvent> damage_events_;
    std::string pending_changelevel_;
    bool prev_use_pressed_ = false;
    bool has_nearby_usable_ = false;
};

} // namespace gsr::world
