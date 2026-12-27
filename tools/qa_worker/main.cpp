// GoldSrc Reborn: QA worker. Plays the engine without a window, controlled through shared memory.
// Started by goldsrc-gym (https://github.com/Orstkhoy/goldsrc-gym), which owns the memory segment.
// Usage: gsr_qa_worker --qa-shm=<segment> [--base=<Half-Life folder>] [--game=<mod>] [--map=<name>]
//                      [--ray-stride=<1..4>] [--parent-pid=<pid>]
// Without --map it plays the bundled test chamber, which needs no game files.

#include "qa_session.hpp"

#include "gsr/core/log.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <string>
#include <string_view>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

// Map, mod and segment names become parts of paths.
[[nodiscard]] bool is_safe_name(std::string_view s) {
    return !s.empty() && s.size() <= 63u && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

class SharedSlot {
public:
    explicit SharedSlot(const std::string& name) {
#if defined(_WIN32)
        handle_ = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, name.c_str());
        if (handle_ != nullptr) view_ = MapViewOfFile(handle_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(GsrQaShmSlot));
#else
        const int fd = shm_open(("/" + name).c_str(), O_RDWR, 0);
        if (fd < 0) return;
        struct stat st{};
        if (fstat(fd, &st) == 0 && st.st_size >= static_cast<off_t>(sizeof(GsrQaShmSlot))) {
            void* p = mmap(nullptr, sizeof(GsrQaShmSlot), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (p != MAP_FAILED) view_ = p;
        }
        close(fd);
#endif
    }
    ~SharedSlot() {
#if defined(_WIN32)
        if (view_ != nullptr) UnmapViewOfFile(view_);
        if (handle_ != nullptr) CloseHandle(handle_);
#else
        if (view_ != nullptr) munmap(view_, sizeof(GsrQaShmSlot));
#endif
    }
    SharedSlot(const SharedSlot&) = delete;
    SharedSlot& operator=(const SharedSlot&) = delete;

    [[nodiscard]] GsrQaShmSlot* get() const noexcept { return static_cast<GsrQaShmSlot*>(view_); }

private:
#if defined(_WIN32)
    HANDLE handle_ = nullptr;
#endif
    void* view_ = nullptr;
};

// Watches the trainer, so no engine is left running when it is killed. Always alive without a pid.
class ParentWatch {
public:
    explicit ParentWatch(int pid) : pid_(pid) {
#if defined(_WIN32)
        if (pid_ > 0) handle_ = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid_));
#endif
    }
    ~ParentWatch() {
#if defined(_WIN32)
        if (handle_ != nullptr) CloseHandle(handle_);
#endif
    }
    ParentWatch(const ParentWatch&) = delete;
    ParentWatch& operator=(const ParentWatch&) = delete;

    [[nodiscard]] bool alive() const {
        if (pid_ <= 0) return true;
#if defined(_WIN32)
        return handle_ != nullptr && WaitForSingleObject(handle_, 0) == WAIT_TIMEOUT;
#else
        return kill(static_cast<pid_t>(pid_), 0) == 0 || errno == EPERM;
#endif
    }

private:
    int pid_ = 0;
#if defined(_WIN32)
    HANDLE handle_ = nullptr;
#endif
};

int fail(const std::string& message) {
    std::fprintf(stderr, "[gsr_qa_worker] %s\n", message.c_str());
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    gsr::qa::QaSessionConfig config{};
    config.engine.graphics_backend = gsr::rhi::BackendType::Null;
    config.engine.enable_audio = false;
    config.engine.unattended = true;
    config.engine.enable_gpu_validation = false;
    std::string segment;
    std::string map;
    int parent_pid = 0;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        const auto value = [&arg](std::string_view key) { return std::string(arg.substr(key.size())); };
        const auto number = [&arg](std::string_view key, int& out) {
            const std::string_view v = arg.substr(key.size());
            const auto res = std::from_chars(v.data(), v.data() + v.size(), out);
            return res.ec == std::errc{} && res.ptr == v.data() + v.size() && out > 0;
        };
        if (arg.starts_with("--qa-shm=")) {
            segment = value("--qa-shm=");
        } else if (arg.starts_with("--base=")) {
            config.engine.base_path = value("--base=");
        } else if (arg.starts_with("--game=")) {
            config.engine.game_dir = value("--game=");
        } else if (arg.starts_with("--map=")) {
            map = value("--map=");
        } else if (arg.starts_with("--ray-stride=")) {
            int stride = 0;
            if (!number("--ray-stride=", stride) || stride > 4) return fail("--ray-stride must be 1 to 4");
            config.ray_stride = static_cast<gsr::u32>(stride);
        } else if (arg.starts_with("--parent-pid=")) {
            if (!number("--parent-pid=", parent_pid)) return fail("--parent-pid must be a process id");
        } else if (arg.starts_with("--qa-rpc=") || arg == "--backend=null") {
            // Sent by goldsrc-gym. The control channel is not needed yet, and rendering is always off.
        } else {
            return fail("Unknown argument: " + std::string(arg));
        }
    }
    if (!is_safe_name(segment)) return fail("--qa-shm=<segment> is required");
    if (!is_safe_name(config.engine.game_dir)) return fail("--game must be a mod folder name, not a path");
    if (map.empty()) {
        config.engine.load_default_testchamber = true;
    } else {
        if (!is_safe_name(map)) return fail("--map must be a map name, not a path");
        config.engine.initial_map_path = config.engine.base_path / config.engine.game_dir / "maps" / (map + ".bsp");
    }

    const SharedSlot shared(segment);
    GsrQaShmSlot* const slot = shared.get();
    if (slot == nullptr) return fail("Cannot open shared memory segment " + segment);
    if (slot->magic != GSR_QA_SHM_MAGIC || slot->abi_version != GSR_QA_SHM_ABI_VERSION) {
        return fail("Shared memory layout version differs. Update goldsrc-gym or the engine");
    }

    gsr::core::set_min_log_level(gsr::core::LogLevel::Warn);
    gsr::qa::QaSession session(std::move(config));
    if (auto res = session.reset(*slot); !res) return fail(res.error().message);

    using clock = std::chrono::steady_clock;
    std::atomic_ref<std::uint64_t> request(slot->req_seq);
    std::atomic_ref<std::uint64_t> answer(slot->ack_seq);
    const ParentWatch parent(parent_pid);
    bool fresh = true;
    auto last_request = clock::now();
    auto next_parent_check = last_request;
    for (;;) {
        const std::uint64_t seq = request.load(std::memory_order_acquire);
        if (seq == answer.load(std::memory_order_relaxed)) {
            // Requests normally follow within milliseconds. Sleep only when the trainer is busy for longer,
            // because even a short sleep can take 15 ms on Windows.
            const auto now = clock::now();
            if (now >= next_parent_check) {
                if (!parent.alive()) return fail("The trainer is gone, exiting");
                next_parent_check = now + std::chrono::seconds(1);
            }
            if (now - last_request > std::chrono::milliseconds(50)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            } else {
                std::this_thread::yield();
            }
            continue;
        }
        if (slot->reset_requested == GSR_QA_REQUEST_PLACE) {
            (void)session.place(*slot);
            fresh = false;
        } else if (slot->reset_requested != GSR_QA_REQUEST_NONE) {
            // The engine that was just started has not played yet, so the first reset is free.
            if (!fresh) {
                if (auto res = session.reset(*slot); !res) return fail(res.error().message);
            }
            fresh = false;
        } else {
            session.step(*slot);
            fresh = false;
        }
        answer.store(seq, std::memory_order_release);
        last_request = clock::now();
    }
}
