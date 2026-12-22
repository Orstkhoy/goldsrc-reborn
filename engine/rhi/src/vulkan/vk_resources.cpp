#include "vulkan/vk_device_internal.hpp"

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN

namespace gsr::rhi::vk_detail {

void VulkanDevice::flush_dynamic_buffers(u32 frame_slot) {
    const u32 slot_bit = 1u << frame_slot;

    if ((hud_vb_dirty_mask_ & slot_bit) != 0 && hud_vb_mapped_[frame_slot] != nullptr) {
        const std::size_t count = std::min(hud_cpu_vertices_.size(), hud_vb_capacity_);
        if (count > 0) {
            std::memcpy(hud_vb_mapped_[frame_slot], hud_cpu_vertices_.data(), count * sizeof(HudVertexData));
        }
        hud_vb_dirty_mask_ &= ~slot_bit;
    }

    if ((dyn_sprite_vb_dirty_mask_ & slot_bit) != 0 && dyn_sprite_vb_mapped_[frame_slot] != nullptr) {
        const std::size_t count = std::min(dyn_sprite_cpu_vertices_.size(), dyn_sprite_vb_capacity_);
        if (count > 0) {
            std::memcpy(dyn_sprite_vb_mapped_[frame_slot], dyn_sprite_cpu_vertices_.data(), count * sizeof(SpriteVertexData));
        }
        dyn_sprite_vb_dirty_mask_ &= ~slot_bit;
    }

    if ((decal_vb_dirty_mask_ & slot_bit) != 0 && decal_vb_mapped_[frame_slot] != nullptr) {
        const std::size_t count = std::min(decal_cpu_vertices_.size(), decal_vb_capacity_);
        if (count > 0) {
            std::memcpy(decal_vb_mapped_[frame_slot], decal_cpu_vertices_.data(), count * sizeof(WorldVertexData));
        }
        decal_vb_dirty_mask_ &= ~slot_bit;
    }

    if (has_viewmodel_ && (vm_vb_dirty_mask_ & slot_bit) != 0 && vm_vb_mapped_[frame_slot] != nullptr) {
        const std::size_t count = std::min(vm_cpu_vertices_.size(), vm_vb_capacity_);
        if (count > 0) {
            std::memcpy(vm_vb_mapped_[frame_slot], vm_cpu_vertices_.data(), count * sizeof(WorldVertexData));
        }
        vm_vb_dirty_mask_ &= ~slot_bit;
    }

    if ((dyn_ent_vb_dirty_mask_ & slot_bit) != 0 && dyn_ent_vb_mapped_[frame_slot] != nullptr) {
        const std::size_t count = std::min(dyn_ent_cpu_vertices_.size(), dyn_ent_vb_capacity_);
        if (count > 0) {
            std::memcpy(dyn_ent_vb_mapped_[frame_slot], dyn_ent_cpu_vertices_.data(), count * sizeof(WorldVertexData));
        }
        dyn_ent_vb_dirty_mask_ &= ~slot_bit;
    }

    if (has_world_ && (world_ib_dirty_mask_ & slot_bit) != 0 && world_ib_mapped_[frame_slot] != nullptr) {
        const std::size_t count = std::min(world_ib_cpu_.size(), world_ib_capacity_);
        if (count > 0) {
            std::memcpy(world_ib_mapped_[frame_slot], world_ib_cpu_.data(), count * sizeof(u32));
        }
        world_ib_dirty_mask_ &= ~slot_bit;
    }

    if (has_world_ && world_vb_mapped_[frame_slot] != nullptr) {
        auto& queue = world_vb_pending_slices_[frame_slot];
        auto* dst_base = static_cast<WorldVertexData*>(world_vb_mapped_[frame_slot]);
        for (const auto& slice : queue) {
            const std::size_t first = static_cast<std::size_t>(slice.first_vertex);
            if (!slice.vertices.empty() &&
                first <= world_vb_capacity_ &&
                slice.vertices.size() <= world_vb_capacity_ - first) {
                std::memcpy(
                    dst_base + first,
                    slice.vertices.data(),
                    slice.vertices.size() * sizeof(WorldVertexData)
                );
            }
        }
        queue.clear();
    }
}

bool VulkanDevice::create_buffer(
    VkDeviceSize size,
    VkBufferUsageFlags usage,
    VkMemoryPropertyFlags props,
    VkBuffer& out_buf,
    VkDeviceMemory& out_mem
) {
    out_buf = VK_NULL_HANDLE;
    out_mem = VK_NULL_HANDLE;

    VkBufferCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    ci.size = size;
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device_, &ci, nullptr, &out_buf) != VK_SUCCESS) {
        out_buf = VK_NULL_HANDLE;
        return false;
    }

    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, out_buf, &req);

    const u32 mem_type = find_memory_type(physical_device_, req.memoryTypeBits, props);
    if (mem_type == std::numeric_limits<u32>::max()) {
        vkDestroyBuffer(device_, out_buf, nullptr);
        out_buf = VK_NULL_HANDLE;
        return false;
    }

    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, mem_type};
    if (vkAllocateMemory(device_, &alloc, nullptr, &out_mem) != VK_SUCCESS) {
        vkDestroyBuffer(device_, out_buf, nullptr);
        out_buf = VK_NULL_HANDLE;
        out_mem = VK_NULL_HANDLE;
        return false;
    }

    if (vkBindBufferMemory(device_, out_buf, out_mem, 0) != VK_SUCCESS) {
        vkDestroyBuffer(device_, out_buf, nullptr);
        vkFreeMemory(device_, out_mem, nullptr);
        out_buf = VK_NULL_HANDLE;
        out_mem = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

bool VulkanDevice::upload_rgba8_texture(const WorldTextureData& src, GpuTexture& out_tex) {
    out_tex = {};
    if (src.width == 0 || src.height == 0) {
        return false;
    }
    const u64 pixel_count = static_cast<u64>(src.width) * static_cast<u64>(src.height);
    if (pixel_count > std::numeric_limits<u64>::max() / 4u) {
        return false;
    }
    const VkDeviceSize byte_size = static_cast<VkDeviceSize>(pixel_count * 4u);
    if (byte_size > static_cast<VkDeviceSize>(std::numeric_limits<std::size_t>::max()) ||
        static_cast<VkDeviceSize>(src.rgba8.size()) < byte_size) {
        return false;
    }
    VkBuffer staging_buf = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    if (!create_buffer(
            byte_size,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            staging_buf,
            staging_mem)) {
        return false;
    }

    void* mapped = nullptr;
    if (vkMapMemory(device_, staging_mem, 0, byte_size, 0, &mapped) != VK_SUCCESS) {
        vkDestroyBuffer(device_, staging_buf, nullptr);
        vkFreeMemory(device_, staging_mem, nullptr);
        return false;
    }
    std::memcpy(mapped, src.rgba8.data(), static_cast<std::size_t>(byte_size));
    vkUnmapMemory(device_, staging_mem);

    VkImageCreateInfo img_ci{};
    img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_ci.imageType = VK_IMAGE_TYPE_2D;
    img_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    img_ci.extent = {src.width, src.height, 1};
    img_ci.mipLevels = 1;
    img_ci.arrayLayers = 1;
    img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    img_ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    bool ok = vkCreateImage(device_, &img_ci, nullptr, &out_tex.image) == VK_SUCCESS;
    if (ok) {
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device_, out_tex.image, &req);
        const u32 mem_type = find_memory_type(
            physical_device_, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        );
        ok = (mem_type != std::numeric_limits<u32>::max());
        if (ok) {
            VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, mem_type};
            ok = vkAllocateMemory(device_, &alloc, nullptr, &out_tex.memory) == VK_SUCCESS &&
                 vkBindImageMemory(device_, out_tex.image, out_tex.memory, 0) == VK_SUCCESS;
        }
    }

    if (ok) {
        VkCommandBufferAllocateInfo cmd_ai{
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, command_pool_, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1
        };
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        ok = vkAllocateCommandBuffers(device_, &cmd_ai, &cmd) == VK_SUCCESS;
        if (ok) {
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
            ok = vkBeginCommandBuffer(cmd, &bi) == VK_SUCCESS;
            if (ok) {
                VkImageMemoryBarrier to_dst{};
                to_dst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                to_dst.image = out_tex.image;
                to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                to_dst.srcAccessMask = 0;
                to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

                vkCmdPipelineBarrier(
                    cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    0, 0, nullptr, 0, nullptr, 1, &to_dst
                );

                VkBufferImageCopy region{};
                region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                region.imageExtent = {src.width, src.height, 1};
                vkCmdCopyBufferToImage(cmd, staging_buf, out_tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

                VkImageMemoryBarrier to_read = to_dst;
                to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

                vkCmdPipelineBarrier(
                    cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    0, 0, nullptr, 0, nullptr, 1, &to_read
                );

                ok = vkEndCommandBuffer(cmd) == VK_SUCCESS;
            }
            if (ok) {
                VkSubmitInfo submit{};
                submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                submit.commandBufferCount = 1;
                submit.pCommandBuffers = &cmd;
                ok = vkQueueSubmit(graphics_queue_, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS;
                if (ok) {
                    vkQueueWaitIdle(graphics_queue_);
                }
            }
            vkFreeCommandBuffers(device_, command_pool_, 1, &cmd);
        }
    }

    vkDestroyBuffer(device_, staging_buf, nullptr);
    vkFreeMemory(device_, staging_mem, nullptr);

    if (ok) {
        VkImageViewCreateInfo view_ci{};
        view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view_ci.image = out_tex.image;
        view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
        view_ci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        ok = vkCreateImageView(device_, &view_ci, nullptr, &out_tex.view) == VK_SUCCESS;
    }

    if (!ok) {
        destroy_gpu_texture(out_tex);
    }

    return ok;
}

bool VulkanDevice::create_texture_images_batch(
    std::span<const WorldTextureData> textures,
    bool generate_mipmaps,
    std::vector<GpuTexture>& out_textures
) {
    out_textures.clear();
    if (textures.empty()) {
        return true;
    }

    bool can_blit_mips = false;
    VkFilter blit_filter = VK_FILTER_LINEAR;
    if (generate_mipmaps) {
        VkFormatProperties fmt_props{};
        vkGetPhysicalDeviceFormatProperties(physical_device_, VK_FORMAT_R8G8B8A8_UNORM, &fmt_props);
        const VkFormatFeatureFlags required_blit =
            VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
        can_blit_mips = (fmt_props.optimalTilingFeatures & required_blit) == required_blit;
        if ((fmt_props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) == 0) {
            blit_filter = VK_FILTER_NEAREST;
        }
    }

    struct BatchTexItem {
        u32 width = 0;
        u32 height = 0;
        u32 mip_levels = 1;
        VkDeviceSize byte_size = 0;
        VkDeviceSize staging_offset = 0;
    };

    std::vector<BatchTexItem> items;
    items.reserve(textures.size());
    for (const auto& src : textures) {
        if (src.width == 0 || src.height == 0) {
            return false;
        }
        const u64 pixel_count = static_cast<u64>(src.width) * static_cast<u64>(src.height);
        if (pixel_count > std::numeric_limits<u64>::max() / 4u) {
            return false;
        }
        const VkDeviceSize byte_size = static_cast<VkDeviceSize>(pixel_count * 4u);
        if (byte_size > static_cast<VkDeviceSize>(std::numeric_limits<std::size_t>::max()) ||
            static_cast<VkDeviceSize>(src.rgba8.size()) < byte_size) {
            return false;
        }
        u32 mip_levels = 1u;
        if (can_blit_mips) {
            const u32 max_dim = std::max(src.width, src.height);
            mip_levels = static_cast<u32>(std::floor(std::log2(static_cast<double>(max_dim)))) + 1u;
            if (mip_levels < 1u) {
                mip_levels = 1u;
            }
        }
        items.push_back(BatchTexItem{src.width, src.height, mip_levels, byte_size, 0u});
    }

    out_textures.resize(textures.size());
    auto cleanup_all = [&]() {
        for (auto& t : out_textures) {
            destroy_gpu_texture(t);
        }
        out_textures.clear();
    };

    constexpr VkDeviceSize kMaxChunkBytes = 64ull * 1024ull * 1024ull;
    std::size_t chunk_start = 0;
    while (chunk_start < items.size()) {
        VkDeviceSize chunk_bytes = 0;
        std::size_t chunk_end = chunk_start;
        while (chunk_end < items.size()) {
            const VkDeviceSize aligned_offset = (chunk_bytes + 3u) & ~VkDeviceSize{3u};
            const VkDeviceSize next_bytes = aligned_offset + items[chunk_end].byte_size;
            if (chunk_end > chunk_start && next_bytes > kMaxChunkBytes) {
                break;
            }
            items[chunk_end].staging_offset = aligned_offset;
            chunk_bytes = next_bytes;
            ++chunk_end;
        }

        VkBuffer staging_buf = VK_NULL_HANDLE;
        VkDeviceMemory staging_mem = VK_NULL_HANDLE;
        if (!create_buffer(
                chunk_bytes,
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                staging_buf,
                staging_mem)) {
            cleanup_all();
            return false;
        }

        void* mapped = nullptr;
        if (vkMapMemory(device_, staging_mem, 0, chunk_bytes, 0, &mapped) != VK_SUCCESS) {
            vkDestroyBuffer(device_, staging_buf, nullptr);
            vkFreeMemory(device_, staging_mem, nullptr);
            cleanup_all();
            return false;
        }
        auto* dst_base = static_cast<u8*>(mapped);
        for (std::size_t i = chunk_start; i < chunk_end; ++i) {
            std::memcpy(
                dst_base + items[i].staging_offset,
                textures[i].rgba8.data(),
                static_cast<std::size_t>(items[i].byte_size)
            );
        }
        vkUnmapMemory(device_, staging_mem);

        bool ok = true;
        for (std::size_t i = chunk_start; i < chunk_end && ok; ++i) {
            const auto& item = items[i];
            auto& tex = out_textures[i];

            VkImageCreateInfo img_ci{};
            img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            img_ci.imageType = VK_IMAGE_TYPE_2D;
            img_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
            img_ci.extent = {item.width, item.height, 1u};
            img_ci.mipLevels = item.mip_levels;
            img_ci.arrayLayers = 1u;
            img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
            img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
            img_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                           (item.mip_levels > 1u ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u);
            img_ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

            ok = vkCreateImage(device_, &img_ci, nullptr, &tex.image) == VK_SUCCESS;
            if (ok) {
                VkMemoryRequirements req{};
                vkGetImageMemoryRequirements(device_, tex.image, &req);
                const u32 mem_type = find_memory_type(
                    physical_device_, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
                );
                ok = (mem_type != std::numeric_limits<u32>::max());
                if (ok) {
                    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, mem_type};
                    ok = vkAllocateMemory(device_, &alloc, nullptr, &tex.memory) == VK_SUCCESS &&
                         vkBindImageMemory(device_, tex.image, tex.memory, 0) == VK_SUCCESS;
                }
            }
        }

        if (ok) {
            VkCommandBufferAllocateInfo cmd_ai{
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, command_pool_, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1u
            };
            VkCommandBuffer cmd = VK_NULL_HANDLE;
            ok = vkAllocateCommandBuffers(device_, &cmd_ai, &cmd) == VK_SUCCESS;
            if (ok) {
                VkCommandBufferBeginInfo bi{
                    VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr
                };
                ok = vkBeginCommandBuffer(cmd, &bi) == VK_SUCCESS;
                if (ok) {
                    const std::size_t chunk_count = chunk_end - chunk_start;
                    std::vector<VkImageMemoryBarrier> init_barriers;
                    init_barriers.reserve(chunk_count);
                    for (std::size_t i = chunk_start; i < chunk_end; ++i) {
                        VkImageMemoryBarrier b{};
                        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                        b.image = out_textures[i].image;
                        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, items[i].mip_levels, 0u, 1u};
                        b.srcAccessMask = 0;
                        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                        init_barriers.push_back(b);
                    }
                    vkCmdPipelineBarrier(
                        cmd,
                        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                        0,
                        0, nullptr,
                        0, nullptr,
                        static_cast<u32>(init_barriers.size()),
                        init_barriers.data()
                    );

                    for (std::size_t i = chunk_start; i < chunk_end; ++i) {
                        VkBufferImageCopy region{};
                        region.bufferOffset = items[i].staging_offset;
                        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
                        region.imageExtent = {items[i].width, items[i].height, 1u};
                        vkCmdCopyBufferToImage(
                            cmd, staging_buf, out_textures[i].image,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region
                        );
                    }

                    std::vector<VkImageMemoryBarrier> final_barriers;
                    final_barriers.reserve(chunk_count * 2u);
                    for (std::size_t i = chunk_start; i < chunk_end; ++i) {
                        const auto& item = items[i];
                        VkImage img = out_textures[i].image;
                        if (item.mip_levels > 1u) {
                            i32 mip_w = static_cast<i32>(item.width);
                            i32 mip_h = static_cast<i32>(item.height);
                            for (u32 level = 1u; level < item.mip_levels; ++level) {
                                VkImageMemoryBarrier to_src{};
                                to_src.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                                to_src.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                                to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                                to_src.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                                to_src.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                                to_src.image = img;
                                to_src.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1u, 1u, 0u, 1u};
                                to_src.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                                to_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                                vkCmdPipelineBarrier(
                                    cmd,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                                    0, 0, nullptr, 0, nullptr, 1u, &to_src
                                );

                                const i32 next_w = std::max(1, mip_w / 2);
                                const i32 next_h = std::max(1, mip_h / 2);
                                VkImageBlit blit{};
                                blit.srcOffsets[0] = {0, 0, 0};
                                blit.srcOffsets[1] = {mip_w, mip_h, 1};
                                blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1u, 0u, 1u};
                                blit.dstOffsets[0] = {0, 0, 0};
                                blit.dstOffsets[1] = {next_w, next_h, 1};
                                blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0u, 1u};

                                vkCmdBlitImage(
                                    cmd,
                                    img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                    1u, &blit, blit_filter
                                );

                                mip_w = next_w;
                                mip_h = next_h;
                            }

                            // Levels [0 .. mip_levels - 2] are in TRANSFER_SRC_OPTIMAL
                            VkImageMemoryBarrier src_to_read{};
                            src_to_read.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                            src_to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                            src_to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                            src_to_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                            src_to_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                            src_to_read.image = img;
                            src_to_read.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, item.mip_levels - 1u, 0u, 1u};
                            src_to_read.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                            src_to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                            final_barriers.push_back(src_to_read);

                            // Last mip level is in TRANSFER_DST_OPTIMAL
                            VkImageMemoryBarrier dst_to_read{};
                            dst_to_read.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                            dst_to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                            dst_to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                            dst_to_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                            dst_to_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                            dst_to_read.image = img;
                            dst_to_read.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, item.mip_levels - 1u, 1u, 0u, 1u};
                            dst_to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                            dst_to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                            final_barriers.push_back(dst_to_read);
                        } else {
                            VkImageMemoryBarrier to_read{};
                            to_read.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                            to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                            to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                            to_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                            to_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                            to_read.image = img;
                            to_read.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
                            to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                            to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                            final_barriers.push_back(to_read);
                        }
                    }

                    vkCmdPipelineBarrier(
                        cmd,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                        0,
                        0, nullptr,
                        0, nullptr,
                        static_cast<u32>(final_barriers.size()),
                        final_barriers.data()
                    );

                    ok = vkEndCommandBuffer(cmd) == VK_SUCCESS;
                }
                if (ok) {
                    VkSubmitInfo submit{};
                    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                    submit.commandBufferCount = 1u;
                    submit.pCommandBuffers = &cmd;
                    ok = vkQueueSubmit(graphics_queue_, 1u, &submit, VK_NULL_HANDLE) == VK_SUCCESS;
                    if (ok) {
                        vkQueueWaitIdle(graphics_queue_);
                    }
                }
                vkFreeCommandBuffers(device_, command_pool_, 1u, &cmd);
            }
        }

        vkDestroyBuffer(device_, staging_buf, nullptr);
        vkFreeMemory(device_, staging_mem, nullptr);

        for (std::size_t i = chunk_start; i < chunk_end && ok; ++i) {
            VkImageViewCreateInfo view_ci{};
            view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view_ci.image = out_textures[i].image;
            view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
            view_ci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, items[i].mip_levels, 0u, 1u};
            ok = vkCreateImageView(device_, &view_ci, nullptr, &out_textures[i].view) == VK_SUCCESS;
        }

        if (!ok) {
            cleanup_all();
            return false;
        }

        chunk_start = chunk_end;
    }

    return true;
}

