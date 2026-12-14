#include "gsr/ai/squad_blackboard.hpp"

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

} // namespace

void SquadBlackboard::reset() noexcept {
    threats_ = {};
    slots_ = {};
    trade_ = {};
    last_bark_ = {};
    last_bark_by_event_.fill(-100.0f);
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

    const bool same_target = slot->active && (slot->target_entity_id == target_entity_id);
    const bool moved_significantly = same_target && (dist3d(slot->pos_g, pos_g) > 64.0f);

    if (!same_target || moved_significantly) {
        slot->stationary_since_s = now_s;
    }
    slot->target_entity_id = target_entity_id;
    slot->pos_g = pos_g;
    slot->vel_g = vel_g;
    slot->report_time_s = now_s;
    // Preserve earlier available_time_s if already delivered so fresh updates don't re-hide a known enemy.
    if (!same_target || now_s < slot->available_time_s) {
        slot->available_time_s = now_s + clamped_delay;
    }
    slot->reporter_id = reporter_id;
    slot->active = true;
}

std::size_t SquadBlackboard::collect_deliverable_threats(
    f32 now_s,
    std::span<SquadThreatRecord> out_threats
) const noexcept {
    std::size_t count = 0;
    for (const auto& rec : threats_) {
        if (!rec.active) continue;
        if (now_s < rec.available_time_s) continue; // Realistic comms delay not elapsed yet
        if ((now_s - rec.report_time_s) > 8.0f) continue;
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
    if (trade_.active && now_s >= trade_.expire_time_s) {
        trade_.active = false;
    }
}

} // namespace gsr::ai
