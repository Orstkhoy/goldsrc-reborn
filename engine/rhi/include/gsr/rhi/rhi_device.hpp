#pragma once

#include "gsr/core/types.hpp"
#include "gsr/rhi/rhi_command_list.hpp"
#include "gsr/rhi/rhi_types.hpp"

#include <array>
#include <memory>
#include <span>

namespace gsr::rhi {

class Device {
public:
    virtual ~Device() = default;

    [[nodiscard]] virtual const DeviceInfo& info() const noexcept = 0;
    [[nodiscard]] virtual CommandList* begin_frame() = 0;
    virtual void end_frame_and_present() = 0;
    virtual void resize(u32 width, u32 height) = 0;
    [[nodiscard]] virtual Result<bool> upload_world(const WorldUploadData& world) = 0;
    virtual void update_world_indices(std::span<const u32> indices, std::span<const WorldBatchData> batches) = 0;
    virtual void update_world_vertex_slice(u32 first_vertex, std::span<const WorldVertexData> vertices) = 0;
    virtual void update_world_lightmap(const WorldTextureData& lightmap_atlas) { (void)lightmap_atlas; }
    [[nodiscard]] virtual Result<bool> upload_skybox(const std::array<WorldTextureData, 6>& faces) = 0;
    [[nodiscard]] virtual Result<bool> upload_sprites(const SpriteUploadData& sprites) = 0;
    virtual void update_sprite_vertices(std::span<const SpriteVertexData> vertices) { (void)vertices; }
    [[nodiscard]] virtual Result<bool> upload_hud_font(const WorldTextureData& atlas) = 0;
    [[nodiscard]] virtual Result<bool> upload_ui_texture(UiTextureSlot slot, const WorldTextureData& texture) = 0;
    virtual void update_hud_vertices(std::span<const HudVertexData> vertices) = 0;
    virtual void update_hud_batches(std::span<const HudDrawBatch> batches) = 0;
    [[nodiscard]] virtual Result<bool> upload_viewmodel(const ViewmodelUploadData& vm) = 0;
    virtual void update_viewmodel_vertices(std::span<const WorldVertexData> vertices) = 0;
    [[nodiscard]] virtual Result<bool> upload_dynamic_entity_textures(std::span<const WorldTextureData> textures) = 0;
    virtual void update_dynamic_entities(
        std::span<const WorldVertexData> vertices,
        std::span<const WorldBatchData> batches = {}
    ) = 0;
    virtual void update_dynamic_sprites(std::span<const SpriteVertexData> vertices) = 0;
    virtual void update_decals(std::span<const WorldVertexData> vertices) = 0;
    [[nodiscard]] virtual Extent2D display_extent() const noexcept = 0;
    virtual bool render_demo_frame(const FrameInput& input) = 0;
    virtual void set_vsync(bool enabled) { (void)enabled; }
    [[nodiscard]] virtual bool vsync_enabled() const noexcept { return false; }
    virtual void set_texture_filter(bool linear, f32 anisotropy) { (void)linear; (void)anisotropy; }
    [[nodiscard]] virtual bool texture_filter_linear() const noexcept { return true; }
    [[nodiscard]] virtual f32 texture_anisotropy() const noexcept { return 8.0f; }
    [[nodiscard]] virtual FrameStats last_frame_stats() const noexcept { return {}; }
    virtual void set_neural_render_config(const NeuralRenderConfig& cfg) { (void)cfg; }
    [[nodiscard]] virtual NeuralRenderStatus neural_render_status() const noexcept { return {}; }
    virtual void set_ray_tracing_config(const RayTracingConfig& cfg) { (void)cfg; }
    [[nodiscard]] virtual RayTracingStatus ray_tracing_status() const noexcept { return {}; }
    virtual void upload_rt_world_scene(const RtWorldSceneUpload& scene) { (void)scene; }
    virtual void update_rt_frame_motion(const RtFrameMotionData& motion) { (void)motion; }
    [[nodiscard]] virtual RtSceneStats rt_scene_stats() const noexcept { return {}; }
    virtual void request_temporal_reset() noexcept {}
    virtual void wait_idle() = 0;
};

[[nodiscard]] bool is_vulkan_compiled_in() noexcept;
[[nodiscard]] bool is_dx12_compiled_in() noexcept;
[[nodiscard]] bool is_metal_compiled_in() noexcept;
[[nodiscard]] bool is_vk_rt_shaders_compiled_in() noexcept;
[[nodiscard]] bool is_dxil_rt_shaders_compiled_in() noexcept;
[[nodiscard]] bool validate_embedded_rt_canary_shaders() noexcept;
[[nodiscard]] Result<std::unique_ptr<Device>> create_device(const DeviceCreateDesc& desc);
[[nodiscard]] std::vector<u8> load_pipeline_cache_bytes(const std::string& path);
bool save_pipeline_cache_bytes(const std::string& path, std::span<const u8> data);

} // namespace gsr::rhi
