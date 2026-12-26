#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/mdl10.hpp"
#include <span>
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"
#include "gsr/world/weapons.hpp"
#include "gsr/world/world_simulation.hpp"
#include "gsr/ai/ai_agent.hpp"
#include "gsr/ai/cs_tactical_adapter.hpp"
#include "gsr/ai/dm_arena_adapter.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::world {

inline constexpr u8 kCsTeamNone = 0u;
inline constexpr u8 kCsTeamT    = 1u;
inline constexpr u8 kCsTeamCT   = 2u;

enum class BotTacticalIntent : u8 {
    None = 0,
    Engaging,
    Flanking,
    Flashing,
    Smoking,
    Trading,
    Stealth,
    BunkerRush,
    Saving,
    Rotating,
    Defusing,
    Planting,
    HuntingBounty,
    Scavenging,
    Retreating,
    Ambushing
};

[[nodiscard]] inline const char* bot_tactical_intent_name(BotTacticalIntent intent) noexcept {
    switch (intent) {
        case BotTacticalIntent::None:          return "IDLE";
        case BotTacticalIntent::Engaging:      return "ENGAGING";
        case BotTacticalIntent::Flanking:      return "FLANKING";
        case BotTacticalIntent::Flashing:      return "FLASHING";
        case BotTacticalIntent::Smoking:       return "SMOKING";
        case BotTacticalIntent::Trading:       return "TRADING";
        case BotTacticalIntent::Stealth:       return "STEALTH";
        case BotTacticalIntent::BunkerRush:    return "BUNKER_RUSH";
        case BotTacticalIntent::Saving:        return "SAVING";
        case BotTacticalIntent::Rotating:      return "ROTATING";
        case BotTacticalIntent::Defusing:      return "DEFUSING";
        case BotTacticalIntent::Planting:      return "PLANTING";
        case BotTacticalIntent::HuntingBounty: return "BOUNTY_HUNT";
        case BotTacticalIntent::Scavenging:    return "SCAVENGING";
        case BotTacticalIntent::Retreating:    return "RETREATING";
        case BotTacticalIntent::Ambushing:     return "AMBUSHING";
    }
    return "IDLE";
}

struct BotWeaponSlot {
    bool owned = false;
    i32 clip = 0;
    i32 reserve = 0;
};

struct BotUtilityTop3Entry {
    const char* action_name = "Idle";
    f32 score = 0.0f;
};

struct BotBrainInspector {
    i32 bot_id = -1;
    std::array<BotUtilityTop3Entry, 3> top3{};
    std::array<BotUtilityTop3Entry, 6> utility_scores{};
    ai::TacticalSlot slot = ai::TacticalSlot::None;
    f32 awareness_pct = 0.0f;
    BotTacticalIntent intent = BotTacticalIntent::None;
    ai::BotConfidenceBreakdown confidence{};
};

enum class SectorCalloutKind : u8 {
    Choke = 0,
    Sniper,
    Cover,
    Bunker,
    Item
};

struct SectorCallout {
    SectorCalloutKind kind = SectorCalloutKind::Choke;
    Vec3 pos_g{};
    f32 score = 0.0f;
    const char* label = "CHOKE";
};

struct MapLearningStats {
    std::size_t nav_nodes = 0;
    std::size_t nav_edges = 0;
    std::size_t choke_nodes = 0;
    std::size_t sniper_nodes = 0;
    std::size_t cover_nodes = 0;
    std::size_t bunker_nodes = 0;
    std::size_t death_memories = 0;
    f32 total_danger = 0.0f;
};

struct BotDebugColorEdge {
    Vec3 a_g{};
    Vec3 b_g{};
    u16 flags = 0;
    f32 danger = 0.0f;
    std::array<f32, 3> rgb{0.2f, 0.85f, 0.9f};
    const char* kind_label = "WALK";
};

struct CsVolume {
    std::string label;
    Vec3 mins_g{};
    Vec3 maxs_g{};
    Vec3 center_g{};
    u8 team = kCsTeamNone; // 0 = both, 1 = T, 2 = CT
};

struct CsSpawnPoint {
    Vec3 origin_g{};
    f32 yaw_rad = 0.0f;
};

enum class CsHostageState : u8 {
    Idle = 0,
    Following = 1,
    Hesitant = 2,
    Cowering = 3,
    Rescued = 4,
    Dead = 5
};

