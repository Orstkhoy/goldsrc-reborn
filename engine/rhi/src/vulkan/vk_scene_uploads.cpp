#include "vulkan/vk_device_internal.hpp"

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN

namespace gsr::rhi::vk_detail {

Result<bool> VulkanDevice::upload_hud_font(const WorldTextureData& atlas) {
    return upload_ui_texture(UiTextureSlot::Font, atlas);
}

Result<bool> VulkanDevice::upload_ui_texture(UiTextureSlot slot, const WorldTextureData& texture) {
    const std::size_t slot_idx = static_cast<std::size_t>(slot);
    if (slot_idx >= kUiTextureSlotCount) {
        return Error{"Invalid UI texture slot"};
    }
    if (texture.width == 0 || texture.height == 0 || texture.rgba8.empty()) {
        return Error{"Empty UI texture data"};
    }
    if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE || single_tex_desc_layout_ == VK_NULL_HANDLE) {
        return true;
    }

    wait_idle();
    if (!ensure_hud_base_resources()) {
        return Error{"Failed to initialize 2D HUD Vulkan resources"};
    }

    GpuTexture new_tex{};
    if (!upload_rgba8_texture(texture, new_tex)) {
        return Error{"Failed to upload 2D UI texture"};
    }

    destroy_gpu_texture(ui_textures_[slot_idx]);
    ui_textures_[slot_idx] = new_tex;

    VkDescriptorImageInfo img_info{lightmap_sampler_, ui_textures_[slot_idx].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = ui_desc_sets_[slot_idx];
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &img_info;
    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    return true;
}

void VulkanDevice::update_hud_vertices(std::span<const HudVertexData> vertices) {
    if (hud_vb_capacity_ == 0) {
        hud_cpu_vertices_.clear();
        hud_vertex_count_ = 0;
        hud_vb_dirty_mask_ = 0u;
        return;
    }
    const std::size_t count = std::min(vertices.size(), hud_vb_capacity_);
    hud_cpu_vertices_.assign(vertices.begin(), vertices.begin() + static_cast<std::ptrdiff_t>(count));
    hud_vertex_count_ = static_cast<u32>(count);
    hud_vb_dirty_mask_ = (count > 0) ? kAllFrameSlotsMask : 0u;
}

void VulkanDevice::update_hud_batches(std::span<const HudDrawBatch> batches) {
    hud_batches_.assign(batches.begin(), batches.end());
}

Result<bool> VulkanDevice::upload_viewmodel(const ViewmodelUploadData& vm) {
    if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE || world_desc_layout_ == VK_NULL_HANDLE) {
        return true;
    }
    wait_idle();
    destroy_viewmodel_resources();

    if (vm.vertices.empty() || vm.indices.empty() || vm.textures.empty()) {
        return true;
    }

    const VkMemoryPropertyFlags host_flags =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const VkDeviceSize vb_size = static_cast<VkDeviceSize>(vm.vertices.size() * sizeof(WorldVertexData));
    const VkDeviceSize ib_size = static_cast<VkDeviceSize>(vm.indices.size() * sizeof(u32));

    for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
        if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, vm_vb_[i], vm_vb_mem_[i]) ||
            vkMapMemory(device_, vm_vb_mem_[i], 0, vb_size, 0, &vm_vb_mapped_[i]) != VK_SUCCESS) {
            destroy_viewmodel_resources();
            return Error{"Failed to allocate viewmodel vertex buffer"};
        }
        std::memcpy(vm_vb_mapped_[i], vm.vertices.data(), static_cast<std::size_t>(vb_size));
    }
    vm_vb_capacity_ = vm.vertices.size();
    vm_cpu_vertices_.assign(vm.vertices.begin(), vm.vertices.end());
    vm_vb_dirty_mask_ = 0u;

    if (!create_buffer(ib_size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, host_flags, vm_ib_, vm_ib_mem_)) {
        destroy_viewmodel_resources();
        return Error{"Failed to allocate viewmodel index buffer"};
    }
    void* ib_map = nullptr;
    if (vkMapMemory(device_, vm_ib_mem_, 0, ib_size, 0, &ib_map) != VK_SUCCESS) {
        destroy_viewmodel_resources();
        return Error{"Failed to map viewmodel index buffer"};
    }
    std::memcpy(ib_map, vm.indices.data(), static_cast<std::size_t>(ib_size));
    vkUnmapMemory(device_, vm_ib_mem_);
    vm_index_count_ = static_cast<u32>(vm.indices.size());

    // 4x4 white fallback lightmap for binding 1
    static constexpr std::array<u8, 64> kWhite4x4 = {
        255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
        255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
        255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
        255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255
    };
    if (!upload_rgba8_texture(WorldTextureData{4, 4, kWhite4x4}, vm_white_tex_)) {
        destroy_viewmodel_resources();
        return Error{"Failed to upload viewmodel white texture"};
    }

    if (!create_texture_images_batch(vm.textures, true, vm_textures_)) {
        destroy_viewmodel_resources();
        return Error{"Failed to upload viewmodel skin textures"};
    }

    const u32 tex_count = static_cast<u32>(vm_textures_.size());
    VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, tex_count * 2u};
    VkDescriptorPoolCreateInfo pool_ci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, tex_count, 1, &pool_size};
    if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &vm_desc_pool_) != VK_SUCCESS) {
        destroy_viewmodel_resources();
        return Error{"Failed to create viewmodel descriptor pool"};
    }

    std::vector<VkDescriptorSetLayout> layouts(tex_count, world_desc_layout_);
    VkDescriptorSetAllocateInfo alloc_i{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, vm_desc_pool_, tex_count, layouts.data()};
    vm_desc_sets_.resize(tex_count, VK_NULL_HANDLE);
    if (vkAllocateDescriptorSets(device_, &alloc_i, vm_desc_sets_.data()) != VK_SUCCESS) {
        destroy_viewmodel_resources();
        return Error{"Failed to allocate viewmodel descriptor sets"};
    }

    for (u32 i = 0; i < tex_count; ++i) {
        VkDescriptorImageInfo diff_i{diffuse_sampler_, vm_textures_[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo lm_i{lightmap_sampler_, vm_white_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        std::array<VkWriteDescriptorSet, 2> w{};
        w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, vm_desc_sets_[i], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &diff_i, nullptr, nullptr};
        w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, vm_desc_sets_[i], 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &lm_i, nullptr, nullptr};
        vkUpdateDescriptorSets(device_, 2, w.data(), 0, nullptr);
    }

    vm_batches_.assign(vm.batches.begin(), vm.batches.end());
    has_viewmodel_ = true;
    return true;
}