bool VulkanDevice::create_skybox_vertex_buffer() {
    const VkMemoryPropertyFlags host_flags =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const auto sky_verts = build_skybox_vertices();
    const VkDeviceSize sky_sz = static_cast<VkDeviceSize>(sky_verts.size() * sizeof(SkyboxVertex));
    if (!create_buffer(sky_sz, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, skybox_vb_, skybox_vb_mem_)) {
        return false;
    }
    void* mapped = nullptr;
    if (vkMapMemory(device_, skybox_vb_mem_, 0, sky_sz, 0, &mapped) != VK_SUCCESS) return false;
    std::memcpy(mapped, sky_verts.data(), static_cast<std::size_t>(sky_sz));
    vkUnmapMemory(device_, skybox_vb_mem_);
    return true;
}

void VulkanDevice::destroy_gpu_texture(GpuTexture& tex) {
    if (tex.view != VK_NULL_HANDLE) vkDestroyImageView(device_, tex.view, nullptr);
    if (tex.image != VK_NULL_HANDLE) vkDestroyImage(device_, tex.image, nullptr);
    if (tex.memory != VK_NULL_HANDLE) vkFreeMemory(device_, tex.memory, nullptr);
    tex = {};
}

void VulkanDevice::destroy_world_resources() {
    has_world_ = false;
    world_batches_.clear();
    world_desc_sets_.clear();
    world_vb_capacity_ = 0;
    world_ib_capacity_ = 0;
    world_ib_cpu_.clear();
    world_ib_dirty_mask_ = 0u;
    for (auto& queue : world_vb_pending_slices_) {
        queue.clear();
    }

    if (world_desc_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, world_desc_pool_, nullptr);
        world_desc_pool_ = VK_NULL_HANDLE;
    }
    for (auto& t : world_textures_) destroy_gpu_texture(t);
    world_textures_.clear();
    destroy_gpu_texture(world_lightmap_);

    for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
        if (world_vb_mapped_[i] != nullptr && world_vb_mem_[i] != VK_NULL_HANDLE) {
            vkUnmapMemory(device_, world_vb_mem_[i]);
            world_vb_mapped_[i] = nullptr;
        }
        if (world_ib_mapped_[i] != nullptr && world_ib_mem_[i] != VK_NULL_HANDLE) {
            vkUnmapMemory(device_, world_ib_mem_[i]);
            world_ib_mapped_[i] = nullptr;
        }
        if (world_vb_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_vb_[i], nullptr); world_vb_[i] = VK_NULL_HANDLE; }
        if (world_vb_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_vb_mem_[i], nullptr); world_vb_mem_[i] = VK_NULL_HANDLE; }
        if (world_ib_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_ib_[i], nullptr); world_ib_[i] = VK_NULL_HANDLE; }
        if (world_ib_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_ib_mem_[i], nullptr); world_ib_mem_[i] = VK_NULL_HANDLE; }
        if (world_ib_staging_mapped_[i] != nullptr && world_ib_staging_mem_[i] != VK_NULL_HANDLE) {
            vkUnmapMemory(device_, world_ib_staging_mem_[i]);
            world_ib_staging_mapped_[i] = nullptr;
        }
        if (world_ib_staging_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_ib_staging_[i], nullptr); world_ib_staging_[i] = VK_NULL_HANDLE; }
        if (world_ib_staging_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_ib_staging_mem_[i], nullptr); world_ib_staging_mem_[i] = VK_NULL_HANDLE; }
        if (world_vb_slice_staging_mapped_[i] != nullptr && world_vb_slice_staging_mem_[i] != VK_NULL_HANDLE) {
            vkUnmapMemory(device_, world_vb_slice_staging_mem_[i]);
            world_vb_slice_staging_mapped_[i] = nullptr;
        }
        if (world_vb_slice_staging_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_vb_slice_staging_[i], nullptr); world_vb_slice_staging_[i] = VK_NULL_HANDLE; }
        if (world_vb_slice_staging_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_vb_slice_staging_mem_[i], nullptr); world_vb_slice_staging_mem_[i] = VK_NULL_HANDLE; }
        world_vb_slice_staging_capacity_[i] = 0u;
    }
    world_vb_device_local_ = false;
    world_ib_device_local_ = false;
}