struct CsHostage {
    i32 id = 0;
    Vec3 origin_g{};
    Vec3 home_origin_g{};
    Vec3 vel_g{};
    f32 yaw_rad = 0.0f;
    f32 health = 100.0f;
    bool alive = true;
    bool rescued = false;
    bool following_player = false;
    i32 following_bot_id = -1;
    f32 anim_phase = 0.0f;
    f32 vel_z = 0.0f;
    std::string model_path = "models/hostage.mdl";
    i32 body = 0;
    i32 skin = 0;
    bool is_chicken = false;
    bool crouching = false;
    bool moving = false;
    bool origin_normalized = false;
    bool player_move_synced = false;
    physics::PlayerMove player_move{};
    CsHostageState state = CsHostageState::Idle;
    f32 fear = 0.0f;
    f32 fear_quiet_timer = 0.0f;
    Vec3 threat_pos_g{};
    f32 stuck_timer = 0.0f;
    Vec3 last_progress_pos_g{};
    f32 door_use_cooldown = 0.0f;
    std::vector<Vec3> nav_path;
    std::size_t nav_path_idx = 0u;
    f32 path_recalc_timer = 0.0f;
};

struct DroppedWeapon {
    u32 id = 0;
    std::string classname;
    std::string display_name;
    std::string worldmodel_path;
    Vec3 pos_g{};
    int clip = 0;
    int reserve = 0;
    bool is_c4 = false;
    bool is_defuse_kit = false;
    bool silenced = false;
    bool burst_mode = false;
    f32 pickup_cooldown_s = 0.0f;
};

struct CsGrenade {
    enum class Kind : u8 {
        HE = 0,
        Flashbang = 1,
        Smoke = 2
    };

    Kind kind = Kind::HE;
    Vec3 pos_g{};
    Vec3 vel_g{};
    f32 fuse_s = 1.65f;
    f32 smoke_life_s = 0.0f;
    bool detonated = false;
    u8 owner_team = kCsTeamNone;
    i32 owner_bot_id = -1;
};

enum class DmProjectileKind : u8 {
    RpgRocket = 0,
    CrossbowBolt,
    M203Grenade,
    HandGrenade
};

struct DmProjectile {
    DmProjectileKind kind = DmProjectileKind::RpgRocket;
    Vec3 pos_g{};
    Vec3 vel_g{};
    f32 damage = 120.0f;
    f32 splash_radius = 250.0f;
    f32 age_s = 0.0f;
    f32 max_life_s = 4.0f;
    f32 fuse_s = 3.0f;
    i32 owner_bot_id = -1;
    u8 owner_team = kCsTeamNone;
    std::string owner_name;
    std::string weapon_name;
    std::string weapon_classname;
    bool active = true;
};

struct DmBeamSegment {
    Vec3 start_g{};
    Vec3 end_g{};
    std::array<f32, 3> rgb{1.0f, 0.72f, 0.22f}; // Gauss = orange/yellow, Egon = blue/violet
    f32 thickness = 2.0f;
    f32 ttl_s = 0.16f;
    f32 max_ttl_s = 0.16f;
    i32 owner_bot_id = -1;
    bool is_egon = false;
};

struct DmChargerStation {
    i32 entity_id = -1;
    bool is_health = true; // true = func_healthcharger, false = func_recharge
    Vec3 use_pos_g{};      // Stand position in front of wall brush (GoldSrc Z-up)
    Vec3 center_g{};       // Brush center (GoldSrc Z-up)
    f32 remaining_juice = 50.0f;
};

enum class BotPuppeteerAction : u8 {
    NoOp = 0,
    Reload = 1,
    Crouch = 2,
    Stand = 3,
    Jump = 4,
    CrouchJump = 5,
    Shoot = 6,
    AltFire = 7,
    Use = 8,
    ThrowHE = 9,
    ThrowFlash = 10,
    ThrowSmoke = 11,
    Plant = 12,
    Defuse = 13,
    FakeDefuse = 14,
    MoveTo = 15,
    LookAt = 16,
    TogglePoseFreeze = 17,
    StopHold = 18,
    ResumeAi = 19
};

struct BotHitboxDebugObb {
    i32 bot_id = -1;
    i32 hitgroup = 0;
    std::array<Vec3, 8> corners_g{};
};

enum class CsBotAnimState : u8 {
    Idle = 0,
    Run,
    Crouch,
    Shoot,
    Reload,
    Plant,
    Defuse,
    Dead
};

struct CsNavWaypoint {
    Vec3 pos_g{};
    u16 edge_flags = 0u;
    Vec3 ladder_normal_g{};
};

