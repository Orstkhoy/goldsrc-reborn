#include "vulkan/vk_rt_context.hpp"

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN

#include <limits>
#include <string>

namespace gsr::rhi::vk {

namespace {

constexpr u32 kInvalidMemoryType = std::numeric_limits<u32>::max();

} // namespace

bool VkRtContext::create_rt_image(
    Extent2D extent,
    VkFormat format,
    VkImageUsageFlags usage,
    VkImageAspectFlags aspect,
    VkRtImage& out_img
) {
    out_img = {};
    if (device_ == VK_NULL_HANDLE ||
        physical_device_ == VK_NULL_HANDLE ||
        extent.width == 0u ||
        extent.height == 0u) {
        return false;
    }

    VkFormatProperties fmt_props{};
    vkGetPhysicalDeviceFormatProperties(physical_device_, format, &fmt_props);
    VkImageUsageFlags safe_usage = usage;
    if ((safe_usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0u &&
        (fmt_props.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) == 0u) {
        safe_usage &= ~VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    if ((safe_usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0u &&
        (fmt_props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) == 0u) {
        return false;
    }
    if ((safe_usage & VK_IMAGE_USAGE_STORAGE_BIT) != 0u &&
        (fmt_props.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) == 0u) {
        core::log_warn(
            "RHI/VulkanRT",
            "Vulkan format " + std::to_string(static_cast<int>(format)) +
                " lacks STORAGE_IMAGE support; cannot create RT target."
        );
        return false;
    }

    VkImageCreateInfo img_ci{};
    img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_ci.imageType = VK_IMAGE_TYPE_2D;
    img_ci.format = format;
    img_ci.extent = {extent.width, extent.height, 1u};
    img_ci.mipLevels = 1u;
    img_ci.arrayLayers = 1u;
    img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_ci.usage = safe_usage;
    img_ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (vkCreateImage(device_, &img_ci, nullptr, &out_img.image) != VK_SUCCESS) {
        out_img = {};
        return false;
    }

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, out_img.image, &req);
    const u32 mem_type = find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mem_type == kInvalidMemoryType) {
        vkDestroyImage(device_, out_img.image, nullptr);
        out_img = {};
        return false;
    }

    VkMemoryAllocateInfo alloc_info{};
    alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc_info.allocationSize = req.size;
    alloc_info.memoryTypeIndex = mem_type;
    if (vkAllocateMemory(device_, &alloc_info, nullptr, &out_img.memory) != VK_SUCCESS ||
        vkBindImageMemory(device_, out_img.image, out_img.memory, 0u) != VK_SUCCESS) {
        if (out_img.memory != VK_NULL_HANDLE) vkFreeMemory(device_, out_img.memory, nullptr);
        vkDestroyImage(device_, out_img.image, nullptr);
        out_img = {};
        return false;
    }

    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = out_img.image;
    view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_ci.format = format;
    view_ci.subresourceRange = {aspect, 0u, 1u, 0u, 1u};
    if (vkCreateImageView(device_, &view_ci, nullptr, &out_img.view) != VK_SUCCESS) {
        vkDestroyImage(device_, out_img.image, nullptr);
        vkFreeMemory(device_, out_img.memory, nullptr);
        out_img = {};
        return false;
    }

    out_img.format = format;
    out_img.current_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    out_img.extent = extent;
    out_img.aspect_mask = aspect;
    out_img.alloc_size = req.size;
    allocated_vram_bytes_ += static_cast<u64>(req.size);
    return true;
}

void VkRtContext::destroy_rt_image(VkRtImage& img) {
    if (device_ != VK_NULL_HANDLE) {
        if (img.view != VK_NULL_HANDLE) vkDestroyImageView(device_, img.view, nullptr);
        if (img.image != VK_NULL_HANDLE) vkDestroyImage(device_, img.image, nullptr);
        if (img.memory != VK_NULL_HANDLE) vkFreeMemory(device_, img.memory, nullptr);
    }
    allocated_vram_bytes_ = (allocated_vram_bytes_ >= static_cast<u64>(img.alloc_size))
        ? (allocated_vram_bytes_ - static_cast<u64>(img.alloc_size))
        : 0u;
    img = {};
}

bool VkRtContext::create_samplers() {
    if (device_ == VK_NULL_HANDLE) return false;
    if (clamp_linear_sampler_ == VK_NULL_HANDLE) {
        VkSamplerCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        ci.magFilter = VK_FILTER_LINEAR;
        ci.minFilter = VK_FILTER_LINEAR;
        ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        ci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        ci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        ci.maxLod = 1.0f;
        if (vkCreateSampler(device_, &ci, nullptr, &clamp_linear_sampler_) != VK_SUCCESS) {
            clamp_linear_sampler_ = VK_NULL_HANDLE;
            return false;
        }
    }
    if (clamp_point_sampler_ == VK_NULL_HANDLE) {
        VkSamplerCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        ci.magFilter = VK_FILTER_NEAREST;
        ci.minFilter = VK_FILTER_NEAREST;
        ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        ci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        ci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        ci.maxLod = 1.0f;
        if (vkCreateSampler(device_, &ci, nullptr, &clamp_point_sampler_) != VK_SUCCESS) {
            clamp_point_sampler_ = VK_NULL_HANDLE;
            return false;
        }
    }
    return true;
}

void VkRtContext::destroy_samplers() {
    if (device_ != VK_NULL_HANDLE) {
        if (clamp_linear_sampler_ != VK_NULL_HANDLE) {
            vkDestroySampler(device_, clamp_linear_sampler_, nullptr);
            clamp_linear_sampler_ = VK_NULL_HANDLE;
        }
        if (clamp_point_sampler_ != VK_NULL_HANDLE) {
            vkDestroySampler(device_, clamp_point_sampler_, nullptr);
            clamp_point_sampler_ = VK_NULL_HANDLE;
        }
    }
}

bool VkRtContext::ensure_targets(
    const RayTracingConfig& cfg,
    Extent2D render_extent,
    Extent2D display_extent
) {
    // Zero-VRAM invariant (docs/specs/RAY_TRACING.md §1.4): keep zero RT targets allocated while r_rt_mode == 0.
    if (cfg.mode == RayTracingMode::Off) {
        if (targets_allocated_) {
            if (device_ != VK_NULL_HANDLE) vkDeviceWaitIdle(device_);
            destroy_targets();
        }
        return true;
    }

    if (!rt_supported_ || device_ == VK_NULL_HANDLE ||
        render_extent.width == 0u || render_extent.height == 0u ||
        display_extent.width == 0u || display_extent.height == 0u) {
        return false;
    }

    if (targets_allocated_ &&
        targets_.render_extent.width == render_extent.width &&
        targets_.render_extent.height == render_extent.height &&
        targets_.display_extent.width == display_extent.width &&
        targets_.display_extent.height == display_extent.height) {
        return true;
    }

    vkDeviceWaitIdle(device_);
    destroy_targets();

    if (!create_samplers() || !ensure_default_scene_buffers()) {
        destroy_targets();
        return false;
    }

    const VkImageUsageFlags depth_usage =
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    const VkImageUsageFlags gbuf_color_usage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const VkImageUsageFlags storage_only_usage =
        VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_STORAGE_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const VkImageUsageFlags hdr_scene_usage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_STORAGE_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const VkImageUsageFlags upscaled_usage =
        VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_STORAGE_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    bool ok = true;
    ok = ok && create_rt_image(render_extent, VK_FORMAT_D32_SFLOAT, depth_usage, VK_IMAGE_ASPECT_DEPTH_BIT, targets_.depth_hw);
    ok = ok && create_rt_image(render_extent, VK_FORMAT_D32_SFLOAT, depth_usage, VK_IMAGE_ASPECT_DEPTH_BIT, targets_.viewmodel_depth_hw);
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R16G16B16A16_SFLOAT, hdr_scene_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.classic_scene_color);

    // G-Buffer & DLSS-RR / FSR 4 / SVGF guide targets (render resolution).
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R32_SFLOAT, gbuf_color_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.linear_depth);
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R16G16_SFLOAT, gbuf_color_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.motion_vectors);
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R16G16B16A16_SFLOAT, gbuf_color_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.world_normal_roughness);
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R16G16B16A16_SFLOAT, gbuf_color_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.diffuse_albedo);
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R16G16B16A16_SFLOAT, gbuf_color_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.specular_albedo);
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R32_SFLOAT, storage_only_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.specular_hit_distance);
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R8_UNORM, gbuf_color_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.reactive_mask);
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R8_UNORM, gbuf_color_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.transparency_mask);

    // Previous-frame depth & normal/roughness history for SVGF temporal disocclusion checks.
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R32_SFLOAT, storage_only_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.prev_linear_depth);
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R16G16B16A16_SFLOAT, storage_only_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.prev_world_normal_roughness);

    // Raw 1-spp linear HDR RayQuery radiance targets (render resolution).
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R16G16B16A16_SFLOAT, storage_only_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.raw_noisy_diffuse_rt);
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R16G16B16A16_SFLOAT, storage_only_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.raw_noisy_specular_rt);

    // Ping-pong SVGF history, moments (rgba32f), and À-Trous spatial buffers (render resolution).
    for (u32 i = 0u; i < kRtSvgfHistoryCount; ++i) {
        ok = ok && create_rt_image(render_extent, VK_FORMAT_R16G16B16A16_SFLOAT, storage_only_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.svgf_diffuse_history[i]);
        ok = ok && create_rt_image(render_extent, VK_FORMAT_R16G16B16A16_SFLOAT, storage_only_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.svgf_specular_history[i]);
        ok = ok && create_rt_image(render_extent, VK_FORMAT_R32G32B32A32_SFLOAT, storage_only_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.svgf_moments_history[i]);
    }
    for (u32 i = 0u; i < kRtAtrousPingPongCount; ++i) {
        ok = ok && create_rt_image(render_extent, VK_FORMAT_R16G16B16A16_SFLOAT, storage_only_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.svgf_atrous_diffuse[i]);
        ok = ok && create_rt_image(render_extent, VK_FORMAT_R16G16B16A16_SFLOAT, storage_only_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.svgf_atrous_specular[i]);
        ok = ok && create_rt_image(render_extent, VK_FORMAT_R32G32B32A32_SFLOAT, storage_only_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.svgf_atrous_moments[i]);
    }

    // Composited linear HDR (render resolution) & display-resolution post-upscale + HudlessColor.
    ok = ok && create_rt_image(render_extent, VK_FORMAT_R16G16B16A16_SFLOAT, hdr_scene_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.scene_color_hdr);
    ok = ok && create_rt_image(display_extent, VK_FORMAT_R16G16B16A16_SFLOAT, upscaled_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.upscaled_color_hdr);
    ok = ok && create_rt_image(display_extent, VK_FORMAT_R8G8B8A8_UNORM, hdr_scene_usage, VK_IMAGE_ASPECT_COLOR_BIT, targets_.hudless_color);

    if (!ok) {
        core::log_warn("RHI/VulkanRT", "Failed to allocate Vulkan RT G-Buffer/SVGF/HDR targets; rolling back.");
        destroy_targets();
        return false;
    }

    targets_.render_extent = render_extent;
    targets_.display_extent = display_extent;
    targets_allocated_ = true;
    svgf_history_parity_ = 0u;
    history_valid_ = false;
    temporal_reset_pending_ = true;
    mark_all_descriptors_dirty();

    const u64 mb = allocated_vram_bytes_ / (1024ull * 1024ull);
    core::log_info(
        "RHI/VulkanRT",
        "Allocated RT guide-buffer/SVGF/HDR/HudlessColor targets (render=" +
            std::to_string(render_extent.width) + "x" + std::to_string(render_extent.height) +
            ", display=" + std::to_string(display_extent.width) + "x" +
            std::to_string(display_extent.height) + ", total RT VRAM ~" + std::to_string(mb) + " MiB)."
    );
    return true;
}

