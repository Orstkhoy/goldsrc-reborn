#include "gsr/net/friends.hpp"

#include "gsr/net/bitbuf.hpp"
#include "gsr/net/protocol.hpp"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>

namespace gsr::net {

namespace {

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (static_cast<unsigned char>(c) >= 0x20u) out.push_back(c);
                break;
        }
    }
    return out;
}

std::string extract_str(std::string_view obj, std::string_view key) {
    const std::string needle = "\"" + std::string(key) + "\"";
    auto pos = obj.find(needle);
    if (pos == std::string_view::npos) return {};
    pos = obj.find(':', pos + needle.size());
    if (pos == std::string_view::npos) return {};
    pos = obj.find('"', pos + 1);
    if (pos == std::string_view::npos) return {};
    ++pos;
    std::string out;
    while (pos < obj.size()) {
        const char c = obj[pos++];
        if (c == '\\' && pos < obj.size()) {
            const char esc = obj[pos++];
            switch (esc) {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default:  out.push_back(esc);  break;
            }
        } else if (c == '"') {
            break;
        } else {
            out.push_back(c);
        }
    }
    return out;
}

u64 fnv1a_64(std::string_view data, u64 seed = 14695981039346656037ull) noexcept {
    u64 h = seed;
    for (unsigned char c : data) {
        h ^= static_cast<u64>(c);
        h *= 1099511628211ull;
    }
    return h;
}

std::string random_hex(std::size_t bytes) {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<u32> dist(0, 255);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes * 2);
    for (std::size_t i = 0; i < bytes; ++i) {
        const u32 b = dist(gen);
        out.push_back(kHex[(b >> 4u) & 0xFu]);
        out.push_back(kHex[b & 0xFu]);
    }
    return out;
}

std::string random_discriminator() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<int> dist(1000, 9999);
    return std::to_string(dist(gen));
}

} // namespace

// =============================================================================
// Invite deep-link & short-lived signed token helpers
// =============================================================================

bool parse_invite_link(std::string_view raw, NetAddress& out_addr, u16& out_token) noexcept {
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front()))) raw.remove_prefix(1);
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back()))) raw.remove_suffix(1);

    constexpr std::string_view kScheme = "goldsrc-reborn://join/";
    if (raw.size() > kScheme.size()) {
        bool match = true;
        for (std::size_t i = 0; i < kScheme.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(raw[i])) != kScheme[i]) {
                match = false;
                break;
            }
        }
        if (match) {
            raw.remove_prefix(kScheme.size());
        }
    }
    return InviteCode::decode(raw, out_addr, out_token);
}

std::string format_invite_link(std::string_view invite_code) {
    return "goldsrc-reborn://join/" + std::string(invite_code);
}

u16 derive_invite_token(std::string_view host_secret, u32 session_id, u64 bucket_5min) noexcept {
    std::string msg;
    msg.reserve(host_secret.size() + 32);
    msg.append(host_secret);
    msg.push_back('|');
    msg.append(std::to_string(session_id));
    msg.push_back('|');
    msg.append(std::to_string(bucket_5min));
    const u64 h = fnv1a_64(msg);
    const u16 tok = static_cast<u16>((h ^ (h >> 16u) ^ (h >> 32u)) & 0xFFFFu);
    return tok == 0u ? 1u : tok;
}

// =============================================================================
// RelayFriendService
// =============================================================================

RelayFriendService::RelayFriendService(std::string default_name) {
    identity_.display_name = std::move(default_name);
    if (identity_.display_name.empty()) identity_.display_name = "Player";
    identity_.discriminator = random_discriminator();
    identity_.public_key_hex = random_hex(32);
    identity_.secret_key_hex = random_hex(32);
    identity_.account_id = identity_.display_name + "#" + identity_.discriminator;

    local_.account_id = identity_.account_id;
    local_.display_name = identity_.display_name;
    local_.avatar_tag = identity_.discriminator;
    local_.presence = FriendPresence::InMenu;
}

void RelayFriendService::set_display_name(std::string_view name) {
    if (name.empty()) return;
    identity_.display_name = std::string(name);
    identity_.account_id = identity_.display_name + "#" + identity_.discriminator;
    local_.account_id = identity_.account_id;
    local_.display_name = identity_.display_name;
}

