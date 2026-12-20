#pragma once

#include "metal/metal_device.hpp"

#if defined(__APPLE__) && defined(GSR_HAS_METAL) && GSR_HAS_METAL

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"

#include <TargetConditionals.h>

#if __has_feature(modules)
@import Foundation;
@import Metal;
@import QuartzCore;
#if TARGET_OS_OSX
@import AppKit;
#endif
#else
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#if TARGET_OS_OSX
#import <AppKit/AppKit.h>
#endif
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <vector>


namespace gsr::rhi::metal_detail {

#if __has_feature(objc_arc)
#define GSR_OBJC_BRIDGE(Type, ptr) ((__bridge Type)(ptr))
#else
#define GSR_OBJC_BRIDGE(Type, ptr) ((Type)(ptr))
#endif

template <typename T>
class ObjCPtr {
public:
    ObjCPtr() noexcept = default;
    ObjCPtr(std::nullptr_t) noexcept : ptr_(nil) {}
    explicit ObjCPtr(T p, bool take_ownership = false) noexcept : ptr_(p) {
#if !__has_feature(objc_arc)
        if (!take_ownership && ptr_ != nil) {
            [ptr_ retain];
        }
#else
        (void)take_ownership;
#endif
    }
    ~ObjCPtr() { reset(); }

    ObjCPtr(const ObjCPtr& other) noexcept : ptr_(other.ptr_) {
#if !__has_feature(objc_arc)
        if (ptr_ != nil) {
            [ptr_ retain];
        }
#endif
    }

    ObjCPtr& operator=(const ObjCPtr& other) noexcept {
        if (this != &other) {
#if !__has_feature(objc_arc)
            T old = ptr_;
            ptr_ = other.ptr_;
            if (ptr_ != nil) {
                [ptr_ retain];
            }
            if (old != nil) {
                [old release];
            }
#else
            ptr_ = other.ptr_;
#endif
        }
        return *this;
    }

    ObjCPtr(ObjCPtr&& other) noexcept : ptr_(other.ptr_) {
        other.ptr_ = nil;
    }

    ObjCPtr& operator=(ObjCPtr&& other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            other.ptr_ = nil;
        }
        return *this;
    }

    void reset(T p = nil, bool take_ownership = false) noexcept {
#if !__has_feature(objc_arc)
        T old = ptr_;
        ptr_ = p;
        if (!take_ownership && ptr_ != nil) {
            [ptr_ retain];
        }
        if (old != nil) {
            [old release];
        }
#else
        (void)take_ownership;
        ptr_ = p;
#endif
    }

    [[nodiscard]] T get() const noexcept { return ptr_; }
    [[nodiscard]] explicit operator bool() const noexcept { return ptr_ != nil; }

private:
    T ptr_ = nil;
};


constexpr u32 kMaxFramesInFlight = 3u;
constexpr u32 kAllFrameSlotsMask = (1u << kMaxFramesInFlight) - 1u;

struct SkyboxVertex {
    f32 pos[3];
    f32 uv[2];
};

struct BspUniforms {
    f32 view_proj[16];
    f32 params[4];
    f32 lightstyles[12];
};
static_assert(sizeof(BspUniforms) == 128, "BspUniforms must match MSL float4x4 + float4 + float4[3]");

struct SkyboxUniforms {
    f32 view_proj_rot[16];
};
static_assert(sizeof(SkyboxUniforms) == 64, "SkyboxUniforms must be 64 bytes");

struct SpriteUniforms {
    f32 view_proj[16];
    f32 cam_right[4];
    f32 cam_up[4];
};
static_assert(sizeof(SpriteUniforms) == 96, "SpriteUniforms must be 96 bytes");

struct HudUniforms {
    f32 ortho[16];
};
static_assert(sizeof(HudUniforms) == 64, "HudUniforms must be 64 bytes");