void VkRtContext::destroy_targets() {
    destroy_rt_image(targets_.depth_hw);
    destroy_rt_image(targets_.viewmodel_depth_hw);
    destroy_rt_image(targets_.classic_scene_color);
    destroy_rt_image(targets_.linear_depth);
    destroy_rt_image(targets_.motion_vectors);
    destroy_rt_image(targets_.world_normal_roughness);
    destroy_rt_image(targets_.diffuse_albedo);
    destroy_rt_image(targets_.specular_albedo);
    destroy_rt_image(targets_.specular_hit_distance);
    destroy_rt_image(targets_.reactive_mask);
    destroy_rt_image(targets_.transparency_mask);
    destroy_rt_image(targets_.prev_linear_depth);
    destroy_rt_image(targets_.prev_world_normal_roughness);
    destroy_rt_image(targets_.raw_noisy_diffuse_rt);
    destroy_rt_image(targets_.raw_noisy_specular_rt);
    for (u32 i = 0u; i < kRtSvgfHistoryCount; ++i) {
        destroy_rt_image(targets_.svgf_diffuse_history[i]);
        destroy_rt_image(targets_.svgf_specular_history[i]);
        destroy_rt_image(targets_.svgf_moments_history[i]);
    }
    for (u32 i = 0u; i < kRtAtrousPingPongCount; ++i) {
        destroy_rt_image(targets_.svgf_atrous_diffuse[i]);
        destroy_rt_image(targets_.svgf_atrous_specular[i]);
        destroy_rt_image(targets_.svgf_atrous_moments[i]);
    }
    destroy_rt_image(targets_.scene_color_hdr);
    destroy_rt_image(targets_.upscaled_color_hdr);
    destroy_rt_image(targets_.hudless_color);

    targets_.render_extent = {};
    targets_.display_extent = {};
    targets_allocated_ = false;
    history_valid_ = false;
    temporal_reset_pending_ = true;
}

