#pragma once

#include <optional>
#include <utility>

#include "gsr/core/math.hpp"
#include "gsr/core/types.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/physics/player_move.hpp"
#include "gsr/world/npc_types.hpp"
#include "gsr/world/weapons.hpp"

#include <array>
#include <functional>
#include <iosfwd>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::world {

enum class BrushEntityKind {
    Door,
    DoorRotating,
    Button,
    MomentaryRotButton,
    MomentaryDoor,
    RotButton,
    Platform,
    Train,
    TrackTrain,
    TrainControls,
    Vehicle,
    VehicleControls,
    TankControls,
    Breakable,
    Pushable,
    HealthCharger,
    SuitCharger,
    TriggerOnce,
    TriggerMultiple,
    TriggerTeleport,
    TriggerHurt,
    TriggerChangeLevel,
    StaticSolid,
    ButtonTarget,
    WallToggle,
    TrackChange,
    Conveyor,
    TriggerPush,
    TriggerGravity,
    TriggerFriction,
    Rotating,
    Pendulum,
    Tank
};

enum class TankWeaponKind : u8 {
    Bullet = 0,      // func_tank
    Mortar = 1,      // func_tankmortar
    Laser = 2,       // func_tanklaser
    Rocket = 3,      // func_tankrocket
    MortarField = 4  // func_mortar_field
};

// What a crate (`func_pushable`) or breakable brush should do by the map, and what it does. For tests and tools.
struct BrushProbe {
    i32 id = 0;
    bool crate = false;
    bool unbreakable = false;  // material 7 in the map, which nothing may break
    bool trigger_only = false; // breaks when triggered, or is a crate that is not breakable
    bool broken = false;
    bool blocks = false;       // still in the list of solid boxes
    f32 health = 0.0f;
    Vec3 mins{};
    Vec3 maxs{};
};

// A button, a wheel, or something they can move, and what it does right now. For tests and tools.
struct MoverProbe {
    enum class Role : u8 { Button, Wheel, Mover };
    i32 id = 0;
    Role role = Role::Mover;
    bool lift = false;          // carries a player, and takes its buttons along
    bool follows_wheel = false; // turns or slides together with a wheel
    bool pressed = false;       // only buttons
    bool ready = false;         // has to move when it is triggered now
    bool busy = false;          // on its way
    f32 progress = 0.0f;
    Vec3 offset{};              // how far it is from its place in the map
    Vec3 mins{};
    Vec3 maxs{};
};

struct MoverLink {
    i32 id = 0;
    f32 delay = 0.0f; // seconds after the press
};

struct VehicleControlInput {
    f32 forward = 0.0f;      // [-1, +1] W/S throttle gear step
    f32 right = 0.0f;        // [-1, +1] A/D lateral steering (func_vehicle)
    bool fire_pressed = false; // Primary fire while operating func_tank*
    bool jump_pressed = false; // Jump dismounts active vehicle/turret
};

struct TurretFireEvent {
    TankWeaponKind kind = TankWeaponKind::Bullet;
    i32 turret_entity_id = -1;
    bool player_controlled = false;
    Vec3 muzzle_pos_goldsrc{};
    Vec3 aim_dir_goldsrc{1.0f, 0.0f, 0.0f};
    f32 damage = 12.0f;
    f32 splash_radius = 0.0f;
    f32 spread = 0.02f;
    f32 range = 4096.0f;
};

struct NpcRaycastHit {
    bool hit = false;
    i32 npc_id = -1;
    f32 fraction = 1.0f;
    i32 hitgroup = 0;            // formats::kHitGroupHead / Chest / Stomach / LeftArm..RightLeg
    f32 damage_multiplier = 1.0f; // Authentic GoldSrc hitgroup damage multiplier
    Vec3 hit_pos_goldsrc{};
    Vec3 hit_normal_goldsrc{0.0f, 0.0f, 1.0f};
};

enum class PickupKind {
    Health,
    Battery,
    Weapon,
    Ammo,
    Mp5GrenadeAmmo,
    LongJump,
    Suit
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

enum class WorldFxKind {
    Explosion,
    Shake,
    Fade,
    Beam,
    Spark,
    Debris,
    Bubbles, // Between `position_yup` and `end_position_yup`
    Funnel   // Particles that fly to one point, or away from it with flag 1
};

struct WorldFxEvent {
    WorldFxKind kind = WorldFxKind::Explosion;
    Vec3 position_yup{};
    Vec3 end_position_yup{};
    f32 magnitude = 0.0f;
    f32 radius = 0.0f;
    f32 duration = 0.0f;
    f32 frequency = 0.0f;
    u8 color_r = 255;
    u8 color_g = 255;
    u8 color_b = 255;
    u8 color_a = 255;
    i32 spawnflags = 0;
};

enum class StoryEventKind : u8 { Title, Music, Autosave, EndSection, Decal };

struct StoryEvent {
    StoryEventKind kind = StoryEventKind::Title;
    std::string title; // Its name in `titles.txt`. For a Decal the name of the infodecal that appears
    i32 track = 0;     // A CD track. 0 or less stops the music
};

struct PlayerPushEvent {
    Vec3 velocity_goldsrc{};
    bool additive = true;
    bool once_impulse = false;
    bool hold = false; // Something carries the player with this velocity, and nothing else moves the player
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
    std::string targetname;
    bool start_silent = false;
    bool is_one_shot = false;
    bool play_everywhere = false;
    bool playing = false;
    i32 id = 0;
    bool killed = false;
};

struct WorldSoundEvent {
    std::string sound_path;
    Vec3 position_yup{};
    f32 volume = 0.85f;
    f32 pitch = 1.0f;
    bool spatial = true;
    i32 ambient_id = 0;
    bool stop = false;
    bool loop = false;
};

struct SentenceEvent {
    std::string sentence;
    Vec3 position_yup{};
    f32 volume = 1.0f;
    bool spatial = true;
};

struct TeleportEvent {
    Vec3 floor_goldsrc{}; // Where the player's feet go
    f32 dest_yaw_radians = 0.0f;
};

struct ChangeLevelRequest {
    struct Companion { // An NPC that follows the player
        std::string classname;
        std::unordered_map<std::string, std::string> spawn_keys;
        Vec3 offset_goldsrc{}; // From the landmark, like the offset of the player
        f32 yaw_radians = 0.0f;
        f32 health = 0.0f;
    };
    struct Crate {
        std::string targetname;
        Vec3 size{};
        Vec3 home_offset_goldsrc{}; // Its lowest corner when nobody has pushed it yet, from the landmark
        Vec3 offset_goldsrc{};      // Its lowest corner now
        f32 health = 0.0f;
    };
    std::vector<Companion> companions;
    std::vector<Companion> visitors; // Named characters nearby. One comes along if a scene of the next map waits for him
    std::vector<Crate> crates;
    std::string map_name;
    std::string landmark_name;
    bool has_landmark = false;
    Vec3 player_offset_goldsrc{};
    bool has_tram = false;
    std::string tram_targetname;
    Vec3 tram_offset_goldsrc{};
    f32 tram_speed = 0.0f;
    f32 tram_yaw = 0.0f;
    std::string changetarget;
    std::unordered_map<std::string, int> global_states;
};

// Companions of the player on their way into another map, and in its saved games (world_sim_transitions.cpp)
[[nodiscard]] std::vector<formats::BspEntityData> arriving_companions(const ChangeLevelRequest& req, const formats::BspWorldMesh& mesh);
void add_companions(formats::BspWorldMesh& mesh, const std::vector<formats::BspEntityData>& companions);
void write_companions(std::ostream& out, const std::vector<formats::BspEntityData>& companions);
[[nodiscard]] std::vector<formats::BspEntityData> read_companions(std::string_view saved);

struct ReplicatedBrushState {
    u16 entity_index = 0;
    u8 state = 0;
    bool broken = false;
    f32 progress = 0.0f;
};

struct DirtyVertexSlice {
    u32 first_vertex = 0;
    std::vector<formats::BspRenderVertex> vertices;
};

struct SubmodelTexFrameEvent {
    u32 submodel_index = 0;
    u8 frame = 0; // 0 = +0 base texture, 1 = +a alternate texture (#45, #48)
};

struct SpriteToggleEvent {
    u32 sprite_index = 0;
    bool active = true; // Visibility toggle for named env_sprite / env_glow (#45, #48)
};

struct MapFogState {
    bool present = false;
    bool active = false;
    Vec3 color{0.50f, 0.55f, 0.60f};
    f32 density = 0.0f;
    f32 start_dist = 0.0f;
    f32 end_dist = 4096.0f;
    std::string targetname;
    bool killed = false;
};

// The item a crate or breakable brush drops, by the map's `spawnobject`, and where it lies inside.
struct CrateItem {
    const char* classname = nullptr;
    Vec3 origin_goldsrc{};
};
[[nodiscard]] std::optional<CrateItem> crate_item_of(
    const formats::BspEntityData& ent,
    const formats::BspWorldMesh& mesh
);

// Evaluates the 12 classic Quake/GoldSrc lightstyle animations (0..11) at 10 Hz.
// Returns intensity multipliers where 'm' == 1.0f, 'a' == 0.0f, 'z' == ~2.08f.
[[nodiscard]] std::array<f32, 12> evaluate_goldsrc_lightstyles(f32 time_seconds) noexcept;

// Built-in GoldSrc interactive brush entity, vehicle, turret & trigger simulator (works standalone without game DLLs).
class WorldSimulation {
public:
    void clear();
    void load_from_world(
        const formats::BspWorldMesh& mesh,
        bool is_deathmatch = false,
        bool allow_monsters = false,
        bool defer_auto_triggers = false
    );
    // Restores broken breakables, doors, buttons, pushables, vehicles, turrets, and chargers for a new CS round.
    void reset_for_new_round();
    // Snaps ground pickups and standing NPCs downward to the BSP floor (GoldSrc DROP_TO_FLOOR).
    void ground_entities(const physics::BspCollisionWorld& collision);
    void bind_pickup_mesh(
        Vec3 origin_goldsrc,
        u32 first_vertex,
        std::vector<formats::BspRenderVertex> base_vertices
    );

