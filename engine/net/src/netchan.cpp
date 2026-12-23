#include "gsr/net/netchan.hpp"

#include "gsr/net/bitbuf.hpp"

#include <algorithm>
#include <cmath>

namespace gsr::net {

namespace {

constexpr u32 kFlagHasReliable = 1u << 31u;
constexpr u32 kSeqMask         = 0x7FFFFFFFu;
constexpr std::size_t kMaxReliableBatchBytes = kMaxFragmentPayload * 4u;
constexpr std::size_t kMaxPendingReliable = 512u;
constexpr i32 kMaxSeqWindow    = 65536;

bool seq_gt(u32 a, u32 b) noexcept {
    return static_cast<i32>(a - b) > 0;
}

bool seq_ge(u32 a, u32 b) noexcept {
    return static_cast<i32>(a - b) >= 0;
}

i32 seq31_diff(u32 a, u32 b) noexcept {
    return static_cast<i32>((a - b) << 1u) >> 1;
}

i64 loss_bucket_for_time(f64 now_seconds) noexcept {
    const f64 clamped = std::isfinite(now_seconds) ? std::max(0.0, now_seconds) : 0.0;
    return static_cast<i64>(std::floor(clamped * 2.0));
}

} // namespace

bool send_via_optional_relay(
    const UdpSocket& sock,
    const NetAddress& target,
    const NetAddress& relay_addr,
    bool use_relay,
    std::span<const u8> payload
) {
    if (!sock.is_open() || !target.valid() || payload.empty()) {
        return false;
    }
    if (!use_relay || !relay_addr.valid()) {
        return sock.send_to(target, payload);
    }
    if (payload.size() > 1350u) {
        return false;
    }
    BitWriter env(payload.size() + 16u);
    env.write_u32(kGsrRelayMagic);
    env.write_u8(static_cast<u8>(RelayMsgType::RelayForward));
    env.write_u32(target.ipv4_host);
    env.write_u16(target.port);
    env.write_u16(static_cast<u16>(payload.size()));
    env.write_bytes(payload);
    return sock.send_to(relay_addr, env.span());
}

void NetChannel::reset(NetAddress remote, f64 now_seconds) {
    remote_ = remote;
    out_seq_ = 1;
    in_seq_ = 0;
    in_ack_bits_ = 0;
    last_remote_ack_ = 0;
    last_recv_time_ = now_seconds;
    reliable_seq_ = 0;
    last_acked_reliable_seq_ = 0;
    in_reliable_seq_ = 0;
    reliable_send_time_ = 0.0;
    needs_ack_ = false;
    inflight_reliable_.clear();
    pending_reliable_.clear();
    unreliable_buf_.clear();
    reasm_seq_ = 0;
    reasm_total_ = 0;
    reasm_received_ = 0;
    reasm_has_reliable_ = false;
    reasm_completed_seq_ = 0;
    has_reasm_completed_ = false;
    reasm_pkt_count_ = 0;
    reasm_pkt_bytes_ = 0;
    reasm_start_time_ = 0.0;
    reasm_parts_.clear();
    sent_history_.fill({});
    loss_ring_.fill({});
    stats_ = {};
}

void NetChannel::record_loss_sample(f64 now_seconds, u32 expected_add, u32 lost_add) noexcept {
    if (expected_add == 0u) return;
    const i64 bid = loss_bucket_for_time(now_seconds);
    auto& slot = loss_ring_[static_cast<std::size_t>(bid % static_cast<i64>(loss_ring_.size()))];
    if (slot.bucket_id != bid) {
        slot.bucket_id = bid;
        slot.expected = 0u;
        slot.lost = 0u;
    }
    slot.expected += expected_add;
    slot.lost += std::min(lost_add, expected_add);
    stats_.rolling_packet_loss_pct = rolling_loss_pct(now_seconds);
}

f32 NetChannel::rolling_loss_pct(f64 now_seconds) const noexcept {
    const i64 now_bid = loss_bucket_for_time(now_seconds);
    const i64 window_len = static_cast<i64>(loss_ring_.size());
    u64 total_expected = 0u;
    u64 total_lost = 0u;
    for (const auto& b : loss_ring_) {
        if (b.bucket_id >= 0 && b.bucket_id <= now_bid && (now_bid - b.bucket_id) < window_len) {
            total_expected += b.expected;
            total_lost += b.lost;
        }
    }
    if (total_expected == 0u) {
        return 0.0f;
    }
    return std::clamp(
        100.0f * static_cast<f32>(total_lost) / static_cast<f32>(total_expected),
        0.0f,
        100.0f
    );
}

void NetChannel::queue_reliable(std::span<const u8> message_bytes) {
    if (message_bytes.empty() || message_bytes.size() > kMaxReliableBatchBytes) return;
    if (pending_reliable_.size() >= kMaxPendingReliable) return;
    pending_reliable_.emplace_back(message_bytes.begin(), message_bytes.end());
}

void NetChannel::queue_unreliable(std::span<const u8> message_bytes) {
    if (message_bytes.empty()) return;
    if (unreliable_buf_.size() + message_bytes.size() <= kMaxFragmentPayload * 6u) {
        unreliable_buf_.insert(unreliable_buf_.end(), message_bytes.begin(), message_bytes.end());
    }
}

void NetChannel::transmit(const UdpSocket& sock, f64 now_seconds) {
    if (!sock.is_open() || !remote_.valid()) {
        return;
    }
    stats_.rolling_packet_loss_pct = rolling_loss_pct(now_seconds);

    if (inflight_reliable_.empty() && !pending_reliable_.empty()) {
        while (!pending_reliable_.empty() && pending_reliable_.front().size() > kMaxReliableBatchBytes) {
            pending_reliable_.pop_front();
        }
        if (!pending_reliable_.empty()) {
            ++reliable_seq_;
            while (!pending_reliable_.empty() &&
                   inflight_reliable_.size() + pending_reliable_.front().size() <= kMaxReliableBatchBytes) {
                const auto& msg = pending_reliable_.front();
                inflight_reliable_.insert(inflight_reliable_.end(), msg.begin(), msg.end());
                pending_reliable_.pop_front();
            }
            reliable_send_time_ = 0.0;
        }
    }

    const bool need_resend_reliable =
        !inflight_reliable_.empty() &&
        (reliable_send_time_ == 0.0 || (now_seconds - reliable_send_time_) >= 0.18);

    if (!need_resend_reliable && unreliable_buf_.empty() && !needs_ack_) {
        return;
    }
    needs_ack_ = false;

    BitWriter logical(inflight_reliable_.size() + unreliable_buf_.size() + 16u);
    const bool carry_reliable = need_resend_reliable;
    if (carry_reliable) {
        logical.write_u32(reliable_seq_);
        logical.write_u16(static_cast<u16>(inflight_reliable_.size()));
        logical.write_bytes(inflight_reliable_);
        reliable_send_time_ = now_seconds;
    }
    if (!unreliable_buf_.empty()) {
        logical.write_bytes(unreliable_buf_);
        unreliable_buf_.clear();
    }

    const auto payload = logical.span();
    const u32 seq = out_seq_++ & kSeqMask;
    const u32 wire_seq = seq | (carry_reliable ? kFlagHasReliable : 0u);
    const u8 total_frags = static_cast<u8>(
        std::max<std::size_t>(1u, (payload.size() + kMaxFragmentPayload - 1u) / kMaxFragmentPayload)
    );

    auto& prev_rec = sent_history_[seq % sent_history_.size()];
    if (prev_rec.seq != 0u && prev_rec.seq != seq && seq31_diff(last_remote_ack_, prev_rec.seq) > 32) {
        record_loss_sample(now_seconds, 1u, prev_rec.acked ? 0u : 1u);
    }
    prev_rec = SentRecord{seq, now_seconds, false};

    for (u8 frag_idx = 0; frag_idx < total_frags; ++frag_idx) {
        const std::size_t offset = static_cast<std::size_t>(frag_idx) * kMaxFragmentPayload;
        const std::size_t chunk_len = std::min(kMaxFragmentPayload, payload.size() - offset);

        BitWriter pkt(chunk_len + 24u);
        pkt.write_u32(wire_seq);
        pkt.write_u32(in_seq_);
        pkt.write_u32(in_ack_bits_);
        pkt.write_u32(in_reliable_seq_);
        pkt.write_u8(frag_idx);
        pkt.write_u8(total_frags);
        pkt.write_bytes(payload.subspan(offset, chunk_len));

        if (send_via_optional_relay(sock, remote_, relay_addr_, use_relay_, pkt.span())) {
            ++stats_.packets_sent;
            stats_.bytes_sent += pkt.size();
        }
    }
}

bool NetChannel::process_packet(std::span<const u8> datagram, f64 now_seconds, std::vector<u8>& out_payload) {
    out_payload.clear();
    if (datagram.size() < 18u) {
        return false;
    }

    BitReader r(datagram);
    const u32 wire_seq = r.read_u32();
    const u32 remote_ack = r.read_u32();
    const u32 remote_ack_bits = r.read_u32();
    const u32 remote_rel_ack = r.read_u32();
    const u8 frag_idx = r.read_u8();
    const u8 total_frags = r.read_u8();
    if (!r.ok() || total_frags == 0 || frag_idx >= total_frags || total_frags > 16u) {
        return false;
    }

    const bool has_reliable = (wire_seq & kFlagHasReliable) != 0u;
    const u32 seq = wire_seq & kSeqMask;

    const auto chunk = r.read_bytes(r.remaining());
    if (total_frags > 1u && chunk.empty()) {
        return false;
    }

    const i32 seq_delta = seq31_diff(seq, in_seq_);
    if (seq_delta > kMaxSeqWindow) {
        return false;
    }
    if (seq_gt(remote_rel_ack, reliable_seq_)) {
        return false;
    }

    if (total_frags == 1u) {
        if (seq_delta <= 0) {
            return false;
        }
    } else {
        if (has_reasm_completed_ && seq == reasm_completed_seq_) {
            return false;
        }
        const bool matches_active_reasm = (reasm_total_ > 0u && seq == reasm_seq_);
        if (seq_delta <= 0 && !matches_active_reasm) {
            return false;
        }
        if (matches_active_reasm && (total_frags != reasm_total_ || has_reliable != reasm_has_reliable_)) {
            return false;
        }
    }

    std::vector<u8> assembled;
    u32 completed_pkt_count = 1u;
    u64 completed_pkt_bytes = datagram.size();

    if (total_frags == 1u) {
        assembled.assign(chunk.begin(), chunk.end());
    } else {
        if (reasm_total_ == 0u || seq != reasm_seq_) {
            if (reasm_total_ > 0u && seq31_diff(seq, reasm_seq_) <= 0 &&
                (now_seconds - reasm_start_time_) <= 1.0) {
                return false;
            }
            reasm_seq_ = seq;
            reasm_total_ = total_frags;
            reasm_received_ = 0;
            reasm_has_reliable_ = has_reliable;
            reasm_pkt_count_ = 0;
            reasm_pkt_bytes_ = 0;
            reasm_start_time_ = now_seconds;
            reasm_parts_.assign(total_frags, {});
        }
        if (reasm_parts_[frag_idx].empty()) {
            reasm_parts_[frag_idx].assign(chunk.begin(), chunk.end());
            ++reasm_received_;
            ++reasm_pkt_count_;
            reasm_pkt_bytes_ += datagram.size();
        }
        if (reasm_received_ < reasm_total_) {
            return false;
        }
        for (const auto& part : reasm_parts_) {
            assembled.insert(assembled.end(), part.begin(), part.end());
        }
        completed_pkt_count = reasm_pkt_count_;
        completed_pkt_bytes = reasm_pkt_bytes_;
        reasm_completed_seq_ = seq;
        has_reasm_completed_ = true;
        reasm_parts_.clear();
        reasm_total_ = 0;
        reasm_received_ = 0;
        reasm_has_reliable_ = false;
        reasm_pkt_count_ = 0;
        reasm_pkt_bytes_ = 0;
    }

    BitReader ar(assembled);
    if (has_reliable) {
        const u32 rel_seq = ar.read_u32();
        const u16 rel_len = ar.read_u16();
        const auto rel_bytes = ar.read_bytes(rel_len);
        if (!ar.ok()) {
            return false;
        }
        if (rel_seq == in_reliable_seq_ + 1u) {
            in_reliable_seq_ = rel_seq;
            needs_ack_ = true;
            out_payload.insert(out_payload.end(), rel_bytes.begin(), rel_bytes.end());
        } else if (seq_gt(rel_seq, in_reliable_seq_)) {
            return false;
        } else {
            needs_ack_ = true;
        }
    }
    const auto unrel = ar.read_bytes(ar.remaining());
    out_payload.insert(out_payload.end(), unrel.begin(), unrel.end());

    last_recv_time_ = now_seconds;
    stats_.packets_received += completed_pkt_count;
    stats_.bytes_received += completed_pkt_bytes;

    const u32 remote_ack_masked = remote_ack & kSeqMask;
    if (remote_ack_masked != 0u && seq31_diff(remote_ack_masked, (out_seq_ - 1u) & kSeqMask) <= 0) {
        // Mark newly acknowledged outbound packets from remote_ack + 32-bit remote_ack_bits
        auto mark_acked = [&](u32 s) noexcept {
            if (s == 0u) return;
            auto& rec = sent_history_[s % sent_history_.size()];
            if (rec.seq == s) {
                rec.acked = true;
            }
        };
        mark_acked(remote_ack_masked);
        for (u32 b = 0u; b < 32u; ++b) {
            if ((remote_ack_bits & (1u << b)) != 0u && remote_ack_masked > (b + 1u)) {
                mark_acked((remote_ack_masked - 1u - b) & kSeqMask);
            }
        }

        const i32 ack_adv = seq31_diff(remote_ack_masked, last_remote_ack_);
        if (ack_adv > 0) {
            // Retire outbound sequences that just slid past the 32-packet ACK bitfield horizon
            if (remote_ack_masked > 32u) {
                const u32 retire_end = (remote_ack_masked - 32u) & kSeqMask;
                const u32 span = static_cast<u32>(std::min<i32>(ack_adv, static_cast<i32>(sent_history_.size())));
                for (u32 step = 0u; step < span; ++step) {
                    if (retire_end <= step) break;
                    const u32 retired_seq = (retire_end - step) & kSeqMask;
                    auto& rec = sent_history_[retired_seq % sent_history_.size()];
                    if (rec.seq == retired_seq) {
                        record_loss_sample(now_seconds, 1u, rec.acked ? 0u : 1u);
                        rec.seq = 0u;
                    }
                }
            }

            last_remote_ack_ = remote_ack_masked;
            const auto& rec = sent_history_[remote_ack_masked % sent_history_.size()];
            if (rec.seq == remote_ack_masked && rec.sent_time > 0.0) {
                const f32 sample_ms = static_cast<f32>((now_seconds - rec.sent_time) * 1000.0);
                if (sample_ms >= 0.0f && sample_ms < 5000.0f) {
                    stats_.rtt_ms = (stats_.rtt_ms <= 0.01f)
                                        ? sample_ms
                                        : (stats_.rtt_ms * 0.80f + sample_ms * 0.20f);
                }
            }
        }
    }

    if (!inflight_reliable_.empty() && seq_ge(remote_rel_ack, reliable_seq_)) {
        last_acked_reliable_seq_ = remote_rel_ack;
        inflight_reliable_.clear();
    }

    if (seq_delta > 0) {
        const u32 delta = static_cast<u32>(seq_delta);
        const bool had_prior_packet = (in_seq_ > 0u);
        if (had_prior_packet && delta < 1000u) {
            const u32 dropped = delta - 1u;
            stats_.packets_dropped += dropped;
            record_loss_sample(now_seconds, delta, dropped);
        } else {
            record_loss_sample(now_seconds, 1u, 0u);
        }
        if (delta >= 32u) {
            in_ack_bits_ = 0u;
        } else {
            in_ack_bits_ = (in_ack_bits_ << delta) | (1u << (delta - 1u));
        }
        in_seq_ = seq;
    }

    stats_.rolling_packet_loss_pct = rolling_loss_pct(now_seconds);
    return !out_payload.empty();
}

} // namespace gsr::net