bool RelayFriendService::load_from_disk(const std::filesystem::path& config_dir) {
    bool loaded_any = false;

    // 1. Load identity
    if (std::ifstream f(config_dir / "gsr_identity.json", std::ios::binary); f) {
        std::ostringstream ss;
        ss << f.rdbuf();
        const std::string text = ss.str();
        const std::string aid = extract_str(text, "account_id");
        const std::string dname = extract_str(text, "display_name");
        const std::string disc = extract_str(text, "discriminator");
        const std::string pub = extract_str(text, "public_key");
        const std::string sec = extract_str(text, "secret_key");
        if (!aid.empty() && !dname.empty()) {
            identity_.account_id = aid;
            identity_.display_name = dname;
            if (!disc.empty()) identity_.discriminator = disc;
            if (!pub.empty()) identity_.public_key_hex = pub;
            if (!sec.empty()) identity_.secret_key_hex = sec;
            local_.account_id = identity_.account_id;
            local_.display_name = identity_.display_name;
            local_.avatar_tag = identity_.discriminator;
            loaded_any = true;
        }
    }

    // 2. Load friends & blocked lists
    if (std::ifstream f(config_dir / "gsr_friends.json", std::ios::binary); f) {
        std::ostringstream ss;
        ss << f.rdbuf();
        const std::string text = ss.str();
        friends_.clear();
        blocked_accounts_.clear();
        std::size_t pos = 0;
        while (pos < text.size()) {
            const auto open = text.find('{', pos);
            if (open == std::string::npos) break;
            const auto close = text.find('}', open + 1);
            if (close == std::string::npos) break;
            const std::string_view obj(text.data() + open, close - open + 1);
            const std::string kind = extract_str(obj, "kind");
            const std::string aid = extract_str(obj, "account_id");
            if (kind == "blocked" && !aid.empty()) {
                blocked_accounts_.push_back(aid);
            } else if (!aid.empty() && aid != local_.account_id) {
                FriendProfile fp{};
                fp.account_id = aid;
                fp.display_name = extract_str(obj, "display_name");
                if (fp.display_name.empty()) fp.display_name = aid;
                fp.avatar_tag = extract_str(obj, "avatar_tag");
                fp.presence = FriendPresence::Offline;
                friends_.push_back(std::move(fp));
            }
            pos = close + 1;
        }
        loaded_any = true;
    }

    return loaded_any;
}

bool RelayFriendService::save_to_disk(const std::filesystem::path& config_dir) const {
    std::error_code ec;
    std::filesystem::create_directories(config_dir, ec);

    bool ok1 = false;
    if (std::ofstream f(config_dir / "gsr_identity.json", std::ios::binary | std::ios::trunc); f) {
        f << "{\n"
          << "  \"account_id\": \"" << json_escape(identity_.account_id) << "\",\n"
          << "  \"display_name\": \"" << json_escape(identity_.display_name) << "\",\n"
          << "  \"discriminator\": \"" << json_escape(identity_.discriminator) << "\",\n"
          << "  \"public_key\": \"" << json_escape(identity_.public_key_hex) << "\",\n"
          << "  \"secret_key\": \"" << json_escape(identity_.secret_key_hex) << "\"\n"
          << "}\n";
        ok1 = static_cast<bool>(f);
    }

    bool ok2 = false;
    if (std::ofstream f(config_dir / "gsr_friends.json", std::ios::binary | std::ios::trunc); f) {
        f << "[\n";
        std::size_t idx = 0;
        const std::size_t total = friends_.size() + blocked_accounts_.size();
        for (const auto& fr : friends_) {
            f << "  {\"kind\":\"friend\",\"account_id\":\"" << json_escape(fr.account_id)
              << "\",\"display_name\":\"" << json_escape(fr.display_name)
              << "\",\"avatar_tag\":\"" << json_escape(fr.avatar_tag) << "\"}";
            if (++idx < total) f << ",";
            f << "\n";
        }
        for (const auto& blk : blocked_accounts_) {
            f << "  {\"kind\":\"blocked\",\"account_id\":\"" << json_escape(blk) << "\"}";
            if (++idx < total) f << ",";
            f << "\n";
        }
        f << "]\n";
        ok2 = static_cast<bool>(f);
    }
    return ok1 && ok2;
}