    // Advances moving brush entities, vehicles, turrets, checks Use/Touch triggers, and emits sound/teleport events.
    void step(
        Vec3 player_origin_goldsrc,
        Vec3 player_eye_yup,
        Vec3 look_dir_yup,
        bool use_pressed,
        f32 dt,
        const physics::BspCollisionWorld* collision = nullptr,
        bool player_crouching = false
    );

    // Controllable Map Vehicles (`func_tracktrain` + `func_traincontrols`, `func_vehicle` + `func_vehiclecontrols`)
    // & Mounted Weapons/Turrets (`func_tank`, `func_tankmortar`, `func_tanklaser`, `func_tankrocket`)
    void set_vehicle_control_input(const VehicleControlInput& input) noexcept { vehicle_input_ = input; }
    [[nodiscard]] bool is_controlling_vehicle() const noexcept { return controlled_vehicle_id_ > 0; }
    [[nodiscard]] bool is_controlling_turret() const noexcept { return controlled_turret_id_ > 0; }
    [[nodiscard]] i32 controlled_vehicle_id() const noexcept { return controlled_vehicle_id_; }
    [[nodiscard]] i32 controlled_turret_id() const noexcept { return controlled_turret_id_; }
    [[nodiscard]] int controlled_vehicle_gear() const noexcept { return controlled_vehicle_gear_; }
    [[nodiscard]] f32 controlled_vehicle_speed() const noexcept;
    void dismount_vehicle_and_turret() noexcept;
    [[nodiscard]] std::vector<TurretFireEvent> take_turret_fire_events();

    // Triggers all entities whose targetname matches `target`.
    void fire_target(std::string_view target);

    // Deals weapon/melee damage to a brush entity (shatters func_breakable, presses shootable func_button).
    // Returns true if an interactive entity was hit.
    bool damage_entity(i32 entity_id, f32 damage);
    // Applies radial explosion damage (with optional world LOS check) to intact breakables/breakable pushables.
    u32 damage_breakables_in_radius(
        Vec3 origin_goldsrc,
        f32 radius,
        f32 max_damage,
        const physics::BspCollisionWorld* collision = nullptr
    );

    // Triggers a nearby closed door, button, or elevator platform for an AI actor (bot +use).
    bool trigger_nearby_use(Vec3 actor_origin_goldsrc, f32 max_dist = 112.0f);

    // Call after `step`, with the solids it left behind. A player whom a func_pushable crate carried into a wall stays
    // in front of it, and one inside a crate gets out, but only on a way that is free. Returns true if they moved.
    bool free_player_from_crates(
        Vec3& player_origin_goldsrc,
        Vec3 origin_before_goldsrc, // before the crates and other movers moved
        i32 ground_entity_id,
        bool player_crouching,
        const physics::BspCollisionWorld& collision
    ) const noexcept;

    // GoldSrc `CBaseDoor::Blocked`. Call after `step` for a player who could not be pushed out of the way.
    // Each func_door / func_door_rotating that moved into the player goes back to where it was, deals its `dmg`,
    // and turns around together with its paired doors, unless `wait` is negative. Doors that turn around the X or
    // Y axis only deal their `dmg`. Returns true if a door was blocked, so the solid boxes have to be collected
    // again. Moves the player only to undo a rounding error.
    bool block_doors(Vec3& player_origin_goldsrc, bool player_crouching, const physics::BspCollisionWorld& collision);

    struct ChargerStationInfo {
        i32 entity_id = -1;
        bool is_health = true; // true = func_healthcharger, false = func_recharge
        Vec3 use_pos_g{};      // Stand position in front of wall brush
        Vec3 center_g{};       // Brush center
        f32 remaining_juice = 0.0f;
    };
    struct CrossfireSirenEvent {
        bool triggered = false;
        Vec3 button_pos_g{};
    };
    [[nodiscard]] std::vector<ChargerStationInfo> export_charger_stations() const;
    f32 drain_charger(i32 entity_id, f32 requested_units);
    [[nodiscard]] CrossfireSirenEvent take_crossfire_siren_event() noexcept;

    [[nodiscard]] std::vector<physics::DynamicSolidBox> collect_solid_boxes() const;
    [[nodiscard]] const std::vector<physics::VolumeBox>& water_volumes() const noexcept { return water_volumes_; }
    [[nodiscard]] const std::vector<physics::VolumeBox>& ladder_volumes() const noexcept { return ladder_volumes_; }
    [[nodiscard]] const std::vector<AmbientEmitter>& ambient_emitters() const noexcept { return ambients_; }

