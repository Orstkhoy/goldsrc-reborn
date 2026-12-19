#include "metal/metal_rt_context.hpp"
#include "metal/metal_rt_shaders.hpp"

#if defined(__APPLE__) && defined(GSR_HAS_METAL) && GSR_HAS_METAL

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gsr::rhi::metal_detail {

namespace {

constexpr u32 kRtFlagShadowsBit      = 1u << 2u;
constexpr u32 kRtFlagReflectionsBit  = 1u << 3u;
constexpr u32 kRtFlagAoBit           = 1u << 4u;
constexpr u32 kRtFlagGiBit           = 1u << 5u;
constexpr u32 kRtFlagEmissiveBit     = 1u << 6u;
constexpr u32 kRtFlagResetHistoryBit = 1u << 7u;
constexpr u32 kRtFlagSvgfActiveBit   = 1u << 8u;

[[nodiscard]] constexpr std::size_t align_up_256(std::size_t v) noexcept {
    return (v + 255u) & ~static_cast<std::size_t>(255u);
}

[[nodiscard]] constexpr u64 bytes_per_pixel(MTLPixelFormat fmt) noexcept {
    switch (fmt) {
        case MTLPixelFormatR8Unorm:      return 1u;
        case MTLPixelFormatR16Float:     return 2u;
        case MTLPixelFormatRG16Float:    return 4u;
        case MTLPixelFormatR32Float:     return 4u;
        case MTLPixelFormatDepth32Float: return 4u;
        case MTLPixelFormatRGBA8Unorm:   return 4u;
        case MTLPixelFormatRGBA16Float:  return 8u;
        default:                         return 4u;
    }
}

[[nodiscard]] MTLSize grid_groups_8x8(u32 width, u32 height) noexcept {
    const NSUInteger gx = static_cast<NSUInteger>((std::max<u32>(width, 1u) + 7u) / 8u);
    const NSUInteger gy = static_cast<NSUInteger>((std::max<u32>(height, 1u) + 7u) / 8u);
    return MTLSizeMake(gx, gy, 1u);
}

} // namespace

MetalRtContext::~MetalRtContext() {
    shutdown();
}

bool MetalRtContext::initialize(
    id<MTLDevice> device,
    id<MTLCommandQueue> command_queue,
    bool hardware_rt_supported,
    bool tile_based_gpu
) {
    shutdown();
    if (device == nil || command_queue == nil) {
        return false;
    }

    device_.reset(device, false);
    command_queue_.reset(command_queue, false);
    tile_based_gpu_ = tile_based_gpu;
    hardware_rt_supported_ = false;

#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 110000
    if (@available(macOS 11.0, iOS 14.0, *)) {
        hardware_rt_supported_ = hardware_rt_supported && ([device_.get() supportsRaytracing] ? true : false);
    }
#else
    (void)hardware_rt_supported;
#endif

    // Intentionally allocate ZERO GPU textures, pipelines, or acceleration structures
    // until r_rt_mode > 0 is actually requested (RAY_TRACING.md Section 1 invariant 4).
    temporal_reset_pending_ = true;
    return true;
}

void MetalRtContext::release_targets() {
    depth_hw_.reset();
    viewmodel_depth_hw_.reset();
    for (auto& t : linear_depth_) t.reset();
    motion_vectors_.reset();
    for (auto& t : world_normal_roughness_) t.reset();
    diffuse_albedo_.reset();
    specular_albedo_.reset();
    specular_hit_distance_.reset();
    reactive_mask_.reset();
    transparency_mask_.reset();
    raw_noisy_diffuse_.reset();
    raw_noisy_specular_.reset();
    for (auto& t : svgf_temporal_diffuse_) t.reset();
    for (auto& t : svgf_temporal_specular_) t.reset();
    for (auto& t : svgf_moments_) t.reset();
    for (auto& t : svgf_atrous_diffuse_) t.reset();
    for (auto& t : svgf_atrous_specular_) t.reset();
    scene_color_hdr_.reset();
    upscaled_color_hdr_.reset();
    hudless_color_.reset();

    render_extent_ = {};
    display_extent_ = {};
    targets_allocated_ = false;
    estimated_target_vram_bytes_ = 0u;
    temporal_reset_pending_ = true;
}

void MetalRtContext::shutdown() {
    release_targets();

    rt_lighting_pso_.reset();
    svgf_temporal_pso_.reset();
    svgf_atrous_pso_.reset();
    composite_debug_pso_.reset();
    pipelines_ready_ = false;

    static_world_blas_.reset();
    compacted_static_blas_bytes_ = 0u;

    for (u32 i = 0u; i < kRtFramesInFlight; ++i) {
        dyn_submodel_blas_[i].reset();
        dyn_submodel_blas_tri_count_[i] = 0u;
        dyn_submodel_blas_built_[i] = false;

        dyn_entity_blas_[i].reset();
        dyn_entity_blas_tri_count_[i] = 0u;
        dyn_entity_blas_built_[i] = false;

        tlas_[i].reset();
        tlas_size_bytes_[i] = 0u;
        tlas_instance_buf_[i].reset();
        tlas_instance_cap_[i] = 0u;
        scratch_ring_buf_[i].reset();
        scratch_ring_cap_[i] = 0u;
        uniform_ring_buf_[i].reset();
        frame_lights_ring_buf_[i].reset();
    }

    dummy_zero_buf_.reset();
    materials_buf_.reset();
    materials_buf_cap_ = 0u;
    static_indices_buf_.reset();
    static_indices_buf_cap_ = 0u;
    static_tri_materials_buf_.reset();
    static_tri_materials_buf_cap_ = 0u;
    dyn_submodel_indices_buf_.reset();
    dyn_submodel_indices_buf_cap_ = 0u;
    dyn_submodel_tri_materials_buf_.reset();
    dyn_submodel_tri_materials_buf_cap_ = 0u;

    static_world_indices_cpu_.clear();
    static_tri_materials_cpu_.clear();
    dyn_submodel_indices_cpu_.clear();
    dyn_submodel_tri_materials_cpu_.clear();
    materials_cpu_.clear();
    static_lights_cpu_.clear();
    frame_lights_cpu_.clear();
    static_tri_count_ = 0u;
    dyn_submodel_tri_count_ = 0u;
    static_scene_dirty_ = false;
    scene_stats_ = {};

    command_queue_.reset();
    device_.reset();
    hardware_rt_supported_ = false;
}

ObjCPtr<id<MTLTexture>> MetalRtContext::create_private_texture(
    MTLPixelFormat format,
    u32 width,
    u32 height,
    MTLTextureUsage usage
) const {
    if (!device_) {
        return {};
    }
    const u32 w = std::max<u32>(width, 1u);
    const u32 h = std::max<u32>(height, 1u);
    MTLTextureDescriptor* td =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                                                           width:static_cast<NSUInteger>(w)
                                                          height:static_cast<NSUInteger>(h)
                                                       mipmapped:NO];
    td.usage = usage;
    td.storageMode = MTLStorageModePrivate;
    id<MTLTexture> tex = [device_.get() newTextureWithDescriptor:td];
    return ObjCPtr<id<MTLTexture>>(tex, true);
}