void VulkanDevice::update_viewmodel_vertices(std::span<const WorldVertexData> vertices) {
    if (!has_viewmodel_ || vm_vb_capacity_ == 0 || vertices.empty()) {
        return;
    }
    const std::size_t n = std::min(vertices.size(), vm_vb_capacity_);
    if (vm_cpu_vertices_.size() < n) {
        vm_cpu_vertices_.resize(n);
    }
    std::memcpy(vm_cpu_vertices_.data(), vertices.data(), n * sizeof(WorldVertexData));
    vm_vb_dirty_mask_ = kAllFrameSlotsMask;
}

Result<bool> VulkanDevice::upload_dynamic_entity_textures(std::span<const WorldTextureData> textures) {
    if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE || world_desc_layout_ == VK_NULL_HANDLE) {
        return true;
    }
    wait_idle();
    destroy_dynamic_entity_model_textures();
    if (textures.empty()) {
        return true;
    }

    static constexpr std::array<u8, 64> kWhite4x4 = {
        255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
        255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
        255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
        255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255
    };
    if (dyn_ent_white_tex_.image == VK_NULL_HANDLE) {
        if (!upload_rgba8_texture(WorldTextureData{4, 4, kWhite4x4}, dyn_ent_white_tex_)) {
            return Error{"Failed to upload dynamic entity white lightmap"};
        }
    }

    if (!create_texture_images_batch(textures, true, dyn_ent_model_textures_)) {
        destroy_dynamic_entity_model_textures();
        return Error{"Failed to upload player MDL textures"};
    }

    const u32 tex_count = static_cast<u32>(dyn_ent_model_textures_.size());
    VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, tex_count * 2u};
    VkDescriptorPoolCreateInfo pool_ci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, tex_count, 1u, &pool_size};
    if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &dyn_ent_model_desc_pool_) != VK_SUCCESS) {
        destroy_dynamic_entity_model_textures();
        return Error{"Failed to create player MDL descriptor pool"};
    }
    std::vector<VkDescriptorSetLayout> layouts(tex_count, world_desc_layout_);
    VkDescriptorSetAllocateInfo alloc_i{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dyn_ent_model_desc_pool_, tex_count, layouts.data()};
    dyn_ent_model_desc_sets_.resize(tex_count, VK_NULL_HANDLE);
    if (vkAllocateDescriptorSets(device_, &alloc_i, dyn_ent_model_desc_sets_.data()) != VK_SUCCESS) {
        destroy_dynamic_entity_model_textures();
        return Error{"Failed to allocate player MDL descriptor sets"};
    }
    for (u32 i = 0; i < tex_count; ++i) {
        VkDescriptorImageInfo diff_i{diffuse_sampler_, dyn_ent_model_textures_[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo lm_i{lightmap_sampler_, dyn_ent_white_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        std::array<VkWriteDescriptorSet, 2> w{};
        w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dyn_ent_model_desc_sets_[i], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &diff_i, nullptr, nullptr};
        w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dyn_ent_model_desc_sets_[i], 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &lm_i, nullptr, nullptr};
        vkUpdateDescriptorSets(device_, 2, w.data(), 0, nullptr);
    }
    return true;
}