    [[nodiscard]] std::vector<DirtyVertexSlice> take_dirty_vertex_slices();
    [[nodiscard]] std::vector<SubmodelTexFrameEvent> take_submodel_tex_frame_events();
    [[nodiscard]] std::vector<SpriteToggleEvent> take_sprite_toggle_events();
    [[nodiscard]] std::vector<ReplicatedBrushState> export_replicated_states() const;
    void apply_replicated_states(std::span<const ReplicatedBrushState> states);
    [[nodiscard]] std::vector<WorldSoundEvent> take_sound_events();
    [[nodiscard]] std::vector<SentenceEvent> take_sentence_events();
    [[nodiscard]] std::vector<TeleportEvent> take_teleport_events();
    [[nodiscard]] std::vector<StoryEvent> take_story_events();
    [[nodiscard]] std::vector<PickupEvent> take_pickup_events();
    [[nodiscard]] std::vector<DamageEvent> take_damage_events();
    [[nodiscard]] std::vector<PlayerPushEvent> take_push_events();
    // Checks whether an entity AABB (e.g. CS bot) overlaps an active trigger_teleport
    [[nodiscard]] std::optional<std::pair<Vec3, f32>> check_teleport_overlap(
        Vec3 pos_g, f32 half_xy = 16.0f, f32 half_z = 36.0f) const;

    struct ActorVolumeEffects {
        f32 hurt_damage = 0.0f;
        bool hurt_hit = false;
        Vec3 push_velocity_g{};
        bool push_once_impulse = false;
    };
    // Queries overlapping trigger_hurt, func_conveyor, and trigger_push volumes for an AI actor AABB.
    [[nodiscard]] ActorVolumeEffects query_actor_volume_effects(
        Vec3 pos_g, f32 half_xy = 16.0f, f32 half_z = 36.0f) const noexcept;
    // The zones and the teleport at the place of a player. See world_sim_zones.cpp.
    [[nodiscard]] physics::ZoneEffects zone_effects(const physics::PlayerMove& player, const physics::BspCollisionWorld& collision) const;
    [[nodiscard]] std::optional<Vec3> teleport_of(const physics::PlayerMove& player, const physics::BspCollisionWorld& collision) const;
    // Finds the highest solid moving brush platform/train/door beneath an actor's feet and returns its frame delta.
    [[nodiscard]] bool query_actor_ground_mover(
        Vec3 feet_g, f32 half_xy, i32& out_entity_id, Vec3& out_frame_delta_g, f32& out_top_z) const noexcept;
    [[nodiscard]] std::vector<WorldFxEvent> take_fx_events();
    [[nodiscard]] bool take_weapon_strip_event();
    [[nodiscard]] ChangeLevelRequest take_changelevel_request();
    bool apply_landmark_transition(const ChangeLevelRequest& req, Vec3& out_player_origin_goldsrc);

    [[nodiscard]] f32 player_gravity_scale() const noexcept { return player_gravity_scale_; }
    [[nodiscard]] f32 player_friction_scale() const noexcept { return player_friction_scale_; }
    [[nodiscard]] const std::unordered_map<std::string, int>& global_states() const noexcept { return global_states_; }
    void set_global_state(std::string_view name, int state);
    void set_player_has_suit(bool has_suit) noexcept {
        player_has_suit_ = has_suit;
        if (has_suit) {
            global_states_["suit_equipped"] = 1;
        } else {
            global_states_.erase("suit_equipped");
        }
    }
    [[nodiscard]] bool player_has_suit() const noexcept { return player_has_suit_; }
    // Monsters leave a dead player alone, and scientists look at the health. Call before `step`.
    void set_player_health(f32 health) noexcept { player_health_ = health; }
    void set_player_walk(Vec3 velocity_goldsrc) noexcept { player_walk_ = velocity_goldsrc; } // Where the keys want to go; pushes crates
    [[nodiscard]] bool player_is_held() const noexcept; // By a barnacle
    // What a trigger_camera shows instead of the player's view. In GoldSrc coordinates
    struct CameraView {
        Vec3 origin_goldsrc{};
        Vec3 look_goldsrc{};
        bool freezes_player = false;
    };
    [[nodiscard]] std::optional<CameraView> camera_view() const;
    // player_loadsaved: the screen stays dark until the engine has loaded the last saved game
    [[nodiscard]] std::optional<WorldFxEvent> failure_fade() const;
    [[nodiscard]] bool take_reload_request() noexcept;
    [[nodiscard]] std::vector<std::string> take_message_events();
    // Gunfire and explosions. The tentacle is blind and only hears. Steps of the player are known already.
    void report_noise(Vec3 pos_goldsrc, f32 radius);

    [[nodiscard]] u32 interactive_entity_count() const noexcept { return static_cast<u32>(entities_.size()); }
    [[nodiscard]] u32 pickup_count() const noexcept; // Without the ones still in a crate
    struct PickupItem {
        PickupKind kind = PickupKind::Health;
        WeaponId weapon = WeaponId::Handgun9mm;
        int amount = 25;
        Vec3 origin_goldsrc{};
        f32 respawn_timer = 0.0f;
        u32 first_vertex = 0;
        u32 vertex_count = 0;
        std::vector<formats::BspRenderVertex> base_vertices;
        std::string target;
        std::vector<PickupEvent> extra_items; // Additional items packed inside a `weaponbox`
        i32 crate_id = 0;      // The brush that drops it, or 0
        bool in_crate = false; // Nobody can see or take it until that brush breaks
        bool falling = false;  // Just dropped, and not on the floor yet
        std::string dispenser{}; // Name of the soda machine that it comes from
        Vec3 slot{};             // Where the machine drops it
        int cans_left = 0;
        f32 hold = 0.0f;         // Seconds until it can be taken
    };
    [[nodiscard]] const std::vector<PickupItem>& pickups() const noexcept { return pickups_; }
    void set_item_there(std::size_t index, bool is_there); // A server says so
    bool try_collect_pickup_for_actor(
        Vec3 actor_origin_goldsrc,
        const std::function<bool(const PickupItem&)>& wants_pickup,
        PickupItem& out_collected,
        f32 collect_radius = 48.0f
    );
    [[nodiscard]] u32 intact_breakable_count() const noexcept;
    [[nodiscard]] bool has_nearby_usable() const noexcept { return has_nearby_usable_; }
    [[nodiscard]] MoverState entity_state_by_targetname(std::string_view targetname) const noexcept;
    [[nodiscard]] Vec3 entity_offset_by_targetname(std::string_view targetname) const noexcept;
    [[nodiscard]] Vec3 entity_frame_delta(i32 entity_id) const noexcept;
    [[nodiscard]] Vec3 entity_angle_delta_deg(i32 entity_id) const noexcept;
    [[nodiscard]] bool is_entity_moving(i32 entity_id) const noexcept;
    // A train with `dmg` hurts a rider who is caught between it and a wall.
    void crush_rider(i32 train_id, Vec3 origin_goldsrc, u32 hull_index, const physics::BspCollisionWorld& collision);
    [[nodiscard]] i32 entity_id_by_targetname(std::string_view targetname) const noexcept;
    // Whether a jumping player is still inside this brush, like in the tram, or above it. Never for brushes that only turn.
    [[nodiscard]] bool is_inside_or_above(i32 entity_id, Vec3 origin_goldsrc) const noexcept;
    [[nodiscard]] f32 entity_yaw_by_targetname(std::string_view targetname) const noexcept;
    [[nodiscard]] f32 entity_yaw_delta(i32 entity_id) const noexcept;
    [[nodiscard]] Vec3 entity_world_pivot(i32 entity_id) const noexcept;
    [[nodiscard]] u8 entity_tex_frame_by_targetname(std::string_view targetname) const noexcept;
    [[nodiscard]] bool sprite_active_by_targetname(std::string_view targetname) const noexcept;
    void evaluate_lightstyle_scales_64(f32 time_seconds, std::span<f32, 64> out_scales) const noexcept;
    [[nodiscard]] bool is_lightstyle_active(u8 style) const noexcept;
    [[nodiscard]] const MapFogState& map_fog() const noexcept { return map_fog_; }
    [[nodiscard]] u8 active_room_type() const noexcept { return active_room_type_; }
    [[nodiscard]] bool has_active_room_type() const noexcept { return has_active_room_type_; }

