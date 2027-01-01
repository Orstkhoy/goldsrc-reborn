#pragma once

#include "gsr/ai/world_view.hpp"
#include "gsr/core/types.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace gsr::ai {

enum class TacticalSlot : u8 {
    None = 0,
    Engage1,
    Engage2,
    Flank,
    GrenadeFlush,
    Trade
};

enum class BarkEvent : u8 {
    None = 0,
    Contact,
    Flanking,
    ThrowingGrenade,
    ManDown,
    CoveringFire,
    NeedBackup,
    ObjectiveSecured,
    BountyTarget, // HL1 DM: AI coalition teaming up against a dominant top fragger
    Flashing,
    Smoking,
    Rotating,
    Saving,
    BunkerRush,
    TradeSwing
};

struct SquadThreatRecord {
    i32 target_entity_id = -1;
    Vec3 pos_g{};
    Vec3 vel_g{};
    f32 report_time_s = -100.0f;
    f32 available_time_s = -100.0f; // report_time_s + 0.15..0.35s comms delay (zero hive-mind)
    f32 stationary_since_s = -100.0f;
    Vec3 stationary_at_g{};         // Where it stood at that time
    i32 reporter_id = -1;
    bool active = false;
};

struct SlotReservation {
    TacticalSlot slot = TacticalSlot::None;
    i32 bot_id = -1;
    i32 target_entity_id = -1;
    f32 expire_time_s = -100.0f;
};

struct BarkRecord {
    BarkEvent event = BarkEvent::None;
    i32 speaker_id = -1;
    i32 target_id = -1;
    f32 timestamp_s = -100.0f;
};

// HL1 Deathmatch anti-snowball coalition against a runaway top fragger.
struct BountyCoalitionConfig {
    i32 min_frags = 8;           // Minimum total frags before bounty can trigger
    i32 trigger_lead = 6;        // Frag lead over 2nd place that triggers the alliance
    i32 trigger_streak = 5;      // Or active kill streak >= 5 (with >= min_frags)
    i32 clear_lead = 2;          // Deactivate once lead drops to <= 2 and streak is broken
    f32 truce_aggro_scale = 0.25f; // Coalition bots strongly deprioritize fighting each other
};

struct BountyCoalitionState {
    bool active = false;
    i32 target_entity_id = -1;
    i32 target_frags = 0;
    i32 target_lead = 0;
    i32 target_streak = 0;
    f32 activated_at_s = -100.0f;
};

struct TradeOpportunity {
    bool active = false;
    i32 killer_entity_id = -1;
    Vec3 death_pos_g{};
    f32 expire_time_s = -100.0f;
};

// Anti-pattern death memory: prevents bots from dry-peeking the exact same fatal node/angle repeatedly.
struct DeathMemoryEntry {
    i32 victim_bot_id = -1;
    i32 killer_entity_id = -1;
    Vec3 death_pos_g{};
    Vec3 threat_pos_g{};
    i32 fatal_node = -1;
    f32 fatal_yaw_deg = 0.0f;
    f32 timestamp_s = -100.0f;
    f32 expire_time_s = -100.0f;
    i32 punish_count = 1;
    bool active = false;
};

// True Trade double-peek shadow coordination: Trade bot holds 1.5-2.5m (60-100u) behind Engage1
// and swings immediately when Engage1 takes damage or dies.
struct TradeShadowState {
    i32 engage1_bot_id = -1;
    i32 target_entity_id = -1;
    Vec3 engage1_pos_g{};
    Vec3 engage1_forward_xy{1.0f, 0.0f, 0.0f};
    Vec3 threat_pos_g{};
    f32 engage1_last_damage_s = -100.0f;
    bool engage1_dead = false;
    bool swing_triggered = false;
    f32 expire_time_s = -100.0f;
    bool active = false;
};

// Shared negative-intel record: a coalition scout checked this area and confirmed the target is not here.
struct ClearedSectorRecord {
    Vec3 pos_g{};
    f32 cleared_time_s = -100.0f;
    i32 scout_id = -1;
    bool active = false;
};

class SquadBlackboard {
public:
    static constexpr std::size_t kMaxThreats = 8;
    static constexpr std::size_t kMaxSlots = 16;
    static constexpr std::size_t kMaxClearedSectors = 16;
    static constexpr std::size_t kMaxDeathMemories = 16;
    static constexpr f32 kCommsDelayMinS = 0.15f;
    static constexpr f32 kCommsDelayMaxS = 0.35f;
    static constexpr f32 kThreatLifetimeS = 8.0f;
    static constexpr f32 kGrenadeFlushMinStationaryS = 1.5f;
    static constexpr f32 kGrenadeFlushMaxStationaryS = 6.0f;
    static constexpr f32 kTradeWindowS = 2.0f;
    static constexpr f32 kTradeMaxDist = 450.0f;
    static constexpr f32 kDeathMemoryDurationS = 35.0f;
    static constexpr f32 kTradeShadowOffsetMinU = 60.0f;  // ~1.5m
    static constexpr f32 kTradeShadowOffsetMaxU = 100.0f; // ~2.5m

    void reset() noexcept;

    // Report a spotted enemy into the squad blackboard with realistic 150-350 ms comms delay.
    void report_threat(
        i32 reporter_id,
        i32 target_entity_id,
        Vec3 pos_g,
        Vec3 vel_g,
        f32 now_s,
        f32 comms_delay_s = 0.25f
    ) noexcept;

