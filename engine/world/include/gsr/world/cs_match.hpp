#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/mdl10.hpp"
#include <span>
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"
#include "gsr/world/cs_match_types.hpp"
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

// Clean-room Counter-Strike 1.6 offline match subsystem:
// BSP objective volumes, C4 plant/defuse, hostage rescue, buy zones,
// dropped weapons, HE/Flashbang/Smoke grenades, and offline CS bots.
class CsMatchSystem {
public:
    static constexpr f32 kC4PlantDurationS = 3.2f;
    static constexpr f32 kC4DefuseNoKitS   = 10.0f;
    static constexpr f32 kC4DefuseKitS     = 5.0f;
    static constexpr f32 kC4DefuseRange    = 96.0f;
    static constexpr f32 kC4DefaultTimerS  = 45.0f;
    static constexpr f32 kSmokeLifeS       = 16.0f;
    static constexpr f32 kSmokeRadius      = 144.0f;
    static constexpr int kMaxBots          = 31;

    CsMatchSystem() = default;

    void clear();

    // 1. BSP Objective Parsing
    void load_from_bsp_entities(
        const std::vector<formats::BspEntityData>& entities,
        const formats::BspWorldMesh& bsp,
        bool scientists_are_hostages = true // Old Counter-Strike maps call them that. In Half-Life they are characters
    );
    void load_from_world(const formats::BspWorldMesh& bsp);

    [[nodiscard]] bool is_in_bomb_site(Vec3 pos_g) const noexcept;
    [[nodiscard]] std::string bomb_site_label(Vec3 pos_g) const;
    [[nodiscard]] bool is_in_buyzone(Vec3 pos_g, u8 team) const noexcept;
    [[nodiscard]] bool is_in_rescue_zone(Vec3 pos_g) const noexcept;

    // 2. Bomb Planting & Defusal
    void set_c4_timer_duration(f32 seconds) noexcept;
    void set_player_has_c4(bool has_c4) noexcept { bomb_.player_has_c4 = has_c4; }
    void reset_bomb_state(bool give_player_c4 = false) noexcept;

    void step_player_c4(
        Vec3 player_pos_g,
        u8 player_team,
        bool holding_c4_and_fire,
        bool holding_use,
        bool has_defuse_kit,
        f32 dt,
        CsMatchEvents& out_events,
        const physics::BspCollisionWorld* col = nullptr,
        bool on_ground = true
    );

    // 3. Hostage Rescue
    void alert_hostages_threat(Vec3 threat_pos_g, f32 radius_g, f32 fear_delta, const physics::BspCollisionWorld* col = nullptr) noexcept {
        notify_hostages_threat(threat_pos_g, radius_g, fear_delta, col);
    }
    bool try_use_hostage(Vec3 player_pos_g, u8 player_team, CsMatchEvents& out_events);
    void step_hostages(
        Vec3 player_pos_g,
        const physics::BspCollisionWorld& col,
        f32 dt,
        CsMatchEvents& out_events,
        bool player_alive = true,
        u8 player_team = kCsTeamCT
    );
    bool damage_hostage(i32 hostage_idx, f32 dmg, CsMatchEvents& out_events, bool by_local_player = true);

    // 4. Dropped Weapons & CS Grenades
    u32 drop_weapon(
        std::string_view classname,
        std::string_view display_name,
        std::string_view worldmodel_path,
        Vec3 pos_g,
        int clip,
        int reserve,
        bool is_c4 = false,
        f32 pickup_cooldown_s = 0.75f,
        const physics::BspCollisionWorld* col = nullptr,
        bool silenced = false,
        bool burst_mode = false,
        bool is_defuse_kit = false
    );

    std::vector<CsPickupResult> try_pickup_weapons(
        Vec3 player_pos_g,
        u8 player_team,
        bool has_primary,
        bool has_pistol,
        f32 dt,
        CsMatchEvents& out_events,
        bool has_defuse_kit = false,
        bool player_can_pickup = true // false while dead/spectating: drop cooldowns still tick
    );

    void throw_grenade(
        CsGrenade::Kind kind,
        Vec3 eye_g,
        Vec3 dir_g,
        u8 team,
        i32 bot_id = -1,
        const physics::BspCollisionWorld* col = nullptr
    );

    void step_grenades(
        const physics::BspCollisionWorld& col,
        Vec3 player_eye_g,
        Vec3 player_fwd_g,
        f32 dt,
        CsMatchEvents& out_events,
        bool friendly_fire = false,
        u8 player_team = kCsTeamNone
    );