    // NPC / Monster simulation & combat queries (with per-bone Studio OBB hitgroup multipliers)
    [[nodiscard]] const std::vector<NpcEntity>& npcs() const noexcept { return npcs_; }
    [[nodiscard]] u32 npc_count() const noexcept { return static_cast<u32>(npcs_.size()); }
    [[nodiscard]] u32 alive_npc_count() const noexcept;
    [[nodiscard]] NpcRaycastHit raycast_npc_hitbox(Vec3 start_goldsrc, Vec3 end_goldsrc) const noexcept;
    [[nodiscard]] i32 raycast_npc(Vec3 start_goldsrc, Vec3 end_goldsrc, f32& out_fraction, Vec3& out_hit_pos) const noexcept;
    bool damage_npc(i32 npc_id, f32 damage);
    void notify_npc_script_finished(i32 npc_id);

    // Appends a stable key for everything the player may have set in motion within `radius` of `player_g`:
    // moved doors, pressed buttons, broken brushes, touched triggers, and items taken anywhere.
    void append_interaction_keys(Vec3 player_g, f32 radius, std::vector<u32>& out) const;

    // Appends every crate and breakable within `radius` of `player_g`, and every broken one.
    void probe_brushes(Vec3 player_g, f32 radius, std::vector<BrushProbe>& out) const;

    // Appends every button, wheel, door, lift and train.
    void probe_movers(std::vector<MoverProbe>& out) const;
    // Appends the movers that a button or wheel reaches, also through relays and `multi_manager`s that are free now.
    void movers_behind(i32 id, std::vector<MoverLink>& out) const;

    // Save / Load state serialization (key=value lines)
    void serialize_state(std::string& out) const;
    void deserialize_state(std::string_view data);

private:
    struct TeleportDest {
        std::string targetname;
        Vec3 origin_goldsrc{};
        f32 yaw_radians = -0.5f * math::kPi; // The way of angle 0
    };

    struct StoryEntity {
        StoryEvent event;
        std::string targetname;
        std::string sound;
        Vec3 origin_goldsrc{};
        f32 radius = 0.0f; // More than 0 = it also starts when the player is this close
        f32 volume = 1.0f;
        bool once = true;
        bool done = false;
    };

    struct TriggerRelay {
        std::string targetname;
        std::string target;
        std::string killtarget;
        f32 delay = 0.0f;
        int trigger_state = 2; // 0 = Off, 1 = On, 2 = Toggle
        bool remove_on_fire = false;
        bool fired = false;
    };

    struct MultiManagerEntry {
        std::string target;
        f32 delay = 0.0f;
    };

    struct MultiManager {
        std::string targetname;
        std::vector<MultiManagerEntry> entries;
        i32 spawnflags = 0;
        f32 running_timer = 0.0f;
        bool killed = false;
    };

    struct PendingTargetFire {
        std::string target;
        f32 timer = 0.0f;
        int trigger_state = 2;
        std::string caller_key;
        std::string killtarget;
    };

    struct AutoTrigger {
        std::string targetname;
        std::string target;
        std::string killtarget;
        std::string globalstate;
        f32 delay = 0.0f;
        int trigger_state = 1; // GoldSrc CAutoTrigger: 0=Off, 1=On (default), 2=Toggle
        bool remove_on_fire = false; // SF_AUTO_FIREONCE (spawnflags & 1)
        bool fired_this_load = false;
        bool removed = false;
    };

    struct EnvRender {
        std::string targetname;
        std::string target;
        u8 rendermode = 0;
        u8 renderamt = 0;
        u8 renderfx = 0;
        Vec3 render_color{1.0f, 1.0f, 1.0f};
        bool has_render_color = false;
        i32 spawnflags = 0;
        bool killed = false;
    };

    struct EnvGlobal {
        std::string targetname;
        std::string globalstate;
        std::string killtarget;
        i32 initialstate = 0;
        i32 triggermode = 0;
        i32 spawnflags = 0;
        bool killed = false;
    };

    struct TriggerCounter {
        std::string targetname;
        std::string target;
        std::string killtarget;
        i32 count = 2;
        i32 current_count = 0;
        f32 delay = 0.0f;
        bool repeatable = false;
        bool fired = false;
        bool killed = false;
    };

    struct GameCounterSet {
        std::string targetname;
        std::string target;
        i32 value = 0;
        bool remove_on_fire = false;
        bool fired = false;
        bool killed = false;
    };

    struct EnvFxEntity {
        WorldFxKind kind = WorldFxKind::Explosion;
        std::string targetname;
        std::string target;
        Vec3 origin_goldsrc{};
        f32 magnitude = 100.0f;
        f32 radius = 250.0f;
        f32 duration = 1.0f;
        f32 frequency = 2.5f;
        u8 color_r = 255;
        u8 color_g = 255;
        u8 color_b = 255;
        u8 color_a = 255;
        i32 spawnflags = 0;
        f32 active_timer = 0.0f;
        f32 beam_damage_cooldown = 0.0f;
        bool active = false;
        bool killed = false;
        bool fires_once = false;
        Vec3 size_goldsrc{}; // Of a volume with bubbles
    };

    struct GamePlayerEquip {
        std::string targetname;
        i32 spawnflags = 0;
        std::vector<PickupEvent> items;
        bool killed = false;
    };

    struct Multisource {
        std::string targetname;
        std::string target;
        std::string killtarget;
        std::string globalstate;
        i32 expected_inputs = 1;
        i32 active_count = 0;
        std::vector<std::string> active_callers;
        bool active = false;
        bool killed = false;
    };

    struct ScriptedSentence {
        std::string targetname;
        std::string sentence;
        std::string entity_name;
        std::string target;
        std::string killtarget;
        Vec3 origin_goldsrc{};
        bool has_origin = false;
        f32 volume = 1.0f;
        bool spatial = true;
        bool is_speaker = false;
        i32 spawnflags = 0;
        bool fired = false;
        bool killed = false;
    };

    struct ScriptedSequence {
        std::string targetname;
        std::string entity_name;
        std::string idle_sequence;
        std::string play_sequence;
        Vec3 origin_goldsrc{};
        bool has_origin = false;
        f32 yaw_radians = 0.0f;
        bool has_angles = false;
        i32 move_to = 0;
        f32 radius = 0.0f;
        std::string target;
        std::string killtarget;
        i32 spawnflags = 0;
        f32 repeat_seconds = 0.0f; // More than 0 = play again this long after the end
        f32 delay = 0.0f;          // From the end until the targets fire
        f32 timer = 0.0f;
        bool fired = false;
        bool killed = false;
        bool running = false;   // An NPC is on its way to the mark, or plays
        bool waiting = false;   // Triggered, but its NPC is not there or busy with another sequence
        bool completed = false; // Played to the end at least once
    };

    struct MonsterMaker {
        std::string targetname;
        std::string target;        // Fires each time a monster appears
        std::string monster_class;
        std::string child_name;    // Targetname of the monsters
        Vec3 origin_goldsrc{};
        f32 yaw_degrees = 0.0f;
        i32 remaining = 0;         // Monsters still to come. -1 = no limit
        i32 max_live = 0;          // Living at the same time. 0 = no limit
        f32 delay = 0.0f;
        f32 timer = 0.0f;
        i32 spawnflags = 0;
        bool corpses_fade = false;
        bool active = false;
        bool make_one = false;     // Triggered, and has to make one monster
        bool killed = false;
    };

