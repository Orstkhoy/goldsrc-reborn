#pragma once

#include "gsr/core/types.hpp"
#include "gsr/net/udp_socket.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::net {

enum class FriendPresence : u8 {
    Offline = 0,
    Online,
    InMenu,
    InMatch,
    InCoop
};

struct FriendProfile {
    std::string account_id;
    std::string display_name;
    std::string avatar_tag;
    FriendPresence presence = FriendPresence::Offline;
    std::string current_map;
    std::string join_address;
};

struct LobbyInvite {
    std::string invite_id;
    std::string from_account_id;
    std::string from_name;
    std::string invite_code;
    std::string server_address;
    std::string map_name;
    u8 game_mode = 0;
    f64 created_at = 0.0;
    f64 expires_at = 0.0;
};

// Crockford Base32 invite code codec ("GSR-XXXX-XXXX-XXXXX" carrying 32-bit IPv4 + 16-bit port + 16-bit token + 1 parity bit).
struct InviteCode {
    static constexpr std::string_view kAlphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

    [[nodiscard]] static u8 parity_bit(u64 v) noexcept {
        u64 x = v;
        x ^= (x >> 32u);
        x ^= (x >> 16u);
        x ^= (x >> 8u);
        x ^= (x >> 4u);
        x ^= (x >> 2u);
        x ^= (x >> 1u);
        return static_cast<u8>(x & 1u);
    }

    [[nodiscard]] static i32 decode_char(char raw) noexcept {
        const unsigned char uc = static_cast<unsigned char>(raw);
        char c = static_cast<char>(std::toupper(uc));
        if (c == 'O') c = '0';
        else if (c == 'I' || c == 'L') c = '1';
        for (std::size_t i = 0; i < kAlphabet.size(); ++i) {
            if (kAlphabet[i] == c) {
                return static_cast<i32>(i);
            }
        }
        return -1;
    }

    [[nodiscard]] static std::string encode(u32 ipv4_be, u16 port, u16 token) {
        const u64 payload = (static_cast<u64>(ipv4_be) << 32u) |
                            (static_cast<u64>(port) << 16u) |
                            static_cast<u64>(token);
        const u8 parity = parity_bit(payload);

        // 13 Crockford Base32 characters = 65 bits:
        // char 0 holds [parity (bit 4) | top 4 bits of payload (bits 63..60)]
        // chars 1..12 hold remaining 60 bits of payload (bits 59..0)
        std::array<char, 13> chars{};
        const u32 top5 = (static_cast<u32>(parity) << 4u) | static_cast<u32>((payload >> 60u) & 0x0Fu);
        chars[0] = kAlphabet[top5];
        for (std::size_t i = 1; i < 13u; ++i) {
            const u32 shift = static_cast<u32>((12u - i) * 5u);
            chars[i] = kAlphabet[static_cast<std::size_t>((payload >> shift) & 0x1Fu)];
        }

        std::string out;
        out.reserve(19u);
        out.append("GSR-");
        out.append(chars.data(), 4u);
        out.push_back('-');
        out.append(chars.data() + 4u, 4u);
        out.push_back('-');
        out.append(chars.data() + 8u, 5u);
        return out;
    }

    [[nodiscard]] static bool decode(std::string_view code, NetAddress& out_addr, u16& out_token) noexcept {
        // Trim leading/trailing whitespace
        while (!code.empty() && std::isspace(static_cast<unsigned char>(code.front()))) {
            code.remove_prefix(1);
        }
        while (!code.empty() && std::isspace(static_cast<unsigned char>(code.back()))) {
            code.remove_suffix(1);
        }

        // Require optional/canonical "GSR-" prefix (case-insensitive)
        if (code.size() >= 4u) {
            const char p0 = static_cast<char>(std::toupper(static_cast<unsigned char>(code[0])));
            const char p1 = static_cast<char>(std::toupper(static_cast<unsigned char>(code[1])));
            const char p2 = static_cast<char>(std::toupper(static_cast<unsigned char>(code[2])));
            if (p0 == 'G' && p1 == 'S' && p2 == 'R' && (code[3] == '-' || code[3] == ' ')) {
                code.remove_prefix(4);
            } else {
                return false;
            }
        } else {
            return false;
        }

        std::array<u8, 13> vals{};
        std::size_t count = 0;
        for (char c : code) {
            if (c == '-' || c == ' ') continue;
            if (count >= vals.size()) return false;
            const i32 v = decode_char(c);
            if (v < 0) return false;
            vals[count++] = static_cast<u8>(v);
        }
        if (count != vals.size()) return false;

        const u8 expected_parity = static_cast<u8>((vals[0] >> 4u) & 1u);
        u64 payload = static_cast<u64>(vals[0] & 0x0Fu) << 60u;
        for (std::size_t i = 1; i < vals.size(); ++i) {
            const u32 shift = static_cast<u32>((12u - i) * 5u);
            payload |= (static_cast<u64>(vals[i]) << shift);
        }
        if (parity_bit(payload) != expected_parity) {
            return false;
        }

        const u32 ipv4 = static_cast<u32>((payload >> 32u) & 0xFFFFFFFFu);
        const u16 port = static_cast<u16>((payload >> 16u) & 0xFFFFu);
        const u16 token = static_cast<u16>(payload & 0xFFFFu);
        if (ipv4 == 0u || port == 0u) {
            return false;
        }

        out_addr.ipv4_host = ipv4;
        out_addr.port = port;
        out_token = token;
        return true;
    }
};