    [[nodiscard]] bool is_line_blocked_by_smoke(Vec3 a, Vec3 b) const noexcept;

    // 5. Offline CS Bots & Automatic BSP NavGraph
    void build_nav_graph(const physics::BspCollisionWorld& col);
    [[nodiscard]] std::size_t nav_node_count() const noexcept {
        return !ai_nav_graph_.empty() ? ai_nav_graph_.node_count() : nav_nodes_.size();
    }
    [[nodiscard]] const ai::NavGraph& ai_nav_graph() const noexcept { return ai_nav_graph_; }
    [[nodiscard]] const ai::SquadBlackboard& ai_squad(u8 team_slot) const noexcept {
        return ai_squads_[team_slot < 2u ? team_slot : 0u];
    }
    void set_dm_pickups(std::vector<ai::PickupView> pickups) {
        dm_pickups_ = std::move(pickups);
        dm_item_tracker_.sync_from_pickups(dm_pickups_, ai_sim_time_s_);
    }
    void set_dm_hazards(std::vector<ai::HazardVolume> hazards) { dm_hazards_ = std::move(hazards); }
    void trigger_dm_crossfire_siren(Vec3 bunker_pos_g, Vec3 blast_button_pos_g, f32 duration_s = 14.0f) noexcept {
        dm_bunker_door_closed_ = false;
        dm_hazard_monitor_.trigger_crossfire_siren(bunker_pos_g, blast_button_pos_g, ai_sim_time_s_, duration_s);
    }
    void set_dm_bunker_door_closed(bool closed) noexcept { dm_bunker_door_closed_ = closed; }
    [[nodiscard]] bool dm_bunker_door_closed() const noexcept { return dm_bunker_door_closed_; }
    [[nodiscard]] const ai::DmItemTimerTracker& dm_item_tracker() const noexcept { return dm_item_tracker_; }
    [[nodiscard]] const ai::HazardMonitor& dm_hazard_monitor() const noexcept { return dm_hazard_monitor_; }
    [[nodiscard]] const std::vector<ai::DmSatchelTrap>& dm_satchel_traps() const noexcept { return dm_satchel_traps_; }

    // v0.10.5 Track 4: Physical HL1 DM Projectiles, Energy Beams & Wall Chargers
    [[nodiscard]] const std::vector<DmProjectile>& dm_projectiles() const noexcept { return dm_projectiles_; }
    [[nodiscard]] const std::vector<DmBeamSegment>& dm_beams() const noexcept { return dm_beams_; }
    void set_dm_chargers(std::vector<DmChargerStation> chargers) { dm_chargers_ = std::move(chargers); }
    [[nodiscard]] const std::vector<DmChargerStation>& dm_chargers() const noexcept { return dm_chargers_; }
    void spawn_dm_projectile(
        DmProjectileKind kind,
        Vec3 start_g,
        Vec3 dir_g,
        i32 owner_bot_id,
        u8 owner_team,
        std::string_view owner_name,
        const physics::BspCollisionWorld* col = nullptr
    );
    void emit_dm_beam(
        Vec3 start_g,
        Vec3 dir_g,
        f32 max_range,
        bool is_egon,
        bool is_charged_gauss,
        i32 owner_bot_id,
        const physics::BspCollisionWorld* col,
        CsMatchEvents& out_events,
        Vec3* out_impact_g = nullptr,
        bool* out_wallbanged = nullptr
    );
    void step_dm_projectiles(
        const physics::BspCollisionWorld& col,
        Vec3 player_pos_g,
        bool player_alive,
        f32 dt,
        CsMatchEvents& out_events
    );
    void step_dm_beams(f32 dt) noexcept;
    void detonate_dm_projectile(
        const DmProjectile& proj,
        const physics::BspCollisionWorld& col,
        Vec3 player_pos_g,
        bool player_alive,
        CsMatchEvents& out_events
    );
    [[nodiscard]] i32 select_best_dm_charger_index(const CsBot& bot, f32 max_dist) const noexcept;
    bool step_bot_charger_use(CsBot& bot, f32 dt, CsMatchEvents& out_events);

