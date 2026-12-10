#pragma once

#include "gsr/core/job_system.hpp"
#include "gsr/core/types.hpp"
#include "gsr/core/vfs.hpp"
#include "gsr/rhi/rhi_device.hpp"

#include <filesystem>
#include <memory>
#include <string>

namespace gsr::runtime {

struct EngineConfig {
    std::string app_name = "GoldSrc Reborn";
    std::string game_dir = "valve";
    std::filesystem::path base_path = ".";
    rhi::BackendType graphics_backend = rhi::BackendType::Auto;
    bool enable_gpu_validation = true;
    rhi::NativeSurfaceDesc surface{};
};

class Engine {
public:
    Engine();
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    [[nodiscard]] Result<bool> initialize(const EngineConfig& config);
    void resize(u32 width, u32 height);
    bool render_frame(const rhi::FrameInput& input);
    void tick_once();
    void shutdown();

    [[nodiscard]] bool is_running() const noexcept { return initialized_; }
    [[nodiscard]] core::Vfs& vfs() noexcept { return vfs_; }
    [[nodiscard]] core::JobSystem& jobs() noexcept { return jobs_; }
    [[nodiscard]] const rhi::Device* gpu_device() const noexcept { return device_.get(); }

private:
    bool initialized_ = false;
    u64 frame_index_ = 0;
    core::Vfs vfs_;
    core::JobSystem jobs_;
    std::unique_ptr<rhi::Device> device_;
};

} // namespace gsr::runtime
