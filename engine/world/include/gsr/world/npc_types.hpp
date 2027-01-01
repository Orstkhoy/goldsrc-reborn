// What the world simulation knows about a character or monster.

#pragma once

#include "gsr/core/math.hpp"
#include "gsr/core/types.hpp"

#include <array>
#include <string>
#include <unordered_map>
#include <vector>

namespace gsr::world {

enum class NpcFaction {
    Friendly,
    Hostile
};

enum class NpcState {
    Idle,
    Chase,
    Attack,
    Dead
};

// How an NPC moves and fights
enum class NpcKind : u8 {
    Walker,
    Turret,
    Tripmine,
    Barnacle,
    Leech,
    Controller,
    Tentacle,
    BigMomma,
    Nihilanth,
    Apache,
    Osprey,
    Bird
};

struct NpcEntity {
    i32 id = 0;
    std::string classname;
    std::string targetname;
    std::string target;
    std::string killtarget;
    std::string model_path;
    Vec3 origin_goldsrc{};
    Vec3 spawn_origin_goldsrc{};
    f32 yaw_radians = 0.0f;
    f32 radius = 16.0f;
    f32 height = 72.0f;
    f32 health = 40.0f;
    f32 max_health = 40.0f;
    f32 move_speed = 90.0f;
    f32 walk_pace = 0.0f;          // How fast the feet of its model go. Without a model, `move_speed` counts
    f32 run_pace = 0.0f;
    bool running = false;
    f32 attack_range = 64.0f;
    f32 attack_damage = 10.0f;
    f32 aggro_range = 640.0f;
    NpcFaction faction = NpcFaction::Friendly;
    NpcState state = NpcState::Idle;
    f32 attack_cooldown = 0.0f;
    f32 anim_time = 0.0f;
    bool alive = true;
    bool following = false;
    bool invulnerable = false;
    bool solid = true;
    u8 rendermode = 0;
    u8 renderamt = 255;
    u8 renderfx = 0;
    Vec3 render_color{1.0f, 1.0f, 1.0f};
    bool visible = true;
    i32 body = 0;
    bool moving = false;
    std::string active_sequence_name;
    f32 sequence_time = 0.0f;
    bool playing_script = false;
    std::string script_finish_target;
    Vec3 script_move_target{};
    bool has_script_move_target = false;
    f32 script_move_speed = 85.0f;
    std::string pending_play_sequence;
    f32 script_target_yaw = 0.0f;
    bool has_script_target_yaw = false;
    f32 script_stuck_timer = 0.0f;
    i32 script_index = -1;         // The scripted_sequence that this NPC plays now
    i32 maker_index = -1;          // The monstermaker that this NPC belongs to
    bool dormant = false;          // Waits, unseen, until its monstermaker needs it
    bool hits_monsterclip = false; // func_monsterclip stops this NPC
    bool opens_doors = false;
    NpcKind kind = NpcKind::Walker;
    bool airborne = false;         // Hangs, flies or swims, so it never falls to the floor
    f32 model_offset_z = 0.0f;     // From `origin_goldsrc`, the bottom of the NPC, up to the origin of its model
    i32 ai_flags = 0;              // Spawnflags that still hold the NPC back (kNpcWait*, kNpcPrisoner)
    bool active = true;            // A turret that is switched on, a tripmine that is armed
    bool held = false;             // A barnacle has it
    i32 enemy_id = -1;             // kNpcEnemyPlayer, or the id of an NPC
    bool sees_enemy = false;
    f32 enemy_memory = 0.0f;       // Seconds until it gives up an enemy that it does not see any more
    Vec3 enemy_last_seen{};
    f32 look_timer = 0.0f;
    f32 ai_timer = 0.0f;
    i32 ai_phase = 0;
    i32 prey_id = -1;              // What a barnacle holds, like `enemy_id`
    std::vector<Vec3> way;         // Where it walks to get around something. Not saved, because it finds it again
    Vec3 way_goal{};               // Where that way leads
    f32 way_stuck = 0.0f;          // Seconds that it could not get on
    f32 way_wait = 0.0f;           // Seconds until it may look for a way again
    f32 way_shortcut = 0.0f;       // Seconds until it looks whether it can go straight on
    f32 reach = 0.0f;              // Length of a tripmine's laser or of a barnacle's tongue, or the top of a rope
    bool on_rope = false;          // A soldier on his way down from an Osprey
    std::string path_start;        // First path_corner of an aircraft
    Vec3 velocity{};               // Of an aircraft
    f32 special_cooldown = 0.0f;   // Until its second kind of attack
    i32 shots_fired = 0;
    Vec3 aim_goldsrc{1.0f, 0.0f, 0.0f};
    std::unordered_map<std::string, std::string> spawn_keys; // What the map says about it
    std::string trigger_target;    // Fires once when `trigger_condition` comes true
    i32 trigger_condition = 0;     // 1 = sees the player, 2 = is hurt, 3 = has lost half its health, 4 = dies
    std::string sound_use;
    std::string sound_follow;
    std::string sound_attack;
    std::string sound_pain;
    std::string sound_die;
};

// What lies on a straight way that is free apart from that
struct WalkObstacles {
    bool door = false; // Somebody has to open one
    bool clip = false; // A monster clip
};

inline constexpr u32 kWalkSizes = 3; // Human, large and small, like hulls 1 to 3

// An info_node of the map. NPCs walk from one to the next when something is in their way (world_sim_paths.cpp).
struct WalkNode {
    struct Link {
        u32 to = 0;
        f32 length = 0.0f;
        WalkObstacles met{};
    };
    Vec3 at{};
    bool on_floor = false; // `at` is where the feet go
    std::array<std::vector<Link>, kWalkSizes> links;
};

inline constexpr i32 kNpcEnemyPlayer = 0; // NPC ids start at 10000

// Spawnflags of monsters
inline constexpr i32 kNpcWaitTillSeen = 1;       // Ignores the player until the player looks at it
inline constexpr i32 kNpcPrisoner = 16;          // Fights nobody, and no monster fights it. The player can hurt it
inline constexpr i32 kNpcWaitUntilProvoked = 64; // Ignores the player until somebody hurts it. Not for turrets
inline constexpr i32 kNpcWaitForScript = 128;    // Ignores everybody until its sequence is over or somebody hurts it

} // namespace gsr::world
