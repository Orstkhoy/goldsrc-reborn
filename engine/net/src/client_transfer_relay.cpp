#include "gsr/net/client.hpp"

#include "gsr/core/log.hpp"
#include "gsr/net/bitbuf.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstring>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace gsr::net {

void NetClient::send_spray(u8 logo_id, Vec3 pos_goldsrc, Vec3 normal_goldsrc) {
    if (state_ != ClientConnState::Connected) return;
    BitWriter w(32);
    w.write_u8(static_cast<u8>(MsgType::SprayEvent));
    w.write_u8(local_slot_);
    w.write_u8(logo_id & 3u);
    w.write_vec3_coord(pos_goldsrc);
    w.write_vec3_coord(normal_goldsrc);
    channel_.queue_reliable(w.span());
}

std::vector<SprayNetEvent> NetClient::take_spray_events() {
    std::vector<SprayNetEvent> out;
    out.swap(spray_events_);
    return out;
}

void NetClient::configure_relay(NetAddress relay_addr, bool force_tunnel) noexcept {
    relay_addr_ = relay_addr;
    force_relay_tunnel_ = force_tunnel && relay_addr.valid();
}

bool NetClient::send_raw_to_server(std::span<const u8> bytes) {
    return send_via_optional_relay(socket_, server_addr_, relay_addr_, using_relay_tunnel_, bytes);
}

void NetClient::send_stun_and_hole_punch() {
    if (!socket_.is_open() || !relay_addr_.valid()) return;

    BitWriter sp(8);
    sp.write_u32(kGsrRelayMagic);
    sp.write_u8(static_cast<u8>(RelayMsgType::StunPing));
    (void)socket_.send_to(relay_addr_, sp.span());

    if (server_addr_.valid()) {
        BitWriter hp(16);
        hp.write_u32(kGsrRelayMagic);
        hp.write_u8(static_cast<u8>(RelayMsgType::HolePunchRequest));
        hp.write_u32(server_addr_.ipv4_host);
        hp.write_u16(server_addr_.port);
        (void)socket_.send_to(relay_addr_, hp.span());
    }
}

bool NetClient::unwrap_relay_datagram(const NetAddress& raw_src, std::span<const u8>& inout_datagram) {
    if (inout_datagram.size() >= 5u) {
        BitReader rr(inout_datagram);
        const u32 rmagic = rr.read_u32();
        const u8 rtype = rr.read_u8();
        if (rr.ok() && rmagic == kGsrRelayMagic) {
            // Relay envelopes carry a claimed sender, so accept them only from the relay this client configured
            if (!relay_addr_.valid() || raw_src != relay_addr_) return false;
            const auto rmsg = static_cast<RelayMsgType>(rtype);
            if (rmsg == RelayMsgType::StunPong) {
                const u32 pub_ip = rr.read_u32();
                const u16 pub_port = rr.read_u16();
                if (rr.ok() && pub_ip != 0u && pub_port != 0u) {
                    stun_reflexive_addr_ = NetAddress{pub_ip, pub_port};
                    has_stun_reflexive_ = true;
                }
                return false;
            }
            if (rmsg == RelayMsgType::HolePunchPeer) {
                const u32 peer_ip = rr.read_u32();
                const u16 peer_port = rr.read_u16();
                if (rr.ok() && peer_ip != 0u && peer_port != 0u) {
                    static constexpr std::array<u8, 5> kPunchProbe = {0u, 0u, 0u, 0u, 0u};
                    (void)socket_.send_to(NetAddress{peer_ip, peer_port}, kPunchProbe);
                }
                return false;
            }
            if (rmsg == RelayMsgType::RelayForward) {
                const u32 orig_ip = rr.read_u32();
                const u16 orig_port = rr.read_u16();
                const u16 inner_len = rr.read_u16();
                if (!rr.ok() || orig_ip == 0u || orig_port == 0u || inner_len == 0u || inner_len > 1350u) {
                    return false;
                }
                const auto inner = rr.read_bytes(inner_len);
                if (!rr.ok()) return false;
                const NetAddress orig_addr{orig_ip, orig_port};
                if (orig_addr != server_addr_) {
                    return false;
                }
                if (!using_relay_tunnel_) {
                    using_relay_tunnel_ = true;
                    channel_.set_relay_tunnel(relay_addr_, true);
                }
                inout_datagram = inner;
                return true;
            }
            return false;
        }
    }
    return (raw_src == server_addr_);
}

