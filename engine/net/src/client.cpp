#include "gsr/net/client.hpp"

#include "gsr/core/log.hpp"
#include "gsr/net/bitbuf.hpp"
#include "gsr/net/invite_code.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>

namespace gsr::net {

namespace {

constexpr f64 kConnectTimeoutS = 12.0;
constexpr f64 kLanScanSeconds = 2.0;

f32 lerp_angle(f32 a, f32 b, f32 t) noexcept {
    constexpr f32 kTwoPi = 6.28318530717958647692f;
    const f32 diff = std::remainder(b - a, kTwoPi);
    return a + diff * t;
}

bool is_safe_map_name(std::string_view name) noexcept {
    return !sanitize_download_map_basename(name).empty();
}

Vec3 hermite_vec3(Vec3 p0, Vec3 v0, Vec3 p1, Vec3 v1, f32 dt, f32 t) noexcept {
    const f32 t2 = t * t;
    const f32 t3 = t2 * t;
    const f32 h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
    const f32 h10 = t3 - 2.0f * t2 + t;
    const f32 h01 = -2.0f * t3 + 3.0f * t2;
    const f32 h11 = t3 - t2;
    return {
        h00 * p0.x + h10 * (v0.x * dt) + h01 * p1.x + h11 * (v1.x * dt),
        h00 * p0.y + h10 * (v0.y * dt) + h01 * p1.y + h11 * (v1.y * dt),
        h00 * p0.z + h10 * (v0.z * dt) + h01 * p1.z + h11 * (v1.z * dt)
    };
}

} // namespace

NetClient::NetClient() {
    curr_players_.resize(kMaxPlayers);
    pred_ring_.resize(kPredRingSize);
    snap_ring_.reserve(kSnapRingSize);
}

Result<bool> NetClient::connect(
    const NetAddress& server_addr,
    std::string player_name,
    f64 now_seconds,
    std::string password,
    std::string player_model
) {
    disconnect();

    if (!server_addr.valid()) {
        return Error{"Invalid server address"};
    }
    auto sock_res = socket_.open_ephemeral(true);
    if (!sock_res) {
        return sock_res.error();
    }

    server_addr_ = server_addr;
    using_relay_tunnel_ = force_relay_tunnel_ && relay_addr_.valid();
    has_stun_reflexive_ = false;
    stun_reflexive_addr_ = {};
    player_name_ = player_name.empty() ? "Freeman" : std::move(player_name);
    player_password_ = std::move(password);
    player_model_ = player_model.empty() ? "gordon" : std::move(player_model);
    state_ = ClientConnState::Connecting;
    reject_reason_.clear();
    challenge_token_ = 0;
    challenge_received_ = false;
    connect_retries_ = 0;
    connect_start_time_ = now_seconds;
    out_cmd_seq_ = 0;
    last_snap_seq_ = 0;
    last_acked_cmd_ = 0;
    snapshots_received_ = 0;
    has_unreconciled_snap_ = false;
    smooth_err_goldsrc_ = {};
    curr_players_.assign(kMaxPlayers, PlayerNetState{});
    snap_ring_.clear();
    pred_ring_.assign(kPredRingSize, PredictedCmd{});

    server_map_crc32_ = 0;
    server_map_size_ = 0;
    server_allow_download_ = false;
    server_download_url_.clear();
    cancel_map_download();

    match_state_ = MatchNetState{};
    cs_round_state_ = CsRoundNetState{};
    latest_loadout_sync_.reset();
    pickup_events_.clear();
    spray_events_.clear();
    map_change_event_.reset();
    chat_events_.clear();
    kill_events_.clear();
    weapon_events_.clear();
    hit_confirm_events_.clear();
    projectile_events_.clear();
    npc_states_.clear();
    has_npc_states_ = false;
    bot_states_.clear();
    rcon_replies_.clear();
    world_entity_states_.clear();
    has_world_entity_states_ = false;

    bw_window_start_ = now_seconds;
    bw_last_bytes_in_ = 0;
    bw_last_bytes_out_ = 0;
    bw_last_snaps_ = 0;
    in_kbps_ = 0.0f;
    out_kbps_ = 0.0f;
    snap_rate_hz_ = 20.0f;

    voice_encode_state_ = {};
    voice_out_seq_ = 0;
    last_poll_time_ = now_seconds;
    incoming_voice_.clear();
    speaker_activity_.fill(0.0f);
    voice_last_seq_.fill(0);
    voice_has_seq_.fill(false);

    channel_.reset(server_addr_, now_seconds);
    channel_.set_relay_tunnel(relay_addr_, using_relay_tunnel_);
    send_stun_and_hole_punch();
    send_challenge_request(now_seconds);
    core::log_info("NetClient", "Connecting to " + server_addr_.to_string() + " as '" + player_name_ + "'...");
    return true;
}

void NetClient::disconnect() {
    if (state_ != ClientConnState::Disconnected && socket_.is_open() && server_addr_.valid()) {
        BitWriter bye(16);
        bye.write_u32(kOobMagic);
        bye.write_u8(static_cast<u8>(OobType::C2S_Disconnect));
        bye.write_u32(challenge_token_);
        (void)send_raw_to_server(bye.span());
    }
    socket_.close();
    state_ = ClientConnState::Disconnected;
    using_relay_tunnel_ = false;
    has_unreconciled_snap_ = false;
    challenge_received_ = false;
    challenge_token_ = 0;
    cancel_map_download();
    voice_encode_state_ = {};
    voice_out_seq_ = 0;
    incoming_voice_.clear();
    speaker_activity_.fill(0.0f);
    voice_last_seq_.fill(0);
    voice_has_seq_.fill(false);
}

void NetClient::set_interp_delay(f32 sec) noexcept {
    if (!std::isfinite(sec)) return;
    interp_delay_ = std::clamp(sec, 0.01f, 0.25f);
}

void NetClient::send_challenge_request(f64 now_seconds) {
    BitWriter pkt(16);
    pkt.write_u32(kOobMagic);
    pkt.write_u8(static_cast<u8>(OobType::C2S_GetChallenge));
    (void)send_raw_to_server(pkt.span());
    last_connect_attempt_ = now_seconds;
}

void NetClient::send_connect_handshake(f64 now_seconds) {
    BitWriter pkt(128);
    pkt.write_u32(kOobMagic);
    pkt.write_u8(static_cast<u8>(OobType::C2S_Connect));
    pkt.write_u8(kGsrProtocolVersion);
    pkt.write_string(player_name_, 32);
    pkt.write_u32(challenge_token_);
    pkt.write_string(player_password_, 64);
    pkt.write_string(player_model_, 32);
    (void)send_raw_to_server(pkt.span());
    last_connect_attempt_ = now_seconds;
}

void NetClient::send_chat(std::string_view text, bool team_only) {
    if (state_ != ClientConnState::Connected || text.empty()) return;
    BitWriter w(192);
    w.write_u8(static_cast<u8>(MsgType::Chat));
    w.write_string(text, 160);
    w.write_u8(team_only ? 1u : 0u);
    channel_.queue_reliable(w.span());
}

void NetClient::send_team_select(TeamId team) {
    if (state_ != ClientConnState::Connected) return;
    BitWriter w(8);
    w.write_u8(static_cast<u8>(MsgType::TeamSelect));
    w.write_u8(static_cast<u8>(team));
    channel_.queue_reliable(w.span());
}

void NetClient::send_spectate(bool enabled) {
    if (state_ != ClientConnState::Connected) return;
    BitWriter w(8);
    w.write_u8(static_cast<u8>(MsgType::Spectate));
    w.write_u8(enabled ? 1u : 0u);
    channel_.queue_reliable(w.span());
}

void NetClient::send_buy_request(BuyActionKind kind, std::string_view classname) {
    if (state_ != ClientConnState::Connected) return;
    BitWriter w(48);
    w.write_u8(static_cast<u8>(MsgType::BuyRequest));
    w.write_u8(static_cast<u8>(kind));
    w.write_string(classname, 32);
    channel_.queue_reliable(w.span());
}

void NetClient::send_rcon(std::string_view password, std::string_view cmd) {
    if (!socket_.is_open() || !server_addr_.valid() || cmd.empty()) return;
    BitWriter pkt(256);
    pkt.write_u32(kOobMagic);
    pkt.write_u8(static_cast<u8>(OobType::C2S_Rcon));
    pkt.write_string(password, 64);
    pkt.write_string(cmd, 180);
    (void)send_raw_to_server(pkt.span());
}

void NetClient::send_voice_pcm(std::span<const i16> pcm_16k) {
    if (state_ != ClientConnState::Connected || pcm_16k.empty()) return;

    std::size_t offset = 0u;
    while (offset < pcm_16k.size()) {
        const std::size_t chunk_len = std::min(kVoiceFrameSamples, pcm_16k.size() - offset);
        const std::span<const i16> chunk = pcm_16k.subspan(offset, chunk_len);
        const std::vector<u8> encoded = encode_voice_adpcm(chunk, voice_encode_state_);

        BitWriter w(6u + encoded.size());
        w.write_u8(static_cast<u8>(MsgType::VoiceData));
        w.write_u8(local_slot_);
        w.write_u16(++voice_out_seq_);
        w.write_u16(static_cast<u16>(chunk_len));
        w.write_bytes(encoded);
        channel_.queue_unreliable(w.span());
        offset += chunk_len;
    }
    channel_.transmit(socket_, last_poll_time_);
}

void NetClient::tick(f32 dt) noexcept {
    if (!(dt > 0.0f) || !std::isfinite(dt)) return;
    for (f32& timer : speaker_activity_) {
        if (timer > 0.0f) {
            timer = std::max(0.0f, timer - dt);
        }
    }
}

void NetClient::send_user_cmd(const physics::MoveCommand& cmd, u8 weapon_id, f32 dt, f64 now_seconds,
                              std::optional<Vec3> predicted_origin_goldsrc) {
    last_poll_time_ = now_seconds;
    if (state_ == ClientConnState::Connecting) {
        if ((now_seconds - last_connect_attempt_) >= 0.45) {
            ++connect_retries_;
            if (!using_relay_tunnel_ && connect_retries_ >= 2u && relay_addr_.valid()) {
                using_relay_tunnel_ = true;
                channel_.set_relay_tunnel(relay_addr_, true);
            }
            if (challenge_received_) {
                send_connect_handshake(now_seconds);
            } else {
                send_challenge_request(now_seconds);
            }
        }
        return;
    }
    if (state_ != ClientConnState::Connected) return;

    const u32 seq = ++out_cmd_seq_;
    const f32 clamped_dt = std::clamp(dt, 0.001f, 0.05f);
    if (pred_ring_.size() != kPredRingSize) {
        pred_ring_.resize(kPredRingSize);
    }
    pred_ring_[seq % pred_ring_.size()] = PredictedCmd{
        seq, cmd, clamped_dt,
        predicted_origin_goldsrc.value_or(Vec3{}),
        predicted_origin_goldsrc.has_value()
    };

    u8 buttons = 0;
    if (cmd.jump) buttons |= kBtnJump;
    if (cmd.crouch) buttons |= kBtnCrouch;
    if (cmd.use) buttons |= kBtnUse;
    if (cmd.fire) buttons |= kBtnFire;
    if (cmd.reload) buttons |= kBtnReload;
    if (cmd.sprint) buttons |= kBtnSprint;
    if (cmd.alt_fire) buttons |= kBtnAltFire;

    const u8 interp_ms = static_cast<u8>(std::clamp<long>(std::lround(interp_delay_ * 1000.0f), 10L, 250L));

    BitWriter w(36);
    w.write_u8(static_cast<u8>(MsgType::UserCmd));
    w.write_u32(seq);
    w.write_u32(last_snap_seq_);
    w.write_i16(static_cast<i16>(std::lround(std::clamp(cmd.forward, -1.0f, 1.0f) * 1000.0f)));
    w.write_i16(static_cast<i16>(std::lround(std::clamp(cmd.right, -1.0f, 1.0f) * 1000.0f)));
    w.write_i16(static_cast<i16>(std::lround(std::clamp(cmd.up, -1.0f, 1.0f) * 1000.0f)));
    w.write_angle16(cmd.yaw);
    w.write_angle16(cmd.pitch);
    w.write_u8(buttons);
    w.write_u8(weapon_id);
    w.write_u16(static_cast<u16>(std::lround(clamped_dt * 1000.0f)));
    w.write_u8(interp_ms);

    channel_.queue_unreliable(w.span());
    channel_.transmit(socket_, now_seconds);
    update_bandwidth_stats(now_seconds);
}

void NetClient::handle_oob(std::span<const u8> data, f64 now_seconds) {
    if (data.size() < 5u) return;
    const u8 type = data[4];
    BitReader r(data.subspan(5));

    if (type == static_cast<u8>(OobType::S2C_Challenge)) {
        if (state_ != ClientConnState::Connecting) return;
        const u32 token = r.read_u32();
        if (!r.ok()) return;
        challenge_token_ = token;
        challenge_received_ = true;
        send_connect_handshake(now_seconds);
        return;
    }

    if (type == static_cast<u8>(OobType::S2C_Accept)) {
        if (state_ != ClientConnState::Connecting) return;
        const u8 slot = r.read_u8();
        const u8 maxp = r.read_u8();
        const u16 tick = r.read_u16();
        std::string map = r.read_string();
        std::string host = r.read_string();
        if (!r.ok() || slot >= kMaxPlayers) return;

        if (r.remaining() >= 2u) {
            const u8 gm = r.read_u8();
            const u8 tm = r.read_u8();
            if (r.ok()) {
                match_state_.game_mode = static_cast<GameMode>(gm);
                if (curr_players_.size() == kMaxPlayers) {
                    curr_players_[slot].team = static_cast<TeamId>(tm);
                }
            }
        }

        if (r.remaining() >= 10u) {
            const u32 mcrc = r.read_u32();
            const u32 msize = r.read_u32();
            const u8 allow_dl = r.read_u8();
            std::string dl_url = r.read_string();
            if (r.ok()) {
                server_map_crc32_ = mcrc;
                server_map_size_ = msize;
                server_allow_download_ = (allow_dl != 0u);
                server_download_url_ = std::move(dl_url);
            }
        }

        local_slot_ = slot;
        max_players_ = maxp;
        server_tickrate_ = tick;
        server_map_ = std::move(map);
        server_hostname_ = std::move(host);
        state_ = ClientConnState::Connected;
        channel_.reset(server_addr_, now_seconds);
        channel_.set_relay_tunnel(relay_addr_, using_relay_tunnel_);
        bw_window_start_ = now_seconds;
        bw_last_bytes_in_ = 0;
        bw_last_bytes_out_ = 0;
        bw_last_snaps_ = 0;
        core::log_info("NetClient", "Connected to '" + server_hostname_ + "' (slot=" +
                                        std::to_string(local_slot_) + ", map=" + server_map_ +
                                        (using_relay_tunnel_ ? ", via relay" : "") + ")");
        return;
    }

    if (type == static_cast<u8>(OobType::S2C_Reject)) {
        if (state_ != ClientConnState::Connecting) return;
        reject_reason_ = r.read_string();
        core::log_warn("NetClient", "Connection rejected: " + reject_reason_);
        disconnect();
        return;
    }

    if (type == static_cast<u8>(OobType::S2C_RconReply)) {
        std::string reply = r.read_string();
        if (r.ok()) {
            rcon_replies_.push_back(std::move(reply));
        }
        return;
    }
}

void NetClient::handle_payload(std::span<const u8> payload, f64 now_seconds) {
    BitReader r(payload);
    while (r.remaining() > 0 && r.ok()) {
        const auto msg = static_cast<MsgType>(r.read_u8());
        if (!r.ok()) break;

        switch (msg) {
            case MsgType::Snapshot: {
                const u32 snap_seq = r.read_u32();
                const u32 ack_cmd = r.read_u32();
                const f32 srv_time = r.read_f32();
                const u8 is_full = r.read_u8();
                const u32 baseline_seq = r.read_u32();
                const u8 count = r.read_u8();
                if (!r.ok() || count > kMaxPlayers) return;

                const bool is_stale = (last_snap_seq_ != 0u && static_cast<i32>(snap_seq - last_snap_seq_) <= 0);

                const TimedSnapshot* base_snap = nullptr;
                if (is_full == 0u) {
                    for (const auto& s : snap_ring_) {
                        if (s.seq == baseline_seq) {
                            base_snap = &s;
                            break;
                        }
                    }
                }

                std::vector<PlayerNetState> next_players = (base_snap != nullptr) ? base_snap->players : curr_players_;
                if (next_players.size() != kMaxPlayers) {
                    next_players.resize(kMaxPlayers);
                }
                if (is_full != 0u) {
                    for (auto& p : next_players) p.active = false;
                }

                for (u8 i = 0; i < count; ++i) {
                    const u8 slot = r.read_u8();
                    const u8 active = r.read_u8();
                    if (!r.ok() || slot >= kMaxPlayers) return;

                    auto& dst = next_players[slot];
                    dst.slot = slot;
                    dst.active = (active != 0u);
                    if (dst.active) {
                        dst.origin_goldsrc = r.read_vec3_coord();
                        dst.velocity_goldsrc = r.read_vec3_coord();
                        dst.yaw = r.read_angle16();
                        dst.pitch = r.read_angle16();
                        dst.health = r.read_u8();
                        dst.armor = r.read_u8();
                        dst.weapon_id = r.read_u8();
                        dst.flags = r.read_u8();
                        dst.frags = r.read_i16();
                        dst.deaths = r.read_i16();
                        dst.ping_ms = r.read_u16();
                        dst.team = static_cast<TeamId>(r.read_u8());
                        const u8 has_name = r.read_u8();
                        if (has_name != 0u) {
                            dst.name = r.read_string();
                        }
                        const u8 has_model = r.read_u8();
                        if (has_model != 0u) {
                            dst.model_name = r.read_string();
                        }
                    }
                    if (!r.ok()) return;
                }

                const u16 ent_count = r.read_u16();
                if (!r.ok() || ent_count > 256u) {
                    return;
                }
                std::vector<WorldEntityNetState> next_world_ents;
                next_world_ents.reserve(ent_count);
                for (u16 ei = 0; ei < ent_count; ++ei) {
                    WorldEntityNetState we{};
                    we.entity_index = r.read_u16();
                    we.state = r.read_u8();
                    we.flags = r.read_u8();
                    we.progress_q8 = r.read_u8();
                    if (!r.ok()) return;
                    next_world_ents.push_back(we);
                }

                if (is_stale || (is_full == 0u && base_snap == nullptr)) {
                    break;
                }

                for (u32 slot = 0; slot < kMaxPlayers; ++slot) {
                    const bool was_active = curr_players_[slot].active;
                    const bool now_active = next_players[slot].active;
                    const bool name_changed = was_active && now_active &&
                                              curr_players_[slot].name != next_players[slot].name;
                    if (!now_active || !was_active || name_changed) {
                        voice_has_seq_[slot] = false;
                        voice_last_seq_[slot] = 0u;
                        if (!now_active || name_changed) {
                            speaker_activity_[slot] = 0.0f;
                        }
                    }
                }

                curr_players_ = next_players;
                if (snap_ring_.size() >= kSnapRingSize) {
                    snap_ring_.erase(snap_ring_.begin());
                }
                snap_ring_.push_back(TimedSnapshot{snap_seq, now_seconds, srv_time, std::move(next_players)});

                last_snap_seq_ = snap_seq;
                last_acked_cmd_ = ack_cmd;
                ++snapshots_received_;
                world_entity_states_ = std::move(next_world_ents);
                if (!world_entity_states_.empty()) {
                    has_world_entity_states_ = true;
                }
                has_unreconciled_snap_ = true;
                break;
            }
            case MsgType::Chat: {
                ChatMessageEvent ev{};
                ev.sender_slot = r.read_u8();
                ev.sender_name = r.read_string();
                ev.text = r.read_string();
                const u8 cflags = r.read_u8();
                ev.team_only = (cflags & kChatFlagTeamOnly) != 0u;
                ev.sender_dead = (cflags & kChatFlagSenderDead) != 0u;
                ev.sender_spectating = (cflags & kChatFlagSenderSpec) != 0u;
                ev.is_cs_mode = (cflags & kChatFlagCsMode) != 0u;
                ev.sender_team = static_cast<TeamId>(r.read_u8());
                if (r.ok()) chat_events_.push_back(std::move(ev));
                break;
            }
            case MsgType::KillEvent: {
                KillFeedEvent ev{};
                ev.killer_slot = r.read_u8();
                ev.victim_slot = r.read_u8();
                ev.weapon_id = r.read_u8();
                ev.killer_name = r.read_string();
                ev.victim_name = r.read_string();
                ev.headshot = (r.read_u8() != 0u);
                if (r.ok()) kill_events_.push_back(std::move(ev));
                break;
            }
            case MsgType::WeaponFire: {
                RemoteWeaponFireEvent ev{};
                ev.shooter_slot = r.read_u8();
                ev.weapon_id = r.read_u8();
                ev.origin_yup = r.read_vec3_coord();
                const u8 fire_flags = r.read_u8();
                ev.alt_fire = (fire_flags & 1u) != 0u;
                ev.silenced = (fire_flags & 2u) != 0u;
                constexpr f32 kInvDirScale = 1.0f / 16384.0f;
                ev.dir_goldsrc.x = static_cast<f32>(r.read_i16()) * kInvDirScale;
                ev.dir_goldsrc.y = static_cast<f32>(r.read_i16()) * kInvDirScale;
                ev.dir_goldsrc.z = static_cast<f32>(r.read_i16()) * kInvDirScale;
                ev.projectile_kind = r.read_u8();
                if (r.ok()) weapon_events_.push_back(ev);
                break;
            }
            case MsgType::MapChange: {
                MapChangeEvent ev{};
                ev.map_name = r.read_string();
                ev.map_crc32 = r.read_u32();
                ev.map_size_bytes = r.read_u32();
                ev.allow_download = (r.read_u8() != 0u);
                ev.download_url = r.read_string();
                if (r.ok() && is_safe_map_name(ev.map_name)) {
                    server_map_ = ev.map_name;
                    server_map_crc32_ = ev.map_crc32;
                    server_map_size_ = ev.map_size_bytes;
                    server_allow_download_ = ev.allow_download;
                    server_download_url_ = ev.download_url;
                    cancel_map_download();
                    map_change_event_ = std::move(ev);
                }
                break;
            }
            case MsgType::MatchState: {
                MatchNetState ms{};
                ms.game_mode = static_cast<GameMode>(r.read_u8());
                ms.time_remaining_s = r.read_f32();
                ms.frag_limit = r.read_i16();
                ms.red_score = r.read_i16();
                ms.blue_score = r.read_i16();
                const u8 ms_flags = r.read_u8();
                ms.intermission = (ms_flags & 1u) != 0u;
                ms.allow_sprint = (ms_flags & 2u) != 0u;
                ms.winner_name = r.read_string();
                if (r.ok()) {
                    match_state_ = std::move(ms);
                }
                break;
            }
            case MsgType::LoadoutSync: {
                NetLoadoutSync ls{};
                ls.money = r.read_u16();
                ls.armor = r.read_u8();
                ls.equip_flags = r.read_u8();
                ls.active_weapon_id = r.read_u8();
                const u8 cnt = r.read_u8();
                if (!r.ok() || cnt > 48u) return;
                ls.weapons.reserve(cnt);
                for (u8 i = 0; i < cnt; ++i) {
                    NetOwnedWeaponSlot sl{};
                    sl.net_weapon_id = r.read_u8();
                    sl.clip = r.read_i16();
                    sl.reserve = r.read_i16();
                    sl.alt_flags = r.read_u8();
                    if (!r.ok()) return;
                    ls.weapons.push_back(sl);
                }
                latest_loadout_sync_ = std::move(ls);
                break;
            }
            case MsgType::CsRoundState: {
                CsRoundNetState rs{};
                rs.phase = static_cast<CsNetRoundPhase>(r.read_u8());
                rs.phase_timer_s = r.read_f32();
                rs.t_wins = r.read_u16();
                rs.ct_wins = r.read_u16();
                rs.bomb_planted = (r.read_u8() != 0u);
                rs.bomb_timer_s = r.read_f32();
                rs.winner_team = r.read_u8();
                rs.bomb_pos_goldsrc = r.read_vec3_coord();
                if (r.ok()) {
                    cs_round_state_ = rs;
                }
                break;
            }
            case MsgType::PickupState: {
                const u16 cnt = r.read_u16();
                if (!r.ok() || cnt > 512u) return;
                for (u16 i = 0; i < cnt; ++i) {
                    ServerPickupNetEvent pe{};
                    pe.pickup_index = r.read_u16();
                    pe.available = (r.read_u8() != 0u);
                    if (!r.ok()) return;
                    pickup_events_.push_back(pe);
                }
                break;
            }
            case MsgType::SprayEvent: {
                SprayNetEvent se{};
                se.sender_slot = r.read_u8();
                se.logo_id = static_cast<u8>(r.read_u8() & 3u);
                se.pos_goldsrc = r.read_vec3_coord();
                se.normal_goldsrc = r.read_vec3_coord();
                if (!r.ok()) return;
                spray_events_.push_back(se);
                break;
            }
            case MsgType::MapChunkData: {
                const u32 chunk_idx = r.read_u32();
                const u32 total_bytes = r.read_u32();
                const u32 crc = r.read_u32();
                const u16 len = r.read_u16();
                if (!r.ok() || len > kMapDownloadChunkBytes) return;
                const auto bytes = r.read_bytes(len);
                if (!r.ok()) return;
                handle_map_chunk_data(chunk_idx, total_bytes, crc, bytes);
                break;
            }
            case MsgType::ProjectileEvent: {
                NetProjectileEvent pe{};
                pe.shooter_slot = r.read_u8();
                pe.projectile_kind = r.read_u8();
                pe.origin_goldsrc = r.read_vec3_coord();
                pe.velocity_goldsrc = r.read_vec3_coord();
                pe.damage = r.read_f32();
                pe.splash_radius = r.read_f32();
                if (r.ok()) {
                    projectile_events_.push_back(pe);
                }
                break;
            }
            case MsgType::HitConfirm: {
                HitConfirmEvent hc{};
                hc.victim_slot = r.read_u8();
                hc.damage = r.read_u8();
                const u8 flags = r.read_u8();
                hc.killed = (flags & 1u) != 0u;
                hc.headshot = (flags & 2u) != 0u;
                if (r.ok()) {
                    hit_confirm_events_.push_back(hc);
                }
                break;
            }
            case MsgType::NpcSnapshot: {
                const u16 count = r.read_u16();
                if (!r.ok() || count > 256u) return;
                std::vector<NpcNetState> next_npcs;
                next_npcs.reserve(count);
                for (u16 i = 0; i < count; ++i) {
                    NpcNetState ns{};
                    ns.id = r.read_i32();
                    ns.origin_goldsrc = r.read_vec3_coord();
                    ns.yaw = r.read_angle16();
                    ns.health = r.read_u16();
                    ns.alive = r.read_u8();
                    ns.state = r.read_u8();
                    if (!r.ok()) return;
                    next_npcs.push_back(ns);
                }
                npc_states_ = std::move(next_npcs);
                has_npc_states_ = true;
                break;
            }
            case MsgType::BotSnapshot: {
                const u8 count = r.read_u8();
                if (!r.ok() || count > 31u) return;
                std::vector<PlayerNetState> next_bots;
                next_bots.reserve(count);
                for (u8 i = 0; i < count; ++i) {
                    PlayerNetState bs{};
                    bs.slot = r.read_u8();
                    bs.active = (r.read_u8() != 0u);
                    bs.origin_goldsrc = r.read_vec3_coord();
                    bs.yaw = r.read_angle16();
                    bs.pitch = r.read_angle16();
                    bs.health = r.read_u8();
                    bs.armor = r.read_u8();
                    bs.weapon_id = r.read_u8();
                    bs.flags = r.read_u8();
                    bs.frags = r.read_i16();
                    bs.deaths = r.read_i16();
                    bs.team = static_cast<TeamId>(r.read_u8());
                    bs.name = r.read_string();
                    bs.model_name = r.read_string();
                    if (!r.ok()) return;
                    next_bots.push_back(std::move(bs));
                }
                bot_states_ = std::move(next_bots);
                break;
            }
            case MsgType::VoiceData: {
                const u8 sender_slot = r.read_u8();
                const u16 sequence = r.read_u16();
                const u16 sample_count = r.read_u16();
                if (!r.ok() || sample_count == 0u || sample_count > kMaxVoicePacketSamples) {
                    return;
                }
                const std::span<const u8> adpcm = r.read_bytes(voice_adpcm_encoded_bytes(sample_count));
                if (!r.ok()) {
                    return;
                }
                if (sender_slot >= kMaxPlayers) {
                    break;
                }
                if (voice_has_seq_[sender_slot]) {
                    const i16 seq_delta = static_cast<i16>(sequence - voice_last_seq_[sender_slot]);
                    if (seq_delta <= 0 && seq_delta > -32) {
                        break;
                    }
                }
                voice_has_seq_[sender_slot] = true;
                voice_last_seq_[sender_slot] = sequence;

                std::vector<i16> pcm = decode_voice_adpcm(adpcm);
                if (pcm.size() > sample_count) {
                    pcm.resize(sample_count);
                }
                std::string speaker_name;
                if (sender_slot < curr_players_.size() && !curr_players_[sender_slot].name.empty()) {
                    speaker_name = curr_players_[sender_slot].name;
                } else {
                    speaker_name = "Player " + std::to_string(sender_slot);
                }
                constexpr std::size_t kMaxIncomingVoicePackets = 32u;
                if (incoming_voice_.size() >= kMaxIncomingVoicePackets) {
                    incoming_voice_.erase(incoming_voice_.begin());
                }
                incoming_voice_.push_back(ReceivedVoicePacket{
                    sender_slot,
                    std::move(speaker_name),
                    std::move(pcm)
                });
                speaker_activity_[sender_slot] = 0.45f;
                break;
            }
            case MsgType::Disconnect: {
                core::log_info("NetClient", "Server closed connection.");
                if (reject_reason_.empty()) reject_reason_ = "The server closed the connection";
                disconnect();
                return;
            }
            default:
                return;
        }
    }
}

void NetClient::update_bandwidth_stats(f64 now_seconds) noexcept {
    const f64 elapsed = now_seconds - bw_window_start_;
    if (elapsed < 0.5) return;

    const auto& st = channel_.stats();
    const u64 delta_in = (st.bytes_received >= bw_last_bytes_in_) ? (st.bytes_received - bw_last_bytes_in_) : 0u;
    const u64 delta_out = (st.bytes_sent >= bw_last_bytes_out_) ? (st.bytes_sent - bw_last_bytes_out_) : 0u;
    const u32 delta_snaps = (snapshots_received_ >= bw_last_snaps_) ? (snapshots_received_ - bw_last_snaps_) : 0u;

    const f32 inst_in_kbps = static_cast<f32>(static_cast<f64>(delta_in) / (elapsed * 1024.0));
    const f32 inst_out_kbps = static_cast<f32>(static_cast<f64>(delta_out) / (elapsed * 1024.0));
    const f32 inst_snap_hz = static_cast<f32>(static_cast<f64>(delta_snaps) / elapsed);

    in_kbps_ = (in_kbps_ <= 0.001f) ? inst_in_kbps : (in_kbps_ * 0.6f + inst_in_kbps * 0.4f);
    out_kbps_ = (out_kbps_ <= 0.001f) ? inst_out_kbps : (out_kbps_ * 0.6f + inst_out_kbps * 0.4f);
    snap_rate_hz_ = (snap_rate_hz_ <= 0.01f) ? inst_snap_hz : (snap_rate_hz_ * 0.6f + inst_snap_hz * 0.4f);

    bw_window_start_ = now_seconds;
    bw_last_bytes_in_ = st.bytes_received;
    bw_last_bytes_out_ = st.bytes_sent;
    bw_last_snaps_ = snapshots_received_;
}

NetGraphStats NetClient::net_graph_stats() const noexcept {
    NetGraphStats g{};
    g.ping_ms = channel_.ping_ms();
    g.packet_loss_pct = channel_.rolling_loss_pct(last_poll_time_);
    g.in_kbps = in_kbps_;
    g.out_kbps = out_kbps_;
    g.interp_ms = interp_delay_ * 1000.0f;
    g.snap_rate_hz = snap_rate_hz_;
    g.buffered_snaps = static_cast<u32>(snap_ring_.size());
    return g;
}

void NetClient::poll(f64 now_seconds) {
    last_poll_time_ = now_seconds;
    if (state_ == ClientConnState::Disconnected) return;

    std::array<u8, 2048> buf{};
    std::vector<u8> payload;

    for (int i = 0; i < 64; ++i) {
        NetAddress raw_src{};
        const auto n_opt = socket_.try_recv_from(raw_src, buf);
        if (!n_opt) break;
        const std::size_t n = *n_opt;
        if (n == 0u) continue;

        std::span<const u8> datagram(buf.data(), n);
        if (!unwrap_relay_datagram(raw_src, datagram)) {
            continue;
        }

        if (datagram.size() >= 4u) {
            u32 magic = 0;
            std::memcpy(&magic, datagram.data(), sizeof(magic));
            if (magic == kOobMagic) {
                handle_oob(datagram, now_seconds);
                continue;
            }
        }

        if (state_ == ClientConnState::Connected &&
            channel_.process_packet(datagram, now_seconds, payload)) {
            handle_payload(payload, now_seconds);
        }
    }

    if (state_ == ClientConnState::Connected) {
        if (map_dl_status_.active && (now_seconds - map_dl_last_req_time_) >= 0.25) {
            pump_map_download_requests(now_seconds);
        }
        channel_.transmit(socket_, now_seconds);
        update_bandwidth_stats(now_seconds);
        if ((now_seconds - channel_.last_received_time()) > 15.0) {
            core::log_warn("NetClient", "Server connection timed out.");
            reject_reason_ = "Connection timed out";
            disconnect();
            return;
        }
    }

    if (state_ == ClientConnState::Connecting && (now_seconds - connect_start_time_) > kConnectTimeoutS) {
        core::log_warn("NetClient", "No answer from " + server_addr_.to_string());
        reject_reason_ = "No answer from " + server_addr_.to_string() + ". Only GoldSrc Reborn servers can be joined";
        disconnect();
        return;
    }
    if (state_ == ClientConnState::Connecting && (now_seconds - last_connect_attempt_) >= 0.45) {
        ++connect_retries_;
        if (!using_relay_tunnel_ && connect_retries_ >= 2u && relay_addr_.valid()) {
            using_relay_tunnel_ = true;
            channel_.set_relay_tunnel(relay_addr_, true);
        }
        if (challenge_received_) {
            send_connect_handshake(now_seconds);
        } else {
            send_challenge_request(now_seconds);
        }
    }
}

void NetClient::reconcile_local_player(
    physics::PlayerMove& local_player,
    const physics::BspCollisionWorld& collision,
    const physics::ZoneQuery& zones
) {
    if (!has_unreconciled_snap_ || state_ != ClientConnState::Connected || local_slot_ >= curr_players_.size()) {
        return;
    }
    has_unreconciled_snap_ = false;

    const auto& srv = curr_players_[local_slot_];
    if (!srv.active) return;

    const Vec3 before_pos = local_player.origin_goldsrc();
    Vec3 compare_pos = before_pos;
    if (last_acked_cmd_ != 0u && !pred_ring_.empty()) {
        const auto& acked_pc = pred_ring_[last_acked_cmd_ % pred_ring_.size()];
        if (acked_pc.seq == last_acked_cmd_ && acked_pc.has_predicted_origin) {
            compare_pos = acked_pc.predicted_origin_goldsrc;
        }
    }

    const f32 dx = compare_pos.x - srv.origin_goldsrc.x;
    const f32 dy = compare_pos.y - srv.origin_goldsrc.y;
    const f32 dz = compare_pos.z - srv.origin_goldsrc.z;
    const f32 err_sq = dx * dx + dy * dy + dz * dz;

    if (err_sq < 16.0f) return;

    const bool srv_crouch = (srv.flags & kStateCrouch) != 0u;
    const bool srv_spec = (srv.flags & kStateSpectating) != 0u;
    local_player.restore_state_goldsrc(
        srv.origin_goldsrc,
        srv.velocity_goldsrc,
        srv_spec || local_player.is_noclip(),
        srv_crouch
    );
    if (last_acked_cmd_ != 0u && !pred_ring_.empty()) {
        auto& acked_pc = pred_ring_[last_acked_cmd_ % pred_ring_.size()];
        if (acked_pc.seq == last_acked_cmd_) {
            acked_pc.predicted_origin_goldsrc = srv.origin_goldsrc;
            acked_pc.has_predicted_origin = true;
        }
    }

    if (out_cmd_seq_ > last_acked_cmd_ && !pred_ring_.empty()) {
        const u32 max_replay = static_cast<u32>(pred_ring_.size());
        const u32 replay_start = std::max(last_acked_cmd_ + 1u,
                                          (out_cmd_seq_ >= max_replay) ? (out_cmd_seq_ - max_replay + 1u) : 1u);
        for (u32 s = replay_start; s <= out_cmd_seq_; ++s) {
            auto& pc = pred_ring_[s % pred_ring_.size()];
            if (pc.seq == s) {
                local_player.step(collision, pc.cmd, pc.dt, zones);
                pc.predicted_origin_goldsrc = local_player.origin_goldsrc();
                pc.has_predicted_origin = true;
            }
        }
    }

    const Vec3 after_pos = local_player.origin_goldsrc();
    const Vec3 delta{
        before_pos.x - after_pos.x,
        before_pos.y - after_pos.y,
        before_pos.z - after_pos.z
    };
    const f32 delta_sq = delta.x * delta.x + delta.y * delta.y + delta.z * delta.z;
    if (delta_sq < 48.0f * 48.0f) {
        smooth_err_goldsrc_.x += delta.x;
        smooth_err_goldsrc_.y += delta.y;
        smooth_err_goldsrc_.z += delta.z;
        const f32 mag = std::sqrt(
            smooth_err_goldsrc_.x * smooth_err_goldsrc_.x +
            smooth_err_goldsrc_.y * smooth_err_goldsrc_.y +
            smooth_err_goldsrc_.z * smooth_err_goldsrc_.z
        );
        if (mag > 48.0f) {
            const f32 scale = 48.0f / mag;
            smooth_err_goldsrc_.x *= scale;
            smooth_err_goldsrc_.y *= scale;
            smooth_err_goldsrc_.z *= scale;
        }
    } else {
        smooth_err_goldsrc_ = {};
    }
}

Vec3 NetClient::sample_reconcile_offset_goldsrc(f32 dt) noexcept {
    if (dt > 0.0f && std::isfinite(dt)) {
        const f32 decay = std::exp(-dt / 0.028f);
        smooth_err_goldsrc_.x *= decay;
        smooth_err_goldsrc_.y *= decay;
        smooth_err_goldsrc_.z *= decay;
        const f32 mag_sq = smooth_err_goldsrc_.x * smooth_err_goldsrc_.x +
                           smooth_err_goldsrc_.y * smooth_err_goldsrc_.y +
                           smooth_err_goldsrc_.z * smooth_err_goldsrc_.z;
        if (mag_sq < 0.0025f) {
            smooth_err_goldsrc_ = {};
        }
    }
    return smooth_err_goldsrc_;
}

std::vector<RemotePlayerRenderState> NetClient::sample_remote_players(f64 now_seconds) const {
    std::vector<RemotePlayerRenderState> out;
    if (state_ != ClientConnState::Connected || snap_ring_.empty()) return out;

    const f64 render_time = now_seconds - static_cast<f64>(interp_delay_);

    const TimedSnapshot* s0 = nullptr;
    const TimedSnapshot* s1 = nullptr;
    bool extrapolating = false;
    f32 extrap_dt = 0.0f;

    if (render_time <= snap_ring_.front().recv_time) {
        s0 = &snap_ring_.front();
        s1 = &snap_ring_.front();
    } else if (render_time >= snap_ring_.back().recv_time) {
        s0 = &snap_ring_.back();
        s1 = &snap_ring_.back();
        extrapolating = true;
        extrap_dt = static_cast<f32>(std::clamp(render_time - snap_ring_.back().recv_time, 0.0, 0.10));
    } else {
        for (std::size_t idx = 0; idx + 1u < snap_ring_.size(); ++idx) {
            if (snap_ring_[idx].recv_time <= render_time && render_time <= snap_ring_[idx + 1u].recv_time) {
                s0 = &snap_ring_[idx];
                s1 = &snap_ring_[idx + 1u];
                break;
            }
        }
        if (!s0) {
            s0 = &snap_ring_.back();
            s1 = &snap_ring_.back();
        }
    }

    const f64 span_d = s1->recv_time - s0->recv_time;
    const f32 alpha = (span_d > 1e-4)
                          ? static_cast<f32>(std::clamp((render_time - s0->recv_time) / span_d, 0.0, 1.0))
                          : 1.0f;
    const f32 span_f = static_cast<f32>(span_d);

    for (u8 i = 0; i < kMaxPlayers; ++i) {
        if (i == local_slot_) continue;
        if (i >= s1->players.size()) continue;
        const auto& curr = s1->players[i];
        if (!curr.active) continue;

        Vec3 pos_g = curr.origin_goldsrc;
        f32 yaw = curr.yaw;
        f32 pitch = curr.pitch;

        if (extrapolating && extrap_dt > 0.0f) {
            pos_g = {
                curr.origin_goldsrc.x + curr.velocity_goldsrc.x * extrap_dt,
                curr.origin_goldsrc.y + curr.velocity_goldsrc.y * extrap_dt,
                curr.origin_goldsrc.z + curr.velocity_goldsrc.z * extrap_dt
            };
        } else if (s0 != s1 && i < s0->players.size() && s0->players[i].active) {
            const auto& prev = s0->players[i];
            const f32 dx = curr.origin_goldsrc.x - prev.origin_goldsrc.x;
            const f32 dy = curr.origin_goldsrc.y - prev.origin_goldsrc.y;
            const f32 dz = curr.origin_goldsrc.z - prev.origin_goldsrc.z;
            if (dx * dx + dy * dy + dz * dz < 256.0f * 256.0f) {
                if (span_f > 0.001f && span_f <= 0.15f) {
                    pos_g = hermite_vec3(prev.origin_goldsrc, prev.velocity_goldsrc,
                                         curr.origin_goldsrc, curr.velocity_goldsrc,
                                         span_f, alpha);
                } else {
                    pos_g = {
                        prev.origin_goldsrc.x + dx * alpha,
                        prev.origin_goldsrc.y + dy * alpha,
                        prev.origin_goldsrc.z + dz * alpha
                    };
                }
                yaw = lerp_angle(prev.yaw, curr.yaw, alpha);
                pitch = prev.pitch + (curr.pitch - prev.pitch) * alpha;
            }
        }

        RemotePlayerRenderState r{};
        r.slot = i;
        r.origin_goldsrc = pos_g;
        r.origin_yup = physics::BspCollisionWorld::goldsrc_to_yup(pos_g);
        r.yaw = yaw;
        r.pitch = pitch;
        r.health = curr.health;
        r.weapon_id = curr.weapon_id;
        r.alive = (curr.flags & kStateAlive) != 0u;
        r.crouching = (curr.flags & kStateCrouch) != 0u;
        r.firing = (curr.flags & kStateFiring) != 0u;
        r.name = curr.name;
        r.team = curr.team;
        r.model_name = curr.model_name;
        r.spectating = (curr.flags & kStateSpectating) != 0u;
        out.push_back(std::move(r));
    }
    for (const auto& bs : bot_states_) {
        if (!bs.active) continue;
        RemotePlayerRenderState r{};
        r.slot = bs.slot;
        r.origin_goldsrc = bs.origin_goldsrc;
        r.origin_yup = physics::BspCollisionWorld::goldsrc_to_yup(bs.origin_goldsrc);
        r.yaw = bs.yaw;
        r.pitch = bs.pitch;
        r.health = bs.health;
        r.weapon_id = bs.weapon_id;
        r.alive = (bs.flags & kStateAlive) != 0u;
        r.crouching = (bs.flags & kStateCrouch) != 0u;
        r.firing = (bs.flags & kStateFiring) != 0u;
        r.name = bs.name;
        r.team = bs.team;
        r.model_name = bs.model_name;
        r.spectating = false;
        out.push_back(std::move(r));
    }
    return out;
}

std::vector<PlayerNetState> NetClient::active_players() const {
    std::vector<PlayerNetState> out;
    if (state_ != ClientConnState::Connected) return out;
    for (const auto& p : curr_players_) {
        if (p.active) out.push_back(p);
    }
    for (const auto& b : bot_states_) {
        if (b.active) out.push_back(b);
    }
    std::sort(out.begin(), out.end(), [](const PlayerNetState& a, const PlayerNetState& b) {
        if (a.frags != b.frags) return a.frags > b.frags;
        return a.deaths < b.deaths;
    });
    return out;
}

const PlayerNetState* NetClient::local_player_state() const noexcept {
    if (state_ != ClientConnState::Connected || local_slot_ >= curr_players_.size()) return nullptr;
    return curr_players_[local_slot_].active ? &curr_players_[local_slot_] : nullptr;
}

std::vector<ChatMessageEvent> NetClient::take_chat_events() {
    std::vector<ChatMessageEvent> out;
    out.swap(chat_events_);
    return out;
}

std::vector<KillFeedEvent> NetClient::take_kill_events() {
    std::vector<KillFeedEvent> out;
    out.swap(kill_events_);
    return out;
}

std::vector<RemoteWeaponFireEvent> NetClient::take_weapon_fire_events() {
    std::vector<RemoteWeaponFireEvent> out;
    out.swap(weapon_events_);
    return out;
}

std::vector<WorldEntityNetState> NetClient::take_world_entity_states() {
    if (!has_world_entity_states_) return {};
    has_world_entity_states_ = false;
    std::vector<WorldEntityNetState> out = std::move(world_entity_states_);
    world_entity_states_.clear();
    return out;
}

std::optional<MapChangeEvent> NetClient::take_map_change_event() {
    std::optional<MapChangeEvent> out = std::move(map_change_event_);
    map_change_event_.reset();
    return out;
}

std::vector<HitConfirmEvent> NetClient::take_hit_confirm_events() {
    std::vector<HitConfirmEvent> out;
    out.swap(hit_confirm_events_);
    return out;
}

std::vector<NetProjectileEvent> NetClient::take_projectile_events() {
    std::vector<NetProjectileEvent> out;
    out.swap(projectile_events_);
    return out;
}

std::vector<NpcNetState> NetClient::take_npc_states() {
    if (!has_npc_states_) return {};
    has_npc_states_ = false;
    std::vector<NpcNetState> out = std::move(npc_states_);
    npc_states_.clear();
    return out;
}

std::optional<NetLoadoutSync> NetClient::take_loadout_sync() {
    std::optional<NetLoadoutSync> out = std::move(latest_loadout_sync_);
    latest_loadout_sync_.reset();
    return out;
}

std::vector<ServerPickupNetEvent> NetClient::take_pickup_events() {
    std::vector<ServerPickupNetEvent> out;
    out.swap(pickup_events_);
    return out;
}

std::vector<std::string> NetClient::take_rcon_replies() {
    std::vector<std::string> out;
    out.swap(rcon_replies_);
    return out;
}

std::vector<ReceivedVoicePacket> NetClient::consume_voice_packets() {
    std::vector<ReceivedVoicePacket> out;
    out.swap(incoming_voice_);
    return out;
}

std::vector<std::string> NetClient::active_voice_speakers() const {
    std::vector<std::string> out;
    for (u8 slot = 0; slot < kMaxPlayers; ++slot) {
        if (speaker_activity_[slot] > 0.0f) {
            if (slot < curr_players_.size() && !curr_players_[slot].name.empty()) {
                out.push_back(curr_players_[slot].name);
            } else {
                out.push_back("Player " + std::to_string(slot));
            }
        }
    }
    return out;
}

// =============================================================================
// LanScanner (LAN Broadcast + Standard GoldSrc/ReHLDS A2S_INFO Server Query)
// =============================================================================

bool LanScanner::start_scan(f64 now_seconds, u16 port) {
    results_.clear();
    if (!socket_.is_open()) {
        if (!socket_.open_ephemeral(true)) return false;
    }
    query_sent_time_ = now_seconds;

    BitWriter ping(16);
    ping.write_u32(kOobMagic);
    ping.write_u8(static_cast<u8>(OobType::GsrLanDiscover));

    const bool b1 = socket_.send_to(NetAddress::broadcast(port), ping.span());
    const bool b2 = socket_.send_to(NetAddress::loopback(port), ping.span());
    scanning_ = b1 || b2;
    return scanning_;
}

bool LanScanner::query_a2s_info(const NetAddress& addr, f64 now_seconds) {
    if (!socket_.is_open()) {
        if (!socket_.open_ephemeral(true)) return false;
    }
    query_sent_time_ = now_seconds;

    BitWriter q(32);
    q.write_u32(kOobMagic);
    q.write_u8(static_cast<u8>(OobType::A2S_InfoQuery));
    q.write_cstr("Source Engine Query");
    return socket_.send_to(addr, q.span());
}

void LanScanner::poll(f64 now_seconds) {
    if (!socket_.is_open()) return;
    if (scanning_ && (now_seconds - query_sent_time_) > kLanScanSeconds) scanning_ = false;

    std::array<u8, 1400> buf{};
    for (int i = 0; i < 32; ++i) {
        NetAddress src{};
        const auto n_opt = socket_.try_recv_from(src, buf);
        if (!n_opt) break;
        const std::size_t n = *n_opt;
        if (n < 6u) continue;

        u32 magic = 0;
        std::memcpy(&magic, buf.data(), sizeof(magic));
        if (magic != kOobMagic) continue;

        const u8 type = buf[4];
        const u16 ping = static_cast<u16>(std::clamp((now_seconds - query_sent_time_) * 1000.0, 0.0, 999.0));

        ServerBrowserEntry entry{};
        entry.address = src;
        entry.ping_ms = ping;

        if (type == static_cast<u8>(OobType::GsrLanReply)) {
            BitReader r(std::span<const u8>(buf.data() + 5, n - 5));
            const u8 proto = r.read_u8();
            const u16 srv_port = r.read_u16();
            entry.players = r.read_u8();
            entry.max_players = r.read_u8();
            entry.hostname = r.read_string();
            entry.map_name = r.read_string();
            (void)proto;
            if (!r.ok()) continue;
            if (r.remaining() >= 2u) {
                entry.game_mode = static_cast<GameMode>(r.read_u8());
                entry.password_protected = (r.read_u8() != 0u);
            }
            if (srv_port != 0) entry.address.port = srv_port;
            entry.is_goldsrc_a2s = false;
        } else if (type == static_cast<u8>(OobType::S2A_InfoResponse)) {
            BitReader r(std::span<const u8>(buf.data() + 5, n - 5));
            const u8 proto = r.read_u8();
            entry.hostname = r.read_cstr();
            entry.map_name = r.read_cstr();
            const std::string folder = r.read_cstr();
            const std::string game = r.read_cstr();
            const u16 app_id = r.read_u16();
            entry.players = r.read_u8();
            entry.max_players = r.read_u8();
            entry.game_dir = folder.empty() ? "valve" : folder;
            (void)proto; (void)game; (void)app_id;
            if (!r.ok()) continue;
            if (r.remaining() >= 4u) {
                entry.bot_count = r.read_u8();
                (void)r.read_u8();
                (void)r.read_u8();
                entry.password_protected = (r.read_u8() != 0u);
            }
            entry.is_goldsrc_a2s = true;
        } else {
            continue;
        }

        auto it = std::find_if(results_.begin(), results_.end(), [&](const ServerBrowserEntry& e) {
            return e.address == entry.address;
        });
        if (it != results_.end()) {
            *it = std::move(entry);
        } else {
            results_.push_back(std::move(entry));
        }
    }
}

void LanScanner::stop() {
    socket_.close();
    scanning_ = false;
}

} // namespace gsr::net
