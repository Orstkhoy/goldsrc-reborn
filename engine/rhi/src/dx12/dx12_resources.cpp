#include "dx12/dx12_device_internal.hpp"

#if defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12

namespace gsr::rhi::dx12_detail {

Result<bool> Dx12Device::upload_world(const WorldUploadData& world) {
    wait_idle();
    has_world_ = false;
    world_batches_.clear();
    world_textures_.clear();
    world_lightmap_tex_.Reset();
    world_vb_cpu_.clear();
    world_ib_cpu_.clear();

    if (world.vertices.empty() || world.indices.empty()) {
        return true;
    }

    if (world.textures.size() > kMaxWorldTextures) {
        core::log_warn(
            "RHI/DX12",
            "World texture count (" + std::to_string(world.textures.size()) +
                ") exceeds SRV partition cap (" + std::to_string(kMaxWorldTextures) + "); clamping."
        );
    }
    const std::size_t tex_count = std::min<std::size_t>(world.textures.size(), kMaxWorldTextures);
    if (!upload_rgba8_textures_batch(
            std::span<const WorldTextureData>(world.textures.data(), tex_count),
            kSrvWorldTexBase, world_textures_, true)) {
        return Error{"Failed to upload world textures to DirectX 12"};
    }

    if (world.lightmap_atlas.width > 0u && world.lightmap_atlas.height > 0u &&
        !world.lightmap_atlas.rgba8.empty()) {
        if (!upload_rgba8_texture(world.lightmap_atlas, kSrvWorldLightmap, world_lightmap_tex_)) {
            return Error{"Failed to upload world lightmap atlas to DirectX 12"};
        }
        has_world_lightmap_ = true;
    } else {
        has_world_lightmap_ = false;
    }

    world_vb_cpu_.assign(world.vertices.begin(), world.vertices.end());
    world_ib_cpu_.assign(world.indices.begin(), world.indices.end());
    world_batches_.assign(world.batches.begin(), world.batches.end());

    if (!ensure_upload_buffer_array(
            world_vb_, world_vb_mapped_, world_vb_capacity_,
            world_vb_cpu_.size(), sizeof(WorldVertexData))) {
        return Error{"Failed to allocate DirectX 12 world vertex buffers"};
    }
    if (!ensure_upload_buffer_array(
            world_ib_, world_ib_mapped_, world_ib_capacity_,
            world_ib_cpu_.size(), sizeof(u32))) {
        return Error{"Failed to allocate DirectX 12 world index buffers"};
    }

    const std::size_t vb_bytes = world_vb_cpu_.size() * sizeof(WorldVertexData);
    const std::size_t ib_bytes = world_ib_cpu_.size() * sizeof(u32);
    for (u32 i = 0u; i < kFrameCount; ++i) {
        std::memcpy(world_vb_mapped_[i], world_vb_cpu_.data(), vb_bytes);
        std::memcpy(world_ib_mapped_[i], world_ib_cpu_.data(), ib_bytes);
        world_vb_dirty_min_[i] = std::numeric_limits<u32>::max();
        world_vb_dirty_max_[i] = 0u;
    }
    world_ib_dirty_mask_ = 0u;
    has_world_ = true;
    return true;
}

void Dx12Device::update_world_indices(
    std::span<const u32> indices,
    std::span<const WorldBatchData> batches
) {
    if (!has_world_) {
        return;
    }
    world_batches_.assign(batches.begin(), batches.end());
    world_ib_cpu_.assign(indices.begin(), indices.end());
    if (world_ib_cpu_.empty()) {
        world_ib_dirty_mask_ = 0u;
        return;
    }
    if (world_ib_cpu_.size() > world_ib_capacity_) {
        wait_idle();
        const std::size_t new_cap = std::max(world_ib_cpu_.size(), world_ib_capacity_ * 2u);
        if (!ensure_upload_buffer_array(
                world_ib_, world_ib_mapped_, world_ib_capacity_, new_cap, sizeof(u32))) {
            return;
        }
    }
    world_ib_dirty_mask_ = kAllFrameSlotsMask;
}

void Dx12Device::update_world_vertex_slice(
    u32 first_vertex,
    std::span<const WorldVertexData> vertices
) {
    if (!has_world_ || vertices.empty() || first_vertex >= world_vb_cpu_.size()) {
        return;
    }
    const std::size_t avail = world_vb_cpu_.size() - static_cast<std::size_t>(first_vertex);
    const std::size_t count = std::min(vertices.size(), avail);
    std::memcpy(
        world_vb_cpu_.data() + first_vertex,
        vertices.data(),
        count * sizeof(WorldVertexData)
    );
    const u32 end_vertex = first_vertex + static_cast<u32>(count);
    for (u32 i = 0u; i < kFrameCount; ++i) {
        world_vb_dirty_min_[i] = std::min(world_vb_dirty_min_[i], first_vertex);
        world_vb_dirty_max_[i] = std::max(world_vb_dirty_max_[i], end_vertex);
    }
}

void Dx12Device::update_world_lightmap(const WorldTextureData& lightmap_atlas) {
    if (!has_world_ || lightmap_atlas.width == 0u ||
        lightmap_atlas.height == 0u || lightmap_atlas.rgba8.empty()) {
        return;
    }
    wait_idle();
    if (upload_rgba8_texture(lightmap_atlas, kSrvWorldLightmap, world_lightmap_tex_)) {
        has_world_lightmap_ = true;
    }
}

Result<bool> Dx12Device::upload_skybox(const std::array<WorldTextureData, 6>& faces) {
    wait_idle();
    has_skybox_ = false;
    for (u32 i = 0u; i < 6u; ++i) {
        skybox_textures_[i].Reset();
    }
    std::vector<ComPtr<ID3D12Resource>> sky_batch;
    if (!upload_rgba8_textures_batch(
            std::span<const WorldTextureData>(faces.data(), faces.size()),
            kSrvSkyboxBase, sky_batch, false) || sky_batch.size() != 6u) {
        return Error{"Failed to upload skybox face textures to DirectX 12"};
    }
    for (u32 i = 0u; i < 6u; ++i) {
        skybox_textures_[i] = std::move(sky_batch[i]);
    }
    has_skybox_ = true;
    return true;
}

Result<bool> Dx12Device::upload_sprites(const SpriteUploadData& sprites) {
    wait_idle();
    sprite_batches_.clear();
    sprite_textures_.clear();
    sprite_vb_.Reset();
    sprite_vertex_count_ = 0u;

    if (sprites.vertices.empty() || sprites.batches.empty()) {
        return true;
    }

    if (sprites.textures.size() > kMaxSpriteTextures) {
        core::log_warn(
            "RHI/DX12",
            "Sprite texture count (" + std::to_string(sprites.textures.size()) +
                ") exceeds SRV partition cap (" + std::to_string(kMaxSpriteTextures) + "); clamping."
        );
    }
    const std::size_t tex_count = std::min<std::size_t>(sprites.textures.size(), kMaxSpriteTextures);
    if (!upload_rgba8_textures_batch(
            std::span<const WorldTextureData>(sprites.textures.data(), tex_count),
            kSrvSpriteTexBase, sprite_textures_, false)) {
        return Error{"Failed to upload sprite textures to DirectX 12"};
    }

    const UINT64 byte_size = static_cast<UINT64>(sprites.vertices.size() * sizeof(SpriteVertexData));
    void* mapped = nullptr;
    if (!create_upload_buffer(byte_size, sprite_vb_, &mapped)) {
        return Error{"Failed to allocate DirectX 12 sprite vertex buffer"};
    }
    std::memcpy(mapped, sprites.vertices.data(), static_cast<std::size_t>(byte_size));
    sprite_vb_->Unmap(0u, nullptr);

    sprite_vertex_count_ = static_cast<u32>(sprites.vertices.size());
    sprite_batches_.assign(sprites.batches.begin(), sprites.batches.end());
    return true;
}

void Dx12Device::update_sprite_vertices(std::span<const SpriteVertexData> vertices) {
    if (!sprite_vb_ || vertices.empty() || vertices.size() > static_cast<std::size_t>(sprite_vertex_count_)) {
        return;
    }
    void* mapped = nullptr;
    const D3D12_RANGE read_none{0u, 0u};
    if (SUCCEEDED(sprite_vb_->Map(0u, &read_none, &mapped)) && mapped != nullptr) {
        std::memcpy(mapped, vertices.data(), vertices.size() * sizeof(SpriteVertexData));
        sprite_vb_->Unmap(0u, nullptr);
    }
}

Result<bool> Dx12Device::upload_hud_font(const WorldTextureData& atlas) {
    return upload_ui_texture(UiTextureSlot::Font, atlas);
}

Result<bool> Dx12Device::upload_ui_texture(UiTextureSlot slot, const WorldTextureData& texture) {
    const std::size_t slot_idx = static_cast<std::size_t>(slot);
    if (slot_idx >= kUiTextureSlotCount) {
        return Error{"Invalid UI texture slot"};
    }
    if (texture.width == 0u || texture.height == 0u || texture.rgba8.empty()) {
        return Error{"Empty UI texture data"};
    }

    wait_idle();
    ui_textures_[slot_idx].Reset();
    if (!upload_rgba8_texture(
            texture,
            kSrvUiTexBase + static_cast<u32>(slot_idx),
            ui_textures_[slot_idx])) {
        ui_texture_valid_[slot_idx] = false;
        return Error{"Failed to upload UI texture to DirectX 12"};
    }
    ui_texture_valid_[slot_idx] = true;
    return true;
}

void Dx12Device::update_hud_vertices(std::span<const HudVertexData> vertices) {
    if (vertices.empty()) {
        hud_cpu_vertices_.clear();
        hud_vertex_count_ = 0u;
        hud_vb_dirty_mask_ = 0u;
        return;
    }
    if (vertices.size() > hud_vb_capacity_) {
        wait_idle();
        const std::size_t new_cap = std::max<std::size_t>(vertices.size(), std::max<std::size_t>(hud_vb_capacity_ * 2u, 65536u));
        if (!ensure_upload_buffer_array(
                hud_vb_, hud_vb_mapped_, hud_vb_capacity_, new_cap, sizeof(HudVertexData))) {
            return;
        }
    }
    hud_cpu_vertices_.assign(vertices.begin(), vertices.end());
    hud_vertex_count_ = static_cast<u32>(hud_cpu_vertices_.size());
    hud_vb_dirty_mask_ = kAllFrameSlotsMask;
}

void Dx12Device::update_hud_batches(std::span<const HudDrawBatch> batches) {
    hud_batches_.assign(batches.begin(), batches.end());
}

Result<bool> Dx12Device::upload_viewmodel(const ViewmodelUploadData& vm) {
    wait_idle();
    has_viewmodel_ = false;
    vm_batches_.clear();
    vm_textures_.clear();
    vm_ib_.Reset();
    vm_cpu_vertices_.clear();
    vm_vb_dirty_mask_ = 0u;

    if (vm.vertices.empty() || vm.indices.empty() || vm.batches.empty()) {
        return true;
    }

    if (vm.textures.size() > kMaxVmTextures) {
        core::log_warn(
            "RHI/DX12",
            "Viewmodel texture count (" + std::to_string(vm.textures.size()) +
                ") exceeds SRV partition cap (" + std::to_string(kMaxVmTextures) + "); clamping."
        );
    }
    const std::size_t tex_count = std::min<std::size_t>(vm.textures.size(), kMaxVmTextures);
    if (!upload_rgba8_textures_batch(
            std::span<const WorldTextureData>(vm.textures.data(), tex_count),
            kSrvVmTexBase, vm_textures_, true)) {
        return Error{"Failed to upload viewmodel skin textures to DirectX 12"};
    }

    if (!ensure_upload_buffer_array(
            vm_vb_, vm_vb_mapped_, vm_vb_capacity_,
            vm.vertices.size(), sizeof(WorldVertexData))) {
        return Error{"Failed to allocate DirectX 12 viewmodel vertex buffers"};
    }
    vm_cpu_vertices_.assign(vm.vertices.begin(), vm.vertices.end());
    const std::size_t vb_bytes = vm_cpu_vertices_.size() * sizeof(WorldVertexData);
    for (u32 i = 0u; i < kFrameCount; ++i) {
        std::memcpy(vm_vb_mapped_[i], vm_cpu_vertices_.data(), vb_bytes);
    }

    const UINT64 ib_bytes = static_cast<UINT64>(vm.indices.size() * sizeof(u32));
    void* mapped_ib = nullptr;
    if (!create_upload_buffer(ib_bytes, vm_ib_, &mapped_ib)) {
        return Error{"Failed to allocate DirectX 12 viewmodel index buffer"};
    }
    std::memcpy(mapped_ib, vm.indices.data(), static_cast<std::size_t>(ib_bytes));
    vm_ib_->Unmap(0u, nullptr);
    vm_index_count_ = static_cast<u32>(vm.indices.size());

    vm_batches_.assign(vm.batches.begin(), vm.batches.end());
    has_viewmodel_ = true;
    return true;
}

void Dx12Device::update_viewmodel_vertices(std::span<const WorldVertexData> vertices) {
    if (!has_viewmodel_ || vertices.empty() || vm_vb_capacity_ == 0u) {
        return;
    }
    const std::size_t count = std::min(vertices.size(), vm_vb_capacity_);
    vm_cpu_vertices_.assign(vertices.begin(), vertices.begin() + static_cast<std::ptrdiff_t>(count));
    vm_vb_dirty_mask_ = kAllFrameSlotsMask;
}

Result<bool> Dx12Device::upload_dynamic_entity_textures(std::span<const WorldTextureData> textures) {
    wait_idle();
    dyn_ent_textures_.clear();
    if (textures.size() > kMaxDynEntTextures) {
        core::log_warn(
            "RHI/DX12",
            "Dynamic entity texture count (" + std::to_string(textures.size()) +
                ") exceeds SRV partition cap (" + std::to_string(kMaxDynEntTextures) + "); clamping."
        );
    }
    const std::size_t tex_count = std::min<std::size_t>(textures.size(), kMaxDynEntTextures);
    if (!upload_rgba8_textures_batch(
            std::span<const WorldTextureData>(textures.data(), tex_count),
            kSrvDynEntTexBase, dyn_ent_textures_, true)) {
        return Error{"Failed to upload dynamic entity textures to DirectX 12"};
    }
    return true;
}

void Dx12Device::update_dynamic_entities(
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
    if (vertices.size() > dyn_ent_vb_capacity_) {
        wait_idle();
        const std::size_t new_cap = std::max<std::size_t>(
            vertices.size(), std::max<std::size_t>(dyn_ent_vb_capacity_ * 2u, 262144u)
        );
        if (!ensure_upload_buffer_array(
                dyn_ent_vb_, dyn_ent_vb_mapped_, dyn_ent_vb_capacity_,
                new_cap, sizeof(WorldVertexData))) {
            return;
        }
    }
    dyn_ent_cpu_vertices_.assign(vertices.begin(), vertices.end());
    dyn_ent_batches_.assign(batches.begin(), batches.end());
    dyn_ent_vertex_count_ = static_cast<u32>(dyn_ent_cpu_vertices_.size());
    dyn_ent_vb_dirty_mask_ = kAllFrameSlotsMask;
}

void Dx12Device::update_dynamic_sprites(std::span<const SpriteVertexData> vertices) {
    if (vertices.empty()) {
        dyn_sprite_cpu_vertices_.clear();
        dyn_sprite_vertex_count_ = 0u;
        dyn_sprite_vb_dirty_mask_ = 0u;
        return;
    }
    if (vertices.size() > dyn_sprite_vb_capacity_) {
        wait_idle();
        const std::size_t new_cap = std::max<std::size_t>(
            vertices.size(), std::max<std::size_t>(dyn_sprite_vb_capacity_ * 2u, 8192u)
        );
        if (!ensure_upload_buffer_array(
                dyn_sprite_vb_, dyn_sprite_vb_mapped_, dyn_sprite_vb_capacity_,
                new_cap, sizeof(SpriteVertexData))) {
            return;
        }
    }
    dyn_sprite_cpu_vertices_.assign(vertices.begin(), vertices.end());
    dyn_sprite_vertex_count_ = static_cast<u32>(dyn_sprite_cpu_vertices_.size());
    dyn_sprite_vb_dirty_mask_ = kAllFrameSlotsMask;
}

void Dx12Device::update_decals(std::span<const WorldVertexData> vertices) {
    if (vertices.empty()) {
        decal_cpu_vertices_.clear();
        decal_vertex_count_ = 0u;
        decal_vb_dirty_mask_ = 0u;
        return;
    }
    if (vertices.size() > decal_vb_capacity_) {
        wait_idle();
        const std::size_t new_cap = std::max<std::size_t>(
            vertices.size(), std::max<std::size_t>(decal_vb_capacity_ * 2u, 256u * 6u)
        );
        if (!ensure_upload_buffer_array(
                decal_vb_, decal_vb_mapped_, decal_vb_capacity_,
                new_cap, sizeof(WorldVertexData))) {
            return;
        }
    }
    decal_cpu_vertices_.assign(vertices.begin(), vertices.end());
    decal_vertex_count_ = static_cast<u32>(decal_cpu_vertices_.size());
    decal_vb_dirty_mask_ = kAllFrameSlotsMask;
}

[[nodiscard]] bool Dx12Device::create_upload_buffer(
    UINT64 byte_size,
    ComPtr<ID3D12Resource>& out_res,
    void** out_mapped
) {
    const D3D12_HEAP_PROPERTIES hp = make_heap_props(D3D12_HEAP_TYPE_UPLOAD);
    const D3D12_RESOURCE_DESC bd = make_buffer_desc(std::max<UINT64>(byte_size, 256u));
    if (FAILED(device_->CreateCommittedResource(
            &hp, D3D12_HEAP_FLAG_NONE, &bd,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
            IID_PPV_ARGS(&out_res)))) {
        return false;
    }
    if (out_mapped != nullptr) {
        const D3D12_RANGE read_range{0u, 0u};
        if (FAILED(out_res->Map(0u, &read_range, out_mapped))) {
            out_res.Reset();
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool Dx12Device::ensure_upload_buffer_array(
    std::array<ComPtr<ID3D12Resource>, kFrameCount>& buffers,
    std::array<void*, kFrameCount>& mapped,
    std::size_t& capacity,
    std::size_t required_elements,
    std::size_t element_stride
) {
    if (required_elements <= capacity && buffers[0]) {
        return true;
    }
    unmap_buffer_array(buffers, mapped);
    capacity = 0u;
    const std::size_t alloc_count = std::max<std::size_t>(required_elements, 1u);
    const UINT64 byte_size = static_cast<UINT64>(alloc_count * element_stride);
    for (u32 i = 0u; i < kFrameCount; ++i) {
        if (!create_upload_buffer(byte_size, buffers[i], &mapped[i])) {
            unmap_buffer_array(buffers, mapped);
            return false;
        }
    }
    capacity = alloc_count;
    return true;
}

void Dx12Device::generate_rgba8_mip_level(
    const u8* prev_pixels,
    u32 prev_w,
    u32 prev_h,
    std::vector<u8>& out_pixels,
    u32& out_w,
    u32& out_h
) {
    out_w = std::max<u32>(prev_w >> 1u, 1u);
    out_h = std::max<u32>(prev_h >> 1u, 1u);
    out_pixels.resize(static_cast<std::size_t>(out_w) * static_cast<std::size_t>(out_h) * 4u);
    for (u32 y = 0u; y < out_h; ++y) {
        const u32 sy0 = std::min(y * 2u, prev_h - 1u);
        const u32 sy1 = std::min(y * 2u + 1u, prev_h - 1u);
        for (u32 x = 0u; x < out_w; ++x) {
            const u32 sx0 = std::min(x * 2u, prev_w - 1u);
            const u32 sx1 = std::min(x * 2u + 1u, prev_w - 1u);
            const u8* p00 = prev_pixels + (static_cast<std::size_t>(sy0) * prev_w + sx0) * 4u;
            const u8* p10 = prev_pixels + (static_cast<std::size_t>(sy0) * prev_w + sx1) * 4u;
            const u8* p01 = prev_pixels + (static_cast<std::size_t>(sy1) * prev_w + sx0) * 4u;
            const u8* p11 = prev_pixels + (static_cast<std::size_t>(sy1) * prev_w + sx1) * 4u;
            u8* dst = out_pixels.data() + (static_cast<std::size_t>(y) * out_w + x) * 4u;
            for (u32 c = 0u; c < 4u; ++c) {
                dst[c] = static_cast<u8>((static_cast<u32>(p00[c]) + p10[c] + p01[c] + p11[c] + 2u) >> 2u);
            }
        }
    }
}

[[nodiscard]] bool Dx12Device::encode_rgba8_texture_upload(
    const WorldTextureData& tex,
    u32 srv_slot,
    bool generate_mips,
    ComPtr<ID3D12Resource>& out_texture,
    ComPtr<ID3D12Resource>& out_staging,
    ID3D12GraphicsCommandList* cmd_list
) {
    static constexpr std::array<u8, 4> kFallbackPixel = {255u, 255u, 255u, 255u};
    u32 w = tex.width;
    u32 h = tex.height;
    const u8* src_pixels = tex.rgba8.data();
    bool valid_tex = (w > 0u && h > 0u && src_pixels != nullptr);
    if (valid_tex) {
        const u64 w64 = static_cast<u64>(w);
        const u64 h64 = static_cast<u64>(h);
        if (w64 > (std::numeric_limits<u64>::max)() / 4u ||
            h64 > ((std::numeric_limits<u64>::max)() / 4u) / w64) {
            valid_tex = false;
        } else {
            const u64 needed_bytes = w64 * h64 * 4u;
            if (static_cast<u64>(tex.rgba8.size()) < needed_bytes) {
                valid_tex = false;
            }
        }
    }
    if (!valid_tex) {
        w = 1u;
        h = 1u;
        src_pixels = kFallbackPixel.data();
    }

    const u32 max_dim = std::max(w, h);
    const u32 mip_levels = (generate_mips && max_dim > 1u)
        ? static_cast<u32>(std::floor(std::log2(static_cast<double>(max_dim)))) + 1u
        : 1u;

    const D3D12_HEAP_PROPERTIES default_hp = make_heap_props(D3D12_HEAP_TYPE_DEFAULT);
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Alignment = 0u;
    td.Width = w;
    td.Height = h;
    td.DepthOrArraySize = 1u;
    td.MipLevels = static_cast<UINT16>(mip_levels);
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1u;
    td.SampleDesc.Quality = 0u;
    td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    td.Flags = D3D12_RESOURCE_FLAG_NONE;

    if (FAILED(device_->CreateCommittedResource(
            &default_hp, D3D12_HEAP_FLAG_NONE, &td,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            IID_PPV_ARGS(&out_texture)))) {
        return false;
    }

    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(mip_levels);
    std::vector<UINT> num_rows(mip_levels, 0u);
    std::vector<UINT64> row_sizes(mip_levels, 0u);
    UINT64 total_upload_size = 0u;
    device_->GetCopyableFootprints(
        &td,
        0u,
        mip_levels,
        0u,
        footprints.data(),
        num_rows.data(),
        row_sizes.data(),
        &total_upload_size
    );
    if (total_upload_size == 0u) {
        out_texture.Reset();
        return false;
    }

    void* mapped = nullptr;
    if (!create_upload_buffer(total_upload_size, out_staging, &mapped)) {
        out_texture.Reset();
        return false;
    }

    auto* dst_base = static_cast<u8*>(mapped);
    std::vector<u8> mip_prev;
    std::vector<u8> mip_curr;
    const u8* cur_src = src_pixels;
    u32 cur_w = w;
    u32 cur_h = h;

    for (u32 m = 0u; m < mip_levels; ++m) {
        if (m > 0u) {
            generate_rgba8_mip_level(cur_src, cur_w, cur_h, mip_curr, cur_w, cur_h);
            mip_prev.swap(mip_curr);
            cur_src = mip_prev.data();
        }
        const auto& fp = footprints[m];
        const UINT64 src_row_bytes = static_cast<UINT64>(cur_w) * 4u;
        const UINT64 copy_bytes = std::min<UINT64>(src_row_bytes, row_sizes[m]);
        const UINT rows_to_copy = std::min<UINT>(num_rows[m], cur_h);
        u8* dst_bytes = dst_base + static_cast<std::size_t>(fp.Offset);
        for (UINT row = 0u; row < rows_to_copy; ++row) {
            u8* dst_row = dst_bytes + static_cast<std::size_t>(row) * static_cast<std::size_t>(fp.Footprint.RowPitch);
            std::memcpy(
                dst_row,
                cur_src + static_cast<std::size_t>(row) * static_cast<std::size_t>(src_row_bytes),
                static_cast<std::size_t>(copy_bytes)
            );
            if (fp.Footprint.RowPitch > copy_bytes) {
                std::memset(
                    dst_row + static_cast<std::size_t>(copy_bytes),
                    0,
                    static_cast<std::size_t>(fp.Footprint.RowPitch - copy_bytes)
                );
            }
        }

        D3D12_TEXTURE_COPY_LOCATION dst_loc{};
        dst_loc.pResource = out_texture.Get();
        dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst_loc.SubresourceIndex = m;

        D3D12_TEXTURE_COPY_LOCATION src_loc{};
        src_loc.pResource = out_staging.Get();
        src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src_loc.PlacedFootprint = fp;

        cmd_list->CopyTextureRegion(&dst_loc, 0u, 0u, 0u, &src_loc, nullptr);
    }
    out_staging->Unmap(0u, nullptr);

    const D3D12_RESOURCE_BARRIER barrier = make_transition_barrier(
        out_texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE
    );
    cmd_list->ResourceBarrier(1u, &barrier);

    D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
    srv_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv_desc.Texture2D.MostDetailedMip = 0u;
    srv_desc.Texture2D.MipLevels = mip_levels;
    srv_desc.Texture2D.PlaneSlice = 0u;
    srv_desc.Texture2D.ResourceMinLODClamp = 0.0f;

    device_->CreateShaderResourceView(out_texture.Get(), &srv_desc, get_srv_cpu_handle(srv_slot));
    return true;
}

[[nodiscard]] bool Dx12Device::upload_rgba8_textures_batch(
    std::span<const WorldTextureData> textures,
    u32 srv_base,
    std::vector<ComPtr<ID3D12Resource>>& out_textures,
    bool generate_mips
) {
    out_textures.clear();
    if (textures.empty()) {
        return true;
    }
    if (FAILED(upload_allocator_->Reset()) ||
        FAILED(upload_cmd_list_->Reset(upload_allocator_.Get(), nullptr))) {
        return false;
    }
    out_textures.resize(textures.size());
    std::vector<ComPtr<ID3D12Resource>> staging_buffers(textures.size());
    for (std::size_t i = 0u; i < textures.size(); ++i) {
        if (!encode_rgba8_texture_upload(
                textures[i],
                srv_base + static_cast<u32>(i),
                generate_mips,
                out_textures[i],
                staging_buffers[i],
                upload_cmd_list_.Get())) {
            upload_cmd_list_->Close();
            out_textures.clear();
            return false;
        }
    }
    if (FAILED(upload_cmd_list_->Close())) {
        out_textures.clear();
        return false;
    }
    ID3D12CommandList* lists[1] = {upload_cmd_list_.Get()};
    command_queue_->ExecuteCommandLists(1u, lists);
    wait_idle();
    return true;
}

[[nodiscard]] bool Dx12Device::upload_rgba8_texture(
    const WorldTextureData& tex,
    u32 srv_slot,
    ComPtr<ID3D12Resource>& out_texture,
    bool generate_mips
) {
    if (FAILED(upload_allocator_->Reset()) ||
        FAILED(upload_cmd_list_->Reset(upload_allocator_.Get(), nullptr))) {
        return false;
    }
    ComPtr<ID3D12Resource> staging;
    if (!encode_rgba8_texture_upload(
            tex, srv_slot, generate_mips, out_texture, staging, upload_cmd_list_.Get())) {
        upload_cmd_list_->Close();
        return false;
    }
    if (FAILED(upload_cmd_list_->Close())) {
        out_texture.Reset();
        return false;
    }
    ID3D12CommandList* lists[1] = {upload_cmd_list_.Get()};
    command_queue_->ExecuteCommandLists(1u, lists);
    wait_idle();
    return true;
}

void Dx12Device::flush_frame_buffers(u32 slot) {
    const u32 slot_bit = 1u << slot;

    // World vertex slice updates
    if (has_world_ && world_vb_mapped_[slot] != nullptr &&
        world_vb_dirty_min_[slot] < world_vb_dirty_max_[slot]) {
        const u32 first = world_vb_dirty_min_[slot];
        const u32 end = std::min<u32>(world_vb_dirty_max_[slot], static_cast<u32>(world_vb_cpu_.size()));
        if (first < end) {
            auto* dst = static_cast<WorldVertexData*>(world_vb_mapped_[slot]);
            std::memcpy(
                dst + first,
                world_vb_cpu_.data() + first,
                static_cast<std::size_t>(end - first) * sizeof(WorldVertexData)
            );
        }
        world_vb_dirty_min_[slot] = std::numeric_limits<u32>::max();
        world_vb_dirty_max_[slot] = 0u;
    }

    // World index updates
    if (has_world_ && (world_ib_dirty_mask_ & slot_bit) != 0u && world_ib_mapped_[slot] != nullptr) {
        if (!world_ib_cpu_.empty()) {
            std::memcpy(
                world_ib_mapped_[slot],
                world_ib_cpu_.data(),
                world_ib_cpu_.size() * sizeof(u32)
            );
        }
        world_ib_dirty_mask_ &= ~slot_bit;
    }

    // Dynamic entity vertices
    if ((dyn_ent_vb_dirty_mask_ & slot_bit) != 0u && dyn_ent_vb_mapped_[slot] != nullptr) {
        if (!dyn_ent_cpu_vertices_.empty()) {
            std::memcpy(
                dyn_ent_vb_mapped_[slot],
                dyn_ent_cpu_vertices_.data(),
                dyn_ent_cpu_vertices_.size() * sizeof(WorldVertexData)
            );
        }
        dyn_ent_vb_dirty_mask_ &= ~slot_bit;
    }

    // Viewmodel vertices
    if (has_viewmodel_ && (vm_vb_dirty_mask_ & slot_bit) != 0u && vm_vb_mapped_[slot] != nullptr) {
        if (!vm_cpu_vertices_.empty()) {
            std::memcpy(
                vm_vb_mapped_[slot],
                vm_cpu_vertices_.data(),
                vm_cpu_vertices_.size() * sizeof(WorldVertexData)
            );
        }
        vm_vb_dirty_mask_ &= ~slot_bit;
    }

    // Dynamic sprite vertices
    if ((dyn_sprite_vb_dirty_mask_ & slot_bit) != 0u && dyn_sprite_vb_mapped_[slot] != nullptr) {
        if (!dyn_sprite_cpu_vertices_.empty()) {
            std::memcpy(
                dyn_sprite_vb_mapped_[slot],
                dyn_sprite_cpu_vertices_.data(),
                dyn_sprite_cpu_vertices_.size() * sizeof(SpriteVertexData)
            );
        }
        dyn_sprite_vb_dirty_mask_ &= ~slot_bit;
    }

    // Decal vertices
    if ((decal_vb_dirty_mask_ & slot_bit) != 0u && decal_vb_mapped_[slot] != nullptr) {
        if (!decal_cpu_vertices_.empty()) {
            std::memcpy(
                decal_vb_mapped_[slot],
                decal_cpu_vertices_.data(),
                decal_cpu_vertices_.size() * sizeof(WorldVertexData)
            );
        }
        decal_vb_dirty_mask_ &= ~slot_bit;
    }

    // HUD vertices
    if ((hud_vb_dirty_mask_ & slot_bit) != 0u && hud_vb_mapped_[slot] != nullptr) {
        if (!hud_cpu_vertices_.empty()) {
            std::memcpy(
                hud_vb_mapped_[slot],
                hud_cpu_vertices_.data(),
                hud_cpu_vertices_.size() * sizeof(HudVertexData)
            );
        }
        hud_vb_dirty_mask_ &= ~slot_bit;
    }
}

} // namespace gsr::rhi::dx12_detail

#endif
