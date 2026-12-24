#pragma once

#include "gsr/core/types.hpp"
#include "gsr/net/udp_socket.hpp"

#include <functional>
#include <span>
#include <string>
#include <unordered_map>

namespace gsr::net {

// Transport-independent core of `tools/gsr_relay.cpp`: master list, STUN, hole-punching and RelayForward tunneling.
// All state is bounded, and forwarding is limited to registered hosts and the peers that contacted them.
class RelayServer {
public:
    using SendFn = std::function<void(const NetAddress& dst, std::span<const u8> payload)>;

    static constexpr std::size_t kMaxServers = 2048u;
    static constexpr u32 kMaxServersPerIp = 16u;
    static constexpr std::size_t kMaxRateEntries = 4096u;
    static constexpr std::size_t kMaxSessions = 8192u;
    static constexpr u32 kMaxControlPacketsPerIpPerSec = 60u;
    static constexpr u32 kMaxMasterQueriesPerIpPerSec = 2u;
    static constexpr u32 kMaxRelayPacketsPerIpPerSec = 360u;
    static constexpr u32 kMaxRelayBytesPerIpPerSec = 262144u; // 256 KiB/s
    static constexpr f64 kServerTtlS = 90.0;
    static constexpr f64 kSessionTtlS = 60.0;

    explicit RelayServer(SendFn send) : send_(std::move(send)) {}

    void handle_packet(const NetAddress& src, std::span<const u8> datagram, f64 now_s);
    // Expires stale servers, peer sessions and rate windows. Cheap to call every loop iteration, busy or idle.
    void prune(f64 now_s);

    [[nodiscard]] std::size_t server_count() const noexcept { return servers_.size(); }
    [[nodiscard]] bool is_registered(const NetAddress& a) const { return servers_.contains(a); }

private:
    struct Server {
        std::string game_dir = "valve";
        f64 last_seen = 0.0;
    };
    struct Rate {
        f64 window_start = 0.0;
        u32 control_packets = 0;
        u32 master_queries = 0;
        u32 relay_packets = 0;
        u32 relay_bytes = 0;
    };
    struct SessionKey {
        NetAddress host{};
        NetAddress peer{};
        bool operator==(const SessionKey&) const noexcept = default;
    };
    struct SessionKeyHash {
        std::size_t operator()(const SessionKey& k) const noexcept {
            const NetAddressHash h{};
            return h(k.host) * 1099511628211ull ^ h(k.peer);
        }
    };

    [[nodiscard]] Rate* rate_for(u32 ipv4_host, f64 now_s);
    void handle_legacy_master_query(const NetAddress& src, std::span<const u8> datagram);
    void handle_heartbeat(const NetAddress& src, std::string game_dir, f64 now_s);
    void handle_master_query(const NetAddress& src, const std::string& filter_game);
    void handle_hole_punch(const NetAddress& src, const NetAddress& target);
    void handle_forward(const NetAddress& src, const NetAddress& dst, std::span<const u8> inner, Rate& rate, f64 now_s);

    SendFn send_;
    std::unordered_map<NetAddress, Server, NetAddressHash> servers_;
    std::unordered_map<u32, Rate> rates_;
    std::unordered_map<SessionKey, f64, SessionKeyHash> sessions_; // value = last peer -> host packet
    f64 last_prune_s_ = 0.0;
};

} // namespace gsr::net