bool MetalRtContext::ensure_shared_buffer(
    ObjCPtr<id<MTLBuffer>>& buf,
    std::size_t& capacity_bytes,
    std::size_t required_bytes
) const {
    if (!device_) return false;
    if (required_bytes == 0u) return true;
    if (buf && capacity_bytes >= required_bytes) return true;
    const std::size_t alloc_bytes = std::max<std::size_t>(
        align_up_256(required_bytes),
        std::max<std::size_t>(capacity_bytes * 2u, 4096u)
    );
    id<MTLBuffer> next = [device_.get() newBufferWithLength:static_cast<NSUInteger>(alloc_bytes)
                                                    options:MTLResourceStorageModeShared];
    if (next == nil) return false;
    buf.reset(next, true);
    capacity_bytes = alloc_bytes;
    return true;
}

bool MetalRtContext::ensure_private_buffer(
    ObjCPtr<id<MTLBuffer>>& buf,
    std::size_t& capacity_bytes,
    std::size_t required_bytes
) const {
    if (!device_) return false;
    if (required_bytes == 0u) return true;
    if (buf && capacity_bytes >= required_bytes) return true;
    const std::size_t alloc_bytes = std::max<std::size_t>(
        align_up_256(required_bytes),
        std::max<std::size_t>(capacity_bytes * 2u, 65536u)
    );
    id<MTLBuffer> next = [device_.get() newBufferWithLength:static_cast<NSUInteger>(alloc_bytes)
                                                    options:MTLResourceStorageModePrivate];
    if (next == nil) return false;
    buf.reset(next, true);
    capacity_bytes = alloc_bytes;
    return true;
}

bool MetalRtContext::ensure_pipelines() {
    if (pipelines_ready_) return true;
    if (!device_ || !hardware_rt_supported_) return false;

    @autoreleasepool {
        NSString* src = [[NSString alloc] initWithBytes:kMetalRtMslSource
                                                 length:kMetalRtMslSourceLength
                                               encoding:NSUTF8StringEncoding];
        MTLCompileOptions* opts = [[MTLCompileOptions alloc] init];
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 120000
        if (@available(macOS 12.0, iOS 15.0, *)) {
            opts.languageVersion = MTLLanguageVersion2_4;
        } else
#endif
        if (@available(macOS 11.0, iOS 14.0, *)) {
            opts.languageVersion = MTLLanguageVersion2_3;
        }

        NSError* err = nil;
        id<MTLLibrary> lib = [device_.get() newLibraryWithSource:src options:opts error:&err];
#if !__has_feature(objc_arc)
        [opts release];
        [src release];
#endif
        if (lib == nil) {
            std::string msg = "Metal RT MSL 2.4 compilation failed";
            if (err != nil && err.localizedDescription != nil) {
                msg += ": ";
                msg += [err.localizedDescription UTF8String];
            }
            core::log_error("RHI/MetalRT", msg);
            return false;
        }
        ObjCPtr<id<MTLLibrary>> library(lib, true);

        auto build_compute_pso = [&](NSString* entry_name) -> ObjCPtr<id<MTLComputePipelineState>> {
            id<MTLFunction> fn = [library.get() newFunctionWithName:entry_name];
            if (fn == nil) {
                core::log_error("RHI/MetalRT", std::string("Missing MSL RT kernel entry point: ") + [entry_name UTF8String]);
                return {};
            }
            ObjCPtr<id<MTLFunction>> fn_guard(fn, true);
            NSError* pso_err = nil;
            id<MTLComputePipelineState> pso = [device_.get() newComputePipelineStateWithFunction:fn_guard.get() error:&pso_err];
            if (pso == nil) {
                std::string msg = std::string("Failed to build compute PSO ") + [entry_name UTF8String];
                if (pso_err != nil && pso_err.localizedDescription != nil) {
                    msg += ": ";
                    msg += [pso_err.localizedDescription UTF8String];
                }
                core::log_error("RHI/MetalRT", msg);
                return {};
            }
            return ObjCPtr<id<MTLComputePipelineState>>(pso, true);
        };

        rt_lighting_pso_     = build_compute_pso(@"rt_lighting_kernel");
        svgf_temporal_pso_   = build_compute_pso(@"rt_svgf_temporal_kernel");
        svgf_atrous_pso_     = build_compute_pso(@"rt_svgf_atrous_kernel");
        composite_debug_pso_ = build_compute_pso(@"rt_composite_debug_kernel");

        if (!rt_lighting_pso_ || !svgf_temporal_pso_ || !svgf_atrous_pso_ || !composite_debug_pso_) {
            rt_lighting_pso_.reset();
            svgf_temporal_pso_.reset();
            svgf_atrous_pso_.reset();
            composite_debug_pso_.reset();
            return false;
        }

        pipelines_ready_ = true;
        core::log_info(
            "RHI/MetalRT",
            std::string("Compiled MSL 2.4 inline ray tracing, SVGF, and HDR composite compute pipelines") +
                (tile_based_gpu_ ? " (Apple Silicon TBDR)." : ".")
        );
        return true;
    }
}

bool MetalRtContext::ensure_ring_buffers() {
    if (!device_) return false;
    if (!dummy_zero_buf_) {
        std::array<u8, 64u> zeros{};
        id<MTLBuffer> zb = [device_.get() newBufferWithBytes:zeros.data()
                                                      length:zeros.size()
                                                     options:MTLResourceStorageModeShared];
        if (zb == nil) return false;
        dummy_zero_buf_.reset(zb, true);
    }

    for (u32 slot = 0u; slot < kRtFramesInFlight; ++slot) {
        if (!uniform_ring_buf_[slot]) {
            id<MTLBuffer> ub = [device_.get() newBufferWithLength:sizeof(RtFrameUniforms)
                                                          options:MTLResourceStorageModeShared];
            if (ub == nil) return false;
            uniform_ring_buf_[slot].reset(ub, true);
        }
        if (!frame_lights_ring_buf_[slot]) {
            const NSUInteger lights_bytes = static_cast<NSUInteger>(kRtMaxFrameLights * sizeof(RtLightData));
            id<MTLBuffer> lb = [device_.get() newBufferWithLength:lights_bytes
                                                          options:MTLResourceStorageModeShared];
            if (lb == nil) return false;
            frame_lights_ring_buf_[slot].reset(lb, true);
        }
    }
    return true;
}