    struct PathNode {
        Vec3 origin{};
        std::string targetname;
        std::string target;
        std::string altpath;
        std::string netname; // HL1 path_track "Fire on Pass"
        std::string message; // HL1 path_track "Fire on Dead End" / path_corner fire
        f32 speed = 0.0f;
        f32 wait = 0.0f;
        i32 spawnflags = 0;
        bool is_path_track = false;
        bool use_altpath = false;
        bool fired_once = false;
    };

    struct BrushEntity {
        i32 id = 0;
        BrushEntityKind kind = BrushEntityKind::Door;
        u32 submodel_index = 0;
        std::string targetname;
        std::string target;
        std::string killtarget;
        std::string netname;
        std::string master;
        std::string sound_open;
        std::string sound_close;
        std::string sound_locked;

        // Geometry & vertex slice cache for live GPU animation
        u32 first_vertex = 0;
        std::vector<formats::BspRenderVertex> base_vertices;
        Vec3 base_mins_goldsrc{};
        Vec3 base_maxs_goldsrc{};
        Vec3 pivot_goldsrc{};

        // Motion parameters
        Vec3 move_dir_goldsrc{0.0f, 0.0f, 1.0f};
        Vec3 rot_axis{0.0f, 0.0f, 1.0f};
        f32 travel_distance = 64.0f; // Units for linear movers, degrees for rotating doors
        f32 speed = 100.0f;
        f32 return_speed = 0.0f;
        bool auto_return = false;
        f32 wait_seconds = 3.5f;
        f32 delay = 0.0f;
        bool stay_pushed = false; // wait < 0 on func_button / func_rot_button (stays pushed even with TOGGLE)
        bool solid = true;
        bool touch_activatable = true;
        bool use_activatable = false;
        i32 spawnflags = 0;

        // Runtime state
        MoverState state = MoverState::Closed;
        f32 progress = 0.0f; // 0 = closed, 1 = open
        f32 prev_progress = 0.0f; // Before this frame's movement
        f32 wait_timer = 0.0f;
        f32 cooldown = 0.0f;
        f32 health = 25.0f;
        f32 charger_pool = 50.0f;
        f32 charger_accum = 0.0f;
        f32 hurt_damage = 15.0f; // `dmg` of a trigger_hurt, or of a door or lift that is blocked
        f32 explode_magnitude = 0.0f;
        i32 spawn_object = 0; // HL1 func_breakable `spawnobject` (1..21)
        f32 gravity_scale = 1.0f;
        f32 friction_scale = 1.0f; // HL1 func_friction `modifier / 100.0f`
        f32 cur_angle_deg = 0.0f;
        bool is_glass = false;
        u8 break_material = 1; // GoldSrc Breakable material (0=Glass, 1=Wood, 2=Metal, 4=Cinder, 8=Rocks)
        bool unbreakable = false;
        bool broken = false;
        bool fired_once = false;
        bool dirty = false;
        bool active = true;
        i32 story_index = -1; // What a touch of this trigger tells the player
        bool suppressed_until_exit = false;
        bool killed = false;
        bool momentary_reversing = false;
        bool momentary_driven = false; // Driven proportionally by a momentary_rot_button (#46)
        bool tank_is_laser = false;
        u8 tex_frame = 0;              // GoldSrc pev->frame (0 = +0, 1 = +a) for toggleable lights (#45, #48)
        bool start_invisible = false;  // Starts collapsed (rendermode != 0 && renderamt == 0) until env_render (#45, #48)

        // Train / TrackTrain / Vehicle / TrackChange / Pushable / ChangeLevel state
        Vec3 offset_g{};
        f32 float_depth = 1e9f; // How deep a crate sits in water. More than its height = it sinks
        Vec3 ref_point{};
        i32 cur_node = -1;
        i32 next_node = -1;
        f32 cur_speed = 0.0f;
        f32 start_speed = 0.0f;
        f32 train_damage = 0.0f; // `dmg` of a train, for a rider it crushes
        f32 height_offset = 0.0f;
        f32 vehicle_length = 128.0f;
        f32 vehicle_width = 64.0f;
        bool moving = false;
        bool gun_target = false;   // `func_guntarget`: drives along its path until it is shot (#48)
        f32 gun_target_health = 0.0f;
        std::string shot_target;   // what fires when it is shot
        bool reverse_gear = false;
        bool yaw_follow = false;
        bool start_open = false;          // SF_DOOR_START_OPEN
        bool start_open_waiting = false;  // START_OPEN door resting at Open until triggered
        bool plat_starts_bottom = false;
        bool plat_waiting_at_top = false; // Named non-toggle func_plat rests at top until first call
        f32 plat_rotation_deg = 0.0f;     // func_platrot total rotation between bottom (0) and top (deg)
        bool toggle_door = false;
        bool reverses_when_blocked = true; // The map's own `wait` is 0 or more (toggle doors overwrite wait_seconds)
        bool changelevel_use_only = false;
        std::string landmark_name;
        std::string changetarget;
        std::string track_train_name;
        std::string top_track;
        std::string bottom_track;
        f32 wheels = 50.0f;
        f32 cur_yaw_radians = 0.0f;
        f32 base_yaw_radians = 0.0f;
        f32 frame_yaw_delta = 0.0f;
        Vec3 frame_angle_delta_deg{};
        Vec3 frame_delta{};
        i32 parent_mover_id = -1; // Elevator/platform/tram carrying an interior func_button or cabin door
        Vec3 parent_pivot_goldsrc{};
        bool parent_yaw_follow = false;
        bool is_track_autochange = false;
        bool trackchange_carrying_train = false;

        // Mounted Turret (`CFuncTank`: func_tank / func_tankmortar / func_tanklaser / func_tankrocket)
        TankWeaponKind tank_kind = TankWeaponKind::Bullet;
        bool tank_controllable = false;
        f32 tank_yaw_rate_deg = 120.0f;
        f32 tank_yaw_range_deg = 90.0f;
        f32 tank_pitch_rate_deg = 90.0f;
        f32 tank_pitch_range_deg = 45.0f;
        f32 tank_pitch_radians = 0.0f;
        Vec3 tank_barrel_local_g{32.0f, 0.0f, 0.0f};
        f32 tank_fire_rate = 6.0f;
        f32 tank_fire_cooldown = 0.0f;
        f32 tank_damage = 12.0f;
        f32 tank_spread = 0.02f;
        f32 tank_min_range = 0.0f;
        f32 tank_max_range = 2048.0f;
    };

    // What the parts of one step() share.
    struct StepFrame {
        Vec3 player_origin_goldsrc{};
        Vec3 player_eye_yup{};
        Vec3 look_dir_yup{};
        bool use_pressed = false;
        bool use_just_pressed = false;
        bool player_crouching = false;
        f32 dt = 0.0f;
        const physics::BspCollisionWorld* collision = nullptr;
        Vec3 prev_p_origin{};
        Vec3 p_min{}; // The player's box
        Vec3 p_max{};
        Vec3 swept_p_min{}; // The same box, stretched over this step's movement
        Vec3 swept_p_max{};
        std::vector<std::pair<Vec3, Vec3>> train_boxes; // Moving trains only
        std::vector<std::pair<Vec3, Vec3>> pushable_boxes;
    };

    // The best things in reach to press [E] on.
    struct UseTarget {
        BrushEntity* brush = nullptr;
        f32 brush_score = 1e9f;
        f32 brush_facing = -1.0f;
        NpcEntity* npc = nullptr;
        f32 npc_score = 1e9f;
    };