    // bot_debug 1/2/3 Telemetry, Map Learning, Sector Callouts & Per-Bot Brain Inspector
    [[nodiscard]] MapLearningStats map_learning_stats() const noexcept;
    [[nodiscard]] std::vector<SectorCallout> sector_callouts(std::size_t max_count = 32u) const;
    [[nodiscard]] std::vector<BotDebugColorEdge> collect_bot_debug_edges(Vec3 center_g, f32 radius = 768.0f) const;
    [[nodiscard]] std::vector<BotBrainInspector> collect_bot_brain_inspectors() const;
    [[nodiscard]] std::vector<std::string> build_bot_debug_lines(int debug_level) const;

    void set_player_match_stats(i32 frags, i32 kill_streak, std::string_view name = "Player") {
        player_frags_ = frags;
        player_kill_streak_ = kill_streak;
        if (!name.empty()) player_name_ = std::string(name);
    }
    [[nodiscard]] bool find_nav_path(Vec3 from_g, Vec3 to_g, std::vector<Vec3>& out_path) const;
    [[nodiscard]] bool find_nav_path_waypoints(
        Vec3 from_g,
        Vec3 to_g,
        u8 team_slot,
        f32 aggression,
        std::vector<CsNavWaypoint>& out_waypoints,
        bool avoid_no_hostage = false
    ) const;
    void alert_sound(Vec3 pos_g, u8 source_team, f32 hear_radius = 900.0f);
    std::string apply_player_radio_command(u8 player_team, Vec3 player_pos_g, int radio_page, int radio_slot);
    void emit_ai_sound(const physics::BspCollisionWorld* col, const ai::SoundEvent& evt);

    void set_bot_difficulty(int difficulty) noexcept;
    void set_bot_knives_only(bool enabled) noexcept { settings_.bot_knives_only = enabled; }
    void set_bot_pistols_only(bool enabled) noexcept { settings_.bot_pistols_only = enabled; }
    void set_bot_stop(bool enabled) noexcept { settings_.bot_stop = enabled; }
    void set_bot_freeze(bool enabled) noexcept { settings_.bot_freeze = enabled; }
    void set_bot_pose_freeze(bool enabled) noexcept { settings_.bot_pose_freeze = enabled; }
    [[nodiscard]] bool is_bot_pose_frozen() const noexcept { return settings_.bot_pose_freeze; }
    void set_friendly_fire(bool enabled) noexcept { friendly_fire_ = enabled; }
    [[nodiscard]] bool friendly_fire() const noexcept { return friendly_fire_; }
    [[nodiscard]] f32 ai_sim_time_s() const noexcept { return ai_sim_time_s_; }
    std::vector<BotBulletImpact> consume_bot_bullet_impacts() noexcept {
        std::vector<BotBulletImpact> out;
        out.swap(pending_bullet_impacts_);
        return out;
    }
    void set_player_telemetry(
        bool crouched,
        Vec3 velocity_g,
        f32 health = 100.0f,
        f32 armor = 0.0f,
        f32 light_level = 0.78f,
        bool muzzle_flashing = false,
        f32 weapon_threat = 1.25f
    ) noexcept {
        player_crouched_ = crouched;
        player_vel_g_ = velocity_g;
        player_health_ = health;
        player_armor_ = armor;
        player_light_level_ = light_level;
        player_muzzle_flashing_ = muzzle_flashing;
        player_weapon_threat_ = weapon_threat;
    }

    // v0.10.5 Batch 1: Bot Puppeteer, Grounded Teleport & Posed StudioMDL Hitbox Sync
    bool execute_bot_puppeteer_action(
        i32 bot_id,
        BotPuppeteerAction action,
        Vec3 target_pos_g = {},
        const physics::BspCollisionWorld* col = nullptr,
        CsMatchEvents* out_events = nullptr
    );
    bool teleport_bot_grounded(
        i32 bot_id,
        Vec3 dest_pos_g,
        f32 dest_yaw_rad,
        const physics::BspCollisionWorld* col = nullptr
    ) noexcept;
    bool equip_bot_weapon(i32 bot_id, std::string_view weapon_classname);
    bool force_bot_mdl_sequence(i32 bot_id, i32 sequence_index, f32 time_seconds = 0.0f, bool freeze_frame = true) noexcept;
    void sync_bot_posed_hitbox(
        i32 bot_id,
        const formats::Mdl10Model* mdl,
        std::span<const formats::MdlBoneMatrix> bones,
        f32 rest_min_y
    );
    void clear_posed_hitboxes() noexcept;
    [[nodiscard]] std::vector<BotHitboxDebugObb> collect_bot_hitbox_obbs(i32 filter_bot_id = -1) const;
    void set_bot_aggression(f32 value) noexcept;
    void set_bot_teamwork(f32 value) noexcept;
    void set_bot_confidence_override(i32 bot_id, f32 value) noexcept;
    void set_custom_bot_names(std::string_view csv);