bool NetClient::begin_inband_map_download(std::string_view map_name, u32 expected_size, u32 expected_crc32) {
    cancel_map_download();
    if (state_ != ClientConnState::Connected || !server_allow_download_) {
        return false;
    }
    const std::string clean = sanitize_download_map_basename(map_name);
    if (clean.empty() || expected_size == 0u || expected_size > kMaxMapDownloadBytes) {
        return false;
    }

    map_dl_clean_name_ = clean;
    map_dl_buffer_.assign(expected_size, 0u);
    map_dl_total_chunks_ = static_cast<u32>((expected_size + kMapDownloadChunkBytes - 1u) / kMapDownloadChunkBytes);
    map_dl_chunk_received_.assign(map_dl_total_chunks_, 0u);
    map_dl_next_req_chunk_ = 0u;
    map_dl_last_req_time_ = 0.0;
    map_dl_ready_to_consume_ = false;

    map_dl_status_ = {};
    map_dl_status_.active = true;
    map_dl_status_.map_name = clean;
    map_dl_status_.total_bytes = expected_size;
    map_dl_status_.expected_crc32 = expected_crc32;

    pump_map_download_requests(last_poll_time_);
    return true;
}

void NetClient::cancel_map_download() noexcept {
    map_dl_status_ = {};
    map_dl_clean_name_.clear();
    map_dl_buffer_.clear();
    map_dl_chunk_received_.clear();
    map_dl_total_chunks_ = 0;
    map_dl_next_req_chunk_ = 0;
    map_dl_last_req_time_ = 0.0;
    map_dl_ready_to_consume_ = false;
}

void NetClient::pump_map_download_requests(f64 now_seconds) {
    if (!map_dl_status_.active || state_ != ClientConnState::Connected || map_dl_total_chunks_ == 0u) {
        return;
    }

    // Request up to 4 unreceived chunks in flight
    u32 sent = 0;
    for (u32 idx = 0; idx < map_dl_total_chunks_ && sent < 4u; ++idx) {
        const u32 c = (map_dl_next_req_chunk_ + idx) % map_dl_total_chunks_;
        if (map_dl_chunk_received_[c] != 0u) continue;
        if (c < map_dl_next_req_chunk_ && (now_seconds - map_dl_last_req_time_) < 0.25) {
            continue;
        }
        BitWriter req(8);
        req.write_u8(static_cast<u8>(MsgType::MapChunkReq));
        req.write_u32(c);
        channel_.queue_reliable(req.span());
        ++sent;
        if (c >= map_dl_next_req_chunk_) {
            map_dl_next_req_chunk_ = (c + 1u) % map_dl_total_chunks_;
        }
    }
    if (sent > 0u) {
        map_dl_last_req_time_ = now_seconds;
        channel_.transmit(socket_, now_seconds);
    }
}

void NetClient::handle_map_chunk_data(u32 chunk_idx, u32 total_bytes, u32 crc32, std::span<const u8> chunk) {
    if (!map_dl_status_.active) return;

    if (total_bytes == 0u || chunk.empty() || total_bytes != map_dl_status_.total_bytes ||
        chunk_idx >= map_dl_total_chunks_) {
        map_dl_status_.active = false;
        map_dl_status_.failed = true;
        map_dl_status_.error_message = "Server rejected or aborted map chunk transfer.";
        return;
    }

    const std::size_t offset = static_cast<std::size_t>(chunk_idx) * kMapDownloadChunkBytes;
    if (offset + chunk.size() > map_dl_buffer_.size()) {
        map_dl_status_.active = false;
        map_dl_status_.failed = true;
        map_dl_status_.error_message = "Out-of-bounds map chunk size.";
        return;
    }

    if (map_dl_chunk_received_[chunk_idx] == 0u) {
        std::memcpy(map_dl_buffer_.data() + offset, chunk.data(), chunk.size());
        map_dl_chunk_received_[chunk_idx] = 1u;
        map_dl_status_.received_bytes += static_cast<u32>(chunk.size());
    }

    if (map_dl_status_.expected_crc32 == 0u && crc32 != 0u) {
        map_dl_status_.expected_crc32 = crc32;
    }

    bool all_done = true;
    for (u8 got : map_dl_chunk_received_) {
        if (got == 0u) {
            all_done = false;
            break;
        }
    }

    if (all_done) {
        const u32 actual_crc = crc32_ieee(map_dl_buffer_);
        if (map_dl_status_.expected_crc32 != 0u && actual_crc != map_dl_status_.expected_crc32) {
            map_dl_status_.active = false;
            map_dl_status_.failed = true;
            map_dl_status_.error_message = "Downloaded BSP failed CRC32 integrity verification.";
            map_dl_buffer_.clear();
            return;
        }
        map_dl_status_.active = false;
        map_dl_status_.completed = true;
        map_dl_ready_to_consume_ = true;
        return;
    }

    pump_map_download_requests(last_poll_time_);
}

