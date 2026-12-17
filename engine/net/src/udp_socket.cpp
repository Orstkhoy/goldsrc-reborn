#include "gsr/net/udp_socket.hpp"

#include <charconv>
#include <cstring>
#include <mutex>
#include <type_traits>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace gsr::net {

namespace {

#if defined(_WIN32)
using NativeSock = SOCKET;
constexpr NativeSock kInvalidSock = INVALID_SOCKET;

std::mutex g_wsa_mutex;
int g_wsa_refcount = 0;

void ensure_wsa_init() noexcept {
    std::scoped_lock lock(g_wsa_mutex);
    if (g_wsa_refcount++ == 0) {
        WSADATA wsa{};
        (void)WSAStartup(MAKEWORD(2, 2), &wsa);
    }
}

void release_wsa() noexcept {
    std::scoped_lock lock(g_wsa_mutex);
    if (g_wsa_refcount > 0 && --g_wsa_refcount == 0) {
        (void)WSACleanup();
    }
}
#else
using NativeSock = int;
constexpr NativeSock kInvalidSock = -1;
void ensure_wsa_init() noexcept {}
void release_wsa() noexcept {}
#endif

constexpr std::uintptr_t kInvalidHandle = ~static_cast<std::uintptr_t>(0);

NativeSock to_native(std::uintptr_t h) noexcept {
    return (h == kInvalidHandle) ? kInvalidSock : static_cast<NativeSock>(h);
}

std::uintptr_t from_native(NativeSock s) noexcept {
    return (s == kInvalidSock) ? kInvalidHandle : static_cast<std::uintptr_t>(s);
}

bool set_nonblocking(NativeSock sock) noexcept {
#if defined(_WIN32)
    u_long mode = 1;
    return ioctlsocket(sock, FIONBIO, &mode) == 0;
#else
    const int flags = fcntl(sock, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(sock, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

} // namespace

std::string NetAddress::to_string() const {
    const u32 a = (ipv4_host >> 24u) & 0xFFu;
    const u32 b = (ipv4_host >> 16u) & 0xFFu;
    const u32 c = (ipv4_host >> 8u) & 0xFFu;
    const u32 d = ipv4_host & 0xFFu;
    return std::to_string(a) + "." + std::to_string(b) + "." +
           std::to_string(c) + "." + std::to_string(d) + ":" + std::to_string(port);
}

std::optional<NetAddress> NetAddress::parse(std::string_view text, u16 default_port) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n')) {
        text.remove_suffix(1);
    }
    if (text.empty()) return std::nullopt;

    std::string_view host_part = text;
    u16 port = default_port;
    if (const std::size_t colon = text.rfind(':'); colon != std::string_view::npos) {
        host_part = text.substr(0, colon);
        const std::string_view port_sv = text.substr(colon + 1);
        u32 parsed_port = 0;
        const auto [ptr, ec] = std::from_chars(port_sv.data(), port_sv.data() + port_sv.size(), parsed_port);
        if (ec != std::errc{} || ptr != port_sv.data() + port_sv.size() || parsed_port == 0 || parsed_port > 65535u) {
            return std::nullopt;
        }
        port = static_cast<u16>(parsed_port);
    }

    if (host_part == "localhost") {
        return NetAddress::loopback(port);
    }

    ensure_wsa_init();
    std::string host_str(host_part);
    in_addr addr{};
    if (inet_pton(AF_INET, host_str.c_str(), &addr) == 1) {
        release_wsa();
        return NetAddress{ntohl(addr.s_addr), port};
    }

    // DNS fallback for hostnames (e.g. play.example.com)
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* result = nullptr;
    std::optional<NetAddress> out;
    if (getaddrinfo(host_str.c_str(), nullptr, &hints, &result) == 0 && result != nullptr) {
        const auto* sin = reinterpret_cast<const sockaddr_in*>(result->ai_addr);
        out = NetAddress{ntohl(sin->sin_addr.s_addr), port};
        freeaddrinfo(result);
    }
    release_wsa();
    return out;
}

UdpSocket::UdpSocket() {
    ensure_wsa_init();
}

UdpSocket::~UdpSocket() {
    close();
    release_wsa();
}

UdpSocket::UdpSocket(UdpSocket&& other) noexcept
    : handle_(other.handle_)
    , local_port_(other.local_port_) {
    ensure_wsa_init();
    other.handle_ = kInvalidHandle;
    other.local_port_ = 0;
}

UdpSocket& UdpSocket::operator=(UdpSocket&& other) noexcept {
    if (this != &other) {
        close();
        handle_ = other.handle_;
        local_port_ = other.local_port_;
        other.handle_ = kInvalidHandle;
        other.local_port_ = 0;
    }
    return *this;
}

bool UdpSocket::is_open() const noexcept {
    return handle_ != kInvalidHandle;
}

void UdpSocket::close() noexcept {
    if (handle_ != kInvalidHandle) {
        const NativeSock s = to_native(handle_);
#if defined(_WIN32)
        closesocket(s);
#else
        ::close(s);
#endif
        handle_ = kInvalidHandle;
        local_port_ = 0;
    }
}

Result<bool> UdpSocket::bind(u16 port, bool enable_broadcast) {
    return bind_internal(port, INADDR_ANY, enable_broadcast);
}

Result<bool> UdpSocket::bind_loopback(u16 port) {
    return bind_internal(port, INADDR_LOOPBACK, false);
}

Result<bool> UdpSocket::bind_internal(u16 port, u32 bind_ipv4_host, bool enable_broadcast) {
    close();

    const NativeSock s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kInvalidSock) {
        return Error{"Failed to create UDP socket"};
    }

#if defined(_WIN32)
    const BOOL exclusive = TRUE;
    (void)setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
#else
    if (enable_broadcast) {
        const int reuse = 1;
        (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    }
#endif
    if (enable_broadcast) {
        const int bcast = 1;
        (void)setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));
    }