void VulkanDevice::destroy_skybox_resources() {
    has_skybox_ = false;
    skybox_desc_sets_.fill(VK_NULL_HANDLE);
    if (skybox_desc_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, skybox_desc_pool_, nullptr);
        skybox_desc_pool_ = VK_NULL_HANDLE;
    }
    for (auto& t : skybox_textures_) destroy_gpu_texture(t);
}

void VulkanDevice::destroy_dynamic_sprite_resources() {
    dyn_sprite_vertex_count_ = 0;
    dyn_sprite_vb_capacity_ = 0;
    dyn_sprite_cpu_vertices_.clear();
    dyn_sprite_vb_dirty_mask_ = 0u;
    dyn_sprite_desc_set_ = VK_NULL_HANDLE;
    if (dyn_sprite_desc_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, dyn_sprite_desc_pool_, nullptr);
        dyn_sprite_desc_pool_ = VK_NULL_HANDLE;
    }
    destroy_gpu_texture(dyn_sprite_glow_tex_);
    for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
        if (dyn_sprite_vb_mapped_[i] != nullptr && dyn_sprite_vb_mem_[i] != VK_NULL_HANDLE) {
            vkUnmapMemory(device_, dyn_sprite_vb_mem_[i]);
            dyn_sprite_vb_mapped_[i] = nullptr;
        }
        if (dyn_sprite_vb_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, dyn_sprite_vb_[i], nullptr); dyn_sprite_vb_[i] = VK_NULL_HANDLE; }
        if (dyn_sprite_vb_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, dyn_sprite_vb_mem_[i], nullptr); dyn_sprite_vb_mem_[i] = VK_NULL_HANDLE; }
    }
}