void VulkanDevice::update_dynamic_entities(
    std::span<const WorldVertexData> vertices,
    std::span<const WorldBatchData> batches
) {
    if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE || world_desc_layout_ == VK_NULL_HANDLE) {
        return;
    }
    if (vertices.empty()) {
        dyn_ent_cpu_vertices_.clear();
        dyn_ent_vertex_count_ = 0;
        dyn_ent_batches_.clear();
        rt_dyn_ent_verts_synced_ = false;
        if (rt_config_.mode != RayTracingMode::Off && rt_ctx_.is_rt_supported()) {
            rt_ctx_.upload_dynamic_entity_vertices({});
            rt_dyn_ent_verts_synced_ = true;
        }
        return;
    }

    // Lazily initialize double-buffered dynamic entity VB + procedural HEV fallback texture
    if (dyn_ent_vb_[0] == VK_NULL_HANDLE) {
        constexpr std::size_t kMaxDynVerts = 262144u;
        const VkDeviceSize vb_size = static_cast<VkDeviceSize>(kMaxDynVerts * sizeof(WorldVertexData));
        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, dyn_ent_vb_[i], dyn_ent_vb_mem_[i]) ||
                vkMapMemory(device_, dyn_ent_vb_mem_[i], 0, vb_size, 0, &dyn_ent_vb_mapped_[i]) != VK_SUCCESS) {
                wait_idle();
                destroy_dynamic_entity_resources();
                return;
            }
        }
        dyn_ent_vb_capacity_ = kMaxDynVerts;

        std::vector<u8> skin(64u * 16u * 4u, 255u);
        for (u32 y = 0; y < 16u; ++y) {
            for (u32 x = 0; x < 64u; ++x) {
                u8 r = 224, g = 122, b = 20;
                if (x >= 16 && x < 32) { r = 42; g = 46; b = 54; }
                else if (x >= 32 && x < 48) { r = 64; g = 210; b = 235; }
                else if (x >= 48) { r = 136; g = 144; b = 156; }
                const std::size_t idx = (static_cast<std::size_t>(y) * 64u + x) * 4u;
                skin[idx + 0] = r; skin[idx + 1] = g; skin[idx + 2] = b; skin[idx + 3] = 255u;
            }
        }
        static constexpr std::array<u8, 64> kWhite4x4 = {
            255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
            255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
            255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
            255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255
        };
        if (!upload_rgba8_texture(WorldTextureData{64, 16, skin}, dyn_ent_tex_) ||
            (dyn_ent_white_tex_.image == VK_NULL_HANDLE &&
             !upload_rgba8_texture(WorldTextureData{4, 4, kWhite4x4}, dyn_ent_white_tex_))) {
            wait_idle();
            destroy_dynamic_entity_resources();
            return;
        }

        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2u};
        VkDescriptorPoolCreateInfo pool_ci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1u, 1u, &pool_size};
        if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &dyn_ent_desc_pool_) != VK_SUCCESS) {
            wait_idle();
            destroy_dynamic_entity_resources();
            return;
        }
        VkDescriptorSetAllocateInfo alloc_i{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dyn_ent_desc_pool_, 1u, &world_desc_layout_};
        if (vkAllocateDescriptorSets(device_, &alloc_i, &dyn_ent_desc_set_) != VK_SUCCESS) {
            wait_idle();
            destroy_dynamic_entity_resources();
            return;
        }
        VkDescriptorImageInfo diff_i{diffuse_sampler_, dyn_ent_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo lm_i{lightmap_sampler_, dyn_ent_white_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        std::array<VkWriteDescriptorSet, 2> w{};
        w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dyn_ent_desc_set_, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &diff_i, nullptr, nullptr};
        w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dyn_ent_desc_set_, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &lm_i, nullptr, nullptr};
        vkUpdateDescriptorSets(device_, 2, w.data(), 0, nullptr);
    }

    const std::size_t n = std::min(vertices.size(), dyn_ent_vb_capacity_);
    dyn_ent_cpu_vertices_.assign(vertices.begin(), vertices.begin() + static_cast<std::ptrdiff_t>(n));
    dyn_ent_batches_.assign(batches.begin(), batches.end());
    dyn_ent_vertex_count_ = static_cast<u32>(n);
    dyn_ent_vb_dirty_mask_ = kAllFrameSlotsMask;
    rt_dyn_ent_verts_synced_ = false;
    if (rt_config_.mode != RayTracingMode::Off && rt_ctx_.is_rt_supported()) {
        rt_ctx_.upload_dynamic_entity_vertices(dyn_ent_cpu_vertices_);
        rt_dyn_ent_verts_synced_ = true;
    }
}