    // Nobody has to look for a dead enemy.
    void forget_threat(i32 target_entity_id) noexcept;

    // Returns threats whose comms delay has elapsed (ready for teammates to consume).
    [[nodiscard]] std::size_t collect_deliverable_threats(
        f32 now_s,
        std::span<SquadThreatRecord> out_threats
    ) const noexcept;

    // Reserves a tactical role (Engage1/2, Flank, GrenadeFlush, Trade) to avoid overlapping AI behavior.
    [[nodiscard]] bool reserve_slot(
        i32 bot_id,
        i32 target_entity_id,
        TacticalSlot slot,
        f32 now_s,
        f32 duration_s = 4.0f
    ) noexcept;

    [[nodiscard]] TacticalSlot bot_slot(i32 bot_id, f32 now_s) const noexcept;
    [[nodiscard]] bool is_grenade_flush_ready(i32 target_entity_id, f32 now_s) const noexcept;

    // Records teammate death for CS 2.0s / 450u trade window.
    void record_teammate_death(i32 killer_entity_id, Vec3 death_pos_g, f32 now_s) noexcept;
    [[nodiscard]] bool has_trade_opportunity(Vec3 bot_pos_g, f32 now_s, TradeOpportunity& out_trade) const noexcept;

    // Anti-pattern death memory: track fatal nodes & peek angles so bots rotate, flank, or flash first.
    void report_bot_death(
        i32 victim_bot_id,
        i32 killer_entity_id,
        Vec3 death_pos_g,
        Vec3 threat_pos_g,
        i32 fatal_node,
        f32 now_s,
        f32 duration_s = kDeathMemoryDurationS
    ) noexcept;
    [[nodiscard]] bool is_angle_recently_punished(
        Vec3 pos_g,
        f32 look_yaw_deg,
        f32 now_s,
        f32 radius = 220.0f,
        f32 angle_tol_deg = 40.0f,
        i32* out_punish_count = nullptr
    ) const noexcept;
    [[nodiscard]] bool is_node_recently_punished(
        i32 node_id,
        f32 now_s,
        i32* out_punish_count = nullptr
    ) const noexcept;
    [[nodiscard]] std::size_t active_death_memory_count(f32 now_s) const noexcept;

    // True Trade double-peek shadow coordination.
    void update_engage1_shadow(
        i32 engage1_bot_id,
        i32 target_entity_id,
        Vec3 pos_g,
        Vec3 forward_xy,
        Vec3 threat_pos_g,
        f32 now_s
    ) noexcept;
    void report_engage1_damaged(
        i32 engage1_bot_id,
        i32 attacker_id,
        Vec3 pos_g,
        Vec3 threat_pos_g,
        f32 now_s
    ) noexcept;
    [[nodiscard]] bool compute_trade_shadow_goal(
        i32 trade_bot_id,
        Vec3 bot_pos_g,
        f32 now_s,
        Vec3& out_goal_g,
        bool& out_swing_now,
        Vec3& out_swing_target_g
    ) const noexcept;

    // BarkArbiter: rate-limits squad callouts so bots don't spam overlapping radio/HECU lines.
    [[nodiscard]] bool request_bark(
        BarkEvent evt,
        i32 speaker_id,
        i32 target_id,
        f32 now_s,
        f32 cooldown_s = 2.5f
    ) noexcept;
    [[nodiscard]] const BarkRecord& last_bark() const noexcept { return last_bark_; }

    // HL1 Deathmatch anti-snowball Bounty Coalition evaluator.
    // Returns true if a new bounty was just activated this tick.
    bool update_dm_bounty_coalition(
        std::span<const BotTargetView> players,
        f32 now_s,
        const BountyCoalitionConfig& cfg = {}
    ) noexcept;

    [[nodiscard]] const BountyCoalitionState& bounty() const noexcept { return bounty_; }
    void clear_bounty() noexcept;

    // Coalition cooperative search: report & query recently cleared ("target not here") sectors.
    void report_cleared_sector(i32 scout_id, Vec3 pos_g, f32 now_s) noexcept;
    [[nodiscard]] bool is_sector_recently_cleared(
        Vec3 pos_g,
        f32 now_s,
        f32 radius = 260.0f,
        f32 max_age_s = 12.0f
    ) const noexcept;
    [[nodiscard]] std::size_t collect_cleared_sectors(
        f32 now_s,
        std::span<ClearedSectorRecord> out_sectors,
        f32 max_age_s = 12.0f
    ) const noexcept;

    void tick_prune(f32 now_s) noexcept;

private:
    std::array<SquadThreatRecord, kMaxThreats> threats_{};
    std::array<SlotReservation, kMaxSlots> slots_{};
    std::array<ClearedSectorRecord, kMaxClearedSectors> cleared_sectors_{};
    std::array<DeathMemoryEntry, kMaxDeathMemories> death_memories_{};
    TradeOpportunity trade_{};
    TradeShadowState trade_shadow_{};
    BarkRecord last_bark_{};
    std::array<f32, 15> last_bark_by_event_{
        -100.0f, -100.0f, -100.0f, -100.0f, -100.0f,
        -100.0f, -100.0f, -100.0f, -100.0f, -100.0f,
        -100.0f, -100.0f, -100.0f, -100.0f, -100.0f
    };
    BountyCoalitionState bounty_{};
};

} // namespace gsr::ai
