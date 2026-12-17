#pragma once

#include "gsr/core/types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace gsr::net {

struct NetAddress {
    u32 ipv4_host = 0; // Host byte order (e.g. 0x7F000001 for 127.0.0.1)
    u16 port = 0;      // Host byte order (e.g. 27015)

    [[nodiscard]] bool valid() const noexcept { return ipv4_host != 0 && port != 0; }
    [[nodiscard]] bool operator==(const NetAddress& o) const noexcept {
        return ipv4_host == o.ipv4_host && port == o.port;
    }
    [[nodiscard]] bool operator!=(const NetAddress& o) const noexcept { return !(*this == o); }

    [[nodiscard]] std::string to_string() const;
    [[nodiscard]] static NetAddress loopback(u16 port) noexcept { return {0x7F000001u, port}; }
    [[nodiscard]] static NetAddress broadcast(u16 port) noexcept { return {0xFFFFFFFFu, port}; }
    [[nodiscard]] static std::optional<NetAddress> parse(std::string_view text, u16 default_port = 27015);
};

struct NetAddressHash {
    std::size_t operator()(const NetAddress& a) const noexcept {
        return (static_cast<std::size_t>(a.ipv4_host) << 16u) ^ static_cast<std::size_t>(a.port);
    }
};

// Cross-platform non-blocking IPv4 UDP socket (Winsock2 on Windows, POSIX on Linux & Android).
class UdpSocket {
public:
    UdpSocket();
    ~UdpSocket();

    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;
    UdpSocket(UdpSocket&& other) noexcept;
    UdpSocket& operator=(UdpSocket&& other) noexcept;

    [[nodiscard]] Result<bool> bind(u16 port, bool enable_broadcast = true);
    [[nodiscard]] Result<bool> bind_loopback(u16 port);
    [[nodiscard]] Result<bool> open_ephemeral(bool enable_broadcast = true);
    void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept;
    [[nodiscard]] u16 local_port() const noexcept { return local_port_; }

    bool send_to(const NetAddress& dst, std::span<const u8> payload) const noexcept;
    // Returns bytes received (>0), or 0 if no packet was queued (EWOULDBLOCK / EAGAIN).
    std::size_t recv_from(NetAddress& out_src, std::span<u8> buffer) const noexcept;
    // Returns bytes received (>= 0) on packet (including 0-byte UDP datagrams),
    // or std::nullopt if no packet was queued (EWOULDBLOCK / EAGAIN / error).
    std::optional<std::size_t> try_recv_from(NetAddress& out_src, std::span<u8> buffer) const noexcept;

private:
    [[nodiscard]] Result<bool> bind_internal(u16 port, u32 bind_ipv4_host, bool enable_broadcast);

    std::uintptr_t handle_ = ~static_cast<std::uintptr_t>(0);
    u16 local_port_ = 0;
};

// Returns best local LAN IPv4 address string (e.g. "192.168.1.42") or "127.0.0.1".
[[nodiscard]] std::string detect_local_ipv4();

} // namespace gsr::net