struct CsBot {
    i32 id = 0;
    std::string name;
    u8 team = kCsTeamT; // 1 = T, 2 = CT
    u8 model_variant = 0u; // 0..3 round-robin per team (CT: urban/gsg9/sas/gign, T: terror/leet/arctic/guerilla)
    Vec3 pos_g{};
    Vec3 vel_g{};
    f32 yaw_rad = 0.0f;
    f32 health = 100.0f;
    f32 armor = 0.0f;
    bool has_helmet = false;
    bool has_defuse_kit = false;
    bool has_c4 = false;
    bool alive = true;
    bool crouching = false;
    int money = 800;
    int kills = 0;
    int deaths = 0;
    std::string weapon_classname = "weapon_glock18";
    std::string weapon_name = "Glock 18";
    std::string weapon_worldmodel = "models/w_glock18.mdl";
    i32 clip = 30;
    i32 max_clip = 30;
    f32 fire_cooldown = 0.0f;
    f32 reload_timer = 0.0f;
    f32 reaction_timer = 0.0f;
    f32 strafe_dir = 1.0f;
    f32 strafe_timer = 0.0f;
    f32 burst_timer = 0.0f;
    int burst_shots = 0;
    f32 grenade_cooldown = 8.0f;
    f32 alt_fire_cooldown = 0.0f;
    f32 coalition_clear_timer = 0.0f;
    bool has_he = false;
    bool has_flash = false;
    Vec3 investigate_pos_g{};
    f32 investigate_timer = 0.0f;
    std::vector<Vec3> nav_path;
    std::vector<CsNavWaypoint> nav_waypoints;
    std::size_t nav_path_idx = 0u;
    bool repath_pending = false;
    bool force_repath_pending = false;
    f32 coalition_goal_lock_timer = 0.0f;
    f32 footstep_emit_timer = 0.25f;
    f32 stuck_timer = 0.0f;
    Vec3 goal_g{};
    f32 anim_phase = 0.0f;
    f32 upper_anim_time_s = 0.0f;
    f32 shoot_pose_hold_s = 0.0f;
    f32 aim_pitch_rad = 0.0f;
    f32 recoil_pitch_deg = 0.0f;
    f32 recoil_yaw_deg = 0.0f;
    bool aim_at_head_roll = false;
    bool walking_gait = false;
    CsBotAnimState anim_state = CsBotAnimState::Idle;
    f32 death_timer = 0.0f;

    // Internal simulation timers
    f32 plant_timer = 0.0f;
    f32 defuse_timer = 0.0f;
    f32 blind_timer = 0.0f;
    f32 roam_timer = 0.0f;
    f32 detour_timer = 0.0f;
    f32 steer_dir = 1.0f;
    bool has_active_target = false;
    Vec3 last_pos_g{};

    // Perception & pathing cache (staggered across frames)
    f32 los_check_timer = 0.0f;
    f32 path_recalc_timer = 0.0f;
    bool cached_enemy_visible = false;
    bool cached_enemy_is_player = false;
    i32 cached_enemy_bot_id = -1;
    Vec3 cached_enemy_pos_g{};
    bool has_smoke = false;
    int kill_streak = 0;

    // v0.10.2 Tactical smarts, mindgames, HL1 DM satchel/timing & bot_debug 3 inspector state
    BotTacticalIntent tactical_intent = BotTacticalIntent::None;
    std::array<BotUtilityTop3Entry, 3> top3_utility{};
    f32 last_awareness_pct = 0.0f;
    f32 fake_defuse_timer = 0.0f;
    f32 last_fake_defuse_s = -100.0f;
    bool saving_weapon = false;
    bool has_satchel = false;
    i32 active_satchels = 0;
    f32 satchel_cooldown = 0.0f;
    i32 active_charger_entity_id = -1;
    f32 charger_accum = 0.0f;
    f32 last_damage_taken_s = -100.0f;
    i32 last_attacker_entity_id = -1;
    Vec3 last_attacker_pos_g{};