// Right-handed perspective projection for Metal NDC:
// X in [-1, 1], Y in [-1, 1] (+Y up), Z in [0, 1].
inline math::Mat4 perspective_metal(f32 fov_y_radians, f32 aspect, f32 z_near, f32 z_far) noexcept {
    const f32 safe_fov = (std::isfinite(fov_y_radians) && fov_y_radians > 1e-3f && fov_y_radians < (math::kPi - 1e-3f))
                             ? fov_y_radians
                             : (math::kPi * 0.5f);
    const f32 safe_aspect = (std::isfinite(aspect) && aspect > 0.01f) ? aspect : 1.0f;
    const f32 safe_near = (std::isfinite(z_near) && z_near > 1e-4f) ? z_near : 0.1f;
    f32 safe_far = std::isfinite(z_far) ? z_far : (safe_near + 1000.0f);
    if (std::abs(safe_near - safe_far) <= 1e-4f) {
        safe_far = safe_near + 1000.0f;
    }

    const f32 f = 1.0f / std::tan(safe_fov * 0.5f);
    math::Mat4 out{};
    out.m.fill(0.0f);
    out.at(0, 0) = f / safe_aspect;
    out.at(1, 1) = f; // Metal clip-space +Y points up
    out.at(2, 2) = safe_far / (safe_near - safe_far);
    out.at(2, 3) = -1.0f;
    out.at(3, 2) = (safe_far * safe_near) / (safe_near - safe_far);
    return out;
}

inline std::array<SkyboxVertex, 36> build_skybox_vertices() {
    // 6 faces in order: 0:+X(rt), 1:-X(lf), 2:+Y(up), 3:-Y(dn), 4:-Z(ft), 5:+Z(bk)
    // UVs oriented for top-left TGA origin.
    return {{
        // 0: +X (right)
        {{ 1,-1,-1},{0,1}}, {{ 1,-1, 1},{1,1}}, {{ 1, 1, 1},{1,0}},
        {{ 1,-1,-1},{0,1}}, {{ 1, 1, 1},{1,0}}, {{ 1, 1,-1},{0,0}},
        // 1: -X (left)
        {{-1,-1, 1},{0,1}}, {{-1,-1,-1},{1,1}}, {{-1, 1,-1},{1,0}},
        {{-1,-1, 1},{0,1}}, {{-1, 1,-1},{1,0}}, {{-1, 1, 1},{0,0}},
        // 2: +Y (up)
        {{-1, 1,-1},{0,1}}, {{ 1, 1,-1},{1,1}}, {{ 1, 1, 1},{1,0}},
        {{-1, 1,-1},{0,1}}, {{ 1, 1, 1},{1,0}}, {{-1, 1, 1},{0,0}},
        // 3: -Y (down)
        {{-1,-1, 1},{0,1}}, {{ 1,-1, 1},{1,1}}, {{ 1,-1,-1},{1,0}},
        {{-1,-1, 1},{0,1}}, {{ 1,-1,-1},{1,0}}, {{-1,-1,-1},{0,0}},
        // 4: -Z (front)
        {{-1,-1,-1},{0,1}}, {{ 1,-1,-1},{1,1}}, {{ 1, 1,-1},{1,0}},
        {{-1,-1,-1},{0,1}}, {{ 1, 1,-1},{1,0}}, {{-1, 1,-1},{0,0}},
        // 5: +Z (back)
        {{ 1,-1, 1},{0,1}}, {{-1,-1, 1},{1,1}}, {{-1, 1, 1},{1,0}},
        {{ 1,-1, 1},{0,1}}, {{-1, 1, 1},{1,0}}, {{ 1, 1, 1},{0,0}}
    }};
}


