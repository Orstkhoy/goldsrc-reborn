// GoldSrc Reborn — Lightweight Self-Hostable Master Server, Friends Presence & STUN/UDP Relay (v0.9.3)
// Zero external dependencies. Runs on Windows, Linux, and macOS.
// Usage: gsr_relay [--port 27011]

#include "gsr/net/bitbuf.hpp"
#include "gsr/net/protocol.hpp"
#include "gsr/net/udp_socket.hpp"

#include <array>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

volatile std::sig_atomic_t g_running = 1;

void handle_signal(int) {
    g_running = 0;
}

double now_sec() {
    using clock = std::chrono::steady_clock;
    static const auto t0 = clock::now();
    return std::chrono::duration<double>(clock::now() - t0).count();
}

struct RegisteredServer {
    gsr::net::NetAddress addr{};
    std::string game_dir = "valve";
    double last_seen = 0.0;
};

struct PresenceRecord {
    std::string account_id;
    std::string display_name;
    gsr::net::NetAddress endpoint{};
    gsr::u8 presence = 0;
    std::string current_map;
    std::string join_address;
    double last_seen = 0.0;
};

struct IpRateState {
    double window_start = 0.0;
    gsr::u32 packet_count = 0;
    gsr::u32 legacy_master_count = 0;
};

constexpr std::size_t kMaxMasterServers = 2048u;
constexpr std::size_t kMaxUsers = 4096u;
constexpr std::size_t kMaxRateEntries = 4096u;
constexpr gsr::u32 kMaxPacketsPerIpPerSec = 30u;
constexpr gsr::u32 kMaxLegacyMasterPerIpPerSec = 2u;

gsr::u64 addr_key(const gsr::net::NetAddress& a) {
    return (static_cast<gsr::u64>(a.ipv4_host) << 16u) | static_cast<gsr::u64>(a.port);
}

bool is_valid_legacy_master_query(std::span<const gsr::u8> pkt) noexcept {
    // Classic query: 0x31 | region (1B) | "ip:port\0" | "filter\0"
    if (pkt.size() < 12u || pkt.size() > 256u || pkt[0] != 0x31u) {
        return false;
    }
    const char* data = reinterpret_cast<const char*>(pkt.data());
    const void* seed_end = std::memchr(data + 2, '\0', pkt.size() - 2u);
    if (seed_end == nullptr) {
        return false;
    }
    const std::size_t seed_end_idx = static_cast<const char*>(seed_end) - data;
    if (seed_end_idx + 1u >= pkt.size()) {
        return false;
    }
    const void* filter_end = std::memchr(data + seed_end_idx + 1u, '\0', pkt.size() - (seed_end_idx + 1u));
    return filter_end != nullptr;
}

} // namespace

