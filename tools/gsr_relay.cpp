// GoldSrc Reborn — Lightweight Self-Hostable Master Server, Friends Presence & STUN/UDP Relay (v0.9.3)
// Zero external dependencies. Runs on Windows, Linux, and macOS.
// Usage: gsr_relay [--port 27011]

#include "gsr/net/bitbuf.hpp"
#include "gsr/net/protocol.hpp"
#include "gsr/net/udp_socket.hpp"

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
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

gsr::u64 addr_key(const gsr::net::NetAddress& a) {
    return (static_cast<gsr::u64>(a.ipv4_host) << 16u) | static_cast<gsr::u64>(a.port);
}

} // namespace

int main(int argc, char** argv) {
    gsr::u16 port = gsr::net::kDefaultRelayPort;
    for (int i = 1; i < argc; ++i) {
        if ((std::strcmp(argv[i], "--port") == 0 || std::strcmp(argv[i], "-p") == 0) && i + 1 < argc) {
            port = static_cast<gsr::u16>(std::atoi(argv[++i]));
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

    std::array<gsr::u8, 2048> buf{};
    double last_prune = 0.0;

    while (g_running) {
        gsr::net::NetAddress src{};
        const std::size_t n = sock.recv_from(src, buf);
        const double t = now_sec();

        if (n == 0) {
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
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }

        // Classic Valve/GoldSrc Master Server query ('1' 0x31)
        if (n >= 4u && buf[0] == 0x31u) {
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
                master_servers[addr_key(saddr)] = RegisteredServer{saddr, gdir.empty() ? "valve" : gdir, t};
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
                    users[rec.account_id] = std::move(rec);
                }
                break;
            }
            case gsr::net::RelayMsgType::FriendsQuery: {
                const gsr::u8 count = r.read_u8();
                std::vector<std::string> ids;
                for (gsr::u8 i = 0; i < count && r.ok(); ++i) {
                    ids.push_back(r.read_string());
                }
                gsr::net::BitWriter out(1400);
                out.write_u32(gsr::net::kGsrRelayMagic);
                out.write_u8(static_cast<gsr::u8>(gsr::net::RelayMsgType::FriendsStatus));
                out.write_u8(static_cast<gsr::u8>(ids.size()));
                for (const auto& id : ids) {
                    out.write_string(id, 64);
                    if (auto it = users.find(id); it != users.end() && (t - it->second.last_seen) <= 30.0) {
                        out.write_u8(it->second.presence);
                        out.write_string(it->second.current_map, 48);
                        out.write_string(it->second.join_address, 48);
                    } else {
                        out.write_u8(0u); // Offline
                        out.write_string("", 48);
                        out.write_string("", 48);
                    }
                }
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
