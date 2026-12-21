#include "server_internal.hpp"
namespace gsr::net {
using namespace server_detail;
NetServer::NetServer() {
    clients_.resize(kMaxPlayers);
    for (u8 i = 0; i < kMaxPlayers; ++i) {
        clients_[i].slot_index = i;
    }
}

Result<bool> NetServer::start(const ServerConfig& cfg) {
    stop();

    config_ = cfg;
    config_.max_players = std::clamp(config_.max_players, 1u, kMaxPlayers);
    config_.tickrate = std::clamp(config_.tickrate, 10.0f, 128.0f);
    config_.updaterate = (config_.updaterate > 0.0f) ? std::clamp(config_.updaterate, 10.0f, config_.tickrate) : config_.tickrate;

    auto bind_res = socket_.bind(config_.port, true);
    if (!bind_res) {
        return bind_res.error();
    }

    clients_.assign(kMaxPlayers, ClientSlot{});
    for (u8 i = 0; i < kMaxPlayers; ++i) {
        clients_[i].slot_index = i;
    }

    challenges_.clear();
    rcon_rate_limits_.clear();
    challenge_rng_ = csprng_u32();
    pending_map_change_.reset();
    map_cycle_index_ = 0;
    for (std::size_t i = 0; i < config_.map_cycle.size(); ++i) {
        if (config_.map_cycle[i] == config_.map_name) {
            map_cycle_index_ = i;
            break;
        }
    }

    match_state_ = MatchNetState{};
    match_state_.game_mode = config_.game_mode;
    match_state_.frag_limit = config_.frag_limit;
    match_state_.time_remaining_s = std::max(0.0f, config_.time_limit_seconds);
    intermission_timer_ = 0.0f;
    last_match_state_broadcast_ = -10.0;
    match_state_.allow_sprint = config_.allow_sprint;
    move_params_.sv_allow_sprint = config_.allow_sprint;

    running_ = true;
    snapshot_seq_ = 0;
    start_time_ = 0.0;
    last_snapshot_time_ = 0.0;
    a2s_window_start_ = -1.0;
    a2s_window_count_ = 0;
    lan_window_start_ = -1.0;
    lan_window_count_ = 0;

    core::log_info(
        "NetServer",
        "Listening on UDP port " + std::to_string(socket_.local_port()) +
            " (" + config_.hostname + ", map=" + config_.map_name +
            ", mode=" + game_mode_str(config_.game_mode) +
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
            if (!cl.spectating) {
                spawn_player(cl);
            }
            cl.has_baseline = false;
            cl.sent_snaps.clear();
        }
    }
}

void NetServer::set_move_params(const physics::PlayerMoveParams& params) noexcept {
    move_params_ = params;
    for (auto& cl : clients_) {
        if (cl.active) {
            cl.move.set_params(move_params_);
        }
    }
}

void NetServer::apply_external_damage(u8 slot, f32 hp_loss) {
    if (!running_ || hp_loss <= 0.0f || slot >= config_.max_players) return;
    auto& cl = clients_[slot];
    if (!cl.active || cl.dead || cl.spectating) return;
    cl.health = std::max(0.0f, cl.health - hp_loss);
    if (cl.health <= 0.0f) {
        cl.dead = true;
        cl.respawn_timer = 3.0f;
        ++cl.deaths;
    }
}

void NetServer::set_spawn_points(std::vector<SpawnPoint> spawns) {
    spawn_points_ = std::move(spawns);
}

u32 NetServer::connected_player_count() const noexcept {
    u32 n = 0;
    for (const auto& cl : clients_) {
        if (cl.active) ++n;
    }
    return n;
}

TeamId NetServer::pick_balanced_team() const noexcept {
    if (config_.game_mode != GameMode::TeamDeathmatch) {
        return TeamId::None;
    }
    u32 red_count = 0;
    u32 blue_count = 0;
    for (const auto& cl : clients_) {
        if (!cl.active || cl.spectating) continue;
        if (cl.team == TeamId::Red) ++red_count;
        else if (cl.team == TeamId::Blue) ++blue_count;
    }
    return (red_count <= blue_count) ? TeamId::Red : TeamId::Blue;
}