void VulkanDevice::update_dynamic_sprites(std::span<const SpriteVertexData> vertices) {
    if (vertices.empty()) {
        dyn_sprite_cpu_vertices_.clear();
        dyn_sprite_vertex_count_ = 0;
        dyn_sprite_vb_dirty_mask_ = 0u;
        return;
    }
    if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE || single_tex_desc_layout_ == VK_NULL_HANDLE) {
        return;
    }
    if (dyn_sprite_vb_[0] == VK_NULL_HANDLE) {
        constexpr std::size_t kMaxDynSprites = 8192u;
        const VkDeviceSize vb_size = static_cast<VkDeviceSize>(kMaxDynSprites * sizeof(SpriteVertexData));
        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags,
                               dyn_sprite_vb_[i], dyn_sprite_vb_mem_[i]) ||
                vkMapMemory(device_, dyn_sprite_vb_mem_[i], 0, vb_size, 0, &dyn_sprite_vb_mapped_[i]) != VK_SUCCESS) {
                wait_idle();
                destroy_dynamic_sprite_resources();
                return;
            }
        }
        dyn_sprite_vb_capacity_ = kMaxDynSprites;

        // 32x32 procedural radial glow texture for impact sparks
        constexpr u32 kSz = 32u;
        std::vector<u8> rgba(kSz * kSz * 4u, 0u);
        for (u32 y = 0; y < kSz; ++y) {
            for (u32 x = 0; x < kSz; ++x) {
                const f32 nx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                const f32 ny = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                const f32 r = std::sqrt(nx * nx + ny * ny);
                const f32 falloff = std::pow(std::clamp(1.0f - r, 0.0f, 1.0f), 1.8f);
                const u8 v = static_cast<u8>(std::clamp(falloff * 255.0f, 0.0f, 255.0f));
                const std::size_t o = (static_cast<std::size_t>(y) * kSz + x) * 4u;
                rgba[o + 0] = 255u;
                rgba[o + 1] = 255u;
                rgba[o + 2] = 255u;
                rgba[o + 3] = v;
            }
        }
        if (!upload_rgba8_texture(WorldTextureData{kSz, kSz, rgba}, dyn_sprite_glow_tex_)) {
            wait_idle();
            destroy_dynamic_sprite_resources();
            return;
        }
        VkDescriptorPoolSize pool_sz{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u};
        VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1u, 1u, &pool_sz};
        if (vkCreateDescriptorPool(device_, &pci, nullptr, &dyn_sprite_desc_pool_) != VK_SUCCESS) {
            wait_idle();
            destroy_dynamic_sprite_resources();
            return;
        }
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dyn_sprite_desc_pool_, 1u, &single_tex_desc_layout_};
        if (vkAllocateDescriptorSets(device_, &ai, &dyn_sprite_desc_set_) != VK_SUCCESS) {
            wait_idle();
            destroy_dynamic_sprite_resources();
            return;
        }
        VkDescriptorImageInfo img_i{lightmap_sampler_, dyn_sprite_glow_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dyn_sprite_desc_set_, 0, 0, 1,
                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_i, nullptr, nullptr};
        vkUpdateDescriptorSets(device_, 1u, &w, 0u, nullptr);
    }

    const std::size_t count = std::min(vertices.size(), dyn_sprite_vb_capacity_);
    dyn_sprite_cpu_vertices_.assign(vertices.begin(), vertices.begin() + static_cast<std::ptrdiff_t>(count));
    dyn_sprite_vertex_count_ = static_cast<u32>(count);
    dyn_sprite_vb_dirty_mask_ = (count > 0u) ? kAllFrameSlotsMask : 0u;
}

void VulkanDevice::update_decals(std::span<const WorldVertexData> vertices) {
    if (vertices.empty()) {
        decal_cpu_vertices_.clear();
        decal_vertex_count_ = 0;
        decal_vb_dirty_mask_ = 0u;
        return;
    }
    if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE || world_desc_layout_ == VK_NULL_HANDLE) {
        return;
    }
    if (decal_vb_[0] == VK_NULL_HANDLE) {
        constexpr std::size_t kMaxDecalVerts = 512u * 6u;
        const VkDeviceSize vb_size = static_cast<VkDeviceSize>(kMaxDecalVerts * sizeof(WorldVertexData));
        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags,
                               decal_vb_[i], decal_vb_mem_[i]) ||
                vkMapMemory(device_, decal_vb_mem_[i], 0, vb_size, 0, &decal_vb_mapped_[i]) != VK_SUCCESS) {
                wait_idle();
                destroy_decal_resources();
                return;
            }
        }
        decal_vb_capacity_ = kMaxDecalVerts;

        u32 decal_w = 0u, decal_h = 0u;
        const std::vector<u8> rgba = build_procedural_decal_atlas_rgba8(decal_w, decal_h);
        const std::array<u8, 4> white = {255u, 255u, 255u, 255u};
        if (!upload_rgba8_texture(WorldTextureData{decal_w, decal_h, rgba}, decal_tex_) ||
            !upload_rgba8_texture(WorldTextureData{1u, 1u, white}, decal_white_tex_)) {
            wait_idle();
            destroy_decal_resources();
            return;
        }
        VkDescriptorPoolSize pool_sz{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2u};
        VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1u, 1u, &pool_sz};
        if (vkCreateDescriptorPool(device_, &pci, nullptr, &decal_desc_pool_) != VK_SUCCESS) {
            wait_idle();
            destroy_decal_resources();
            return;
        }
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, decal_desc_pool_, 1u, &world_desc_layout_};
        if (vkAllocateDescriptorSets(device_, &ai, &decal_desc_set_) != VK_SUCCESS) {
            wait_idle();
            destroy_decal_resources();
            return;
        }
        VkDescriptorImageInfo diff_i{lightmap_sampler_, decal_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo lm_i{lightmap_sampler_, decal_white_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        std::array<VkWriteDescriptorSet, 2> w{};
        w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, decal_desc_set_, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &diff_i, nullptr, nullptr};
        w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, decal_desc_set_, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &lm_i, nullptr, nullptr};
        vkUpdateDescriptorSets(device_, static_cast<u32>(w.size()), w.data(), 0u, nullptr);
    }

    const std::size_t count = std::min(vertices.size(), decal_vb_capacity_);
    decal_cpu_vertices_.assign(vertices.begin(), vertices.begin() + static_cast<std::ptrdiff_t>(count));
    decal_vertex_count_ = static_cast<u32>(count);
    decal_vb_dirty_mask_ = (count > 0u) ? kAllFrameSlotsMask : 0u;
}