void VkRtContext::record_image_layout_transition(
    VkCommandBuffer cmd,
    VkRtImage& img,
    VkImageLayout new_layout,
    VkPipelineStageFlags src_stage,
    VkPipelineStageFlags dst_stage,
    VkAccessFlags src_access,
    VkAccessFlags dst_access
) const {
    if (cmd == VK_NULL_HANDLE || img.image == VK_NULL_HANDLE || img.current_layout == new_layout) {
        return;
    }

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = src_access;
    barrier.dstAccessMask = dst_access;
    barrier.oldLayout = img.current_layout;
    barrier.newLayout = new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = img.image;
    barrier.subresourceRange = {img.aspect_mask, 0u, 1u, 0u, 1u};

    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier);
    img.current_layout = new_layout;
}

void VkRtContext::record_copy_image(VkCommandBuffer cmd, VkRtImage& src, VkRtImage& dst) const {
    if (cmd == VK_NULL_HANDLE || src.image == VK_NULL_HANDLE || dst.image == VK_NULL_HANDLE) return;
    if (src.extent.width != dst.extent.width || src.extent.height != dst.extent.height) return;

    record_image_layout_transition(
        cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT
    );
    record_image_layout_transition(
        cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT
    );

    VkImageCopy region{};
    region.srcSubresource = {src.aspect_mask, 0u, 0u, 1u};
    region.dstSubresource = {dst.aspect_mask, 0u, 0u, 1u};
    region.extent = {src.extent.width, src.extent.height, 1u};
    vkCmdCopyImage(
        cmd,
        src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        dst.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        1u, &region
    );

    record_image_layout_transition(
        cmd, src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT
    );
    record_image_layout_transition(
        cmd, dst, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT
    );
}

void VkRtContext::record_compute_to_compute_barrier(VkCommandBuffer cmd) const {
    if (cmd == VK_NULL_HANDLE) return;
    VkMemoryBarrier mem_barrier{};
    mem_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mem_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mem_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;

    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0u,
        1u, &mem_barrier,
        0u, nullptr,
        0u, nullptr
    );
}

} // namespace gsr::rhi::vk

#endif // defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