bool NetServer::is_ip_banned(u32 ipv4_host) const noexcept {
    return std::find(banned_ips_.begin(), banned_ips_.end(), ipv4_host) != banned_ips_.end();
}

u32 NetServer::issue_challenge(const NetAddress& addr, f64 now_seconds) {
    challenge_rng_ ^= csprng_u32();
    challenge_rng_ = challenge_rng_ * 1664525u + 1013904223u;
    const u32 time_mix = static_cast<u32>(now_seconds * 1000.0);
    u32 token = challenge_rng_ ^ (addr.ipv4_host * 2654435761u) ^ (static_cast<u32>(addr.port) * 40503u) ^ (time_mix * 2246822519u);
    if (token == 0u) token = 0x5A5A1234u;

    for (auto& e : challenges_) {
        if (e.address == addr) {
            e.token = token;
            e.issued_at = now_seconds;
            return token;
        }
    }
    if (challenges_.size() >= 64u) {
        auto oldest = std::min_element(challenges_.begin(), challenges_.end(),
                                       [](const ChallengeEntry& a, const ChallengeEntry& b) {
                                           return a.issued_at < b.issued_at;
                                       });
        *oldest = ChallengeEntry{addr, token, now_seconds};
    } else {
        challenges_.push_back(ChallengeEntry{addr, token, now_seconds});
    }
    return token;
}

bool NetServer::verify_challenge(const NetAddress& addr, u32 token, f64 now_seconds) noexcept {
    if (token == 0u) return false;
    for (auto it = challenges_.begin(); it != challenges_.end(); ++it) {
        if (it->address == addr && it->token == token) {
            const bool valid = (now_seconds - it->issued_at) <= 30.0;
            challenges_.erase(it); // Consume challenge token on use
            return valid;
        }
    }
    return false;
}