Result<bool> VulkanDevice::upload_world(const WorldUploadData& world) {
    if (rt_ctx_.is_rt_supported() && !world.vertices.empty()) {
        // Keep CPU mirror so r_rt_mode == 0 spends zero RT GPU VRAM; upload lazily when RT activates.
        world_vb_cpu_.assign(world.vertices.begin(), world.vertices.end());
        rt_world_verts_synced_ = false;
        if (rt_config_.mode != RayTracingMode::Off) {
            rt_ctx_.upload_world_vertices(world_vb_cpu_);
            rt_world_verts_synced_ = true;
        }
    }
    if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE) {
        return true;
    }
    if (world.vertices.empty() || world.indices.empty() || world.textures.empty()) {
        return Error{"World upload data is empty"};
    }

    wait_idle();
    destroy_world_resources();

    const VkMemoryPropertyFlags host_flags =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const VkMemoryPropertyFlags unified_flags =
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

    const VkDeviceSize vb_size = static_cast<VkDeviceSize>(world.vertices.size() * sizeof(WorldVertexData));
    const VkDeviceSize ib_size = static_cast<VkDeviceSize>(world.indices.size() * sizeof(u32));

    // Fast path 1: Unified / ReBAR DEVICE_LOCAL + HOST_VISIBLE VRAM (zero staging copy overhead on iGPUs, Android & ReBAR!)
    bool vb_unified = true;
    for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
        if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, unified_flags, world_vb_[i], world_vb_mem_[i]) ||
            vkMapMemory(device_, world_vb_mem_[i], 0, vb_size, 0, &world_vb_mapped_[i]) != VK_SUCCESS) {
            vb_unified = false;
            for (u32 j = 0; j < kMaxFramesInFlight; ++j) {
                if (world_vb_mapped_[j] != nullptr && world_vb_mem_[j] != VK_NULL_HANDLE) { vkUnmapMemory(device_, world_vb_mem_[j]); world_vb_mapped_[j] = nullptr; }
                if (world_vb_[j] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_vb_[j], nullptr); world_vb_[j] = VK_NULL_HANDLE; }
                if (world_vb_mem_[j] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_vb_mem_[j], nullptr); world_vb_mem_[j] = VK_NULL_HANDLE; }
            }
            break;
        }
        std::memcpy(world_vb_mapped_[i], world.vertices.data(), static_cast<std::size_t>(vb_size));
    }

    // Fast path 2: Pure DEVICE_LOCAL VRAM for discrete GPUs without ReBAR; fallback to HOST_VISIBLE.
    bool vb_device_local = !vb_unified;
    for (u32 i = 0; vb_device_local && i < kMaxFramesInFlight; ++i) {
        if (!create_buffer(
                vb_size,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                world_vb_[i],
                world_vb_mem_[i])) {
            vb_device_local = false;
            for (u32 j = 0; j < kMaxFramesInFlight; ++j) {
                if (world_vb_[j] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_vb_[j], nullptr); world_vb_[j] = VK_NULL_HANDLE; }
                if (world_vb_mem_[j] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_vb_mem_[j], nullptr); world_vb_mem_[j] = VK_NULL_HANDLE; }
            }
            break;
        }
    }
    if (!vb_unified && !vb_device_local) {
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, world_vb_[i], world_vb_mem_[i])) {
                destroy_world_resources();
                return Error{"Failed to allocate BSP world vertex buffer"};
            }
            if (vkMapMemory(device_, world_vb_mem_[i], 0, vb_size, 0, &world_vb_mapped_[i]) != VK_SUCCESS) {
                destroy_world_resources();
                return Error{"Failed to map BSP world vertex buffer"};
            }
            std::memcpy(world_vb_mapped_[i], world.vertices.data(), static_cast<std::size_t>(vb_size));
        }
    }
    world_vb_device_local_ = vb_device_local;
    world_vb_capacity_ = world.vertices.size();

    bool ib_unified = true;
    bool ib_device_local = false;
    const VkMemoryPropertyFlags unified_ib_flags =
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT |
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
        if (!create_buffer(ib_size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, unified_ib_flags, world_ib_[i], world_ib_mem_[i]) ||
            vkMapMemory(device_, world_ib_mem_[i], 0, ib_size, 0, &world_ib_mapped_[i]) != VK_SUCCESS) {
            ib_unified = false;
            for (u32 j = 0; j < kMaxFramesInFlight; ++j) {
                if (world_ib_mapped_[j] != nullptr && world_ib_mem_[j] != VK_NULL_HANDLE) {
                    vkUnmapMemory(device_, world_ib_mem_[j]);
                    world_ib_mapped_[j] = nullptr;
                }
                if (world_ib_[j] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_ib_[j], nullptr); world_ib_[j] = VK_NULL_HANDLE; }
                if (world_ib_mem_[j] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_ib_mem_[j], nullptr); world_ib_mem_[j] = VK_NULL_HANDLE; }
            }
            break;
        }
        std::memcpy(world_ib_mapped_[i], world.indices.data(), static_cast<std::size_t>(ib_size));
    }
    if (!ib_unified) {
        ib_device_local = true;
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (!create_buffer(
                    ib_size,
                    VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                    world_ib_[i],
                    world_ib_mem_[i])) {
                ib_device_local = false;
                for (u32 j = 0; j < kMaxFramesInFlight; ++j) {
                    if (world_ib_[j] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_ib_[j], nullptr); world_ib_[j] = VK_NULL_HANDLE; }
                    if (world_ib_mem_[j] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_ib_mem_[j], nullptr); world_ib_mem_[j] = VK_NULL_HANDLE; }
                }
                break;
            }
        }
    }
    if (!ib_unified && !ib_device_local) {
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (!create_buffer(ib_size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, host_flags, world_ib_[i], world_ib_mem_[i])) {
                destroy_world_resources();
                return Error{"Failed to allocate BSP world index buffer"};
            }
            if (vkMapMemory(device_, world_ib_mem_[i], 0, ib_size, 0, &world_ib_mapped_[i]) != VK_SUCCESS) {
                destroy_world_resources();
                return Error{"Failed to map BSP world index buffer"};
            }
            std::memcpy(world_ib_mapped_[i], world.indices.data(), static_cast<std::size_t>(ib_size));
        }
    }
    world_ib_device_local_ = ib_device_local;
    world_ib_capacity_ = world.indices.size();
    world_ib_dirty_mask_ = 0u;

    // Upload DEVICE_LOCAL world geometry via one temporary staging buffer and a single copy command buffer.
    if (world_vb_device_local_ || world_ib_device_local_) {
        const VkDeviceSize vb_stage_offset = 0;
        const VkDeviceSize ib_stage_offset = world_vb_device_local_ ? ((vb_size + 3u) & ~VkDeviceSize{3u}) : 0;
        const VkDeviceSize total_stage_size =
            (world_vb_device_local_ ? vb_size : 0) +
            (world_ib_device_local_ ? ((world_vb_device_local_ ? (ib_stage_offset - vb_size) : 0) + ib_size) : 0);

        VkBuffer staging_buf = VK_NULL_HANDLE;
        VkDeviceMemory staging_mem = VK_NULL_HANDLE;
        if (!create_buffer(total_stage_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, host_flags, staging_buf, staging_mem)) {
            destroy_world_resources();
            return Error{"Failed to allocate staging buffer for BSP world geometry"};
        }

        void* stage_mapped = nullptr;
        bool stage_ok = vkMapMemory(device_, staging_mem, 0, total_stage_size, 0, &stage_mapped) == VK_SUCCESS;
        if (stage_ok) {
            auto* dst_bytes = static_cast<u8*>(stage_mapped);
            if (world_vb_device_local_) {
                std::memcpy(dst_bytes + vb_stage_offset, world.vertices.data(), static_cast<std::size_t>(vb_size));
            }
            if (world_ib_device_local_) {
                std::memcpy(dst_bytes + ib_stage_offset, world.indices.data(), static_cast<std::size_t>(ib_size));
            }
            vkUnmapMemory(device_, staging_mem);

            VkCommandBufferAllocateInfo cmd_ai{
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, command_pool_, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1u
            };
            VkCommandBuffer cmd = VK_NULL_HANDLE;
            stage_ok = vkAllocateCommandBuffers(device_, &cmd_ai, &cmd) == VK_SUCCESS;
            if (stage_ok) {
                VkCommandBufferBeginInfo bi{
                    VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr
                };
                stage_ok = vkBeginCommandBuffer(cmd, &bi) == VK_SUCCESS;
                if (stage_ok) {
                    for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
                        if (world_vb_device_local_) {
                            VkBufferCopy region{vb_stage_offset, 0u, vb_size};
                            vkCmdCopyBuffer(cmd, staging_buf, world_vb_[i], 1u, &region);
                        }
                        if (world_ib_device_local_) {
                            VkBufferCopy region{ib_stage_offset, 0u, ib_size};
                            vkCmdCopyBuffer(cmd, staging_buf, world_ib_[i], 1u, &region);
                        }
                    }
                    stage_ok = vkEndCommandBuffer(cmd) == VK_SUCCESS;
                }
                if (stage_ok) {
                    VkSubmitInfo submit{};
                    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                    submit.commandBufferCount = 1u;
                    submit.pCommandBuffers = &cmd;
                    stage_ok = vkQueueSubmit(graphics_queue_, 1u, &submit, VK_NULL_HANDLE) == VK_SUCCESS;
                    if (stage_ok) {
                        vkQueueWaitIdle(graphics_queue_);
                    }
                }
                vkFreeCommandBuffers(device_, command_pool_, 1u, &cmd);
            }
        }
        vkDestroyBuffer(device_, staging_buf, nullptr);
        vkFreeMemory(device_, staging_mem, nullptr);

        if (!stage_ok) {
            destroy_world_resources();
            return Error{"Failed to upload BSP world geometry to DEVICE_LOCAL memory"};
        }
    }

    if (!upload_rgba8_texture(world.lightmap_atlas, world_lightmap_)) {
        destroy_world_resources();
        return Error{"Failed to upload BSP lightmap atlas texture"};
    }

    if (!create_texture_images_batch(world.textures, true, world_textures_)) {
        destroy_world_resources();
        return Error{"Failed to upload BSP diffuse textures"};
    }

    const u32 tex_count = static_cast<u32>(world_textures_.size());
    VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, tex_count * 2u};
    VkDescriptorPoolCreateInfo pool_ci{};
    pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_ci.maxSets = tex_count;
    pool_ci.poolSizeCount = 1;
    pool_ci.pPoolSizes = &pool_size;

    if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &world_desc_pool_) != VK_SUCCESS) {
        destroy_world_resources();
        return Error{"Failed to create descriptor pool for BSP textures"};
    }

    std::vector<VkDescriptorSetLayout> layouts(tex_count, world_desc_layout_);
    VkDescriptorSetAllocateInfo alloc_info{};
    alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc_info.descriptorPool = world_desc_pool_;
    alloc_info.descriptorSetCount = tex_count;
    alloc_info.pSetLayouts = layouts.data();

    world_desc_sets_.resize(tex_count, VK_NULL_HANDLE);
    if (vkAllocateDescriptorSets(device_, &alloc_info, world_desc_sets_.data()) != VK_SUCCESS) {
        destroy_world_resources();
        return Error{"Failed to allocate descriptor sets for BSP textures"};
    }

    for (u32 i = 0; i < tex_count; ++i) {
        VkDescriptorImageInfo diff_info{diffuse_sampler_, world_textures_[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo lm_info{lightmap_sampler_, world_lightmap_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};

        std::array<VkWriteDescriptorSet, 2> writes{};
        writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, world_desc_sets_[i], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &diff_info, nullptr, nullptr};
        writes[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, world_desc_sets_[i], 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &lm_info, nullptr, nullptr};
        vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()), writes.data(), 0, nullptr);
    }

    world_batches_.assign(world.batches.begin(), world.batches.end());
    has_world_ = true;

    core::log_info(
        "RHI/Vulkan",
        "Uploaded GoldSrc BSP world: " + std::to_string(world.vertices.size()) + " verts, " +
            std::to_string(world.indices.size() / 3) + " tris, " +
            std::to_string(world_batches_.size()) + " texture batches."
    );
    return true;
}