    // v0.10.3 HL1 DM world pickup collection & weapon tier helpers (#50)
    [[nodiscard]] bool bot_needs_dm_pickup(std::size_t bot_index, PickupKind kind, WeaponId weapon) const noexcept;
    bool apply_dm_pickup_to_bot(std::size_t bot_index, PickupKind kind, WeaponId weapon, int amount);
    [[nodiscard]] static const char* dm_weapon_classname(WeaponId id) noexcept;
    [[nodiscard]] static WeaponId dm_weapon_id_from_classname(std::string_view cls) noexcept;
    [[nodiscard]] static f32 dm_weapon_tier_score(WeaponId id) noexcept;
    void set_deathmatch_mode(bool enabled) noexcept;
    [[nodiscard]] bool is_deathmatch_mode() const noexcept { return deathmatch_ffa_; }
    void set_bounty_coalition_enabled(bool enabled) noexcept {
        bounty_coalition_enabled_ = enabled;
        if (!bounty_coalition_enabled_) {
            ai_squads_[0].clear_bounty();
            ai_squads_[1].clear_bounty();
        }
    }
    [[nodiscard]] bool is_bounty_coalition_enabled() const noexcept { return bounty_coalition_enabled_; }
    [[nodiscard]] bool is_bounty_coalition_active() const noexcept {
        return deathmatch_ffa_ && bounty_coalition_enabled_ &&
               ai_squads_[0].bounty().active && ai_squads_[0].bounty().target_entity_id >= 0;
    }

    void set_bot_quota(int n, u8 local_team);
    i32 add_bot(u8 team, u8 player_team = kCsTeamNone, bool spawn_alive = true);
    int kick_bots(std::string_view filter = "");
    int kill_all_bots();
    void reset_bots_for_new_round(
        bool reset_scores,
        int start_money = 800,
        u8 winning_team = kCsTeamNone,
        int t_loss_streak = 0,
        int ct_loss_streak = 0,
        std::size_t reserved_ct_slot = 0u,
        std::size_t reserved_t_slot = 0u
    );

    void set_world_simulation(const WorldSimulation* world_sim) noexcept { world_sim_ = world_sim; }

    // v0.10.5 Batch 3A (Track 2): Solid 32x32 XY / 72u (standing) or 36u (crouched) Z hull collision
    // between local human player and live bots/hostages (supports standing on crouched bot heads).
    bool resolve_player_actor_collision(
        Vec3& player_pos_g,
        Vec3& player_vel_g,
        bool crouched,
        const physics::BspCollisionWorld* col = nullptr
    ) const noexcept;

    void step_bots(
        const physics::BspCollisionWorld& col,
        Vec3 player_pos_g,
        Vec3 player_eye_g,
        u8 player_team,
        bool player_alive,
        bool frozen,
        f32 dt,
        CsMatchEvents& out_events,
        const WorldSimulation* world_sim = nullptr
    );

    // Applies damage to a bot (armor absorbs a share unless unhelmeted headshot).
    // Returns true if the bot was killed by this hit.
    bool damage_bot(
        i32 bot_id,
        f32 dmg,
        bool headshot,
        std::string_view killer_name,
        std::string_view weapon_name,
        CsMatchEvents& out_events,
        f32 armor_penetration = 0.75f,
        u8 attacker_team = kCsTeamNone,
        const physics::BspCollisionWorld* col = nullptr,
        std::string_view weapon_classname = {},
        i32 attacker_entity_id = -1,
        Vec3 attacker_pos_g = {},
        i32 hitgroup = 0
    );

    // Records a confirmed bot kill on the local player: updates bot frags/streak/money/morale
    // and emits a structured kill feed notice (#34/#35).
    void record_bot_kill_on_player(
        i32 attacker_bot_id,
        std::string_view player_name,
        u8 player_team,
        std::string_view weapon_name,
        std::string_view weapon_classname,
        bool headshot,
        CsMatchEvents& out_events
    );

    [[nodiscard]] CsRaycastHit raycast_hit_bot_or_hostage(
        Vec3 start_g,
        Vec3 end_g,
        u8 shooter_team,
        bool friendly_fire = false,
        i32 ignore_bot_id = -1
    ) const noexcept;

