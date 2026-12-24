#include "test_harness.hpp"

#include "gsr/net/protocol.hpp"
#include "gsr/net/relay_server.hpp"

#include <optional>

namespace {

using namespace gsr;
using net::NetAddress;
using net::RelayMsgType;

net::BitWriter relay_msg(RelayMsgType type) {
    net::BitWriter w(64);
    w.write_u32(net::kGsrRelayMagic);
    w.write_u8(static_cast<u8>(type));
    return w;
}

net::BitWriter heartbeat(std::string_view game, u16 advertised_port = 0u) {
    auto w = relay_msg(RelayMsgType::MasterHeartbeat);
    w.write_u16(advertised_port);
    w.write_string(game, 32);
    return w;
}

net::BitWriter forward(const NetAddress& addr, std::span<const u8> inner) {
    auto w = relay_msg(RelayMsgType::RelayForward);
    w.write_u32(addr.ipv4_host);
    w.write_u16(addr.port);
    w.write_u16(static_cast<u16>(inner.size()));
    w.write_bytes(inner);
    return w;
}

void test_relay_server_rules() {
    std::vector<std::pair<NetAddress, std::vector<u8>>> sent;
    net::RelayServer relay([&](const NetAddress& dst, std::span<const u8> p) {
        sent.emplace_back(dst, std::vector<u8>(p.begin(), p.end()));
    });
    const NetAddress host{0x0A000001u, 27015u};
    const NetAddress peer{0x0A000002u, 40000u};
    const NetAddress stranger{0x0A000003u, 40000u};
    const std::array<u8, 3> data{1u, 2u, 3u};
    f64 t = 100.0;

    // Only the observed endpoint is registered, never an advertised port
    relay.handle_packet(host, heartbeat("cstrike", 9999u).span(), t);
    expect(relay.is_registered(host) && !relay.is_registered({host.ipv4_host, 9999u}) && relay.server_count() == 1u,
           "Relay: heartbeat registers only the endpoint it came from");

    // Hosts can answer peers that contacted them, and nobody else
    relay.handle_packet(host, forward(peer, data).span(), t);
    expect(sent.empty(), "Relay: host cannot forward to a peer that never contacted it");
    relay.handle_packet(peer, forward(host, data).span(), t);
    expect(sent.size() == 1u && sent[0].first == host, "Relay: peer reaches a registered host");
    relay.handle_packet(host, forward(peer, data).span(), t + 1.0);
    expect(sent.size() == 2u && sent[1].first == peer, "Relay: host answers the peer that contacted it");
    relay.handle_packet(host, forward(stranger, data).span(), t + 1.0);
    relay.handle_packet(stranger, forward(peer, data).span(), t + 1.0);
    expect(sent.size() == 2u, "Relay: no forwarding between endpoints without a host session");
    relay.handle_packet(host, heartbeat("cstrike").span(), t + 70.0);
    relay.handle_packet(host, forward(peer, data).span(), t + 70.0);
    expect(sent.size() == 2u, "Relay: idle host/peer sessions expire");

    // One address cannot fill the server list
    for (u16 p = 1u; p <= 50u; ++p) relay.handle_packet({0x0A000009u, p}, heartbeat("valve").span(), t + 71.0);
    expect(relay.server_count() == 1u + net::RelayServer::kMaxServersPerIp, "Relay: registrations are capped per address");

    // Classic master query: `\gamedir\cstrike` ends at its NUL terminator, not at the end of the datagram
    using namespace std::string_view_literals;
    const std::string_view query = "1\xFF" "0.0.0.0:0\0\\gamedir\\cstrike\0"sv;
    sent.clear();
    relay.handle_packet(peer, {reinterpret_cast<const u8*>(query.data()), query.size()}, t + 72.0);
    expect(sent.size() == 1u && sent[0].second.size() == 6u + 6u + 6u && sent[0].second[6] == 0x0Au && sent[0].second[9] == 1u,
           "Relay: classic gamedir filter returns the matching server");

    // Expiry runs while the relay is busy, and a full rate table never locks out new peers for good
    for (u32 i = 0u; i < net::RelayServer::kMaxRateEntries; ++i) {
        relay.handle_packet({0x0B000000u + i, 1u}, relay_msg(RelayMsgType::StunPing).span(), t + 80.0);
    }
    sent.clear();
    relay.handle_packet({0x0C000001u, 1u}, relay_msg(RelayMsgType::StunPing).span(), t + 82.0);
    expect(sent.size() == 1u, "Relay: new peers are served once old rate windows lapse");
    relay.prune(t + 300.0);
    expect(relay.server_count() == 0u, "Relay: stale servers expire");
}

void test_relay_envelopes_only_from_configured_relay() {
    net::UdpSocket relay_sock, other_sock;
    expect(relay_sock.bind_loopback(0).ok() && other_sock.bind_loopback(0).ok(), "Relay trust: sockets bind");

    physics::BspCollisionWorld col;
    net::NetServer srv;
    net::ServerConfig cfg{};
    cfg.port = 0;
    cfg.lan_only = false;
    cfg.master_address = NetAddress::loopback(relay_sock.local_port());
    expect(static_cast<bool>(srv.start(cfg)), "Relay trust: server starts");
    const auto srv_addr = NetAddress::loopback(srv.bound_port());

    net::BitWriter info(32);
    info.write_u32(net::kOobMagic);
    info.write_u8(static_cast<u8>(net::OobType::A2S_InfoQuery));
    info.write_cstr("Source Engine Query");
    const auto envelope = forward({0x0A000002u, 40000u}, info.span());

    f64 now = 1.0;
    auto forwarded_replies = [&](net::UdpSocket& from) {
        (void)from.send_to(srv_addr, envelope.span());
        int replies = 0;
        for (int i = 0; i < 20; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            srv.tick(col, now += 0.01, 0.01f);
            std::array<u8, 2048> buf{};
            NetAddress src{};
            while (const auto n = from.try_recv_from(src, buf)) {
                if (*n > 5u && buf[4] == static_cast<u8>(RelayMsgType::RelayForward)) ++replies;
            }
        }
        return replies;
    };
    expect(forwarded_replies(other_sock) == 0, "Relay trust: server ignores envelopes from anyone but its relay");
    expect(forwarded_replies(relay_sock) == 1, "Relay trust: server answers envelopes from its configured relay");
    srv.stop();
}

void test_join_attempts_are_rate_limited() {
    net::UdpSocket sock;
    expect(sock.bind_loopback(0).ok(), "Join limit: socket binds");
    physics::BspCollisionWorld col;
    net::NetServer srv;
    net::ServerConfig cfg{};
    cfg.port = 0;
    cfg.password = "correct horse";
    expect(static_cast<bool>(srv.start(cfg)), "Join limit: server starts");
    const auto srv_addr = NetAddress::loopback(srv.bound_port());

    f64 now = 1.0;
    // Sends one out-of-band request and returns the first reply that is not a relay/in-band packet
    auto request = [&](const net::BitWriter& w) -> std::vector<u8> {
        (void)sock.send_to(srv_addr, w.span());
        for (int i = 0; i < 100; ++i) {
            srv.tick(col, now += 0.001, 0.001f);
            std::array<u8, 2048> buf{};
            NetAddress src{};
            if (const auto n = sock.try_recv_from(src, buf); n && *n >= 5u) {
                return {buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(*n)};
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return {};
    };
    auto try_join = [&](std::string_view password) {
        net::BitWriter gc(8);
        gc.write_u32(net::kOobMagic);
        gc.write_u8(static_cast<u8>(net::OobType::C2S_GetChallenge));
        const auto ch = request(gc);
        if (ch.size() < 9u) return false;
        net::BitReader r(std::span<const u8>(ch).subspan(5));
        net::BitWriter cn(96);
        cn.write_u32(net::kOobMagic);
        cn.write_u8(static_cast<u8>(net::OobType::C2S_Connect));
        cn.write_u8(net::kGsrProtocolVersion);
        cn.write_string("Tester");
        cn.write_u32(r.read_u32());
        cn.write_string(password);
        const auto rep = request(cn);
        return rep.size() >= 5u && rep[4] == static_cast<u8>(net::OobType::S2C_Accept);
    };

    for (int i = 0; i < 8; ++i) expect(!try_join("wrong"), "Join limit: wrong password is rejected");
    expect(!try_join(cfg.password), "Join limit: address is locked out after repeated failures");
    srv.register_invite_token(4242u, now + 300.0);
    expect(!try_join("#GSRTOK:4242"), "Join limit: lockout also covers Room Code tokens");
    now += 61.0;
    expect(try_join("#GSRTOK:4242"), "Join limit: a valid Room Code works again after the lockout");
    srv.stop();
}

} // namespace

void run_net_hardening_tests() {
    test_relay_server_rules();
    test_relay_envelopes_only_from_configured_relay();
    test_join_attempts_are_rate_limited();
}