bool MetalRtContext::ensure_targets(Extent2D render_extent, Extent2D display_extent) {
    if (!device_ || !hardware_rt_supported_) return false;

    const u32 rw = std::max<u32>(render_extent.width, 1u);
    const u32 rh = std::max<u32>(render_extent.height, 1u);
    const u32 dw = std::max<u32>(display_extent.width, 1u);
    const u32 dh = std::max<u32>(display_extent.height, 1u);

    if (targets_allocated_ &&
        render_extent_.width == rw && render_extent_.height == rh &&
        display_extent_.width == dw && display_extent_.height == dh) {
        return true;
    }

    @autoreleasepool {
        release_targets();

        const MTLTextureUsage kRtRw = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
        const MTLTextureUsage kRw   = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
        const MTLTextureUsage kDepthRead = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;

        u64 vram_bytes = 0u;
        auto alloc_tex = [&](MTLPixelFormat fmt, u32 w, u32 h, MTLTextureUsage usage) -> ObjCPtr<id<MTLTexture>> {
            auto tex = create_private_texture(fmt, w, h, usage);
            if (tex) {
                vram_bytes += static_cast<u64>(w) * static_cast<u64>(h) * bytes_per_pixel(fmt);
            }
            return tex;
        };

        depth_hw_               = alloc_tex(MTLPixelFormatDepth32Float, rw, rh, kDepthRead);
        viewmodel_depth_hw_     = alloc_tex(MTLPixelFormatDepth32Float, rw, rh, kDepthRead);
        motion_vectors_         = alloc_tex(MTLPixelFormatRG16Float,    rw, rh, kRtRw);
        diffuse_albedo_         = alloc_tex(MTLPixelFormatRGBA16Float,  rw, rh, kRtRw);
        specular_albedo_        = alloc_tex(MTLPixelFormatRGBA16Float,  rw, rh, kRtRw);
        specular_hit_distance_  = alloc_tex(MTLPixelFormatR16Float,     rw, rh, kRw);
        reactive_mask_          = alloc_tex(MTLPixelFormatR8Unorm,      rw, rh, kRtRw);
        transparency_mask_      = alloc_tex(MTLPixelFormatR8Unorm,      rw, rh, kRtRw);
        raw_noisy_diffuse_      = alloc_tex(MTLPixelFormatRGBA16Float,  rw, rh, kRw);
        raw_noisy_specular_     = alloc_tex(MTLPixelFormatRGBA16Float,  rw, rh, kRw);
        scene_color_hdr_        = alloc_tex(MTLPixelFormatRGBA16Float,  rw, rh, kRtRw);
        upscaled_color_hdr_     = alloc_tex(MTLPixelFormatRGBA16Float,  dw, dh, kRw);
        hudless_color_          = alloc_tex(MTLPixelFormatRGBA8Unorm,   dw, dh, kRtRw);

        for (u32 i = 0u; i < 2u; ++i) {
            linear_depth_[i]           = alloc_tex(MTLPixelFormatR32Float,    rw, rh, kRtRw);
            world_normal_roughness_[i] = alloc_tex(MTLPixelFormatRGBA16Float, rw, rh, kRtRw);
            svgf_temporal_diffuse_[i]  = alloc_tex(MTLPixelFormatRGBA16Float, rw, rh, kRw);
            svgf_temporal_specular_[i] = alloc_tex(MTLPixelFormatRGBA16Float, rw, rh, kRw);
            svgf_moments_[i]           = alloc_tex(MTLPixelFormatRGBA16Float, rw, rh, kRw);
            svgf_atrous_diffuse_[i]    = alloc_tex(MTLPixelFormatRGBA16Float, rw, rh, kRw);
            svgf_atrous_specular_[i]   = alloc_tex(MTLPixelFormatRGBA16Float, rw, rh, kRw);
        }

        const bool all_ok =
            depth_hw_ && viewmodel_depth_hw_ && motion_vectors_ && diffuse_albedo_ &&
            specular_albedo_ && specular_hit_distance_ && reactive_mask_ && transparency_mask_ &&
            raw_noisy_diffuse_ && raw_noisy_specular_ && scene_color_hdr_ &&
            upscaled_color_hdr_ && hudless_color_ &&
            linear_depth_[0] && linear_depth_[1] &&
            world_normal_roughness_[0] && world_normal_roughness_[1] &&
            svgf_temporal_diffuse_[0] && svgf_temporal_diffuse_[1] &&
            svgf_temporal_specular_[0] && svgf_temporal_specular_[1] &&
            svgf_moments_[0] && svgf_moments_[1] &&
            svgf_atrous_diffuse_[0] && svgf_atrous_diffuse_[1] &&
            svgf_atrous_specular_[0] && svgf_atrous_specular_[1];

        if (!all_ok) {
            release_targets();
            core::log_error("RHI/MetalRT", "Failed to allocate one or more Metal RT guide/SVGF/HDR textures.");
            return false;
        }

        render_extent_ = {rw, rh};
        display_extent_ = {dw, dh};
        estimated_target_vram_bytes_ = vram_bytes;
        targets_allocated_ = true;
        temporal_reset_pending_ = true;
        return true;
    }
}

bool MetalRtContext::upload_world_scene(
    const RtWorldSceneUpload& scene,
    id<MTLBuffer> world_vb,
    std::size_t world_vertex_count
) {
    static_world_indices_cpu_.assign(scene.static_world_indices.begin(), scene.static_world_indices.end());
    dyn_submodel_indices_cpu_.assign(scene.dynamic_submodel_indices.begin(), scene.dynamic_submodel_indices.end());
    materials_cpu_.assign(scene.materials.begin(), scene.materials.end());
    static_lights_cpu_.assign(scene.static_lights.begin(), scene.static_lights.end());

    sky_ambient_linear_ = scene.sky_ambient_linear;
    sun_direction_yup_ = scene.sun_direction_yup;
    sun_color_linear_ = scene.sun_color_linear;
    has_sun_light_ = scene.has_sun_light;

    static_tri_count_ = static_cast<u32>(static_world_indices_cpu_.size() / 3u);
    dyn_submodel_tri_count_ = static_cast<u32>(dyn_submodel_indices_cpu_.size() / 3u);

    // Build per-triangle material index tables from static batches and dynamic submodel spans.
    static_tri_materials_cpu_.assign(static_tri_count_, 0u);
    for (const auto& batch : scene.static_world_batches) {
        const u32 first_tri = batch.first_index / 3u;
        const u32 tri_cnt = batch.index_count / 3u;
        const u32 end_tri = std::min(first_tri + tri_cnt, static_tri_count_);
        for (u32 t = first_tri; t < end_tri; ++t) {
            static_tri_materials_cpu_[t] = batch.texture_index;
        }
    }

    dyn_submodel_tri_materials_cpu_.assign(dyn_submodel_tri_count_, 0u);
    for (const auto& span : scene.dynamic_submodels) {
        const u32 first_tri = span.first_index / 3u;
        const u32 tri_cnt = span.index_count / 3u;
        const u32 end_tri = std::min(first_tri + tri_cnt, dyn_submodel_tri_count_);
        for (u32 t = first_tri; t < end_tri; ++t) {
            dyn_submodel_tri_materials_cpu_[t] = span.texture_index;
        }
    }

    // Update telemetry stats.
    u32 emissive_count = 0u;
    for (const auto& m : materials_cpu_) {
        if ((m.surface_flags & kRtMatFlagEmissive) != 0u && m.emissive_strength > 0.0f) {
            ++emissive_count;
        }
    }
    scene_stats_.static_world_triangles = static_tri_count_;
    scene_stats_.static_world_batches = static_cast<u32>(scene.static_world_batches.size());
    scene_stats_.dynamic_submodel_count = static_cast<u32>(scene.dynamic_submodels.size());
    scene_stats_.dynamic_submodel_triangles = dyn_submodel_tri_count_;
    scene_stats_.material_count = static_cast<u32>(materials_cpu_.size());
    scene_stats_.emissive_material_count = emissive_count;
    scene_stats_.static_light_count = static_cast<u32>(static_lights_cpu_.size());
    scene_stats_.has_sun_light = has_sun_light_;

    static_scene_dirty_ = true;
    temporal_reset_pending_ = true;
    for (u32 i = 0u; i < kRtFramesInFlight; ++i) {
        dyn_submodel_blas_built_[i] = false;
    }

    // Only build GPU buffers & compacted static BLAS immediately if RT is already active;
    // otherwise defer until the first RT frame so r_rt_mode == 0 consumes zero VRAM.
    if (targets_allocated_ && hardware_rt_supported_ && world_vb != nil && world_vertex_count > 0u) {
        return sync_static_scene_and_blas(world_vb, static_cast<u32>(world_vertex_count));
    }
    return true;
}