    // Read-only state accessors
    [[nodiscard]] const std::vector<CsVolume>& bomb_sites() const noexcept { return bomb_sites_; }
    [[nodiscard]] const std::vector<CsVolume>& rescue_zones() const noexcept { return rescue_zones_; }
    [[nodiscard]] const std::vector<CsVolume>& buy_zones() const noexcept { return buy_zones_; }
    [[nodiscard]] const std::vector<CsSpawnPoint>& ct_spawns() const noexcept { return ct_spawns_; }
    [[nodiscard]] const std::vector<CsSpawnPoint>& t_spawns() const noexcept { return t_spawns_; }
    [[nodiscard]] const std::vector<CsHostage>& hostages() const noexcept { return hostages_; }
    [[nodiscard]] const std::vector<DroppedWeapon>& dropped_weapons() const noexcept { return dropped_weapons_; }
    [[nodiscard]] const std::vector<CsGrenade>& grenades() const noexcept { return grenades_; }
    [[nodiscard]] const std::vector<CsBot>& bots() const noexcept { return bots_; }
    void teleport_bot(std::size_t bot_index, Vec3 dest_pos_g, f32 dest_yaw_rad) noexcept {
        if (bot_index >= bots_.size()) return;
        auto& b = bots_[bot_index];
        b.pos_g = dest_pos_g;
        b.last_pos_g = dest_pos_g;
        b.yaw_rad = dest_yaw_rad;
        b.vel_g = {};
        b.nav_path.clear();
        b.nav_waypoints.clear();
        b.nav_path_idx = 0u;
        b.player_move_synced = false;
    }
    [[nodiscard]] const CsBombState& bomb_state() const noexcept { return bomb_; }
    [[nodiscard]] const CsBotSettings& bot_settings() const noexcept { return settings_; }

    [[nodiscard]] bool has_bomb_sites() const noexcept { return !bomb_sites_.empty(); }
    [[nodiscard]] bool has_hostages() const noexcept { return !hostages_.empty(); }
    [[nodiscard]] bool c4_planted() const noexcept { return bomb_.c4_planted; }
    [[nodiscard]] Vec3 c4_pos_g() const noexcept { return bomb_.c4_pos_g; }
    [[nodiscard]] f32 c4_timer_s() const noexcept { return bomb_.c4_timer_s; }
    [[nodiscard]] bool player_has_c4() const noexcept { return bomb_.player_has_c4; }
    [[nodiscard]] f32 plant_progress() const noexcept { return bomb_.plant_progress; }
    [[nodiscard]] f32 defuse_progress() const noexcept { return bomb_.defuse_progress; }
    [[nodiscard]] bool planting_active() const noexcept { return bomb_.planting_active; }
    [[nodiscard]] bool defusing_active() const noexcept { return bomb_.defusing_active; }
    [[nodiscard]] bool defusing_with_kit() const noexcept { return bomb_.defusing_with_kit; }
    [[nodiscard]] i32 active_defuser_bot_id() const noexcept { return bomb_.active_defuser_bot_id; }
    [[nodiscard]] bool defusing_by_player() const noexcept { return bomb_.defusing_by_player; }

    void set_player_status(u8 team, bool alive) noexcept {
        player_team_ = team;
        player_alive_ = alive;
    }

    [[nodiscard]] int alive_ct_bots() const noexcept;
    [[nodiscard]] int alive_t_bots() const noexcept;
    [[nodiscard]] int alive_ct_members() const noexcept;
    [[nodiscard]] int alive_t_members() const noexcept;

    [[nodiscard]] bool can_defuse_c4(
        Vec3 pos_g,
        bool on_ground,
        const physics::BspCollisionWorld* col
    ) const noexcept;
    [[nodiscard]] bool is_another_defuser_active(i32 candidate_bot_id) const noexcept;
    [[nodiscard]] bool is_bot_escorting_hostage(i32 bot_id) const noexcept;
    bool find_hostage_nav_path(Vec3 from_g, Vec3 to_g, std::vector<Vec3>& out_path) const;

    [[nodiscard]] static f32 cs_weapon_reload_duration(std::string_view classname) noexcept;
    [[nodiscard]] static bool is_cs_shotgun_classname(std::string_view classname) noexcept;
    [[nodiscard]] static int cs_weapon_tier(std::string_view classname) noexcept;
    [[nodiscard]] static bool is_shield_deflecting(
        const CsBot& bot,
        Vec3 attacker_pos_g,
        std::string_view weapon_classname
    ) noexcept;
    [[nodiscard]] static f32 apply_cs_hitgroup_and_backstab(
        f32 base_dmg,
        i32 hitgroup,
        bool is_knife,
        f32 target_yaw_rad,
        Vec3 attacker_pos_g,
        Vec3 target_pos_g
    ) noexcept;

