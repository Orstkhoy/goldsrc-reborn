#include "gsr/net/client.hpp"

#include "gsr/core/log.hpp"
#include "gsr/net/bitbuf.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gsr::net {

namespace {

f32 lerp_angle(f32 a, f32 b, f32 t) noexcept {
    constexpr f32 kTwoPi = 6.28318530717958647692f;
    f32 diff = std::remainder(b - a, kTwoPi);
    return a + diff * t;
}

} // namespace

Result<bool> NetClient::connect(const NetAddress& server_addr, std::string player_name, f64 now_seconds) {
    disconnect();

    if (!server_addr.valid()) {
        return Error{"Invalid server address"};
    }
    auto sock_res = socket_.open_ephemeral(true);
    if (!sock_res) {
        return sock_res.error();
    }

    server_addr_ = server_addr;
    player_name_ = player_name.empty() ? "Freeman" : std::move(player_name);
    state_ = ClientConnState::Connecting;
    reject_reason_.clear();
    out_cmd_seq_ = 0;
    last_snap_seq_ = 0;
    last_acked_cmd_ = 0;
    snapshots_received_ = 0;
    has_unreconciled_snap_ = false;
    prev_snap_time_ = now_seconds;
    curr_snap_time_ = now_seconds;
    for (auto& p : prev_players_) p = PlayerNetState{};
    for (auto& p : curr_players_) p = PlayerNetState{};
    chat_events_.clear();
    kill_events_.clear();
    weapon_events_.clear();
    world_entity_states_.clear();
    has_world_entity_states_ = false;
    pred_ring_.fill({});

    channel_.reset(server_addr_, now_seconds);
    send_connect_handshake(now_seconds);
    core::log_info("NetClient", "Connecting to " + server_addr_.to_string() + " as '" + player_name_ + "'...");
    return true;
}

void NetClient::disconnect() {
    if (state_ != ClientConnState::Disconnected && socket_.is_open() && server_addr_.valid()) {
        BitWriter bye(16);
        bye.write_u32(kOobMagic);
        bye.write_u8(static_cast<u8>(OobType::C2S_Disconnect));
        (void)socket_.send_to(server_addr_, bye.span());
    }
    socket_.close();
    state_ = ClientConnState::Disconnected;
    has_unreconciled_snap_ = false;
}

void NetClient::send_connect_handshake(f64 now_seconds) {
    BitWriter pkt(64);
    pkt.write_u32(kOobMagic);
    pkt.write_u8(static_cast<u8>(OobType::C2S_Connect));
    pkt.write_u8(kGsrProtocolVersion);
    pkt.write_string(player_name_, 32);
    (void)socket_.send_to(server_addr_, pkt.span());
    last_connect_attempt_ = now_seconds;
}

void NetClient::send_chat(std::string_view text) {
    if (state_ != ClientConnState::Connected || text.empty()) return;
    BitWriter w(192);
    w.write_u8(static_cast<u8>(MsgType::Chat));
    w.write_string(text, 160);
    channel_.queue_reliable(w.span());
}

void NetClient::send_user_cmd(const physics::MoveCommand& cmd, u8 weapon_id, f32 dt, f64 now_seconds) {
    if (state_ == ClientConnState::Connecting) {
        if ((now_seconds - last_connect_attempt_) >= 0.45) {
            send_connect_handshake(now_seconds);
        }
        return;
    }
    if (state_ != ClientConnState::Connected) return;

    const u32 seq = ++out_cmd_seq_;
    const f32 clamped_dt = std::clamp(dt, 0.001f, 0.05f);
    pred_ring_[seq % pred_ring_.size()] = PredictedCmd{seq, cmd, clamped_dt};

    u8 buttons = 0;
    if (cmd.jump) buttons |= kBtnJump;
    if (cmd.crouch) buttons |= kBtnCrouch;
    if (cmd.use) buttons |= kBtnUse;
    if (cmd.fire) buttons |= kBtnFire;
    if (cmd.reload) buttons |= kBtnReload;
    if (cmd.sprint) buttons |= kBtnSprint;

    BitWriter w(32);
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

    channel_.queue_unreliable(w.span());
    channel_.transmit(socket_, now_seconds);
}

