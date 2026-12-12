#include "gsr/net/server.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/net/bitbuf.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gsr::net {

namespace {

bool ray_intersects_aabb(Vec3 start, Vec3 end, Vec3 mn, Vec3 mx, f32& out_t) noexcept {
    const Vec3 d{end.x - start.x, end.y - start.y, end.z - start.z};
    f32 tmin = 0.0f;
    f32 tmax = 1.0f;

    const f32 s[3] = {start.x, start.y, start.z};
    const f32 dv[3] = {d.x, d.y, d.z};
    const f32 bmn[3] = {mn.x, mn.y, mn.z};
    const f32 bmx[3] = {mx.x, mx.y, mx.z};

    for (int i = 0; i < 3; ++i) {
        if (std::abs(dv[i]) < 1e-7f) {
            if (s[i] < bmn[i] || s[i] > bmx[i]) return false;
        } else {
            const f32 inv = 1.0f / dv[i];
            f32 t0 = (bmn[i] - s[i]) * inv;
            f32 t1 = (bmx[i] - s[i]) * inv;
            if (t0 > t1) std::swap(t0, t1);
            tmin = std::max(tmin, t0);
            tmax = std::min(tmax, t1);
            if (tmin > tmax) return false;
        }
    }
    out_t = tmin;
    return true;
}

bool player_state_differs(const PlayerNetState& a, const PlayerNetState& b) noexcept {
    return a.active != b.active ||
           std::abs(a.origin_goldsrc.x - b.origin_goldsrc.x) >= 0.125f ||
           std::abs(a.origin_goldsrc.y - b.origin_goldsrc.y) >= 0.125f ||
           std::abs(a.origin_goldsrc.z - b.origin_goldsrc.z) >= 0.125f ||
           std::abs(a.yaw - b.yaw) >= 0.002f ||
           std::abs(a.pitch - b.pitch) >= 0.002f ||
           a.health != b.health ||
           a.armor != b.armor ||
           a.weapon_id != b.weapon_id ||
           a.flags != b.flags ||
           a.frags != b.frags ||
           a.deaths != b.deaths ||
           a.ping_ms != b.ping_ms ||
           a.name != b.name;
}

} // namespace

Result<bool> NetServer::start(const ServerConfig& cfg) {
    stop();

    config_ = cfg;
    config_.max_players = std::clamp(config_.max_players, 1u, kMaxPlayers);
    config_.tickrate = std::clamp(config_.tickrate, 10.0f, 128.0f);

    auto bind_res = socket_.bind(config_.port, true);
    if (!bind_res) {
        return bind_res.error();
    }

    for (u8 i = 0; i < kMaxPlayers; ++i) {
        clients_[i] = ClientSlot{};
        clients_[i].slot_index = i;
    }

    running_ = true;
    snapshot_seq_ = 0;
    start_time_ = 0.0;
    last_snapshot_time_ = 0.0;
    a2s_window_start_ = -1.0;
    a2s_window_count_ = 0;

    core::log_info(
        "NetServer",
        "Listening on UDP port " + std::to_string(socket_.local_port()) +
            " (" + config_.hostname + ", map=" + config_.map_name +
            ", maxplayers=" + std::to_string(config_.max_players) + ")"
    );
    return true;
}

void NetServer::stop() {
    if (!running_) return;

    BitWriter bye(8);
    bye.write_u8(static_cast<u8>(MsgType::Disconnect));
    for (auto& cl : clients_) {
        if (cl.active) {
            // Queue both unreliable (sends immediately even if inflight_reliable_ is busy) and reliable
            cl.channel.queue_unreliable(bye.span());
            cl.channel.queue_reliable(bye.span());
            cl.channel.transmit(socket_, last_snapshot_time_ + 0.01);
            cl.active = false;
        }
    }
    socket_.close();
    running_ = false;
    core::log_info("NetServer", "Server stopped.");
}

