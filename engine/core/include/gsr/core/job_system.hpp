#pragma once

#include "gsr/core/types.hpp"

#include <condition_variable>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

namespace gsr::core {

class JobSystem {
public:
    explicit JobSystem(u32 worker_count = 0);
    ~JobSystem();

    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    void enqueue(std::function<void()> task);
    void wait_idle();

    [[nodiscard]] u32 worker_count() const noexcept {
        return static_cast<u32>(workers_.size());
    }

private:
    void worker_loop();

    std::vector<std::thread> workers_;
    std::queue<std::function<void()>> queue_;
    std::mutex mutex_;
    std::condition_variable wake_cv_;
    std::condition_variable idle_cv_;
    std::size_t active_jobs_ = 0;
    bool stopping_ = false;
};

} // namespace gsr::core