    // v0.10.3 HL1 DM Multi-Weapon Inventory, Dynamic Confidence & Tactical Telemetry
    std::array<BotWeaponSlot, static_cast<std::size_t>(WeaponId::Count)> dm_inventory{};
    WeaponId active_dm_weapon = WeaponId::Handgun9mm;
    i32 mp5_grenades = 0;
    ai::BotConfidenceBreakdown confidence{};
    f32 confidence_override = -1.0f;
    bool stealth_walking = false;
    bool forced_crouch_ceiling = false;
    f32 crouch_jump_hold_timer = 0.0f;
    f32 ambush_timer = 0.0f;
    f32 ambush_cooldown = 0.0f;
    f32 last_ambush_sound_ts = -100.0f;
    Vec3 ambush_look_pos_g{};
    f32 goal_commit_timer = 0.0f;
    i32 last_failed_pickup_id = -1;
    f32 failed_pickup_cooldown = 0.0f;
    bool stuck_skipped_wp = false;
    i32 current_nav_node = -1;
    f32 local_exposure = 0.0f;
    f32 local_danger = 0.0f;
    bool near_cover = false;
    i32 claimed_pickup_id = -1;
    std::array<BotUtilityTop3Entry, 6> utility_scores{};

    // v0.10.5 Batch 1: Pose-Preserving Freeze, Puppeteer Overrides & Synced Posed StudioMDL OBB Rig
    bool pose_frozen = false;
    bool forced_crouch_active = false;
    bool forced_crouch_value = false;
    i32 forced_mdl_sequence = -1;
    f32 forced_mdl_time_s = 0.0f;
    bool forced_mdl_freeze_frame = false;
    f32 puppeteer_hold_timer = 0.0f;
    bool puppeteer_fire_once = false;
    bool puppeteer_altfire_once = false;
    bool puppeteer_use_once = false;
    const formats::Mdl10Model* posed_mdl = nullptr;
    std::vector<formats::MdlBoneMatrix> posed_bones{};
    f32 posed_rest_min_y = -36.0f;

    // v0.10.5 Batch 3A (Track 2): Water/swimming/drowning, fall damage, hazards & mover carry
    u8 water_level = 0u;              // 0 = dry, 1 = feet, 2 = waist, 3 = eyes submerged
    f32 underwater_time_s = 0.0f;     // Seconds with water_level == 3
    f32 drown_damage_timer = 0.0f;    // Cooldown between 10 HP drowning ticks
    f32 hazard_damage_timer = 0.0f;   // Cooldown between lava/slime/trigger_hurt ticks
    f32 prev_fall_speed = 0.0f;       // Peak downward speed (-vel_g.z) while airborne in dry air
    bool on_ground = true;            // True when resting on BSP floor or solid mover
    i32 ground_entity_id = -1;        // Dynamic brush mover carrying this bot (-1 = world)
    Vec3 base_vel_g{};                // External velocity from trigger_push / func_conveyor
    Vec3 active_target_pos_g{};       // Active 3D nav waypoint/goal/enemy position for swimming
    // v0.10.5 Batch 3B: Finite CS reserve ammo, sidearm fallback & Tactical Shield
    i32 reserve_ammo = 90;
    std::string secondary_classname = "weapon_glock18";
    i32 secondary_clip = 20;
    i32 secondary_reserve = 100;
    bool has_shield = false;
    bool shield_closed = false;

    // v0.11.0.1 Track 1 (Issue #77): Embedded PlayerMove for 1:1 player physics parity
    physics::PlayerMove player_move{};
    bool player_move_synced = false;

    ai::AiAgent ai_agent{};
};

struct CsBotSettings {
    int bot_quota = 0;
    int bot_difficulty = 1; // 0 = Easy, 1 = Normal, 2 = Hard, 3 = Expert
    bool bot_knives_only = false;
    bool bot_pistols_only = false;
    bool bot_stop = false;
    bool bot_freeze = false;
    bool bot_pose_freeze = false;
    f32 bot_aggression = -1.0f;
    f32 bot_teamwork = -1.0f;
};

struct CsBombState {
    bool c4_planted = false;
    Vec3 c4_pos_g{};
    f32 c4_timer_s = 45.0f;
    f32 c4_beep_timer_s = 0.0f;
    bool player_has_c4 = false;
    f32 plant_progress = 0.0f;   // 0..1 (3.2s)
    f32 defuse_progress = 0.0f;  // 0..1 (10.0s no kit, 5.0s with kit)
    bool planting_active = false;
    bool defusing_active = false;
    i32 active_defuser_bot_id = -1; // >=0 when a CT bot holds the single-defuser lock
    bool defusing_by_player = false;
    bool defusing_with_kit = false;
};

struct CsSoundEvent {
    std::string sound_path;
    Vec3 pos_g{};
    f32 volume = 0.85f;
    bool spatial = true;
};

