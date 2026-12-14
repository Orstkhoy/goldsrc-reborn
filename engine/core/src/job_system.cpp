#include "gsr/core/job_system.hpp"

#include <algorithm>

namespace gsr::core {

namespace {
thread_local const JobSystem* t_current_job_system = nullptr;
} // namespace

JobSystem::JobSystem(u32 worker_count) {
    if (worker_count == 0) {
        const u32 hw = std::thread::hardware_concurrency();
        worker_count = (hw > 1) ? (hw - 1) : 1;
    }

    workers_.reserve(worker_count);
    try {
        for (u32 i = 0; i < worker_count; ++i) {
            workers_.emplace_back([this]() { worker_loop(); });
        }
    } catch (...) {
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
        throw;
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
        if (stopping_) {
            return;
        }
        queue_.push(std::move(task));
    }
    wake_cv_.notify_one();
}

void JobSystem::wait_idle() {
    if (t_current_job_system == this) {
        return;
    }
    std::unique_lock lock(mutex_);
    idle_cv_.wait(lock, [this]() {
        return queue_.empty() && active_jobs_ == 0;
    });
}

void JobSystem::worker_loop() {
    struct WorkerThreadGuard {
        const JobSystem* prev;
        explicit WorkerThreadGuard(const JobSystem* self) noexcept : prev(t_current_job_system) {
            t_current_job_system = self;
        }
        ~WorkerThreadGuard() noexcept {
            t_current_job_system = prev;
        }
    } worker_guard(this);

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
            job = nullptr;
        }
    }
}

} // namespace gsr::core
