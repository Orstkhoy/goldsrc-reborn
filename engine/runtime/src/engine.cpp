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
    rhi_desc.native_window_handle = config.native_window_handle;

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

void Engine::tick_once() {
    if (!initialized_ || !device_) {
        return;
    }

    if (auto* cmd = device_->begin_frame(); cmd != nullptr) {
        rhi::RenderPassDesc pass{};
        pass.render_area = {1280, 720};
        cmd->begin();
        cmd->begin_rendering(pass);
        cmd->end_rendering();
        cmd->end();
    }
    device_->end_frame_and_present();
    ++frame_index_;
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
