#pragma once

#include "gsr/core/types.hpp"
#include "gsr/net/udp_socket.hpp"

#include <array>
#include <cctype>
#include <random>
#include <string>
#include <string_view>

namespace gsr::net {

// Stateless Crockford Base32 Room Code codec ("GSR-XXXX-XXXX-XXXXX")
// Encodes 32-bit IPv4 + 16-bit UDP port + 16-bit ephemeral session token + 1 parity bit (65 bits = 13 chars).
// Zero accounts, zero identity files on disk, zero background polling.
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
        while (!code.empty() && std::isspace(static_cast<unsigned char>(code.front()))) {
            code.remove_prefix(1);
        }
        while (!code.empty() && std::isspace(static_cast<unsigned char>(code.back()))) {
            code.remove_suffix(1);
        }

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

[[nodiscard]] inline bool parse_invite_link(std::string_view raw, NetAddress& out_addr, u16& out_token) noexcept {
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

[[nodiscard]] inline std::string format_invite_link(std::string_view invite_code) {
    return "goldsrc-reborn://join/" + std::string(invite_code);
}

[[nodiscard]] inline u16 derive_invite_token(std::string_view host_secret, u32 session_id, u64 bucket_5min) noexcept {
    u64 h = 14695981039346656037ull;
    auto mix_sv = [&](std::string_view sv) noexcept {
        for (unsigned char c : sv) {
            h ^= static_cast<u64>(c);
            h *= 1099511628211ull;
        }
    };
    mix_sv(host_secret);
    mix_sv("|");
    mix_sv(std::to_string(session_id));
    mix_sv("|");
    mix_sv(std::to_string(bucket_5min));
    const u16 tok = static_cast<u16>((h ^ (h >> 16u) ^ (h >> 32u)) & 0xFFFFu);
    return tok == 0u ? 1u : tok;
}

[[nodiscard]] inline std::string generate_ephemeral_room_secret() {
    std::random_device rd;
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64u);
    for (int i = 0; i < 8; ++i) {
        const u32 w = rd();
        for (int b = 0; b < 8; ++b) {
            out.push_back(kHex[(w >> (b * 4)) & 0xFu]);
        }
    }
    return out;
}

} // namespace gsr::net