struct CsKillFeedEntry {
    std::string killer;
    std::string victim;
    std::string weapon;
    std::string weapon_classname;
    bool headshot = false;
    u8 killer_team = kCsTeamNone;
    u8 victim_team = kCsTeamNone;
    std::string formatted;
};

struct CsPickupResult {
    std::string classname;
    std::string display_name;
    int clip = 0;
    int reserve = 0;
    bool is_c4 = false;
    bool is_defuse_kit = false;
    bool silenced = false;
    bool burst_mode = false;
};

struct CsRaycastHit {
    bool hit = false;
    bool is_hostage = false;
    i32 target_id = -1; // Bot id when !is_hostage, hostage index when is_hostage
    bool headshot = false;
    i32 hitgroup = 0;            // formats::kHitGroupHead / Chest / Stomach / LeftArm..RightLeg
    f32 damage_multiplier = 1.0f; // Authentic GoldSrc hitgroup multiplier (4.0x head, 1.25x stomach, 0.75x limbs)
    f32 target_yaw_rad = 0.0f;   // Victim facing yaw in GoldSrc space (for CS 1.6 knife 3x backstab check)
    f32 fraction = 1.0f;
    Vec3 hit_pos_g{};
};

struct BotBulletImpact {
    Vec3 pos_g{};
    Vec3 normal_g{};
    f32 damage = 0.0f;
    bool is_wallbang = false;
    bool is_flesh = false;
    bool is_headshot = false;
    Vec3 shot_dir_g{1.0f, 0.0f, 0.0f};
    i32 shooter_bot_id = -1;
    i32 hit_entity_id = -1;
};

struct CsMatchEvents {
    bool bomb_planted = false;
    bool bomb_defused = false;
    bool bomb_exploded = false;
    Vec3 bomb_explode_pos_g{};

    int hostage_rescued_count = 0;
    int hostage_rescued_reward = 0;
    bool all_hostages_rescued = false;
    int cash_delta = 0;
    int player_he_kills = 0;

    bool player_damaged = false;
    f32 player_damage = 0.0f;
    f32 player_armor_penetration = 0.75f;
    Vec3 last_damage_source_g{};
    i32 player_attacker_bot_id = -1;
    u8 player_attacker_team = kCsTeamNone;
    bool player_attacker_headshot = false;
    i32 player_hitgroup = 0;
    std::string player_attacker_name;
    std::string player_attacker_weapon;
    std::string player_attacker_weapon_classname;

    f32 screen_shake = 0.0f;
    f32 flash_blind_intensity = 0.0f;
    f32 flash_blind_duration_s = 0.0f;

    std::vector<CsSoundEvent> sounds;
    std::vector<CsKillFeedEntry> kill_feed;
    std::vector<std::string> hud_messages;
    std::vector<CsPickupResult> picked_up_weapons;
    std::vector<Vec3> he_explosion_positions_g;
    std::vector<Vec3> flash_explosion_positions_g;
    std::vector<Vec3> bot_use_positions_g;
    std::vector<std::pair<Vec3, Vec3>> bot_breakable_rays_g;
    std::vector<BotBulletImpact> bullet_impacts;
    struct BotChargerDrain {
        i32 entity_id = -1;
        f32 units = 0.0f;
    };
    std::vector<BotChargerDrain> bot_charger_drains;

    void clear() {
        bomb_planted = false;
        bomb_defused = false;
        bomb_exploded = false;
        bomb_explode_pos_g = {};
        hostage_rescued_count = 0;
        hostage_rescued_reward = 0;
        all_hostages_rescued = false;
        cash_delta = 0;
        player_he_kills = 0;
        player_damaged = false;
        player_damage = 0.0f;
        player_armor_penetration = 0.75f;
        last_damage_source_g = {};
        player_attacker_bot_id = -1;
        player_attacker_team = kCsTeamNone;
        player_attacker_headshot = false;
        player_hitgroup = 0;
        player_attacker_name.clear();
        player_attacker_weapon.clear();
        player_attacker_weapon_classname.clear();
        screen_shake = 0.0f;
        flash_blind_intensity = 0.0f;
        flash_blind_duration_s = 0.0f;
        sounds.clear();
        kill_feed.clear();
        hud_messages.clear();
        picked_up_weapons.clear();
        he_explosion_positions_g.clear();
        flash_explosion_positions_g.clear();
        bot_use_positions_g.clear();
        bot_breakable_rays_g.clear();
        bullet_impacts.clear();
        bot_charger_drains.clear();
    }
};

} // namespace gsr::world
