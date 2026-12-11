#include "vulkan/vk_device.hpp"

#include "gsr/core/log.hpp"

namespace gsr::rhi {

namespace {

class NullCommandList final : public CommandList {
public:
    void begin() override {}
    void begin_rendering(const RenderPassDesc&) override {}
    void draw(u32, u32, u32, u32) override {}
    void draw_indexed(u32, u32, u32, i32, u32) override {}
    void end_rendering() override {}
    void end() override {}
};

class NullDevice final : public Device {
public:
    explicit NullDevice(const DeviceCreateDesc& desc) {
        info_.backend = BackendType::Null;
        info_.adapter_name = "Headless Null Adapter";
        info_.api_major = 1;
        info_.api_minor = 0;
        info_.tile_based_gpu = desc.prefer_mobile_tile_optimizations;
        info_.dynamic_rendering_supported = true;
        info_.has_swapchain = false;
        core::log_info("RHI/Null", "Initialized Null RHI device (headless / CI mode).");
    }

    const DeviceInfo& info() const noexcept override { return info_; }
    CommandList* begin_frame() override { return &cmd_list_; }
    void end_frame_and_present() override {}
    void resize(u32, u32) override {}
    Result<bool> upload_world(const WorldUploadData&) override { return true; }
    Result<bool> upload_skybox(const SkyboxUploadData&) override { return true; }
    void clear_skybox() override {}
    Result<bool> upload_studio_models(const StudioUploadData&) override { return true; }
    void clear_studio_models() override {}
    Result<bool> upload_sprite_textures(const SpriteTextureUploadData&) override { return true; }
    void clear_sprite_textures() override {}
    bool render_demo_frame(const FrameInput&) override { return true; }
    void wait_idle() override {}

private:
    DeviceInfo info_;
    NullCommandList cmd_list_;
};

} // namespace

Result<std::unique_ptr<Device>> create_null_device(const DeviceCreateDesc& desc) {
    return std::unique_ptr<Device>(std::make_unique<NullDevice>(desc));
}

} // namespace gsr::rhi
