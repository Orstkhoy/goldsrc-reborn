#include "gsr/runtime/engine.hpp"

#include "gsr/core/log.hpp"

namespace gsr::runtime {

Engine::Engine() = default;

Engine::~Engine() {
    shutdown();
}

Result<bool> Engine::initialize(const EngineConfig& config) {
    if (initialized_) {
        return true;
    }

    core::log_info("Engine", "Booting " + config.app_name + " (C++20 / Vulkan-first)");
    core::log_info("Engine", "JobSystem ready with " + std::to_string(jobs_.worker_count()) + " worker threads.");

    vfs_.clear_mounts();
    vfs_.mount_directory(config.base_path / "valve", 0);
    if (!config.game_dir.empty() && config.game_dir != "valve") {
        vfs_.mount_directory(config.base_path / config.game_dir, 10);
    }

    rhi::DeviceCreateDesc rhi_desc{};
    rhi_desc.backend = config.graphics_backend;
    rhi_desc.app_name = config.app_name;
    rhi_desc.enable_validation = config.enable_gpu_validation;
    rhi_desc.surface = config.surface;

    auto dev_res = rhi::create_device(rhi_desc);
    if (!dev_res) {
        return dev_res.error();
    }

    device_ = std::move(dev_res).value();
    initialized_ = true;
    frame_index_ = 0;

    core::log_info(
        "Engine",
        "Active RHI: " + std::string(rhi::to_string(device_->info().backend)) +
            " (" + device_->info().adapter_name + ")"
    );

    return true;
}

void Engine::resize(u32 width, u32 height) {
    if (initialized_ && device_) {
        device_->resize(width, height);
    }
}

bool Engine::render_frame(const rhi::FrameInput& input) {
    if (!initialized_ || !device_) {
        return false;
    }
    const bool ok = device_->render_demo_frame(input);
    if (ok) {
        ++frame_index_;
    }
    return ok;
}

void Engine::tick_once() {
    rhi::FrameInput input{};
    input.time_seconds = static_cast<f32>(frame_index_) * (1.0f / 60.0f);
    (void)render_frame(input);
}

void Engine::shutdown() {
    if (!initialized_) {
        return;
    }

    jobs_.wait_idle();
    if (device_) {
        device_->wait_idle();
        device_.reset();
    }
    initialized_ = false;
    core::log_info("Engine", "Engine shutdown complete after " + std::to_string(frame_index_) + " frames.");
}

} // namespace gsr::runtime
