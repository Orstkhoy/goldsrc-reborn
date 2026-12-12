#include "gsr/core/job_system.hpp"

#include <algorithm>

namespace gsr::core {

JobSystem::JobSystem(u32 worker_count) {
    if (worker_count == 0) {
        const u32 hw = std::thread::hardware_concurrency();
        worker_count = (hw > 1) ? (hw - 1) : 1;
    }

    workers_.reserve(worker_count);
    for (u32 i = 0; i < worker_count; ++i) {
        workers_.emplace_back([this]() { worker_loop(); });
    }
}

JobSystem::~JobSystem() {
    {
        std::scoped_lock lock(mutex_);
        stopping_ = true;
    }
    wake_cv_.notify_all();
    for (auto& worker : workers_) {
        if (worker.joinable()) {
            worker.join();
        }
    }
}

void JobSystem::enqueue(std::function<void()> task) {
    {
        std::scoped_lock lock(mutex_);
        queue_.push(std::move(task));
    }
    wake_cv_.notify_one();
}

void JobSystem::wait_idle() {
    std::unique_lock lock(mutex_);
    idle_cv_.wait(lock, [this]() {
        return queue_.empty() && active_jobs_ == 0;
    });
}

void JobSystem::worker_loop() {
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock lock(mutex_);
            wake_cv_.wait(lock, [this]() {
                return stopping_ || !queue_.empty();
            });

            if (stopping_ && queue_.empty()) {
                return;
            }

            job = std::move(queue_.front());
            queue_.pop();
            ++active_jobs_;
        }

        struct ActiveJobGuard {
            JobSystem* self;
            ~ActiveJobGuard() noexcept {
                std::scoped_lock lock(self->mutex_);
                --self->active_jobs_;
                if (self->queue_.empty() && self->active_jobs_ == 0) {
                    self->idle_cv_.notify_all();
                }
            }
        } guard{this};

        if (job) {
            try {
                job();
            } catch (...) {
            }
        }
    }
}

} // namespace gsr::core