void NetServer::set_map_info(std::string map_name, Vec3 spawn_eye_yup, f32 spawn_yaw) {
    config_.map_name = std::move(map_name);
    config_.spawn_eye_yup = spawn_eye_yup;
    config_.spawn_yaw = spawn_yaw;
    for (auto& cl : clients_) {
        if (cl.active) {
            spawn_player(cl);
            cl.has_baseline = false;
            cl.sent_snaps.clear();
        }
    }
}

u32 NetServer::connected_player_count() const noexcept {
    u32 n = 0;
    for (const auto& cl : clients_) {
        if (cl.active) ++n;
    }
    return n;
}

void NetServer::spawn_player(ClientSlot& cl) {
    // Spread players slightly in a circle around spawn_eye_yup so players don't overlap on spawn
    const f32 angle = static_cast<f32>(cl.slot_index) * (2.0f * math::kPi / 8.0f);
    const f32 radius = (cl.slot_index == 0) ? 0.0f : 44.0f;
    const Vec3 pos_yup{
        config_.spawn_eye_yup.x + std::cos(angle) * radius,
        config_.spawn_eye_yup.y,
        config_.spawn_eye_yup.z + std::sin(angle) * radius
    };
    cl.move.spawn_at_yup(pos_yup, config_.spawn_yaw);
    cl.move.set_noclip(false);
    cl.weapons.reset_default_loadout();
    cl.yaw = config_.spawn_yaw;
    cl.pitch = 0.0f;
    cl.health = 100.0f;
    cl.armor = 25.0f;
    cl.dead = false;
    cl.respawn_timer = 0.0f;
}

void NetServer::send_reliable_to_all(std::span<const u8> bytes) {
    for (auto& cl : clients_) {
        if (cl.active) {
            cl.channel.queue_reliable(bytes);
        }
    }
}

void NetServer::broadcast_chat(u8 sender_slot, std::string_view sender_name, std::string_view text) {
    BitWriter w(128);
    w.write_u8(static_cast<u8>(MsgType::Chat));
    w.write_u8(sender_slot);
    w.write_string(sender_name, 32);
    w.write_string(text, 160);
    send_reliable_to_all(w.span());
}