void MetalRtContext::update_frame_motion(const RtFrameMotionData& motion) {
    frame_lights_cpu_.assign(motion.frame_lights.begin(), motion.frame_lights.end());
    scene_stats_.frame_light_count = static_cast<u32>(frame_lights_cpu_.size());
    scene_stats_.world_motion_slice_count = static_cast<u32>(motion.world_motion_slices.size());
    u32 moved_verts = 0u;
    for (const auto& s : motion.world_motion_slices) {
        moved_verts += s.vertex_count;
    }
    scene_stats_.world_motion_vertex_count = moved_verts;
    scene_stats_.dynamic_entity_motion_vertex_count = static_cast<u32>(motion.prev_dynamic_entity_positions.size());
    scene_stats_.viewmodel_isolated = motion.viewmodel_isolation.isolate_from_world_tlas;
    if (motion.camera_discontinuity_reset) {
        request_temporal_reset();
    }
}

void MetalRtContext::request_temporal_reset() noexcept {
    temporal_reset_pending_ = true;
    ++scene_stats_.temporal_reset_count;
}

bool MetalRtContext::sync_static_scene_and_blas(id<MTLBuffer> world_vb, u32 world_vertex_count) {
    if (!static_scene_dirty_) {
        return true;
    }
    if (!device_ || !hardware_rt_supported_ || !ensure_ring_buffers()) {
        return false;
    }

    if (!materials_cpu_.empty()) {
        const std::size_t bytes = materials_cpu_.size() * sizeof(RtMaterialData);
        if (!ensure_shared_buffer(materials_buf_, materials_buf_cap_, bytes)) return false;
        std::memcpy([materials_buf_.get() contents], materials_cpu_.data(), bytes);
    }
    if (!static_world_indices_cpu_.empty()) {
        const std::size_t bytes = static_world_indices_cpu_.size() * sizeof(u32);
        if (!ensure_shared_buffer(static_indices_buf_, static_indices_buf_cap_, bytes)) return false;
        std::memcpy([static_indices_buf_.get() contents], static_world_indices_cpu_.data(), bytes);
    }
    if (!static_tri_materials_cpu_.empty()) {
        const std::size_t bytes = static_tri_materials_cpu_.size() * sizeof(u32);
        if (!ensure_shared_buffer(static_tri_materials_buf_, static_tri_materials_buf_cap_, bytes)) return false;
        std::memcpy([static_tri_materials_buf_.get() contents], static_tri_materials_cpu_.data(), bytes);
    }
    if (!dyn_submodel_indices_cpu_.empty()) {
        const std::size_t bytes = dyn_submodel_indices_cpu_.size() * sizeof(u32);
        if (!ensure_shared_buffer(dyn_submodel_indices_buf_, dyn_submodel_indices_buf_cap_, bytes)) return false;
        std::memcpy([dyn_submodel_indices_buf_.get() contents], dyn_submodel_indices_cpu_.data(), bytes);
    }
    if (!dyn_submodel_tri_materials_cpu_.empty()) {
        const std::size_t bytes = dyn_submodel_tri_materials_cpu_.size() * sizeof(u32);
        if (!ensure_shared_buffer(dyn_submodel_tri_materials_buf_, dyn_submodel_tri_materials_buf_cap_, bytes)) return false;
        std::memcpy([dyn_submodel_tri_materials_buf_.get() contents], dyn_submodel_tri_materials_cpu_.data(), bytes);
    }

    if (!build_and_compact_static_world_blas(world_vb, world_vertex_count)) {
        return false;
    }

    static_scene_dirty_ = false;
    return true;
}