    bool load_story_entity(const formats::BspEntityData& ent);
    void load_scenery(const formats::BspEntityData& ent, bool monsters_allowed);
    void load_gib_shooter(const formats::BspEntityData& ent);
    void load_funnel(const formats::BspEntityData& ent);
    void load_bubbles(const formats::BspEntityData& ent, const physics::VolumeBox& box);
    void step_bubbles(Vec3 player_goldsrc, f32 dt);
    void load_soda_machine(const formats::BspEntityData& ent);
    void dispense_can(const std::string& name);
    void tell_story(StoryEntity& se);
    void fire_story_entities(const std::string& name);
    void kill_story_entities(const std::string& name);
    void step_story_entities(Vec3 player_origin_goldsrc);
    void step_delayed_fires(f32 dt);
    void step_env_sound_zones(Vec3 player_eye_yup, const physics::BspCollisionWorld* collision);
    void build_step_boxes(StepFrame& frame) const;
    void drive_momentary_targets(BrushEntity& crank, f32 prev_prog);
    void step_momentary_button(BrushEntity& ent, Vec3 emin, Vec3 emax, const StepFrame& frame);
    void consider_brush_for_use(BrushEntity& ent, Vec3 emin, Vec3 emax, const StepFrame& frame, UseTarget& use);
    [[nodiscard]] bool is_brush_touched(const BrushEntity& ent, Vec3 emin, Vec3 emax, const StepFrame& frame) const;
    [[nodiscard]] bool is_in_zone(const BrushEntity& ent, Vec3 from, Vec3 to, u32 hull, const physics::BspCollisionWorld* collision) const noexcept;
    [[nodiscard]] bool is_npc_in_zone(const BrushEntity& ent, const NpcEntity& npc, const physics::BspCollisionWorld* collision) const noexcept;
    void step_trigger_hurt(BrushEntity& ent, Vec3 emin, Vec3 emax, bool overlapping, const physics::BspCollisionWorld* collision);
    void touch_brush(BrushEntity& ent, Vec3 emin, Vec3 emax, const StepFrame& frame);
    void step_brush_interactions(const StepFrame& frame, UseTarget& use);
    void find_usable_npc(const StepFrame& frame, UseTarget& use);
    void apply_use(const StepFrame& frame, const UseTarget& use);
    void step_pickups(const StepFrame& frame);
    void emit_pickup_slice(const PickupItem& pk, bool visible);
    void drop_crate_item(const BrushEntity& crate);
    void step_movers(f32 dt);

    void fire_target_impl(std::string_view target, int depth, int trigger_state = 2, std::string_view caller_key = {});
    void fire_entity_targets(const BrushEntity& ent, int trigger_state = 2);
    void kill_target(std::string_view name);
    void activate_entity(BrushEntity& ent, int trigger_state = 2);
    void break_entity(BrushEntity& ent);
    // Scripted sequences and monstermakers (world_sim_scripts.cpp)
    void load_scripted_sequence(const formats::BspEntityData& ent);
    [[nodiscard]] NpcEntity* find_script_actor(const ScriptedSequence& sq);
    void trigger_scripted_sequence(ScriptedSequence& sq, int depth);
    void play_npc_script(NpcEntity& npc, std::string animation, int depth);
    void release_npc_script(NpcEntity& npc);
    void finish_npc_script(NpcEntity& npc, int depth);
    void step_scripted_sequences(Vec3 player_origin_goldsrc, f32 dt);
    void load_monster_maker(const formats::BspEntityData& ent);
    void create_monster_maker_pools();
    void trigger_monster_maker(MonsterMaker& mk, int trigger_state);
    void step_monster_makers(Vec3 player_min, Vec3 player_max, f32 dt, const physics::BspCollisionWorld* collision);
    void make_monster(
        std::size_t maker_index, Vec3 player_min, Vec3 player_max, const physics::BspCollisionWorld* collision
    );
    void fire_script_entities(const std::string& name, int depth, int trigger_state);
    void kill_script_entities(const std::string& name);
    void serialize_scripts(std::ostream& out) const;
    bool deserialize_script_line(const std::string& tag, std::istream& in);
    struct MonsterClip;
    [[nodiscard]] const MonsterClip* find_monster_clip(const NpcEntity& npc, Vec3 feet_goldsrc) const noexcept;
    [[nodiscard]] bool place_npc(NpcEntity& npc, Vec3 feet_goldsrc) const noexcept;

    // NPCs (world_sim_npcs.cpp) and monsters (world_sim_monsters.cpp)
    struct NpcFrame { // Everything in GoldSrc coordinates
        Vec3 player{};
        Vec3 player_eye{};
        Vec3 player_look{};
        Vec3 player_min{};
        Vec3 player_max{};
        f32 dt = 0.0f;
        const physics::BspCollisionWorld* collision = nullptr; // Null when there is no valid one
    };
    // Ways around corners (world_sim_paths.cpp)
    [[nodiscard]] BrushEntity* door_for_npc(const NpcEntity& npc, i32 entity_id);
    void open_door_for_npc(const NpcEntity& npc, i32 entity_id);
    [[nodiscard]] bool can_walk(const NpcEntity& npc, Vec3 from, Vec3 to, const NpcFrame& f, WalkObstacles& met);
    [[nodiscard]] bool can_walk_straight(const NpcEntity& npc, Vec3 from, Vec3 to, const NpcFrame& f);
    void step_walk_nodes(const NpcFrame& f);
    [[nodiscard]] Vec3 walk_floor(std::size_t index, const NpcFrame& f);
    [[nodiscard]] std::vector<Vec3> find_way(const NpcEntity& npc, Vec3 goal, const NpcFrame& f);
    void walk_npc(NpcEntity& npc, Vec3 goal, f32 distance, const NpcFrame& f);
    struct NpcEnemy {
        i32 id = -1;
        Vec3 pos{}; // Its middle
        f32 radius = 16.0f;
    };
    struct NpcShot { // Energy ball in flight
        Vec3 pos{};
        Vec3 velocity{};
        f32 damage = 0.0f;
        f32 seconds_left = 0.0f;
        i32 owner_id = -1;
        i32 target_id = -1; // Whom a `homing` one follows
        bool homing = false;
        f32 gravity = 0.0f;
        f32 splash_radius = 0.0f; // More than 0 = hurts everybody around the place where it lands
        bool explodes = false;    // With fire instead of acid
    };
    struct BossNode { // info_bigmomma
        std::string targetname;
        std::string target;       // The next node
        std::string reach_target; // Fires when the boss arrives
        std::string sequence;     // Animation at the node
        std::string presequence;  // Animation before the boss sets out for the node
        Vec3 origin_goldsrc{};
        f32 yaw_radians = 0.0f;
        f32 radius = 0.0f;
        f32 delay = 0.0f;
        f32 health = 0.0f;        // The boss fights here until it has lost this much. 0 = only passes by
        bool runs = false;        // The boss runs to the node
        bool waits = false;       // The boss stays here until the player leaves the map, and goes on in the next one
    };
    struct CameraEntity {
        std::string targetname;
        std::string target; // What it looks at. Fires when the player gets the view back
        std::string moveto; // First path_corner
        Vec3 origin{};
        Vec3 look{1.0f, 0.0f, 0.0f};
        f32 wait = 10.0f;   // Seconds. Less than 0 = until it is triggered again
        f32 speed = 0.0f;
        f32 acceleration = 500.0f;
        f32 deceleration = 500.0f;
        i32 spawnflags = 0;
        bool active = false;
        f32 time_left = 0.0f;
        Vec3 pos{};
        Vec3 dir{1.0f, 0.0f, 0.0f};
        Vec3 move_dir{};
        Vec3 velocity{};
        f32 cur_speed = 0.0f;
        f32 goal_speed = 0.0f;
        f32 distance_left = 0.0f; // To the next corner
        f32 stop_left = 0.0f;     // Seconds that it still waits at a corner
        i32 node = -1;
    };
    struct LoadSaved {
        std::string targetname;
        std::string message;
        WorldFxEvent fade{};
        f32 message_time = 0.0f;
        f32 load_time = 0.0f;
    };
    struct TransitionVolume {
        std::string name; // Of the landmark
        physics::VolumeBox box{};
    };
    struct MonsterClip {
        std::string targetname;
        physics::VolumeBox box{};
        bool killed = false;
    };
    struct Noise {
        Vec3 pos{};
        f32 radius = 0.0f;
        f32 age = 0.0f;
    };
    void step_npcs(const NpcFrame& f);
    bool step_npc_script(NpcEntity& npc, const NpcFrame& f);
    void step_npc_combat(NpcEntity& npc, const NpcFrame& f);
    void step_npc_friend(NpcEntity& npc, const NpcFrame& f);
    void step_tripmine(NpcEntity& npc, const NpcFrame& f);
    void step_barnacle(NpcEntity& npc, const NpcFrame& f);
    void step_leech(NpcEntity& npc, const NpcFrame& f);
    void step_controller(NpcEntity& npc, const NpcFrame& f);
    void step_npc_shots(const NpcFrame& f);
    void burst_npc_shot(const NpcShot& shot, const NpcFrame& f);
    void fire_npc_condition(NpcEntity& npc, i32 condition);
    [[nodiscard]] static bool npc_runs_into_player(const NpcEntity& npc, Vec3 origin, const NpcFrame& f);
    void move_npc(NpcEntity& npc, f32 step_x, f32 step_y, const NpcFrame& f);
    void fly_npc(NpcEntity& npc, Vec3 delta, const NpcFrame& f);
    void look_for_enemy(NpcEntity& npc, const NpcFrame& f);
    [[nodiscard]] bool find_npc_enemy(i32 id, const NpcFrame& f, NpcEnemy& out) const noexcept;
    [[nodiscard]] bool npc_sees(const NpcEntity& npc, const NpcEnemy& enemy, const NpcFrame& f) const noexcept;
    [[nodiscard]] bool is_in_water(Vec3 point_goldsrc, const NpcFrame& f) const noexcept;
    void hurt_npc_enemy(i32 enemy_id, f32 damage);
    void play_npc_sound(const NpcEntity& npc, const std::string& sound, f32 volume);
    void explode_tripmine(NpcEntity& npc);
    void trigger_npcs(const std::string& name, int trigger_state);
    void take_teleport(BrushEntity& ent); // Sends the player through a trigger_teleport
    void serialize_npc_ai(std::ostream& out) const;
    void deserialize_npc_ai_line(std::istream& in);