    bool try_bot_scavenge_dropped_rifle(
        CsBot& bot,
        const physics::BspCollisionWorld* col,
        CsMatchEvents& out_events,
        Vec3& out_steer_goal
    );

    [[nodiscard]] std::string resolve_bot_sound(std::string_view cs_sound) const;

private:
    struct BotWeaponStats {
        const char* classname = "weapon_glock18";
        const char* display_name = "Glock 18";
        const char* worldmodel = "models/w_glock18.mdl";
        const char* fire_sound = "weapons/glock18-2.wav";
        int price = 400;
        int clip_size = 20;
        int reserve_size = 120;
        f32 damage = 21.0f;
        f32 armor_pen = 0.55f;
        f32 fire_interval = 0.16f;
        f32 reload_time = 2.2f;
        f32 max_range = 1600.0f;
        bool is_primary = false;
        bool is_melee = false;
    };

    struct NavNode {
        Vec3 pos_g{};
        std::vector<u16> neighbors;
    };

    struct NavOpenEntry {
        f32 f = 0.0f;
        u16 idx = 0u;
    };

    [[nodiscard]] u32 next_rand() noexcept;
    [[nodiscard]] f32 rand_unit() noexcept;
    [[nodiscard]] f32 rand_range(f32 lo, f32 hi) noexcept;
    [[nodiscard]] CsBot* find_bot(i32 bot_id) noexcept;
    [[nodiscard]] const CsBot* find_bot(i32 bot_id) const noexcept;
    [[nodiscard]] static BotWeaponStats weapon_stats_for(std::string_view classname) noexcept;
    void switch_bot_dm_weapon(CsBot& bot, WeaponId next_id) noexcept;
    [[nodiscard]] WeaponId select_best_dm_weapon(const CsBot& bot, f32 target_dist) const noexcept;
    [[nodiscard]] f32 score_dm_pickup_for_bot(const CsBot& bot, const ai::PickupView& pk) const noexcept;
    [[nodiscard]] i32 select_best_dm_pickup_index(const CsBot& bot, f32 max_dist, f32& out_best_score) const noexcept;
    void equip_bot_for_round(CsBot& bot);
    [[nodiscard]] Vec3 pick_spawn_for_team(u8 team, std::size_t index, f32& out_yaw) const noexcept;
    [[nodiscard]] Vec3 pick_bot_goal(const CsBot& bot);
    void assign_bot_goal(CsBot& bot, Vec3 goal_g, bool force_repath = false);
    void try_play_radio(u8 team, std::string_view wav, Vec3 pos_g, CsMatchEvents& out_events);
    void move_actor_with_collision(
        Vec3& pos_g,
        Vec3& vel_g,
        Vec3 wish_dir_xy,
        f32 speed,
        const physics::BspCollisionWorld& col,
        f32 dt,
        bool use_crouch_hull = false,
        bool on_ladder = false,
        f32 ladder_vel_z = 0.0f,
        u8 water_level = 0u,
        f32 swim_target_z = 0.0f,
        f32 underwater_time_s = 0.0f,
        Vec3 base_vel_g = {},
        bool* out_on_ground = nullptr
    ) const noexcept;
    void sync_bot_to_player_move(CsBot& bot) const noexcept;
    void sync_bot_from_player_move(CsBot& bot) const noexcept;
    void configure_bot_move_params(CsBot& bot, bool frozen) const noexcept;
    [[nodiscard]] u8 compute_bot_water_level(
        Vec3 pos_g,
        bool crouched,
        const physics::BspCollisionWorld& col,
        i32& out_contents
    ) const noexcept;
    void step_bot_water_and_hazards(
        CsBot& bot,
        const physics::BspCollisionWorld& col,
        const WorldSimulation* world_sim,
        f32 dt,
        CsMatchEvents& out_events
    );
    void step_bot_mover_carry(
        CsBot& bot,
        const physics::BspCollisionWorld& col,
        const WorldSimulation* world_sim
    ) noexcept;
    void apply_bot_fall_damage(
        CsBot& bot,
        f32 prev_fall_speed,
        const physics::BspCollisionWorld& col,
        CsMatchEvents& out_events
    );
    void resolve_actor_collisions(
        const physics::BspCollisionWorld& col,
        Vec3 player_pos_g,
        bool player_alive
    ) noexcept;
    void detonate_c4(Vec3 player_pos_g, CsMatchEvents& out_events);
    void drop_bot_gear(CsBot& bot, const physics::BspCollisionWorld* col = nullptr);
    void disarm_bot_satchels(i32 bot_id) noexcept;
    void execute_bot_repath(CsBot& bot);

