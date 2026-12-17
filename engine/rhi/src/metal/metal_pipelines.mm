#include "metal/metal_device_internal.hpp"
#include "metal/metal_shaders.hpp"

#if defined(__APPLE__) && defined(GSR_HAS_METAL) && GSR_HAS_METAL

namespace gsr::rhi::metal_detail {

bool MetalDevice::create_samplers() {
    if (!rebuild_diffuse_sampler()) {
        return false;
    }

    MTLSamplerDescriptor* sd = [[MTLSamplerDescriptor alloc] init];
    sd.minFilter = MTLSamplerMinMagFilterLinear;
    sd.magFilter = MTLSamplerMinMagFilterLinear;
    sd.mipFilter = MTLSamplerMipFilterNotMipmapped;
    sd.sAddressMode = MTLSamplerAddressModeClampToEdge;
    sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
    sd.maxAnisotropy = 1;
    id<MTLSamplerState> clamp_samp = [device_.get() newSamplerStateWithDescriptor:sd];
#if !__has_feature(objc_arc)
    [sd release];
#endif
    if (clamp_samp == nil) {
        return false;
    }
    clamp_linear_sampler_.reset(clamp_samp, true);
    return true;
}

bool MetalDevice::rebuild_diffuse_sampler() {
    MTLSamplerDescriptor* sd = [[MTLSamplerDescriptor alloc] init];
    sd.minFilter = texture_filter_linear_ ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    sd.magFilter = texture_filter_linear_ ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    sd.mipFilter = texture_filter_linear_ ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest;
    sd.sAddressMode = MTLSamplerAddressModeRepeat;
    sd.tAddressMode = MTLSamplerAddressModeRepeat;
    const int aniso = std::clamp(static_cast<int>(std::lround(texture_anisotropy_)), 1, 16);
    sd.maxAnisotropy = static_cast<NSUInteger>(aniso);
    id<MTLSamplerState> samp = [device_.get() newSamplerStateWithDescriptor:sd];
#if !__has_feature(objc_arc)
    [sd release];
#endif
    if (samp == nil) {
        return false;
    }
    diffuse_sampler_.reset(samp, true);
    return true;
}

bool MetalDevice::create_pipelines_and_depth_states() {
    NSMutableString* msl = [NSMutableString stringWithUTF8String:kMslHeaderAndWorld];
    [msl appendString:[NSString stringWithUTF8String:kMslWorldFrag]];
    [msl appendString:[NSString stringWithUTF8String:kMslWorldAlphaTestFrag]];
    [msl appendString:[NSString stringWithUTF8String:kMslTranslucentSkyboxSpriteHud]];
    [msl appendString:[NSString stringWithUTF8String:kMslSkyboxSpriteHud]];

    MTLCompileOptions* opts = [[MTLCompileOptions alloc] init];
    NSError* err = nil;
    id<MTLLibrary> lib = [device_.get() newLibraryWithSource:msl options:opts error:&err];
#if !__has_feature(objc_arc)
    [opts release];
#endif
    if (lib == nil) {
        std::string msg = "MSL compilation failed";
        if (err != nil && err.localizedDescription != nil) {
            msg += ": ";
            msg += [err.localizedDescription UTF8String];
        }
        core::log_error("RHI/Metal", msg);
        return false;
    }
    ObjCPtr<id<MTLLibrary>> library(lib, true);

    auto load_fn = [&](NSString* name) -> ObjCPtr<id<MTLFunction>> {
        id<MTLFunction> fn = [library.get() newFunctionWithName:name];
        return ObjCPtr<id<MTLFunction>>(fn, true);
    };

    auto bsp_vs = load_fn(@"bsp_world_vert");
    auto bsp_fs = load_fn(@"bsp_world_frag");
    auto bsp_alphatest_fs = load_fn(@"bsp_world_alphatest_frag");
    auto bsp_trans_fs = load_fn(@"bsp_translucent_frag");
    auto sky_vs = load_fn(@"skybox_vert");
    auto sky_fs = load_fn(@"skybox_frag");
    auto spr_vs = load_fn(@"sprite_vert");
    auto spr_fs = load_fn(@"sprite_frag");
    auto hud_vs = load_fn(@"hud_vert");
    auto hud_fs = load_fn(@"hud_frag");

    if (!bsp_vs || !bsp_fs || !bsp_alphatest_fs || !bsp_trans_fs || !sky_vs || !sky_fs ||
        !spr_vs || !spr_fs || !hud_vs || !hud_fs) {
        core::log_error("RHI/Metal", "Missing one or more required MSL shader entry points.");
        return false;
    }

    // World vertex descriptor (WorldVertexData: 44 bytes)
    MTLVertexDescriptor* world_vd = [MTLVertexDescriptor vertexDescriptor];
    world_vd.attributes[0].format = MTLVertexFormatFloat3;
    world_vd.attributes[0].offset = offsetof(WorldVertexData, pos);
    world_vd.attributes[0].bufferIndex = 0;
    world_vd.attributes[1].format = MTLVertexFormatFloat3;
    world_vd.attributes[1].offset = offsetof(WorldVertexData, normal);
    world_vd.attributes[1].bufferIndex = 0;
    world_vd.attributes[2].format = MTLVertexFormatFloat2;
    world_vd.attributes[2].offset = offsetof(WorldVertexData, uv);
    world_vd.attributes[2].bufferIndex = 0;
    world_vd.attributes[3].format = MTLVertexFormatFloat2;
    world_vd.attributes[3].offset = offsetof(WorldVertexData, lm_uv);
    world_vd.attributes[3].bufferIndex = 0;
    world_vd.attributes[4].format = MTLVertexFormatFloat;
    world_vd.attributes[4].offset = offsetof(WorldVertexData, flags);
    world_vd.attributes[4].bufferIndex = 0;
    world_vd.layouts[0].stride = sizeof(WorldVertexData);

    // Skybox vertex descriptor (SkyboxVertex: 20 bytes)
    MTLVertexDescriptor* sky_vd = [MTLVertexDescriptor vertexDescriptor];
    sky_vd.attributes[0].format = MTLVertexFormatFloat3;
    sky_vd.attributes[0].offset = offsetof(SkyboxVertex, pos);
    sky_vd.attributes[0].bufferIndex = 0;
    sky_vd.attributes[1].format = MTLVertexFormatFloat2;
    sky_vd.attributes[1].offset = offsetof(SkyboxVertex, uv);
    sky_vd.attributes[1].bufferIndex = 0;
    sky_vd.layouts[0].stride = sizeof(SkyboxVertex);

    // Sprite vertex descriptor (SpriteVertexData: 44 bytes)
    MTLVertexDescriptor* spr_vd = [MTLVertexDescriptor vertexDescriptor];
    spr_vd.attributes[0].format = MTLVertexFormatFloat3;
    spr_vd.attributes[0].offset = offsetof(SpriteVertexData, center);
    spr_vd.attributes[0].bufferIndex = 0;
    spr_vd.attributes[1].format = MTLVertexFormatFloat2;
    spr_vd.attributes[1].offset = offsetof(SpriteVertexData, corner);
    spr_vd.attributes[1].bufferIndex = 0;
    spr_vd.attributes[2].format = MTLVertexFormatFloat2;
    spr_vd.attributes[2].offset = offsetof(SpriteVertexData, uv);
    spr_vd.attributes[2].bufferIndex = 0;
    spr_vd.attributes[3].format = MTLVertexFormatFloat4;
    spr_vd.attributes[3].offset = offsetof(SpriteVertexData, color);
    spr_vd.attributes[3].bufferIndex = 0;
    spr_vd.layouts[0].stride = sizeof(SpriteVertexData);

    // HUD vertex descriptor (HudVertexData: 32 bytes)
    MTLVertexDescriptor* hud_vd = [MTLVertexDescriptor vertexDescriptor];
    hud_vd.attributes[0].format = MTLVertexFormatFloat2;
    hud_vd.attributes[0].offset = offsetof(HudVertexData, pos);
    hud_vd.attributes[0].bufferIndex = 0;
    hud_vd.attributes[1].format = MTLVertexFormatFloat2;
    hud_vd.attributes[1].offset = offsetof(HudVertexData, uv);
    hud_vd.attributes[1].bufferIndex = 0;
    hud_vd.attributes[2].format = MTLVertexFormatFloat4;
    hud_vd.attributes[2].offset = offsetof(HudVertexData, color);
    hud_vd.attributes[2].bufferIndex = 0;
    hud_vd.layouts[0].stride = sizeof(HudVertexData);

    auto build_pso = [&](id<MTLFunction> vs,
                         id<MTLFunction> fs,
                         MTLVertexDescriptor* vd,
                         int blend_mode) -> ObjCPtr<id<MTLRenderPipelineState>> {
        MTLRenderPipelineDescriptor* desc = [[MTLRenderPipelineDescriptor alloc] init];
        desc.vertexFunction = vs;
        desc.fragmentFunction = fs;
        desc.vertexDescriptor = vd;
        desc.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        desc.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
        if (blend_mode == 1) {
            // Standard alpha blend
            desc.colorAttachments[0].blendingEnabled = YES;
            desc.colorAttachments[0].rgbBlendOperation = MTLBlendOperationAdd;
            desc.colorAttachments[0].alphaBlendOperation = MTLBlendOperationAdd;
            desc.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
            desc.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
            desc.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
            desc.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        } else if (blend_mode == 2) {
            // Additive blend
            desc.colorAttachments[0].blendingEnabled = YES;
            desc.colorAttachments[0].rgbBlendOperation = MTLBlendOperationAdd;
            desc.colorAttachments[0].alphaBlendOperation = MTLBlendOperationAdd;
            desc.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
            desc.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOne;
            desc.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
            desc.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOne;
        }
        NSError* pso_err = nil;
        id<MTLRenderPipelineState> pso = [device_.get() newRenderPipelineStateWithDescriptor:desc error:&pso_err];
#if !__has_feature(objc_arc)
        [desc release];
#endif
        if (pso == nil) {
            std::string msg = "Failed to create Metal render pipeline state";
            if (pso_err != nil && pso_err.localizedDescription != nil) {
                msg += ": ";
                msg += [pso_err.localizedDescription UTF8String];
            }
            core::log_error("RHI/Metal", msg);
        }
        return ObjCPtr<id<MTLRenderPipelineState>>(pso, true);
    };

    world_opaque_pso_    = build_pso(bsp_vs.get(), bsp_fs.get(),           world_vd, 0);
    world_alphatest_pso_ = build_pso(bsp_vs.get(), bsp_alphatest_fs.get(), world_vd, 0);
    world_alpha_pso_     = build_pso(bsp_vs.get(), bsp_trans_fs.get(),     world_vd, 1);
    world_additive_pso_ = build_pso(bsp_vs.get(), bsp_trans_fs.get(), world_vd, 2);
    skybox_pso_         = build_pso(sky_vs.get(), sky_fs.get(),       sky_vd,   0);
    sprite_alpha_pso_   = build_pso(spr_vs.get(), spr_fs.get(),       spr_vd,   1);
    sprite_additive_pso_= build_pso(spr_vs.get(), spr_fs.get(),       spr_vd,   2);
    hud_alpha_pso_      = build_pso(hud_vs.get(), hud_fs.get(),       hud_vd,   1);
    hud_additive_pso_   = build_pso(hud_vs.get(), hud_fs.get(),       hud_vd,   2);

    if (!world_opaque_pso_ || !world_alphatest_pso_ || !world_alpha_pso_ || !world_additive_pso_ || !skybox_pso_ ||
        !sprite_alpha_pso_ || !sprite_additive_pso_ || !hud_alpha_pso_ || !hud_additive_pso_) {
        return false;
    }

    auto build_ds = [&](MTLCompareFunction cmp, BOOL write) -> ObjCPtr<id<MTLDepthStencilState>> {
        MTLDepthStencilDescriptor* ds = [[MTLDepthStencilDescriptor alloc] init];
        ds.depthCompareFunction = cmp;
        ds.depthWriteEnabled = write;
        id<MTLDepthStencilState> state = [device_.get() newDepthStencilStateWithDescriptor:ds];
#if !__has_feature(objc_arc)
        [ds release];
#endif
        return ObjCPtr<id<MTLDepthStencilState>>(state, true);
    };

    ds_less_write_     = build_ds(MTLCompareFunctionLess, YES);
    ds_less_nowrite_   = build_ds(MTLCompareFunctionLess, NO);
    ds_lequal_nowrite_ = build_ds(MTLCompareFunctionLessEqual, NO);
    ds_always_nowrite_ = build_ds(MTLCompareFunctionAlways, NO);

    return ds_less_write_ && ds_less_nowrite_ && ds_lequal_nowrite_ && ds_always_nowrite_;
}

bool MetalDevice::create_static_resources() {
    // 1. 4x4 fallback white texture
    std::array<u8, 64> white{};
    white.fill(255u);
    fallback_white_tex_ = create_rgba8_texture(WorldTextureData{4u, 4u, white}, false);
    if (!fallback_white_tex_) return false;

    // 2. Skybox 36-vertex cube buffer
    const auto sky_verts = build_skybox_vertices();
    id<MTLBuffer> sky_vb = [device_.get() newBufferWithBytes:sky_verts.data()
                                                      length:sky_verts.size() * sizeof(SkyboxVertex)
                                                     options:MTLResourceStorageModeShared];
    if (sky_vb == nil) return false;
    skybox_vb_.reset(sky_vb, true);

    // 3. Fallback HEV dynamic entity skin texture (64x16)
    std::vector<u8> skin(64u * 16u * 4u, 255u);
    for (u32 y = 0; y < 16u; ++y) {
        for (u32 x = 0; x < 64u; ++x) {
            u8 r = 224u, g = 122u, b = 20u;
            if (x >= 16u && x < 32u) { r = 42u; g = 46u; b = 54u; }
            else if (x >= 32u && x < 48u) { r = 64u; g = 210u; b = 235u; }
            else if (x >= 48u) { r = 136u; g = 144u; b = 156u; }
            const std::size_t idx = (static_cast<std::size_t>(y) * 64u + x) * 4u;
            skin[idx + 0] = r; skin[idx + 1] = g; skin[idx + 2] = b; skin[idx + 3] = 255u;
        }
    }
    dyn_ent_fallback_tex_ = create_rgba8_texture(WorldTextureData{64u, 16u, skin}, true);
    if (!dyn_ent_fallback_tex_) return false;

    // 4. Procedural radial glow spark texture (32x32)
    constexpr u32 kSz = 32u;
    std::vector<u8> spark(kSz * kSz * 4u, 0u);
    for (u32 y = 0; y < kSz; ++y) {
        for (u32 x = 0; x < kSz; ++x) {
            const f32 nx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
            const f32 ny = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
            const f32 r = std::sqrt(nx * nx + ny * ny);
            const f32 falloff = std::pow(std::clamp(1.0f - r, 0.0f, 1.0f), 1.8f);
            const u8 v = static_cast<u8>(std::clamp(falloff * 255.0f, 0.0f, 255.0f));
            const std::size_t o = (static_cast<std::size_t>(y) * kSz + x) * 4u;
            spark[o + 0] = 255u; spark[o + 1] = 255u; spark[o + 2] = 255u; spark[o + 3] = v;
        }
    }
    dyn_sprite_glow_tex_ = create_rgba8_texture(WorldTextureData{kSz, kSz, spark}, false);
    if (!dyn_sprite_glow_tex_) return false;

    // 5. Procedural charred bullet-hole decal texture (32x32)
    std::vector<u8> decal(kSz * kSz * 4u, 0u);
    for (u32 y = 0; y < kSz; ++y) {
        for (u32 x = 0; x < kSz; ++x) {
            const f32 nx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
            const f32 ny = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
            const f32 r = std::sqrt(nx * nx + ny * ny);
            const std::size_t o = (static_cast<std::size_t>(y) * kSz + x) * 4u;
            if (r < 0.35f) {
                decal[o + 0] = 14u; decal[o + 1] = 12u; decal[o + 2] = 10u; decal[o + 3] = 240u;
            } else if (r < 0.85f) {
                const f32 t = (r - 0.35f) / 0.50f;
                const f32 shade = 24.0f + 40.0f * t;
                const f32 alpha = (1.0f - t) * (1.0f - t) * 210.0f;
                decal[o + 0] = static_cast<u8>(shade);
                decal[o + 1] = static_cast<u8>(shade * 0.92f);
                decal[o + 2] = static_cast<u8>(shade * 0.85f);
                decal[o + 3] = static_cast<u8>(std::clamp(alpha, 0.0f, 255.0f));
            }
        }
    }
    decal_tex_ = create_rgba8_texture(WorldTextureData{kSz, kSz, decal}, false);
    return static_cast<bool>(decal_tex_);
}

void MetalDevice::ensure_depth_texture(u32 width, u32 height) {
    const u32 w = std::max<u32>(width, 1u);
    const u32 h = std::max<u32>(height, 1u);
    MTLTextureDescriptor* td =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
                                                           width:w
                                                          height:h
                                                       mipmapped:NO];
    td.usage = MTLTextureUsageRenderTarget;
    td.storageMode = info_.tile_based_gpu ? MTLStorageModeMemoryless : MTLStorageModePrivate;
    id<MTLTexture> tex = [device_.get() newTextureWithDescriptor:td];
    depth_tex_.reset(tex, true);
    depth_dirty_ = false;
}