void NetServer::handle_oob_packet(const NetAddress& src, std::span<const u8> data, f64 now_seconds) {
    if (data.size() < 5u) return;
    const u8 type = data[4];

    // Standard Valve/GoldSrc A2S_INFO query: FF FF FF FF 'T' "Source Engine Query\0"
    if (type == static_cast<u8>(OobType::A2S_InfoQuery)) {
        static constexpr char kExpectedA2sPayload[] = "Source Engine Query";
        constexpr std::size_t kExpectedA2sLen = sizeof(kExpectedA2sPayload); // includes trailing '\0'
        if (data.size() < 5u + kExpectedA2sLen ||
            std::memcmp(data.data() + 5u, kExpectedA2sPayload, kExpectedA2sLen) != 0) {
            return;
        }
        if (a2s_window_start_ < 0.0 || (now_seconds - a2s_window_start_) >= 1.0) {
            a2s_window_start_ = now_seconds;
            a2s_window_count_ = 0;
        }
        if (a2s_window_count_ >= 20u) {
            return;
        }
        ++a2s_window_count_;

        BitWriter rep(256);
        rep.write_u32(kOobMagic);
        rep.write_u8(static_cast<u8>(OobType::S2A_InfoResponse));
        rep.write_u8(kGsrProtocolVersion);
        rep.write_cstr(config_.hostname);
        rep.write_cstr(config_.map_name);
        rep.write_cstr("valve");
        rep.write_cstr("GoldSrc Reborn");
        rep.write_u16(70u); // Half-Life AppID (informational)
        rep.write_u8(static_cast<u8>(connected_player_count()));
        rep.write_u8(static_cast<u8>(config_.max_players));
        rep.write_u8(0u); // bots
        rep.write_u8(config_.dedicated ? 'd' : 'l');
#if defined(_WIN32)
        rep.write_u8('w');
#else
        rep.write_u8('l');
#endif
        rep.write_u8(0u); // no password
        rep.write_u8(0u); // non-VAC (transparent!)
        rep.write_cstr(GSR_VERSION_STRING);
        (void)socket_.send_to(src, rep.span());
        return;
    }

    if (type == static_cast<u8>(OobType::GsrLanDiscover)) {
        BitWriter rep(128);
        rep.write_u32(kOobMagic);
        rep.write_u8(static_cast<u8>(OobType::GsrLanReply));
        rep.write_u8(kGsrProtocolVersion);
        rep.write_u16(socket_.local_port());
        rep.write_u8(static_cast<u8>(connected_player_count()));
        rep.write_u8(static_cast<u8>(config_.max_players));
        rep.write_string(config_.hostname, 48);
        rep.write_string(config_.map_name, 48);
        (void)socket_.send_to(src, rep.span());
        return;
    }

    if (type == static_cast<u8>(OobType::C2S_Connect)) {
        BitReader r(data.subspan(5));
        const u8 proto = r.read_u8();
        std::string player_name = r.read_string();
        if (!r.ok() || proto != kGsrProtocolVersion) {
            BitWriter rej(64);
            rej.write_u32(kOobMagic);
            rej.write_u8(static_cast<u8>(OobType::S2C_Reject));
            rej.write_string("Protocol mismatch (need GoldSrc Reborn " GSR_VERSION_LABEL ")");
            (void)socket_.send_to(src, rej.span());
            return;
        }
        if (player_name.empty()) {
            player_name = "Freeman";
        }

        // Check if already connected from this address (idempotent retry!)
        ClientSlot* target = nullptr;
        for (u32 i = 0; i < config_.max_players; ++i) {
            if (clients_[i].active && clients_[i].address == src) {
                target = &clients_[i];
                break;
            }
        }
        const bool is_new = (target == nullptr);
        if (is_new) {
            for (u32 i = 0; i < config_.max_players; ++i) {
                if (!clients_[i].active) {
                    target = &clients_[i];
                    break;
                }
            }
        }

        if (!target) {
            BitWriter rej(64);
            rej.write_u32(kOobMagic);
            rej.write_u8(static_cast<u8>(OobType::S2C_Reject));
            rej.write_string("Server is full");
            (void)socket_.send_to(src, rej.span());
            return;
        }

        if (is_new) {
            target->active = true;
            target->address = src;
            target->name = player_name;
            target->frags = 0;
            target->deaths = 0;
            target->last_buttons = 0;
            target->last_cmd_seq = 0;
            target->last_acked_snap = 0;
            target->spread_rng = 0x1337BEEFu;
            target->history.fill({});
            target->history_cursor = 0;
            target->last_sent_states.fill({});
            target->sent_snaps.clear();
            target->has_baseline = false;
            target->cmds_this_tick = 0;
            target->cmd_dt_this_tick = 0.0f;
            target->channel.reset(src, now_seconds);
            spawn_player(*target);
            core::log_info("NetServer", "Player '" + player_name + "' connected in slot " +
                                            std::to_string(target->slot_index) + " (" + src.to_string() + ")");
        }

        BitWriter acc(128);
        acc.write_u32(kOobMagic);
        acc.write_u8(static_cast<u8>(OobType::S2C_Accept));
        acc.write_u8(target->slot_index);
        acc.write_u8(static_cast<u8>(config_.max_players));
        acc.write_u16(static_cast<u16>(config_.tickrate));
        acc.write_string(config_.map_name, 48);
        acc.write_string(config_.hostname, 48);
        (void)socket_.send_to(src, acc.span());

        if (is_new) {
            broadcast_chat(255u, "SERVER", player_name + " joined the game");
        }
        return;
    }

    if (type == static_cast<u8>(OobType::C2S_Disconnect)) {
        for (u32 i = 0; i < config_.max_players; ++i) {
            if (clients_[i].active && clients_[i].address == src) {
                const std::string name = clients_[i].name;
                clients_[i].active = false;
                broadcast_chat(255u, "SERVER", name + " left the game");
                core::log_info("NetServer", "Player '" + name + "' disconnected.");
                break;
            }
        }
    }
}