    std::vector<CsVolume> bomb_sites_;
    std::vector<CsVolume> rescue_zones_;
    std::vector<CsVolume> buy_zones_;
    std::vector<CsSpawnPoint> ct_spawns_;
    std::vector<CsSpawnPoint> t_spawns_;
    std::vector<Vec3> extra_nav_seeds_;
    std::vector<ai::NavTeleportLink> nav_teleports_;
    std::vector<ai::NavPlatformLink> nav_platforms_;
    const physics::BspCollisionWorld* last_nav_col_ = nullptr;
    const WorldSimulation* world_sim_ = nullptr;
    std::vector<CsHostage> hostages_;
    std::vector<DroppedWeapon> dropped_weapons_;
    std::vector<CsGrenade> grenades_;
    std::vector<CsBot> bots_;
    std::vector<NavNode> nav_nodes_;
    ai::NavGraph ai_nav_graph_{};
    std::array<ai::SquadBlackboard, 2> ai_squads_{};
    std::vector<ai::PickupView> dm_pickups_{};
    std::vector<ai::HazardVolume> dm_hazards_{};
    ai::DmItemTimerTracker dm_item_tracker_{};
    ai::HazardMonitor dm_hazard_monitor_{};
    std::vector<ai::DmSatchelTrap> dm_satchel_traps_{};
    std::vector<DmProjectile> dm_projectiles_{};
    std::vector<DmBeamSegment> dm_beams_{};
    std::vector<DmChargerStation> dm_chargers_{};
    bool dm_bunker_door_closed_ = false;
    i32 player_frags_ = 0;
    i32 player_kill_streak_ = 0;
    std::string player_name_ = "Player";
    bool player_crouched_ = false;
    Vec3 player_vel_g_{};
    f32 player_health_ = 100.0f;
    f32 player_armor_ = 0.0f;
    f32 player_light_level_ = 0.78f;
    bool player_muzzle_flashing_ = false;
    f32 player_weapon_threat_ = 1.25f;
    bool friendly_fire_ = false;
    std::vector<BotBulletImpact> pending_bullet_impacts_{};
    u8 player_team_ = kCsTeamNone;
    bool player_alive_ = false;
    f32 ai_sim_time_s_ = 0.0f;
    u32 ai_tick_frame_ = 0u;
    i32 t_loss_streak_ = 0;
    i32 ct_loss_streak_ = 0;
    mutable std::vector<f32> nav_g_score_;
    mutable std::vector<u16> nav_came_from_;
    mutable std::vector<u8> nav_closed_;
    mutable std::vector<NavOpenEntry> nav_open_;
    mutable std::vector<u16> nav_chain_;
    bool nav_build_attempted_ = false;
    u32 path_solves_this_tick_ = 0u;
    std::size_t path_solve_rr_cursor_ = 0u;
    bool in_step_bots_ = false;
    bool prev_bounty_active_ = false;
    i32 prev_bounty_target_id_ = -1;
    std::array<f32, 3> radio_cooldown_s_{{0.0f, 0.0f, 0.0f}};

