#include "gsr/net/server.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/net/bitbuf.hpp"
#include "gsr/net/voice.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <random>
#include <sstream>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <sys/random.h>
#else
#include <cstdlib>
#endif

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
           a.team != b.team ||
           a.name != b.name ||
           a.model_name != b.model_name;
}

std::string_view trim_sv(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

bool iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

const char* team_name_str(TeamId team) noexcept {
    switch (team) {
        case TeamId::Red:       return "Red";
        case TeamId::Blue:      return "Blue";
        case TeamId::Spectator: return "Spectator";
        case TeamId::None:
        default:                return "None";
    }
}

u32 csprng_u32() noexcept {
    u32 val = 0u;
#if defined(_WIN32)
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&val), sizeof(val), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0 && val != 0u) {
        return val;
    }
#elif defined(__linux__) && !defined(__ANDROID__)
    if (getrandom(&val, sizeof(val), 0) == static_cast<ssize_t>(sizeof(val)) && val != 0u) {
        return val;
    }
#elif defined(__ANDROID__) || defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    arc4random_buf(&val, sizeof(val));
    if (val != 0u) return val;
#endif
    std::random_device rd;
    val = rd();
    return (val != 0u) ? val : 0x9E3779B9u;
}

bool constant_time_equals(std::string_view a, std::string_view b) noexcept {
    const std::size_t max_len = std::max(a.size(), b.size());
    u8 diff = (a.size() == b.size()) ? 0u : 1u;
    for (std::size_t i = 0; i < max_len; ++i) {
        const u8 ca = (i < a.size()) ? static_cast<u8>(a[i]) : 0u;
        const u8 cb = (i < b.size()) ? static_cast<u8>(b[i]) : 0u;
        diff |= static_cast<u8>(ca ^ cb);
    }
    return diff == 0u;
}

bool is_valid_map_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > 64u) return false;
    if (name.size() > 4u && iequals(name.substr(name.size() - 4u), ".bsp")) {
        name.remove_suffix(4u);
    }
    if (name.empty()) return false;
    for (char c : name) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (!std::isalnum(uc) && c != '_' && c != '-') {
            return false;
        }
    }
    return true;
}

const char* game_mode_str(GameMode mode) noexcept {
    switch (mode) {
        case GameMode::TeamDeathmatch: return "TeamDeathmatch";
        case GameMode::Coop:           return "Coop";
        case GameMode::Deathmatch:
        default:                       return "Deathmatch";
    }
}

} // namespace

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
    w.write_u8(match_state_.intermission ? 1u : 0u);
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
    w.write_u8(match_state_.intermission ? 1u : 0u);
    w.write_string(match_state_.winner_name, 32);
    send_reliable_to_all(w.span());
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

        if (victim != nullptr) {
            u32 dmg = 0;
            bool killed = false;
            apply_damage(shooter, *victim, fire_ev.damage_per_pellet, fire_ev.weapon, best_headshot, dmg, killed);
            if (dmg > 0u) {
                dmg_per_victim[victim->slot_index] += dmg;
                killed_victim[victim->slot_index] = killed_victim[victim->slot_index] || killed;
                headshot_victim[victim->slot_index] = headshot_victim[victim->slot_index] || best_headshot;
            }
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