bool MetalRtContext::build_and_compact_static_world_blas(id<MTLBuffer> world_vb, u32 world_vertex_count) {
    static_world_blas_.reset();
    compacted_static_blas_bytes_ = 0u;

    if (static_tri_count_ == 0u || world_vb == nil || world_vertex_count == 0u || !static_indices_buf_) {
        return true;
    }

#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 110000
    if (@available(macOS 11.0, iOS 14.0, *)) {
        @autoreleasepool {
            MTLAccelerationStructureTriangleGeometryDescriptor* geom =
                [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
            geom.vertexBuffer = world_vb;
            geom.vertexBufferOffset = 0u;
            geom.vertexStride = sizeof(WorldVertexData);
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 130000
            if (@available(macOS 13.0, iOS 16.0, *)) {
                geom.vertexFormat = MTLAttributeFormatFloat3;
            }
#endif
            geom.indexBuffer = static_indices_buf_.get();
            geom.indexBufferOffset = 0u;
            geom.indexType = MTLIndexTypeUInt32;
            geom.triangleCount = static_cast<NSUInteger>(static_tri_count_);
            geom.opaque = YES;

            MTLPrimitiveAccelerationStructureDescriptor* desc =
                [MTLPrimitiveAccelerationStructureDescriptor descriptor];
            desc.geometryDescriptors = @[ geom ];

            // Default (UsageNone) builds high-quality BVH for static world; opt into
            // PreferFastIntersection on macOS 26+ SDKs when available. Metal always permits
            // compaction via writeCompactedAccelerationStructureSize + copyAndCompact.
            MTLAccelerationStructureUsage static_usage = MTLAccelerationStructureUsageNone;
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
            if (@available(macOS 26.0, iOS 26.0, *)) {
                static_usage = MTLAccelerationStructureUsagePreferFastIntersection;
            }
#endif
            desc.usage = static_usage;

            const MTLAccelerationStructureSizes sizes = [device_.get() accelerationStructureSizesWithDescriptor:desc];
            id<MTLAccelerationStructure> uncompacted =
                [device_.get() newAccelerationStructureWithSize:sizes.accelerationStructureSize];
            if (uncompacted == nil) {
                core::log_error("RHI/MetalRT", "Failed to allocate static world BLAS.");
                return false;
            }
            ObjCPtr<id<MTLResource>> uncompacted_guard(uncompacted, true);

            const NSUInteger scratch_len = std::max<NSUInteger>(sizes.buildScratchBufferSize, 256u);
            id<MTLBuffer> scratch = [device_.get() newBufferWithLength:scratch_len
                                                               options:MTLResourceStorageModePrivate];
            id<MTLBuffer> compacted_size_buf = [device_.get() newBufferWithLength:sizeof(u64)
                                                                          options:MTLResourceStorageModeShared];
            if (scratch == nil || compacted_size_buf == nil) {
                return false;
            }
            ObjCPtr<id<MTLBuffer>> scratch_guard(scratch, true);
            ObjCPtr<id<MTLBuffer>> size_buf_guard(compacted_size_buf, true);
            std::memset([compacted_size_buf contents], 0, sizeof(u64));

            // Step 1: Build static world BLAS & query compacted size on GPU.
            id<MTLCommandBuffer> cb1 = [command_queue_.get() commandBuffer];
            if (cb1 == nil) return false;
            id<MTLAccelerationStructureCommandEncoder> enc1 = [cb1 accelerationStructureCommandEncoder];
            if (enc1 == nil) return false;
            [enc1 buildAccelerationStructure:uncompacted
                                  descriptor:desc
                               scratchBuffer:scratch_guard.get()
                         scratchBufferOffset:0u];
            [enc1 writeCompactedAccelerationStructureSize:uncompacted
                                                 toBuffer:size_buf_guard.get()
                                                   offset:0u];
            [enc1 endEncoding];
            [cb1 commit];
            [cb1 waitUntilCompleted];

            const u32 compacted_bytes = *static_cast<const u32*>([size_buf_guard.get() contents]);
            if (compacted_bytes > 0u && compacted_bytes < static_cast<u64>(sizes.accelerationStructureSize)) {
                // Step 2: Copy & compact static world BLAS into tight allocation.
                id<MTLAccelerationStructure> compacted =
                    [device_.get() newAccelerationStructureWithSize:static_cast<NSUInteger>(compacted_bytes)];
                if (compacted != nil) {
                    ObjCPtr<id<MTLResource>> compacted_guard(compacted, true);
                    id<MTLCommandBuffer> cb2 = [command_queue_.get() commandBuffer];
                    if (cb2 != nil) {
                        id<MTLAccelerationStructureCommandEncoder> enc2 = [cb2 accelerationStructureCommandEncoder];
                        if (enc2 != nil) {
                            [enc2 copyAndCompactAccelerationStructure:uncompacted
                                              toAccelerationStructure:compacted];
                            [enc2 endEncoding];
                            [cb2 commit];
                            [cb2 waitUntilCompleted];
                            static_world_blas_ = std::move(compacted_guard);
                            compacted_static_blas_bytes_ = compacted_bytes;
                            return true;
                        }
                    }
                }
            }

            static_world_blas_ = std::move(uncompacted_guard);
            compacted_static_blas_bytes_ = static_cast<u64>(sizes.accelerationStructureSize);
            return true;
        }
    }
#endif
    return false;
}

bool MetalRtContext::encode_dynamic_blas_and_tlas(
    id<MTLCommandBuffer> cmd_buf,
    u32 slot,
    id<MTLBuffer> world_vb,
    u32 world_vertex_count,
    id<MTLBuffer> dyn_ent_vb,
    u32 dyn_ent_vertex_count,
    u32& out_instance_count
) {
    out_instance_count = 0u;
    if (cmd_buf == nil || !device_ || !hardware_rt_supported_) {
        return false;
    }

#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 110000
    if (@available(macOS 11.0, iOS 14.0, *)) {
        const bool has_dyn_sub =
            (dyn_submodel_tri_count_ > 0u) && (world_vb != nil) && (world_vertex_count > 0u) &&
            static_cast<bool>(dyn_submodel_indices_buf_);
        const u32 dyn_ent_tris = (dyn_ent_vb != nil) ? (dyn_ent_vertex_count / 3u) : 0u;
        const bool has_dyn_ent = (dyn_ent_tris > 0u);

        // 1. Prepare refit-capable dynamic brush submodel BLAS descriptor.
        MTLPrimitiveAccelerationStructureDescriptor* dyn_sub_desc = nil;
        MTLAccelerationStructureSizes dyn_sub_sizes{};
        bool refit_dyn_sub = false;
        if (has_dyn_sub) {
            MTLAccelerationStructureTriangleGeometryDescriptor* geom =
                [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
            geom.vertexBuffer = world_vb;
            geom.vertexBufferOffset = 0u;
            geom.vertexStride = sizeof(WorldVertexData);
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 130000
            if (@available(macOS 13.0, iOS 16.0, *)) {
                geom.vertexFormat = MTLAttributeFormatFloat3;
            }
#endif
            geom.indexBuffer = dyn_submodel_indices_buf_.get();
            geom.indexBufferOffset = 0u;
            geom.indexType = MTLIndexTypeUInt32;
            geom.triangleCount = static_cast<NSUInteger>(dyn_submodel_tri_count_);
            geom.opaque = YES;

            dyn_sub_desc = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
            dyn_sub_desc.geometryDescriptors = @[ geom ];
            dyn_sub_desc.usage = MTLAccelerationStructureUsageRefit | MTLAccelerationStructureUsagePreferFastBuild;
            dyn_sub_sizes = [device_.get() accelerationStructureSizesWithDescriptor:dyn_sub_desc];

            refit_dyn_sub = dyn_submodel_blas_[slot] &&
                dyn_submodel_blas_built_[slot] &&
                (dyn_submodel_blas_tri_count_[slot] == dyn_submodel_tri_count_);
            if (!refit_dyn_sub) {
                id<MTLAccelerationStructure> blas =
                    [device_.get() newAccelerationStructureWithSize:dyn_sub_sizes.accelerationStructureSize];
                if (blas == nil) return false;
                dyn_submodel_blas_[slot].reset(blas, true);
                dyn_submodel_blas_tri_count_[slot] = dyn_submodel_tri_count_;
                dyn_submodel_blas_built_[slot] = false;
            }
        }

        // 2. Prepare refit-capable dynamic entity BLAS descriptor (excludes viewmodel).
        MTLPrimitiveAccelerationStructureDescriptor* dyn_ent_desc = nil;
        MTLAccelerationStructureSizes dyn_ent_sizes{};
        bool refit_dyn_ent = false;
        if (has_dyn_ent) {
            MTLAccelerationStructureTriangleGeometryDescriptor* geom =
                [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
            geom.vertexBuffer = dyn_ent_vb;
            geom.vertexBufferOffset = 0u;
            geom.vertexStride = sizeof(WorldVertexData);
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 130000
            if (@available(macOS 13.0, iOS 16.0, *)) {
                geom.vertexFormat = MTLAttributeFormatFloat3;
            }
#endif
            geom.triangleCount = static_cast<NSUInteger>(dyn_ent_tris);
            geom.opaque = YES;

            dyn_ent_desc = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
            dyn_ent_desc.geometryDescriptors = @[ geom ];
            dyn_ent_desc.usage = MTLAccelerationStructureUsageRefit | MTLAccelerationStructureUsagePreferFastBuild;
            dyn_ent_sizes = [device_.get() accelerationStructureSizesWithDescriptor:dyn_ent_desc];

            refit_dyn_ent = dyn_entity_blas_[slot] &&
                dyn_entity_blas_built_[slot] &&
                (dyn_entity_blas_tri_count_[slot] == dyn_ent_tris);
            if (!refit_dyn_ent) {
                id<MTLAccelerationStructure> blas =
                    [device_.get() newAccelerationStructureWithSize:dyn_ent_sizes.accelerationStructureSize];
                if (blas == nil) return false;
                dyn_entity_blas_[slot].reset(blas, true);
                dyn_entity_blas_tri_count_[slot] = dyn_ent_tris;
                dyn_entity_blas_built_[slot] = false;
            }
        }

        // 3. Assemble active TLAS instance descriptors in 3-frame ring.
        NSMutableArray<id<MTLAccelerationStructure>>* blas_list = [NSMutableArray arrayWithCapacity:3u];
        if (static_world_blas_) {
            [blas_list addObject:(id<MTLAccelerationStructure>)static_world_blas_.get()];
        }
        if (has_dyn_sub && dyn_submodel_blas_[slot]) {
            [blas_list addObject:(id<MTLAccelerationStructure>)dyn_submodel_blas_[slot].get()];
        }
        if (has_dyn_ent && dyn_entity_blas_[slot]) {
            [blas_list addObject:(id<MTLAccelerationStructure>)dyn_entity_blas_[slot].get()];
        }

        const u32 inst_count = static_cast<u32>(blas_list.count);
        if (inst_count == 0u) {
            return false;
        }

        const std::size_t inst_bytes = static_cast<std::size_t>(inst_count) * sizeof(MTLAccelerationStructureInstanceDescriptor);
        if (!ensure_shared_buffer(tlas_instance_buf_[slot], tlas_instance_cap_[slot], inst_bytes)) {
            return false;
        }

        auto* descs = static_cast<MTLAccelerationStructureInstanceDescriptor*>([tlas_instance_buf_[slot].get() contents]);
        for (u32 i = 0u; i < inst_count; ++i) {
            MTLAccelerationStructureInstanceDescriptor& d = descs[i];
            d.transformationMatrix.columns[0] = MTLPackedFloat3Make(1.0f, 0.0f, 0.0f);
            d.transformationMatrix.columns[1] = MTLPackedFloat3Make(0.0f, 1.0f, 0.0f);
            d.transformationMatrix.columns[2] = MTLPackedFloat3Make(0.0f, 0.0f, 1.0f);
            d.transformationMatrix.columns[3] = MTLPackedFloat3Make(0.0f, 0.0f, 0.0f);
            d.options = MTLAccelerationStructureInstanceOptionOpaque;
            d.mask = 0xFFu;
            d.intersectionFunctionTableOffset = 0u;
            d.accelerationStructureIndex = i;
        }

        MTLInstanceAccelerationStructureDescriptor* tlas_desc =
            [MTLInstanceAccelerationStructureDescriptor descriptor];
        tlas_desc.instancedAccelerationStructures = blas_list;
        tlas_desc.instanceCount = static_cast<NSUInteger>(inst_count);
        tlas_desc.instanceDescriptorBuffer = tlas_instance_buf_[slot].get();
        tlas_desc.instanceDescriptorBufferOffset = 0u;
        tlas_desc.instanceDescriptorStride = sizeof(MTLAccelerationStructureInstanceDescriptor);
        tlas_desc.usage = MTLAccelerationStructureUsagePreferFastBuild;

        const MTLAccelerationStructureSizes tlas_sizes = [device_.get() accelerationStructureSizesWithDescriptor:tlas_desc];
        if (!tlas_[slot] || tlas_size_bytes_[slot] < static_cast<std::size_t>(tlas_sizes.accelerationStructureSize)) {
            id<MTLAccelerationStructure> next_tlas =
                [device_.get() newAccelerationStructureWithSize:tlas_sizes.accelerationStructureSize];
            if (next_tlas == nil) return false;
            tlas_[slot].reset(next_tlas, true);
            tlas_size_bytes_[slot] = static_cast<std::size_t>(tlas_sizes.accelerationStructureSize);
        }

        // 4. Size & partition per-frame private scratch ring with 256-byte alignment.
        const std::size_t sub_scratch_sz = has_dyn_sub
            ? align_up_256(static_cast<std::size_t>(refit_dyn_sub ? dyn_sub_sizes.refitScratchBufferSize : dyn_sub_sizes.buildScratchBufferSize))
            : 0u;
        const std::size_t ent_scratch_sz = has_dyn_ent
            ? align_up_256(static_cast<std::size_t>(refit_dyn_ent ? dyn_ent_sizes.refitScratchBufferSize : dyn_ent_sizes.buildScratchBufferSize))
            : 0u;
        const std::size_t tlas_scratch_sz = align_up_256(static_cast<std::size_t>(tlas_sizes.buildScratchBufferSize));
        const std::size_t total_scratch = std::max<std::size_t>(sub_scratch_sz + ent_scratch_sz + tlas_scratch_sz, 256u);

        if (!ensure_private_buffer(scratch_ring_buf_[slot], scratch_ring_cap_[slot], total_scratch)) {
            return false;
        }

        id<MTLAccelerationStructureCommandEncoder> as_enc = [cmd_buf accelerationStructureCommandEncoder];
        if (as_enc == nil) return false;

        std::size_t scratch_off = 0u;
        if (has_dyn_sub && dyn_submodel_blas_[slot]) {
            id<MTLAccelerationStructure> sub_as = (id<MTLAccelerationStructure>)dyn_submodel_blas_[slot].get();
            if (refit_dyn_sub) {
                [as_enc refitAccelerationStructure:sub_as
                                        descriptor:dyn_sub_desc
                                       destination:sub_as
                                     scratchBuffer:scratch_ring_buf_[slot].get()
                               scratchBufferOffset:static_cast<NSUInteger>(scratch_off)];
            } else {
                [as_enc buildAccelerationStructure:sub_as
                                        descriptor:dyn_sub_desc
                                     scratchBuffer:scratch_ring_buf_[slot].get()
                               scratchBufferOffset:static_cast<NSUInteger>(scratch_off)];
                dyn_submodel_blas_built_[slot] = true;
            }
            scratch_off += sub_scratch_sz;
        }

        if (has_dyn_ent && dyn_entity_blas_[slot]) {
            id<MTLAccelerationStructure> ent_as = (id<MTLAccelerationStructure>)dyn_entity_blas_[slot].get();
            if (refit_dyn_ent) {
                [as_enc refitAccelerationStructure:ent_as
                                        descriptor:dyn_ent_desc
                                       destination:ent_as
                                     scratchBuffer:scratch_ring_buf_[slot].get()
                               scratchBufferOffset:static_cast<NSUInteger>(scratch_off)];
            } else {
                [as_enc buildAccelerationStructure:ent_as
                                        descriptor:dyn_ent_desc
                                     scratchBuffer:scratch_ring_buf_[slot].get()
                               scratchBufferOffset:static_cast<NSUInteger>(scratch_off)];
                dyn_entity_blas_built_[slot] = true;
            }
            scratch_off += ent_scratch_sz;
        }

        [as_enc buildAccelerationStructure:(id<MTLAccelerationStructure>)tlas_[slot].get()
                                descriptor:tlas_desc
                             scratchBuffer:scratch_ring_buf_[slot].get()
                       scratchBufferOffset:static_cast<NSUInteger>(scratch_off)];
        [as_enc endEncoding];

        out_instance_count = inst_count;
        return true;
    }
#endif
    return false;
}

u32 MetalRtContext::upload_frame_lights(u32 slot) {
    if (!frame_lights_ring_buf_[slot]) return 0u;
    auto* dst = static_cast<RtLightData*>([frame_lights_ring_buf_[slot].get() contents]);
    if (dst == nullptr) return 0u;

    u32 count = 0u;
    // Dynamic / per-frame lights (dlights, muzzle flashes, flashlight) go first so they are never truncated.
    for (const auto& lt : frame_lights_cpu_) {
        if (count >= kRtMaxFrameLights) break;
        dst[count++] = lt;
    }
    for (const auto& lt : static_lights_cpu_) {
        if (count >= kRtMaxFrameLights) break;
        dst[count++] = lt;
    }
    return count;
}

bool MetalRtContext::encode_rt_frame(const MetalRtDispatchInputs& inputs) {
    if (inputs.config.mode == RayTracingMode::Off) {
        if (targets_allocated_) {
            release_targets();
        }
        for (u32 i = 0u; i < kRtFramesInFlight; ++i) {
            dyn_submodel_blas_[i].reset();
            dyn_submodel_blas_tri_count_[i] = 0u;
            dyn_submodel_blas_built_[i] = false;
            dyn_entity_blas_[i].reset();
            dyn_entity_blas_tri_count_[i] = 0u;
            dyn_entity_blas_built_[i] = false;
            tlas_[i].reset();
            tlas_size_bytes_[i] = 0u;
            scratch_ring_buf_[i].reset();
            scratch_ring_cap_[i] = 0u;
        }
        return false;
    }
    if (!hardware_rt_supported_ || inputs.command_buffer == nil || inputs.world_vb == nil) {
        return false;
    }

    const u32 slot = inputs.frame_slot % kRtFramesInFlight;
    if (!ensure_pipelines() || !ensure_ring_buffers()) {
        return false;
    }
    if (!ensure_targets(inputs.render_extent, inputs.display_extent)) {
        return false;
    }
    if (!sync_static_scene_and_blas(inputs.world_vb, inputs.world_vertex_count)) {
        return false;
    }

    u32 instance_count = 0u;
    if (!encode_dynamic_blas_and_tlas(
            inputs.command_buffer,
            slot,
            inputs.world_vb,
            inputs.world_vertex_count,
            inputs.dyn_ent_vb,
            inputs.dyn_ent_vertex_count,
            instance_count
        ) || instance_count == 0u || !tlas_[slot]) {
        return false;
    }

#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 110000
    if (@available(macOS 11.0, iOS 14.0, *)) {
        const u32 light_count = upload_frame_lights(slot);
        const RtDenoiserBackend active_denoiser = resolve_effective_rt_denoiser(inputs.config, inputs.caps);
        const bool run_svgf = (active_denoiser == RtDenoiserBackend::Svgf);
        const u32 cur_hist = history_idx_;
        const u32 prev_hist = 1u - cur_hist;

        u32 rt_flags = static_cast<u32>(inputs.config.mode) & 3u;
        if (inputs.config.shadows)     rt_flags |= kRtFlagShadowsBit;
        if (inputs.config.reflections) rt_flags |= kRtFlagReflectionsBit;
        if (inputs.config.ao)          rt_flags |= kRtFlagAoBit;
        if (inputs.config.gi)          rt_flags |= kRtFlagGiBit;
        if (inputs.config.emissive)    rt_flags |= kRtFlagEmissiveBit;
        if (temporal_reset_pending_)   rt_flags |= kRtFlagResetHistoryBit;
        if (run_svgf)                  rt_flags |= kRtFlagSvgfActiveBit;

        RtFrameUniforms u{};
        std::memcpy(u.inv_view_proj, inputs.inv_view_proj.m.data(), sizeof(u.inv_view_proj));
        std::memcpy(u.view_proj, inputs.view_proj.m.data(), sizeof(u.view_proj));
        std::memcpy(u.prev_view_proj, inputs.prev_view_proj.m.data(), sizeof(u.prev_view_proj));

        u.camera_pos_near[0] = inputs.frame_input.camera_position.x;
        u.camera_pos_near[1] = inputs.frame_input.camera_position.y;
        u.camera_pos_near[2] = inputs.frame_input.camera_position.z;
        u.camera_pos_near[3] = std::max(inputs.camera_near, 0.1f);

        u.camera_fwd_far[0] = inputs.camera_forward.x;
        u.camera_fwd_far[1] = inputs.camera_forward.y;
        u.camera_fwd_far[2] = inputs.camera_forward.z;
        u.camera_fwd_far[3] = std::max(inputs.camera_far, 64.0f);

        u.sky_ambient_pre_exp[0] = sky_ambient_linear_.x;
        u.sky_ambient_pre_exp[1] = sky_ambient_linear_.y;
        u.sky_ambient_pre_exp[2] = sky_ambient_linear_.z;
        u.sky_ambient_pre_exp[3] = std::clamp(inputs.config.pre_exposure, 1e-4f, 65536.0f);

        u.sun_dir_enabled[0] = sun_direction_yup_.x;
        u.sun_dir_enabled[1] = sun_direction_yup_.y;
        u.sun_dir_enabled[2] = sun_direction_yup_.z;
        u.sun_dir_enabled[3] = has_sun_light_ ? 1.0f : 0.0f;

        u.sun_color_ao_radius[0] = sun_color_linear_.x;
        u.sun_color_ao_radius[1] = sun_color_linear_.y;
        u.sun_color_ao_radius[2] = sun_color_linear_.z;
        u.sun_color_ao_radius[3] = 56.0f;

        std::memcpy(u.lightstyles, inputs.frame_input.lightstyles.data(), sizeof(u.lightstyles));

        u.dims_frame[0] = render_extent_.width;
        u.dims_frame[1] = render_extent_.height;
        u.dims_frame[2] = display_extent_.width;
        u.dims_frame[3] = display_extent_.height;

        u.counts_flags[0] = frame_index_;
        u.counts_flags[1] = light_count;
        u.counts_flags[2] = static_cast<u32>(materials_cpu_.size());
        u.counts_flags[3] = rt_flags;

        u.scene_counts[0] = static_tri_count_;
        u.scene_counts[1] = dyn_submodel_tri_count_;
        u.scene_counts[2] = inputs.dyn_ent_vertex_count / 3u;
        u.scene_counts[3] = static_cast<u32>(inputs.config.debug_view);

        u.tonemap_params[0] = 1.0f;
        u.tonemap_params[1] = 2.5f / std::clamp(inputs.frame_input.gamma, 1.8f, 3.2f);
        u.tonemap_params[2] = std::clamp(inputs.frame_input.brightness, 0.0f, 2.0f) * 0.12f;
        u.tonemap_params[3] = 0.65f;

        u.svgf_params[0] = 0.08f; // alpha_color
        u.svgf_params[1] = 0.20f; // alpha_moments
        u.svgf_params[2] = 128.0f;
        u.svgf_params[3] = 1.0f;

        std::memcpy([uniform_ring_buf_[slot].get() contents], &u, sizeof(u));

        id<MTLComputeCommandEncoder> comp = [inputs.command_buffer computeCommandEncoder];
        if (comp == nil) return false;

        const MTLSize tg_8x8 = MTLSizeMake(8u, 8u, 1u);
        const MTLSize render_groups = grid_groups_8x8(render_extent_.width, render_extent_.height);
        const MTLSize display_groups = grid_groups_8x8(display_extent_.width, display_extent_.height);

        // =========================================================================
        // Pass 1: Inline Hardware Ray Tracing Lighting (rt_lighting_kernel)
        // =========================================================================
        [comp setComputePipelineState:rt_lighting_pso_.get()];
        [comp setBuffer:uniform_ring_buf_[slot].get() offset:0u atIndex:0u];
        [comp setBuffer:frame_lights_ring_buf_[slot].get() offset:0u atIndex:1u];
        [comp setBuffer:(materials_buf_ ? materials_buf_.get() : dummy_zero_buf_.get()) offset:0u atIndex:2u];
        [comp setAccelerationStructure:(id<MTLAccelerationStructure>)tlas_[slot].get() atBufferIndex:3u];
        [comp setBuffer:inputs.world_vb offset:0u atIndex:4u];
        [comp setBuffer:(static_indices_buf_ ? static_indices_buf_.get() : dummy_zero_buf_.get()) offset:0u atIndex:5u];
        [comp setBuffer:(static_tri_materials_buf_ ? static_tri_materials_buf_.get() : dummy_zero_buf_.get()) offset:0u atIndex:6u];
        [comp setBuffer:(dyn_submodel_indices_buf_ ? dyn_submodel_indices_buf_.get() : dummy_zero_buf_.get()) offset:0u atIndex:7u];
        [comp setBuffer:(dyn_submodel_tri_materials_buf_ ? dyn_submodel_tri_materials_buf_.get() : dummy_zero_buf_.get()) offset:0u atIndex:8u];

        // Metal requires explicit useResource: for every BLAS referenced by the TLAS.
        if (static_world_blas_) {
            [comp useResource:static_world_blas_.get() usage:MTLResourceUsageRead];
        }
        if (dyn_submodel_blas_[slot]) {
            [comp useResource:dyn_submodel_blas_[slot].get() usage:MTLResourceUsageRead];
        }
        if (dyn_entity_blas_[slot]) {
            [comp useResource:dyn_entity_blas_[slot].get() usage:MTLResourceUsageRead];
        }

        id<MTLTexture> raster_in = (inputs.raster_scene_input != nil)
            ? inputs.raster_scene_input
            : scene_color_hdr_.get();

        [comp setTexture:depth_hw_.get()                        atIndex:0u];
        [comp setTexture:linear_depth_[cur_hist].get()          atIndex:1u];
        [comp setTexture:world_normal_roughness_[cur_hist].get() atIndex:2u];
        [comp setTexture:diffuse_albedo_.get()                  atIndex:3u];
        [comp setTexture:specular_albedo_.get()                 atIndex:4u];
        [comp setTexture:raster_in                              atIndex:5u];
        [comp setTexture:raw_noisy_diffuse_.get()               atIndex:6u];
        [comp setTexture:raw_noisy_specular_.get()              atIndex:7u];
        [comp setTexture:specular_hit_distance_.get()           atIndex:8u];
        [comp dispatchThreadgroups:render_groups threadsPerThreadgroup:tg_8x8];

        [comp memoryBarrierWithScope:MTLBarrierScopeTextures];

        // =========================================================================
        // Pass 2 & 3: Built-in SVGF Denoiser (strictly skipped when Off / AI denoiser)
        // =========================================================================
        id<MTLTexture> denoised_diff_tex = raw_noisy_diffuse_.get();
        id<MTLTexture> denoised_spec_tex = raw_noisy_specular_.get();

        if (run_svgf) {
            RtPassPushConstants pc{};
            pc.history_clamp_k = 1.5f;

            [comp setComputePipelineState:svgf_temporal_pso_.get()];
            [comp setBuffer:uniform_ring_buf_[slot].get() offset:0u atIndex:0u];
            [comp setBytes:&pc length:sizeof(pc) atIndex:1u];
            [comp setTexture:raw_noisy_diffuse_.get()                atIndex:0u];
            [comp setTexture:raw_noisy_specular_.get()               atIndex:1u];
            [comp setTexture:motion_vectors_.get()                   atIndex:2u];
            [comp setTexture:linear_depth_[cur_hist].get()           atIndex:3u];
            [comp setTexture:world_normal_roughness_[cur_hist].get() atIndex:4u];
            [comp setTexture:reactive_mask_.get()                    atIndex:5u];
            [comp setTexture:svgf_temporal_diffuse_[prev_hist].get() atIndex:6u];
            [comp setTexture:svgf_temporal_specular_[prev_hist].get() atIndex:7u];
            [comp setTexture:svgf_moments_[prev_hist].get()          atIndex:8u];
            [comp setTexture:linear_depth_[prev_hist].get()          atIndex:9u];
            [comp setTexture:world_normal_roughness_[prev_hist].get() atIndex:10u];
            [comp setTexture:svgf_temporal_diffuse_[cur_hist].get()  atIndex:11u];
            [comp setTexture:svgf_temporal_specular_[cur_hist].get() atIndex:12u];
            [comp setTexture:svgf_moments_[cur_hist].get()           atIndex:13u];
            [comp dispatchThreadgroups:render_groups threadsPerThreadgroup:tg_8x8];

            [comp memoryBarrierWithScope:MTLBarrierScopeTextures];

            const u32 iters = std::clamp(inputs.atrous_iterations, 1u, 5u);
            [comp setComputePipelineState:svgf_atrous_pso_.get()];
            [comp setBuffer:uniform_ring_buf_[slot].get() offset:0u atIndex:0u];
            [comp setTexture:linear_depth_[cur_hist].get()           atIndex:2u];
            [comp setTexture:world_normal_roughness_[cur_hist].get() atIndex:3u];

            id<MTLTexture> src_diff = svgf_temporal_diffuse_[cur_hist].get();
            id<MTLTexture> src_spec = svgf_temporal_specular_[cur_hist].get();
            for (u32 it = 0u; it < iters; ++it) {
                const u32 dst_pp = it & 1u;
                RtPassPushConstants apc{};
                apc.atrous_step_size = (1u << it);
                apc.phi_color = 4.0f;
                apc.phi_normal = 128.0f;
                apc.phi_depth = 1.0f;

                [comp setBytes:&apc length:sizeof(apc) atIndex:1u];
                [comp setTexture:src_diff                           atIndex:0u];
                [comp setTexture:src_spec                           atIndex:1u];
                [comp setTexture:svgf_atrous_diffuse_[dst_pp].get() atIndex:4u];
                [comp setTexture:svgf_atrous_specular_[dst_pp].get() atIndex:5u];
                [comp dispatchThreadgroups:render_groups threadsPerThreadgroup:tg_8x8];

                [comp memoryBarrierWithScope:MTLBarrierScopeTextures];
                src_diff = svgf_atrous_diffuse_[dst_pp].get();
                src_spec = svgf_atrous_specular_[dst_pp].get();
            }
            denoised_diff_tex = src_diff;
            denoised_spec_tex = src_spec;
        }

        // =========================================================================
        // Pass 4: Linear HDR Composite + ACES Filmic Tonemap + HudlessColor / Debug
        // =========================================================================
        RtPassPushConstants cpc{};
        cpc.debug_view = static_cast<u32>(inputs.config.debug_view);
        cpc.pass_flags = run_svgf ? 1u : 0u;

        [comp setComputePipelineState:composite_debug_pso_.get()];
        [comp setBuffer:uniform_ring_buf_[slot].get() offset:0u atIndex:0u];
        [comp setBytes:&cpc length:sizeof(cpc) atIndex:1u];
        [comp setTexture:linear_depth_[cur_hist].get()           atIndex:0u];
        [comp setTexture:motion_vectors_.get()                   atIndex:1u];
        [comp setTexture:world_normal_roughness_[cur_hist].get() atIndex:2u];
        [comp setTexture:diffuse_albedo_.get()                   atIndex:3u];
        [comp setTexture:specular_albedo_.get()                  atIndex:4u];
        [comp setTexture:specular_hit_distance_.get()            atIndex:5u];
        [comp setTexture:reactive_mask_.get()                    atIndex:6u];
        [comp setTexture:transparency_mask_.get()                atIndex:7u];
        [comp setTexture:raw_noisy_diffuse_.get()                atIndex:8u];
        [comp setTexture:raw_noisy_specular_.get()               atIndex:9u];
        [comp setTexture:denoised_diff_tex                      atIndex:10u];
        [comp setTexture:denoised_spec_tex                      atIndex:11u];
        [comp setTexture:upscaled_color_hdr_.get()               atIndex:12u];
        [comp setTexture:hudless_color_.get()                    atIndex:13u];
        [comp dispatchThreadgroups:display_groups threadsPerThreadgroup:tg_8x8];

        [comp endEncoding];

        history_idx_ = prev_hist;
        ++frame_index_;
        temporal_reset_pending_ = false;
        return true;
    }
#endif
    return false;
}

} // namespace gsr::rhi::metal_detail

#endif // defined(__APPLE__) && defined(GSR_HAS_METAL) && GSR_HAS_METAL
