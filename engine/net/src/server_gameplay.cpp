#include "server_internal.hpp"
namespace gsr::net {
using namespace server_detail;

NetServer::PosSample NetServer::lerp_history_ring(
    const std::vector<NetServer::PosSample>& ring,
    NetServer::PosSample fallback,
    f64 query_time
) noexcept {
    // Collect valid samples sorted chronologically
    std::array<NetServer::PosSample, 64> valid{};
    std::size_t n = 0;
    for (const auto& s : ring) {
        if (s.time > 0.0 && n < valid.size()) {
            valid[n++] = s;
        }
    }
    if (n == 0u) {
        return fallback;
    }
    std::sort(valid.begin(), valid.begin() + static_cast<std::ptrdiff_t>(n),
              [](const NetServer::PosSample& a, const NetServer::PosSample& b) {
                  return a.time < b.time;
              });

    if (query_time <= valid[0].time) {
        return valid[0];
    }
    if (query_time >= valid[n - 1u].time) {
        return valid[n - 1u];
    }

    for (std::size_t i = 0; i + 1u < n; ++i) {
        const auto& s0 = valid[i];
        const auto& s1 = valid[i + 1u];
        if (s0.time <= query_time && query_time <= s1.time) {
            const f64 span = s1.time - s0.time;
            const f32 dx = s1.origin_goldsrc.x - s0.origin_goldsrc.x;
            const f32 dy = s1.origin_goldsrc.y - s0.origin_goldsrc.y;
            const f32 dz = s1.origin_goldsrc.z - s0.origin_goldsrc.z;
            // Do not lerp across teleport/respawn jumps (> 256u)
            if (span <= 1e-5 || (dx * dx + dy * dy + dz * dz) > (256.0f * 256.0f)) {
                return ((query_time - s0.time) < (s1.time - query_time)) ? s0 : s1;
            }
            const f32 alpha = static_cast<f32>(std::clamp((query_time - s0.time) / span, 0.0, 1.0));
            NetServer::PosSample out{};
            out.time = query_time;
            out.origin_goldsrc = {
                s0.origin_goldsrc.x + dx * alpha,
                s0.origin_goldsrc.y + dy * alpha,
                s0.origin_goldsrc.z + dz * alpha
            };
            out.yaw = lerp_angle_rad(s0.yaw, s1.yaw, alpha);
            out.crouching = (alpha < 0.5f) ? s0.crouching : s1.crouching;
            return out;
        }
    }
    return valid[n - 1u];
}

NetServer::PosSample NetServer::sample_lag_comp_origin(const ClientSlot& target, f64 query_time) const noexcept {
    const PosSample fallback{query_time, target.move.origin_goldsrc(), target.yaw, target.move.is_crouching()};
    return lerp_history_ring(target.history, fallback, query_time);
}

NetServer::PosSample NetServer::sample_bot_lag_comp_origin(
    std::size_t bot_idx,
    const PlayerNetState& fallback_state,
    f64 query_time
) const noexcept {
    const PosSample fallback{
        query_time,
        fallback_state.origin_goldsrc,
        fallback_state.yaw,
        (fallback_state.flags & kStateCrouch) != 0u
    };
    if (bot_idx >= kMaxBotHistorySlots) {
        return fallback;
    }
    return lerp_history_ring(bot_history_[bot_idx], fallback, query_time);
}

void NetServer::send_hit_confirm(ClientSlot& shooter, u8 victim_slot, u8 damage, bool killed, bool headshot) {
    BitWriter hc(12);
    hc.write_u8(static_cast<u8>(MsgType::HitConfirm));
    hc.write_u8(victim_slot);
    hc.write_u8(damage);
    u8 flags = 0u;
    if (killed) flags |= 1u;
    if (headshot) flags |= 2u;
    hc.write_u8(flags);
    shooter.channel.queue_reliable(hc.span());
}

void NetServer::apply_damage(
    ClientSlot& shooter,
    ClientSlot& victim,
    f32 raw_damage,
    u8 net_weapon_id,
    bool headshot,
    i32 hitgroup,
    f32 armor_penetration,
    u32& out_total_damage,
    bool& out_killed
) {
    if (raw_damage <= 0.0f || victim.dead || victim.spectating || hitgroup == kNetHitGroupShield) return;

    const bool self_hit = (shooter.slot_index == victim.slot_index);
    if (config_.game_mode == GameMode::Coop && !self_hit) {
        return;
    }
    const bool same_team = !self_hit &&
                           (config_.game_mode == GameMode::TeamDeathmatch || cs_mode_active_) &&
                           shooter.team != TeamId::None &&
                           shooter.team == victim.team;
    if (same_team && !config_.friendly_fire) {
        return;
    }

    f32 scaled = raw_damage * hitgroup_damage_multiplier(hitgroup, cs_mode_active_);
    f32 hp_loss = scaled;

    // GoldSrc / CS 1.6 armor rule (#99): legs are unarmored, and CS headshots require a helmet!
    const bool leg_hit = (hitgroup == kNetHitGroupLeftLeg || hitgroup == kNetHitGroupRightLeg);
    const bool helmet_ok = !cs_mode_active_ || !headshot || victim.has_helmet;
    if (victim.armor > 0.0f && !leg_hit && helmet_ok) {
        if (cs_mode_active_) {
            const f32 pen = std::clamp(armor_penetration, 0.45f, 1.0f);
            const f32 desired_hp = scaled * pen;
            const f32 desired_armor = (scaled - desired_hp) * 0.5f;
            if (desired_armor <= victim.armor) {
                victim.armor -= desired_armor;
                hp_loss = desired_hp;
            } else {
                const f32 absorbed = victim.armor * 2.0f;
                victim.armor = 0.0f;
                victim.has_helmet = false;
                hp_loss = std::max(0.0f, scaled - absorbed);
            }
        } else {
            const f32 absorbed = std::min(hp_loss * 0.80f, victim.armor * 2.0f);
            victim.armor = std::max(0.0f, victim.armor - absorbed * 0.5f);
            hp_loss -= absorbed;
        }
    }

    const f32 applied = std::min(victim.health, std::max(0.0f, hp_loss));
    victim.health = std::max(0.0f, victim.health - hp_loss);
    out_total_damage += static_cast<u32>(std::ceil(applied));

    if (victim.health <= 0.0f && !victim.dead) {
        victim.dead = true;
        victim.respawn_timer = cs_mode_active_ ? 9999.0f : 3.0f;
        ++victim.deaths;
        out_killed = true;

        if (cs_mode_active_) {
            const u8 vic_team = (victim.team == TeamId::Blue) ? 2u : 1u;
            const int vic_money = victim.cs_weapons.money();
            victim.cs_weapons.reset_loadout(vic_team);
            victim.cs_weapons.set_money(vic_money);
            victim.armor = 0.0f;
            victim.has_helmet = false;
            victim.has_defuser = false;
            victim.has_c4 = false;
            victim.loadout_dirty = true;
        }

        bool score_changed = false;
        if (self_hit || same_team) {
            --shooter.frags;
            if (cs_mode_active_ && same_team) {
                shooter.cs_weapons.add_money(-3300);
                shooter.loadout_dirty = true;
            }
        } else {
            ++shooter.frags;
            if (cs_mode_active_) {
                int reward = 300;
                if (const auto* d = shooter.cs_weapons.active_def(); d && d->kill_reward > 0) {
                    reward = d->kill_reward;
                }
                shooter.cs_weapons.add_money(reward);
                shooter.loadout_dirty = true;
            } else if (config_.game_mode == GameMode::TeamDeathmatch) {
                if (shooter.team == TeamId::Red) {
                    ++match_state_.red_score;
                    score_changed = true;
                } else if (shooter.team == TeamId::Blue) {
                    ++match_state_.blue_score;
                    score_changed = true;
                }
            }
        }

        BitWriter kf(96);
        kf.write_u8(static_cast<u8>(MsgType::KillEvent));
        kf.write_u8(shooter.slot_index);
        kf.write_u8(victim.slot_index);
        kf.write_u8(net_weapon_id);
        kf.write_string(shooter.name, 32);
        kf.write_string(victim.name, 32);
        kf.write_u8(headshot ? 1u : 0u);
        send_reliable_to_all(kf.span());

        if (score_changed) {
            broadcast_match_state();
        }
    }
}

void NetServer::resolve_hitscan(
    ClientSlot& shooter,
    const physics::BspCollisionWorld& collision,
    const world::WeaponFireEvent& fire_ev,
    u8 net_weapon_id,
    f32 armor_penetration,
    f32 range_modifier,
    bool silenced,
    f64 now_seconds
) {
    const Vec3 eye_yup = shooter.move.eye_position_yup();
    const Vec3 eye_g = physics::BspCollisionWorld::yup_to_goldsrc(eye_yup);

    const f32 cp = std::cos(shooter.pitch);
    const Vec3 fwd_y{cp * std::sin(shooter.yaw), std::sin(shooter.pitch), -cp * std::cos(shooter.yaw)};
    const Vec3 right_y{std::cos(shooter.yaw), 0.0f, std::sin(shooter.yaw)};
    const Vec3 up_y{
        -std::sin(shooter.pitch) * std::sin(shooter.yaw),
        std::cos(shooter.pitch),
        std::sin(shooter.pitch) * std::cos(shooter.yaw)
    };
    const Vec3 fwd_g = physics::BspCollisionWorld::yup_to_goldsrc(fwd_y);

    if (fire_ev.detonate_satchels) {
        detonate_client_satchels(shooter);
        return;
    }

    // Broadcast gunfire event so remote clients play 3D weapon sound & muzzle/tracer FX
    BitWriter wf(48);
    wf.write_u8(static_cast<u8>(MsgType::WeaponFire));
    wf.write_u8(shooter.slot_index);
    wf.write_u8(net_weapon_id);
    wf.write_vec3_coord(eye_yup);
    auto quantize_unit_i16 = [](f32 v) -> i16 {
        const f32 c = std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f;
        return static_cast<i16>(std::lround(c * 16384.0f));
    };
    const u8 fire_flags = (fire_ev.is_alt_fire ? 1u : 0u) | (silenced ? 2u : 0u);
    wf.write_u8(fire_flags);
    wf.write_i16(quantize_unit_i16(fwd_g.x));
    wf.write_i16(quantize_unit_i16(fwd_g.y));
    wf.write_i16(quantize_unit_i16(fwd_g.z));
    wf.write_u8(static_cast<u8>(fire_ev.projectile));
    for (auto& cl : clients_) {
        if (cl.active && cl.slot_index != shooter.slot_index) {
            cl.channel.queue_unreliable(wf.span());
        }
    }

    // Spawn authoritative in-flight server projectile for rockets, grenades, bolts, satchels, hornets, tripmines, snarks
    if (fire_ev.projectile != world::ProjectileKind::Hitscan) {
        const f32 speed = (fire_ev.projectile_speed > 1.0f) ? fire_ev.projectile_speed : 900.0f;
        const f32 proj_dmg = (fire_ev.damage_per_pellet > 0.0f) ? fire_ev.damage_per_pellet : 90.0f;
        const f32 splash_r = (fire_ev.splash_radius > 0.0f) ? fire_ev.splash_radius : 180.0f;
        if (fire_ev.projectile == world::ProjectileKind::Tripmine) { // Sticks to the wall in front of the player
            const auto wall = collision.trace_hull(eye_g, math::add(eye_g, math::scale(fwd_g, 128.0f)), 0u);
            if (wall.fraction >= 1.0f || wall.all_solid) {
                (void)shooter.weapons.give_ammo(world::WeaponId::Tripmine, 1);
                return;
            }
            spawn_server_projectile(shooter, net_weapon_id, fire_ev.projectile, math::add(wall.end_pos, math::scale(wall.plane_normal, 18.5f)),
                                    math::scale(wall.plane_normal, -1.0f), 0.0f, proj_dmg, splash_r, fire_ev.fuse_seconds);
            return;
        }
        spawn_server_projectile(shooter, net_weapon_id, fire_ev.projectile, eye_g, fwd_g,
                                speed, proj_dmg, splash_r, fire_ev.fuse_seconds);
        return;
    }

    // Authentic GoldSrc/Source lag-compensation rewind: (0.5 * RTT) + client cl_interp, clamped to 250 ms
    const f64 half_rtt_s = static_cast<f64>(shooter.channel.ping_ms()) * 0.0005;
    const f64 interp_s = static_cast<f64>(std::clamp<u8>(shooter.client_interp_ms, 10u, 250u)) * 0.001;
    const f64 rewind_s = std::clamp(half_rtt_s + interp_s, 0.0, 0.25);
    const f64 query_time = std::max(0.0, now_seconds - rewind_s);

    std::array<u32, kMaxPlayers> dmg_per_victim{};
    std::array<bool, kMaxPlayers> killed_victim{};
    std::array<bool, kMaxPlayers> headshot_victim{};

    for (int p = 0; p < fire_ev.pellets; ++p) {
        const Vec2 offset = world::next_bullet_offset(shooter.spread_rng);
        const f32 sx = offset.x * fire_ev.spread;
        const f32 sy = offset.y * fire_ev.spread;
        Vec3 dir_y{
            fwd_y.x + right_y.x * sx + up_y.x * sy,
            fwd_y.y + right_y.y * sx + up_y.y * sy,
            fwd_y.z + right_y.z * sx + up_y.z * sy
        };
        const f32 len = std::sqrt(dir_y.x * dir_y.x + dir_y.y * dir_y.y + dir_y.z * dir_y.z);
        if (len > 1e-5f) dir_y = {dir_y.x / len, dir_y.y / len, dir_y.z / len};

        const Vec3 dir_g = physics::BspCollisionWorld::yup_to_goldsrc(dir_y);
        const Vec3 end_g{
            eye_g.x + dir_g.x * fire_ev.range,
            eye_g.y + dir_g.y * fire_ev.range,
            eye_g.z + dir_g.z * fire_ev.range
        };

        const auto world_tr = collision.trace_hull(eye_g, end_g, 0u);
        f32 best_t = world_tr.fraction;
        ClientSlot* victim = nullptr;
        i32 best_hitgroup = kNetHitGroupChest;

        for (u32 i = 0; i < config_.max_players; ++i) {
            auto& cand = clients_[i];
            if (!cand.active || cand.dead || cand.spectating || cand.slot_index == shooter.slot_index) continue;
            const PosSample sampled = sample_lag_comp_origin(cand, query_time);
            const bool has_shield = (cand.active_net_wid == 42u);
            f32 hit_t = 1.0f;
            i32 hg = kNetHitGroupChest;
            if (trace_player_hitgroups_goldsrc(eye_g, end_g, sampled.origin_goldsrc, sampled.yaw,
                                               sampled.crouching, has_shield, hit_t, hg) && hit_t < best_t) {
                best_t = hit_t;
                victim = &cand;
                best_hitgroup = hg;
            }
        }

        const PlayerNetState* bot_victim = nullptr;
        for (std::size_t bi = 0; bi < bot_states_.size(); ++bi) {
            const auto& bs = bot_states_[bi];
            if (!bs.active || (bs.flags & kStateAlive) == 0u) continue;
            const PosSample bsampled = sample_bot_lag_comp_origin(bi, bs, query_time);
            const bool has_shield = (bs.weapon_id == 42u);
            f32 hit_t = 1.0f;
            i32 hg = kNetHitGroupChest;
            if (trace_player_hitgroups_goldsrc(eye_g, end_g, bsampled.origin_goldsrc, bsampled.yaw,
                                               bsampled.crouching, has_shield, hit_t, hg) && hit_t < best_t) {
                best_t = hit_t;
                victim = nullptr;
                bot_victim = &bs;
                best_hitgroup = hg;
            }
        }

        const f32 hit_dist = best_t * fire_ev.range;
        const f32 falloff = (cs_mode_active_ && !fire_ev.melee && range_modifier > 0.01f && range_modifier < 1.0f)
            ? std::pow(range_modifier, hit_dist / 500.0f)
            : 1.0f;
        const f32 base_dmg = fire_ev.damage_per_pellet * falloff;
        const bool is_headshot = (best_hitgroup == kNetHitGroupHead);

        if (victim != nullptr) {
            u32 dmg = 0;
            bool killed = false;
            apply_damage(shooter, *victim, base_dmg, net_weapon_id, is_headshot, best_hitgroup,
                         armor_penetration, dmg, killed);
            if (dmg > 0u) {
                dmg_per_victim[victim->slot_index] += dmg;
                killed_victim[victim->slot_index] = killed_victim[victim->slot_index] || killed;
                headshot_victim[victim->slot_index] = headshot_victim[victim->slot_index] || is_headshot;
            }
        } else if (bot_victim != nullptr && best_hitgroup != kNetHitGroupShield) {
            const f32 hit_dmg = base_dmg * hitgroup_damage_multiplier(best_hitgroup, cs_mode_active_);
            const Vec3 hit_pos_g{
                eye_g.x + (end_g.x - eye_g.x) * best_t,
                eye_g.y + (end_g.y - eye_g.y) * best_t,
                eye_g.z + (end_g.z - eye_g.z) * best_t
            };
            const i32 bot_id = (bot_victim->slot >= kBotSlotBase)
                ? static_cast<i32>(bot_victim->slot - kBotSlotBase)
                : static_cast<i32>(bot_victim->slot);
            bot_hit_events_.push_back({bot_id, shooter.slot_index, hit_dmg, is_headshot,
                                       net_weapon_id, hit_pos_g, best_hitgroup});
            const bool killed = (hit_dmg >= static_cast<f32>(bot_victim->health));
            if (killed && cs_mode_active_) {
                shooter.cs_weapons.add_money(300);
                shooter.loadout_dirty = true;
            }
            send_hit_confirm(shooter, bot_victim->slot,
                             static_cast<u8>(std::min<u32>(static_cast<u32>(std::ceil(hit_dmg)), 255u)),
                             killed, is_headshot);
        }
    }

    for (u8 i = 0; i < static_cast<u8>(config_.max_players); ++i) {
        if (dmg_per_victim[i] > 0u) {
            send_hit_confirm(shooter, i,
                             static_cast<u8>(std::min<u32>(dmg_per_victim[i], 255u)),
                             killed_victim[i], headshot_victim[i]);
        }
    }

    if (shooter.loadout_dirty) {
        send_loadout_sync(shooter);
    }
    for (u32 i = 0; i < config_.max_players; ++i) {
        if (clients_[i].active && clients_[i].loadout_dirty) {
            send_loadout_sync(clients_[i]);
        }
    }
}

void NetServer::resolve_cs_fire(
    ClientSlot& shooter,
    const physics::BspCollisionWorld& collision,
    const world::ModFireEvent& cs_ev,
    f64 now_seconds
) {
    const u8 net_wid = net_weapon_id_from_classname(cs_ev.classname, true);
    shooter.active_net_wid = net_wid;

    world::WeaponFireEvent ev{};
    ev.melee = cs_ev.melee;
    ev.is_alt_fire = cs_ev.is_alt_fire;
    ev.pellets = std::max(1, cs_ev.pellets);
    ev.damage_per_pellet = cs_ev.damage;
    ev.spread = cs_ev.spread;
    ev.range = cs_ev.range;
    ev.fire_sound = cs_ev.fire_sound;
    ev.hit_sound = cs_ev.hit_sound;

    if (cs_ev.is_grenade) {
        ev.projectile = world::ProjectileKind::HandGrenade;
        ev.projectile_speed = 720.0f;
        ev.fuse_seconds = 1.6f;
        ev.damage_per_pellet = (cs_ev.classname == "weapon_hegrenade") ? 98.0f : 0.0f;
        ev.splash_radius = (cs_ev.classname == "weapon_hegrenade") ? 260.0f : 1.0f;
    }

    resolve_hitscan(shooter, collision, ev, net_wid, cs_ev.armor_penetration,
                    cs_ev.range_modifier, cs_ev.silenced, now_seconds);
}

void NetServer::handle_client_payload(
    ClientSlot& cl,
    const physics::BspCollisionWorld& collision,
    std::span<const u8> payload,
    f64 now_seconds
) {
    BitReader r(payload);
    while (r.remaining() > 0 && r.ok()) {
        const auto msg = static_cast<MsgType>(r.read_u8());
        if (!r.ok()) break;

        switch (msg) {
            case MsgType::UserCmd: {
                const u32 cmd_seq = r.read_u32();
                const u32 ack_snap = r.read_u32();
                const f32 fwd = static_cast<f32>(r.read_i16()) / 1000.0f;
                const f32 right = static_cast<f32>(r.read_i16()) / 1000.0f;
                const f32 up = static_cast<f32>(r.read_i16()) / 1000.0f;
                const f32 yaw = r.read_angle16();
                const f32 pitch = r.read_angle16();
                const u8 buttons = r.read_u8();
                const u8 weapon_id = r.read_u8();
                const u16 dt_ms = r.read_u16();
                const u8 interp_ms = r.read_u8();
                if (!r.ok()) break;

                cl.client_interp_ms = std::clamp<u8>(interp_ms, 10u, 250u);
                cl.last_acked_snap = std::max(cl.last_acked_snap, ack_snap);
                if (cmd_seq <= cl.last_cmd_seq) break;

                constexpr u32 kMaxCmdsPerTick = 8u;
                constexpr f32 kMaxCmdDtPerTick = 0.05f;
                const f32 cmd_dt = std::clamp(static_cast<f32>(dt_ms) * 0.001f, 0.001f, 0.05f);
                if (cl.cmds_this_tick >= kMaxCmdsPerTick || (cl.cmd_dt_this_tick + cmd_dt) > (kMaxCmdDtPerTick + 1e-5f)) {
                    break;
                }
                ++cl.cmds_this_tick;
                cl.cmd_dt_this_tick += cmd_dt;

                cl.last_cmd_seq = cmd_seq;
                cl.yaw = yaw;
                cl.pitch = pitch;
                cl.last_buttons = buttons;

                if (match_state_.intermission) {
                    break;
                }

                if (cl.spectating) {
                    physics::MoveCommand mc{};
                    mc.forward = std::clamp(fwd, -1.0f, 1.0f);
                    mc.right = std::clamp(right, -1.0f, 1.0f);
                    mc.up = std::clamp(up, -1.0f, 1.0f);
                    mc.yaw = yaw;
                    mc.pitch = pitch;
                    cl.move.set_noclip(true);
                    cl.move.step(collision, mc, cmd_dt);
                    break;
                }

                if (cl.dead) {
                    if (!cs_mode_active_ && cl.respawn_timer <= 0.0f && (buttons & (kBtnJump | kBtnFire)) != 0u) {
                        spawn_player(cl, false);
                    }
                    break;
                }

                const bool cs_frozen = cs_mode_active_ && (cs_round_.phase == CsNetRoundPhase::Freeze);

                physics::MoveCommand mc{};
                mc.forward = cs_frozen ? 0.0f : std::clamp(fwd, -1.0f, 1.0f);
                mc.right = cs_frozen ? 0.0f : std::clamp(right, -1.0f, 1.0f);
                mc.up = cs_frozen ? 0.0f : std::clamp(up, -1.0f, 1.0f);
                mc.yaw = yaw;
                mc.pitch = pitch;
                mc.jump = !cs_frozen && ((buttons & kBtnJump) != 0u);
                mc.crouch = (buttons & kBtnCrouch) != 0u;
                mc.use = (buttons & kBtnUse) != 0u;
                mc.fire = !cs_frozen && ((buttons & kBtnFire) != 0u);
                mc.alt_fire = (buttons & kBtnAltFire) != 0u;
                mc.reload = (buttons & kBtnReload) != 0u;
                mc.sprint = !cs_frozen && ((buttons & kBtnSprint) != 0u);

                if (cs_mode_active_ && cl.cs_weapons.is_active()) {
                    if (weapon_id < kNetWeaponCount) {
                        const char* req_cls = net_weapon_classname(weapon_id);
                        const auto& cat = cl.cs_weapons.catalog();
                        for (u32 idx = 0; idx < static_cast<u32>(cat.size()); ++idx) {
                            if (cat[idx].classname == req_cls) {
                                (void)cl.cs_weapons.select_by_index(idx);
                                break;
                            }
                        }
                    }
                    if (const auto* ad = cl.cs_weapons.active_def()) {
                        cl.active_net_wid = net_weapon_id_from_classname(ad->classname, true);
                    }
                    physics::PlayerMoveParams pmp = move_params_;
                    pmp.max_speed = cl.cs_weapons.active_max_speed();
                    cl.move.set_params(pmp);
                } else if (weapon_id < static_cast<u8>(world::WeaponId::Count)) {
                    cl.weapons.select_weapon(static_cast<world::WeaponId>(weapon_id));
                    cl.active_net_wid = static_cast<u8>(cl.weapons.active_weapon());
                }

                cl.move.step(collision, mc, cmd_dt, zones_);
                if (const auto floor = teleport_ ? teleport_(cl.move) : std::nullopt; floor) {
                    const f32 half_height = cl.move.is_crouching() ? 18.0f : 36.0f;
                    cl.move.teleport_to_goldsrc({floor->x, floor->y, floor->z + half_height + 1.0f}); // As in the engine
                }
                if (cl.history.size() != kHistorySize) {
                    cl.history.assign(kHistorySize, PosSample{});
                }
                cl.history[cl.history_cursor % cl.history.size()] = PosSample{
                    now_seconds, cl.move.origin_goldsrc(), math::kPi * 0.5f - cl.yaw, cl.move.is_crouching() // Hit boxes stand like the model
                };
                ++cl.history_cursor;

                if (cs_mode_active_ && cl.cs_weapons.is_active()) {
                    // C4 (43) plant is handled by step_cs_round_director
                    const bool fire_gun = mc.fire && (cl.active_net_wid != 43u);
                    world::ModFireEvent cs_ev{};
                    std::string aux;
                    if (cl.cs_weapons.step(fire_gun, mc.reload, mc.alt_fire, cl.move.horizontal_speed_ups(),
                                           cl.move.is_on_ground(), cmd_dt, cs_ev, aux, cl.move.is_crouching())) {
                        resolve_cs_fire(cl, collision, cs_ev, now_seconds);
                    }
                } else {
                    world::WeaponFireEvent fire_ev{};
                    std::string aux;
                    if (cl.weapons.step(mc.fire, mc.reload, cl.move.horizontal_speed_ups(),
                                        cl.move.is_on_ground(), cmd_dt, fire_ev, aux, mc.alt_fire)) {
                        resolve_hitscan(cl, collision, fire_ev, static_cast<u8>(fire_ev.weapon),
                                        0.75f, 1.0f, false, now_seconds);
                    }
                }
                break;
            }
            case MsgType::BuyRequest: {
                const u8 raw_kind = r.read_u8();
                const std::string cls = r.read_string();
                if (!r.ok() || raw_kind > static_cast<u8>(BuyActionKind::DropActive)) break;
                handle_buy_request(cl, static_cast<BuyActionKind>(raw_kind), cls);
                break;
            }
            case MsgType::MapChunkReq: {
                const u32 chunk_idx = r.read_u32();
                if (!r.ok()) break;
                handle_map_chunk_request(cl, chunk_idx);
                break;
            }
            case MsgType::Chat: {
                const std::string text = r.read_string();
                bool team_only = false;
                if (r.remaining() >= 1u) {
                    team_only = (r.read_u8() != 0u);
                }
                if (r.ok() && !text.empty()) {
                    if (cl.chat_window_start < 0.0 || (now_seconds - cl.chat_window_start) >= 2.0) {
                        cl.chat_window_start = now_seconds;
                        cl.chat_window_count = 0u;
                    }
                    if (cl.chat_window_count < 5u) {
                        ++cl.chat_window_count;
                        u8 extra_flags = 0u;
                        if (cl.spectating || cl.team == TeamId::Spectator) extra_flags |= kChatFlagSenderSpec;
                        else if (cl.dead) extra_flags |= kChatFlagSenderDead;
                        broadcast_chat(cl.slot_index, cl.name, text, team_only, cl.team, extra_flags);
                        if (!team_only) {
                            handle_chat_command(cl, text);
                        }
                    }
                }
                break;
            }
            case MsgType::SprayEvent: {
                const u8 sender_hint = r.read_u8();
                (void)sender_hint;
                const u8 logo_id = r.read_u8();
                const Vec3 pos_g = r.read_vec3_coord();
                const Vec3 norm_g = r.read_vec3_coord();
                if (!r.ok()) return;
                if (cl.spectating) break;
                if (!std::isfinite(pos_g.x) || !std::isfinite(pos_g.y) || !std::isfinite(pos_g.z) ||
                    !std::isfinite(norm_g.x) || !std::isfinite(norm_g.y) || !std::isfinite(norm_g.z)) {
                    break;
                }
                const f64 cooldown = static_cast<f64>(std::max(0.0f, config_.decal_frequency_s));
                if ((now_seconds - cl.last_spray_time) < cooldown) {
                    break;
                }
                cl.last_spray_time = now_seconds;
                BitWriter sw(32);
                sw.write_u8(static_cast<u8>(MsgType::SprayEvent));
                sw.write_u8(cl.slot_index);
                sw.write_u8(logo_id & 3u);
                sw.write_vec3_coord(pos_g);
                sw.write_vec3_coord(norm_g);
                send_reliable_to_all(sw.span());
                break;
            }
            case MsgType::TeamSelect: {
                const u8 raw_team = r.read_u8();
                if (!r.ok() || raw_team > static_cast<u8>(TeamId::Spectator)) break;
                if ((now_seconds - cl.last_team_change_time) < 0.5) break;
                cl.last_team_change_time = now_seconds;
                const auto requested = static_cast<TeamId>(raw_team);
                if (requested == TeamId::Spectator) {
                    cl.team = TeamId::Spectator;
                    cl.spectating = true;
                    cl.move.set_noclip(true);
                    broadcast_chat(255u, "SERVER", cl.name + " is now spectating");
                } else {
                    if (config_.game_mode == GameMode::TeamDeathmatch || cs_mode_active_) {
                        cl.team = (requested == TeamId::Blue) ? TeamId::Blue : TeamId::Red;
                    } else {
                        cl.team = TeamId::None;
                    }
                    cl.spectating = false;
                    spawn_player(cl, false);
                    send_loadout_sync(cl);
                    broadcast_chat(255u, "SERVER", cl.name + " joined team " + std::string(team_name_str(cl.team)));
                }
                break;
            }
            case MsgType::Spectate: {
                const u8 enabled = r.read_u8();
                if (!r.ok()) break;
                if ((now_seconds - cl.last_team_change_time) < 0.5) break;
                cl.last_team_change_time = now_seconds;
                const bool want_spec = (enabled != 0u);
                if (want_spec != cl.spectating) {
                    cl.spectating = want_spec;
                    if (cl.spectating) {
                        cl.move.set_noclip(true);
                        broadcast_chat(255u, "SERVER", cl.name + " entered spectator mode");
                    } else {
                        if ((config_.game_mode == GameMode::TeamDeathmatch || cs_mode_active_) &&
                            (cl.team == TeamId::None || cl.team == TeamId::Spectator)) {
                            cl.team = pick_balanced_team();
                        }
                        spawn_player(cl, false);
                        send_loadout_sync(cl);
                        broadcast_chat(255u, "SERVER", cl.name + " rejoined the match");
                    }
                }
                break;
            }
            case MsgType::VoiceData: {
                const u8 sender_hint = r.read_u8();
                (void)sender_hint;
                const u16 sequence = r.read_u16();
                const u16 sample_count = r.read_u16();
                if (!r.ok() || sample_count == 0u || sample_count > kMaxVoicePacketSamples) {
                    return;
                }
                const std::span<const u8> adpcm = r.read_bytes(voice_adpcm_encoded_bytes(sample_count));
                if (!r.ok()) {
                    return;
                }
                if (!config_.voice_enabled) {
                    break;
                }
                if (cl.voice_window_start < 0.0 || (now_seconds - cl.voice_window_start) >= 1.0) {
                    cl.voice_window_start = now_seconds;
                    cl.voice_window_samples = 0u;
                }
                if (cl.voice_window_samples + sample_count > 24000u) {
                    break;
                }
                cl.voice_window_samples += sample_count;

                BitWriter relay(6u + adpcm.size());
                relay.write_u8(static_cast<u8>(MsgType::VoiceData));
                relay.write_u8(cl.slot_index);
                relay.write_u16(sequence);
                relay.write_u16(sample_count);
                relay.write_bytes(adpcm);

                for (u32 i = 0; i < config_.max_players; ++i) {
                    auto& dst = clients_[i];
                    if (!dst.active || dst.slot_index == cl.slot_index) continue;
                    if (!config_.alltalk) {
                        if (cl.spectating || cl.team == TeamId::Spectator) {
                            if (!dst.spectating && dst.team != TeamId::Spectator) continue;
                        } else if (cl.team != TeamId::None) {
                            if (dst.spectating || dst.team != cl.team) continue;
                        } else {
                            if (dst.spectating) continue;
                        }
                    }
                    dst.channel.queue_unreliable(relay.span());
                    dst.channel.transmit(socket_, now_seconds);
                }
                break;
            }
            case MsgType::Disconnect: {
                const std::string name = cl.name;
                cl.active = false;
                cl.rtv_voted = false;
                broadcast_chat(255u, "SERVER", name + " disconnected");
                evaluate_rtv_threshold();
                return;
            }
            default:
                return;
        }
    }
}

void NetServer::process_incoming(const physics::BspCollisionWorld& collision, f64 now_seconds) {
    std::array<u8, 2048> buf{};
    std::vector<u8> payload;

    for (int i = 0; i < 128; ++i) {
        NetAddress raw_src{};
        const auto n_opt = socket_.try_recv_from(raw_src, buf);
        if (!n_opt) break;
        const std::size_t n = *n_opt;
        if (n == 0u) continue;

        NetAddress effective_src = raw_src;
        NetAddress relay_via{};
        bool via_relay = false;
        std::span<const u8> datagram(buf.data(), n);

        // Handle same-socket STUN, HolePunchPeer, and RelayForward (24) packets
        if (n >= 5u) {
            BitReader rr(datagram);
            const u32 rmagic = rr.read_u32();
            const u8 rtype = rr.read_u8();
            if (rr.ok() && rmagic == kGsrRelayMagic) {
                // Relay envelopes carry a claimed sender, so accept them only from this server's own relay
                if (config_.lan_only || !config_.master_address.valid() || raw_src != config_.master_address) continue;
                const auto rmsg = static_cast<RelayMsgType>(rtype);
                if (rmsg == RelayMsgType::StunPong) {
                    const u32 pub_ip = rr.read_u32();
                    const u16 pub_port = rr.read_u16();
                    if (rr.ok() && pub_ip != 0u && pub_port != 0u) {
                        stun_reflexive_addr_ = NetAddress{pub_ip, pub_port};
                        has_stun_reflexive_ = true;
                    }
                    continue;
                }
                if (rmsg == RelayMsgType::HolePunchPeer) {
                    const u32 peer_ip = rr.read_u32();
                    const u16 peer_port = rr.read_u16();
                    if (rr.ok() && peer_ip != 0u && peer_port != 0u) {
                        // Send direct UDP NAT hole-punch probe from the bound game socket!
                        static constexpr std::array<u8, 5> kPunchProbe = {0u, 0u, 0u, 0u, 0u};
                        (void)socket_.send_to(NetAddress{peer_ip, peer_port}, kPunchProbe);
                    }
                    continue;
                }
                if (rmsg == RelayMsgType::RelayForward) {
                    const u32 orig_ip = rr.read_u32();
                    const u16 orig_port = rr.read_u16();
                    const u16 inner_len = rr.read_u16();
                    if (!rr.ok() || orig_ip == 0u || orig_port == 0u || inner_len == 0u || inner_len > 1350u) {
                        continue;
                    }
                    const auto inner = rr.read_bytes(inner_len);
                    if (!rr.ok()) continue;
                    effective_src = NetAddress{orig_ip, orig_port};
                    relay_via = raw_src;
                    via_relay = true;
                    datagram = inner;
                } else {
                    continue;
                }
            }
        }

        if (datagram.size() >= 4u) {
            u32 magic = 0;
            std::memcpy(&magic, datagram.data(), sizeof(magic));
            if (magic == kOobMagic) {
                handle_oob_packet(effective_src, datagram, now_seconds, relay_via, via_relay);
                continue;
            }
        }

        for (u32 slot = 0; slot < config_.max_players; ++slot) {
            auto& cl = clients_[slot];
            if (cl.active && cl.address == effective_src) {
                if (cl.uses_relay != via_relay || (via_relay && cl.relay_via != relay_via)) {
                    cl.uses_relay = via_relay;
                    cl.relay_via = relay_via;
                    cl.channel.set_relay_tunnel(relay_via, via_relay);
                }
                if (cl.channel.process_packet(datagram, now_seconds, payload)) {
                    handle_client_payload(cl, collision, payload, now_seconds);
                }
                break;
            }
        }
    }
}

PlayerNetState NetServer::build_player_state(const ClientSlot& cl) const {
    PlayerNetState st{};
    st.slot = cl.slot_index;
    st.active = cl.active;
    st.origin_goldsrc = cl.move.origin_goldsrc();
    st.velocity_goldsrc = cl.move.velocity_goldsrc();
    st.yaw = cl.yaw;
    st.pitch = cl.pitch;
    st.health = static_cast<u8>(std::clamp(std::ceil(cl.health), 0.0f, 255.0f));
    st.armor = static_cast<u8>(std::clamp(std::ceil(cl.armor), 0.0f, 255.0f));
    st.weapon_id = (cs_mode_active_ && cl.cs_weapons.is_active())
        ? cl.active_net_wid
        : static_cast<u8>(cl.weapons.active_weapon());
    st.flags = 0u;
    if (!cl.dead && !cl.spectating) st.flags |= kStateAlive;
    if (cl.move.is_crouching()) st.flags |= kStateCrouch;
    if (cl.move.is_on_ground()) st.flags |= kStateOnGround;
    const bool firing = (cs_mode_active_ && cl.cs_weapons.is_active())
        ? cl.cs_weapons.muzzle_flash_active()
        : cl.weapons.muzzle_flash_active();
    const bool reloading = (cs_mode_active_ && cl.cs_weapons.is_active())
        ? cl.cs_weapons.is_reloading()
        : cl.weapons.is_reloading();
    if (firing) st.flags |= kStateFiring;
    if (reloading) st.flags |= kStateReload;
    if (cl.spectating) st.flags |= kStateSpectating;
    st.frags = cl.frags;
    st.deaths = cl.deaths;
    st.ping_ms = static_cast<u16>(std::min<u32>(cl.channel.ping_ms(), 999u));
    st.name = cl.name;
    st.team = cl.team;
    st.model_name = cl.model_name;
    return st;
}

void NetServer::broadcast_snapshots(f64 now_seconds) {
    ++snapshot_seq_;
    std::vector<PlayerNetState> current(kMaxPlayers);
    for (u32 i = 0; i < config_.max_players; ++i) {
        current[i] = build_player_state(clients_[i]);
    }

    const f32 srv_time = static_cast<f32>(now_seconds - start_time_);

    BitWriter npc_pkt(64);
    if (!npc_states_.empty()) {
        const u16 npc_count = static_cast<u16>(std::min<std::size_t>(npc_states_.size(), 128u));
        npc_pkt.write_u8(static_cast<u8>(MsgType::NpcSnapshot));
        npc_pkt.write_u16(npc_count);
        for (u16 ni = 0; ni < npc_count; ++ni) {
            const auto& ns = npc_states_[ni];
            npc_pkt.write_i32(ns.id);
            npc_pkt.write_vec3_coord(ns.origin_goldsrc);
            npc_pkt.write_angle16(ns.yaw);
            npc_pkt.write_u16(ns.health);
            npc_pkt.write_u8(ns.alive);
            npc_pkt.write_u8(ns.state);
        }
    }

    BitWriter bot_pkt(128);
    if (!bot_states_.empty()) {
        const u8 bot_count = static_cast<u8>(std::min<std::size_t>(bot_states_.size(), 31u));
        bot_pkt.write_u8(static_cast<u8>(MsgType::BotSnapshot));
        bot_pkt.write_u8(bot_count);
        for (u8 bi = 0; bi < bot_count; ++bi) {
            const auto& bs = bot_states_[bi];
            const u8 slot = (bs.slot >= kBotSlotBase) ? bs.slot : static_cast<u8>(kBotSlotBase + bi + 1u);
            bot_pkt.write_u8(slot);
            bot_pkt.write_u8(bs.active ? 1u : 0u);
            bot_pkt.write_vec3_coord(bs.origin_goldsrc);
            bot_pkt.write_angle16(bs.yaw);
            bot_pkt.write_angle16(bs.pitch);
            bot_pkt.write_u8(bs.health);
            bot_pkt.write_u8(bs.armor);
            bot_pkt.write_u8(bs.weapon_id);
            bot_pkt.write_u8(bs.flags);
            bot_pkt.write_i16(bs.frags);
            bot_pkt.write_i16(bs.deaths);
            bot_pkt.write_u8(static_cast<u8>(bs.team));
            bot_pkt.write_string(bs.name, 24);
            bot_pkt.write_string(bs.model_name, 24);
        }
    }

    for (u32 c = 0; c < config_.max_players; ++c) {
        auto& dst = clients_[c];
        if (!dst.active) continue;

        const ClientSlot::SentSnapshotRecord* baseline = nullptr;
        if (dst.has_baseline &&
            dst.last_acked_snap != 0u &&
            dst.sent_snaps.size() == ClientSlot::kSentSnapRingSize) {
            const auto& rec = dst.sent_snaps[dst.last_acked_snap % ClientSlot::kSentSnapRingSize];
            if (rec.seq == dst.last_acked_snap && rec.states.size() == kMaxPlayers) {
                baseline = &rec;
            }
        }
        const bool force_full = (baseline == nullptr);

        BitWriter snap(256);
        snap.write_u8(static_cast<u8>(MsgType::Snapshot));
        snap.write_u32(snapshot_seq_);
        snap.write_u32(dst.last_cmd_seq);
        snap.write_f32(srv_time);
        snap.write_u8(force_full ? 1u : 0u);
        snap.write_u32(force_full ? 0u : baseline->seq);

        u8 changed_count = 0;
        for (u32 i = 0; i < config_.max_players; ++i) {
            const bool active_now = current[i].active;
            if (force_full) {
                if (active_now) ++changed_count;
            } else {
                const bool active_prev = baseline->states[i].active;
                if ((active_now || active_prev) && player_state_differs(current[i], baseline->states[i])) {
                    ++changed_count;
                }
            }
        }
        snap.write_u8(changed_count);

        for (u32 i = 0; i < config_.max_players; ++i) {
            const bool active_now = current[i].active;
            const bool include = force_full
                                     ? active_now
                                     : ((active_now || baseline->states[i].active) &&
                                        player_state_differs(current[i], baseline->states[i]));
            if (!include) continue;

            const auto& st = current[i];
            snap.write_u8(st.slot);
            snap.write_u8(st.active ? 1u : 0u);
            if (st.active) {
                snap.write_vec3_coord(st.origin_goldsrc);
                snap.write_vec3_coord(st.velocity_goldsrc);
                snap.write_angle16(st.yaw);
                snap.write_angle16(st.pitch);
                snap.write_u8(st.health);
                snap.write_u8(st.armor);
                snap.write_u8(st.weapon_id);
                snap.write_u8(st.flags);
                snap.write_i16(st.frags);
                snap.write_i16(st.deaths);
                snap.write_u16(st.ping_ms);
                snap.write_u8(static_cast<u8>(st.team));
                const bool send_name = force_full || !baseline->states[i].active ||
                                       (st.name != baseline->states[i].name);
                snap.write_u8(send_name ? 1u : 0u);
                if (send_name) {
                    snap.write_string(st.name, 32);
                }
                const bool send_model = force_full || !baseline->states[i].active ||
                                        (st.model_name != baseline->states[i].model_name);
                snap.write_u8(send_model ? 1u : 0u);
                if (send_model) {
                    snap.write_string(st.model_name, 32);
                }
            }
        }
        if (dst.sent_snaps.size() != ClientSlot::kSentSnapRingSize) {
            dst.sent_snaps.resize(ClientSlot::kSentSnapRingSize);
        }
        dst.sent_snaps[snapshot_seq_ % ClientSlot::kSentSnapRingSize] =
            ClientSlot::SentSnapshotRecord{snapshot_seq_, current};
        dst.has_baseline = true;

        const u16 ent_count = static_cast<u16>(std::min<std::size_t>(world_entities_.size(), 128u));
        snap.write_u16(ent_count);
        for (u16 ei = 0; ei < ent_count; ++ei) {
            const auto& we = world_entities_[ei];
            snap.write_u16(we.entity_index);
            snap.write_u8(we.state);
            snap.write_u8(we.flags);
            snap.write_u8(we.progress_q8);
        }

        dst.channel.queue_unreliable(snap.span());
        if (npc_pkt.size() > 0u) {
            dst.channel.queue_unreliable(npc_pkt.span());
        }
        if (bot_pkt.size() > 0u) {
            dst.channel.queue_unreliable(bot_pkt.span());
        }
        dst.channel.transmit(socket_, now_seconds);
    }
}

void NetServer::check_match_rules(f32 dt, f64 now_seconds) {
    if (match_state_.intermission) {
        intermission_timer_ -= dt;
        if (intermission_timer_ <= 0.0f) {
            if (!nominated_map_.empty()) {
                const std::string next = nominated_map_;
                trigger_map_change(next);
            } else if (!config_.map_cycle.empty()) {
                map_cycle_index_ = (map_cycle_index_ + 1u) % config_.map_cycle.size();
                trigger_map_change(config_.map_cycle[map_cycle_index_]);
            } else {
                restart_match();
            }
            last_match_state_broadcast_ = now_seconds;
        }
        return;
    }

    bool triggered_end = false;
    std::string winner;

    if (config_.time_limit_seconds > 0.0f) {
        match_state_.time_remaining_s = std::max(0.0f, match_state_.time_remaining_s - dt);
        if (match_state_.time_remaining_s <= 0.0f) {
            triggered_end = true;
        }
    }

    if (config_.frag_limit > 0) {
        if (config_.game_mode == GameMode::TeamDeathmatch || cs_mode_active_) {
            if (match_state_.red_score >= config_.frag_limit) {
                triggered_end = true;
                winner = cs_mode_active_ ? "Terrorists" : "Red Team";
            } else if (match_state_.blue_score >= config_.frag_limit) {
                triggered_end = true;
                winner = cs_mode_active_ ? "Counter-Terrorists" : "Blue Team";
            }
        } else if (config_.game_mode == GameMode::Deathmatch) {
            for (const auto& cl : clients_) {
                if (cl.active && cl.frags >= config_.frag_limit) {
                    triggered_end = true;
                    winner = cl.name;
                    break;
                }
            }
        }
    }

    if (triggered_end) {
        if (winner.empty()) {
            if (config_.game_mode == GameMode::TeamDeathmatch || cs_mode_active_) {
                if (match_state_.red_score > match_state_.blue_score) winner = cs_mode_active_ ? "Terrorists" : "Red Team";
                else if (match_state_.blue_score > match_state_.red_score) winner = cs_mode_active_ ? "Counter-Terrorists" : "Blue Team";
                else winner = "Draw";
            } else if (config_.game_mode == GameMode::Coop) {
                winner = "Co-op Squad";
            } else {
                const ClientSlot* leader = nullptr;
                for (const auto& cl : clients_) {
                    if (!cl.active) continue;
                    if (!leader || cl.frags > leader->frags ||
                        (cl.frags == leader->frags && cl.deaths < leader->deaths)) {
                        leader = &cl;
                    }
                }
                winner = leader ? leader->name : "Draw";
            }
        }
        match_state_.intermission = true;
        match_state_.winner_name = winner;
        intermission_timer_ = 5.0f;
        broadcast_match_state();
        last_match_state_broadcast_ = now_seconds;
        broadcast_chat(255u, "SERVER", "Match over! Winner: " + winner);
        return;
    }

    if ((now_seconds - last_match_state_broadcast_) >= 1.0) {
        last_match_state_broadcast_ = now_seconds;
        broadcast_match_state();
        if (cs_mode_active_) {
            broadcast_cs_round_state();
        }
    }
}

void NetServer::register_invite_token(u16 token, f64 expires_at) {
    if (token == 0u) return;
    invite_tokens_.push_back(ActiveInviteToken{token, expires_at});
    if (invite_tokens_.size() > 64u) {
        invite_tokens_.erase(invite_tokens_.begin());
    }
}

bool NetServer::validate_invite_token(u16 token, f64 now_seconds) const noexcept {
    for (const auto& t : invite_tokens_) {
        if (t.token == token && now_seconds <= t.expires_at) return true;
    }
    return false;
}

void NetServer::tick(const physics::BspCollisionWorld& collision, f64 now_seconds, f32 dt) {
    if (!running_) return;
    last_tick_now_s_ = now_seconds;

    // Same-socket MasterHeartbeat + StunPing so NAT mapping matches the exact bound game UDP socket
    if (!config_.lan_only && config_.master_address.ipv4_host != 0u && config_.master_address.port != 0u &&
        (now_seconds - last_master_heartbeat_) >= 25.0) {
        last_master_heartbeat_ = now_seconds;
        BitWriter hb(64);
        hb.write_u32(kGsrRelayMagic);
        hb.write_u8(static_cast<u8>(RelayMsgType::MasterHeartbeat));
        hb.write_u16(has_stun_reflexive_ ? stun_reflexive_addr_.port : socket_.local_port());
        hb.write_string(config_.game_dir.empty() ? "valve" : config_.game_dir, 32);
        (void)socket_.send_to(config_.master_address, hb.span());

        BitWriter sp(8);
        sp.write_u32(kGsrRelayMagic);
        sp.write_u8(static_cast<u8>(RelayMsgType::StunPing));
        (void)socket_.send_to(config_.master_address, sp.span());
    }

    if (start_time_ == 0.0) {
        start_time_ = now_seconds;
        last_snapshot_time_ = now_seconds;
        last_match_state_broadcast_ = now_seconds;
    }

    for (u32 i = 0; i < config_.max_players; ++i) {
        clients_[i].cmds_this_tick = 0;
        clients_[i].cmd_dt_this_tick = 0.0f;
    }

    process_incoming(collision, now_seconds);
    step_server_projectiles(collision, dt);
    step_server_pickups(dt);
    step_cs_round_director(collision, dt, now_seconds);
    check_match_rules(dt, now_seconds);

    for (u32 i = 0; i < config_.max_players; ++i) {
        auto& cl = clients_[i];
        if (!cl.active) continue;
        if (cl.dead && !cl.spectating && !match_state_.intermission && !cs_mode_active_) {
            cl.respawn_timer -= dt;
            if (cl.respawn_timer <= 0.0f) {
                spawn_player(cl, false);
                send_loadout_sync(cl);
            }
        }
        if ((now_seconds - cl.channel.last_received_time()) > 15.0) {
            const std::string name = cl.name;
            cl.active = false;
            cl.rtv_voted = false;
            broadcast_chat(255u, "SERVER", name + " timed out");
            evaluate_rtv_threshold();
        }
    }

    const f64 snap_interval = 1.0 / static_cast<f64>(std::clamp(config_.updaterate, 10.0f, config_.tickrate));
    if ((now_seconds - last_snapshot_time_) >= snap_interval) {
        last_snapshot_time_ = now_seconds;
        broadcast_snapshots(now_seconds);
    }
}

} // namespace gsr::net