#if defined(_WIN32)
    BOOL new_behavior = FALSE;
    DWORD bytes_returned = 0;
    (void)WSAIoctl(s, SIO_UDP_CONNRESET, &new_behavior, sizeof(new_behavior),
                   nullptr, 0, &bytes_returned, nullptr, nullptr);
#endif

    if (!set_nonblocking(s)) {
#if defined(_WIN32)
        closesocket(s);
#else
        ::close(s);
#endif
        return Error{"Failed to configure non-blocking UDP socket"};
    }

    sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(bind_ipv4_host);
    sin.sin_port = htons(port);

    if (::bind(s, reinterpret_cast<const sockaddr*>(&sin), sizeof(sin)) != 0) {
#if defined(_WIN32)
        closesocket(s);
#else
        ::close(s);
#endif
        return Error{"Failed to bind UDP port " + std::to_string(port)};
    }

    sockaddr_in bound{};
#if defined(_WIN32)
    int bound_len = sizeof(bound);
#else
    socklen_t bound_len = sizeof(bound);
#endif
    if (getsockname(s, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0) {
        local_port_ = ntohs(bound.sin_port);
    } else {
        local_port_ = port;
    }

    handle_ = from_native(s);
    return true;
}

Result<bool> UdpSocket::open_ephemeral(bool enable_broadcast) {
    return bind(0u, enable_broadcast);
}

bool UdpSocket::send_to(const NetAddress& dst, std::span<const u8> payload) const noexcept {
    if (!is_open() || !dst.valid() || payload.empty()) {
        return false;
    }
    sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(dst.ipv4_host);
    sin.sin_port = htons(dst.port);

    const auto sent = ::sendto(
        to_native(handle_),
        reinterpret_cast<const char*>(payload.data()),
#if defined(_WIN32)
        static_cast<int>(payload.size()),
#else
        payload.size(),
#endif
        0,
        reinterpret_cast<const sockaddr*>(&sin),
        sizeof(sin)
    );
    return sent == static_cast<std::remove_cv_t<decltype(sent)>>(payload.size());
}

std::optional<std::size_t> UdpSocket::try_recv_from(NetAddress& out_src, std::span<u8> buffer) const noexcept {
    if (!is_open() || buffer.empty()) {
        return std::nullopt;
    }
    for (;;) {
        sockaddr_in sin{};
#if defined(_WIN32)
        int sin_len = sizeof(sin);
        const int n = ::recvfrom(
            to_native(handle_),
            reinterpret_cast<char*>(buffer.data()),
            static_cast<int>(buffer.size()),
            0,
            reinterpret_cast<sockaddr*>(&sin),
            &sin_len
        );
        if (n < 0) {
            const int err = WSAGetLastError();
            if (err == WSAEINTR || err == WSAECONNRESET) {
                continue;
            }
            return std::nullopt;
        }
#else
        socklen_t sin_len = sizeof(sin);
        const ssize_t n = ::recvfrom(
            to_native(handle_),
            reinterpret_cast<char*>(buffer.data()),
            buffer.size(),
            0,
            reinterpret_cast<sockaddr*>(&sin),
            &sin_len
        );
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return std::nullopt;
        }
#endif
        out_src.ipv4_host = ntohl(sin.sin_addr.s_addr);
        out_src.port = ntohs(sin.sin_port);
        return static_cast<std::size_t>(n);
    }
}

std::size_t UdpSocket::recv_from(NetAddress& out_src, std::span<u8> buffer) const noexcept {
    return try_recv_from(out_src, buffer).value_or(0);
}

std::string detect_local_ipv4() {
    ensure_wsa_init();
    std::string out = "127.0.0.1";
    const NativeSock s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s != kInvalidSock) {
        // Non-sending UDP connect to a public IP lets the OS routing table pick our primary LAN NIC!
        sockaddr_in target{};
        target.sin_family = AF_INET;
        target.sin_port = htons(53);
        (void)inet_pton(AF_INET, "8.8.8.8", &target.sin_addr);
        if (::connect(s, reinterpret_cast<const sockaddr*>(&target), sizeof(target)) == 0) {
            sockaddr_in local{};
#if defined(_WIN32)
            int len = sizeof(local);
#else
            socklen_t len = sizeof(local);
#endif
            if (getsockname(s, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
                char buf[INET_ADDRSTRLEN]{};
                if (inet_ntop(AF_INET, &local.sin_addr, buf, sizeof(buf)) != nullptr) {
                    out = buf;
                }
            }
        }
#if defined(_WIN32)
        closesocket(s);
#else
        ::close(s);
#endif
    }
    release_wsa();
    return out;
}

} // namespace gsr::net
