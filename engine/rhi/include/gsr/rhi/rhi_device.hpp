#pragma once

#include "gsr/core/types.hpp"
#include "gsr/rhi/rhi_command_list.hpp"
#include "gsr/rhi/rhi_types.hpp"

#include <memory>

namespace gsr::rhi {

class Device {
public:
    virtual ~Device() = default;

    [[nodiscard]] virtual const DeviceInfo& info() const noexcept = 0;
    [[nodiscard]] virtual CommandList* begin_frame() = 0;
    virtual void end_frame_and_present() = 0;
    virtual void resize(u32 width, u32 height) = 0;
    [[nodiscard]] virtual Result<bool> upload_world(const WorldUploadData& world) = 0;
    [[nodiscard]] virtual Result<bool> upload_skybox(const SkyboxUploadData& skybox) = 0;
    virtual void clear_skybox() = 0;
    [[nodiscard]] virtual Result<bool> upload_studio_models(const StudioUploadData& studio) = 0;
    virtual void clear_studio_models() = 0;
    [[nodiscard]] virtual Result<bool> upload_sprite_textures(const SpriteTextureUploadData& sprites) = 0;
    virtual void clear_sprite_textures() = 0;
    virtual bool render_demo_frame(const FrameInput& input) = 0;
    virtual void wait_idle() = 0;
};

[[nodiscard]] bool is_vulkan_compiled_in() noexcept;
[[nodiscard]] Result<std::unique_ptr<Device>> create_device(const DeviceCreateDesc& desc);

} // namespace gsr::rhi