NetServer::PosSample NetServer::sample_lag_comp_origin(const ClientSlot& target, f64 query_time) const noexcept {
    // Find the recorded position & crouch state closest to `query_time` in the 32-entry ring buffer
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

    // Broadcast gunfire event so remote clients play 3D weapon sound!
    BitWriter wf(32);
    wf.write_u8(static_cast<u8>(MsgType::WeaponFire));
    wf.write_u8(shooter.slot_index);
    wf.write_u8(static_cast<u8>(fire_ev.weapon));
    wf.write_vec3_coord(eye_yup);
    for (auto& cl : clients_) {
        if (cl.active && cl.slot_index != shooter.slot_index) {
            cl.channel.queue_unreliable(wf.span());
        }
    }

    const f64 rewind_s = std::clamp(static_cast<f64>(shooter.channel.ping_ms()) * 0.0005, 0.0, 0.25);
    const f64 query_time = std::max(0.0, now_seconds - rewind_s);

    auto next_spread = [&]() -> f32 {
        shooter.spread_rng = shooter.spread_rng * 1664525u + 1013904223u;
        return (static_cast<f32>((shooter.spread_rng >> 8) & 0xFFFFu) / 32767.5f) - 1.0f;
    };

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

        for (u32 i = 0; i < config_.max_players; ++i) {
            auto& cand = clients_[i];
            if (!cand.active || cand.dead || cand.slot_index == shooter.slot_index) continue;
            const PosSample sampled = sample_lag_comp_origin(cand, query_time);
            const Vec3 pos_g = sampled.origin_goldsrc;
            const f32 hz = sampled.crouching ? 18.0f : 36.0f;
            const Vec3 mn{pos_g.x - 18.0f, pos_g.y - 18.0f, pos_g.z - hz};
            const Vec3 mx{pos_g.x + 18.0f, pos_g.y + 18.0f, pos_g.z + hz};
            f32 hit_t = 1.0f;
            if (ray_intersects_aabb(eye_g, end_g, mn, mx, hit_t) && hit_t < best_t) {
                best_t = hit_t;
                victim = &cand;
            }
        }

        if (victim != nullptr) {
            f32 hp_loss = fire_ev.damage_per_pellet;
            if (victim->armor > 0.0f) {
                const f32 absorbed = std::min(hp_loss * 0.80f, victim->armor * 2.0f);
                victim->armor = std::max(0.0f, victim->armor - absorbed * 0.5f);
                hp_loss -= absorbed;
            }
            victim->health = std::max(0.0f, victim->health - hp_loss);
            if (victim->health <= 0.0f && !victim->dead) {
                victim->dead = true;
                victim->respawn_timer = 3.0f;
                ++victim->deaths;
                ++shooter.frags;

                BitWriter kf(96);
                kf.write_u8(static_cast<u8>(MsgType::KillEvent));
                kf.write_u8(shooter.slot_index);
                kf.write_u8(victim->slot_index);
                kf.write_u8(static_cast<u8>(fire_ev.weapon));
                kf.write_string(shooter.name, 32);
                kf.write_string(victim->name, 32);
                send_reliable_to_all(kf.span());
            }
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

                constexpr u32 kMaxCmdsPerTick = 4u;
                constexpr f32 kMaxCmdDtPerTick = 0.15f;
                const f32 cmd_dt = std::clamp(static_cast<f32>(dt_ms) * 0.001f, 0.001f, 0.05f);
                if (cl.cmds_this_tick >= kMaxCmdsPerTick || (cl.cmd_dt_this_tick + cmd_dt) > kMaxCmdDtPerTick) {
                    break;
                }
                ++cl.cmds_this_tick;
                cl.cmd_dt_this_tick += cmd_dt;

                cl.last_cmd_seq = cmd_seq;
                cl.yaw = yaw;
                cl.pitch = pitch;
                cl.last_buttons = buttons;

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
                mc.reload = (buttons & kBtnReload) != 0u;
                mc.sprint = (buttons & kBtnSprint) != 0u;

                cl.move.step(collision, mc, cmd_dt);
                cl.history[cl.history_cursor % cl.history.size()] = PosSample{
                    now_seconds, cl.move.origin_goldsrc(), cl.move.is_crouching()
                };
                ++cl.history_cursor;

                world::WeaponFireEvent fire_ev{};
                std::string aux;
                if (cl.weapons.step(mc.fire, mc.reload, cl.move.horizontal_speed_ups(),
                                    cl.move.is_on_ground(), cmd_dt, fire_ev, aux)) {
                    resolve_hitscan(cl, collision, fire_ev, now_seconds);
                }
                break;
            }
            case MsgType::Chat: {
                const std::string text = r.read_string();
                if (r.ok() && !text.empty()) {
                    broadcast_chat(cl.slot_index, cl.name, text);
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
        const std::size_t n = socket_.recv_from(src, buf);
        if (n == 0) break;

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
    if (!cl.dead) st.flags |= kStateAlive;
    if (cl.move.is_crouching()) st.flags |= kStateCrouch;
    if (cl.move.is_on_ground()) st.flags |= kStateOnGround;
    if (cl.weapons.muzzle_flash_active()) st.flags |= kStateFiring;
    if (cl.weapons.is_reloading()) st.flags |= kStateReload;
    st.frags = cl.frags;
    st.deaths = cl.deaths;
    st.ping_ms = static_cast<u16>(std::min<u32>(cl.channel.ping_ms(), 999u));
    st.name = cl.name;
    return st;
}

void NetServer::broadcast_snapshots(f64 now_seconds) {
    ++snapshot_seq_;
    std::array<PlayerNetState, kMaxPlayers> current{};
    for (u32 i = 0; i < config_.max_players; ++i) {
        current[i] = build_player_state(clients_[i]);
    }

    const f32 srv_time = static_cast<f32>(now_seconds - start_time_);

    for (u32 c = 0; c < config_.max_players; ++c) {
        auto& dst = clients_[c];
        if (!dst.active) continue;

        const ClientSlot::SentSnapshotRecord* baseline = nullptr;
        if (dst.has_baseline && dst.last_acked_snap != 0u && dst.sent_snaps.size() == ClientSlot::kSentSnapRingSize) {
            const auto& rec = dst.sent_snaps[dst.last_acked_snap % ClientSlot::kSentSnapRingSize];
            if (rec.seq == dst.last_acked_snap) {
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

        // Count changed slots against the client's confirmed ACKed baseline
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
                const bool send_name = force_full || !baseline->states[i].active ||
                                       (st.name != baseline->states[i].name);
                snap.write_u8(send_name ? 1u : 0u);
                if (send_name) {
                    snap.write_string(st.name, 32);
                }
            }
        }
        dst.last_sent_states = current;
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
        dst.channel.transmit(socket_, now_seconds);
    }
}

void NetServer::tick(const physics::BspCollisionWorld& collision, f64 now_seconds, f32 dt) {
    if (!running_) return;
    if (start_time_ == 0.0) {
        start_time_ = now_seconds;
        last_snapshot_time_ = now_seconds;
    }

    for (u32 i = 0; i < config_.max_players; ++i) {
        clients_[i].cmds_this_tick = 0;
        clients_[i].cmd_dt_this_tick = 0.0f;
    }

    process_incoming(collision, now_seconds);

    // Timeout inactive clients (> 15 seconds without packet) & auto-respawn dead players
    for (u32 i = 0; i < config_.max_players; ++i) {
        auto& cl = clients_[i];
        if (!cl.active) continue;
        if (cl.dead) {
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

    const f64 snap_interval = 1.0 / static_cast<f64>(config_.tickrate);
    if ((now_seconds - last_snapshot_time_) >= snap_interval) {
        last_snapshot_time_ = now_seconds;
        broadcast_snapshots(now_seconds);
    }
}

} // namespace gsr::net