    // trigger_camera and player_loadsaved (world_sim_scripts.cpp)
    void load_camera(const formats::BspEntityData& ent);
    void trigger_camera(CameraEntity& cam, int trigger_state);
    void step_cameras(const NpcFrame& f);
    void serialize_cameras(std::ostream& out) const;
    void deserialize_camera_line(std::istream& in);
    [[nodiscard]] std::optional<Vec3> find_entity_position(const std::string& name) const;
    void load_player_loadsaved(const formats::BspEntityData& ent);
    void trigger_player_loadsaved(std::size_t index);
    void step_player_loadsaved(f32 dt);

    // Level changes (world_sim_transitions.cpp)
    [[nodiscard]] bool in_transition_volume(const std::string& landmark, Vec3 mins, Vec3 maxs) const noexcept;
    void collect_travellers(ChangeLevelRequest& req, Vec3 landmark) const;
    [[nodiscard]] std::unordered_map<std::string, std::string> boss_travel_keys(const NpcEntity& npc) const;
    void place_arriving_crates(const ChangeLevelRequest& req, Vec3 landmark);

    // Bosses (world_sim_bosses.cpp)
    void load_boss_node(const formats::BspEntityData& ent);
    void prepare_bosses();
    void step_noises(const NpcFrame& f);
    void step_tentacle(NpcEntity& npc, const NpcFrame& f);
    static void animate_tentacle(NpcEntity& npc, f32 dt);
    void strike_with_tentacle(NpcEntity& npc, Vec3 at, f32 reach, f32 damage, const NpcFrame& f);
    void step_big_momma(NpcEntity& npc, const NpcFrame& f);
    void reach_boss_node(NpcEntity& npc);
    void leap_down(NpcEntity& npc, Vec3 d, const NpcFrame& f);
    // Aircraft and birds (world_sim_flyers.cpp)
    [[nodiscard]] i32 path_corner_after(const NpcEntity& npc) const;
    void fly_aircraft(NpcEntity& npc, Vec3 wish, const NpcFrame& f);
    void step_apache(NpcEntity& npc, const NpcFrame& f);
    void step_osprey(NpcEntity& npc, const NpcFrame& f);
    void let_down_soldier(NpcEntity& soldier, const NpcEntity& osprey, std::size_t seat);
    void step_rope(NpcEntity& npc, const NpcFrame& f);
    [[nodiscard]] static bool is_aircraft(const NpcEntity& npc) noexcept;
    void explode_npc(NpcEntity& npc, f32 damage, f32 radius);
    void shoot_down(NpcEntity& npc);
    void step_crash(NpcEntity& npc, const NpcFrame& f);
    void load_flock(const formats::BspEntityData& ent);
    void step_bird(NpcEntity& npc, const NpcFrame& f);
    void push_beam_fx(Vec3 from, Vec3 to, f32 seconds, u8 r, u8 g, u8 b);
    void step_nihilanth(NpcEntity& npc, const NpcFrame& f);
    void step_dying_nihilanth(NpcEntity& npc, const NpcFrame& f);
    bool survive_boss_damage(NpcEntity& npc, f32 damage);
    void emit_env_fx(const EnvFxEntity& fx);
    void step_env_beams(Vec3 p_min, Vec3 p_max, f32 dt, const physics::BspCollisionWorld* collision);
    void queue_changelevel(BrushEntity& ent);
    void shut_door_behind_player(const ChangeLevelRequest& req);
    void emit_dirty_slice(const BrushEntity& ent);
    [[nodiscard]] f32 mover_rotation_deg(const BrushEntity& ent, f32 progress) const noexcept;
    [[nodiscard]] bool has_axis_rotation(const BrushEntity& ent) const noexcept;
    [[nodiscard]] bool is_yaw_parented_child(const BrushEntity& ent) const noexcept;
    [[nodiscard]] static bool is_turned_train(const BrushEntity& ent) noexcept; // Around its `ref_point`
    void step_mover_state(BrushEntity& ent, f32 dt);
    void step_train(BrushEntity& ent, f32 dt);
    void sync_parented_children();
    [[nodiscard]] bool train_on_trackchange(const BrushEntity& tc, const BrushEntity& train) const noexcept;
    void activate_trackchange(BrushEntity& ent);
    void activate_train(BrushEntity& ent, int trigger_state);
    void step_trackchange_carry(BrushEntity& ent);
    void finish_trackchange(BrushEntity& ent, bool finished_open);
    [[nodiscard]] bool door_holds_hull(
        const BrushEntity& door, f32 progress, Vec3 origin_goldsrc, u32 hull_index,
        const physics::BspCollisionWorld& collision
    ) const noexcept;
    void undo_door_step(BrushEntity& door);
    void turn_door_around(BrushEntity& door);
    void emit_collapsed_slice(const BrushEntity& ent);
    void fire_auto_triggers(bool only_unfired);
    [[nodiscard]] bool is_multisource_ready(const Multisource& ms) const noexcept;
    [[nodiscard]] bool is_master_triggered(std::string_view master) const noexcept;
    [[nodiscard]] Vec3 current_offset_goldsrc(const BrushEntity& ent) const noexcept;
    void entity_world_aabb(const BrushEntity& ent, Vec3& out_mins, Vec3& out_maxs) const noexcept;
    [[nodiscard]] Vec3 entity_center_yup(const BrushEntity& ent) const noexcept;
    [[nodiscard]] i32 lookup_path_node(std::string_view name) const noexcept;
    [[nodiscard]] i32 lookup_prev_path_node(i32 node_index) const noexcept;
    [[nodiscard]] f32 yaw_on_track(i32 at, i32 next, f32 otherwise) const noexcept;
    [[nodiscard]] i32 next_track_after_level_change(const BrushEntity& tram) const noexcept;

