#include "test_harness.hpp"

#include <functional>
#include <string>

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
#include <csignal>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

using namespace gsr;
using Clock = std::chrono::steady_clock;

#if defined(_WIN32)
using Sock = SOCKET;
void close_sock(Sock s) { ::closesocket(s); }
#else
using Sock = int;
void close_sock(Sock s) { ::close(s); }
#endif

f64 seconds_since(Clock::time_point t0) { return std::chrono::duration<f64>(Clock::now() - t0).count(); }

// One-connection loopback HTTP server. `respond(send, stopped)` runs once the request arrived.
class LoopbackHttp {
public:
    using Send = std::function<bool(std::string_view)>;
    explicit LoopbackHttp(std::function<void(const Send&, const std::atomic<bool>&)> respond) {
        listener_ = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t len = sizeof(a);
        ok_ = ::bind(listener_, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0 && ::listen(listener_, 1) == 0 &&
              ::getsockname(listener_, reinterpret_cast<sockaddr*>(&a), &len) == 0;
        port_ = ntohs(a.sin_port);
        thread_ = std::thread([this, respond = std::move(respond)] {
            while (!stop_) {
                fd_set set;
                FD_ZERO(&set);
                FD_SET(listener_, &set);
                timeval tv{0, 20000};
                if (::select(static_cast<int>(listener_) + 1, &set, nullptr, nullptr, &tv) <= 0) continue;
                const Sock c = ::accept(listener_, nullptr, nullptr);
                char buf[1024];
                const auto n = ::recv(c, buf, sizeof(buf), 0);
                if (n > 0) request_.assign(buf, static_cast<std::size_t>(n));
                respond([c](std::string_view s) { return ::send(c, s.data(), static_cast<int>(s.size()), 0) > 0; }, stop_);
                close_sock(c);
                return;
            }
        });
    }
    ~LoopbackHttp() {
        finish();
        close_sock(listener_);
    }
    void finish() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
    }
    [[nodiscard]] bool ok() const { return ok_; }
    [[nodiscard]] std::string url(std::string_view path = "") const {
        return "http://127.0.0.1:" + std::to_string(port_) + std::string(path);
    }
    [[nodiscard]] const std::string& request() const { return request_; } // Call after finish()

private:
    net::UdpSocket winsock_guard_;
    Sock listener_{};
    bool ok_ = false;
    u16 port_ = 0;
    std::atomic<bool> stop_{false};
    std::string request_;
    std::thread thread_;
};

void test_fastdl_rejects_unsafe_urls() {
    std::vector<u8> bytes;
    for (const std::string url : {"http://127.0.0.1:1/a b", "http://127.0.0.1:1/a\r\nX-Injected: 1", "http://127.0.0.1:1/\x01"}) {
        std::string err;
        expect(!net::fetch_fastdl_map_http(url, "x.bsp", 0u, bytes, err) && err.find("Unsafe") != std::string::npos,
               "FastDL: unsafe characters in a server-supplied URL are rejected before connecting");
    }
    for (const std::string url : {"http://127.0.0.1:0/m", "http://127.0.0.1:70000/m", "http://127.0.0.1:http/m"}) {
        std::string err;
        expect(!net::fetch_fastdl_map_http(url, "x.bsp", 0u, bytes, err) && err.find("port") != std::string::npos,
               "FastDL: invalid ports are rejected before connecting");
    }
}

void test_fastdl_task_downloads_in_background() {
    const std::string body(5000u, 'M');
    LoopbackHttp http([&](const LoopbackHttp::Send& send, const std::atomic<bool>&) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        (void)send("HTTP/1.0 200 OK\r\n\r\n" + body);
    });
    expect(http.ok(), "FastDL: loopback HTTP server starts");
    const u32 crc = net::crc32_ieee({reinterpret_cast<const u8*>(body.data()), body.size()});

    const auto t0 = Clock::now();
    net::FastDlTask task(http.url("/cs"), "de_test.bsp", crc);
    expect(seconds_since(t0) < 0.2 && !task.finished(), "FastDL: starting a download does not block the game thread");
    while (!task.finished() && seconds_since(t0) < 10.0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::vector<u8> bytes;
    std::string err;
    expect(task.take_result(bytes, err) && bytes.size() == body.size(), "FastDL: background download delivers verified bytes");
    http.finish();
    expect(http.request().starts_with("GET /cs/maps/de_test.bsp HTTP/1.0\r\n") &&
           http.request().find("User-Agent: GoldSrcReborn/" GSR_VERSION_STRING "\r\n") != std::string::npos,
           "FastDL: request path and version are correct");
}

void test_fastdl_stalling_server_cannot_hang_the_client() {
    const auto drip = [](const LoopbackHttp::Send& send, const std::atomic<bool>& stopped) {
        while (!stopped && send("x")) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    };
    {
        LoopbackHttp http(drip);
        std::vector<u8> bytes;
        std::string err;
        const auto t0 = Clock::now();
        expect(!net::fetch_fastdl_map_http(http.url(), "x.bsp", 0u, bytes, err, 0.5) && seconds_since(t0) < 3.0,
               "FastDL: a server that drips bytes forever hits the overall deadline");
    }
    {
        LoopbackHttp http(drip);
        auto task = std::make_unique<net::FastDlTask>(http.url(), "x.bsp", 0u);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto t0 = Clock::now();
        task.reset();
        expect(seconds_since(t0) < 0.2, "FastDL: leaving a server abandons the download immediately");
    }
}

} // namespace

void run_fastdl_tests() {
#if !defined(_WIN32)
    (void)std::signal(SIGPIPE, SIG_IGN);
#endif
    test_fastdl_rejects_unsafe_urls();
    test_fastdl_task_downloads_in_background();
    test_fastdl_stalling_server_cannot_hang_the_client();
}