    CsBombState bomb_{};
    CsBotSettings settings_{};
    std::vector<std::string> custom_bot_names_;
    f32 c4_duration_s_ = kC4DefaultTimerS;
    u32 next_dropped_id_ = 1u;
    i32 next_bot_id_ = 1;
    u32 rng_state_ = 0x1337C516u;
    bool deathmatch_ffa_ = false;
    bool bounty_coalition_enabled_ = true;
    std::size_t dm_spawn_cursor_ = 0u;
    [[nodiscard]] Vec3 pick_dm_spawn(Vec3 avoid_pos_g, f32& out_yaw) noexcept;
    bool step_bot_plant(CsBot& bot, const physics::BspCollisionWorld& col,
                        bool nearby_threat, f32 dt, CsMatchEvents& out_events);
    void fire_bot_ballistic_shot(
        CsBot& bot,
        Vec3 bot_eye_g,
        const BotWeaponStats& wstats,
        const physics::BspCollisionWorld& col,
        Vec3 player_pos_g,
        u8 player_team,
        bool player_alive,
        f32 base_acc,
        f32 alt_dmg_scale,
        f32 alt_acc_scale,
        bool used_alt_fire,
        CsMatchEvents& out_events
    );
    void step_bot_locomotion(
        CsBot& bot,
        const physics::BspCollisionWorld& col,
        f32 safe_dt,
        CsMatchEvents& out_events,
        bool busy_with_objective,
        bool has_enemy,
        bool is_melee_weapon,
        u32 diff_idx,
        f32 crouch_chance,
        f32 best_enemy_dist,
        Vec3 enemy_pos,
        Vec3 bot_eye,
        bool want_counter_strafe,
        bool coalition_member,
        bool bounty_just_activated,
        bool fired_this_tick,
        const WorldSimulation* world_sim
    );
    bool step_bot_defuse(
        CsBot& bot,
        bool nearby_threat,
        f32 dt,
        CsMatchEvents& out_events,
        const physics::BspCollisionWorld* col = nullptr
    );
    void step_bot_dm_tactics(
        CsBot& bot,
        bool& busy_with_objective,
        f32 safe_dt,
        bool has_enemy,
        bool coalition_member,
        i32 best_scavenge_idx,
        f32 best_scavenge_score,
        u16 chosen_utility_action_id,
        std::span<const ai::BotTargetView> ai_targets,
        Vec3 player_pos_g,
        bool player_alive,
        const physics::BspCollisionWorld& col,
        CsMatchEvents& out_events
    );
    void step_hostage_navigation(
        CsHostage& h,
        Vec3 target_g,
        const physics::BspCollisionWorld& col,
        f32 dt,
        CsMatchEvents& out_events
    );
    void notify_hostages_threat(
        Vec3 threat_pos_g,
        f32 radius_g,
        f32 fear_delta,
        const physics::BspCollisionWorld* col = nullptr
    ) noexcept;

    // The parts of step_bots(), in the order they run (cs_match_bots.cpp and cs_match_bot_*.cpp).
    struct BotStepContext;
    struct BotTick;
    struct BotAltFire;
    void step_fallen_bots(f32 safe_dt);
    [[nodiscard]] std::vector<ai::BotTargetView> collect_bot_targets(Vec3 player_pos_g, u8 player_team, bool player_alive) const;
    void update_bounty_coalition(BotStepContext& ctx);
    void step_frozen_bots(const BotStepContext& ctx);
    void solve_deferred_paths();
    void step_bot_timers(CsBot& bot, const BotStepContext& ctx, BotTick& tick);
    void step_bot_senses(CsBot& bot, const BotStepContext& ctx, BotTick& tick);
    void step_bot_weapon_choice(CsBot& bot, BotTick& tick);
    void step_bot_confidence(CsBot& bot, const BotStepContext& ctx, const BotTick& tick);
    void step_bot_objectives(CsBot& bot, const BotStepContext& ctx, BotTick& tick);
    void step_bot_combat(CsBot& bot, const BotStepContext& ctx, BotTick& tick);
    void aim_bot_at_enemy(CsBot& bot, const BotStepContext& ctx, BotTick& tick);
    void step_bot_grenade_throw(CsBot& bot, const BotStepContext& ctx, BotTick& tick);
    void step_bot_attack(CsBot& bot, const BotStepContext& ctx, BotTick& tick);
    void step_bot_melee(CsBot& bot, const BotStepContext& ctx, BotTick& tick);
    void start_bot_reload_or_fallback(CsBot& bot, const BotStepContext& ctx, const BotTick& tick);
    [[nodiscard]] BotAltFire try_bot_alt_fire(CsBot& bot, const BotStepContext& ctx, BotTick& tick);
    void fire_bot_weapon(CsBot& bot, const BotStepContext& ctx, BotTick& tick, const ai::CsFireDecision& cs_fd);
    void step_bot_utility(CsBot& bot, const BotStepContext& ctx, BotTick& tick);
    void sync_bot_intent(CsBot& bot, const BotTick& tick);
    void step_bot_save_weapon(CsBot& bot, const BotTick& tick);
    void step_bot_trade(CsBot& bot, const BotStepContext& ctx, const BotTick& tick);
    void step_bot_movement(CsBot& bot, const BotStepContext& ctx, BotTick& tick);
};

} // namespace gsr::world
