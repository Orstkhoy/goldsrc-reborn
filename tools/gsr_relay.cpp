// GoldSrc Reborn — Lightweight Self-Hostable Master Server, STUN & Rate-Limited UDP Tunnel Relay
// Zero external dependencies. Runs on Windows, Linux, and macOS.
// Usage: gsr_relay [--port 27011]

#include "gsr/net/protocol.hpp"
#include "gsr/net/relay_server.hpp"
#include "gsr/net/udp_socket.hpp"

#include <array>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>
#include <thread>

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

    std::printf("[gsr_relay] Listening on UDP %u (Master Server + STUN + Hole-Punch + RelayForward)\n",
                static_cast<unsigned>(port));
    std::fflush(stdout);

    gsr::net::RelayServer relay([&](const gsr::net::NetAddress& dst, std::span<const gsr::u8> payload) {
        (void)sock.send_to(dst, payload);
    });
    std::array<gsr::u8, 2048> buf{};

    while (g_running) {
        gsr::net::NetAddress src{};
        const auto n = sock.try_recv_from(src, buf);
        const double t = now_sec();
        relay.prune(t);
        if (!n) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }
        relay.handle_packet(src, std::span<const gsr::u8>(buf.data(), *n), t);
    }

    std::printf("[gsr_relay] Shutting down.\n");
    return 0;
}