void VulkanDevice::update_world_indices(std::span<const u32> indices, std::span<const WorldBatchData> batches) {
    if (!has_world_ || world_ib_capacity_ == 0) {
        return;
    }
    if (indices.empty()) {
        world_batches_.clear();
        world_ib_cpu_.clear();
        world_ib_dirty_mask_ = 0u;
        return;
    }
    if (indices.size() > world_ib_capacity_) {
        return;
    }
    world_ib_cpu_.assign(indices.begin(), indices.end());
    world_ib_dirty_mask_ = kAllFrameSlotsMask;
    world_batches_.assign(batches.begin(), batches.end());
}

void VulkanDevice::update_world_vertex_slice(u32 first_vertex, std::span<const WorldVertexData> vertices) {
    if (!has_world_ || world_vb_capacity_ == 0 || vertices.empty()) {
        return;
    }
    const std::size_t new_start = static_cast<std::size_t>(first_vertex);
    if (new_start > world_vb_capacity_ || vertices.size() > world_vb_capacity_ - new_start) {
        return;
    }
    if (new_start <= world_vb_cpu_.size() && vertices.size() <= world_vb_cpu_.size() - new_start) {
        std::memcpy(
            world_vb_cpu_.data() + new_start,
            vertices.data(),
            vertices.size() * sizeof(WorldVertexData)
        );
        if (rt_config_.mode != RayTracingMode::Off && rt_ctx_.is_rt_supported() && rt_world_verts_synced_) {
            rt_ctx_.update_world_vertex_slice(first_vertex, vertices);
        }
    }
    const std::size_t new_end = new_start + vertices.size();

    for (u32 slot = 0; slot < kMaxFramesInFlight; ++slot) {
        auto& queue = world_vb_pending_slices_[slot];
        bool updated_in_place = false;
        for (std::size_t i = queue.size(); i > 0; --i) {
            auto& entry = queue[i - 1];
            const std::size_t e_start = static_cast<std::size_t>(entry.first_vertex);
            const std::size_t e_end = e_start + entry.vertices.size();
            if (e_start == new_start && e_end == new_end) {
                std::memcpy(entry.vertices.data(), vertices.data(), vertices.size() * sizeof(WorldVertexData));
                updated_in_place = true;
                break;
            }
            if (e_start < new_end && new_start < e_end) {
                break;
            }
        }
        if (!updated_in_place) {
            std::erase_if(queue, [new_start, new_end](const PendingWorldVertexSlice& entry) {
                const std::size_t e_start = static_cast<std::size_t>(entry.first_vertex);
                const std::size_t e_end = e_start + entry.vertices.size();
                return e_start >= new_start && e_end <= new_end;
            });
            PendingWorldVertexSlice slice{};
            slice.first_vertex = first_vertex;
            slice.vertices.assign(vertices.begin(), vertices.end());
            queue.push_back(std::move(slice));
        }
    }
}