[[nodiscard]] inline std::string encode_invite_code(u32 ipv4_be, u16 port, u16 token) {
    return InviteCode::encode(ipv4_be, port, token);
}

[[nodiscard]] inline bool decode_invite_code(std::string_view code, NetAddress& out_addr, u16& out_token) noexcept {
    return InviteCode::decode(code, out_addr, out_token);
}

// Abstract Friend & Lobby Invite service interface (v0.8.14+ backend/relay integration root).
class IFriendService {
public:
    virtual ~IFriendService() = default;

    [[nodiscard]] virtual const FriendProfile& local_profile() const noexcept = 0;
    [[nodiscard]] virtual std::vector<FriendProfile> friends() const = 0;
    [[nodiscard]] virtual std::vector<LobbyInvite> pending_invites() const = 0;

    virtual bool add_friend(const FriendProfile& profile) = 0;
    virtual bool remove_friend(std::string_view account_id) = 0;
    virtual bool send_invite(std::string_view to_account_id, const LobbyInvite& invite) = 0;
    virtual std::optional<LobbyInvite> accept_invite(std::string_view invite_id) = 0;
    virtual bool decline_invite(std::string_view invite_id) = 0;
    virtual void set_presence(FriendPresence presence,
                              std::string_view current_map = {},
                              std::string_view join_address = {}) = 0;
};

// In-memory reference implementation of IFriendService for local/LAN play and unit tests.
class LocalFriendService : public IFriendService {
public:
    explicit LocalFriendService(
        std::string account_id = "local-player",
        std::string display_name = "Freeman",
        std::string avatar_tag = "gordon"
    ) {
        local_.account_id = std::move(account_id);
        local_.display_name = std::move(display_name);
        local_.avatar_tag = std::move(avatar_tag);
        local_.presence = FriendPresence::Online;
    }

    [[nodiscard]] const FriendProfile& local_profile() const noexcept override {
        return local_;
    }

    [[nodiscard]] std::vector<FriendProfile> friends() const override {
        return friends_;
    }

    [[nodiscard]] std::vector<LobbyInvite> pending_invites() const override {
        return pending_invites_;
    }

    bool add_friend(const FriendProfile& profile) override {
        if (profile.account_id.empty() || profile.account_id == local_.account_id) {
            return false;
        }
        auto it = std::find_if(friends_.begin(), friends_.end(), [&](const FriendProfile& f) {
            return f.account_id == profile.account_id;
        });
        if (it != friends_.end()) {
            *it = profile;
            return true;
        }
        friends_.push_back(profile);
        return true;
    }

    bool remove_friend(std::string_view account_id) override {
        const auto old_size = friends_.size();
        friends_.erase(
            std::remove_if(friends_.begin(), friends_.end(), [&](const FriendProfile& f) {
                return f.account_id == account_id;
            }),
            friends_.end()
        );
        return friends_.size() != old_size;
    }

    bool send_invite(std::string_view to_account_id, const LobbyInvite& invite) override {
        if (to_account_id.empty()) return false;
        const bool known_friend = std::any_of(friends_.begin(), friends_.end(), [&](const FriendProfile& f) {
            return f.account_id == to_account_id;
        });
        if (!known_friend) return false;

        LobbyInvite copy = invite;
        if (copy.from_account_id.empty()) copy.from_account_id = local_.account_id;
        if (copy.from_name.empty()) copy.from_name = local_.display_name;
        if (copy.invite_id.empty()) {
            copy.invite_id = "inv-" + std::to_string(++invite_counter_);
        }
        sent_invites_.push_back(std::move(copy));
        return true;
    }

    std::optional<LobbyInvite> accept_invite(std::string_view invite_id) override {
        auto it = std::find_if(pending_invites_.begin(), pending_invites_.end(), [&](const LobbyInvite& inv) {
            return inv.invite_id == invite_id;
        });
        if (it == pending_invites_.end()) {
            return std::nullopt;
        }
        LobbyInvite accepted = std::move(*it);
        pending_invites_.erase(it);
        return accepted;
    }