void VulkanDevice::destroy_decal_resources() {
    decal_vertex_count_ = 0;
    decal_vb_capacity_ = 0;
    decal_cpu_vertices_.clear();
    decal_vb_dirty_mask_ = 0u;
    decal_desc_set_ = VK_NULL_HANDLE;
    if (decal_desc_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, decal_desc_pool_, nullptr);
        decal_desc_pool_ = VK_NULL_HANDLE;
    }
    destroy_gpu_texture(decal_tex_);
    destroy_gpu_texture(decal_white_tex_);
    for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
        if (decal_vb_mapped_[i] != nullptr && decal_vb_mem_[i] != VK_NULL_HANDLE) {
            vkUnmapMemory(device_, decal_vb_mem_[i]);
            decal_vb_mapped_[i] = nullptr;
        }
        if (decal_vb_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, decal_vb_[i], nullptr); decal_vb_[i] = VK_NULL_HANDLE; }
        if (decal_vb_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, decal_vb_mem_[i], nullptr); decal_vb_mem_[i] = VK_NULL_HANDLE; }
    }
}

void VulkanDevice::destroy_dynamic_fx_resources() {
    destroy_dynamic_sprite_resources();
    destroy_decal_resources();
}

void VulkanDevice::destroy_dynamic_entity_model_textures() {
    dyn_ent_model_desc_sets_.clear();
    if (dyn_ent_model_desc_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, dyn_ent_model_desc_pool_, nullptr);
        dyn_ent_model_desc_pool_ = VK_NULL_HANDLE;
    }
    for (auto& t : dyn_ent_model_textures_) destroy_gpu_texture(t);
    dyn_ent_model_textures_.clear();
}

