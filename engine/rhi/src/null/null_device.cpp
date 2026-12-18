#include "vulkan/vk_device.hpp"

#include "gsr/core/log.hpp"

#include <cstddef>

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
    explicit NullDevice(const DeviceCreateDesc& desc)
        : extent_{desc.surface.width, desc.surface.height}
        , vsync_enabled_(desc.vsync) {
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
    void resize(u32 width, u32 height) override { extent_ = {width, height}; }
    Result<bool> upload_world(const WorldUploadData&) override { return true; }
    void update_world_indices(std::span<const u32>, std::span<const WorldBatchData>) override {}
    void update_world_vertex_slice(u32, std::span<const WorldVertexData>) override {}
    void update_world_lightmap(const WorldTextureData& lightmap_atlas) override {
        if (lightmap_atlas.width > 0 && lightmap_atlas.height > 0 && !lightmap_atlas.rgba8.empty()) {
            ++lightmap_updates_;
        }
    }
    Result<bool> upload_skybox(const std::array<WorldTextureData, 6>&) override { return true; }
    Result<bool> upload_sprites(const SpriteUploadData&) override { return true; }
    void update_sprite_vertices(std::span<const SpriteVertexData>) override {}
    Result<bool> upload_hud_font(const WorldTextureData&) override { return true; }
    Result<bool> upload_ui_texture(UiTextureSlot slot, const WorldTextureData& texture) override {
        if (static_cast<std::size_t>(slot) >= static_cast<std::size_t>(UiTextureSlot::Count)) {
            return Error{"Invalid UI texture slot"};
        }
        if (texture.width == 0 || texture.height == 0 || texture.rgba8.empty()) {
            return Error{"Empty UI texture data"};
        }
        return true;
    }
    void update_hud_vertices(std::span<const HudVertexData>) override {}
    void update_hud_batches(std::span<const HudDrawBatch> batches) override {
        hud_batch_count_ = batches.size();
    }
    Result<bool> upload_viewmodel(const ViewmodelUploadData&) override { return true; }
    void update_viewmodel_vertices(std::span<const WorldVertexData>) override {}
    Result<bool> upload_dynamic_entity_textures(std::span<const WorldTextureData>) override { return true; }
    void update_dynamic_entities(std::span<const WorldVertexData>, std::span<const WorldBatchData>) override {}
    void update_dynamic_sprites(std::span<const SpriteVertexData>) override {}
    void update_decals(std::span<const WorldVertexData>) override {}
    Extent2D display_extent() const noexcept override { return extent_; }
    bool render_demo_frame(const FrameInput&) override { return true; }
    void set_vsync(bool enabled) override { vsync_enabled_ = enabled; }
    bool vsync_enabled() const noexcept override { return vsync_enabled_; }
    void wait_idle() override {}

private:
    DeviceInfo info_;
    NullCommandList cmd_list_;
    Extent2D extent_{1280u, 720u};
    std::size_t hud_batch_count_ = 0;
    std::size_t lightmap_updates_ = 0;
    bool vsync_enabled_ = false;
};

} // namespace

Result<std::unique_ptr<Device>> create_null_device(const DeviceCreateDesc& desc) {
    return std::unique_ptr<Device>(std::make_unique<NullDevice>(desc));
}

} // namespace gsr::rhi