    bool try_toggle_vehicle_or_turret_use(
        Vec3 player_origin_goldsrc,
        Vec3 player_eye_yup,
        Vec3 look_dir_yup,
        bool player_crouching
    );
    [[nodiscard]] i32 train_driven_from_deck(Vec3 player_origin_goldsrc, f32 half_height) const noexcept;
    void step_vehicles_and_turrets(
        Vec3 player_origin_goldsrc,
        Vec3 player_eye_yup,
        Vec3 look_dir_yup,
        f32 dt,
        const physics::BspCollisionWorld* collision,
        bool player_crouching
    );
    // Is the player inside the real shape of this crate?
    [[nodiscard]] bool crate_holds_hull(
        const BrushEntity& crate,
        Vec3 origin_goldsrc,
        u32 hull_index,
        const physics::BspCollisionWorld& collision
    ) const noexcept;
    [[nodiscard]] i32 find_crate_in_hand(Vec3 p_min, Vec3 p_max, Vec3 player_eye_yup, Vec3 look_dir_yup) const;
    void step_pushables(
        Vec3 player_origin_goldsrc,
        Vec3 prev_player_origin_goldsrc,
        Vec3 player_eye_yup,
        Vec3 look_dir_yup,
        Vec3 p_min,
        Vec3 p_max,
        bool use_pressed,
        f32 dt,
        const physics::BspCollisionWorld* collision
    );

    void load_brush_entity_from_world(
        const formats::BspWorldMesh& mesh,
        const formats::BspEntityData& ent,
        const std::unordered_map<u32, const formats::BspSubmodelSpan*>& submodel_map,
        i32& next_id
    );

    struct ToggleSprite {
        std::string targetname;
        u32 sprite_index = 0;
        bool active = true;
        bool initial_active = true;
        bool killed = false;
    };

    struct EnvSoundZone {
        Vec3 origin_goldsrc{};
        f32 radius = 128.0f;
        u8 room_type = 0u;
    };

    struct SwitchableLight {
        std::string targetname;
        u8 style = 0u;
        std::string pattern;
        bool active = true;
        bool initial_active = true;
        bool killed = false;
    };

    std::vector<BrushEntity> entities_;
    std::vector<BrushEntity> initial_entities_;
    std::vector<ToggleSprite> toggle_sprites_;
    std::vector<SwitchableLight> switchable_lights_;
    MapFogState map_fog_{};
    MapFogState initial_map_fog_{};
    std::vector<EnvSoundZone> env_sound_zones_;
    u8 active_room_type_ = 0u;
    bool has_active_room_type_ = false;
    std::vector<PickupItem> pickups_;
    std::vector<NpcEntity> npcs_;
    std::vector<TeleportDest> teleport_dests_;
    std::vector<TriggerRelay> trigger_relays_;
    std::vector<AutoTrigger> auto_triggers_;
    std::vector<MultiManager> multi_managers_;
    std::vector<PendingTargetFire> pending_fires_;
    std::vector<EnvRender> env_renders_;
    std::vector<EnvGlobal> env_globals_;
    std::vector<TriggerCounter> trigger_counters_;
    std::vector<GameCounterSet> game_counter_sets_;
    std::vector<EnvFxEntity> env_fx_;
    std::vector<std::string> weapon_strip_targets_;
    std::vector<GamePlayerEquip> player_equips_;
    std::vector<Multisource> multisources_;
    std::vector<ScriptedSentence> scripted_sentences_;
    std::vector<ScriptedSequence> scripted_sequences_;
    std::vector<MonsterMaker> monster_makers_;
    std::vector<MonsterClip> monster_clips_;
    std::vector<NpcShot> npc_shots_;
    std::vector<BossNode> boss_nodes_;
    std::vector<WalkNode> walk_nodes_;
    std::array<std::size_t, kWalkSizes> walk_links_done_{}; // How many nodes know their links
    std::array<bool, kWalkSizes> walk_links_wanted_{};
    std::vector<TransitionVolume> transition_volumes_;
    std::vector<CameraEntity> cameras_;
    i32 view_camera_ = -1; // The camera that the player looks through
    Vec3 camera_player_eye_{};
    Vec3 camera_player_look_{1.0f, 0.0f, 0.0f};
    std::vector<LoadSaved> load_saved_;
    i32 failure_ = -1;     // The player_loadsaved that runs
    f32 failure_time_ = 0.0f;
    bool failure_message_sent_ = false;
    bool reload_requested_ = false;
    std::vector<std::string> message_events_;
    std::vector<Noise> noises_;
    Vec3 noise_player_pos_{}; // Where the player was in the last frame
    bool has_noise_player_pos_ = false;
    std::vector<PathNode> path_nodes_;
    std::vector<PathNode> initial_path_nodes_;
    std::unordered_map<std::string, i32> path_by_name_;
    std::unordered_map<std::string, Vec3> named_origins_;
    std::vector<physics::VolumeBox> water_volumes_;
    std::vector<physics::VolumeBox> ladder_volumes_;
    std::vector<AmbientEmitter> ambients_;

    std::vector<DirtyVertexSlice> dirty_slices_;
    std::vector<SubmodelTexFrameEvent> submodel_tex_frame_events_;
    std::vector<SpriteToggleEvent> sprite_toggle_events_;
    std::vector<WorldSoundEvent> sound_events_;
    std::vector<SentenceEvent> sentence_events_;
    std::vector<TeleportEvent> teleport_events_;
    std::vector<StoryEntity> story_entities_;
    std::vector<StoryEvent> story_events_;
    std::vector<PickupEvent> pickup_events_;
    std::vector<DamageEvent> damage_events_;
    std::vector<PlayerPushEvent> push_events_;
    std::vector<WorldFxEvent> fx_events_;
    std::vector<TurretFireEvent> turret_fire_events_;
    std::unordered_map<std::string, Vec3> landmarks_;
    std::unordered_map<std::string, int> global_states_;
    ChangeLevelRequest pending_changelevel_{};
    CrossfireSirenEvent pending_crossfire_siren_{};
    VehicleControlInput vehicle_input_{};
    i32 controlled_vehicle_id_ = -1;
    i32 controlled_controls_id_ = -1;
    i32 controlled_turret_id_ = -1;
    int controlled_vehicle_gear_ = 0; // -1 = reverse, 0 = stop, 1..4 = forward 25..100%
    f32 vehicle_gear_cooldown_ = 0.0f;
    Vec3 last_player_origin_goldsrc_{};
    bool has_last_player_origin_ = false;
    f32 changelevel_cooldown_ = 0.0f;
    f32 player_gravity_scale_ = 1.0f;
    f32 player_friction_scale_ = 1.0f;
    bool weapon_strip_pending_ = false;
    bool prev_use_pressed_ = false;
    bool has_nearby_usable_ = false;
    i32 crate_in_hand_ = -1; // the crate that the held use key pulls
    bool player_has_suit_ = false;
    f32 player_health_ = 100.0f;
    Vec3 player_walk_{};
    bool is_deathmatch_ = false;
};

} // namespace gsr::world