void NetClient::handle_oob(std::span<const u8> data, f64 now_seconds) {
    if (data.size() < 5u) return;
    const u8 type = data[4];
    BitReader r(data.subspan(5));

    if (type == static_cast<u8>(OobType::S2C_Accept)) {
        if (state_ != ClientConnState::Connecting) return;
        const u8 slot = r.read_u8();
        const u8 maxp = r.read_u8();
        const u16 tick = r.read_u16();
        std::string map = r.read_string();
        std::string host = r.read_string();
        if (!r.ok() || slot >= kMaxPlayers) return;

        local_slot_ = slot;
        max_players_ = maxp;
        server_tickrate_ = tick;
        server_map_ = std::move(map);
        server_hostname_ = std::move(host);
        state_ = ClientConnState::Connected;
        channel_.reset(server_addr_, now_seconds);
        core::log_info("NetClient", "Connected to '" + server_hostname_ + "' (slot=" +
                                        std::to_string(local_slot_) + ", map=" + server_map_ + ")");
        return;
    }

    if (type == static_cast<u8>(OobType::S2C_Reject)) {
        reject_reason_ = r.read_string();
        core::log_warn("NetClient", "Connection rejected: " + reject_reason_);
        disconnect();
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
                const u8 count = r.read_u8();
                (void)srv_time;
                if (!r.ok() || count > kMaxPlayers) return;

                const bool is_stale = (last_snap_seq_ != 0u && static_cast<i32>(snap_seq - last_snap_seq_) <= 0);

                std::array<PlayerNetState, kMaxPlayers> next_players = curr_players_;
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
                        const u8 has_name = r.read_u8();
                        if (has_name != 0u) {
                            dst.name = r.read_string();
                        }
                    }
                    if (!r.ok()) return;
                }

                std::vector<WorldEntityNetState> next_world_ents;
                bool parsed_world_ents = false;
                if (r.remaining() >= 2u) {
                    const u16 ent_count = r.read_u16();
                    if (!r.ok() || ent_count > 256u) {
                        return;
                    }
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
                    parsed_world_ents = true;
                }
                if (!r.ok()) return;

                if (is_stale) {
                    break; // Snapshot body skipped cleanly; continue parsing trailing messages
                }

                prev_players_ = curr_players_;
                curr_players_ = std::move(next_players);
                prev_snap_time_ = curr_snap_time_;
                curr_snap_time_ = now_seconds;
                last_snap_seq_ = snap_seq;
                last_acked_cmd_ = ack_cmd;
                ++snapshots_received_;
                if (parsed_world_ents) {
                    world_entity_states_ = std::move(next_world_ents);
                    if (!world_entity_states_.empty()) {
                        has_world_entity_states_ = true;
                    }
                }
                has_unreconciled_snap_ = true;
                break;
            }
            case MsgType::Chat: {
                ChatMessageEvent ev{};
                ev.sender_slot = r.read_u8();
                ev.sender_name = r.read_string();
                ev.text = r.read_string();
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
                if (r.ok()) kill_events_.push_back(std::move(ev));
                break;
            }
            case MsgType::WeaponFire: {
                RemoteWeaponFireEvent ev{};
                ev.shooter_slot = r.read_u8();
                ev.weapon_id = r.read_u8();
                ev.origin_yup = r.read_vec3_coord();
                if (r.ok()) weapon_events_.push_back(ev);
                break;
            }
            case MsgType::Disconnect: {
                core::log_info("NetClient", "Server closed connection.");
                disconnect();
                return;
            }
            default:
                return;
        }
    }
}

void NetClient::poll(f64 now_seconds) {
    if (state_ == ClientConnState::Disconnected) return;

    std::array<u8, 2048> buf{};
    std::vector<u8> payload;

    for (int i = 0; i < 64; ++i) {
        NetAddress src{};
        const std::size_t n = socket_.recv_from(src, buf);
        if (n == 0) break;
        if (src != server_addr_) continue;

        if (n >= 4u) {
            u32 magic = 0;
            std::memcpy(&magic, buf.data(), sizeof(magic));
            if (magic == kOobMagic) {
                handle_oob(std::span<const u8>(buf.data(), n), now_seconds);
                continue;
            }
        }

        if (state_ == ClientConnState::Connected &&
            channel_.process_packet(std::span<const u8>(buf.data(), n), now_seconds, payload)) {
            handle_payload(payload, now_seconds);
        }
    }

    if (state_ == ClientConnState::Connected && (now_seconds - channel_.last_received_time()) > 15.0) {
        core::log_warn("NetClient", "Server connection timed out.");
        reject_reason_ = "Connection timed out";
        disconnect();
        return;
    }

    if (state_ == ClientConnState::Connecting && (now_seconds - last_connect_attempt_) >= 0.45) {
        send_connect_handshake(now_seconds);
    }
}