void VulkanDevice::update_world_lightmap(const WorldTextureData& lightmap_atlas) {
    if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE || !has_world_ ||
        world_desc_sets_.empty() || lightmap_atlas.width == 0u ||
        lightmap_atlas.height == 0u || lightmap_atlas.rgba8.empty()) {
        return;
    }
    wait_idle();
    GpuTexture new_lm{};
    if (!upload_rgba8_texture(lightmap_atlas, new_lm)) {
        return;
    }
    destroy_gpu_texture(world_lightmap_);
    world_lightmap_ = new_lm;
    VkDescriptorImageInfo lm_info{lightmap_sampler_, world_lightmap_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    std::vector<VkWriteDescriptorSet> writes(world_desc_sets_.size());
    for (std::size_t i = 0; i < world_desc_sets_.size(); ++i) {
        writes[i] = {
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, world_desc_sets_[i],
            1u, 0u, 1u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &lm_info, nullptr, nullptr
        };
    }
    vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()), writes.data(), 0u, nullptr);
}

Result<bool> VulkanDevice::upload_skybox(const std::array<WorldTextureData, 6>& faces) {
    if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE) {
        return true;
    }

    wait_idle();
    destroy_skybox_resources();

    for (std::size_t i = 0; i < 6; ++i) {
        if (!upload_rgba8_texture(faces[i], skybox_textures_[i])) {
            destroy_skybox_resources();
            return Error{"Failed to upload skybox face texture"};
        }
    }

    VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6u};
    VkDescriptorPoolCreateInfo pool_ci{};
    pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_ci.maxSets = 6u;
    pool_ci.poolSizeCount = 1;
    pool_ci.pPoolSizes = &pool_size;

    if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &skybox_desc_pool_) != VK_SUCCESS) {
        destroy_skybox_resources();
        return Error{"Failed to create skybox descriptor pool"};
    }

    std::array<VkDescriptorSetLayout, 6> layouts;
    layouts.fill(single_tex_desc_layout_);
    VkDescriptorSetAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc.descriptorPool = skybox_desc_pool_;
    alloc.descriptorSetCount = 6u;
    alloc.pSetLayouts = layouts.data();

    if (vkAllocateDescriptorSets(device_, &alloc, skybox_desc_sets_.data()) != VK_SUCCESS) {
        destroy_skybox_resources();
        return Error{"Failed to allocate skybox descriptor sets"};
    }

    for (std::size_t i = 0; i < 6; ++i) {
        // Clamp-to-edge sampler prevents visible corner seams!
        VkDescriptorImageInfo img_info{lightmap_sampler_, skybox_textures_[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, skybox_desc_sets_[i], 0, 0, 1,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_info, nullptr, nullptr
        };
        vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    }

    has_skybox_ = true;
    return true;
}

