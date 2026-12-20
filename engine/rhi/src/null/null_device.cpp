#include "vulkan/vk_device.hpp"

#include "gsr/core/log.hpp"

#include <cstddef>
#include <vector>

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
        info_.rt_caps = {};
        info_.rt_caps.compiled_vk_rt_shaders = is_vk_rt_shaders_compiled_in();
        info_.rt_caps.compiled_dxil_rt_shaders = is_dxil_rt_shaders_compiled_in();
        core::log_info("RHI/Null", "Initialized Null RHI device (headless / CI mode).");
    }

    const DeviceInfo& info() const noexcept override { return info_; }
    CommandList* begin_frame() override { return &cmd_list_; }
    void end_frame_and_present() override {}
    void resize(u32 width, u32 height) override { extent_ = {width, height}; }
    Result<bool> upload_world(const WorldUploadData& world) override {
        world_batches_.assign(world.batches.begin(), world.batches.end());
        return true;
    }
    void update_world_indices(std::span<const u32>, std::span<const WorldBatchData> batches) override {
        world_batches_.assign(batches.begin(), batches.end());
    }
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
    void update_dynamic_entities(std::span<const WorldVertexData> verts, std::span<const WorldBatchData> batches) override {
        dyn_vert_count_ = static_cast<u32>(verts.size());
        dyn_batches_.assign(batches.begin(), batches.end());
    }
    void update_dynamic_sprites(std::span<const SpriteVertexData>) override {}
    void update_decals(std::span<const WorldVertexData>) override {}
    Extent2D display_extent() const noexcept override { return extent_; }
    bool render_demo_frame(const FrameInput& input) override {
        FrameStats st{};
        auto count_pass = [&](u8 mask) {
            for (const auto& wb : world_batches_) {
                if ((wb.view_mask & mask) == 0u || wb.index_count == 0u) continue;
                ++st.draw_calls;
                ++st.world_batches;
                st.triangles += wb.index_count / 3u;
            }
            if (!dyn_batches_.empty()) {
                for (const auto& db : dyn_batches_) {
                    if ((db.view_mask & mask) == 0u || db.index_count == 0u) continue;
                    ++st.draw_calls;
                    ++st.dyn_batches;
                    st.triangles += db.index_count / 3u;
                }
            } else if (dyn_vert_count_ > 0u) {
                ++st.draw_calls;
                ++st.dyn_batches;
                st.triangles += dyn_vert_count_ / 3u;
            }
        };
        count_pass(kViewMaskMain);
        if (input.pip_camera.enabled && input.pip_camera.rect_w >= 16u && input.pip_camera.rect_h >= 16u) {
            count_pass(kViewMaskPip);
        }
        st.draw_calls += static_cast<u32>(hud_batch_count_);
        last_stats_ = st;
        return true;
    }
    FrameStats last_frame_stats() const noexcept override { return last_stats_; }
    void set_vsync(bool enabled) override { vsync_enabled_ = enabled; }
    bool vsync_enabled() const noexcept override { return vsync_enabled_; }
    void set_ray_tracing_config(const RayTracingConfig& cfg) override {
        if (rt_config_.mode != cfg.mode ||
            rt_config_.debug_view != cfg.debug_view ||
            rt_config_.denoiser != cfg.denoiser ||
            rt_config_.upscaler != cfg.upscaler ||
            rt_config_.upscaler_quality != cfg.upscaler_quality ||
            rt_config_.frame_gen != cfg.frame_gen) {
            ++temporal_reset_count_;
        }
        rt_config_ = cfg;
    }
    RayTracingStatus ray_tracing_status() const noexcept override {
        return build_ray_tracing_status(rt_config_, info_.rt_caps, extent_, false, "NULL RHI (NO HW RT)");
    }
    void upload_rt_world_scene(const RtWorldSceneUpload& scene) override {
        rt_scene_stats_.static_world_triangles = static_cast<u32>(scene.static_world_indices.size() / 3u);
        rt_scene_stats_.static_world_batches = static_cast<u32>(scene.static_world_batches.size());
        rt_scene_stats_.dynamic_submodel_count = static_cast<u32>(scene.dynamic_submodels.size());
        rt_scene_stats_.dynamic_submodel_triangles = static_cast<u32>(scene.dynamic_submodel_indices.size() / 3u);
        rt_scene_stats_.material_count = static_cast<u32>(scene.materials.size());
        u32 emissive_cnt = 0u;
        for (const auto& m : scene.materials) {
            if ((m.surface_flags & kRtMatFlagEmissive) != 0u || m.emissive_strength > 0.0f) {
                ++emissive_cnt;
            }
        }
        rt_scene_stats_.emissive_material_count = emissive_cnt;
        rt_scene_stats_.static_light_count = static_cast<u32>(scene.static_lights.size());
        rt_scene_stats_.has_sun_light = scene.has_sun_light;
    }
    void update_rt_frame_motion(const RtFrameMotionData& motion) override {
        rt_scene_stats_.frame_light_count = static_cast<u32>(motion.frame_lights.size());
        rt_scene_stats_.world_motion_slice_count = static_cast<u32>(motion.world_motion_slices.size());
        rt_scene_stats_.world_motion_vertex_count = static_cast<u32>(motion.prev_world_slice_positions.size());
        rt_scene_stats_.dynamic_entity_motion_vertex_count = static_cast<u32>(motion.prev_dynamic_entity_positions.size());
        rt_scene_stats_.viewmodel_isolated =
            motion.viewmodel_isolation.isolate_from_world_tlas &&
            motion.viewmodel_isolation.isolate_depth_buffer &&
            motion.viewmodel_isolation.zero_world_motion_vectors;
    }
    RtSceneStats rt_scene_stats() const noexcept override {
        RtSceneStats out = rt_scene_stats_;
        out.temporal_reset_count = static_cast<u32>(temporal_reset_count_);
        return out;
    }
    void request_temporal_reset() noexcept override { ++temporal_reset_count_; }
    void wait_idle() override {}

private:
    DeviceInfo info_;
    NullCommandList cmd_list_;
    Extent2D extent_{1280u, 720u};
    std::vector<WorldBatchData> world_batches_;
    std::vector<WorldBatchData> dyn_batches_;
    u32 dyn_vert_count_ = 0u;
    std::size_t hud_batch_count_ = 0;
    std::size_t lightmap_updates_ = 0;
    std::size_t temporal_reset_count_ = 0;
    RayTracingConfig rt_config_{};
    RtSceneStats rt_scene_stats_{};
    FrameStats last_stats_{};
    bool vsync_enabled_ = false;
};

} // namespace

Result<std::unique_ptr<Device>> create_null_device(const DeviceCreateDesc& desc) {
    return std::unique_ptr<Device>(std::make_unique<NullDevice>(desc));
}

} // namespace gsr::rhi