void VulkanDevice::destroy_dynamic_entity_resources() {
    destroy_dynamic_entity_model_textures();
    dyn_ent_vertex_count_ = 0;
    dyn_ent_vb_capacity_ = 0;
    dyn_ent_cpu_vertices_.clear();
    dyn_ent_batches_.clear();
    dyn_ent_vb_dirty_mask_ = 0u;
    dyn_ent_desc_set_ = VK_NULL_HANDLE;
    if (dyn_ent_desc_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, dyn_ent_desc_pool_, nullptr);
        dyn_ent_desc_pool_ = VK_NULL_HANDLE;
    }
    destroy_gpu_texture(dyn_ent_tex_);
    destroy_gpu_texture(dyn_ent_white_tex_);
    for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
        if (dyn_ent_vb_mapped_[i] != nullptr && dyn_ent_vb_mem_[i] != VK_NULL_HANDLE) {
            vkUnmapMemory(device_, dyn_ent_vb_mem_[i]);
            dyn_ent_vb_mapped_[i] = nullptr;
        }
        if (dyn_ent_vb_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, dyn_ent_vb_[i], nullptr); dyn_ent_vb_[i] = VK_NULL_HANDLE; }
        if (dyn_ent_vb_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, dyn_ent_vb_mem_[i], nullptr); dyn_ent_vb_mem_[i] = VK_NULL_HANDLE; }
    }
}