inline math::Mat4 invert_mat4(const math::Mat4& m) noexcept {
    const f32* a = m.m.data();
    f32 inv[16]{};
    inv[0]  =  a[5]*a[10]*a[15] - a[5]*a[11]*a[14] - a[9]*a[6]*a[15] + a[9]*a[7]*a[14] + a[13]*a[6]*a[11] - a[13]*a[7]*a[10];
    inv[4]  = -a[4]*a[10]*a[15] + a[4]*a[11]*a[14] + a[8]*a[6]*a[15] - a[8]*a[7]*a[14] - a[12]*a[6]*a[11] + a[12]*a[7]*a[10];
    inv[8]  =  a[4]*a[9]*a[15]  - a[4]*a[11]*a[13] - a[8]*a[5]*a[15] + a[8]*a[7]*a[13] + a[12]*a[5]*a[11] - a[12]*a[7]*a[9];
    inv[12] = -a[4]*a[9]*a[14]  + a[4]*a[10]*a[13] + a[8]*a[5]*a[14] - a[8]*a[6]*a[13] - a[12]*a[5]*a[10] + a[12]*a[6]*a[9];
    inv[1]  = -a[1]*a[10]*a[15] + a[1]*a[11]*a[14] + a[9]*a[2]*a[15] - a[9]*a[3]*a[14] - a[13]*a[2]*a[11] + a[13]*a[3]*a[10];
    inv[5]  =  a[0]*a[10]*a[15] - a[0]*a[11]*a[14] - a[8]*a[2]*a[15] + a[8]*a[3]*a[14] + a[12]*a[2]*a[11] - a[12]*a[3]*a[10];
    inv[9]  = -a[0]*a[9]*a[15]  + a[0]*a[11]*a[13] + a[8]*a[1]*a[15] - a[8]*a[3]*a[13] - a[12]*a[1]*a[11] + a[12]*a[3]*a[9];
    inv[13] =  a[0]*a[9]*a[14]  - a[0]*a[10]*a[13] - a[8]*a[1]*a[14] + a[8]*a[2]*a[13] + a[12]*a[1]*a[10] - a[12]*a[2]*a[9];
    inv[2]  =  a[1]*a[6]*a[15]  - a[1]*a[7]*a[14]  - a[5]*a[2]*a[15] + a[5]*a[3]*a[14] + a[13]*a[2]*a[7]  - a[13]*a[3]*a[6];
    inv[6]  = -a[0]*a[6]*a[15]  + a[0]*a[7]*a[14]  + a[4]*a[2]*a[15] - a[4]*a[3]*a[14] - a[12]*a[2]*a[7]  + a[12]*a[3]*a[6];
    inv[10] =  a[0]*a[5]*a[15]  - a[0]*a[7]*a[13]  - a[4]*a[1]*a[15] + a[4]*a[3]*a[13] + a[12]*a[1]*a[7]  - a[12]*a[3]*a[5];
    inv[14] = -a[0]*a[5]*a[14]  + a[0]*a[6]*a[13]  + a[4]*a[1]*a[14] - a[4]*a[2]*a[13] - a[12]*a[1]*a[6]  + a[12]*a[2]*a[5];
    inv[3]  = -a[1]*a[6]*a[11]  + a[1]*a[7]*a[10]  + a[5]*a[2]*a[11] - a[5]*a[3]*a[10] - a[9]*a[2]*a[7]   + a[9]*a[3]*a[6];
    inv[7]  =  a[0]*a[6]*a[11]  - a[0]*a[7]*a[10]  - a[4]*a[2]*a[11] + a[4]*a[3]*a[10] + a[8]*a[2]*a[7]   - a[8]*a[3]*a[6];
    inv[11] = -a[0]*a[5]*a[11]  + a[0]*a[7]*a[9]   + a[4]*a[1]*a[11] - a[4]*a[3]*a[9]  - a[8]*a[1]*a[7]   + a[8]*a[3]*a[5];
    inv[15] =  a[0]*a[5]*a[10]  - a[0]*a[6]*a[9]   - a[4]*a[1]*a[10] + a[4]*a[2]*a[9]  + a[8]*a[1]*a[6]   - a[8]*a[2]*a[5];
    const f32 det = a[0]*inv[0] + a[1]*inv[4] + a[2]*inv[8] + a[3]*inv[12];
    math::Mat4 out{};
    if (std::abs(det) < 1e-12f) {
        return out;
    }
    const f32 inv_det = 1.0f / det;
    for (std::size_t i = 0; i < 16u; ++i) {
        out.m[i] = inv[i] * inv_det;
    }
    return out;
}

class MetalRtContext;

class MetalCommandList final : public CommandList {
public:
    void begin() override {}
    void begin_rendering(const RenderPassDesc&) override {}
    void draw(u32, u32, u32, u32) override {}
    void draw_indexed(u32, u32, u32, i32, u32) override {}
    void end_rendering() override {}
    void end() override {}
};


