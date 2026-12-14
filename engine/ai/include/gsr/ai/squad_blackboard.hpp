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
    BountyTarget // HL1 DM: AI coalition teaming up against a dominant top fragger
};

struct SquadThreatRecord {
    i32 target_entity_id = -1;
    Vec3 pos_g{};
    Vec3 vel_g{};
    f32 report_time_s = -100.0f;
    f32 available_time_s = -100.0f; // report_time_s + 0.15..0.35s comms delay (zero hive-mind)
    f32 stationary_since_s = -100.0f;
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
    static constexpr f32 kCommsDelayMinS = 0.15f;
    static constexpr f32 kCommsDelayMaxS = 0.35f;
    static constexpr f32 kGrenadeFlushMinStationaryS = 1.5f;
    static constexpr f32 kGrenadeFlushMaxStationaryS = 6.0f;
    static constexpr f32 kTradeWindowS = 2.0f;
    static constexpr f32 kTradeMaxDist = 450.0f;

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
    TradeOpportunity trade_{};
    BarkRecord last_bark_{};
    std::array<f32, 9> last_bark_by_event_{
        -100.0f, -100.0f, -100.0f, -100.0f, -100.0f, -100.0f, -100.0f, -100.0f, -100.0f
    };
    BountyCoalitionState bounty_{};
};

} // namespace gsr::ai