void VulkanDevice::destroy_viewmodel_resources() {
    has_viewmodel_ = false;
    vm_index_count_ = 0u;
    vm_vb_capacity_ = 0;
    vm_cpu_vertices_.clear();
    vm_vb_dirty_mask_ = 0u;
    vm_batches_.clear();
    vm_desc_sets_.clear();
    if (vm_desc_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, vm_desc_pool_, nullptr);
        vm_desc_pool_ = VK_NULL_HANDLE;
    }
    for (auto& t : vm_textures_) destroy_gpu_texture(t);
    vm_textures_.clear();
    destroy_gpu_texture(vm_white_tex_);
    for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
        if (vm_vb_mapped_[i] != nullptr && vm_vb_mem_[i] != VK_NULL_HANDLE) {
            vkUnmapMemory(device_, vm_vb_mem_[i]);
            vm_vb_mapped_[i] = nullptr;
        }
        if (vm_vb_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, vm_vb_[i], nullptr); vm_vb_[i] = VK_NULL_HANDLE; }
        if (vm_vb_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, vm_vb_mem_[i], nullptr); vm_vb_mem_[i] = VK_NULL_HANDLE; }
    }
    if (vm_ib_ != VK_NULL_HANDLE) { vkDestroyBuffer(device_, vm_ib_, nullptr); vm_ib_ = VK_NULL_HANDLE; }
    if (vm_ib_mem_ != VK_NULL_HANDLE) { vkFreeMemory(device_, vm_ib_mem_, nullptr); vm_ib_mem_ = VK_NULL_HANDLE; }
}

bool VulkanDevice::ensure_scene_fx_resources() {
    if (scene_fx_desc_pool_ != VK_NULL_HANDLE && scene_fx_ubo_[0] != VK_NULL_HANDLE) {
        return true;
    }
    if (scene_fx_desc_layout_ == VK_NULL_HANDLE) {
        return false;
    }
    constexpr u32 kSetCount = kMaxFramesInFlight * 3u;
    const VkMemoryPropertyFlags host_flags =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const SceneFxUniforms init_fx{};
    for (u32 i = 0u; i < kSetCount; ++i) {
        if (!create_buffer(
                sizeof(SceneFxUniforms),
                VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                host_flags,
                scene_fx_ubo_[i],
                scene_fx_ubo_mem_[i]) ||
            vkMapMemory(device_, scene_fx_ubo_mem_[i], 0, sizeof(SceneFxUniforms), 0, &scene_fx_ubo_mapped_[i]) != VK_SUCCESS) {
            destroy_scene_fx_resources();
            return false;
        }
        std::memcpy(scene_fx_ubo_mapped_[i], &init_fx, sizeof(SceneFxUniforms));
    }
    VkDescriptorPoolSize pool_sz{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kSetCount};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, kSetCount, 1u, &pool_sz};
    if (vkCreateDescriptorPool(device_, &pci, nullptr, &scene_fx_desc_pool_) != VK_SUCCESS) {
        destroy_scene_fx_resources();
        return false;
    }
    std::array<VkDescriptorSetLayout, kSetCount> layouts{};
    layouts.fill(scene_fx_desc_layout_);
    VkDescriptorSetAllocateInfo ai{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, scene_fx_desc_pool_, kSetCount, layouts.data()
    };
    if (vkAllocateDescriptorSets(device_, &ai, scene_fx_desc_sets_.data()) != VK_SUCCESS) {
        destroy_scene_fx_resources();
        return false;
    }
    std::array<VkDescriptorBufferInfo, kSetCount> buf_infos{};
    std::array<VkWriteDescriptorSet, kSetCount> writes{};
    for (u32 i = 0u; i < kSetCount; ++i) {
        buf_infos[i] = {scene_fx_ubo_[i], 0u, sizeof(SceneFxUniforms)};
        writes[i] = {
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, scene_fx_desc_sets_[i],
            0u, 0u, 1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &buf_infos[i], nullptr
        };
    }
    vkUpdateDescriptorSets(device_, kSetCount, writes.data(), 0u, nullptr);
    return true;
}