class MetalDevice final : public Device {
public:
    MetalDevice() = default;
    ~MetalDevice() override;
    Result<bool> initialize(const DeviceCreateDesc& desc);
    const DeviceInfo& info() const noexcept override { return info_; }
    CommandList* begin_frame() override { return &cmd_list_; }
    void end_frame_and_present() override {}
    void resize(u32 width, u32 height) override;
    Result<bool> upload_world(const WorldUploadData& world) override;
    void update_world_indices(std::span<const u32> indices, std::span<const WorldBatchData> batches) override;
    void update_world_vertex_slice(u32 first_vertex, std::span<const WorldVertexData> vertices) override;
    void update_world_lightmap(const WorldTextureData& lightmap_atlas) override;
    Result<bool> upload_skybox(const std::array<WorldTextureData, 6>& faces) override;
    Result<bool> upload_sprites(const SpriteUploadData& sprites) override;
    void update_sprite_vertices(std::span<const SpriteVertexData> vertices) override;
    Result<bool> upload_hud_font(const WorldTextureData& atlas) override;
    Result<bool> upload_ui_texture(UiTextureSlot slot, const WorldTextureData& texture) override;
    void update_hud_vertices(std::span<const HudVertexData> vertices) override;
    void update_hud_batches(std::span<const HudDrawBatch> batches) override;
    Result<bool> upload_viewmodel(const ViewmodelUploadData& vm) override;
    void update_viewmodel_vertices(std::span<const WorldVertexData> vertices) override;
    Result<bool> upload_dynamic_entity_textures(std::span<const WorldTextureData> textures) override;
    void update_dynamic_entities(
        std::span<const WorldVertexData> vertices,
        std::span<const WorldBatchData> batches
    ) override;
    void update_dynamic_sprites(std::span<const SpriteVertexData> vertices) override;
    void update_decals(std::span<const WorldVertexData> vertices) override;
    Extent2D display_extent() const noexcept override { return display_extent_; }
    void set_vsync(bool enabled) override;
    bool vsync_enabled() const noexcept override { return vsync_enabled_; }
    void set_texture_filter(bool linear, f32 anisotropy) override;
    bool texture_filter_linear() const noexcept override { return texture_filter_linear_; }
    f32 texture_anisotropy() const noexcept override { return texture_anisotropy_; }
    FrameStats last_frame_stats() const noexcept override { return last_frame_stats_; }
    void set_ray_tracing_config(const RayTracingConfig& cfg) override;
    RayTracingStatus ray_tracing_status() const noexcept override;
    void upload_rt_world_scene(const RtWorldSceneUpload& scene) override;
    void update_rt_frame_motion(const RtFrameMotionData& motion) override;
    RtSceneStats rt_scene_stats() const noexcept override;
    void request_temporal_reset() noexcept override;
    void wait_idle() override;
    bool render_demo_frame(const FrameInput& input) override;
private:
    bool create_samplers();
    bool rebuild_diffuse_sampler();
    bool create_pipelines_and_depth_states();
    bool create_static_resources();
    void ensure_depth_texture(u32 width, u32 height);
    struct PendingTextureUpload {
        ObjCPtr<id<MTLTexture>> tex;
        ObjCPtr<id<MTLBuffer>> staging;
        u32 width = 0u;
        u32 height = 0u;
        bool generate_mips = false;
    };
    ObjCPtr<id<MTLTexture>> create_rgba8_texture_deferred_mips(
        const WorldTextureData& tex,
        bool generate_mips,
        std::vector<PendingTextureUpload>& upload_queue
    );
    void flush_texture_uploads(std::vector<PendingTextureUpload>& uploads);
    ObjCPtr<id<MTLTexture>> create_rgba8_texture(const WorldTextureData& tex, bool generate_mips);
    bool ensure_buffer_capacity(ObjCPtr<id<MTLBuffer>>& buf, std::size_t& capacity_bytes, std::size_t required_bytes);
    void sync_frame_buffers(u32 slot);
    DeviceInfo info_{};
    MetalCommandList cmd_list_{};
    Extent2D display_extent_{1280u, 720u};
    bool vsync_enabled_ = false;
    bool temporal_reset_pending_ = true;
    RayTracingConfig rt_config_{};
    std::unique_ptr<MetalRtContext> rt_ctx_;
    bool rt_pipeline_init_attempted_ = false;
    math::Mat4 prev_view_proj_{};
    bool has_prev_view_proj_ = false;
    bool texture_filter_linear_ = true;
    f32 texture_anisotropy_ = 8.0f;
    FrameStats last_frame_stats_{};
    ObjCPtr<id<MTLDevice>> device_;
    ObjCPtr<id<MTLCommandQueue>> command_queue_;
    ObjCPtr<CAMetalLayer*> metal_layer_;
    dispatch_semaphore_t frame_semaphore_ = nullptr;
    u32 frame_slot_ = 0u;
    ObjCPtr<id<MTLTexture>> depth_tex_;
    bool depth_dirty_ = true;
    ObjCPtr<id<MTLSamplerState>> diffuse_sampler_;
    ObjCPtr<id<MTLSamplerState>> clamp_linear_sampler_;
    ObjCPtr<id<MTLRenderPipelineState>> world_opaque_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> world_alphatest_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> world_alpha_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> world_additive_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> skybox_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> sprite_alpha_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> sprite_additive_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> hud_alpha_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> hud_additive_pso_;
    ObjCPtr<id<MTLDepthStencilState>> ds_less_write_;
    ObjCPtr<id<MTLDepthStencilState>> ds_less_nowrite_;
    ObjCPtr<id<MTLDepthStencilState>> ds_lequal_nowrite_;
    ObjCPtr<id<MTLDepthStencilState>> ds_always_nowrite_;
    ObjCPtr<id<MTLTexture>> fallback_white_tex_;
    ObjCPtr<id<MTLTexture>> dyn_ent_fallback_tex_;
    ObjCPtr<id<MTLTexture>> dyn_sprite_glow_tex_;
    ObjCPtr<id<MTLTexture>> decal_tex_;
    bool has_world_ = false;
    std::vector<WorldVertexData> world_cpu_vertices_;
    std::vector<u32> world_cpu_indices_;
    std::vector<WorldBatchData> world_batches_;
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> world_vb_{};
    std::array<std::size_t, kMaxFramesInFlight> world_vb_capacity_{};
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> world_ib_{};
    std::array<std::size_t, kMaxFramesInFlight> world_ib_capacity_{};
    u32 world_vb_dirty_mask_ = 0u;
    std::array<std::size_t, kMaxFramesInFlight> world_vb_dirty_min_{};
    std::array<std::size_t, kMaxFramesInFlight> world_vb_dirty_max_{};
    u32 world_ib_dirty_mask_ = 0u;
    std::vector<ObjCPtr<id<MTLTexture>>> world_textures_;
    ObjCPtr<id<MTLTexture>> world_lightmap_tex_;
    bool has_skybox_ = false;
    ObjCPtr<id<MTLBuffer>> skybox_vb_;
    std::array<ObjCPtr<id<MTLTexture>>, 6u> skybox_textures_{};
    ObjCPtr<id<MTLBuffer>> sprite_vb_;
    u32 sprite_vertex_count_ = 0u;
    std::vector<SpriteBatchData> sprite_batches_;
    std::vector<ObjCPtr<id<MTLTexture>>> sprite_textures_;
    std::vector<SpriteVertexData> dyn_sprite_cpu_vertices_;
    u32 dyn_sprite_vertex_count_ = 0u;
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> dyn_sprite_vb_{};
    std::array<std::size_t, kMaxFramesInFlight> dyn_sprite_vb_capacity_{};
    u32 dyn_sprite_vb_dirty_mask_ = 0u;
    std::vector<WorldVertexData> decal_cpu_vertices_;
    u32 decal_vertex_count_ = 0u;
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> decal_vb_{};
    std::array<std::size_t, kMaxFramesInFlight> decal_vb_capacity_{};
    u32 decal_vb_dirty_mask_ = 0u;
    std::vector<WorldVertexData> dyn_ent_cpu_vertices_;
    std::vector<WorldBatchData> dyn_ent_batches_;
    u32 dyn_ent_vertex_count_ = 0u;
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> dyn_ent_vb_{};
    std::array<std::size_t, kMaxFramesInFlight> dyn_ent_vb_capacity_{};
    u32 dyn_ent_vb_dirty_mask_ = 0u;
    std::vector<ObjCPtr<id<MTLTexture>>> dyn_ent_model_textures_;
    bool has_viewmodel_ = false;
    std::vector<WorldVertexData> vm_cpu_vertices_;
    std::vector<WorldBatchData> vm_batches_;
    ObjCPtr<id<MTLBuffer>> vm_ib_;
    u32 vm_index_count_ = 0u;
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> vm_vb_{};
    std::array<std::size_t, kMaxFramesInFlight> vm_vb_capacity_{};
    u32 vm_vb_dirty_mask_ = 0u;
    std::vector<ObjCPtr<id<MTLTexture>>> vm_textures_;
    std::array<ObjCPtr<id<MTLTexture>>, static_cast<std::size_t>(UiTextureSlot::Count)> ui_textures_{};
    std::vector<HudVertexData> hud_cpu_vertices_;
    std::vector<HudDrawBatch> hud_batches_;
    u32 hud_vertex_count_ = 0u;
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> hud_vb_{};
    std::array<std::size_t, kMaxFramesInFlight> hud_vb_capacity_{};
    u32 hud_vb_dirty_mask_ = 0u;
};

} // namespace gsr::rhi::metal_detail

#endif // defined(__APPLE__) && defined(GSR_HAS_METAL) && GSR_HAS_METAL