bool RelayFriendService::block_account(std::string_view account_id) {
    if (account_id.empty() || account_id == local_.account_id) return false;
    (void)remove_friend(account_id);
    if (!is_blocked(account_id)) {
        blocked_accounts_.emplace_back(account_id);
    }
    return true;
}

bool RelayFriendService::is_blocked(std::string_view account_id) const noexcept {
    return std::any_of(blocked_accounts_.begin(), blocked_accounts_.end(), [&](const std::string& b) {
        return b == account_id;
    });
}

bool RelayFriendService::send_friend_request(std::string_view target_handle) {
    if (target_handle.empty() || target_handle == local_.account_id || is_blocked(target_handle)) {
        return false;
    }
    // Add immediately to local friend list (optimistic/offline-friendly) and notify relay if connected.
    FriendProfile fp{};
    fp.account_id = std::string(target_handle);
    const auto hash_pos = target_handle.find('#');
    fp.display_name = (hash_pos != std::string_view::npos && hash_pos > 0)
        ? std::string(target_handle.substr(0, hash_pos))
        : std::string(target_handle);
    fp.avatar_tag = (hash_pos != std::string_view::npos)
        ? std::string(target_handle.substr(hash_pos + 1))
        : "gsr";
    fp.presence = FriendPresence::Offline;
    (void)add_friend(fp);

    if (relay_enabled_ && socket_.is_open()) {
        BitWriter w(160);
        w.write_u32(kGsrRelayMagic);
        w.write_u8(static_cast<u8>(RelayMsgType::FriendRequest));
        w.write_string(local_.account_id, 64);
        w.write_string(local_.display_name, 32);
        w.write_string(target_handle, 64);
        (void)socket_.send_to(relay_addr_, w.span());
    }
    return true;
}

bool RelayFriendService::accept_friend_request(std::string_view from_account_id) {
    auto it = std::find_if(incoming_requests_.begin(), incoming_requests_.end(), [&](const FriendRequest& r) {
        return r.from_account_id == from_account_id;
    });
    if (it == incoming_requests_.end()) return false;
    FriendProfile fp{};
    fp.account_id = it->from_account_id;
    fp.display_name = it->from_name.empty() ? it->from_account_id : it->from_name;
    fp.presence = FriendPresence::Online;
    (void)add_friend(fp);
    incoming_requests_.erase(it);
    return true;
}

bool RelayFriendService::decline_friend_request(std::string_view from_account_id) {
    const auto before = incoming_requests_.size();
    incoming_requests_.erase(
        std::remove_if(incoming_requests_.begin(), incoming_requests_.end(), [&](const FriendRequest& r) {
            return r.from_account_id == from_account_id;
        }),
        incoming_requests_.end()
    );
    return incoming_requests_.size() != before;
}

void RelayFriendService::set_relay_address(const NetAddress& addr) {
    relay_addr_ = addr;
    relay_enabled_ = (addr.ipv4_host != 0u && addr.port != 0u);
    if (relay_enabled_ && !socket_.is_open()) {
        (void)socket_.open_ephemeral(false);
    }
    last_heartbeat_time_ = -100.0;
}

bool RelayFriendService::send_invite(std::string_view to_account_id, const LobbyInvite& invite) {
    if (!LocalFriendService::send_invite(to_account_id, invite)) {
        return false;
    }
    if (relay_enabled_ && socket_.is_open()) {
        BitWriter w(256);
        w.write_u32(kGsrRelayMagic);
        w.write_u8(static_cast<u8>(RelayMsgType::LobbyInvite));
        w.write_string(local_.account_id, 64);
        w.write_string(local_.display_name, 32);
        w.write_string(to_account_id, 64);
        w.write_string(invite.invite_code, 32);
        w.write_string(invite.server_address, 48);
        w.write_string(invite.map_name, 48);
        w.write_u8(invite.game_mode);
        (void)socket_.send_to(relay_addr_, w.span());
    }
    return true;
}