void VulkanDevice::destroy_scene_fx_resources() {
    scene_fx_desc_sets_.fill(VK_NULL_HANDLE);
    if (scene_fx_desc_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, scene_fx_desc_pool_, nullptr);
        scene_fx_desc_pool_ = VK_NULL_HANDLE;
    }
    for (u32 i = 0u; i < kMaxFramesInFlight * 3u; ++i) {
        if (scene_fx_ubo_mapped_[i] != nullptr && scene_fx_ubo_mem_[i] != VK_NULL_HANDLE) {
            vkUnmapMemory(device_, scene_fx_ubo_mem_[i]);
            scene_fx_ubo_mapped_[i] = nullptr;
        }
        if (scene_fx_ubo_[i] != VK_NULL_HANDLE) {
            vkDestroyBuffer(device_, scene_fx_ubo_[i], nullptr);
            scene_fx_ubo_[i] = VK_NULL_HANDLE;
        }
        if (scene_fx_ubo_mem_[i] != VK_NULL_HANDLE) {
            vkFreeMemory(device_, scene_fx_ubo_mem_[i], nullptr);
            scene_fx_ubo_mem_[i] = VK_NULL_HANDLE;
        }
    }
}

bool VulkanDevice::ensure_hud_base_resources() {
    if (hud_desc_pool_ != VK_NULL_HANDLE && hud_vb_capacity_ > 0) {
        return true;
    }

    const VkMemoryPropertyFlags host_flags =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    constexpr std::size_t kMaxHudVerts = 16384u;
    const VkDeviceSize vb_size = static_cast<VkDeviceSize>(kMaxHudVerts * sizeof(HudVertexData));
    for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
        if (hud_vb_[i] == VK_NULL_HANDLE) {
            if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, hud_vb_[i], hud_vb_mem_[i]) ||
                vkMapMemory(device_, hud_vb_mem_[i], 0, vb_size, 0, &hud_vb_mapped_[i]) != VK_SUCCESS) {
                destroy_hud_resources();
                return false;
            }
        }
    }
    hud_vb_capacity_ = kMaxHudVerts;

    if (ui_white_fallback_tex_.image == VK_NULL_HANDLE) {
        static constexpr std::array<u8, 4> kWhite1x1 = {255u, 255u, 255u, 255u};
        if (!upload_rgba8_texture(WorldTextureData{1u, 1u, kWhite1x1}, ui_white_fallback_tex_)) {
            destroy_hud_resources();
            return false;
        }
    }

    const u32 slot_count = static_cast<u32>(kUiTextureSlotCount);
    VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, slot_count};
    VkDescriptorPoolCreateInfo pool_ci{
        VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, slot_count, 1u, &pool_size
    };
    if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &hud_desc_pool_) != VK_SUCCESS) {
        destroy_hud_resources();
        return false;
    }

    std::array<VkDescriptorSetLayout, kUiTextureSlotCount> layouts{};
    layouts.fill(single_tex_desc_layout_);
    VkDescriptorSetAllocateInfo alloc_i{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, hud_desc_pool_, slot_count, layouts.data()
    };
    if (vkAllocateDescriptorSets(device_, &alloc_i, ui_desc_sets_.data()) != VK_SUCCESS) {
        destroy_hud_resources();
        return false;
    }

    VkDescriptorImageInfo fallback_img{
        lightmap_sampler_, ui_white_fallback_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
    };
    std::array<VkWriteDescriptorSet, kUiTextureSlotCount> writes{};
    for (std::size_t i = 0; i < kUiTextureSlotCount; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = ui_desc_sets_[i];
        writes[i].dstBinding = 0;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i].pImageInfo = &fallback_img;
    }
    vkUpdateDescriptorSets(device_, slot_count, writes.data(), 0, nullptr);
    return true;
}

void VulkanDevice::destroy_hud_resources() {
    hud_vertex_count_ = 0;
    hud_vb_capacity_ = 0;
    hud_cpu_vertices_.clear();
    hud_batches_.clear();
    hud_vb_dirty_mask_ = 0u;
    ui_desc_sets_.fill(VK_NULL_HANDLE);
    if (hud_desc_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, hud_desc_pool_, nullptr);
        hud_desc_pool_ = VK_NULL_HANDLE;
    }
    for (auto& tex : ui_textures_) {
        destroy_gpu_texture(tex);
    }
    destroy_gpu_texture(ui_white_fallback_tex_);
    for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
        if (hud_vb_mapped_[i] != nullptr && hud_vb_mem_[i] != VK_NULL_HANDLE) {
            vkUnmapMemory(device_, hud_vb_mem_[i]);
            hud_vb_mapped_[i] = nullptr;
        }
        if (hud_vb_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, hud_vb_[i], nullptr); hud_vb_[i] = VK_NULL_HANDLE; }
        if (hud_vb_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, hud_vb_mem_[i], nullptr); hud_vb_mem_[i] = VK_NULL_HANDLE; }
    }
}

void VulkanDevice::destroy_sprite_resources() {
    sprite_batches_.clear();
    sprite_vb_vertex_cap_ = 0u;
    sprite_desc_sets_.clear();
    if (sprite_desc_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, sprite_desc_pool_, nullptr);
        sprite_desc_pool_ = VK_NULL_HANDLE;
    }
    for (auto& t : sprite_textures_) destroy_gpu_texture(t);
    sprite_textures_.clear();
    if (sprite_vb_ != VK_NULL_HANDLE) { vkDestroyBuffer(device_, sprite_vb_, nullptr); sprite_vb_ = VK_NULL_HANDLE; }
    if (sprite_vb_mem_ != VK_NULL_HANDLE) { vkFreeMemory(device_, sprite_vb_mem_, nullptr); sprite_vb_mem_ = VK_NULL_HANDLE; }
}