Result<bool> VulkanDevice::upload_sprites(const SpriteUploadData& sprites) {
    if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE) {
        return true;
    }

    wait_idle();
    destroy_sprite_resources();

    if (sprites.vertices.empty() || sprites.batches.empty() || sprites.textures.empty()) {
        return true;
    }

    const VkMemoryPropertyFlags host_flags =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const VkDeviceSize vb_size = static_cast<VkDeviceSize>(sprites.vertices.size() * sizeof(SpriteVertexData));

    if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, sprite_vb_, sprite_vb_mem_)) {
        destroy_sprite_resources();
        return Error{"Failed to allocate sprite vertex buffer"};
    }
    void* mapped = nullptr;
    if (vkMapMemory(device_, sprite_vb_mem_, 0, vb_size, 0, &mapped) != VK_SUCCESS) {
        destroy_sprite_resources();
        return Error{"Failed to map sprite vertex buffer"};
    }
    std::memcpy(mapped, sprites.vertices.data(), static_cast<std::size_t>(vb_size));
    vkUnmapMemory(device_, sprite_vb_mem_);
    sprite_vb_vertex_cap_ = static_cast<u32>(sprites.vertices.size());

    sprite_textures_.reserve(sprites.textures.size());
    for (const auto& t : sprites.textures) {
        GpuTexture gpu_tex{};
        if (!upload_rgba8_texture(t, gpu_tex)) {
            destroy_sprite_resources();
            return Error{"Failed to upload sprite texture"};
        }
        sprite_textures_.push_back(gpu_tex);
    }

    const u32 tex_count = static_cast<u32>(sprite_textures_.size());
    VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, tex_count};
    VkDescriptorPoolCreateInfo pool_ci{};
    pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_ci.maxSets = tex_count;
    pool_ci.poolSizeCount = 1;
    pool_ci.pPoolSizes = &pool_size;

    if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &sprite_desc_pool_) != VK_SUCCESS) {
        destroy_sprite_resources();
        return Error{"Failed to create sprite descriptor pool"};
    }

    std::vector<VkDescriptorSetLayout> layouts(tex_count, single_tex_desc_layout_);
    VkDescriptorSetAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc.descriptorPool = sprite_desc_pool_;
    alloc.descriptorSetCount = tex_count;
    alloc.pSetLayouts = layouts.data();

    sprite_desc_sets_.resize(tex_count, VK_NULL_HANDLE);
    if (vkAllocateDescriptorSets(device_, &alloc, sprite_desc_sets_.data()) != VK_SUCCESS) {
        destroy_sprite_resources();
        return Error{"Failed to allocate sprite descriptor sets"};
    }

    for (u32 i = 0; i < tex_count; ++i) {
        VkDescriptorImageInfo img_info{lightmap_sampler_, sprite_textures_[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sprite_desc_sets_[i], 0, 0, 1,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_info, nullptr, nullptr
        };
        vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    }

    sprite_batches_.assign(sprites.batches.begin(), sprites.batches.end());
    return true;
}

void VulkanDevice::update_sprite_vertices(std::span<const SpriteVertexData> vertices) {
    if (surface_ == VK_NULL_HANDLE || sprite_vb_mem_ == VK_NULL_HANDLE ||
        vertices.empty() || vertices.size() > static_cast<std::size_t>(sprite_vb_vertex_cap_)) {
        return;
    }
    const VkDeviceSize vb_size = static_cast<VkDeviceSize>(vertices.size() * sizeof(SpriteVertexData));
    void* mapped = nullptr;
    if (vkMapMemory(device_, sprite_vb_mem_, 0, vb_size, 0, &mapped) == VK_SUCCESS && mapped != nullptr) {
        std::memcpy(mapped, vertices.data(), static_cast<std::size_t>(vb_size));
        vkUnmapMemory(device_, sprite_vb_mem_);
    }
}

} // namespace gsr::rhi::vk_detail

#endif