bool NetClient::take_completed_map_download(std::string& out_clean_filename, std::vector<u8>& out_bytes) {
    if (!map_dl_ready_to_consume_) return false;
    map_dl_ready_to_consume_ = false;
    out_clean_filename = map_dl_clean_name_;
    out_bytes = std::move(map_dl_buffer_);
    map_dl_buffer_.clear();
    map_dl_chunk_received_.clear();
    return !out_clean_filename.empty() && !out_bytes.empty();
}

bool fetch_fastdl_map_http(
    std::string_view base_url,
    std::string_view clean_map_basename,
    u32 expected_crc32,
    std::vector<u8>& out_bytes,
    std::string& out_error,
    f64 max_seconds,
    const std::atomic<bool>* cancel
) {
    out_bytes.clear();
    out_error.clear();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<f64>(max_seconds);
    const auto expired = [&]() {
        return (cancel != nullptr && cancel->load(std::memory_order_relaxed)) || std::chrono::steady_clock::now() >= deadline;
    };

    const std::string clean = sanitize_download_map_basename(clean_map_basename);
    if (clean.empty()) {
        out_error = "Invalid map basename for FastDL.";
        return false;
    }

    while (!base_url.empty() && std::isspace(static_cast<unsigned char>(base_url.front()))) base_url.remove_prefix(1);
    while (!base_url.empty() && std::isspace(static_cast<unsigned char>(base_url.back()))) base_url.remove_suffix(1);
    while (!base_url.empty() && base_url.back() == '/') base_url.remove_suffix(1);

    constexpr std::string_view kHttp = "http://";
    if (base_url.size() <= kHttp.size()) {
        out_error = "FastDL URL must start with http://";
        return false;
    }
    for (std::size_t i = 0; i < kHttp.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(base_url[i])) != kHttp[i]) {
            out_error = "FastDL built-in client supports http:// (falling back to in-band UDP download).";
            return false;
        }
    }

    std::string_view rest = base_url.substr(kHttp.size());
    std::string_view host_port = rest;
    std::string base_path;
    if (const auto slash = rest.find('/'); slash != std::string_view::npos) {
        host_port = rest.substr(0, slash);
        base_path = std::string(rest.substr(slash));
    }

    std::string host(host_port);
    std::string port_str = "80";
    if (const auto colon = host_port.rfind(':'); colon != std::string_view::npos) {
        host = std::string(host_port.substr(0, colon));
        port_str = std::string(host_port.substr(colon + 1u));
    }
    if (host.empty()) {
        out_error = "Empty FastDL hostname.";
        return false;
    }
    // The URL is server-supplied and is copied into the request, so allow only printable, space-free ASCII
    const auto is_url_safe = [](std::string_view sv) {
        return std::all_of(sv.begin(), sv.end(), [](char c) { return c > 0x20 && c < 0x7F; });
    };
    if (!is_url_safe(host) || !is_url_safe(base_path)) {
        out_error = "Unsafe character in FastDL URL.";
        return false;
    }
    u32 port_num = 0u;
    const auto [port_end, port_ec] = std::from_chars(port_str.data(), port_str.data() + port_str.size(), port_num);
    if (port_ec != std::errc{} || port_end != port_str.data() + port_str.size() || port_num == 0u || port_num > 65535u) {
        out_error = "Invalid FastDL port.";
        return false;
    }

    const std::string req_path = base_path + "/maps/" + clean;

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res) != 0 || res == nullptr) {
        out_error = "Failed to resolve FastDL host.";
        return false;
    }

#if defined(_WIN32)
    using SockHandle = SOCKET;
    constexpr SockHandle kBadSock = INVALID_SOCKET;
    auto close_sock = [](SockHandle s) { ::closesocket(s); };
#else
    using SockHandle = int;
    constexpr SockHandle kBadSock = -1;
    auto close_sock = [](SockHandle s) { ::close(s); };
#endif

    const SockHandle s = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == kBadSock) {
        ::freeaddrinfo(res);
        out_error = "Failed to open TCP socket for FastDL.";
        return false;
    }

#if defined(_WIN32)
    DWORD timeout_ms = static_cast<DWORD>(std::clamp(max_seconds, 0.05, 4.0) * 1000.0);
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
    ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
#else
    const auto timeout_us = static_cast<long>(std::clamp(max_seconds, 0.05, 4.0) * 1e6);
    timeval tv{};
    tv.tv_sec = timeout_us / 1000000;
    tv.tv_usec = static_cast<decltype(tv.tv_usec)>(timeout_us % 1000000);
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
    // A server that hangs up early must fail the download, not raise SIGPIPE
