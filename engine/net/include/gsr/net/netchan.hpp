#pragma once

#include "gsr/core/types.hpp"
#include "gsr/net/protocol.hpp"
#include "gsr/net/udp_socket.hpp"

#include <array>
#include <deque>
#include <span>
#include <vector>

namespace gsr::net {

struct NetChannelStats {
    u32 packets_sent = 0;
    u32 packets_received = 0;
    u32 packets_dropped = 0;
    f32 rtt_ms = 0.0f;
    f32 rolling_packet_loss_pct = 0.0f;
    u64 bytes_sent = 0;
    u64 bytes_received = 0;
};

// Sends a UDP datagram directly to `target`, or wraps it in a `RelayForward (24)` envelope via `relay_addr`
// when `use_relay` is enabled (symmetric-NAT fallback).
[[nodiscard]] bool send_via_optional_relay(
    const UdpSocket& sock,
    const NetAddress& target,
    const NetAddress& relay_addr,
    bool use_relay,
    std::span<const u8> payload
);

// Quake/GoldSrc-inspired dual-channel (reliable + unreliable) UDP transport with
// 32-bit ACK history, rolling 3-second packet-loss window, RTT tracking, transparent
// multi-fragment reassembly, and optional RelayForward tunneling.
class NetChannel {
public:
    void reset(NetAddress remote, f64 now_seconds);
    void set_relay_tunnel(NetAddress relay_addr, bool enabled) noexcept {
        relay_addr_ = relay_addr;
        use_relay_ = enabled && relay_addr.valid();
    }
    [[nodiscard]] bool uses_relay_tunnel() const noexcept { return use_relay_; }
    [[nodiscard]] const NetAddress& relay_address() const noexcept { return relay_addr_; }

    void queue_reliable(std::span<const u8> message_bytes);
    void queue_unreliable(std::span<const u8> message_bytes);

    // Flushes queued reliable + unreliable messages into one or more UDP datagrams.
    void transmit(const UdpSocket& sock, f64 now_seconds);

    // Processes an incoming connected datagram (non-OOB).
    // Returns reassembled payload bytes when a complete frame is ready (may be empty if fragment pending).
    bool process_packet(std::span<const u8> datagram, f64 now_seconds, std::vector<u8>& out_payload);

    [[nodiscard]] const NetAddress& remote() const noexcept { return remote_; }
    [[nodiscard]] f64 last_received_time() const noexcept { return last_recv_time_; }
    [[nodiscard]] u32 ping_ms() const noexcept { return static_cast<u32>(stats_.rtt_ms + 0.5f); }
    [[nodiscard]] f32 rolling_loss_pct(f64 now_seconds) const noexcept;
    [[nodiscard]] const NetChannelStats& stats() const noexcept { return stats_; }

private:
    struct SentRecord {
        u32 seq = 0;
        f64 sent_time = 0.0;
        bool acked = false;
    };

    struct LossBucket {
        i64 bucket_id = -1;
        u32 expected = 0;
        u32 lost = 0;
    };

    void record_loss_sample(f64 now_seconds, u32 expected_add, u32 lost_add) noexcept;

    NetAddress remote_{};
    NetAddress relay_addr_{};
    bool use_relay_ = false;
    u32 out_seq_ = 1;
    u32 in_seq_ = 0;
    u32 in_ack_bits_ = 0;
    u32 last_remote_ack_ = 0;
    f64 last_recv_time_ = 0.0;

    // Reliable stream (stop-and-wait GoldSrc style per reliable batch, resent if unacked)
    u32 reliable_seq_ = 0;
    u32 last_acked_reliable_seq_ = 0;
    u32 in_reliable_seq_ = 0;
    f64 reliable_send_time_ = 0.0;
    bool needs_ack_ = false;
    std::vector<u8> inflight_reliable_;
    std::deque<std::vector<u8>> pending_reliable_;
    std::vector<u8> unreliable_buf_;

    // Fragment reassembly state
    u32 reasm_seq_ = 0;
    u8 reasm_total_ = 0;
    u8 reasm_received_ = 0;
    bool reasm_has_reliable_ = false;
    u32 reasm_completed_seq_ = 0;
    bool has_reasm_completed_ = false;
    u32 reasm_pkt_count_ = 0;
    u64 reasm_pkt_bytes_ = 0;
    f64 reasm_start_time_ = 0.0;
    std::vector<std::vector<u8>> reasm_parts_;

    std::array<SentRecord, 64> sent_history_{};
    std::array<LossBucket, 6> loss_ring_{}; // 6 x 0.5s = rolling 3.0s NetGraph loss window
    NetChannelStats stats_{};
};

} // namespace gsr::net