ObjCPtr<id<MTLTexture>> MetalDevice::create_rgba8_texture_deferred_mips(
    const WorldTextureData& tex,
    bool generate_mips,
    std::vector<PendingTextureUpload>& upload_queue
) {
    if (tex.width == 0u || tex.height == 0u || tex.rgba8.data() == nullptr) {
        return {};
    }
    const u64 w64 = static_cast<u64>(tex.width);
    const u64 h64 = static_cast<u64>(tex.height);
    if (w64 > (std::numeric_limits<u64>::max)() / 4u ||
        h64 > ((std::numeric_limits<u64>::max)() / 4u) / w64) {
        return {};
    }
    const u64 needed_bytes = w64 * h64 * 4u;
    if (static_cast<u64>(tex.rgba8.size()) < needed_bytes) {
        return {};
    }

    const u32 max_dim = std::max(tex.width, tex.height);
    const NSUInteger mip_levels = generate_mips
        ? static_cast<NSUInteger>(std::floor(std::log2(static_cast<double>(max_dim)))) + 1u
        : 1u;

    MTLTextureDescriptor* td =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                           width:tex.width
                                                          height:tex.height
                                                       mipmapped:(mip_levels > 1u ? YES : NO)];
    td.mipmapLevelCount = mip_levels;
    td.usage = MTLTextureUsageShaderRead;
    td.storageMode = info_.tile_based_gpu ? MTLStorageModeShared : MTLStorageModePrivate;

    id<MTLTexture> mtl_tex = [device_.get() newTextureWithDescriptor:td];
    if (mtl_tex == nil) {
        return {};
    }

    ObjCPtr<id<MTLTexture>> wrapped(mtl_tex, true);
    if (info_.tile_based_gpu) {
        [mtl_tex replaceRegion:MTLRegionMake2D(0, 0, tex.width, tex.height)
                   mipmapLevel:0
                     withBytes:tex.rgba8.data()
                   bytesPerRow:static_cast<NSUInteger>(tex.width) * 4u];
        if (generate_mips && mip_levels > 1u) {
            PendingTextureUpload pending{};
            pending.tex = wrapped;
            pending.width = tex.width;
            pending.height = tex.height;
            pending.generate_mips = true;
            upload_queue.push_back(std::move(pending));
        }
    } else {
        id<MTLBuffer> staging = [device_.get() newBufferWithBytes:tex.rgba8.data()
                                                           length:static_cast<NSUInteger>(needed_bytes)
                                                          options:MTLResourceStorageModeShared];
        if (staging == nil) {
            return {};
        }
        PendingTextureUpload pending{};
        pending.tex = wrapped;
        pending.staging.reset(staging, true);
        pending.width = tex.width;
        pending.height = tex.height;
        pending.generate_mips = (generate_mips && mip_levels > 1u);
        upload_queue.push_back(std::move(pending));
    }
    return wrapped;
}

