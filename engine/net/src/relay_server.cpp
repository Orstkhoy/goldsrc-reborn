#include "gsr/net/relay_server.hpp"

#include "gsr/net/bitbuf.hpp"
#include "gsr/net/protocol.hpp"

#include <algorithm>
#include <cstring>
#include <string_view>
#include <vector>

namespace gsr::net {

namespace {

constexpr std::size_t kMaxRelayInnerBytes = 1350u;

bool is_valid_legacy_master_query(std::span<const u8> pkt) noexcept {
    // Classic query: 0x31 | region (1B) | "ip:port\0" | "filter\0"
    if (pkt.size() < 12u || pkt.size() > 256u || pkt[0] != 0x31u) return false;
    const auto seed_end = std::find(pkt.begin() + 2, pkt.end(), u8{0});
    return seed_end != pkt.end() && std::find(seed_end + 1, pkt.end(), u8{0}) != pkt.end();
}

void write_header(BitWriter& w, RelayMsgType type) {
    w.write_u32(kGsrRelayMagic);
    w.write_u8(static_cast<u8>(type));
}

} // namespace

RelayServer::Rate* RelayServer::rate_for(u32 ipv4_host, f64 now_s) {
    auto it = rates_.find(ipv4_host);
    if (it == rates_.end()) {
        if (rates_.size() >= kMaxRateEntries) {
            // Windows last one second, so idle entries carry no information worth refusing new peers for
            std::erase_if(rates_, [&](const auto& e) { return now_s - e.second.window_start >= 1.0; });
            if (rates_.size() >= kMaxRateEntries) return nullptr;
        }
        it = rates_.emplace(ipv4_host, Rate{now_s, 0u, 0u, 0u, 0u}).first;
    }
    if (now_s - it->second.window_start >= 1.0) {
        it->second = Rate{now_s, 0u, 0u, 0u, 0u};
    }
    return &it->second;
}

void RelayServer::prune(f64 now_s) {
    if (now_s - last_prune_s_ < 5.0) return;
    last_prune_s_ = now_s;
    std::erase_if(servers_, [&](const auto& e) { return now_s - e.second.last_seen > kServerTtlS; });
    std::erase_if(sessions_, [&](const auto& e) { return now_s - e.second > kSessionTtlS; });
    std::erase_if(rates_, [&](const auto& e) { return now_s - e.second.window_start > 10.0; });
}

void RelayServer::handle_packet(const NetAddress& src, std::span<const u8> datagram, f64 now_s) {
    if (datagram.empty()) return;
    Rate* rate = rate_for(src.ipv4_host, now_s);
    if (rate == nullptr) return;

    // Classic Valve/GoldSrc Master Server query. Our own magic is "1GSR" on the wire and shares the 0x31 lead byte,
    // so it has to be ruled out first.
    const bool is_gsr = datagram.size() >= 4u && BitReader(datagram).read_u32() == kGsrRelayMagic;
    if (!is_gsr && datagram[0] == 0x31u) {
        if (++rate->control_packets > kMaxControlPacketsPerIpPerSec || !is_valid_legacy_master_query(datagram) ||
            ++rate->master_queries > kMaxMasterQueriesPerIpPerSec) {
            return;
        }
        handle_legacy_master_query(src, datagram);
        return;
    }

    BitReader r(datagram);
    const u32 magic = r.read_u32();
    const auto type = static_cast<RelayMsgType>(r.read_u8());
    if (!r.ok() || magic != kGsrRelayMagic) return;

    if (type == RelayMsgType::RelayForward) {
        if (++rate->relay_packets > kMaxRelayPacketsPerIpPerSec) return;
        const u32 dst_ip = r.read_u32();
        const u16 dst_port = r.read_u16();
        const u16 inner_len = r.read_u16();
        const auto inner = r.read_bytes(inner_len);
        if (!r.ok() || dst_ip == 0u || dst_port == 0u || inner.empty() || inner.size() > kMaxRelayInnerBytes) return;
        handle_forward(src, NetAddress{dst_ip, dst_port}, inner, *rate, now_s);
        return;
    }

    if (++rate->control_packets > kMaxControlPacketsPerIpPerSec) return;

    switch (type) {
        case RelayMsgType::MasterHeartbeat: {
            (void)r.read_u16(); // Advertised port: ignored, only the observed endpoint is ever registered
            std::string game_dir = r.read_string();
            if (r.ok()) handle_heartbeat(src, std::move(game_dir), now_s);
            break;
        }
        case RelayMsgType::MasterQuery: {
            const std::string filter_game = r.read_string();
            if (r.ok() && ++rate->master_queries <= kMaxMasterQueriesPerIpPerSec) {
                handle_master_query(src, filter_game);
            }
            break;
        }
        case RelayMsgType::StunPing: {
            BitWriter pong(16);
            write_header(pong, RelayMsgType::StunPong);
            pong.write_u32(src.ipv4_host);
            pong.write_u16(src.port);
            send_(src, pong.span());
            break;
        }
        case RelayMsgType::HolePunchRequest: {
            const u32 target_ip = r.read_u32();
            const u16 target_port = r.read_u16();
            if (r.ok()) handle_hole_punch(src, NetAddress{target_ip, target_port});
            break;
        }
        default:
            break;
    }
}

void RelayServer::handle_legacy_master_query(const NetAddress& src, std::span<const u8> datagram) {
    using namespace std::string_view_literals;
    std::string_view filter_game;
    const std::string_view raw(reinterpret_cast<const char*>(datagram.data()), datagram.size());
    if (const auto pos = raw.find("\\gamedir\\"sv); pos != std::string_view::npos) {
        // The filter ends at the next key or at its NUL terminator
        filter_game = raw.substr(pos + 9u);
        filter_game = filter_game.substr(0u, filter_game.find_first_of("\\\0"sv));
    }

    std::vector<u8> rep = {0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x66u, 0x0Au};
    for (const auto& [addr, srv] : servers_) {
        if (!filter_game.empty() && srv.game_dir != filter_game) continue;
        for (int shift = 24; shift >= 0; shift -= 8) {
            rep.push_back(static_cast<u8>((addr.ipv4_host >> static_cast<u32>(shift)) & 0xFFu));
        }
        rep.push_back(static_cast<u8>((addr.port >> 8u) & 0xFFu));
        rep.push_back(static_cast<u8>(addr.port & 0xFFu));
        if (rep.size() >= 1380u) break;
    }
    rep.insert(rep.end(), 6u, u8{0});
    send_(src, rep);
}

void RelayServer::handle_heartbeat(const NetAddress& src, std::string game_dir, f64 now_s) {
    if (game_dir.empty()) game_dir = "valve";
    auto it = servers_.find(src);
    if (it == servers_.end()) {
        const auto same_ip = std::count_if(servers_.begin(), servers_.end(),
                                           [&](const auto& e) { return e.first.ipv4_host == src.ipv4_host; });
        if (servers_.size() >= kMaxServers || same_ip >= static_cast<std::ptrdiff_t>(kMaxServersPerIp)) return;
        it = servers_.emplace(src, Server{}).first;
    }
    it->second.game_dir = std::move(game_dir);
    it->second.last_seen = now_s;
}

void RelayServer::handle_master_query(const NetAddress& src, const std::string& filter_game) {
    std::vector<NetAddress> list;
    for (const auto& [addr, srv] : servers_) {
        if (!filter_game.empty() && srv.game_dir != filter_game) continue;
        list.push_back(addr);
        if (list.size() >= 200u) break;
    }
    BitWriter out(1400);
    write_header(out, RelayMsgType::MasterList);
    out.write_u16(static_cast<u16>(list.size()));
    for (const auto& a : list) {
        out.write_u32(a.ipv4_host);
        out.write_u16(a.port);
    }
    send_(src, out.span());
}

void RelayServer::handle_hole_punch(const NetAddress& src, const NetAddress& target) {
    if (!is_registered(target)) return;
    const auto send_peer = [&](const NetAddress& dst, const NetAddress& peer) {
        BitWriter w(16);
        write_header(w, RelayMsgType::HolePunchPeer);
        w.write_u32(peer.ipv4_host);
        w.write_u16(peer.port);
        send_(dst, w.span());
    };
    send_peer(src, target);
    send_peer(target, src);
}

void RelayServer::handle_forward(const NetAddress& src, const NetAddress& dst, std::span<const u8> inner, Rate& rate, f64 now_s) {
    if (rate.relay_bytes + inner.size() > kMaxRelayBytesPerIpPerSec) return;

    if (is_registered(dst)) {
        // Peer -> host: remember the pair so that this host, and only this host, may answer
        const SessionKey key{dst, src};
        if (auto it = sessions_.find(key); it != sessions_.end()) {
            it->second = now_s;
        } else if (sessions_.size() < kMaxSessions) {
            sessions_.emplace(key, now_s);
        } else {
            return;
        }
    } else {
        // Host -> peer: only to a peer that recently contacted this registered host through the relay
        const auto it = is_registered(src) ? sessions_.find(SessionKey{src, dst}) : sessions_.end();
        if (it == sessions_.end() || now_s - it->second > kSessionTtlS) return;
    }
    rate.relay_bytes += static_cast<u32>(inner.size());

    BitWriter fwd(inner.size() + 16u);
    write_header(fwd, RelayMsgType::RelayForward);
    fwd.write_u32(src.ipv4_host);
    fwd.write_u16(src.port);
    fwd.write_u16(static_cast<u16>(inner.size()));
    fwd.write_bytes(inner);
    send_(dst, fwd.span());
}

} // namespace gsr::net