    bool decline_invite(std::string_view invite_id) override {
        const auto old_size = pending_invites_.size();
        pending_invites_.erase(
            std::remove_if(pending_invites_.begin(), pending_invites_.end(), [&](const LobbyInvite& inv) {
                return inv.invite_id == invite_id;
            }),
            pending_invites_.end()
        );
        return pending_invites_.size() != old_size;
    }

    void set_presence(FriendPresence presence,
                      std::string_view current_map = {},
                      std::string_view join_address = {}) override {
        local_.presence = presence;
        local_.current_map.assign(current_map);
        local_.join_address.assign(join_address);
    }

    // Local/test helpers for simulating inbound invites & expiry pruning
    void receive_invite(LobbyInvite invite) {
        if (invite.invite_id.empty()) {
            invite.invite_id = "inv-" + std::to_string(++invite_counter_);
        }
        pending_invites_.push_back(std::move(invite));
    }

    void prune_expired_invites(f64 now_seconds) {
        pending_invites_.erase(
            std::remove_if(pending_invites_.begin(), pending_invites_.end(), [&](const LobbyInvite& inv) {
                return inv.expires_at > 0.0 && now_seconds >= inv.expires_at;
            }),
            pending_invites_.end()
        );
    }

    [[nodiscard]] const std::vector<LobbyInvite>& sent_invites() const noexcept {
        return sent_invites_;
    }

protected:
    FriendProfile local_{};
    std::vector<FriendProfile> friends_;
    std::vector<LobbyInvite> pending_invites_;
    std::vector<LobbyInvite> sent_invites_;
    u64 invite_counter_ = 0;
};


struct LocalIdentity {
    std::string account_id;      // e.g. "Lecha#4821"
    std::string display_name;    // e.g. "Lecha"
    std::string discriminator;   // 4-digit tag
    std::string public_key_hex;  // 64-hex local public key
    std::string secret_key_hex;  // 64-hex local secret key
};

struct FriendRequest {
    std::string from_account_id;
    std::string from_name;
    f64 received_at = 0.0;
};

[[nodiscard]] bool parse_invite_link(std::string_view raw, NetAddress& out_addr, u16& out_token) noexcept;
[[nodiscard]] std::string format_invite_link(std::string_view invite_code);
[[nodiscard]] u16 derive_invite_token(std::string_view host_secret, u32 session_id, u64 bucket_5min) noexcept;

// Persistent + UDP Relay-backed Friends, Presence, Invite & STUN service (v0.9.3).
// Works seamlessly offline/LAN when no relay is configured, and upgrades to live online presence
// and one-click friend invites whenever pointed at a gsr-relay endpoint.
class RelayFriendService final : public LocalFriendService {
public:
    explicit RelayFriendService(std::string default_name = "Player");

    [[nodiscard]] const LocalIdentity& identity() const noexcept { return identity_; }
    void set_display_name(std::string_view name);

    bool load_from_disk(const std::filesystem::path& config_dir);
    bool save_to_disk(const std::filesystem::path& config_dir) const;

    bool block_account(std::string_view account_id);
    [[nodiscard]] bool is_blocked(std::string_view account_id) const noexcept;
    [[nodiscard]] const std::vector<std::string>& blocked_accounts() const noexcept { return blocked_accounts_; }

    bool send_friend_request(std::string_view target_handle);
    bool accept_friend_request(std::string_view from_account_id);
    bool decline_friend_request(std::string_view from_account_id);
    [[nodiscard]] const std::vector<FriendRequest>& incoming_requests() const noexcept { return incoming_requests_; }

    void set_relay_address(const NetAddress& addr);
    [[nodiscard]] bool is_relay_connected() const noexcept { return relay_connected_; }
    [[nodiscard]] const NetAddress& reflexive_address() const noexcept { return reflexive_addr_; }

    bool send_invite(std::string_view to_account_id, const LobbyInvite& invite) override;
    void poll(f64 now_seconds);

private:
    LocalIdentity identity_{};
    std::vector<std::string> blocked_accounts_;
    std::vector<FriendRequest> incoming_requests_;

    UdpSocket socket_;
    NetAddress relay_addr_{};
    NetAddress reflexive_addr_{};
    bool relay_enabled_ = false;
    bool relay_connected_ = false;
    f64 last_heartbeat_time_ = -100.0;
    f64 last_relay_reply_time_ = 0.0;
    u64 relay_invite_seq_ = 0;
};

} // namespace gsr::net