void MetalDevice::flush_texture_uploads(std::vector<PendingTextureUpload>& uploads) {
    if (uploads.empty() || !command_queue_) {
        uploads.clear();
        return;
    }
    id<MTLCommandBuffer> cb = [command_queue_.get() commandBuffer];
    if (cb == nil) {
        uploads.clear();
        return;
    }
    id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
    if (blit == nil) {
        uploads.clear();
        return;
    }
    for (const auto& item : uploads) {
        if (!item.tex) continue;
        if (item.staging) {
            const NSUInteger bpr = static_cast<NSUInteger>(item.width) * 4u;
            const NSUInteger bpi = bpr * static_cast<NSUInteger>(item.height);
            [blit copyFromBuffer:item.staging.get()
                    sourceOffset:0u
               sourceBytesPerRow:bpr
             sourceBytesPerImage:bpi
                      sourceSize:MTLSizeMake(item.width, item.height, 1u)
                       toTexture:item.tex.get()
                destinationSlice:0u
                destinationLevel:0u
               destinationOrigin:MTLOriginMake(0u, 0u, 0u)];
        }
        if (item.generate_mips && item.tex.get().mipmapLevelCount > 1u) {
            [blit generateMipmapsForTexture:item.tex.get()];
        }
    }
    [blit endEncoding];
    [cb commit];
    [cb waitUntilCompleted];
    uploads.clear();
}