void RelayFriendService::poll(f64 now_seconds) {
    if (!relay_enabled_ || !socket_.is_open()) return;

    // Periodic presence heartbeat + friend status poll + STUN ping every 5s
    if (now_seconds - last_heartbeat_time_ >= 5.0) {
        last_heartbeat_time_ = now_seconds;

        // 1. Presence update
        BitWriter pres(256);
        pres.write_u32(kGsrRelayMagic);
        pres.write_u8(static_cast<u8>(RelayMsgType::PresenceUpdate));
        pres.write_string(local_.account_id, 64);
        pres.write_string(local_.display_name, 32);
        pres.write_u8(static_cast<u8>(local_.presence));
        pres.write_string(local_.current_map, 48);
        pres.write_string(local_.join_address, 48);
        (void)socket_.send_to(relay_addr_, pres.span());

        // 2. Query status of friends
        if (!friends_.empty()) {
            BitWriter fq(512);
            fq.write_u32(kGsrRelayMagic);
            fq.write_u8(static_cast<u8>(RelayMsgType::FriendsQuery));
            const u8 count = static_cast<u8>(std::min<std::size_t>(friends_.size(), 32u));
            fq.write_u8(count);
            for (u8 i = 0; i < count; ++i) {
                fq.write_string(friends_[i].account_id, 64);
            }
            (void)socket_.send_to(relay_addr_, fq.span());
        }

        // 3. STUN reflexive address ping
        BitWriter stun(16);
        stun.write_u32(kGsrRelayMagic);
        stun.write_u8(static_cast<u8>(RelayMsgType::StunPing));
        (void)socket_.send_to(relay_addr_, stun.span());
    }

    // Drain incoming relay messages
    std::array<u8, 2048> buf{};
    NetAddress src{};
    int count = 0;
    while (count < 32) {
        const std::size_t n = socket_.recv_from(src, buf);
        if (n == 0) break;
        ++count;
        if (n < 5u) continue;

        BitReader r(std::span<const u8>(buf.data(), n));
        const u32 magic = r.read_u32();
        const u8 msg_type = r.read_u8();
        if (!r.ok() || magic != kGsrRelayMagic) continue;

        relay_connected_ = true;
        last_relay_reply_time_ = now_seconds;

        switch (static_cast<RelayMsgType>(msg_type)) {
            case RelayMsgType::StunPong: {
                NetAddress ext{};
                ext.ipv4_host = r.read_u32();
                ext.port = r.read_u16();
                if (r.ok() && ext.ipv4_host != 0u) {
                    reflexive_addr_ = ext;
                }
                break;
            }
            case RelayMsgType::FriendsStatus: {
                const u8 num = r.read_u8();
                for (u8 i = 0; i < num && r.ok(); ++i) {
                    const std::string aid = r.read_string();
                    const u8 pres_u8 = r.read_u8();
                    const std::string cmap = r.read_string();
                    const std::string jaddr = r.read_string();
                    if (!r.ok()) break;
                    for (auto& fr : friends_) {
                        if (fr.account_id == aid) {
                            fr.presence = static_cast<FriendPresence>(pres_u8);
                            fr.current_map = cmap;
                            fr.join_address = jaddr;
                            break;
                        }
                    }
                }
                break;
            }
            case RelayMsgType::FriendRequest: {
                const std::string from_id = r.read_string();
                const std::string from_name = r.read_string();
                if (r.ok() && !from_id.empty() && !is_blocked(from_id)) {
                    const bool already = std::any_of(incoming_requests_.begin(), incoming_requests_.end(),
                        [&](const FriendRequest& req) { return req.from_account_id == from_id; });
                    if (!already) {
                        incoming_requests_.push_back(FriendRequest{from_id, from_name, now_seconds});
                    }
                }
                break;
            }
            case RelayMsgType::LobbyInvite: {
                LobbyInvite inv{};
                inv.from_account_id = r.read_string();
                inv.from_name = r.read_string();
                inv.invite_code = r.read_string();
                inv.server_address = r.read_string();
                inv.map_name = r.read_string();
                inv.game_mode = r.read_u8();
                if (r.ok() && !inv.from_account_id.empty() && !is_blocked(inv.from_account_id)) {
                    inv.invite_id = "rly-" + std::to_string(++relay_invite_seq_);
                    inv.created_at = now_seconds;
                    inv.expires_at = now_seconds + 300.0; // 5-minute TTL
                    receive_invite(inv);
                }
                break;
            }
            default:
                break;
        }
    }

    if (relay_connected_ && (now_seconds - last_relay_reply_time_) > 16.0) {
        relay_connected_ = false;
    }
}

} // namespace gsr::net