void NetServer::spawn_player(ClientSlot& cl) {
    Vec3 chosen_eye = config_.spawn_eye_yup;
    f32 chosen_yaw = config_.spawn_yaw;

    if (!spawn_points_.empty()) {
        std::vector<const SpawnPoint*> candidates;
        candidates.reserve(spawn_points_.size());
        if (config_.game_mode == GameMode::TeamDeathmatch &&
            (cl.team == TeamId::Red || cl.team == TeamId::Blue)) {
            for (const auto& sp : spawn_points_) {
                if (sp.team == cl.team) {
                    candidates.push_back(&sp);
                }
            }
        }
        if (candidates.empty()) {
            for (const auto& sp : spawn_points_) {
                candidates.push_back(&sp);
            }
        }

        const SpawnPoint* best = candidates[0];
        f32 best_min_dist_sq = -1.0f;
        for (const SpawnPoint* sp : candidates) {
            const Vec3 sp_g = physics::BspCollisionWorld::yup_to_goldsrc(sp->eye_yup);
            f32 min_dist_sq = 1e30f;
            bool any_other = false;
            for (const auto& other : clients_) {
                if (!other.active || other.dead || other.spectating || other.slot_index == cl.slot_index) {
                    continue;
                }
                any_other = true;
                const Vec3 og = other.move.origin_goldsrc();
                const f32 dx = sp_g.x - og.x;
                const f32 dy = sp_g.y - og.y;
                const f32 dz = sp_g.z - og.z;
                const f32 dsq = dx * dx + dy * dy + dz * dz;
                if (dsq < min_dist_sq) {
                    min_dist_sq = dsq;
                }
            }
            if (!any_other) {
                // Deterministic spread across available spawns by slot index when arena is empty
                best = candidates[cl.slot_index % candidates.size()];
                break;
            }
            if (min_dist_sq > best_min_dist_sq) {
                best_min_dist_sq = min_dist_sq;
                best = sp;
            }
        }
        chosen_eye = best->eye_yup;
        chosen_yaw = best->yaw;
    } else {
        // Spread players slightly in a circle around spawn_eye_yup so players don't overlap on spawn
        const f32 angle = static_cast<f32>(cl.slot_index) * (2.0f * math::kPi / 8.0f);
        const f32 radius = (cl.slot_index == 0) ? 0.0f : 44.0f;
        chosen_eye = {
            config_.spawn_eye_yup.x + std::cos(angle) * radius,
            config_.spawn_eye_yup.y,
            config_.spawn_eye_yup.z + std::sin(angle) * radius
        };
    }

    cl.move.set_params(move_params_);
    cl.move.spawn_at_yup(chosen_eye, chosen_yaw);
    cl.move.set_noclip(cl.spectating);
    cl.weapons.reset_default_loadout();
    cl.yaw = chosen_yaw;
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

void NetServer::broadcast_chat(u8 sender_slot, std::string_view sender_name, std::string_view text,
                               bool team_only, TeamId sender_team) {
    BitWriter w(160);
    w.write_u8(static_cast<u8>(MsgType::Chat));
    w.write_u8(sender_slot);
    w.write_string(sender_name, 32);
    w.write_string(text, 160);
    w.write_u8(team_only ? 1u : 0u);
    w.write_u8(static_cast<u8>(sender_team));

    if (team_only && sender_team != TeamId::None) {
        for (auto& cl : clients_) {
            if (cl.active && cl.team == sender_team) {
                cl.channel.queue_reliable(w.span());
            }
        }
    } else {
        send_reliable_to_all(w.span());
    }
}

void NetServer::send_match_state_to(ClientSlot& cl) {
    BitWriter w(64);
    w.write_u8(static_cast<u8>(MsgType::MatchState));
    w.write_u8(static_cast<u8>(match_state_.game_mode));
    w.write_f32(match_state_.time_remaining_s);
    w.write_i16(match_state_.frag_limit);
    w.write_i16(match_state_.red_score);
    w.write_i16(match_state_.blue_score);
    const u8 flags = (match_state_.intermission ? 1u : 0u) | (match_state_.allow_sprint ? 2u : 0u);
    w.write_u8(flags);
    w.write_string(match_state_.winner_name, 32);
    cl.channel.queue_reliable(w.span());
}

void NetServer::broadcast_match_state() {
    BitWriter w(64);
    w.write_u8(static_cast<u8>(MsgType::MatchState));
    w.write_u8(static_cast<u8>(match_state_.game_mode));
    w.write_f32(match_state_.time_remaining_s);
    w.write_i16(match_state_.frag_limit);
    w.write_i16(match_state_.red_score);
    w.write_i16(match_state_.blue_score);
    const u8 flags = (match_state_.intermission ? 1u : 0u) | (match_state_.allow_sprint ? 2u : 0u);
    w.write_u8(flags);
    w.write_string(match_state_.winner_name, 32);
    send_reliable_to_all(w.span());
}

void NetServer::set_allow_sprint(bool enabled) {
    config_.allow_sprint = enabled;
    move_params_.sv_allow_sprint = enabled;
    for (auto& cl : clients_) {
        if (cl.active) {
            cl.move.set_params(move_params_);
        }
    }
    if (match_state_.allow_sprint != enabled) {
        match_state_.allow_sprint = enabled;
        if (running_) {
            broadcast_match_state();
        }
    }
}

bool NetServer::kick_player(u8 slot, std::string_view reason) {
    if (slot >= clients_.size() || !clients_[slot].active) {
        return false;
    }
    auto& cl = clients_[slot];
    const std::string name = cl.name;

    // Send a reliable Disconnect + OOB Reject reason so client displays kick message cleanly
    BitWriter rej(96);
    rej.write_u32(kOobMagic);
    rej.write_u8(static_cast<u8>(OobType::S2C_Reject));
    rej.write_string(reason, 96);
    (void)socket_.send_to(cl.address, rej.span());

    BitWriter bye(8);
    bye.write_u8(static_cast<u8>(MsgType::Disconnect));
    cl.channel.queue_unreliable(bye.span());
    cl.channel.queue_reliable(bye.span());
    cl.channel.transmit(socket_, last_snapshot_time_ + 0.01);

    cl.active = false;
    broadcast_chat(255u, "SERVER", name + " was kicked (" + std::string(reason) + ")");
    core::log_info("NetServer", "Kicked player '" + name + "' (slot " + std::to_string(slot) + "): " + std::string(reason));
    return true;
}

void NetServer::ban_ip(u32 ipv4_be) {
    if (ipv4_be == 0u) return;
    if (!is_ip_banned(ipv4_be)) {
        banned_ips_.push_back(ipv4_be);
    }
    for (u8 i = 0; i < static_cast<u8>(clients_.size()); ++i) {
        if (clients_[i].active && clients_[i].address.ipv4_host == ipv4_be) {
            (void)kick_player(i, "Banned from server");
        }
    }
}

void NetServer::unban_all() {
    banned_ips_.clear();
}

std::string NetServer::status_report() const {
    std::ostringstream oss;
    oss << "hostname: " << config_.hostname << "\n"
        << "map     : " << config_.map_name << "\n"
        << "mode    : " << game_mode_str(match_state_.game_mode) << "\n"
        << "players : " << connected_player_count() << "/" << config_.max_players << "\n";
    if (match_state_.game_mode == GameMode::TeamDeathmatch) {
        oss << "score   : Red " << match_state_.red_score << " - Blue " << match_state_.blue_score << "\n";
    }
    for (const auto& cl : clients_) {
        if (!cl.active) continue;
        oss << "#" << static_cast<u32>(cl.slot_index)
            << " \"" << cl.name << "\""
            << " team=" << team_name_str(cl.team)
            << " frags=" << cl.frags
            << " deaths=" << cl.deaths
            << " ping=" << cl.channel.ping_ms() << "ms"
            << " addr=" << cl.address.to_string() << "\n";
    }
    return oss.str();
}

void NetServer::restart_match() {
    match_state_.game_mode = config_.game_mode;
    match_state_.frag_limit = config_.frag_limit;
    match_state_.time_remaining_s = std::max(0.0f, config_.time_limit_seconds);
    match_state_.red_score = 0;
    match_state_.blue_score = 0;
    match_state_.intermission = false;
    match_state_.winner_name.clear();
    intermission_timer_ = 0.0f;

    for (auto& cl : clients_) {
        if (!cl.active) continue;
        cl.frags = 0;
        cl.deaths = 0;
        if (!cl.spectating) {
            spawn_player(cl);
        }
    }
    broadcast_match_state();
    broadcast_chat(255u, "SERVER", "Match restarted!");
}

void NetServer::trigger_map_change(std::string_view map_name) {
    if (map_name.empty()) return;
    config_.map_name.assign(map_name);
    pending_map_change_ = config_.map_name;

    // Reset match state for the incoming map
    match_state_.time_remaining_s = std::max(0.0f, config_.time_limit_seconds);
    match_state_.red_score = 0;
    match_state_.blue_score = 0;
    match_state_.intermission = false;
    match_state_.winner_name.clear();
    intermission_timer_ = 0.0f;

    BitWriter mc(64);
    mc.write_u8(static_cast<u8>(MsgType::MapChange));
    mc.write_string(config_.map_name, 48);
    send_reliable_to_all(mc.span());
    broadcast_match_state();
    core::log_info("NetServer", "Changing map to '" + config_.map_name + "'");
}

std::optional<std::string> NetServer::take_pending_map_change() {
    std::optional<std::string> out = std::move(pending_map_change_);
    pending_map_change_.reset();
    return out;
}

std::string NetServer::execute_rcon_command(std::string_view raw_cmd) {
    const std::string_view cmd = trim_sv(raw_cmd);
    if (cmd.empty()) return "Empty command.";

    std::size_t sp = 0;
    while (sp < cmd.size() && !std::isspace(static_cast<unsigned char>(cmd[sp]))) ++sp;
    const std::string_view verb = cmd.substr(0, sp);
    const std::string_view arg = (sp < cmd.size()) ? trim_sv(cmd.substr(sp)) : std::string_view{};

    if (iequals(verb, "status")) {
        return status_report();
    }
    if (iequals(verb, "restart")) {
        restart_match();
        return "Match restarted.";
    }
    if (iequals(verb, "changelevel")) {
        if (arg.empty()) return "Usage: changelevel <map>";
        if (!is_valid_map_name(arg)) return "Invalid map name.";
        trigger_map_change(arg);
        return "Changing level to " + std::string(arg);
    }
    if (iequals(verb, "say")) {
        if (arg.empty()) return "Usage: say <message>";
        broadcast_chat(255u, "CONSOLE", arg);
        return "Broadcasted: " + std::string(arg);
    }
    if (iequals(verb, "kick")) {
        if (arg.empty()) return "Usage: kick <slot|name>";
        u32 slot_num = 0;
        const auto [ptr, ec] = std::from_chars(arg.data(), arg.data() + arg.size(), slot_num);
        if (ec == std::errc{} && ptr == arg.data() + arg.size() && slot_num < clients_.size()) {
            if (kick_player(static_cast<u8>(slot_num), "Kicked by RCON")) {
                return "Kicked slot " + std::to_string(slot_num);
            }
            return "No active player in slot " + std::to_string(slot_num);
        }
        for (u8 i = 0; i < static_cast<u8>(clients_.size()); ++i) {
            if (clients_[i].active && iequals(clients_[i].name, arg)) {
                (void)kick_player(i, "Kicked by RCON");
                return "Kicked player " + std::string(arg);
            }
        }
        return "Player not found: " + std::string(arg);
    }
    if (iequals(verb, "ban")) {
        if (arg.empty()) return "Usage: ban <ip>";
        auto parsed = NetAddress::parse(arg, 1u);
        if (!parsed) {
            return "Invalid IPv4 address: " + std::string(arg);
        }
        ban_ip(parsed->ipv4_host);
        return "Banned IP " + std::string(arg);
    }
    return "Unknown RCON command: " + std::string(verb);
}

void NetServer::handle_rcon_packet(const NetAddress& src, std::span<const u8> body, f64 now_seconds) {
    if (is_ip_banned(src.ipv4_host)) {
        return;
    }
    BitReader r(body);
    const std::string pass = r.read_string();
    const std::string cmd = r.read_string();
    if (!r.ok()) return;

    RconRateEntry* rate = nullptr;
    for (auto& e : rcon_rate_limits_) {
        if (e.ipv4_host == src.ipv4_host) {
            rate = &e;
            break;
        }
    }
    if (rate != nullptr && now_seconds < rate->locked_until) {
        BitWriter out(128);
        out.write_u32(kOobMagic);
        out.write_u8(static_cast<u8>(OobType::S2C_RconReply));
        out.write_string("RCON temporarily locked due to failed attempts.", 255);
        (void)socket_.send_to(src, out.span());
        return;
    }

    std::string reply;
    if (config_.rcon_password.empty()) {
        reply = "RCON is disabled on this server.";
    } else if (!constant_time_equals(pass, config_.rcon_password)) {
        if (rate == nullptr) {
            if (rcon_rate_limits_.size() >= 64u) {
                auto oldest = std::min_element(rcon_rate_limits_.begin(), rcon_rate_limits_.end(),
                                               [](const RconRateEntry& a, const RconRateEntry& b) {
                                                   return a.window_start < b.window_start;
                                               });
                *oldest = RconRateEntry{src.ipv4_host, 0u, now_seconds, 0.0};
                rate = &(*oldest);
            } else {
                rcon_rate_limits_.push_back(RconRateEntry{src.ipv4_host, 0u, now_seconds, 0.0});
                rate = &rcon_rate_limits_.back();
            }
        }
        if ((now_seconds - rate->window_start) >= 60.0) {
            rate->window_start = now_seconds;
            rate->failures = 0u;
        }
        ++rate->failures;
        if (rate->failures >= 5u) {
            rate->locked_until = now_seconds + 60.0;
        }
        reply = "Bad rcon_password.";
    } else {
        if (rate != nullptr) {
            rate->failures = 0u;
            rate->locked_until = 0.0;
        }
        reply = execute_rcon_command(cmd);
    }

    BitWriter out(256);
    out.write_u32(kOobMagic);
    out.write_u8(static_cast<u8>(OobType::S2C_RconReply));
    out.write_string(reply, 255);
    (void)socket_.send_to(src, out.span());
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
        rep.write_cstr(config_.game_dir.empty() ? "valve" : config_.game_dir);
        rep.write_cstr(config_.game_dir == "cstrike" ? "Counter-Strike" : "GoldSrc Reborn");
        rep.write_u16(config_.game_dir == "cstrike" ? 10u : 70u);
        rep.write_u8(static_cast<u8>(connected_player_count() + config_.bot_count));
        rep.write_u8(static_cast<u8>(config_.max_players));
        rep.write_u8(config_.bot_count);
        rep.write_u8(config_.dedicated ? 'd' : 'l');
#if defined(_WIN32)
        rep.write_u8('w');
#else
        rep.write_u8('l');
#endif
        rep.write_u8(config_.password.empty() ? 0u : 1u);
        rep.write_u8(0u); // non-VAC (transparent!)
        rep.write_cstr(GSR_VERSION_STRING);
        (void)socket_.send_to(src, rep.span());
        return;
    }

    if (type == static_cast<u8>(OobType::GsrLanDiscover)) {
        if (lan_window_start_ < 0.0 || (now_seconds - lan_window_start_) >= 1.0) {
            lan_window_start_ = now_seconds;
            lan_window_count_ = 0u;
        }
        if (lan_window_count_ >= 20u) {
            return;
        }
        ++lan_window_count_;

        BitWriter rep(144);
        rep.write_u32(kOobMagic);
        rep.write_u8(static_cast<u8>(OobType::GsrLanReply));
        rep.write_u8(kGsrProtocolVersion);
        rep.write_u16(socket_.local_port());
        rep.write_u8(static_cast<u8>(connected_player_count()));
        rep.write_u8(static_cast<u8>(config_.max_players));
        rep.write_string(config_.hostname, 48);
        rep.write_string(config_.map_name, 48);
        rep.write_u8(static_cast<u8>(config_.game_mode));
        rep.write_u8(config_.password.empty() ? 0u : 1u);
        (void)socket_.send_to(src, rep.span());
        return;
    }

    if (type == static_cast<u8>(OobType::C2S_Rcon)) {
        if (is_ip_banned(src.ipv4_host)) {
            return;
        }
        handle_rcon_packet(src, data.subspan(5), now_seconds);
        return;
    }

    if (type == static_cast<u8>(OobType::C2S_GetChallenge)) {
        if (is_ip_banned(src.ipv4_host)) {
            BitWriter rej(64);
            rej.write_u32(kOobMagic);
            rej.write_u8(static_cast<u8>(OobType::S2C_Reject));
            rej.write_string("You are banned from this server");
            (void)socket_.send_to(src, rej.span());
            return;
        }
        const u32 token = issue_challenge(src, now_seconds);
        BitWriter rep(16);
        rep.write_u32(kOobMagic);
        rep.write_u8(static_cast<u8>(OobType::S2C_Challenge));
        rep.write_u32(token);
        (void)socket_.send_to(src, rep.span());
        return;
    }

    if (type == static_cast<u8>(OobType::C2S_Connect)) {
        if (is_ip_banned(src.ipv4_host)) {
            BitWriter rej(64);
            rej.write_u32(kOobMagic);
            rej.write_u8(static_cast<u8>(OobType::S2C_Reject));
            rej.write_string("You are banned from this server");
            (void)socket_.send_to(src, rej.span());
            return;
        }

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

        u32 challenge = 0u;
        std::string client_password;
        std::string player_model = "gordon";
        if (r.remaining() >= 4u) {
            challenge = r.read_u32();
            if (r.remaining() >= 1u) {
                client_password = r.read_string();
            }
            if (r.remaining() >= 1u) {
                player_model = r.read_string();
            }
            if (!r.ok()) {
                return;
            }
        }

        // Always require a valid, unconsumed challenge token
        if (!verify_challenge(src, challenge, now_seconds)) {
            BitWriter rej(64);
            rej.write_u32(kOobMagic);
            rej.write_u8(static_cast<u8>(OobType::S2C_Reject));
            rej.write_string("Invalid or expired challenge token");
            (void)socket_.send_to(src, rej.span());
            return;
        }

        // Enforce sv_password when configured (valid #GSRTOK:<u16> invite tokens bypass password)
        if (!config_.password.empty()) {
            bool auth_ok = constant_time_equals(client_password, config_.password);
            if (!auth_ok && client_password.starts_with("#GSRTOK:")) {
                u16 tok = 0u;
                const char* p0 = client_password.data() + 8;
                const char* p1 = client_password.data() + client_password.size();
                auto [ptr, ec] = std::from_chars(p0, p1, tok);
                if (ec == std::errc{} && ptr == p1 && tok != 0u && validate_invite_token(tok, now_seconds)) {
                    auth_ok = true;
                }
            }
            if (!auth_ok) {
                BitWriter rej(64);
                rej.write_u32(kOobMagic);
                rej.write_u8(static_cast<u8>(OobType::S2C_Reject));
                rej.write_string("Invalid server password");
                (void)socket_.send_to(src, rej.span());
                return;
            }
        }

        if (player_name.empty()) {
            player_name = "Freeman";
        }
        if (player_model.empty()) {
            player_model = "gordon";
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
            target->model_name = player_model;
            target->team = pick_balanced_team();
            target->spectating = false;
            target->frags = 0;
            target->deaths = 0;
            target->last_buttons = 0;
            target->last_cmd_seq = 0;
            target->last_acked_snap = 0;
            target->session_token = challenge;
            target->spread_rng = 0x1337BEEFu;
            target->history.assign(ClientSlot::kHistorySize, PosSample{});
            target->history_cursor = 0;
            target->sent_snaps.clear();
            target->has_baseline = false;
            target->cmds_this_tick = 0;
            target->cmd_dt_this_tick = 0.0f;
            target->channel.reset(src, now_seconds);
            spawn_player(*target);
            core::log_info("NetServer", "Player '" + player_name + "' connected in slot " +
                                            std::to_string(target->slot_index) + " (" + src.to_string() + ")");
        }

        BitWriter acc(144);
        acc.write_u32(kOobMagic);
        acc.write_u8(static_cast<u8>(OobType::S2C_Accept));
        acc.write_u8(target->slot_index);
        acc.write_u8(static_cast<u8>(config_.max_players));
        acc.write_u16(static_cast<u16>(config_.tickrate));
        acc.write_string(config_.map_name, 48);
        acc.write_string(config_.hostname, 48);
        acc.write_u8(static_cast<u8>(config_.game_mode));
        acc.write_u8(static_cast<u8>(target->team));
        (void)socket_.send_to(src, acc.span());

        if (is_new) {
            send_match_state_to(*target);
            broadcast_chat(255u, "SERVER", player_name + " joined the game");
        }
        return;
    }

    if (type == static_cast<u8>(OobType::C2S_Disconnect)) {
        BitReader dr(data.subspan(5));
        const bool has_token = (dr.remaining() >= 4u);
        const u32 token = has_token ? dr.read_u32() : 0u;
        for (u32 i = 0; i < config_.max_players; ++i) {
            if (clients_[i].active && clients_[i].address == src) {
                if (clients_[i].session_token != 0u && (!has_token || token != clients_[i].session_token)) {
                    break;
                }
                const std::string name = clients_[i].name;
                clients_[i].active = false;
                broadcast_chat(255u, "SERVER", name + " left the game");
                core::log_info("NetServer", "Player '" + name + "' disconnected.");
                break;
            }
        }
    }
}

} // namespace gsr::net