ObjCPtr<id<MTLTexture>> MetalDevice::create_rgba8_texture(const WorldTextureData& tex, bool generate_mips) {
    std::vector<PendingTextureUpload> batch;
    ObjCPtr<id<MTLTexture>> out = create_rgba8_texture_deferred_mips(tex, generate_mips, batch);
    flush_texture_uploads(batch);
    return out;
}

bool MetalDevice::ensure_buffer_capacity(ObjCPtr<id<MTLBuffer>>& buf, std::size_t& capacity_bytes, std::size_t required_bytes) {
    if (required_bytes == 0u) return true;
    if (buf && capacity_bytes >= required_bytes) return true;
    const std::size_t alloc_bytes = std::max<std::size_t>(required_bytes, std::max<std::size_t>(capacity_bytes * 2u, 4096u));
    id<MTLBuffer> new_buf = [device_.get() newBufferWithLength:static_cast<NSUInteger>(alloc_bytes)
                                                       options:MTLResourceStorageModeShared];
    if (new_buf == nil) return false;
    buf.reset(new_buf, true);
    capacity_bytes = alloc_bytes;
    return true;
}

void MetalDevice::sync_frame_buffers(u32 slot) {
    const u32 bit = (1u << slot);

    if ((world_vb_dirty_mask_ & bit) != 0u && !world_cpu_vertices_.empty()) {
        const std::size_t bytes = world_cpu_vertices_.size() * sizeof(WorldVertexData);
        const bool reallocated = (!world_vb_[slot] || world_vb_capacity_[slot] < bytes);
        if (ensure_buffer_capacity(world_vb_[slot], world_vb_capacity_[slot], bytes)) {
            const std::size_t copy_start = reallocated
                ? 0u
                : std::min(world_vb_dirty_min_[slot], world_cpu_vertices_.size());
            const std::size_t copy_end = reallocated
                ? world_cpu_vertices_.size()
                : std::min(world_vb_dirty_max_[slot], world_cpu_vertices_.size());
            if (copy_start < copy_end) {
                auto* dst = static_cast<WorldVertexData*>([world_vb_[slot].get() contents]);
                std::memcpy(
                    dst + copy_start,
                    world_cpu_vertices_.data() + copy_start,
                    (copy_end - copy_start) * sizeof(WorldVertexData)
                );
            }
            world_vb_dirty_min_[slot] = std::numeric_limits<std::size_t>::max();
            world_vb_dirty_max_[slot] = 0u;
            world_vb_dirty_mask_ &= ~bit;
        }
    }

    if ((world_ib_dirty_mask_ & bit) != 0u && !world_cpu_indices_.empty()) {
        const std::size_t bytes = world_cpu_indices_.size() * sizeof(u32);
        if (ensure_buffer_capacity(world_ib_[slot], world_ib_capacity_[slot], bytes)) {
            std::memcpy([world_ib_[slot].get() contents], world_cpu_indices_.data(), bytes);
            world_ib_dirty_mask_ &= ~bit;
        }
    }

    if ((vm_vb_dirty_mask_ & bit) != 0u && !vm_cpu_vertices_.empty()) {
        const std::size_t bytes = vm_cpu_vertices_.size() * sizeof(WorldVertexData);
        if (ensure_buffer_capacity(vm_vb_[slot], vm_vb_capacity_[slot], bytes)) {
            std::memcpy([vm_vb_[slot].get() contents], vm_cpu_vertices_.data(), bytes);
            vm_vb_dirty_mask_ &= ~bit;
        }
    }

    if ((dyn_ent_vb_dirty_mask_ & bit) != 0u && !dyn_ent_cpu_vertices_.empty()) {
        const std::size_t bytes = dyn_ent_cpu_vertices_.size() * sizeof(WorldVertexData);
        if (ensure_buffer_capacity(dyn_ent_vb_[slot], dyn_ent_vb_capacity_[slot], bytes)) {
            std::memcpy([dyn_ent_vb_[slot].get() contents], dyn_ent_cpu_vertices_.data(), bytes);
            dyn_ent_vb_dirty_mask_ &= ~bit;
        }
    }

    if ((decal_vb_dirty_mask_ & bit) != 0u && !decal_cpu_vertices_.empty()) {
        const std::size_t bytes = decal_cpu_vertices_.size() * sizeof(WorldVertexData);
        if (ensure_buffer_capacity(decal_vb_[slot], decal_vb_capacity_[slot], bytes)) {
            std::memcpy([decal_vb_[slot].get() contents], decal_cpu_vertices_.data(), bytes);
            decal_vb_dirty_mask_ &= ~bit;
        }
    }

    if ((dyn_sprite_vb_dirty_mask_ & bit) != 0u && !dyn_sprite_cpu_vertices_.empty()) {
        const std::size_t bytes = dyn_sprite_cpu_vertices_.size() * sizeof(SpriteVertexData);
        if (ensure_buffer_capacity(dyn_sprite_vb_[slot], dyn_sprite_vb_capacity_[slot], bytes)) {
            std::memcpy([dyn_sprite_vb_[slot].get() contents], dyn_sprite_cpu_vertices_.data(), bytes);
            dyn_sprite_vb_dirty_mask_ &= ~bit;
        }
    }

    if ((hud_vb_dirty_mask_ & bit) != 0u && !hud_cpu_vertices_.empty()) {
        const std::size_t bytes = hud_cpu_vertices_.size() * sizeof(HudVertexData);
        if (ensure_buffer_capacity(hud_vb_[slot], hud_vb_capacity_[slot], bytes)) {
            std::memcpy([hud_vb_[slot].get() contents], hud_cpu_vertices_.data(), bytes);
            hud_vb_dirty_mask_ &= ~bit;
        }
    }
}

} // namespace gsr::rhi::metal_detail

#endif
