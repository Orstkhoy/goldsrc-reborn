#include "gsr/ai/squad_blackboard.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>

namespace gsr::ai {

namespace {

inline f32 dist3d(Vec3 a, Vec3 b) noexcept {
    const f32 dx = a.x - b.x;
    const f32 dy = a.y - b.y;
    const f32 dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

inline f32 wrap_angle_deg(f32 deg) noexcept {
    while (deg > 180.0f) deg -= 360.0f;
    while (deg < -180.0f) deg += 360.0f;
    return deg;
}

inline f32 yaw_deg_between(Vec3 from, Vec3 to) noexcept {
    const f32 dx = to.x - from.x;
    const f32 dy = to.y - from.y;
    if ((dx * dx + dy * dy) < 1e-4f) {
        return 0.0f;
    }
    return std::atan2(dy, dx) * (180.0f / math::kPi);
}

} // namespace

void SquadBlackboard::reset() noexcept {
    threats_ = {};
    slots_ = {};
    death_memories_ = {};
    trade_ = {};
    trade_shadow_ = {};
    last_bark_ = {};
    last_bark_by_event_.fill(-100.0f);
    bounty_ = {};
    cleared_sectors_ = {};
}

void SquadBlackboard::clear_bounty() noexcept {
    bounty_ = {};
    cleared_sectors_ = {};
}

void SquadBlackboard::report_threat(
    i32 reporter_id,
    i32 target_entity_id,
    Vec3 pos_g,
    Vec3 vel_g,
    f32 now_s,
    f32 comms_delay_s
) noexcept {
    const f32 clamped_delay = std::clamp(comms_delay_s, kCommsDelayMinS, kCommsDelayMaxS);

    SquadThreatRecord* slot = nullptr;
    SquadThreatRecord* oldest = &threats_[0];
    for (auto& rec : threats_) {
        if (rec.active && rec.target_entity_id == target_entity_id) {
            slot = &rec;
            break;
        }
        if (!rec.active && slot == nullptr) {
            slot = &rec;
        }
        if (rec.report_time_s < oldest->report_time_s) {
            oldest = &rec;
        }
    }
    if (slot == nullptr) {
        slot = oldest;
    }

    // A record that nobody reads any more is news again
    const bool same_target = slot->active && (slot->target_entity_id == target_entity_id) && (now_s - slot->report_time_s) <= kThreatLifetimeS;
    const bool moved_significantly = same_target && (dist3d(slot->stationary_at_g, pos_g) > 64.0f);

    if (!same_target || moved_significantly) {
        slot->stationary_since_s = now_s;
        slot->stationary_at_g = pos_g;
    }
    slot->target_entity_id = target_entity_id;
    slot->pos_g = pos_g;
    slot->vel_g = vel_g;
    slot->report_time_s = now_s;
    // The first report counts. Who sees an enemy reports it in every frame, and would put off the delivery forever.
    if (!same_target) {
        slot->available_time_s = now_s + clamped_delay;
    }
    slot->reporter_id = reporter_id;
    slot->active = true;
}

void SquadBlackboard::forget_threat(i32 target_entity_id) noexcept {
    for (auto& rec : threats_) {
        if (rec.target_entity_id == target_entity_id) rec = {};
    }
}

std::size_t SquadBlackboard::collect_deliverable_threats(
    f32 now_s,
    std::span<SquadThreatRecord> out_threats
) const noexcept {
    std::size_t count = 0;
    for (const auto& rec : threats_) {
        if (!rec.active) continue;
        if (now_s < rec.available_time_s) continue; // Realistic comms delay not elapsed yet
        if ((now_s - rec.report_time_s) > kThreatLifetimeS) continue;
        if (count < out_threats.size()) {
            out_threats[count++] = rec;
        }
    }
    return count;
}

bool SquadBlackboard::reserve_slot(
    i32 bot_id,
    i32 target_entity_id,
    TacticalSlot slot,
    f32 now_s,
    f32 duration_s
) noexcept {
    if (slot == TacticalSlot::None || bot_id < 0) return false;

    // Check if another bot already owns this exact slot for this target.
    for (const auto& s : slots_) {
        if (s.slot == slot && s.target_entity_id == target_entity_id &&
            s.expire_time_s > now_s && s.bot_id != bot_id) {
            return false;
        }
    }

    // Reuse this bot's existing reservation or find a free/expired entry.
    SlotReservation* dst = nullptr;
    for (auto& s : slots_) {
        if (s.bot_id == bot_id) {
            dst = &s;
            break;
        }
        if ((s.slot == TacticalSlot::None || s.expire_time_s <= now_s) && dst == nullptr) {
            dst = &s;
        }
    }
    if (dst == nullptr) {
        return false;
    }
    dst->slot = slot;
    dst->bot_id = bot_id;
    dst->target_entity_id = target_entity_id;
    dst->expire_time_s = now_s + std::max(0.5f, duration_s);
    return true;
}

TacticalSlot SquadBlackboard::bot_slot(i32 bot_id, f32 now_s) const noexcept {
    for (const auto& s : slots_) {
        if (s.bot_id == bot_id && s.expire_time_s > now_s) {
            return s.slot;
        }
    }
    return TacticalSlot::None;
}

bool SquadBlackboard::is_grenade_flush_ready(i32 target_entity_id, f32 now_s) const noexcept {
    for (const auto& rec : threats_) {
        if (!rec.active || rec.target_entity_id != target_entity_id) continue;
        if (now_s < rec.available_time_s) return false;
        const f32 stationary_dur = now_s - rec.stationary_since_s;
        return stationary_dur >= kGrenadeFlushMinStationaryS &&
               stationary_dur <= kGrenadeFlushMaxStationaryS;
    }
    return false;
}

void SquadBlackboard::record_teammate_death(i32 killer_entity_id, Vec3 death_pos_g, f32 now_s) noexcept {
    trade_.active = true;
    trade_.killer_entity_id = killer_entity_id;
    trade_.death_pos_g = death_pos_g;
    trade_.expire_time_s = now_s + kTradeWindowS;

    if (trade_shadow_.active && now_s < trade_shadow_.expire_time_s &&
        dist3d(trade_shadow_.engage1_pos_g, death_pos_g) <= 220.0f) {
        trade_shadow_.engage1_dead = true;
        trade_shadow_.swing_triggered = true;
        trade_shadow_.expire_time_s = std::max(trade_shadow_.expire_time_s, now_s + kTradeWindowS);
    }
}

bool SquadBlackboard::has_trade_opportunity(Vec3 bot_pos_g, f32 now_s, TradeOpportunity& out_trade) const noexcept {
    if (!trade_.active || now_s > trade_.expire_time_s) {
        return false;
    }
    if (dist3d(bot_pos_g, trade_.death_pos_g) > kTradeMaxDist) {
        return false;
    }
    out_trade = trade_;
    return true;
}

void SquadBlackboard::report_bot_death(
    i32 victim_bot_id,
    i32 killer_entity_id,
    Vec3 death_pos_g,
    Vec3 threat_pos_g,
    i32 fatal_node,
    f32 now_s,
    f32 duration_s
) noexcept {
    const f32 yaw_deg = yaw_deg_between(death_pos_g, threat_pos_g);
    const f32 ttl = std::max(5.0f, duration_s);

    DeathMemoryEntry* slot = nullptr;
    DeathMemoryEntry* oldest = &death_memories_[0];
    for (auto& e : death_memories_) {
        if (e.active && now_s < e.expire_time_s) {
            const bool same_node = (fatal_node >= 0 && e.fatal_node == fatal_node);
            const bool near_pos = (dist3d(e.death_pos_g, death_pos_g) <= 160.0f);
            const bool same_angle = std::abs(wrap_angle_deg(e.fatal_yaw_deg - yaw_deg)) <= 35.0f;
            if ((same_node || near_pos) && same_angle) {
                e.punish_count += 1;
                e.victim_bot_id = victim_bot_id;
                e.killer_entity_id = killer_entity_id;
                e.threat_pos_g = threat_pos_g;
                e.timestamp_s = now_s;
                e.expire_time_s = now_s + ttl;
                return;
            }
        }
        if ((!e.active || now_s >= e.expire_time_s) && slot == nullptr) {
            slot = &e;
        }
        if (e.timestamp_s < oldest->timestamp_s) {
            oldest = &e;
        }
    }
    if (slot == nullptr) {
        slot = oldest;
    }
    slot->victim_bot_id = victim_bot_id;
    slot->killer_entity_id = killer_entity_id;
    slot->death_pos_g = death_pos_g;
    slot->threat_pos_g = threat_pos_g;
    slot->fatal_node = fatal_node;
    slot->fatal_yaw_deg = yaw_deg;
    slot->timestamp_s = now_s;
    slot->expire_time_s = now_s + ttl;
    slot->punish_count = 1;
    slot->active = true;

    if (trade_shadow_.active && trade_shadow_.engage1_bot_id == victim_bot_id) {
        trade_shadow_.engage1_dead = true;
        trade_shadow_.swing_triggered = true;
        trade_shadow_.threat_pos_g = threat_pos_g;
        trade_shadow_.expire_time_s = std::max(trade_shadow_.expire_time_s, now_s + kTradeWindowS);
    }
}

bool SquadBlackboard::is_angle_recently_punished(
    Vec3 pos_g,
    f32 look_yaw_deg,
    f32 now_s,
    f32 radius,
    f32 angle_tol_deg,
    i32* out_punish_count
) const noexcept {
    i32 best_count = 0;
    bool punished = false;
    for (const auto& e : death_memories_) {
        if (!e.active || now_s >= e.expire_time_s) continue;
        if (dist3d(pos_g, e.death_pos_g) > radius) continue;
        if (std::abs(wrap_angle_deg(look_yaw_deg - e.fatal_yaw_deg)) <= angle_tol_deg) {
            punished = true;
            best_count = std::max(best_count, e.punish_count);
        }
    }
    if (out_punish_count != nullptr) {
        *out_punish_count = best_count;
    }
    return punished;
}

bool SquadBlackboard::is_node_recently_punished(
    i32 node_id,
    f32 now_s,
    i32* out_punish_count
) const noexcept {
    if (node_id < 0) {
        if (out_punish_count != nullptr) *out_punish_count = 0;
        return false;
    }
    i32 best_count = 0;
    bool punished = false;
    for (const auto& e : death_memories_) {
        if (!e.active || now_s >= e.expire_time_s) continue;
        if (e.fatal_node == node_id) {
            punished = true;
            best_count = std::max(best_count, e.punish_count);
        }
    }
    if (out_punish_count != nullptr) {
        *out_punish_count = best_count;
    }
    return punished;
}

std::size_t SquadBlackboard::active_death_memory_count(f32 now_s) const noexcept {
    std::size_t n = 0;
    for (const auto& e : death_memories_) {
        if (e.active && now_s < e.expire_time_s) {
            ++n;
        }
    }
    return n;
}

void SquadBlackboard::update_engage1_shadow(
    i32 engage1_bot_id,
    i32 target_entity_id,
    Vec3 pos_g,
    Vec3 forward_xy,
    Vec3 threat_pos_g,
    f32 now_s
) noexcept {
    const f32 flen = std::sqrt(forward_xy.x * forward_xy.x + forward_xy.y * forward_xy.y);
    const Vec3 norm_fwd = (flen > 1e-4f)
        ? Vec3{forward_xy.x / flen, forward_xy.y / flen, 0.0f}
        : Vec3{1.0f, 0.0f, 0.0f};

    const bool same_engage1 = trade_shadow_.active && (trade_shadow_.engage1_bot_id == engage1_bot_id);
    if (!same_engage1) {
        trade_shadow_ = {};
        trade_shadow_.engage1_last_damage_s = -100.0f;
    }
    trade_shadow_.engage1_bot_id = engage1_bot_id;
    trade_shadow_.target_entity_id = target_entity_id;
    trade_shadow_.engage1_pos_g = pos_g;
    trade_shadow_.engage1_forward_xy = norm_fwd;
    trade_shadow_.threat_pos_g = threat_pos_g;
    trade_shadow_.engage1_dead = false;
    trade_shadow_.expire_time_s = now_s + 4.0f;
    trade_shadow_.active = true;
}

void SquadBlackboard::report_engage1_damaged(
    i32 engage1_bot_id,
    i32 attacker_id,
    Vec3 pos_g,
    Vec3 threat_pos_g,
    f32 now_s
) noexcept {
    if (!trade_shadow_.active && engage1_bot_id < 0) return;
    if (!trade_shadow_.active || trade_shadow_.engage1_bot_id == engage1_bot_id) {
        trade_shadow_.active = true;
        trade_shadow_.engage1_bot_id = engage1_bot_id;
        if (attacker_id >= 0) {
            trade_shadow_.target_entity_id = attacker_id;
        }
        trade_shadow_.engage1_pos_g = pos_g;
        trade_shadow_.threat_pos_g = threat_pos_g;
        trade_shadow_.engage1_last_damage_s = now_s;
        trade_shadow_.swing_triggered = true;
        trade_shadow_.expire_time_s = std::max(trade_shadow_.expire_time_s, now_s + kTradeWindowS);
    }
}

bool SquadBlackboard::compute_trade_shadow_goal(
    i32 trade_bot_id,
    Vec3 bot_pos_g,
    f32 now_s,
    Vec3& out_goal_g,
    bool& out_swing_now,
    Vec3& out_swing_target_g
) const noexcept {
    if (!trade_shadow_.active || now_s >= trade_shadow_.expire_time_s) {
        return false;
    }
    if (trade_bot_id == trade_shadow_.engage1_bot_id) {
        return false;
    }
    if (dist3d(bot_pos_g, trade_shadow_.engage1_pos_g) > kTradeMaxDist * 1.35f) {
        return false;
    }

    const bool recently_damaged = (now_s - trade_shadow_.engage1_last_damage_s) <= kTradeWindowS;
    out_swing_now = trade_shadow_.engage1_dead || trade_shadow_.swing_triggered || recently_damaged;
    out_swing_target_g = trade_shadow_.threat_pos_g;

    if (out_swing_now) {
        // Swing past Engage1 toward the threat angle to immediately double-peek / trade.
        const Vec3 side{-trade_shadow_.engage1_forward_xy.y, trade_shadow_.engage1_forward_xy.x, 0.0f};
        out_goal_g = {
            trade_shadow_.engage1_pos_g.x + trade_shadow_.engage1_forward_xy.x * 48.0f + side.x * 42.0f,
            trade_shadow_.engage1_pos_g.y + trade_shadow_.engage1_forward_xy.y * 48.0f + side.y * 42.0f,
            trade_shadow_.engage1_pos_g.z
        };
        return true;
    }

    // Hold shadow position 1.5-2.5m (~80u) behind Engage1 with a slight lateral stagger.
    constexpr f32 kShadowDist = (kTradeShadowOffsetMinU + kTradeShadowOffsetMaxU) * 0.5f; // 80u (~2.0m)
    const Vec3 side{-trade_shadow_.engage1_forward_xy.y, trade_shadow_.engage1_forward_xy.x, 0.0f};
    out_goal_g = {
        trade_shadow_.engage1_pos_g.x - trade_shadow_.engage1_forward_xy.x * kShadowDist + side.x * 26.0f,
        trade_shadow_.engage1_pos_g.y - trade_shadow_.engage1_forward_xy.y * kShadowDist + side.y * 26.0f,
        trade_shadow_.engage1_pos_g.z
    };
    return true;
}

bool SquadBlackboard::request_bark(
    BarkEvent evt,
    i32 speaker_id,
    i32 target_id,
    f32 now_s,
    f32 cooldown_s
) noexcept {
    if (evt == BarkEvent::None) return false;
    const std::size_t evt_idx = static_cast<std::size_t>(evt);
    if (evt_idx >= last_bark_by_event_.size()) return false;
    if ((now_s - last_bark_by_event_[evt_idx]) < cooldown_s) {
        return false;
    }
    if ((now_s - last_bark_.timestamp_s) < 0.75f && evt != BarkEvent::BountyTarget) {
        return false; // Global anti-overlap chatter window
    }
    last_bark_by_event_[evt_idx] = now_s;
    last_bark_.event = evt;
    last_bark_.speaker_id = speaker_id;
    last_bark_.target_id = target_id;
    last_bark_.timestamp_s = now_s;
    return true;
}

bool SquadBlackboard::update_dm_bounty_coalition(
    std::span<const BotTargetView> players,
    f32 now_s,
    const BountyCoalitionConfig& cfg
) noexcept {
    if (players.size() < 2) {
        bounty_.active = false;
        bounty_.target_entity_id = -1;
        return false;
    }

    const BotTargetView* leader = nullptr;
    i32 second_frags = -99999;

    for (const auto& p : players) {
        if (leader == nullptr || p.frags > leader->frags) {
            if (leader != nullptr) {
                second_frags = std::max(second_frags, leader->frags);
            }
            leader = &p;
        } else {
            second_frags = std::max(second_frags, p.frags);
        }
    }

    if (leader == nullptr) {
        bounty_.active = false;
        bounty_.target_entity_id = -1;
        return false;
    }

    const i32 lead = leader->frags - second_frags;
    const bool meets_trigger = (leader->frags >= cfg.min_frags) &&
                               (lead >= cfg.trigger_lead || leader->kill_streak >= cfg.trigger_streak);

    if (!bounty_.active) {
        if (meets_trigger) {
            bounty_.active = true;
            bounty_.target_entity_id = leader->entity_id;
            bounty_.target_frags = leader->frags;
            bounty_.target_lead = lead;
            bounty_.target_streak = leader->kill_streak;
            bounty_.activated_at_s = now_s;
            return true;
        }
        return false;
    }

    // Already active: check if the bounty target was dethroned or neutralized.
    if (leader->entity_id != bounty_.target_entity_id ||
        (lead <= cfg.clear_lead && leader->kill_streak < cfg.trigger_streak)) {
        bounty_.active = false;
        bounty_.target_entity_id = -1;
        bounty_.target_frags = 0;
        bounty_.target_lead = 0;
        bounty_.target_streak = 0;
        return false;
    }

    bounty_.target_frags = leader->frags;
    bounty_.target_lead = lead;
    bounty_.target_streak = leader->kill_streak;
    return false;
}

void SquadBlackboard::report_cleared_sector(i32 scout_id, Vec3 pos_g, f32 now_s) noexcept {
    ClearedSectorRecord* slot = nullptr;
    ClearedSectorRecord* oldest = &cleared_sectors_[0];
    for (auto& rec : cleared_sectors_) {
        if (rec.active && dist3d(rec.pos_g, pos_g) <= 220.0f) {
            slot = &rec;
            break;
        }
        if (!rec.active && slot == nullptr) {
            slot = &rec;
        }
        if (rec.cleared_time_s < oldest->cleared_time_s) {
            oldest = &rec;
        }
    }
    if (slot == nullptr) {
        slot = oldest;
    }
    slot->pos_g = pos_g;
    slot->cleared_time_s = now_s;
    slot->scout_id = scout_id;
    slot->active = true;
}

bool SquadBlackboard::is_sector_recently_cleared(
    Vec3 pos_g,
    f32 now_s,
    f32 radius,
    f32 max_age_s
) const noexcept {
    for (const auto& rec : cleared_sectors_) {
        if (!rec.active) continue;
        if ((now_s - rec.cleared_time_s) > max_age_s) continue;
        if (dist3d(rec.pos_g, pos_g) <= radius) {
            return true;
        }
    }
    return false;
}

std::size_t SquadBlackboard::collect_cleared_sectors(
    f32 now_s,
    std::span<ClearedSectorRecord> out_sectors,
    f32 max_age_s
) const noexcept {
    std::size_t count = 0;
    for (const auto& rec : cleared_sectors_) {
        if (count >= out_sectors.size()) break;
        if (!rec.active || (now_s - rec.cleared_time_s) > max_age_s) continue;
        out_sectors[count++] = rec;
    }
    return count;
}

void SquadBlackboard::tick_prune(f32 now_s) noexcept {
    for (auto& rec : threats_) {
        if (rec.active && (now_s - rec.report_time_s) > 8.0f) {
            rec.active = false;
        }
    }
    for (auto& s : slots_) {
        if (s.slot != TacticalSlot::None && now_s >= s.expire_time_s) {
            s.slot = TacticalSlot::None;
            s.bot_id = -1;
        }
    }
    for (auto& cs : cleared_sectors_) {
        if (cs.active && (now_s - cs.cleared_time_s) > 12.0f) {
            cs.active = false;
        }
    }
    for (auto& dm : death_memories_) {
        if (dm.active && now_s >= dm.expire_time_s) {
            dm.active = false;
        }
    }
    if (trade_.active && now_s >= trade_.expire_time_s) {
        trade_.active = false;
    }
    if (trade_shadow_.active && now_s >= trade_shadow_.expire_time_s) {
        trade_shadow_.active = false;
    }
}

} // namespace gsr::ai