#if defined(MSG_NOSIGNAL)
    constexpr int kSendFlags = MSG_NOSIGNAL;
#else
    constexpr int kSendFlags = 0;
#endif
#if defined(SO_NOSIGPIPE)
    const int no_sigpipe = 1;
    ::setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe, sizeof(no_sigpipe));
#endif

    if (::connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen)) != 0) {
        ::freeaddrinfo(res);
        close_sock(s);
        out_error = "Failed to connect to FastDL HTTP server.";
        return false;
    }
    ::freeaddrinfo(res);

    const std::string req =
        "GET " + req_path + " HTTP/1.0\r\n"
        "Host: " + host + "\r\n"
        "User-Agent: GoldSrcReborn/" GSR_VERSION_STRING "\r\n"
        "Connection: close\r\n\r\n";

    std::size_t total_sent = 0;
    while (total_sent < req.size()) {
        const auto n = ::send(s, req.data() + total_sent, static_cast<int>(req.size() - total_sent), kSendFlags);
        if (n <= 0) {
            close_sock(s);
            out_error = "Failed sending HTTP GET to FastDL.";
            return false;
        }
        total_sent += static_cast<std::size_t>(n);
    }

    std::vector<u8> raw;
    raw.reserve(65536);
    std::array<char, 8192> buf{};
    while (true) {
        if (expired()) {
            close_sock(s);
            out_error = "FastDL download timed out or was cancelled.";
            return false;
        }
        const auto n = ::recv(s, buf.data(), static_cast<int>(buf.size()), 0);
        if (n <= 0) break;
        if (raw.size() + static_cast<std::size_t>(n) > kMaxMapDownloadBytes + 16384u) {
            close_sock(s);
            out_error = "FastDL response exceeded 32 MiB size limit.";
            return false;
        }
        raw.insert(raw.end(), reinterpret_cast<const u8*>(buf.data()),
                   reinterpret_cast<const u8*>(buf.data()) + n);
    }
    close_sock(s);

    const std::string_view raw_sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    const auto hdr_end = raw_sv.find("\r\n\r\n");
    if (hdr_end == std::string_view::npos) {
        out_error = "Malformed HTTP response from FastDL server.";
        return false;
    }
    const std::string_view status_line = raw_sv.substr(0, raw_sv.find("\r\n"));
    if (status_line.find(" 200 ") == std::string_view::npos) {
        out_error = "FastDL HTTP status not 200 OK.";
        return false;
    }

    const std::size_t body_offset = hdr_end + 4u;
    const std::size_t body_len = raw.size() - body_offset;
    if (body_len < 64u || body_len > kMaxMapDownloadBytes) {
        out_error = "Invalid BSP size from FastDL.";
        return false;
    }

    const std::span<const u8> body_span(raw.data() + body_offset, body_len);
    if (expected_crc32 != 0u && crc32_ieee(body_span) != expected_crc32) {
        out_error = "FastDL BSP failed CRC32 verification.";
        return false;
    }

    out_bytes.assign(body_span.begin(), body_span.end());
    return true;
}

struct FastDlTask::Shared {
    std::atomic<bool> cancel{false};
    std::atomic<bool> done{false};
    // Written by the worker before `done` is released, read by the owner after it is acquired
    bool ok = false;
    std::vector<u8> bytes;
    std::string error;
};

FastDlTask::FastDlTask(std::string base_url, std::string clean_map_basename, u32 expected_crc32, f64 max_seconds)
    : shared_(std::make_shared<Shared>()), map_name_(clean_map_basename) {
    // Detached: DNS and connect cannot be interrupted, and leaving a server must not wait for them.
    // The worker only touches `Shared`, which it co-owns.
    std::thread([shared = shared_, url = std::move(base_url), map = std::move(clean_map_basename), expected_crc32, max_seconds] {
        UdpSocket winsock_guard; // Keeps Winsock initialized for this thread's lifetime
        shared->ok = fetch_fastdl_map_http(url, map, expected_crc32, shared->bytes, shared->error, max_seconds, &shared->cancel);
        shared->done.store(true, std::memory_order_release);
    }).detach();
}

FastDlTask::~FastDlTask() {
    shared_->cancel.store(true, std::memory_order_relaxed);
}

bool FastDlTask::finished() const noexcept {
    return shared_->done.load(std::memory_order_acquire);
}

bool FastDlTask::take_result(std::vector<u8>& out_bytes, std::string& out_error) {
    if (!finished()) return false;
    out_bytes = std::move(shared_->bytes);
    out_error = std::move(shared_->error);
    return shared_->ok;
}

} // namespace gsr::net