void VulkanDevice::destroy_swapchain_resources() {
    for (VkSemaphore sem : render_finished_semaphores_) {
        if (sem != VK_NULL_HANDLE) vkDestroySemaphore(device_, sem, nullptr);
    }
    render_finished_semaphores_.clear();
    images_in_flight_.clear();
    for (VkFramebuffer fb : framebuffers_) if (fb != VK_NULL_HANDLE) vkDestroyFramebuffer(device_, fb, nullptr);
    framebuffers_.clear();
    if (depth_image_view_ != VK_NULL_HANDLE) { vkDestroyImageView(device_, depth_image_view_, nullptr); depth_image_view_ = VK_NULL_HANDLE; }
    if (depth_image_ != VK_NULL_HANDLE) { vkDestroyImage(device_, depth_image_, nullptr); depth_image_ = VK_NULL_HANDLE; }
    if (depth_memory_ != VK_NULL_HANDLE) { vkFreeMemory(device_, depth_memory_, nullptr); depth_memory_ = VK_NULL_HANDLE; }
    for (VkImageView view : swapchain_image_views_) if (view != VK_NULL_HANDLE) vkDestroyImageView(device_, view, nullptr);
    swapchain_image_views_.clear();
    if (swapchain_ != VK_NULL_HANDLE) { vkDestroySwapchainKHR(device_, swapchain_, nullptr); swapchain_ = VK_NULL_HANDLE; }
}

void VulkanDevice::destroy_graphics_pipelines() {
    destroy_rt_gbuffer_pass_resources();
    if (hud_additive_pipeline_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, hud_additive_pipeline_, nullptr); hud_additive_pipeline_ = VK_NULL_HANDLE; }
    if (hud_pipeline_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, hud_pipeline_, nullptr); hud_pipeline_ = VK_NULL_HANDLE; }
    if (hud_pipeline_layout_ != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device_, hud_pipeline_layout_, nullptr); hud_pipeline_layout_ = VK_NULL_HANDLE; }
    if (sprite_pipeline_additive_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, sprite_pipeline_additive_, nullptr); sprite_pipeline_additive_ = VK_NULL_HANDLE; }
    if (sprite_pipeline_alpha_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, sprite_pipeline_alpha_, nullptr); sprite_pipeline_alpha_ = VK_NULL_HANDLE; }
    if (sprite_pipeline_layout_ != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device_, sprite_pipeline_layout_, nullptr); sprite_pipeline_layout_ = VK_NULL_HANDLE; }
    if (skybox_pipeline_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, skybox_pipeline_, nullptr); skybox_pipeline_ = VK_NULL_HANDLE; }
    if (skybox_pipeline_layout_ != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device_, skybox_pipeline_layout_, nullptr); skybox_pipeline_layout_ = VK_NULL_HANDLE; }
    if (decal_pipeline_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, decal_pipeline_, nullptr); decal_pipeline_ = VK_NULL_HANDLE; }
    if (world_pipeline_alpha_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, world_pipeline_alpha_, nullptr); world_pipeline_alpha_ = VK_NULL_HANDLE; }
    if (world_pipeline_additive_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, world_pipeline_additive_, nullptr); world_pipeline_additive_ = VK_NULL_HANDLE; }
    if (world_pipeline_alphatest_nocull_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, world_pipeline_alphatest_nocull_, nullptr); world_pipeline_alphatest_nocull_ = VK_NULL_HANDLE; }
    if (world_pipeline_alphatest_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, world_pipeline_alphatest_, nullptr); world_pipeline_alphatest_ = VK_NULL_HANDLE; }
    if (world_pipeline_nocull_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, world_pipeline_nocull_, nullptr); world_pipeline_nocull_ = VK_NULL_HANDLE; }
    if (world_pipeline_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, world_pipeline_, nullptr); world_pipeline_ = VK_NULL_HANDLE; }
    if (world_pipeline_layout_ != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device_, world_pipeline_layout_, nullptr); world_pipeline_layout_ = VK_NULL_HANDLE; }
}

void VulkanDevice::destroy_render_resources() {
    destroy_graphics_pipelines();
    destroy_scene_fx_resources();
    if (skybox_vb_ != VK_NULL_HANDLE) { vkDestroyBuffer(device_, skybox_vb_, nullptr); skybox_vb_ = VK_NULL_HANDLE; }
    if (skybox_vb_mem_ != VK_NULL_HANDLE) { vkFreeMemory(device_, skybox_vb_mem_, nullptr); skybox_vb_mem_ = VK_NULL_HANDLE; }
    if (single_tex_desc_layout_ != VK_NULL_HANDLE) { vkDestroyDescriptorSetLayout(device_, single_tex_desc_layout_, nullptr); single_tex_desc_layout_ = VK_NULL_HANDLE; }
    if (scene_fx_desc_layout_ != VK_NULL_HANDLE) { vkDestroyDescriptorSetLayout(device_, scene_fx_desc_layout_, nullptr); scene_fx_desc_layout_ = VK_NULL_HANDLE; }
    if (world_desc_layout_ != VK_NULL_HANDLE) { vkDestroyDescriptorSetLayout(device_, world_desc_layout_, nullptr); world_desc_layout_ = VK_NULL_HANDLE; }
    if (diffuse_sampler_ != VK_NULL_HANDLE) { vkDestroySampler(device_, diffuse_sampler_, nullptr); diffuse_sampler_ = VK_NULL_HANDLE; }
    if (lightmap_sampler_ != VK_NULL_HANDLE) { vkDestroySampler(device_, lightmap_sampler_, nullptr); lightmap_sampler_ = VK_NULL_HANDLE; }
    if (render_pass_ != VK_NULL_HANDLE) { vkDestroyRenderPass(device_, render_pass_, nullptr); render_pass_ = VK_NULL_HANDLE; }
    for (auto& f : frames_) {
        if (f.image_available != VK_NULL_HANDLE) vkDestroySemaphore(device_, f.image_available, nullptr);
        if (f.in_flight != VK_NULL_HANDLE) vkDestroyFence(device_, f.in_flight, nullptr);
        f = {};
    }
    if (command_pool_ != VK_NULL_HANDLE) { vkDestroyCommandPool(device_, command_pool_, nullptr); command_pool_ = VK_NULL_HANDLE; }
}

} // namespace gsr::rhi::vk_detail

#endif
