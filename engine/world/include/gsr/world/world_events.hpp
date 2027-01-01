// Kinds, events and small records of the world simulation.

#pragma once

#include "gsr/core/math.hpp"
#include "gsr/core/types.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/world/npc_types.hpp"
#include "gsr/world/weapons.hpp"

#include <array>
#include <optional>
#include <string>
#include <utility>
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
    bool one_of_group = false; // Any of the sentences with this name and a number. Not said while somebody else speaks
};

// A bullet of a soldier, for the eyes. Its damage is done already.
struct NpcBulletEvent {
    enum class Hit : u8 { Nothing, Wall, Mover, Body, Player };
    Vec3 from_goldsrc{};
    Vec3 to_goldsrc{};
    Vec3 normal_goldsrc{0.0f, 0.0f, 1.0f};
    Hit hit = Hit::Nothing;
    bool first = false; // Of a shot with several pellets
};

// A grenade leaves the hand or the launcher of a soldier
struct NpcGrenadeEvent {
    Vec3 pos_goldsrc{};
    Vec3 velocity_goldsrc{};
    f32 fuse = 3.5f;
    bool launched = false; // Explodes where it hits
};

// A snark slips out of its nest
struct SnarkEvent {
    Vec3 pos_goldsrc{};
    f32 yaw_radians = 0.0f;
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

} // namespace gsr::world
