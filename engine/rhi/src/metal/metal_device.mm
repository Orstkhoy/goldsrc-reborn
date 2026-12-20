#include "metal/metal_device_internal.hpp"
#include "metal/metal_rt_context.hpp"

#if !defined(__APPLE__) || !defined(GSR_HAS_METAL) || !GSR_HAS_METAL

namespace gsr::rhi {

Result<std::unique_ptr<Device>> create_metal_device(const DeviceCreateDesc&) {
    return Error{"Metal backend is only available on Apple platforms."};
}

} // namespace gsr::rhi

#else

namespace gsr::rhi::metal_detail {

MetalDevice::~MetalDevice() {
    wait_idle();
    if (rt_ctx_) {
        rt_ctx_->shutdown();
        rt_ctx_.reset();
    }
    if (frame_semaphore_ != nullptr) {
        for (u32 i = 0u; i < kMaxFramesInFlight; ++i) {
            dispatch_semaphore_wait(frame_semaphore_, DISPATCH_TIME_FOREVER);
        }
        for (u32 i = 0u; i < kMaxFramesInFlight; ++i) {
            dispatch_semaphore_signal(frame_semaphore_);
        }
#if !__has_feature(objc_arc)
        dispatch_release(frame_semaphore_);
#endif
        frame_semaphore_ = nullptr;
    }
}

Result<bool> MetalDevice::initialize(const DeviceCreateDesc& desc) {
    @autoreleasepool {
        vsync_enabled_ = desc.vsync;
        display_extent_ = {
            std::max<u32>(desc.surface.width, 1u),
            std::max<u32>(desc.surface.height, 1u)
        };

        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (dev == nil) {
            return Error{"No Apple Metal GPU device available on this system."};
        }
        device_.reset(dev, true);

        id<MTLCommandQueue> queue = [device_.get() newCommandQueue];
        if (queue == nil) {
            return Error{"Failed to create Metal command queue."};
        }
        command_queue_.reset(queue, true);

        frame_semaphore_ = dispatch_semaphore_create(kMaxFramesInFlight);

        // Attach surface (CAMetalLayer* or NSView* backed by CAMetalLayer*)
        if (desc.surface.window_handle != nullptr) {
            id obj = GSR_OBJC_BRIDGE(id, desc.surface.window_handle);
            if ([obj isKindOfClass:[CAMetalLayer class]]) {
                metal_layer_.reset(static_cast<CAMetalLayer*>(obj));
            }
#if TARGET_OS_OSX
            else if ([obj isKindOfClass:[NSView class]]) {
                NSView* view = static_cast<NSView*>(obj);
                if ([view.layer isKindOfClass:[CAMetalLayer class]]) {
                    metal_layer_.reset(static_cast<CAMetalLayer*>(view.layer));
                } else {
                    CAMetalLayer* layer = [CAMetalLayer layer];
                    view.wantsLayer = YES;
                    view.layer = layer;
                    metal_layer_.reset(layer);
                }
            }
#endif
        }

        if (metal_layer_) {
            CAMetalLayer* layer = metal_layer_.get();
            layer.device = device_.get();
            layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
            layer.framebufferOnly = YES;
            layer.drawableSize = CGSizeMake(
                static_cast<CGFloat>(display_extent_.width),
                static_cast<CGFloat>(display_extent_.height)
            );
#if TARGET_OS_OSX
            if ([layer respondsToSelector:@selector(setDisplaySyncEnabled:)]) {
                layer.displaySyncEnabled = vsync_enabled_ ? YES : NO;
            }
#endif
        }

        info_.backend = BackendType::Metal;
        info_.adapter_name = (device_.get().name != nil)
            ? std::string([device_.get().name UTF8String])
            : std::string("Apple Metal GPU");
        info_.api_major = 3u;
        info_.api_minor = 0u;
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 130000
        if (@available(macOS 13.0, iOS 16.0, *)) {
            info_.api_major = [device_.get() supportsFamily:MTLGPUFamilyMetal3] ? 3u : 2u;
        } else
#endif
        {
            info_.api_major = 2u;
        }
        if (@available(macOS 10.15, iOS 13.0, *)) {
            info_.tile_based_gpu = [device_.get() supportsFamily:MTLGPUFamilyApple1] ? true : false;
        } else {
            info_.tile_based_gpu = false;
        }
        info_.dynamic_rendering_supported = true;
        info_.has_swapchain = static_cast<bool>(metal_layer_);
        info_.rt_caps = {};
        info_.rt_caps.compiled_vk_rt_shaders = is_vk_rt_shaders_compiled_in();
        info_.rt_caps.compiled_dxil_rt_shaders = is_dxil_rt_shaders_compiled_in();
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 110000
        if (@available(macOS 11.0, iOS 14.0, *)) {
            const bool mtl_rt = [device_.get() supportsRaytracing] ? true : false;
            info_.rt_caps.hardware_supported = mtl_rt;
            info_.rt_caps.inline_ray_query_supported = mtl_rt;
            info_.rt_caps.pipeline_rt_supported = mtl_rt;
        }
#endif

        if (!create_samplers()) {
            return Error{"Failed to create Metal sampler states."};
        }
        if (!create_pipelines_and_depth_states()) {
            return Error{"Failed to compile embedded MSL shader library or create Metal render pipelines."};
        }
        if (!create_static_resources()) {
            return Error{"Failed to create Metal fallback textures or skybox vertex buffer."};
        }
        if (metal_layer_) {
            ensure_depth_texture(display_extent_.width, display_extent_.height);
        }

        // Lazy Apple Metal RT context: allocates ZERO VRAM while r_rt_mode == 0.
        rt_ctx_ = std::make_unique<MetalRtContext>();
        if (!rt_ctx_->initialize(
                device_.get(),
                command_queue_.get(),
                info_.rt_caps.inline_ray_query_supported,
                info_.tile_based_gpu)) {
            core::log_warn("RHI/Metal", "MetalRtContext initialization failed; ray tracing unavailable.");
            rt_ctx_.reset();
        }
        rt_pipeline_init_attempted_ = false;
        has_prev_view_proj_ = false;

        core::log_info(
            "RHI/Metal",
            "Initialized Metal RHI on " + info_.adapter_name +
            (info_.tile_based_gpu ? " (Apple Silicon TBDR)" : " (macOS GPU)") +
            (info_.rt_caps.inline_ray_query_supported ? " [Metal RayTracing Capable]" : "") +
            " [" + std::to_string(display_extent_.width) + "x" + std::to_string(display_extent_.height) + "]"
        );
        return true;
    }
}

void MetalDevice::resize(u32 width, u32 height) {
    const u32 w = std::max<u32>(width, 1u);
    const u32 h = std::max<u32>(height, 1u);
    display_extent_ = {w, h};
    if (metal_layer_) {
        metal_layer_.get().drawableSize = CGSizeMake(static_cast<CGFloat>(w), static_cast<CGFloat>(h));
    }
    depth_dirty_ = true;
    temporal_reset_pending_ = true;
    has_prev_view_proj_ = false;
    if (rt_ctx_) {
        rt_ctx_->release_targets();
        rt_ctx_->request_temporal_reset();
    }
}

void MetalDevice::set_ray_tracing_config(const RayTracingConfig& cfg) {
    const bool pipeline_changed =
        rt_config_.mode != cfg.mode ||
        rt_config_.debug_view != cfg.debug_view ||
        rt_config_.denoiser != cfg.denoiser ||
        rt_config_.upscaler != cfg.upscaler ||
        rt_config_.upscaler_quality != cfg.upscaler_quality ||
        rt_config_.frame_gen != cfg.frame_gen;
    const bool turning_off =
        (rt_config_.mode != RayTracingMode::Off && cfg.mode == RayTracingMode::Off);
    const bool turning_on = (cfg.mode != RayTracingMode::Off);

    rt_config_ = cfg;

    if (pipeline_changed) {
        temporal_reset_pending_ = true;
        has_prev_view_proj_ = false;
        if (rt_ctx_) {
            rt_ctx_->request_temporal_reset();
        }
    }

    if (turning_off) {
        wait_idle();
        if (rt_ctx_) {
            rt_ctx_->release_targets();
        }
    } else if (turning_on && info_.rt_caps.inline_ray_query_supported && rt_ctx_) {
        if (!rt_ctx_->is_pipeline_ready() && !rt_pipeline_init_attempted_) {
            rt_pipeline_init_attempted_ = true;
            (void)rt_ctx_->ensure_pipelines();
        }
    }
}

RayTracingStatus MetalDevice::ray_tracing_status() const noexcept {
    const bool hw_ok = info_.rt_caps.inline_ray_query_supported;
    const bool ready = hw_ok && static_cast<bool>(rt_ctx_) &&
        (rt_config_.mode == RayTracingMode::Off || rt_ctx_->is_pipeline_ready());
    const std::string_view label = hw_ok
        ? (ready ? std::string_view("METAL RT ACTIVE") : std::string_view("METAL RT INIT FAILED"))
        : std::string_view("NO METAL RAYTRACING HW");
    return build_ray_tracing_status(
        rt_config_,
        info_.rt_caps,
        display_extent_,
        ready,
        label
    );
}

void MetalDevice::upload_rt_world_scene(const RtWorldSceneUpload& scene) {
    if (!rt_ctx_) return;
    @autoreleasepool {
        if ((world_vb_dirty_mask_ & 1u) != 0u && !world_cpu_vertices_.empty()) {
            sync_frame_buffers(0u);
        }
        id<MTLBuffer> vb0 = world_vb_[0] ? world_vb_[0].get() : nil;
        (void)rt_ctx_->upload_world_scene(scene, vb0, world_cpu_vertices_.size());
    }
}

void MetalDevice::update_rt_frame_motion(const RtFrameMotionData& motion) {
    if (!rt_ctx_) return;
    rt_ctx_->update_frame_motion(motion);
}

RtSceneStats MetalDevice::rt_scene_stats() const noexcept {
    return rt_ctx_ ? rt_ctx_->stats() : RtSceneStats{};
}

void MetalDevice::request_temporal_reset() noexcept {
    temporal_reset_pending_ = true;
    has_prev_view_proj_ = false;
    if (rt_ctx_) {
        rt_ctx_->request_temporal_reset();
    }
}

Result<bool> MetalDevice::upload_world(const WorldUploadData& world) {
    if (world.vertices.empty() || world.indices.empty() || world.textures.empty()) {
        return Error{"Empty world geometry or textures passed to Metal RHI."};
    }
    @autoreleasepool {
        wait_idle();

        world_cpu_vertices_.assign(world.vertices.begin(), world.vertices.end());
        world_cpu_indices_.assign(world.indices.begin(), world.indices.end());
        world_batches_.assign(world.batches.begin(), world.batches.end());
        world_vb_dirty_min_.fill(0u);
        world_vb_dirty_max_.fill(world_cpu_vertices_.size());
        world_vb_dirty_mask_ = kAllFrameSlotsMask;
        world_ib_dirty_mask_ = kAllFrameSlotsMask;

        for (u32 slot = 0; slot < kMaxFramesInFlight; ++slot) {
            if (!ensure_buffer_capacity(
                    world_vb_[slot],
                    world_vb_capacity_[slot],
                    world_cpu_vertices_.size() * sizeof(WorldVertexData)
                ) ||
                !ensure_buffer_capacity(
                    world_ib_[slot],
                    world_ib_capacity_[slot],
                    world_cpu_indices_.size() * sizeof(u32)
                )) {
                return Error{"Failed to allocate Metal world geometry buffers."};
            }
        }

        world_textures_.clear();
        world_textures_.reserve(world.textures.size());
        std::vector<PendingTextureUpload> upload_batch;
        upload_batch.reserve(world.textures.size());

        for (const auto& t : world.textures) {
            ObjCPtr<id<MTLTexture>> mtl_tex = create_rgba8_texture_deferred_mips(t, true, upload_batch);
            if (!mtl_tex) {
                mtl_tex = fallback_white_tex_;
            }
            world_textures_.push_back(std::move(mtl_tex));
        }
        flush_texture_uploads(upload_batch);

        if (world.lightmap_atlas.width > 0 && world.lightmap_atlas.height > 0 &&
            !world.lightmap_atlas.rgba8.empty()) {
            world_lightmap_tex_ = create_rgba8_texture(world.lightmap_atlas, false);
        }
        if (!world_lightmap_tex_) {
            world_lightmap_tex_ = fallback_white_tex_;
        }

        has_world_ = true;
        has_prev_view_proj_ = false;
        if (rt_ctx_) {
            rt_ctx_->request_temporal_reset();
        }
        return true;
    }
}

void MetalDevice::update_world_indices(std::span<const u32> indices, std::span<const WorldBatchData> batches) {
    world_cpu_indices_.assign(indices.begin(), indices.end());
    world_batches_.assign(batches.begin(), batches.end());
    world_ib_dirty_mask_ = kAllFrameSlotsMask;
}

void MetalDevice::update_world_vertex_slice(u32 first_vertex, std::span<const WorldVertexData> vertices) {
    if (vertices.empty()) return;
    const std::size_t start = static_cast<std::size_t>(first_vertex);
    if (start >= world_cpu_vertices_.size()) return;
    const std::size_t count = std::min(vertices.size(), world_cpu_vertices_.size() - start);
    if (count == 0u) return;
    std::memcpy(world_cpu_vertices_.data() + start, vertices.data(), count * sizeof(WorldVertexData));
    const std::size_t end = start + count;
    for (u32 i = 0u; i < kMaxFramesInFlight; ++i) {
        world_vb_dirty_min_[i] = std::min(world_vb_dirty_min_[i], start);
        world_vb_dirty_max_[i] = std::max(world_vb_dirty_max_[i], end);
    }
    world_vb_dirty_mask_ = kAllFrameSlotsMask;
}

void MetalDevice::update_world_lightmap(const WorldTextureData& lightmap_atlas) {
    if (!has_world_ || lightmap_atlas.width == 0u ||
        lightmap_atlas.height == 0u || lightmap_atlas.rgba8.empty()) {
        return;
    }
    @autoreleasepool {
        ObjCPtr<id<MTLTexture>> tex = create_rgba8_texture(lightmap_atlas, false);
        if (tex) {
            world_lightmap_tex_ = std::move(tex);
        }
    }
}

Result<bool> MetalDevice::upload_skybox(const std::array<WorldTextureData, 6>& faces) {
    @autoreleasepool {
        for (std::size_t i = 0; i < 6u; ++i) {
            ObjCPtr<id<MTLTexture>> tex = create_rgba8_texture(faces[i], false);
            if (!tex) {
                return Error{"Failed to upload Metal skybox face texture."};
            }
            skybox_textures_[i] = std::move(tex);
        }
        has_skybox_ = true;
        return true;
    }
}

Result<bool> MetalDevice::upload_sprites(const SpriteUploadData& sprites) {
    @autoreleasepool {
        sprite_batches_.assign(sprites.batches.begin(), sprites.batches.end());
        sprite_textures_.clear();
        sprite_textures_.reserve(sprites.textures.size());

        for (const auto& t : sprites.textures) {
            ObjCPtr<id<MTLTexture>> tex = create_rgba8_texture(t, false);
            if (!tex) {
                tex = fallback_white_tex_;
            }
            sprite_textures_.push_back(std::move(tex));
        }

        if (sprites.vertices.empty()) {
            sprite_vb_.reset();
            sprite_vertex_count_ = 0u;
            return true;
        }

        const NSUInteger byte_size = static_cast<NSUInteger>(sprites.vertices.size() * sizeof(SpriteVertexData));
        id<MTLBuffer> buf = [device_.get() newBufferWithBytes:sprites.vertices.data()
                                                       length:byte_size
                                                      options:MTLResourceStorageModeShared];
        if (buf == nil) {
            return Error{"Failed to allocate Metal sprite vertex buffer."};
        }
        sprite_vb_.reset(buf, true);
        sprite_vertex_count_ = static_cast<u32>(sprites.vertices.size());
        return true;
    }
}

void MetalDevice::update_sprite_vertices(std::span<const SpriteVertexData> vertices) {
    if (!sprite_vb_ || vertices.empty() || vertices.size() > static_cast<std::size_t>(sprite_vertex_count_)) {
        return;
    }
    void* dst = [sprite_vb_.get() contents];
    if (dst != nullptr) {
        std::memcpy(dst, vertices.data(), vertices.size() * sizeof(SpriteVertexData));
    }
}

Result<bool> MetalDevice::upload_hud_font(const WorldTextureData& atlas) {
    return upload_ui_texture(UiTextureSlot::Font, atlas);
}

Result<bool> MetalDevice::upload_ui_texture(UiTextureSlot slot, const WorldTextureData& texture) {
    const std::size_t idx = static_cast<std::size_t>(slot);
    if (idx >= static_cast<std::size_t>(UiTextureSlot::Count)) {
        return Error{"Invalid UI texture slot."};
    }
    if (texture.width == 0 || texture.height == 0 || texture.rgba8.empty()) {
        return Error{"Empty UI texture data."};
    }
    @autoreleasepool {
        ObjCPtr<id<MTLTexture>> tex = create_rgba8_texture(texture, false);
        if (!tex) {
            return Error{"Failed to upload Metal UI texture."};
        }
        ui_textures_[idx] = std::move(tex);
        return true;
    }
}

void MetalDevice::update_hud_vertices(std::span<const HudVertexData> vertices) {
    hud_cpu_vertices_.assign(vertices.begin(), vertices.end());
    hud_vertex_count_ = static_cast<u32>(hud_cpu_vertices_.size());
    hud_vb_dirty_mask_ = (hud_vertex_count_ > 0u) ? kAllFrameSlotsMask : 0u;
}

void MetalDevice::update_hud_batches(std::span<const HudDrawBatch> batches) {
    hud_batches_.assign(batches.begin(), batches.end());
}

Result<bool> MetalDevice::upload_viewmodel(const ViewmodelUploadData& vm) {
    if (vm.vertices.empty() || vm.indices.empty()) {
        has_viewmodel_ = false;
        vm_batches_.clear();
        vm_index_count_ = 0u;
        return true;
    }
    @autoreleasepool {
        wait_idle();

        vm_cpu_vertices_.assign(vm.vertices.begin(), vm.vertices.end());
        vm_batches_.assign(vm.batches.begin(), vm.batches.end());
        vm_vb_dirty_mask_ = kAllFrameSlotsMask;

        const NSUInteger ib_size = static_cast<NSUInteger>(vm.indices.size() * sizeof(u32));
        id<MTLBuffer> ib = [device_.get() newBufferWithBytes:vm.indices.data()
                                                      length:ib_size
                                                     options:MTLResourceStorageModeShared];
        if (ib == nil) {
            return Error{"Failed to allocate Metal viewmodel index buffer."};
        }
        vm_ib_.reset(ib, true);
        vm_index_count_ = static_cast<u32>(vm.indices.size());

        for (u32 slot = 0; slot < kMaxFramesInFlight; ++slot) {
            if (!ensure_buffer_capacity(
                    vm_vb_[slot],
                    vm_vb_capacity_[slot],
                    vm_cpu_vertices_.size() * sizeof(WorldVertexData)
                )) {
                return Error{"Failed to allocate Metal viewmodel vertex buffer."};
            }
        }

        vm_textures_.clear();
        vm_textures_.reserve(vm.textures.size());
        std::vector<PendingTextureUpload> upload_batch;
        upload_batch.reserve(vm.textures.size());
        for (const auto& t : vm.textures) {
            ObjCPtr<id<MTLTexture>> tex = create_rgba8_texture_deferred_mips(t, true, upload_batch);
            if (!tex) {
                tex = fallback_white_tex_;
            }
            vm_textures_.push_back(std::move(tex));
        }
        flush_texture_uploads(upload_batch);

        has_viewmodel_ = true;
        return true;
    }
}

void MetalDevice::update_viewmodel_vertices(std::span<const WorldVertexData> vertices) {
    if (vertices.empty()) return;
    vm_cpu_vertices_.assign(vertices.begin(), vertices.end());
    vm_vb_dirty_mask_ = kAllFrameSlotsMask;
}

Result<bool> MetalDevice::upload_dynamic_entity_textures(std::span<const WorldTextureData> textures) {
    @autoreleasepool {
        dyn_ent_model_textures_.clear();
        dyn_ent_model_textures_.reserve(textures.size());
        std::vector<PendingTextureUpload> upload_batch;
        upload_batch.reserve(textures.size());
        for (const auto& t : textures) {
            ObjCPtr<id<MTLTexture>> tex = create_rgba8_texture_deferred_mips(t, true, upload_batch);
            if (!tex) {
                tex = fallback_white_tex_;
            }
            dyn_ent_model_textures_.push_back(std::move(tex));
        }
        flush_texture_uploads(upload_batch);
        return true;
    }
}

void MetalDevice::update_dynamic_entities(
    std::span<const WorldVertexData> vertices,
    std::span<const WorldBatchData> batches
) {
    if (vertices.empty()) {
        dyn_ent_cpu_vertices_.clear();
        dyn_ent_batches_.clear();
        dyn_ent_vertex_count_ = 0u;
        dyn_ent_vb_dirty_mask_ = 0u;
        return;
    }
    dyn_ent_cpu_vertices_.assign(vertices.begin(), vertices.end());
    dyn_ent_batches_.assign(batches.begin(), batches.end());
    dyn_ent_vertex_count_ = static_cast<u32>(dyn_ent_cpu_vertices_.size());
    dyn_ent_vb_dirty_mask_ = kAllFrameSlotsMask;
}

void MetalDevice::update_dynamic_sprites(std::span<const SpriteVertexData> vertices) {
    if (vertices.empty()) {
        dyn_sprite_cpu_vertices_.clear();
        dyn_sprite_vertex_count_ = 0u;
        dyn_sprite_vb_dirty_mask_ = 0u;
        return;
    }
    dyn_sprite_cpu_vertices_.assign(vertices.begin(), vertices.end());
    dyn_sprite_vertex_count_ = static_cast<u32>(dyn_sprite_cpu_vertices_.size());
    dyn_sprite_vb_dirty_mask_ = kAllFrameSlotsMask;
}

void MetalDevice::update_decals(std::span<const WorldVertexData> vertices) {
    if (vertices.empty()) {
        decal_cpu_vertices_.clear();
        decal_vertex_count_ = 0u;
        decal_vb_dirty_mask_ = 0u;
        return;
    }
    decal_cpu_vertices_.assign(vertices.begin(), vertices.end());
    decal_vertex_count_ = static_cast<u32>(decal_cpu_vertices_.size());
    decal_vb_dirty_mask_ = kAllFrameSlotsMask;
}

void MetalDevice::set_vsync(bool enabled) {
    vsync_enabled_ = enabled;
#if TARGET_OS_OSX
    if (metal_layer_) {
        CAMetalLayer* layer = metal_layer_.get();
        if ([layer respondsToSelector:@selector(setDisplaySyncEnabled:)]) {
            layer.displaySyncEnabled = vsync_enabled_ ? YES : NO;
        }
    }
#endif
}

void MetalDevice::set_texture_filter(bool linear, f32 anisotropy) {
    const f32 clamped_aniso = std::clamp(anisotropy, 1.0f, 16.0f);
    if (linear == texture_filter_linear_ && std::abs(clamped_aniso - texture_anisotropy_) < 0.01f) {
        return;
    }
    texture_filter_linear_ = linear;
    texture_anisotropy_ = clamped_aniso;
    @autoreleasepool {
        (void)rebuild_diffuse_sampler();
    }
}

void MetalDevice::wait_idle() {
    if (!command_queue_) return;
    @autoreleasepool {
        id<MTLCommandBuffer> cb = [command_queue_.get() commandBuffer];
        if (cb != nil) {
            [cb commit];
            [cb waitUntilCompleted];
        }
    }
}

} // namespace gsr::rhi::metal_detail

namespace gsr::rhi {

Result<std::unique_ptr<Device>> create_metal_device(const DeviceCreateDesc& desc) {
    auto dev = std::make_unique<metal_detail::MetalDevice>();
    auto init = dev->initialize(desc);
    if (!init) {
        return init.error();
    }
    return std::unique_ptr<Device>(std::move(dev));
}

} // namespace gsr::rhi

#endif