int main(int argc, char** argv) {
    gsr::u16 port = gsr::net::kDefaultRelayPort;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--port") == 0 || std::strcmp(argv[i], "-p") == 0) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "[gsr_relay] Missing value for %s\n", argv[i]);
                return 1;
            }
            const std::string_view port_sv(argv[++i]);
            gsr::u32 parsed_port = 0;
            const auto [ptr, ec] = std::from_chars(port_sv.data(), port_sv.data() + port_sv.size(), parsed_port);
            if (ec != std::errc{} || ptr != port_sv.data() + port_sv.size() || parsed_port < 1u || parsed_port > 65535u) {
                std::fprintf(stderr, "[gsr_relay] Invalid port '%s' (must be 1..65535)\n", port_sv.data());
                return 1;
            }
            port = static_cast<gsr::u16>(parsed_port);
        }
    }

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    gsr::net::UdpSocket sock;
    if (!sock.bind(port, false)) {
        std::fprintf(stderr, "[gsr_relay] Failed to bind UDP port %u\n", static_cast<unsigned>(port));
        return 1;
    }

    std::printf("[gsr_relay] Listening on UDP %u (Master Server + Friends Presence + STUN/Relay)\n",
                static_cast<unsigned>(port));
    std::fflush(stdout);

    std::unordered_map<gsr::u64, RegisteredServer> master_servers;
    std::unordered_map<std::string, PresenceRecord> users;
    std::unordered_map<gsr::u32, IpRateState> rate_limits;

    std::array<gsr::u8, 2048> buf{};
    double last_prune = 0.0;

    while (g_running) {
        gsr::net::NetAddress src{};
        const auto n_opt = sock.try_recv_from(src, buf);
        const double t = now_sec();

        if (!n_opt) {
            if (t - last_prune >= 10.0) {
                last_prune = t;
                for (auto it = master_servers.begin(); it != master_servers.end();) {
                    if (t - it->second.last_seen > 90.0) it = master_servers.erase(it);
                    else ++it;
                }
                for (auto it = users.begin(); it != users.end();) {
                    if (t - it->second.last_seen > 30.0) it = users.erase(it);
                    else ++it;
                }
                for (auto it = rate_limits.begin(); it != rate_limits.end();) {
                    if (t - it->second.window_start > 10.0) it = rate_limits.erase(it);
                    else ++it;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }

        const std::size_t n = *n_opt;
        if (n == 0u) {
            continue;
        }

        // Per-IP rate limiting
        auto rate_it = rate_limits.find(src.ipv4_host);
        if (rate_it == rate_limits.end()) {
            if (rate_limits.size() >= kMaxRateEntries) {
                continue;
            }
            rate_it = rate_limits.emplace(src.ipv4_host, IpRateState{t, 0u, 0u}).first;
        }
        if (t - rate_it->second.window_start >= 1.0) {
            rate_it->second.window_start = t;
            rate_it->second.packet_count = 0u;
            rate_it->second.legacy_master_count = 0u;
        }
        if (++rate_it->second.packet_count > kMaxPacketsPerIpPerSec) {
            continue;
        }

        // Classic Valve/GoldSrc Master Server query ('1' 0x31)
        if (n >= 4u && buf[0] == 0x31u) {
            if (!is_valid_legacy_master_query(std::span<const gsr::u8>(buf.data(), n))) {
                continue;
            }
            if (++rate_it->second.legacy_master_count > kMaxLegacyMasterPerIpPerSec) {
                continue;
            }

            std::string filter_game;
            const std::string_view raw(reinterpret_cast<const char*>(buf.data()), n);
            const auto pos = raw.find("\\gamedir\\");
            if (pos != std::string_view::npos) {
                const auto start = pos + 9u;
                auto end = raw.find_first_of("\\\0", start);
                if (end == std::string_view::npos) end = raw.size();
                filter_game = std::string(raw.substr(start, end - start));
            }

            std::vector<gsr::u8> rep = {0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x66u, 0x0Au};
            for (const auto& [k, srv] : master_servers) {
                if (!filter_game.empty() && srv.game_dir != filter_game) continue;
                rep.push_back(static_cast<gsr::u8>((srv.addr.ipv4_host >> 24u) & 0xFFu));
                rep.push_back(static_cast<gsr::u8>((srv.addr.ipv4_host >> 16u) & 0xFFu));
                rep.push_back(static_cast<gsr::u8>((srv.addr.ipv4_host >> 8u) & 0xFFu));
                rep.push_back(static_cast<gsr::u8>(srv.addr.ipv4_host & 0xFFu));
                rep.push_back(static_cast<gsr::u8>((srv.addr.port >> 8u) & 0xFFu));
                rep.push_back(static_cast<gsr::u8>(srv.addr.port & 0xFFu));
                if (rep.size() >= 1380u) break;
            }
            // Sentinel 0.0.0.0:0
            for (int i = 0; i < 6; ++i) rep.push_back(0u);
            (void)sock.send_to(src, rep);
            continue;
        }

        if (n < 5u) continue;
        gsr::net::BitReader r(std::span<const gsr::u8>(buf.data(), n));
        const gsr::u32 magic = r.read_u32();
        const gsr::u8 type = r.read_u8();
        if (!r.ok() || magic != gsr::net::kGsrRelayMagic) continue;

        switch (static_cast<gsr::net::RelayMsgType>(type)) {
            case gsr::net::RelayMsgType::MasterHeartbeat: {
                const gsr::u16 srv_port = r.read_u16();
                const std::string gdir = r.read_string();
                if (!r.ok()) break;
                gsr::net::NetAddress saddr = src;
                if (srv_port != 0u) saddr.port = srv_port;
                const gsr::u64 key = addr_key(saddr);
                if (master_servers.find(key) != master_servers.end() || master_servers.size() < kMaxMasterServers) {
                    master_servers[key] = RegisteredServer{saddr, gdir.empty() ? "valve" : gdir, t};
                }
                break;
            }
            case gsr::net::RelayMsgType::MasterQuery: {
                const std::string filter_game = r.read_string();
                std::vector<gsr::net::NetAddress> list;
                for (const auto& [k, srv] : master_servers) {
                    if (!filter_game.empty() && srv.game_dir != filter_game) continue;
                    list.push_back(srv.addr);
                    if (list.size() >= 200u) break;
                }
                gsr::net::BitWriter out(1400);
                out.write_u32(gsr::net::kGsrRelayMagic);
                out.write_u8(static_cast<gsr::u8>(gsr::net::RelayMsgType::MasterList));
                out.write_u16(static_cast<gsr::u16>(list.size()));
                for (const auto& a : list) {
                    out.write_u32(a.ipv4_host);
                    out.write_u16(a.port);
                }
                (void)sock.send_to(src, out.span());
                break;
            }
            case gsr::net::RelayMsgType::PresenceUpdate: {
                PresenceRecord rec{};
                rec.account_id = r.read_string();
                rec.display_name = r.read_string();
                rec.presence = r.read_u8();
                rec.current_map = r.read_string();
                rec.join_address = r.read_string();
                rec.endpoint = src;
                rec.last_seen = t;
                if (r.ok() && !rec.account_id.empty()) {
                    if (users.find(rec.account_id) != users.end() || users.size() < kMaxUsers) {
                        users[rec.account_id] = std::move(rec);
                    }
                }
                break;
            }
            case gsr::net::RelayMsgType::FriendsQuery: {
                const gsr::u8 raw_count = r.read_u8();
                const gsr::u8 count = static_cast<gsr::u8>(std::min<gsr::u8>(raw_count, 32u));
                std::vector<std::string> ids;
                ids.reserve(count);
                for (gsr::u8 i = 0; i < count && r.ok(); ++i) {
                    ids.push_back(r.read_string());
                }
                if (!r.ok()) break;

                // Serialize entries bounded to MTU (<= 1380 bytes)
                gsr::net::BitWriter entries_buf(1380);
                gsr::u8 written_count = 0;
                for (const auto& id : ids) {
                    gsr::net::BitWriter one(200);
                    one.write_string(id, 64);
                    if (auto it = users.find(id); it != users.end() && (t - it->second.last_seen) <= 30.0) {
                        one.write_u8(it->second.presence);
                        one.write_string(it->second.current_map, 48);
                        one.write_string(it->second.join_address, 48);
                    } else {
                        one.write_u8(0u); // Offline
                        one.write_string("", 48);
                        one.write_string("", 48);
                    }
                    if (6u + entries_buf.size() + one.size() > 1380u) {
                        break;
                    }
                    entries_buf.write_bytes(one.span());
                    ++written_count;
                }

                gsr::net::BitWriter out(6u + entries_buf.size());
                out.write_u32(gsr::net::kGsrRelayMagic);
                out.write_u8(static_cast<gsr::u8>(gsr::net::RelayMsgType::FriendsStatus));
                out.write_u8(written_count);
                out.write_bytes(entries_buf.span());
                (void)sock.send_to(src, out.span());
                break;
            }
            case gsr::net::RelayMsgType::FriendRequest: {
                const std::string from_id = r.read_string();
                const std::string from_name = r.read_string();
                const std::string target_id = r.read_string();
                if (!r.ok()) break;
                if (auto it = users.find(target_id); it != users.end()) {
                    gsr::net::BitWriter fwd(192);
                    fwd.write_u32(gsr::net::kGsrRelayMagic);
                    fwd.write_u8(static_cast<gsr::u8>(gsr::net::RelayMsgType::FriendRequest));
                    fwd.write_string(from_id, 64);
                    fwd.write_string(from_name, 32);
                    (void)sock.send_to(it->second.endpoint, fwd.span());
                }
                break;
            }
            case gsr::net::RelayMsgType::LobbyInvite: {
                const std::string from_id = r.read_string();
                const std::string from_name = r.read_string();
                const std::string target_id = r.read_string();
                const std::string inv_code = r.read_string();
                const std::string srv_addr = r.read_string();
                const std::string map_name = r.read_string();
                const gsr::u8 gmode = r.read_u8();
                if (!r.ok()) break;
                if (auto it = users.find(target_id); it != users.end()) {
                    gsr::net::BitWriter fwd(256);
                    fwd.write_u32(gsr::net::kGsrRelayMagic);
                    fwd.write_u8(static_cast<gsr::u8>(gsr::net::RelayMsgType::LobbyInvite));
                    fwd.write_string(from_id, 64);
                    fwd.write_string(from_name, 32);
                    fwd.write_string(inv_code, 32);
                    fwd.write_string(srv_addr, 48);
                    fwd.write_string(map_name, 48);
                    fwd.write_u8(gmode);
                    (void)sock.send_to(it->second.endpoint, fwd.span());
                }
                break;
            }
            case gsr::net::RelayMsgType::StunPing: {
                gsr::net::BitWriter pong(16);
                pong.write_u32(gsr::net::kGsrRelayMagic);
                pong.write_u8(static_cast<gsr::u8>(gsr::net::RelayMsgType::StunPong));
                pong.write_u32(src.ipv4_host);
                pong.write_u16(src.port);
                (void)sock.send_to(src, pong.span());
                break;
            }
            case gsr::net::RelayMsgType::HolePunchRequest: {
                const std::string target_id = r.read_string();
                if (!r.ok()) break;
                if (auto it = users.find(target_id); it != users.end()) {
                    // Send each peer the other's reflexive endpoint
                    gsr::net::BitWriter to_src(16);
                    to_src.write_u32(gsr::net::kGsrRelayMagic);
                    to_src.write_u8(static_cast<gsr::u8>(gsr::net::RelayMsgType::HolePunchPeer));
                    to_src.write_u32(it->second.endpoint.ipv4_host);
                    to_src.write_u16(it->second.endpoint.port);
                    (void)sock.send_to(src, to_src.span());

                    gsr::net::BitWriter to_dst(16);
                    to_dst.write_u32(gsr::net::kGsrRelayMagic);
                    to_dst.write_u8(static_cast<gsr::u8>(gsr::net::RelayMsgType::HolePunchPeer));
                    to_dst.write_u32(src.ipv4_host);
                    to_dst.write_u16(src.port);
                    (void)sock.send_to(it->second.endpoint, to_dst.span());
                }
                break;
            }
            default:
                break;
        }
    }

    std::printf("[gsr_relay] Shutting down.\n");
    return 0;
}
