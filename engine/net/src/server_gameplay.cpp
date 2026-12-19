#include "server_internal.hpp"
namespace gsr::net {
using namespace server_detail;
NetServer::PosSample NetServer::sample_lag_comp_origin(const ClientSlot& target, f64 query_time) const noexcept {
    PosSample best{query_time, target.move.origin_goldsrc(), target.move.is_crouching()};
    f64 best_diff = 1e9;
    for (const auto& s : target.history) {
        if (s.time <= 0.0) continue;
        const f64 diff = std::abs(s.time - query_time);
        if (diff < best_diff) {
            best_diff = diff;
            best = s;
        }
    }
    return best;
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
    world::WeaponId weapon,
    bool headshot,
    u32& out_total_damage,
    bool& out_killed
) {
    if (raw_damage <= 0.0f || victim.dead || victim.spectating) return;

    const bool self_hit = (shooter.slot_index == victim.slot_index);
    // Co-op mode: no player-vs-player damage (self-splash still allowed)
    if (config_.game_mode == GameMode::Coop && !self_hit) {
        return;
    }
    // Team Deathmatch: friendly fire gating
    const bool same_team = !self_hit &&
                           config_.game_mode == GameMode::TeamDeathmatch &&
                           shooter.team != TeamId::None &&
                           shooter.team == victim.team;
    if (same_team && !config_.friendly_fire) {
        return;
    }

    f32 hp_loss = raw_damage * (headshot ? 1.5f : 1.0f);
    if (victim.armor > 0.0f) {
        const f32 absorbed = std::min(hp_loss * 0.80f, victim.armor * 2.0f);
        victim.armor = std::max(0.0f, victim.armor - absorbed * 0.5f);
        hp_loss -= absorbed;
    }
    const f32 applied = std::min(victim.health, std::max(0.0f, hp_loss));
    victim.health = std::max(0.0f, victim.health - hp_loss);
    out_total_damage += static_cast<u32>(std::ceil(applied));

    if (victim.health <= 0.0f && !victim.dead) {
        victim.dead = true;
        victim.respawn_timer = 3.0f;
        ++victim.deaths;
        out_killed = true;

        bool score_changed = false;
        if (self_hit || same_team) {
            --shooter.frags;
        } else {
            ++shooter.frags;
            if (config_.game_mode == GameMode::TeamDeathmatch) {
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
        kf.write_u8(static_cast<u8>(weapon));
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

    // Broadcast gunfire event so remote clients play 3D weapon sound & muzzle/tracer FX
    BitWriter wf(48);
    wf.write_u8(static_cast<u8>(MsgType::WeaponFire));
    wf.write_u8(shooter.slot_index);
    wf.write_u8(static_cast<u8>(fire_ev.weapon));
    wf.write_vec3_coord(eye_yup);
    auto quantize_unit_i16 = [](f32 v) -> i16 {
        const f32 c = std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f;
        return static_cast<i16>(std::lround(c * 16384.0f));
    };
    wf.write_u8(fire_ev.is_alt_fire ? 1u : 0u);
    wf.write_i16(quantize_unit_i16(fwd_g.x));
    wf.write_i16(quantize_unit_i16(fwd_g.y));
    wf.write_i16(quantize_unit_i16(fwd_g.z));
    wf.write_u8(static_cast<u8>(fire_ev.projectile));
    for (auto& cl : clients_) {
        if (cl.active && cl.slot_index != shooter.slot_index) {
            cl.channel.queue_unreliable(wf.span());
        }
    }

    // Handle projectile & explosive weapons
    if (fire_ev.projectile != world::ProjectileKind::Hitscan || fire_ev.explosive) {
        const f32 speed = (fire_ev.projectile_speed > 1.0f) ? fire_ev.projectile_speed : 900.0f;
        const Vec3 vel_g{fwd_g.x * speed, fwd_g.y * speed, fwd_g.z * speed};
        const f32 proj_dmg = (fire_ev.damage_per_pellet > 0.0f) ? fire_ev.damage_per_pellet : 80.0f;
        const f32 splash_r = (fire_ev.splash_radius > 0.0f) ? fire_ev.splash_radius : 160.0f;

        BitWriter pe(48);
        pe.write_u8(static_cast<u8>(MsgType::ProjectileEvent));
        pe.write_u8(shooter.slot_index);
        pe.write_u8(static_cast<u8>(fire_ev.projectile));
        pe.write_vec3_coord(eye_g);
        pe.write_vec3_coord(vel_g);
        pe.write_f32(proj_dmg);
        pe.write_f32(splash_r);
        for (auto& cl : clients_) {
            if (cl.active) {
                cl.channel.queue_unreliable(pe.span());
            }
        }

        if (fire_ev.explosive) {
            const f32 trace_range = (fire_ev.range > 1.0f) ? fire_ev.range : 2048.0f;
            const Vec3 end_g{
                eye_g.x + fwd_g.x * trace_range,
                eye_g.y + fwd_g.y * trace_range,
                eye_g.z + fwd_g.z * trace_range
            };
            const auto world_tr = collision.trace_hull(eye_g, end_g, 0u);
            f32 impact_t = world_tr.fraction;
            for (u32 i = 0; i < config_.max_players; ++i) {
                const auto& cand = clients_[i];
                if (!cand.active || cand.dead || cand.spectating || cand.slot_index == shooter.slot_index) continue;
                const Vec3 pg = cand.move.origin_goldsrc();
                const f32 hz = cand.move.is_crouching() ? 18.0f : 36.0f;
                f32 ht = 1.0f;
                if (ray_intersects_aabb(eye_g, end_g,
                                        {pg.x - 18.0f, pg.y - 18.0f, pg.z - hz},
                                        {pg.x + 18.0f, pg.y + 18.0f, pg.z + hz}, ht) && ht < impact_t) {
                    impact_t = ht;
                }
            }
            const Vec3 impact_g{
                eye_g.x + (end_g.x - eye_g.x) * impact_t,
                eye_g.y + (end_g.y - eye_g.y) * impact_t,
                eye_g.z + (end_g.z - eye_g.z) * impact_t
            };

            for (u32 i = 0; i < config_.max_players; ++i) {
                auto& cand = clients_[i];
                if (!cand.active || cand.dead || cand.spectating) continue;
                const Vec3 pg = cand.move.origin_goldsrc();
                const f32 dx = pg.x - impact_g.x;
                const f32 dy = pg.y - impact_g.y;
                const f32 dz = pg.z - impact_g.z;
                const f32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (dist >= splash_r) continue;
                const f32 falloff = 1.0f - (dist / splash_r);
                u32 dmg_dealt = 0;
                bool killed = false;
                apply_damage(shooter, cand, proj_dmg * falloff, fire_ev.weapon, false, dmg_dealt, killed);
                if (dmg_dealt > 0u && cand.slot_index != shooter.slot_index) {
                    send_hit_confirm(shooter, cand.slot_index,
                                     static_cast<u8>(std::min<u32>(dmg_dealt, 255u)), killed, false);
                }
            }
            return;
        }
    }

    const f64 rewind_s = std::clamp(static_cast<f64>(shooter.channel.ping_ms()) * 0.0005, 0.0, 0.25);
    const f64 query_time = std::max(0.0, now_seconds - rewind_s);

    auto next_spread = [&]() -> f32 {
        shooter.spread_rng = shooter.spread_rng * 1664525u + 1013904223u;
        return (static_cast<f32>((shooter.spread_rng >> 8) & 0xFFFFu) / 32767.5f) - 1.0f;
    };

    std::array<u32, kMaxPlayers> dmg_per_victim{};
    std::array<bool, kMaxPlayers> killed_victim{};
    std::array<bool, kMaxPlayers> headshot_victim{};

    for (int p = 0; p < fire_ev.pellets; ++p) {
        const f32 sx = (fire_ev.pellets > 1 || fire_ev.spread > 0.0f) ? (next_spread() * fire_ev.spread) : 0.0f;
        const f32 sy = (fire_ev.pellets > 1 || fire_ev.spread > 0.0f) ? (next_spread() * fire_ev.spread) : 0.0f;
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
        bool best_headshot = false;

        for (u32 i = 0; i < config_.max_players; ++i) {
            auto& cand = clients_[i];
            if (!cand.active || cand.dead || cand.spectating || cand.slot_index == shooter.slot_index) continue;
            const PosSample sampled = sample_lag_comp_origin(cand, query_time);
            const Vec3 pos_g = sampled.origin_goldsrc;
            const f32 hz = sampled.crouching ? 18.0f : 36.0f;
            const Vec3 mn{pos_g.x - 18.0f, pos_g.y - 18.0f, pos_g.z - hz};
            const Vec3 mx{pos_g.x + 18.0f, pos_g.y + 18.0f, pos_g.z + hz};
            f32 hit_t = 1.0f;
            if (ray_intersects_aabb(eye_g, end_g, mn, mx, hit_t) && hit_t < best_t) {
                best_t = hit_t;
                victim = &cand;
                const f32 hit_z = eye_g.z + (end_g.z - eye_g.z) * hit_t;
                const f32 head_thresh = pos_g.z + (sampled.crouching ? 8.0f : 20.0f);
                best_headshot = (hit_z >= head_thresh);
            }
        }

        const PlayerNetState* bot_victim = nullptr;
        for (const auto& bs : bot_states_) {
            if (!bs.active || (bs.flags & kStateAlive) == 0u) continue;
            const bool crouch = (bs.flags & kStateCrouch) != 0u;
            const f32 hz = crouch ? 18.0f : 36.0f;
            const Vec3 pos_g = bs.origin_goldsrc;
            const Vec3 mn{pos_g.x - 18.0f, pos_g.y - 18.0f, pos_g.z - hz};
            const Vec3 mx{pos_g.x + 18.0f, pos_g.y + 18.0f, pos_g.z + hz};
            f32 hit_t = 1.0f;
            if (ray_intersects_aabb(eye_g, end_g, mn, mx, hit_t) && hit_t < best_t) {
                best_t = hit_t;
                victim = nullptr;
                bot_victim = &bs;
                const f32 hit_z = eye_g.z + (end_g.z - eye_g.z) * hit_t;
                const f32 head_thresh = pos_g.z + (crouch ? 8.0f : 20.0f);
                best_headshot = (hit_z >= head_thresh);
            }
        }

        if (victim != nullptr) {
            u32 dmg = 0;
            bool killed = false;
            apply_damage(shooter, *victim, fire_ev.damage_per_pellet, fire_ev.weapon, best_headshot, dmg, killed);
            if (dmg > 0u) {
                dmg_per_victim[victim->slot_index] += dmg;
                killed_victim[victim->slot_index] = killed_victim[victim->slot_index] || killed;
                headshot_victim[victim->slot_index] = headshot_victim[victim->slot_index] || best_headshot;
            }
        } else if (bot_victim != nullptr) {
            const f32 hit_dmg = fire_ev.damage_per_pellet * (best_headshot ? 2.5f : 1.0f);
            const Vec3 hit_pos_g{
                eye_g.x + (end_g.x - eye_g.x) * best_t,
                eye_g.y + (end_g.y - eye_g.y) * best_t,
                eye_g.z + (end_g.z - eye_g.z) * best_t
            };
            const i32 bot_id = (bot_victim->slot >= kBotSlotBase)
                ? static_cast<i32>(bot_victim->slot - kBotSlotBase)
                : static_cast<i32>(bot_victim->slot);
            bot_hit_events_.push_back({bot_id, shooter.slot_index, hit_dmg, best_headshot,
                                       static_cast<u8>(fire_ev.weapon), hit_pos_g});
            const bool killed = (hit_dmg >= static_cast<f32>(bot_victim->health));
            send_hit_confirm(shooter, bot_victim->slot,
                             static_cast<u8>(std::min<u32>(static_cast<u32>(std::ceil(hit_dmg)), 255u)),
                             killed, best_headshot);
        }
    }

    for (u8 i = 0; i < static_cast<u8>(config_.max_players); ++i) {
        if (dmg_per_victim[i] > 0u) {
            send_hit_confirm(shooter, i,
                             static_cast<u8>(std::min<u32>(dmg_per_victim[i], 255u)),
                             killed_victim[i], headshot_victim[i]);
        }
    }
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
                if (!r.ok()) break;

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
                    if (cl.respawn_timer <= 0.0f && (buttons & (kBtnJump | kBtnFire)) != 0u) {
                        spawn_player(cl);
                    }
                    break;
                }

                if (weapon_id < static_cast<u8>(world::WeaponId::Count)) {
                    cl.weapons.select_weapon(static_cast<world::WeaponId>(weapon_id));
                }

                physics::MoveCommand mc{};
                mc.forward = std::clamp(fwd, -1.0f, 1.0f);
                mc.right = std::clamp(right, -1.0f, 1.0f);
                mc.up = std::clamp(up, -1.0f, 1.0f);
                mc.yaw = yaw;
                mc.pitch = pitch;
                mc.jump = (buttons & kBtnJump) != 0u;
                mc.crouch = (buttons & kBtnCrouch) != 0u;
                mc.use = (buttons & kBtnUse) != 0u;
                mc.fire = (buttons & kBtnFire) != 0u;
                mc.alt_fire = (buttons & kBtnAltFire) != 0u;
                mc.reload = (buttons & kBtnReload) != 0u;
                mc.sprint = (buttons & kBtnSprint) != 0u;

                cl.move.step(collision, mc, cmd_dt);
                if (cl.history.size() != ClientSlot::kHistorySize) {
                    cl.history.assign(ClientSlot::kHistorySize, PosSample{});
                }
                cl.history[cl.history_cursor % cl.history.size()] = PosSample{
                    now_seconds, cl.move.origin_goldsrc(), cl.move.is_crouching()
                };
                ++cl.history_cursor;

                world::WeaponFireEvent fire_ev{};
                std::string aux;
                if (cl.weapons.step(mc.fire, mc.reload, cl.move.horizontal_speed_ups(),
                                    cl.move.is_on_ground(), cmd_dt, fire_ev, aux, mc.alt_fire)) {
                    resolve_hitscan(cl, collision, fire_ev, now_seconds);
                }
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
                        broadcast_chat(cl.slot_index, cl.name, text, team_only, cl.team);
                    }
                }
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
                    if (config_.game_mode == GameMode::TeamDeathmatch) {
                        cl.team = (requested == TeamId::Blue) ? TeamId::Blue : TeamId::Red;
                    } else {
                        cl.team = TeamId::None;
                    }
                    cl.spectating = false;
                    spawn_player(cl);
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
                        if (config_.game_mode == GameMode::TeamDeathmatch &&
                            (cl.team == TeamId::None || cl.team == TeamId::Spectator)) {
                            cl.team = pick_balanced_team();
                        }
                        spawn_player(cl);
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
                broadcast_chat(255u, "SERVER", name + " disconnected");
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
        NetAddress src{};
        const auto n_opt = socket_.try_recv_from(src, buf);
        if (!n_opt) break;
        const std::size_t n = *n_opt;
        if (n == 0u) continue;

        if (n >= 4u) {
            u32 magic = 0;
            std::memcpy(&magic, buf.data(), sizeof(magic));
            if (magic == kOobMagic) {
                handle_oob_packet(src, std::span<const u8>(buf.data(), n), now_seconds);
                continue;
            }
        }

        for (u32 slot = 0; slot < config_.max_players; ++slot) {
            auto& cl = clients_[slot];
            if (cl.active && cl.address == src) {
                if (cl.channel.process_packet(std::span<const u8>(buf.data(), n), now_seconds, payload)) {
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
    st.weapon_id = static_cast<u8>(cl.weapons.active_weapon());
    st.flags = 0u;
    if (!cl.dead && !cl.spectating) st.flags |= kStateAlive;
    if (cl.move.is_crouching()) st.flags |= kStateCrouch;
    if (cl.move.is_on_ground()) st.flags |= kStateOnGround;
    if (cl.weapons.muzzle_flash_active()) st.flags |= kStateFiring;
    if (cl.weapons.is_reloading()) st.flags |= kStateReload;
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

    // Pre-serialize NPC snapshot once if any NPCs are present (Co-op sync)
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

    // Pre-serialize server bot snapshot (virtual slot IDs >= kBotSlotBase, zero collision with human slots 0..15)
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

        // Replicate interactive world brush entities (func_door, func_button, func_breakable, func_plat)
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
            if (!config_.map_cycle.empty()) {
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
        if (config_.game_mode == GameMode::TeamDeathmatch) {
            if (match_state_.red_score >= config_.frag_limit) {
                triggered_end = true;
                winner = "Red Team";
            } else if (match_state_.blue_score >= config_.frag_limit) {
                triggered_end = true;
                winner = "Blue Team";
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
            if (config_.game_mode == GameMode::TeamDeathmatch) {
                if (match_state_.red_score > match_state_.blue_score) winner = "Red Team";
                else if (match_state_.blue_score > match_state_.red_score) winner = "Blue Team";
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

    // Periodic 1 Hz MatchState broadcast
    if ((now_seconds - last_match_state_broadcast_) >= 1.0) {
        last_match_state_broadcast_ = now_seconds;
        broadcast_match_state();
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
    if (!config_.lan_only && config_.master_address.ipv4_host != 0u && config_.master_address.port != 0u &&
        (now_seconds - last_master_heartbeat_) >= 30.0) {
        last_master_heartbeat_ = now_seconds;
        BitWriter hb(64);
        hb.write_u32(kGsrRelayMagic);
        hb.write_u8(static_cast<u8>(RelayMsgType::MasterHeartbeat));
        hb.write_u16(socket_.local_port());
        hb.write_string(config_.game_dir.empty() ? "valve" : config_.game_dir, 32);
        (void)socket_.send_to(config_.master_address, hb.span());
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
    check_match_rules(dt, now_seconds);

    // Timeout inactive clients (> 15 seconds without packet) & auto-respawn dead players
    for (u32 i = 0; i < config_.max_players; ++i) {
        auto& cl = clients_[i];
        if (!cl.active) continue;
        if (cl.dead && !cl.spectating && !match_state_.intermission) {
            cl.respawn_timer -= dt;
            if (cl.respawn_timer <= 0.0f) {
                spawn_player(cl);
            }
        }
        if ((now_seconds - cl.channel.last_received_time()) > 15.0) {
            const std::string name = cl.name;
            cl.active = false;
            broadcast_chat(255u, "SERVER", name + " timed out");
        }
    }

    const f64 snap_interval = 1.0 / static_cast<f64>(std::clamp(config_.updaterate, 10.0f, config_.tickrate));
    if ((now_seconds - last_snapshot_time_) >= snap_interval) {
        last_snapshot_time_ = now_seconds;
        broadcast_snapshots(now_seconds);
    }
}

} // namespace gsr::net
