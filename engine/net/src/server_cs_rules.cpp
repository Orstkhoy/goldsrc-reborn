#include "server_internal.hpp"

namespace gsr::net {

using namespace server_detail;

void NetServer::init_cs_round_director() {
    cs_mode_active_ = config_.cs_round_mode || iequals(config_.game_dir, "cstrike");
    if (!cs_mode_active_) {
        cs_round_ = CsRoundNetState{};
        return;
    }
    if (config_.game_mode == GameMode::Deathmatch) {
        config_.game_mode = GameMode::TeamDeathmatch;
        match_state_.game_mode = GameMode::TeamDeathmatch;
    }
    t_loss_streak_ = 0;
    ct_loss_streak_ = 0;
    cs_round_ = CsRoundNetState{};
    cs_round_.phase = CsNetRoundPhase::Freeze;
    cs_round_.phase_timer_s = std::max(0.0f, config_.cs_freezetime_s);
    buy_timer_remaining_s_ = std::max(15.0f, config_.cs_buytime_s);
    planted_by_slot_ = 255;
}

bool NetServer::is_client_in_buy_zone(const ClientSlot& cl) const noexcept {
    if (cl.dead || cl.spectating) return false;
    const Vec3 pg = cl.move.origin_goldsrc();
    bool has_team_spawn = false;
    for (const auto& sp : spawn_points_) {
        if (sp.team != TeamId::None && sp.team != cl.team) continue;
        has_team_spawn = true;
        const Vec3 sg = physics::BspCollisionWorld::yup_to_goldsrc(sp.eye_yup);
        const f32 dx = pg.x - sg.x;
        const f32 dy = pg.y - sg.y;
        const f32 dz = pg.z - sg.z;
        if ((dx * dx + dy * dy + dz * dz) <= (320.0f * 320.0f)) {
            return true;
        }
    }
    if (!has_team_spawn) {
        const Vec3 sg = physics::BspCollisionWorld::yup_to_goldsrc(config_.spawn_eye_yup);
        const f32 dx = pg.x - sg.x;
        const f32 dy = pg.y - sg.y;
        return (dx * dx + dy * dy) <= (384.0f * 384.0f);
    }
    return false;
}

void NetServer::send_loadout_sync(ClientSlot& cl) {
    if (!cl.active) return;

    BitWriter w(192);
    w.write_u8(static_cast<u8>(MsgType::LoadoutSync));
    const u16 money = cs_mode_active_
        ? static_cast<u16>(std::clamp(cl.cs_weapons.money(), 0, 16000))
        : 0u;
    const u8 armor_u8 = static_cast<u8>(std::clamp(std::ceil(cl.armor), 0.0f, 255.0f));
    u8 eq = 0u;
    if (cl.has_helmet) eq |= kEquipHelmet;
    if (cl.has_defuser) eq |= kEquipDefuser;
    if (cl.has_c4) eq |= kEquipHasC4;
    if (!cs_mode_active_ || (buy_timer_remaining_s_ > 0.0f && is_client_in_buy_zone(cl))) {
        eq |= kEquipInBuyZone;
    }
    w.write_u16(money);
    w.write_u8(armor_u8);
    w.write_u8(eq);
    w.write_u8(cl.active_net_wid);

    std::vector<NetOwnedWeaponSlot> owned;
    if (cs_mode_active_ && cl.cs_weapons.is_active()) {
        const auto& cat = cl.cs_weapons.catalog();
        for (u32 idx = 0; idx < static_cast<u32>(cat.size()); ++idx) {
            const auto* sl = cl.cs_weapons.slot_state(idx);
            if (!sl || !sl->owned || (cat[idx].is_grenade && sl->reserve <= 0)) continue;
            NetOwnedWeaponSlot ns{};
            ns.net_weapon_id = net_weapon_id_from_classname(cat[idx].classname, true);
            ns.clip = static_cast<i16>(sl->clip);
            ns.reserve = static_cast<i16>(sl->reserve);
            ns.alt_flags = (sl->silenced ? 1u : 0u) | (sl->burst_mode ? 2u : 0u);
            owned.push_back(ns);
        }
    } else {
        for (u8 wid = 0; wid < static_cast<u8>(world::WeaponId::Count); ++wid) {
            const auto& sl = cl.weapons.slot(static_cast<world::WeaponId>(wid));
            if (!sl.owned) continue;
            NetOwnedWeaponSlot ns{};
            ns.net_weapon_id = wid;
            ns.clip = static_cast<i16>(sl.clip);
            ns.reserve = static_cast<i16>(sl.reserve);
            ns.alt_flags = 0u;
            owned.push_back(ns);
        }
    }

    const u8 cnt = static_cast<u8>(std::min<std::size_t>(owned.size(), 32u));
    w.write_u8(cnt);
    for (u8 i = 0; i < cnt; ++i) {
        w.write_u8(owned[i].net_weapon_id);
        w.write_i16(owned[i].clip);
        w.write_i16(owned[i].reserve);
        w.write_u8(owned[i].alt_flags);
    }
    cl.channel.queue_reliable(w.span());
    cl.loadout_dirty = false;
}

void NetServer::send_cs_round_state_to(ClientSlot& cl) {
    if (!cl.active) return;
    BitWriter w(48);
    w.write_u8(static_cast<u8>(MsgType::CsRoundState));
    w.write_u8(static_cast<u8>(cs_round_.phase));
    w.write_f32(cs_round_.phase_timer_s);
    w.write_u16(cs_round_.t_wins);
    w.write_u16(cs_round_.ct_wins);
    w.write_u8(cs_round_.bomb_planted ? 1u : 0u);
    w.write_f32(cs_round_.bomb_timer_s);
    w.write_u8(cs_round_.winner_team);
    w.write_vec3_coord(cs_round_.bomb_pos_goldsrc);
    cl.channel.queue_reliable(w.span());
}

void NetServer::broadcast_cs_round_state() {
    if (!cs_mode_active_) return;
    for (auto& cl : clients_) {
        if (cl.active) {
            send_cs_round_state_to(cl);
        }
    }
}

void NetServer::start_new_cs_round(bool full_reset) {
    if (!cs_mode_active_) return;

    active_projectiles_.clear();
    if (full_reset) {
        cs_round_.t_wins = 0;
        cs_round_.ct_wins = 0;
        t_loss_streak_ = 0;
        ct_loss_streak_ = 0;
    }

    cs_round_.phase = (config_.cs_freezetime_s > 0.01f) ? CsNetRoundPhase::Freeze : CsNetRoundPhase::Live;
    cs_round_.phase_timer_s = (cs_round_.phase == CsNetRoundPhase::Freeze)
        ? config_.cs_freezetime_s
        : std::max(15.0f, config_.cs_roundtime_s);
    cs_round_.bomb_planted = false;
    cs_round_.bomb_timer_s = 0.0f;
    cs_round_.winner_team = 0u;
    cs_round_.bomb_pos_goldsrc = {};
    buy_timer_remaining_s_ = std::max(15.0f, config_.cs_buytime_s) +
                             ((cs_round_.phase == CsNetRoundPhase::Freeze) ? config_.cs_freezetime_s : 0.0f);
    planted_by_slot_ = 255;

    std::vector<u8> t_slots;
    for (auto& cl : clients_) {
        if (!cl.active) continue;
        cl.has_c4 = false;
        cl.c4_action_progress_s = 0.0f;
        if (cl.spectating || cl.team == TeamId::Spectator) continue;

        const bool survived_prev = !full_reset && !cl.dead;
        if (full_reset) {
            const u8 cs_team = (cl.team == TeamId::Blue) ? 2u : 1u;
            if (!cl.cs_weapons.is_active()) {
                cl.cs_weapons.configure(world::ModProfile::CounterStrike, world::build_cstrike_weapon_catalog());
            }
            cl.cs_weapons.reset_loadout(cs_team);
            cl.cs_weapons.set_money(std::clamp(config_.cs_startmoney, 800, 16000));
            cl.armor = 0.0f;
            cl.has_helmet = false;
            cl.has_defuser = false;
        }
        spawn_player(cl, survived_prev);
        if (cl.team == TeamId::Red) {
            t_slots.push_back(cl.slot_index);
        }
    }

    // Assign C4 to a Terrorist player when bombsites exist on the map (or de_* map name)
    const bool is_de_map = !bombsite_centers_g_.empty() ||
                           (config_.map_name.size() >= 3u && iequals(std::string_view(config_.map_name).substr(0, 3), "de_"));
    if (is_de_map && !t_slots.empty()) {
        const u8 carrier = t_slots[(cs_round_.t_wins + cs_round_.ct_wins) % t_slots.size()];
        clients_[carrier].has_c4 = true;
        (void)clients_[carrier].cs_weapons.give_weapon("weapon_c4", false);
        clients_[carrier].loadout_dirty = true;
    }

    for (auto& cl : clients_) {
        if (cl.active) {
            send_loadout_sync(cl);
        }
    }
    broadcast_cs_round_state();
}

void NetServer::report_bomb_planted(Vec3 pos_goldsrc) {
    if (!cs_mode_active_ || cs_round_.phase != CsNetRoundPhase::Live || cs_round_.bomb_planted) return;
    cs_round_.bomb_planted = true;
    cs_round_.bomb_timer_s = std::max(10.0f, config_.cs_c4timer_s) + 2.0f; // The host says when it explodes
    cs_round_.bomb_pos_goldsrc = pos_goldsrc;
    planted_by_slot_ = 255;
    broadcast_cs_round_state();
    broadcast_chat(255u, "SERVER", "The bomb has been planted!");
}

void NetServer::report_bomb_exploded() {
    if (cs_mode_active_ && cs_round_.phase == CsNetRoundPhase::Live && cs_round_.bomb_planted) cs_round_.bomb_timer_s = 0.0f;
}

void NetServer::report_round_won(u8 winner_team, std::string_view reason) {
    if (cs_mode_active_ && cs_round_.phase == CsNetRoundPhase::Live) end_cs_round(winner_team, reason);
}

void NetServer::end_cs_round(u8 winner_team, std::string_view reason) {
    if (!cs_mode_active_ || cs_round_.phase == CsNetRoundPhase::RoundEnd) return;

    cs_round_.phase = CsNetRoundPhase::RoundEnd;
    cs_round_.phase_timer_s = 5.0f;
    cs_round_.winner_team = winner_team;

    int t_bonus = 1400;
    int ct_bonus = 1400;
    if (winner_team == 1u) {
        ++cs_round_.t_wins;
        match_state_.red_score = static_cast<i16>(cs_round_.t_wins);
        t_bonus = cs_round_.bomb_planted ? 3500 : 3250;
        t_loss_streak_ = 0;
        ct_loss_streak_ = static_cast<u8>(std::min<int>(ct_loss_streak_ + 1, 4));
        ct_bonus = 1400 + static_cast<int>(ct_loss_streak_) * 500;
    } else if (winner_team == 2u) {
        ++cs_round_.ct_wins;
        match_state_.blue_score = static_cast<i16>(cs_round_.ct_wins);
        ct_bonus = 3250;
        ct_loss_streak_ = 0;
        t_loss_streak_ = static_cast<u8>(std::min<int>(t_loss_streak_ + 1, 4));
        t_bonus = 1400 + static_cast<int>(t_loss_streak_) * 500 + (cs_round_.bomb_planted ? 800 : 0);
    }

    for (auto& cl : clients_) {
        if (!cl.active || cl.spectating) continue;
        if (cl.team == TeamId::Red) {
            cl.cs_weapons.add_money(t_bonus);
            send_loadout_sync(cl);
        } else if (cl.team == TeamId::Blue) {
            cl.cs_weapons.add_money(ct_bonus);
            send_loadout_sync(cl);
        }
    }

    broadcast_cs_round_state();
    broadcast_match_state();
    if (!reason.empty()) {
        broadcast_chat(255u, "SERVER", reason);
    }
}

void NetServer::handle_buy_request(ClientSlot& cl, BuyActionKind kind, std::string_view classname) {
    if (!cs_mode_active_ || cl.dead || cl.spectating) return;

    if (kind == BuyActionKind::DropActive) {
        if (cl.cs_weapons.drop_active()) {
            if (const auto* ad = cl.cs_weapons.active_def()) {
                cl.active_net_wid = net_weapon_id_from_classname(ad->classname, true);
            }
            send_loadout_sync(cl);
        }
        return;
    }

    if (buy_timer_remaining_s_ <= 0.0f) {
        return;
    }
    if (!is_client_in_buy_zone(cl)) {
        return;
    }

    const u8 cs_team = (cl.team == TeamId::Blue) ? 2u : 1u;
    bool changed = false;

    switch (kind) {
        case BuyActionKind::WeaponByClassname: {
            if (cl.cs_weapons.buy_weapon(classname, cs_team)) {
                if (const auto* ad = cl.cs_weapons.active_def()) {
                    cl.active_net_wid = net_weapon_id_from_classname(ad->classname, true);
                }
                changed = true;
            }
            break;
        }
        case BuyActionKind::PrimaryAmmo: {
            if (cl.cs_weapons.money() >= 60 && cl.cs_weapons.refill_slot_ammo(1u)) {
                cl.cs_weapons.add_money(-60);
                changed = true;
            }
            break;
        }
        case BuyActionKind::SecondaryAmmo: {
            if (cl.cs_weapons.money() >= 25 && cl.cs_weapons.refill_slot_ammo(2u)) {
                cl.cs_weapons.add_money(-25);
                changed = true;
            }
            break;
        }
        case BuyActionKind::Kevlar: {
            if (cl.armor < 100.0f && cl.cs_weapons.money() >= 650) {
                cl.cs_weapons.add_money(-650);
                cl.armor = 100.0f;
                changed = true;
            }
            break;
        }
        case BuyActionKind::AssaultSuit: {
            const int cost = (cl.armor >= 100.0f && !cl.has_helmet) ? 350 : 1000;
            if ((!cl.has_helmet || cl.armor < 100.0f) && cl.cs_weapons.money() >= cost) {
                cl.cs_weapons.add_money(-cost);
                cl.armor = 100.0f;
                cl.has_helmet = true;
                changed = true;
            }
            break;
        }
        case BuyActionKind::DefuseKit: {
            if (cl.team == TeamId::Blue && !cl.has_defuser && cl.cs_weapons.money() >= 200) {
                cl.cs_weapons.add_money(-200);
                cl.has_defuser = true;
                changed = true;
            }
            break;
        }
        case BuyActionKind::DropActive:
            break;
    }

    if (changed) {
        send_loadout_sync(cl);
    }
}

void NetServer::step_cs_round_director(const physics::BspCollisionWorld& /*collision*/, f32 dt, f64 /*now_seconds*/) {
    if (!cs_mode_active_ || match_state_.intermission) return;

    if (buy_timer_remaining_s_ > 0.0f) {
        buy_timer_remaining_s_ = std::max(0.0f, buy_timer_remaining_s_ - dt);
    }

    if (cs_round_.phase == CsNetRoundPhase::Freeze) {
        cs_round_.phase_timer_s -= dt;
        if (cs_round_.phase_timer_s <= 0.0f) {
            cs_round_.phase = CsNetRoundPhase::Live;
            cs_round_.phase_timer_s = std::max(15.0f, config_.cs_roundtime_s);
            broadcast_cs_round_state();
        }
        return;
    }

    if (cs_round_.phase == CsNetRoundPhase::RoundEnd) {
        cs_round_.phase_timer_s -= dt;
        if (cs_round_.phase_timer_s <= 0.0f) {
            start_new_cs_round(false);
        }
        return;
    }

    // Live round phase: C4 plant, defuse, countdown & team elimination check
    u32 t_total = 0, t_alive = 0;
    u32 ct_total = 0, ct_alive = 0;
    for (auto& cl : clients_) {
        if (!cl.active || cl.spectating) continue;
        if (cl.team == TeamId::Red) {
            ++t_total;
            if (!cl.dead) ++t_alive;
        } else if (cl.team == TeamId::Blue) {
            ++ct_total;
            if (!cl.dead) ++ct_alive;
        }
    }
    for (const auto& bs : bot_states_) {
        if (!bs.active) continue;
        const bool alive = (bs.flags & kStateAlive) != 0u;
        if (bs.team == TeamId::Red) {
            ++t_total;
            if (alive) ++t_alive;
        } else if (bs.team == TeamId::Blue) {
            ++ct_total;
            if (alive) ++ct_alive;
        }
    }

    // Handle C4 planting by Terrorist holding Fire with C4 near a bombsite
    if (!cs_round_.bomb_planted) {
        for (auto& cl : clients_) {
            if (!cl.active || cl.dead || cl.spectating || !cl.has_c4 || cl.team != TeamId::Red) continue;
            const bool holding_plant = (cl.active_net_wid == 43u) && ((cl.last_buttons & kBtnFire) != 0u) && cl.move.is_on_ground();
            bool near_site = bombsite_centers_g_.empty();
            const Vec3 pg = cl.move.origin_goldsrc();
            for (const auto& site : bombsite_centers_g_) {
                const f32 dx = pg.x - site.x;
                const f32 dy = pg.y - site.y;
                const f32 dz = pg.z - site.z;
                if ((dx * dx + dy * dy + dz * dz) <= (220.0f * 220.0f)) {
                    near_site = true;
                    break;
                }
            }
            if (holding_plant && near_site) {
                cl.c4_action_progress_s += dt;
                if (cl.c4_action_progress_s >= 3.0f) {
                    cs_round_.bomb_planted = true;
                    cs_round_.bomb_timer_s = std::max(10.0f, config_.cs_c4timer_s);
                    cs_round_.bomb_pos_goldsrc = pg;
                    planted_by_slot_ = cl.slot_index;
                    cl.has_c4 = false;
                    cl.c4_action_progress_s = 0.0f;
                    (void)cl.cs_weapons.remove_weapon("weapon_c4");
                    if (const auto* ad = cl.cs_weapons.active_def()) {
                        cl.active_net_wid = net_weapon_id_from_classname(ad->classname, true);
                    }
                    send_loadout_sync(cl);
                    broadcast_cs_round_state();
                    broadcast_chat(255u, "SERVER", "The bomb has been planted!");
                    break;
                }
            } else {
                cl.c4_action_progress_s = 0.0f;
            }
        }
    } else {
        // C4 is planted: check CT defuse (+use within 96 units) and countdown
        for (auto& cl : clients_) {
            if (!cl.active || cl.dead || cl.spectating || cl.team != TeamId::Blue) continue;
            const Vec3 pg = cl.move.origin_goldsrc();
            const f32 dx = pg.x - cs_round_.bomb_pos_goldsrc.x;
            const f32 dy = pg.y - cs_round_.bomb_pos_goldsrc.y;
            const f32 dz = pg.z - cs_round_.bomb_pos_goldsrc.z;
            if (((cl.last_buttons & kBtnUse) != 0u) && (dx * dx + dy * dy + dz * dz) <= (96.0f * 96.0f)) {
                cl.c4_action_progress_s += dt;
                const f32 needed = cl.has_defuser ? 5.0f : 10.0f;
                if (cl.c4_action_progress_s >= needed) {
                    cl.c4_action_progress_s = 0.0f;
                    cl.frags = static_cast<i16>(cl.frags + 3);
                    end_cs_round(2u, "The bomb has been defused! Counter-Terrorists win!");
                    return;
                }
            } else {
                cl.c4_action_progress_s = 0.0f;
            }
        }

        cs_round_.bomb_timer_s -= dt;
        if (cs_round_.bomb_timer_s <= 0.0f) {
            // C4 explosion splash damage (500 dmg within 1000u)
            for (auto& cl : clients_) {
                if (!cl.active || cl.dead || cl.spectating) continue;
                const Vec3 pg = cl.move.origin_goldsrc();
                const f32 dx = pg.x - cs_round_.bomb_pos_goldsrc.x;
                const f32 dy = pg.y - cs_round_.bomb_pos_goldsrc.y;
                const f32 dz = pg.z - cs_round_.bomb_pos_goldsrc.z;
                const f32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (dist < 1000.0f) {
                    apply_external_damage(cl.slot_index, 500.0f * (1.0f - dist / 1000.0f));
                }
            }
            if (planted_by_slot_ < clients_.size() && clients_[planted_by_slot_].active) {
                clients_[planted_by_slot_].frags = static_cast<i16>(clients_[planted_by_slot_].frags + 3);
            }
            end_cs_round(1u, "Target bombed! Terrorists win!");
            return;
        }
    }

    // Elimination win checks (only when both teams have at least 1 participant!)
    if (t_total > 0u && ct_total > 0u) {
        if (ct_alive == 0u) {
            end_cs_round(1u, "Terrorists win!");
            return;
        }
        if (t_alive == 0u && !cs_round_.bomb_planted) {
            end_cs_round(2u, "Counter-Terrorists win!");
            return;
        }
    }

    if (!cs_round_.bomb_planted) {
        cs_round_.phase_timer_s -= dt;
        if (cs_round_.phase_timer_s <= 0.0f) {
            end_cs_round(2u, "Target saved! Counter-Terrorists win!");
            return;
        }
    }
}

} // namespace gsr::net
