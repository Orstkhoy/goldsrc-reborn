#include "server_internal.hpp"
namespace gsr::net {
using namespace server_detail;

std::vector<std::string> parse_mapcycle_text(std::string_view content) {
    std::vector<std::string> maps;
    std::size_t pos = 0;
    while (pos < content.size()) {
        std::size_t end = content.find('\n', pos);
        if (end == std::string_view::npos) end = content.size();
        std::string_view line = content.substr(pos, end - pos);
        pos = end + 1u;
        if (const auto c1 = line.find("//"); c1 != std::string_view::npos) line = line.substr(0, c1);
        if (const auto c2 = line.find('#'); c2 != std::string_view::npos) line = line.substr(0, c2);
        if (const auto c3 = line.find(';'); c3 != std::string_view::npos) line = line.substr(0, c3);
        line = trim_sv(line);
        if (!line.empty() && line.front() == '"' && line.back() == '"' && line.size() >= 2u) {
            line = trim_sv(line.substr(1u, line.size() - 2u));
        }
        if (const auto sp = line.find_first_of(" \t"); sp != std::string_view::npos) {
            line = line.substr(0, sp);
        }
        if (is_valid_map_name(line)) {
            maps.emplace_back(line);
        }
    }
    return maps;
}

NetServer::NetServer() {
    clients_.resize(kMaxPlayers);
    for (u8 i = 0; i < kMaxPlayers; ++i) {
        clients_[i].slot_index = i;
    }
}

bool NetServer::send_raw_to(const NetAddress& dst, std::span<const u8> bytes,
                            const NetAddress& relay_via, bool via_relay) {
    return send_via_optional_relay(socket_, dst, relay_via, via_relay, bytes);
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
    join_rate_limits_.clear();
    active_projectiles_.clear();
    for (auto& bh : bot_history_) bh.clear();
    bot_history_cursor_.fill(0u);
    has_stun_reflexive_ = false;
    stun_reflexive_addr_ = {};
    challenge_rng_ = csprng_u32();
    pending_map_change_.reset();
    nominated_map_.clear();
    pending_rcon_engine_commands_.clear();
    set_map_cycle(std::move(config_.map_cycle));

    match_state_ = MatchNetState{};
    match_state_.game_mode = config_.game_mode;
    match_state_.frag_limit = config_.frag_limit;
    match_state_.time_remaining_s = std::max(0.0f, config_.time_limit_seconds);
    intermission_timer_ = 0.0f;
    last_match_state_broadcast_ = -10.0;
    last_tick_now_s_ = 0.0;
    match_state_.allow_sprint = config_.allow_sprint;
    move_params_.sv_allow_sprint = config_.allow_sprint;

    init_cs_round_director();

    running_ = true;
    snapshot_seq_ = 0;
    start_time_ = 0.0;
    last_snapshot_time_ = 0.0;
    last_master_heartbeat_ = -100.0;
    a2s_window_start_ = -1.0;
    a2s_window_count_ = 0;
    lan_window_start_ = -1.0;
    lan_window_count_ = 0;

    core::log_info(
        "NetServer",
        "Listening on UDP port " + std::to_string(socket_.local_port()) +
            " (" + config_.hostname + ", map=" + config_.map_name +
            ", mode=" + game_mode_str(config_.game_mode) +
            (cs_mode_active_ ? " [CS 1.6 Rounds]" : "") +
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
    active_projectiles_.clear();
    socket_.close();
    running_ = false;
    core::log_info("NetServer", "Server stopped.");
}

void NetServer::set_map_cycle(std::vector<std::string> cycle) {
    config_.map_cycle.clear();
    for (auto& m : cycle) {
        if (is_valid_map_name(m)) {
            config_.map_cycle.push_back(std::move(m));
        }
    }
    map_cycle_index_ = 0;
    auto strip_bsp = [](std::string_view s) noexcept {
        if (s.size() > 4u && iequals(s.substr(s.size() - 4u), ".bsp")) s.remove_suffix(4u);
        return s;
    };
    const std::string_view cur_stem = strip_bsp(config_.map_name);
    for (std::size_t i = 0; i < config_.map_cycle.size(); ++i) {
        if (iequals(strip_bsp(config_.map_cycle[i]), cur_stem)) {
            map_cycle_index_ = i;
            break;
        }
    }
}

std::string NetServer::next_map_name() const {
    if (!nominated_map_.empty()) return nominated_map_;
    if (!config_.map_cycle.empty()) {
        return config_.map_cycle[(map_cycle_index_ + 1u) % config_.map_cycle.size()];
    }
    return config_.map_name;
}

std::string NetServer::format_timeleft_str() const {
    if (config_.time_limit_seconds <= 0.0f) {
        return "No time limit";
    }
    const int total_s = std::max(0, static_cast<int>(std::ceil(match_state_.time_remaining_s)));
    const int mins = total_s / 60;
    const int secs = total_s % 60;
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%02d:%02d", mins, secs);
    return std::string(buf);
}

void NetServer::set_game_dir(std::string dir) {
    if (!dir.empty()) {
        config_.game_dir = std::move(dir);
        init_cs_round_director();
    }
}

void NetServer::set_bot_states(std::vector<PlayerNetState> bots, f64 now_seconds) {
    bot_states_ = std::move(bots);
    config_.bot_count = static_cast<u8>(std::min<std::size_t>(bot_states_.size(), 31u));
    const f64 sample_t = (now_seconds >= 0.0) ? now_seconds : last_tick_now_s_;
    if (sample_t > 0.0) {
        const std::size_t limit = std::min<std::size_t>(bot_states_.size(), kMaxBotHistorySlots);
        for (std::size_t i = 0; i < limit; ++i) {
            auto& ring = bot_history_[i];
            if (ring.size() != kHistorySize) {
                ring.assign(kHistorySize, PosSample{});
            }
            const auto& bs = bot_states_[i];
            ring[bot_history_cursor_[i] % kHistorySize] = PosSample{
                sample_t, bs.origin_goldsrc, bs.yaw, (bs.flags & kStateCrouch) != 0u
            };
            ++bot_history_cursor_[i];
        }
    }
}

void NetServer::set_map_info(std::string map_name, Vec3 spawn_eye_yup, f32 spawn_yaw) {
    config_.map_name = std::move(map_name);
    config_.spawn_eye_yup = spawn_eye_yup;
    config_.spawn_yaw = spawn_yaw;
    active_projectiles_.clear();
    if (cs_mode_active_) {
        start_new_cs_round(true);
    }
    for (auto& cl : clients_) {
        if (cl.active) {
            if (!cl.spectating && !cs_mode_active_) {
                spawn_player(cl, false);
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
        cl.respawn_timer = cs_mode_active_ ? 9999.0f : 3.0f;
        ++cl.deaths;
        if (cs_mode_active_) {
            const u8 cs_team = (cl.team == TeamId::Blue) ? 2u : 1u;
            const int money = cl.cs_weapons.money();
            cl.cs_weapons.reset_loadout(cs_team);
            cl.cs_weapons.set_money(money);
            cl.armor = 0.0f;
            cl.has_helmet = false;
            cl.has_defuser = false;
            cl.has_c4 = false;
            send_loadout_sync(cl);
        }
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
    if (config_.game_mode != GameMode::TeamDeathmatch && !cs_mode_active_) {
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
            challenges_.erase(it);
            return valid;
        }
    }
    return false;
}

void NetServer::spawn_player(ClientSlot& cl, bool preserve_cs_loadout) {
    Vec3 chosen_eye = config_.spawn_eye_yup;
    f32 chosen_yaw = config_.spawn_yaw;

    if (!spawn_points_.empty()) {
        std::vector<const SpawnPoint*> candidates;
        candidates.reserve(spawn_points_.size());
        if (cl.team == TeamId::Red || cl.team == TeamId::Blue) {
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
    cl.move.set_has_longjump(false);
    cl.yaw = chosen_yaw;
    cl.pitch = 0.0f;
    cl.health = 100.0f;
    cl.dead = false;
    cl.respawn_timer = 0.0f;
    cl.c4_action_progress_s = 0.0f;

    if (cs_mode_active_) {
        if (!cl.cs_weapons.is_active()) {
            cl.cs_weapons.configure(world::ModProfile::CounterStrike, world::build_cstrike_weapon_catalog());
            const u8 cs_team = (cl.team == TeamId::Blue) ? 2u : 1u;
            cl.cs_weapons.reset_loadout(cs_team);
            cl.cs_weapons.set_money(std::clamp(config_.cs_startmoney, 800, 16000));
            cl.armor = 0.0f;
            cl.has_helmet = false;
            cl.has_defuser = false;
        } else if (!preserve_cs_loadout) {
            const u8 cs_team = (cl.team == TeamId::Blue) ? 2u : 1u;
            const int money = cl.cs_weapons.money();
            cl.cs_weapons.reset_loadout(cs_team);
            cl.cs_weapons.set_money(money);
            cl.armor = 0.0f;
            cl.has_helmet = false;
            cl.has_defuser = false;
        }
        if (const auto* ad = cl.cs_weapons.active_def()) {
            cl.active_net_wid = net_weapon_id_from_classname(ad->classname, true);
        } else {
            cl.active_net_wid = (cl.team == TeamId::Blue) ? 16u : 15u;
        }
    } else {
        cl.weapons.reset_default_loadout();
        cl.armor = 25.0f;
        cl.active_net_wid = static_cast<u8>(cl.weapons.active_weapon());
    }
    cl.loadout_dirty = true;
}

void NetServer::send_reliable_to_all(std::span<const u8> bytes) {
    for (auto& cl : clients_) {
        if (cl.active) {
            cl.channel.queue_reliable(bytes);
        }
    }
}

void NetServer::broadcast_chat(u8 sender_slot, std::string_view sender_name, std::string_view text,
                               bool team_only, TeamId sender_team, u8 extra_chat_flags) {
    u8 wire_flags = static_cast<u8>((team_only ? static_cast<u8>(kChatFlagTeamOnly) : 0u) | (extra_chat_flags & ~static_cast<u8>(kChatFlagTeamOnly)));
    if (cs_mode_active_) wire_flags |= kChatFlagCsMode;
    BitWriter w(160);
    w.write_u8(static_cast<u8>(MsgType::Chat));
    w.write_u8(sender_slot);
    w.write_string(sender_name, 32);
    w.write_string(text, 160);
    w.write_u8(wire_flags);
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

    BitWriter rej(96);
    rej.write_u32(kOobMagic);
    rej.write_u8(static_cast<u8>(OobType::S2C_Reject));
    rej.write_string(reason, 96);
    (void)send_raw_to(cl.address, rej.span(), cl.relay_via, cl.uses_relay);

    BitWriter bye(8);
    bye.write_u8(static_cast<u8>(MsgType::Disconnect));
    cl.channel.queue_unreliable(bye.span());
    cl.channel.queue_reliable(bye.span());
    cl.channel.transmit(socket_, last_snapshot_time_ + 0.01);

    cl.active = false;
    cl.rtv_voted = false;
    broadcast_chat(255u, "SERVER", name + " was kicked (" + std::string(reason) + ")");
    core::log_info("NetServer", "Kicked player '" + name + "' (slot " + std::to_string(slot) + "): " + std::string(reason));
    evaluate_rtv_threshold();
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

bool NetServer::unban_ip(u32 ipv4_be) {
    const auto it = std::find(banned_ips_.begin(), banned_ips_.end(), ipv4_be);
    if (it == banned_ips_.end()) return false;
    banned_ips_.erase(it);
    return true;
}

void NetServer::unban_all() {
    banned_ips_.clear();
}

std::string NetServer::status_report() const {
    std::ostringstream oss;
    oss << "hostname: " << config_.hostname << "\n"
        << "map     : " << config_.map_name << " (crc32=0x" << std::hex << map_crc32_ << std::dec << ")\n"
        << "mode    : " << game_mode_str(match_state_.game_mode) << (cs_mode_active_ ? " [CS Rounds]" : "") << "\n"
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
            << " addr=" << cl.address.to_string()
            << (cl.uses_relay ? " [relayed]" : "") << "\n";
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
    active_projectiles_.clear();

    for (auto& cl : clients_) {
        if (!cl.active) continue;
        cl.frags = 0;
        cl.deaths = 0;
        if (!cl.spectating && !cs_mode_active_) {
            spawn_player(cl, false);
            send_loadout_sync(cl);
        }
    }
    if (cs_mode_active_) {
        start_new_cs_round(true);
    }
    broadcast_match_state();
    broadcast_chat(255u, "SERVER", "Match restarted!");
}

void NetServer::trigger_map_change(std::string_view map_name) {
    if (map_name.empty()) return;
    config_.map_name.assign(map_name);
    pending_map_change_ = config_.map_name;
    nominated_map_.clear();
    for (auto& cl : clients_) {
        cl.rtv_voted = false;
        cl.last_spray_time = -100.0;
    }
    auto strip_bsp = [](std::string_view s) noexcept {
        if (s.size() > 4u && iequals(s.substr(s.size() - 4u), ".bsp")) s.remove_suffix(4u);
        return s;
    };
    const std::string_view target_stem = strip_bsp(config_.map_name);
    for (std::size_t i = 0; i < config_.map_cycle.size(); ++i) {
        if (iequals(strip_bsp(config_.map_cycle[i]), target_stem)) {
            map_cycle_index_ = i;
            break;
        }
    }
    active_projectiles_.clear();
    map_bsp_bytes_.clear();
    map_crc32_ = 0;

    match_state_.time_remaining_s = std::max(0.0f, config_.time_limit_seconds);
    match_state_.red_score = 0;
    match_state_.blue_score = 0;
    match_state_.intermission = false;
    match_state_.winner_name.clear();
    intermission_timer_ = 0.0f;

    BitWriter mc(160);
    mc.write_u8(static_cast<u8>(MsgType::MapChange));
    mc.write_string(config_.map_name, 48);
    mc.write_u32(map_crc32_);
    mc.write_u32(map_size_bytes());
    mc.write_u8(config_.allow_download ? 1u : 0u);
    mc.write_string(config_.download_url, 128);
    send_reliable_to_all(mc.span());
    broadcast_match_state();
    core::log_info("NetServer", "Changing map to '" + config_.map_name + "'");
}

std::optional<std::string> NetServer::take_pending_map_change() {
    std::optional<std::string> out = std::move(pending_map_change_);
    pending_map_change_.reset();
    return out;
}

std::vector<std::string> NetServer::take_pending_rcon_engine_commands() {
    std::vector<std::string> out;
    out.swap(pending_rcon_engine_commands_);
    return out;
}

void NetServer::evaluate_rtv_threshold() {
    if (match_state_.intermission) return;
    u32 total_active = 0u;
    u32 total_voted = 0u;
    for (const auto& c : clients_) {
        if (!c.active) continue;
        ++total_active;
        if (c.rtv_voted) ++total_voted;
    }
    if (total_active == 0u || total_voted == 0u) return;
    const u32 needed = std::max<u32>(1u, static_cast<u32>(std::ceil(static_cast<double>(total_active) * 0.60)));
    if (total_voted >= needed) {
        const std::string target = next_map_name();
        if (!target.empty()) {
            broadcast_chat(255u, "SERVER", "Rock the Vote passed! Changing map to " + target + "...");
            trigger_map_change(target);
        }
    }
}

void NetServer::handle_chat_command(ClientSlot& cl, std::string_view raw_text) {
    std::string_view line = trim_sv(raw_text);
    if (!line.empty() && (line.front() == '/' || line.front() == '!')) {
        line = trim_sv(line.substr(1u));
    }
    if (line.empty()) return;

    std::size_t sp = 0;
    while (sp < line.size() && !std::isspace(static_cast<unsigned char>(line[sp]))) ++sp;
    const std::string_view verb = line.substr(0, sp);
    const std::string_view arg = (sp < line.size()) ? trim_sv(line.substr(sp)) : std::string_view{};

    if (iequals(verb, "timeleft")) {
        broadcast_chat(255u, "SERVER", "Time Remaining: " + format_timeleft_str());
        return;
    }
    if (iequals(verb, "nextmap")) {
        broadcast_chat(255u, "SERVER", "Next Map: " + next_map_name());
        return;
    }
    if (iequals(verb, "nominate")) {
        if (arg.empty() || !is_valid_map_name(arg)) {
            broadcast_chat(255u, "SERVER", "Usage: nominate <mapname>");
            return;
        }
        auto strip_bsp = [](std::string_view s) noexcept {
            if (s.size() > 4u && iequals(s.substr(s.size() - 4u), ".bsp")) s.remove_suffix(4u);
            return s;
        };
        std::string chosen(arg);
        if (!config_.map_cycle.empty()) {
            bool found = false;
            const std::string_view stem = strip_bsp(arg);
            for (const auto& entry : config_.map_cycle) {
                if (iequals(strip_bsp(entry), stem)) {
                    chosen = entry;
                    found = true;
                    break;
                }
            }
            if (!found) {
                broadcast_chat(255u, "SERVER", "Map '" + std::string(arg) + "' is not in mapcycle.txt.");
                return;
            }
        }
        nominated_map_ = chosen;
        broadcast_chat(255u, "SERVER", cl.name + " nominated " + nominated_map_ + " for next map.");
        return;
    }
    if (iequals(verb, "rtv") || iequals(verb, "rockthevote")) {
        cl.rtv_voted = true;
        u32 total_active = 0u;
        u32 total_voted = 0u;
        for (const auto& c : clients_) {
            if (!c.active) continue;
            ++total_active;
            if (c.rtv_voted) ++total_voted;
        }
        const u32 needed = std::max<u32>(1u, static_cast<u32>(std::ceil(static_cast<double>(total_active) * 0.60)));
        broadcast_chat(255u, "SERVER", cl.name + " wants to Rock the Vote (" +
                                           std::to_string(total_voted) + "/" + std::to_string(needed) + " votes)");
        evaluate_rtv_threshold();
    }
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
    if (iequals(verb, "restart") || iequals(verb, "sv_restart") || iequals(verb, "mp_restartgame")) {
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
    if (iequals(verb, "unban")) {
        if (arg.empty()) return "Usage: unban <ip|all>";
        if (iequals(arg, "all")) {
            unban_all();
            return "Cleared all IP bans.";
        }
        auto parsed = NetAddress::parse(arg, 1u);
        if (!parsed) return "Invalid IPv4 address: " + std::string(arg);
        return unban_ip(parsed->ipv4_host)
                   ? ("Unbanned IP " + std::string(arg))
                   : ("IP was not banned: " + std::string(arg));
    }
    if (iequals(verb, "mp_timelimit")) {
        if (arg.empty()) {
            return "mp_timelimit is " + std::to_string(static_cast<int>(std::lround(config_.time_limit_seconds / 60.0f))) + " min";
        }
        char* endp = nullptr;
        const std::string s(arg);
        const float mins = std::strtof(s.c_str(), &endp);
        if (endp == s.c_str() || !std::isfinite(mins) || mins < 0.0f || mins > 1440.0f) {
            return "Invalid mp_timelimit value.";
        }
        config_.time_limit_seconds = mins * 60.0f;
        match_state_.time_remaining_s = config_.time_limit_seconds;
        broadcast_match_state();
        return "mp_timelimit set to " + std::to_string(mins) + " min";
    }
    if (iequals(verb, "mp_fraglimit")) {
        if (arg.empty()) return "mp_fraglimit is " + std::to_string(config_.frag_limit);
        int lim = 0;
        const auto [ptr, ec] = std::from_chars(arg.data(), arg.data() + arg.size(), lim);
        if (ec != std::errc{} || ptr != arg.data() + arg.size() || lim < 0 || lim > 1000) {
            return "Invalid mp_fraglimit value.";
        }
        config_.frag_limit = static_cast<i16>(lim);
        match_state_.frag_limit = config_.frag_limit;
        broadcast_match_state();
        return "mp_fraglimit set to " + std::to_string(config_.frag_limit);
    }
    if (iequals(verb, "mp_friendlyfire")) {
        if (arg.empty()) return std::string("mp_friendlyfire is ") + (config_.friendly_fire ? "1" : "0");
        config_.friendly_fire = (arg != "0" && !iequals(arg, "false") && !iequals(arg, "off"));
        return std::string("mp_friendlyfire set to ") + (config_.friendly_fire ? "1" : "0");
    }
    if (iequals(verb, "sv_alltalk")) {
        if (arg.empty()) return std::string("sv_alltalk is ") + (config_.alltalk ? "1" : "0");
        config_.alltalk = (arg != "0" && !iequals(arg, "false") && !iequals(arg, "off"));
        return std::string("sv_alltalk set to ") + (config_.alltalk ? "1" : "0");
    }
    if (iequals(verb, "sv_password")) {
        if (arg.empty() || iequals(arg, "none") || arg == "\"\"") {
            config_.password.clear();
            return "sv_password cleared.";
        }
        config_.password.assign(arg);
        return "sv_password updated.";
    }
    if (iequals(verb, "decalfrequency")) {
        if (arg.empty()) return "decalfrequency is " + std::to_string(static_cast<int>(config_.decal_frequency_s));
        char* endp = nullptr;
        const std::string s(arg);
        const float sec = std::strtof(s.c_str(), &endp);
        if (endp == s.c_str() || !std::isfinite(sec) || sec < 0.0f || sec > 600.0f) {
            return "Invalid decalfrequency value.";
        }
        set_decal_frequency(sec);
        return "decalfrequency set to " + std::to_string(static_cast<int>(config_.decal_frequency_s));
    }
    if (iequals(verb, "maps")) {
        if (config_.map_cycle.empty()) return "Active map: " + config_.map_name + " (no mapcycle configured)";
        std::string out = "Map cycle (" + std::to_string(config_.map_cycle.size()) + "): ";
        for (std::size_t i = 0; i < config_.map_cycle.size(); ++i) {
            if (i > 0u) out += ", ";
            out += config_.map_cycle[i];
        }
        return out;
    }
    if (iequals(verb, "nextmap")) {
        return "Next map: " + next_map_name();
    }
    if (iequals(verb, "timeleft")) {
        return "Time remaining: " + format_timeleft_str();
    }
    if (iequals(verb, "bot_quota") || iequals(verb, "bot_add") ||
        iequals(verb, "bot_add_t") || iequals(verb, "bot_add_ct") || iequals(verb, "bot_kick")) {
        for (char ch : arg) {
            if (ch == ';' || ch == '\n' || ch == '\r') return "Rejected unsafe argument.";
        }
        std::string qcmd(verb);
        if (!arg.empty()) {
            if (iequals(verb, "bot_quota")) qcmd = "bot_quota " + std::string(arg);
            else qcmd += " " + std::string(arg);
        }
        if (pending_rcon_engine_commands_.size() < 16u) {
            pending_rcon_engine_commands_.push_back(qcmd);
        }
        return "Queued bot command: " + qcmd;
    }
    return "Unknown RCON command: " + std::string(verb);
}

bool NetServer::auth_locked(const AuthRateTable& table, u32 ipv4_host, f64 now_seconds) noexcept {
    return std::any_of(table.begin(), table.end(), [&](const AuthRateEntry& e) {
        return e.ipv4_host == ipv4_host && now_seconds < e.locked_until;
    });
}

void NetServer::record_auth_failure(AuthRateTable& table, u32 ipv4_host, f64 now_seconds, u32 max_failures) {
    auto it = std::find_if(table.begin(), table.end(), [&](const AuthRateEntry& e) { return e.ipv4_host == ipv4_host; });
    if (it == table.end()) {
        if (table.size() < 256u) {
            it = table.insert(table.end(), AuthRateEntry{});
        } else {
            it = std::min_element(table.begin(), table.end(), [](const AuthRateEntry& a, const AuthRateEntry& b) {
                return std::max(a.window_start, a.locked_until) < std::max(b.window_start, b.locked_until);
            });
        }
        *it = AuthRateEntry{ipv4_host, 0u, now_seconds, 0.0};
    }
    if ((now_seconds - it->window_start) >= 60.0) {
        it->window_start = now_seconds;
        it->failures = 0u;
    }
    if (++it->failures >= max_failures) {
        it->locked_until = now_seconds + 60.0;
    }
}

void NetServer::clear_auth_failures(AuthRateTable& table, u32 ipv4_host) noexcept {
    std::erase_if(table, [&](const AuthRateEntry& e) { return e.ipv4_host == ipv4_host; });
}

void NetServer::handle_rcon_packet(const NetAddress& src, std::span<const u8> body, f64 now_seconds,
                                   const NetAddress& relay_via, bool via_relay) {
    if (is_ip_banned(src.ipv4_host)) {
        return;
    }
    BitReader r(body);
    const std::string pass = r.read_string();
    const std::string cmd = r.read_string();
    if (!r.ok()) return;

    if (auth_locked(rcon_rate_limits_, src.ipv4_host, now_seconds)) {
        BitWriter out(128);
        out.write_u32(kOobMagic);
        out.write_u8(static_cast<u8>(OobType::S2C_RconReply));
        out.write_string("RCON temporarily locked due to failed attempts.", 255);
        (void)send_raw_to(src, out.span(), relay_via, via_relay);
        return;
    }

    std::string reply;
    if (config_.rcon_password.empty()) {
        reply = "RCON is disabled on this server.";
    } else if (!constant_time_equals(pass, config_.rcon_password)) {
        record_auth_failure(rcon_rate_limits_, src.ipv4_host, now_seconds, 5u);
        reply = "Bad rcon_password.";
    } else {
        clear_auth_failures(rcon_rate_limits_, src.ipv4_host);
        reply = execute_rcon_command(cmd);
    }

    BitWriter out(256);
    out.write_u32(kOobMagic);
    out.write_u8(static_cast<u8>(OobType::S2C_RconReply));
    out.write_string(reply, 255);
    (void)send_raw_to(src, out.span(), relay_via, via_relay);
}

void NetServer::handle_oob_packet(const NetAddress& src, std::span<const u8> data, f64 now_seconds,
                                  const NetAddress& relay_via, bool via_relay) {
    if (data.size() < 5u) return;
    const u8 type = data[4];

    if (type == static_cast<u8>(OobType::A2S_InfoQuery)) {
        static constexpr char kExpectedA2sPayload[] = "Source Engine Query";
        constexpr std::size_t kExpectedA2sLen = sizeof(kExpectedA2sPayload);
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
        rep.write_u8(0u);
        rep.write_cstr(GSR_VERSION_STRING);
        (void)send_raw_to(src, rep.span(), relay_via, via_relay);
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
        (void)send_raw_to(src, rep.span(), relay_via, via_relay);
        return;
    }

    if (type == static_cast<u8>(OobType::C2S_Rcon)) {
        if (is_ip_banned(src.ipv4_host)) {
            return;
        }
        handle_rcon_packet(src, data.subspan(5), now_seconds, relay_via, via_relay);
        return;
    }

    if (type == static_cast<u8>(OobType::C2S_GetChallenge)) {
        if (is_ip_banned(src.ipv4_host)) {
            BitWriter rej(64);
            rej.write_u32(kOobMagic);
            rej.write_u8(static_cast<u8>(OobType::S2C_Reject));
            rej.write_string("You are banned from this server");
            (void)send_raw_to(src, rej.span(), relay_via, via_relay);
            return;
        }
        const u32 token = issue_challenge(src, now_seconds);
        BitWriter rep(16);
        rep.write_u32(kOobMagic);
        rep.write_u8(static_cast<u8>(OobType::S2C_Challenge));
        rep.write_u32(token);
        (void)send_raw_to(src, rep.span(), relay_via, via_relay);
        return;
    }

    if (type == static_cast<u8>(OobType::C2S_Connect)) {
        if (is_ip_banned(src.ipv4_host)) {
            BitWriter rej(64);
            rej.write_u32(kOobMagic);
            rej.write_u8(static_cast<u8>(OobType::S2C_Reject));
            rej.write_string("You are banned from this server");
            (void)send_raw_to(src, rej.span(), relay_via, via_relay);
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
            (void)send_raw_to(src, rej.span(), relay_via, via_relay);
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

        if (!verify_challenge(src, challenge, now_seconds)) {
            BitWriter rej(64);
            rej.write_u32(kOobMagic);
            rej.write_u8(static_cast<u8>(OobType::S2C_Reject));
            rej.write_string("Invalid or expired challenge token");
            (void)send_raw_to(src, rej.span(), relay_via, via_relay);
            return;
        }

        if (!config_.password.empty()) {
            const bool locked = auth_locked(join_rate_limits_, src.ipv4_host, now_seconds);
            bool auth_ok = !locked && constant_time_equals(client_password, config_.password);
            if (!locked && !auth_ok && client_password.starts_with("#GSRTOK:")) {
                u16 tok = 0u;
                const char* p0 = client_password.data() + 8;
                const char* p1 = client_password.data() + client_password.size();
                auto [ptr, ec] = std::from_chars(p0, p1, tok);
                if (ec == std::errc{} && ptr == p1 && tok != 0u && validate_invite_token(tok, now_seconds)) {
                    auth_ok = true;
                }
            }
            if (auth_ok) {
                clear_auth_failures(join_rate_limits_, src.ipv4_host);
            } else {
                if (!locked) record_auth_failure(join_rate_limits_, src.ipv4_host, now_seconds, 8u);
                BitWriter rej(64);
                rej.write_u32(kOobMagic);
                rej.write_u8(static_cast<u8>(OobType::S2C_Reject));
                rej.write_string(locked ? "Too many failed attempts, try again in a minute" : "Invalid server password");
                (void)send_raw_to(src, rej.span(), relay_via, via_relay);
                return;
            }
        }

        if (player_name.empty()) {
            player_name = "Freeman";
        }
        if (player_model.empty()) {
            player_model = "gordon";
        }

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
            (void)send_raw_to(src, rej.span(), relay_via, via_relay);
            return;
        }

        if (is_new) {
            target->active = true;
            target->address = src;
            target->relay_via = relay_via;
            target->uses_relay = via_relay;
            target->name = player_name;
            target->model_name = player_model;
            target->team = pick_balanced_team();
            target->spectating = false;
            target->frags = 0;
            target->deaths = 0;
            target->last_buttons = 0;
            target->client_interp_ms = 50;
            target->last_cmd_seq = 0;
            target->last_acked_snap = 0;
            target->session_token = challenge;
            target->spread_rng = 0x1337BEEFu;
            target->history.assign(kHistorySize, PosSample{});
            target->history_cursor = 0;
            target->sent_snaps.clear();
            target->has_baseline = false;
            target->cmds_this_tick = 0;
            target->cmd_dt_this_tick = 0.0f;
            target->has_helmet = false;
            target->has_defuser = false;
            target->has_c4 = false;
            target->rtv_voted = false;
            target->last_spray_time = -100.0;
            target->cs_weapons = world::ModArsenal{};
            target->channel.reset(src, now_seconds);
            target->channel.set_relay_tunnel(relay_via, via_relay);
            spawn_player(*target, false);
            core::log_info("NetServer", "Player '" + player_name + "' connected in slot " +
                                            std::to_string(target->slot_index) + " (" + src.to_string() +
                                            (via_relay ? " via relay" : "") + ")");
        } else {
            target->relay_via = relay_via;
            target->uses_relay = via_relay;
            target->channel.set_relay_tunnel(relay_via, via_relay);
        }

        BitWriter acc(256);
        acc.write_u32(kOobMagic);
        acc.write_u8(static_cast<u8>(OobType::S2C_Accept));
        acc.write_u8(target->slot_index);
        acc.write_u8(static_cast<u8>(config_.max_players));
        acc.write_u16(static_cast<u16>(config_.tickrate));
        acc.write_string(config_.map_name, 48);
        acc.write_string(config_.hostname, 48);
        acc.write_u8(static_cast<u8>(config_.game_mode));
        acc.write_u8(static_cast<u8>(target->team));
        acc.write_u32(map_crc32_);
        acc.write_u32(map_size_bytes());
        acc.write_u8(config_.allow_download ? 1u : 0u);
        acc.write_string(config_.download_url, 128);
        (void)send_raw_to(src, acc.span(), relay_via, via_relay);

        if (is_new) {
            send_match_state_to(*target);
            send_loadout_sync(*target);
            send_all_pickup_states_to(*target);
            if (cs_mode_active_) {
                send_cs_round_state_to(*target);
            }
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
                clients_[i].rtv_voted = false;
                broadcast_chat(255u, "SERVER", name + " left the game");
                core::log_info("NetServer", "Player '" + name + "' disconnected.");
                evaluate_rtv_threshold();
                break;
            }
        }
    }
}

} // namespace gsr::net