void NetClient::reconcile_local_player(
    physics::PlayerMove& local_player,
    const physics::BspCollisionWorld& collision
) {
    if (!has_unreconciled_snap_ || state_ != ClientConnState::Connected || local_slot_ >= kMaxPlayers) {
        return;
    }
    has_unreconciled_snap_ = false;

    const auto& srv = curr_players_[local_slot_];
    if (!srv.active) return;

    const Vec3 cur = local_player.origin_goldsrc();
    const f32 dx = cur.x - srv.origin_goldsrc.x;
    const f32 dy = cur.y - srv.origin_goldsrc.y;
    const f32 dz = cur.z - srv.origin_goldsrc.z;
    const f32 err_sq = dx * dx + dy * dy + dz * dz;

    // Only replay prediction if drift exceeds ~4 units (avoids micro-jitter from quantization)
    if (err_sq < 16.0f) return;

    // Re-anchor at authoritative server position, velocity, and crouch state and replay unacknowledged usercmds!
    const bool srv_crouch = (srv.flags & kStateCrouch) != 0u;
    local_player.restore_state_goldsrc(
        srv.origin_goldsrc,
        srv.velocity_goldsrc,
        local_player.is_noclip(),
        srv_crouch
    );

    if (out_cmd_seq_ > last_acked_cmd_) {
        const u32 replay_start = std::max(last_acked_cmd_ + 1u,
                                          (out_cmd_seq_ > 32u) ? (out_cmd_seq_ - 32u) : 1u);
        for (u32 s = replay_start; s <= out_cmd_seq_; ++s) {
            const auto& pc = pred_ring_[s % pred_ring_.size()];
            if (pc.seq == s) {
                local_player.step(collision, pc.cmd, pc.dt);
            }
        }
    }
}

std::vector<RemotePlayerRenderState> NetClient::sample_remote_players(f64 now_seconds) const {
    std::vector<RemotePlayerRenderState> out;
    if (state_ != ClientConnState::Connected) return out;

    const f64 span = std::max(0.008, curr_snap_time_ - prev_snap_time_);
    const f32 alpha = static_cast<f32>(std::clamp((now_seconds - curr_snap_time_) / span, 0.0, 1.0));

    for (u8 i = 0; i < kMaxPlayers; ++i) {
        if (i == local_slot_) continue;
        const auto& curr = curr_players_[i];
        if (!curr.active) continue;

        const auto& prev = prev_players_[i];
        Vec3 pos_g = curr.origin_goldsrc;
        f32 yaw = curr.yaw;
        f32 pitch = curr.pitch;
        if (prev.active) {
            const f32 dx = curr.origin_goldsrc.x - prev.origin_goldsrc.x;
            const f32 dy = curr.origin_goldsrc.y - prev.origin_goldsrc.y;
            const f32 dz = curr.origin_goldsrc.z - prev.origin_goldsrc.z;
            // Interpolate smoothly unless teleported (> 256u jump)
            if (dx * dx + dy * dy + dz * dz < 256.0f * 256.0f) {
                pos_g = {
                    prev.origin_goldsrc.x + dx * alpha,
                    prev.origin_goldsrc.y + dy * alpha,
                    prev.origin_goldsrc.z + dz * alpha
                };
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
    std::sort(out.begin(), out.end(), [](const PlayerNetState& a, const PlayerNetState& b) {
        if (a.frags != b.frags) return a.frags > b.frags;
        return a.deaths < b.deaths;
    });
    return out;
}

const PlayerNetState* NetClient::local_player_state() const noexcept {
    if (state_ != ClientConnState::Connected || local_slot_ >= kMaxPlayers) return nullptr;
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
    return b1 || b2;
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

    std::array<u8, 1400> buf{};
    for (int i = 0; i < 32; ++i) {
        NetAddress src{};
        const std::size_t n = socket_.recv_from(src, buf);
        if (n == 0) break;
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
            (void)proto; (void)folder; (void)game; (void)app_id;
            if (!r.ok()) continue;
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
}

std::vector<WorldEntityNetState> NetClient::take_world_entity_states() {
    if (!has_world_entity_states_) return {};
    has_world_entity_states_ = false;
    std::vector<WorldEntityNetState> out = std::move(world_entity_states_);
    world_entity_states_.clear();
    return out;
}

} // namespace gsr::net
