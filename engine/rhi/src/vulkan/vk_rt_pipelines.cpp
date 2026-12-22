#include "vulkan/vk_rt_context.hpp"

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>

namespace gsr::rhi::vk {

namespace {

constexpr u32 kSpirvMagicWord = 0x07230203u;

[[nodiscard]] u32 ceil_div(u32 value, u32 divisor) noexcept {
    return (divisor == 0u) ? 0u : ((value + divisor - 1u) / divisor);
}

[[nodiscard]] VkDescriptorImageInfo make_sampled_image_info(VkSampler sampler, const VkRtImage& img) noexcept {
    VkDescriptorImageInfo info{};
    info.sampler = sampler;
    info.imageView = img.view;
    info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    return info;
}

[[nodiscard]] VkDescriptorImageInfo make_storage_image_info(const VkRtImage& img) noexcept {
    VkDescriptorImageInfo info{};
    info.sampler = VK_NULL_HANDLE;
    info.imageView = img.view;
    info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    return info;
}

[[nodiscard]] VkWriteDescriptorSet make_buffer_write(
    VkDescriptorSet dst_set,
    u32 binding,
    VkDescriptorType type,
    const VkDescriptorBufferInfo* buf_info
) noexcept {
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = dst_set;
    w.dstBinding = binding;
    w.descriptorCount = 1u;
    w.descriptorType = type;
    w.pBufferInfo = buf_info;
    return w;
}

[[nodiscard]] VkWriteDescriptorSet make_image_write(
    VkDescriptorSet dst_set,
    u32 binding,
    VkDescriptorType type,
    const VkDescriptorImageInfo* img_info
) noexcept {
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = dst_set;
    w.dstBinding = binding;
    w.descriptorCount = 1u;
    w.descriptorType = type;
    w.pImageInfo = img_info;
    return w;
}

} // namespace

void VkRtContext::mark_all_descriptors_dirty() noexcept {
    lighting_desc_dirty_mask_ = kAllRtFrameSlotsMask;
    svgf_desc_dirty_mask_ = kAllRtFrameSlotsMask;
    composite_desc_dirty_mask_ = kAllRtFrameSlotsMask;
}

bool VkRtContext::ensure_descriptor_layouts_and_pool() {
    if (descriptors_initialized_) return true;
    if (!rt_supported_ || device_ == VK_NULL_HANDLE) return false;
#if !GSR_VK_HAS_RT_HEADERS
    return false;
#else
    auto make_binding = [](u32 binding, VkDescriptorType type) noexcept {
        VkDescriptorSetLayoutBinding b{};
        b.binding = binding;
        b.descriptorType = type;
        b.descriptorCount = 1u;
        b.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        return b;
    };

    auto create_layout = [&](
        VkRtComputePass pass,
        std::span<const VkDescriptorSetLayoutBinding> bindings,
        u32 push_constant_size
    ) -> bool {
        const std::size_t idx = static_cast<std::size_t>(pass);
        VkDescriptorSetLayoutCreateInfo dsl_ci{};
        dsl_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dsl_ci.bindingCount = static_cast<u32>(bindings.size());
        dsl_ci.pBindings = bindings.data();
        if (vkCreateDescriptorSetLayout(device_, &dsl_ci, nullptr, &desc_set_layouts_[idx]) != VK_SUCCESS) {
            desc_set_layouts_[idx] = VK_NULL_HANDLE;
            return false;
        }

        VkPushConstantRange pc_range{};
        pc_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        pc_range.offset = 0u;
        pc_range.size = push_constant_size;

        VkPipelineLayoutCreateInfo pl_ci{};
        pl_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pl_ci.setLayoutCount = 1u;
        pl_ci.pSetLayouts = &desc_set_layouts_[idx];
        pl_ci.pushConstantRangeCount = (push_constant_size > 0u) ? 1u : 0u;
        pl_ci.pPushConstantRanges = (push_constant_size > 0u) ? &pc_range : nullptr;
        if (vkCreatePipelineLayout(device_, &pl_ci, nullptr, &pipeline_layouts_[idx]) != VK_SUCCESS) {
            pipeline_layouts_[idx] = VK_NULL_HANDLE;
            return false;
        }
        return true;
    };

    // Pass 0: shaders/rt/rt_lighting.comp (set 0 bindings 0..14, 0B push constants).
    const std::array<VkDescriptorSetLayoutBinding, 15> lighting_bindings = {{
        make_binding(0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER),
        make_binding(1u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR),
        make_binding(2u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        make_binding(3u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        make_binding(4u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(5u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(6u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(7u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(8u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(9u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(10u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(11u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
        make_binding(12u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
        make_binding(13u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
        make_binding(14u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
    }};

    // Pass 1: shaders/rt/rt_svgf_temporal.comp (set 0 bindings 0..15, 0B push constants).
    const std::array<VkDescriptorSetLayoutBinding, 16> svgf_temp_bindings = {{
        make_binding(0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER),
        make_binding(1u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(2u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(3u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(4u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(5u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(6u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(7u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(8u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(9u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(10u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(11u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(12u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(13u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
        make_binding(14u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
        make_binding(15u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
    }};

    // Pass 2: shaders/rt/rt_svgf_atrous.comp (set 0 bindings 0..9, 32B AtrousPushConstants).
    const std::array<VkDescriptorSetLayoutBinding, 10> svgf_atrous_bindings = {{
        make_binding(0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER),
        make_binding(1u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(2u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(3u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(4u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(5u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(6u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(7u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
        make_binding(8u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
        make_binding(9u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
    }};

    // Pass 3: shaders/rt/rt_composite_debug.comp (set 0 bindings 0..15, 16B CompositePushConstants).
    const std::array<VkDescriptorSetLayoutBinding, 16> composite_bindings = {{
        make_binding(0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER),
        make_binding(1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        make_binding(2u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(3u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(4u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(5u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(6u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(7u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(8u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(9u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(10u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(11u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(12u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(13u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        make_binding(14u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
        make_binding(15u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
    }};

    bool ok = true;
    ok = ok && create_layout(VkRtComputePass::Lighting, lighting_bindings, 0u);
    ok = ok && create_layout(VkRtComputePass::SvgfTemporal, svgf_temp_bindings, 0u);
    ok = ok && create_layout(
        VkRtComputePass::SvgfAtrous, svgf_atrous_bindings, static_cast<u32>(sizeof(VkRtSvgfAtrousPushConstants))
    );
    ok = ok && create_layout(
        VkRtComputePass::CompositeDebug, composite_bindings, static_cast<u32>(sizeof(VkRtCompositeDebugPushConstants))
    );
    if (!ok) {
        destroy_descriptor_layouts_and_pool();
        return false;
    }

    const u32 atrous_sets_per_slot = kRtSvgfHistoryCount * 3u;
    const u32 total_sets = kMaxFramesInFlight * (1u + kRtSvgfHistoryCount + atrous_sets_per_slot + 1u);
    const std::array<VkDescriptorPoolSize, 5> pool_sizes = {{
        {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, kMaxFramesInFlight * 1u},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, total_sets},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kMaxFramesInFlight * (3u + 1u)},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         kMaxFramesInFlight * (7u + (kRtSvgfHistoryCount * 12u) + (atrous_sets_per_slot * 6u) + 12u)},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
         kMaxFramesInFlight * (3u + (kRtSvgfHistoryCount * 3u) + (atrous_sets_per_slot * 3u) + 2u)}
    }};

    VkDescriptorPoolCreateInfo pool_ci{};
    pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_ci.maxSets = total_sets;
    pool_ci.poolSizeCount = static_cast<u32>(pool_sizes.size());
    pool_ci.pPoolSizes = pool_sizes.data();
    if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &desc_pool_) != VK_SUCCESS) {
        desc_pool_ = VK_NULL_HANDLE;
        destroy_descriptor_layouts_and_pool();
        return false;
    }

    auto alloc_sets = [&](VkDescriptorSetLayout layout, std::span<VkDescriptorSet> out_sets) -> bool {
        std::vector<VkDescriptorSetLayout> layouts(out_sets.size(), layout);
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = desc_pool_;
        ai.descriptorSetCount = static_cast<u32>(out_sets.size());
        ai.pSetLayouts = layouts.data();
        return vkAllocateDescriptorSets(device_, &ai, out_sets.data()) == VK_SUCCESS;
    };

    ok = ok && alloc_sets(desc_set_layouts_[static_cast<std::size_t>(VkRtComputePass::Lighting)], lighting_desc_sets_);
    ok = ok && alloc_sets(desc_set_layouts_[static_cast<std::size_t>(VkRtComputePass::SvgfTemporal)], svgf_temporal_desc_sets_);
    ok = ok && alloc_sets(desc_set_layouts_[static_cast<std::size_t>(VkRtComputePass::SvgfAtrous)], svgf_atrous_desc_sets_);
    ok = ok && alloc_sets(desc_set_layouts_[static_cast<std::size_t>(VkRtComputePass::CompositeDebug)], composite_desc_sets_);
    if (!ok) {
        destroy_descriptor_layouts_and_pool();
        return false;
    }

    descriptors_initialized_ = true;
    mark_all_descriptors_dirty();
    return true;
#endif
}

void VkRtContext::destroy_descriptor_layouts_and_pool() {
    if (device_ != VK_NULL_HANDLE) {
        if (desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, desc_pool_, nullptr);
            desc_pool_ = VK_NULL_HANDLE;
        }
        for (std::size_t i = 0u; i < kRtComputePassCount; ++i) {
            if (pipeline_layouts_[i] != VK_NULL_HANDLE) {
                vkDestroyPipelineLayout(device_, pipeline_layouts_[i], nullptr);
                pipeline_layouts_[i] = VK_NULL_HANDLE;
            }
            if (desc_set_layouts_[i] != VK_NULL_HANDLE) {
                vkDestroyDescriptorSetLayout(device_, desc_set_layouts_[i], nullptr);
                desc_set_layouts_[i] = VK_NULL_HANDLE;
            }
        }
    }
    lighting_desc_sets_.fill(VK_NULL_HANDLE);
    svgf_temporal_desc_sets_.fill(VK_NULL_HANDLE);
    svgf_atrous_desc_sets_.fill(VK_NULL_HANDLE);
    composite_desc_sets_.fill(VK_NULL_HANDLE);
    descriptors_initialized_ = false;
    lighting_desc_dirty_mask_ = 0u;
    svgf_desc_dirty_mask_ = 0u;
    composite_desc_dirty_mask_ = 0u;
}

bool VkRtContext::create_compute_pipeline(
    VkRtComputePass pass,
    std::span<const u32> spirv_words,
    const char* entry_point
) {
    if (!rt_supported_ || device_ == VK_NULL_HANDLE || spirv_words.empty()) return false;
    const std::size_t idx = static_cast<std::size_t>(pass);
    if (idx >= kRtComputePassCount) return false;
    if (spirv_words[0] != kSpirvMagicWord) {
        core::log_warn("RHI/VulkanRT", "Rejected invalid SPIR-V module (bad magic header) for RT compute pass.");
        return false;
    }
    if (!ensure_descriptor_layouts_and_pool()) return false;

    VkShaderModuleCreateInfo sm_ci{};
    sm_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    sm_ci.codeSize = spirv_words.size() * sizeof(u32);
    sm_ci.pCode = spirv_words.data();

    VkShaderModule shader_module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device_, &sm_ci, nullptr, &shader_module) != VK_SUCCESS) {
        core::log_warn("RHI/VulkanRT", "vkCreateShaderModule failed for Vulkan RT compute shader.");
        return false;
    }

    VkPipelineShaderStageCreateInfo stage_ci{};
    stage_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stage_ci.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    stage_ci.module = shader_module;
    stage_ci.pName = (entry_point != nullptr && entry_point[0] != '\0') ? entry_point : "main";

    VkComputePipelineCreateInfo pipe_ci{};
    pipe_ci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipe_ci.stage = stage_ci;
    pipe_ci.layout = pipeline_layouts_[idx];

    VkPipeline new_pipeline = VK_NULL_HANDLE;
    const VkResult res = vkCreateComputePipelines(device_, pipeline_cache_, 1u, &pipe_ci, nullptr, &new_pipeline);
    vkDestroyShaderModule(device_, shader_module, nullptr);

    if (res != VK_SUCCESS || new_pipeline == VK_NULL_HANDLE) {
        core::log_warn("RHI/VulkanRT", "vkCreateComputePipelines failed for RT pass " + std::to_string(idx) + ".");
        return false;
    }

    if (compute_pipelines_[idx] != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        vkDestroyPipeline(device_, compute_pipelines_[idx], nullptr);
    }
    compute_pipelines_[idx] = new_pipeline;
    return true;
}

bool VkRtContext::create_compute_pipelines(const VkRtShaderModulesSpirv& spirv) {
    if (!rt_supported_ || device_ == VK_NULL_HANDLE) return false;
    if (!spirv.rt_lighting.empty()) (void)create_compute_pipeline(VkRtComputePass::Lighting, spirv.rt_lighting);
    if (!spirv.rt_svgf_temporal.empty()) (void)create_compute_pipeline(VkRtComputePass::SvgfTemporal, spirv.rt_svgf_temporal);
    if (!spirv.rt_svgf_atrous.empty()) (void)create_compute_pipeline(VkRtComputePass::SvgfAtrous, spirv.rt_svgf_atrous);
    if (!spirv.rt_composite_debug.empty()) (void)create_compute_pipeline(VkRtComputePass::CompositeDebug, spirv.rt_composite_debug);
    return all_compute_pipelines_ready();
}

void VkRtContext::destroy_compute_pipelines() {
    if (device_ != VK_NULL_HANDLE) {
        for (VkPipeline& pipe : compute_pipelines_) {
            if (pipe != VK_NULL_HANDLE) {
                vkDestroyPipeline(device_, pipe, nullptr);
                pipe = VK_NULL_HANDLE;
            }
        }
    } else {
        compute_pipelines_.fill(VK_NULL_HANDLE);
    }
}

bool VkRtContext::has_compute_pipeline(VkRtComputePass pass) const noexcept {
    const std::size_t idx = static_cast<std::size_t>(pass);
    return idx < kRtComputePassCount && compute_pipelines_[idx] != VK_NULL_HANDLE;
}

bool VkRtContext::all_compute_pipelines_ready() const noexcept {
    for (VkPipeline pipe : compute_pipelines_) {
        if (pipe == VK_NULL_HANDLE) return false;
    }
    return true;
}

void VkRtContext::refresh_lighting_descriptor_set(u32 frame_slot) {
    if (!descriptors_initialized_ || !targets_allocated_ || device_ == VK_NULL_HANDLE) return;
#if GSR_VK_HAS_RT_HEADERS
    const u32 slot = frame_slot % kMaxFramesInFlight;
    const u32 slot_bit = 1u << slot;
    if ((lighting_desc_dirty_mask_ & slot_bit) == 0u || tlas_.handle == VK_NULL_HANDLE) return;
    if (!ensure_default_scene_buffers() || !create_samplers()) return;

    const VkDescriptorSet dst_set = lighting_desc_sets_[slot];
    const VkSampler samp = clamp_point_sampler_;

    VkWriteDescriptorSetAccelerationStructureKHR as_write{};
    as_write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
    as_write.accelerationStructureCount = 1u;
    as_write.pAccelerationStructures = &tlas_.handle;

    VkWriteDescriptorSet tlas_desc{};
    tlas_desc.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    tlas_desc.pNext = &as_write;
    tlas_desc.dstSet = dst_set;
    tlas_desc.dstBinding = 1u;
    tlas_desc.descriptorCount = 1u;
    tlas_desc.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;

    const VkDescriptorBufferInfo ubo_info{frame_ubo_[slot].buffer, 0u, sizeof(VkRtFrameUniforms)};
    const VkDescriptorBufferInfo light_info{light_ssbo_[slot].buffer, 0u, VK_WHOLE_SIZE};
    const VkDescriptorBufferInfo mat_info{material_ssbo_.buffer, 0u, VK_WHOLE_SIZE};
    const bool has_tri_surfaces_buf = (tri_surfaces_ssbo_.buffer != VK_NULL_HANDLE);
    const VkDeviceSize desired_tri_surf_bytes = !tri_surfaces_cpu_.empty()
        ? (static_cast<VkDeviceSize>(tri_surfaces_cpu_.size()) * sizeof(RtTriangleSurface))
        : static_cast<VkDeviceSize>(sizeof(RtTriangleSurface));
    const VkDescriptorBufferInfo tri_surf_info{
        has_tri_surfaces_buf ? tri_surfaces_ssbo_.buffer : material_ssbo_.buffer,
        0u,
        has_tri_surfaces_buf
            ? std::min<VkDeviceSize>(
                  desired_tri_surf_bytes,
                  std::max<VkDeviceSize>(tri_surfaces_ssbo_.capacity, sizeof(RtTriangleSurface)))
            : VK_WHOLE_SIZE
    };

    const std::array<VkDescriptorImageInfo, 10> img_infos = {{
        make_sampled_image_info(samp, targets_.depth_hw),              // binding 4
        make_sampled_image_info(samp, targets_.linear_depth),          // binding 5
        make_sampled_image_info(samp, targets_.world_normal_roughness),// binding 6
        make_sampled_image_info(samp, targets_.diffuse_albedo),        // binding 7
        make_sampled_image_info(samp, targets_.specular_albedo),       // binding 8
        make_sampled_image_info(samp, targets_.reactive_mask),         // binding 9
        make_sampled_image_info(samp, targets_.classic_scene_color),   // binding 10
        make_storage_image_info(targets_.raw_noisy_diffuse_rt),        // binding 11
        make_storage_image_info(targets_.raw_noisy_specular_rt),       // binding 12
        make_storage_image_info(targets_.specular_hit_distance)        // binding 13
    }};

    const std::array<VkWriteDescriptorSet, 15> writes = {{
        make_buffer_write(dst_set, 0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &ubo_info),
        tlas_desc,
        make_buffer_write(dst_set, 2u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &light_info),
        make_buffer_write(dst_set, 3u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &mat_info),
        make_image_write(dst_set, 4u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_infos[0]),
        make_image_write(dst_set, 5u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_infos[1]),
        make_image_write(dst_set, 6u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_infos[2]),
        make_image_write(dst_set, 7u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_infos[3]),
        make_image_write(dst_set, 8u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_infos[4]),
        make_image_write(dst_set, 9u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_infos[5]),
        make_image_write(dst_set, 10u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_infos[6]),
        make_image_write(dst_set, 11u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &img_infos[7]),
        make_image_write(dst_set, 12u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &img_infos[8]),
        make_image_write(dst_set, 13u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &img_infos[9]),
        make_buffer_write(dst_set, 14u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &tri_surf_info)
    }};

    vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()), writes.data(), 0u, nullptr);
    lighting_desc_dirty_mask_ &= ~slot_bit;
#else
    (void)frame_slot;
#endif
}

void VkRtContext::refresh_svgf_and_composite_descriptor_sets(u32 frame_slot) {
    if (!descriptors_initialized_ || !targets_allocated_ || device_ == VK_NULL_HANDLE) return;
    const u32 slot = frame_slot % kMaxFramesInFlight;
    const u32 slot_bit = 1u << slot;
    if ((svgf_desc_dirty_mask_ & slot_bit) == 0u && (composite_desc_dirty_mask_ & slot_bit) == 0u) return;
    if (!ensure_default_scene_buffers() || !create_samplers()) return;

    const VkSampler samp = clamp_point_sampler_;
    const VkDescriptorBufferInfo ubo_info{frame_ubo_[slot].buffer, 0u, sizeof(VkRtFrameUniforms)};

    if ((svgf_desc_dirty_mask_ & slot_bit) != 0u) {
        // 1. rt_svgf_temporal.comp (bindings 0..15) for both history parities.
        for (u32 curr_parity = 0u; curr_parity < kRtSvgfHistoryCount; ++curr_parity) {
            const u32 prev_parity = curr_parity ^ 1u;
            const VkDescriptorSet dst_set = svgf_temporal_desc_sets_[slot * kRtSvgfHistoryCount + curr_parity];

            const std::array<VkDescriptorImageInfo, 15> img_infos = {{
                make_sampled_image_info(samp, targets_.raw_noisy_diffuse_rt),          // binding 1
                make_sampled_image_info(samp, targets_.raw_noisy_specular_rt),         // binding 2
                make_sampled_image_info(samp, targets_.linear_depth),                  // binding 3
                make_sampled_image_info(samp, targets_.world_normal_roughness),        // binding 4
                make_sampled_image_info(samp, targets_.motion_vectors),                // binding 5
                make_sampled_image_info(samp, targets_.reactive_mask),                 // binding 6
                make_sampled_image_info(samp, targets_.specular_hit_distance),         // binding 7
                make_sampled_image_info(samp, targets_.prev_linear_depth),             // binding 8
                make_sampled_image_info(samp, targets_.prev_world_normal_roughness),   // binding 9
                make_sampled_image_info(samp, targets_.svgf_diffuse_history[prev_parity]),  // binding 10
                make_sampled_image_info(samp, targets_.svgf_specular_history[prev_parity]), // binding 11
                make_sampled_image_info(samp, targets_.svgf_moments_history[prev_parity]),  // binding 12
                make_storage_image_info(targets_.svgf_diffuse_history[curr_parity]),        // binding 13
                make_storage_image_info(targets_.svgf_specular_history[curr_parity]),       // binding 14
                make_storage_image_info(targets_.svgf_moments_history[curr_parity])         // binding 15
            }};

            std::array<VkWriteDescriptorSet, 16> writes{};
            writes[0] = make_buffer_write(dst_set, 0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &ubo_info);
            for (u32 i = 0u; i < 12u; ++i) {
                writes[1u + i] = make_image_write(
                    dst_set, 1u + i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_infos[i]
                );
            }
            for (u32 i = 0u; i < 3u; ++i) {
                writes[13u + i] = make_image_write(
                    dst_set, 13u + i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &img_infos[12u + i]
                );
            }
            vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()), writes.data(), 0u, nullptr);
        }

        // 2. rt_svgf_atrous.comp (bindings 0..9) for both parities x 3 ping-pong stages:
        //    stage 0: history[curr_parity] -> atrous[0]
        //    stage 1: atrous[0]            -> atrous[1]
        //    stage 2: atrous[1]            -> atrous[0]
        for (u32 curr_parity = 0u; curr_parity < kRtSvgfHistoryCount; ++curr_parity) {
            for (u32 stage = 0u; stage < 3u; ++stage) {
                const VkRtImage* in_diff = (stage == 0u)
                    ? &targets_.svgf_diffuse_history[curr_parity]
                    : ((stage == 1u) ? &targets_.svgf_atrous_diffuse[0] : &targets_.svgf_atrous_diffuse[1]);
                const VkRtImage* in_spec = (stage == 0u)
                    ? &targets_.svgf_specular_history[curr_parity]
                    : ((stage == 1u) ? &targets_.svgf_atrous_specular[0] : &targets_.svgf_atrous_specular[1]);
                const VkRtImage* in_mom = (stage == 0u)
                    ? &targets_.svgf_moments_history[curr_parity]
                    : ((stage == 1u) ? &targets_.svgf_atrous_moments[0] : &targets_.svgf_atrous_moments[1]);
                const u32 out_idx = (stage == 1u) ? 1u : 0u;

                const std::size_t set_idx =
                    (static_cast<std::size_t>(slot) * kRtSvgfHistoryCount + curr_parity) * 3u + stage;
                const VkDescriptorSet dst_set = svgf_atrous_desc_sets_[set_idx];
                const std::array<VkDescriptorImageInfo, 9> img_infos = {{
                    make_sampled_image_info(samp, *in_diff),                         // binding 1
                    make_sampled_image_info(samp, *in_spec),                         // binding 2
                    make_sampled_image_info(samp, *in_mom),                          // binding 3
                    make_sampled_image_info(samp, targets_.linear_depth),            // binding 4
                    make_sampled_image_info(samp, targets_.world_normal_roughness),  // binding 5
                    make_sampled_image_info(samp, targets_.specular_hit_distance),   // binding 6
                    make_storage_image_info(targets_.svgf_atrous_diffuse[out_idx]),  // binding 7
                    make_storage_image_info(targets_.svgf_atrous_specular[out_idx]), // binding 8
                    make_storage_image_info(targets_.svgf_atrous_moments[out_idx])   // binding 9
                }};

                std::array<VkWriteDescriptorSet, 10> writes{};
                writes[0] = make_buffer_write(dst_set, 0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &ubo_info);
                for (u32 i = 0u; i < 6u; ++i) {
                    writes[1u + i] = make_image_write(
                        dst_set, 1u + i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_infos[i]
                    );
                }
                for (u32 i = 0u; i < 3u; ++i) {
                    writes[7u + i] = make_image_write(
                        dst_set, 7u + i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &img_infos[6u + i]
                    );
                }
                vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()), writes.data(), 0u, nullptr);
            }
        }
        svgf_desc_dirty_mask_ &= ~slot_bit;
    }

    if ((composite_desc_dirty_mask_ & slot_bit) != 0u) {
        // 3. rt_composite_debug.comp (bindings 0..15).
        const VkDescriptorSet dst_set = composite_desc_sets_[slot];
        const VkDescriptorBufferInfo mat_info{material_ssbo_.buffer, 0u, VK_WHOLE_SIZE};
        const VkSampler lin_samp = (clamp_linear_sampler_ != VK_NULL_HANDLE) ? clamp_linear_sampler_ : samp;
        const std::array<VkDescriptorImageInfo, 14> img_infos = {{
            make_sampled_image_info(lin_samp, targets_.classic_scene_color),    // binding 2 (RGBA16F)
            make_sampled_image_info(lin_samp, targets_.raw_noisy_diffuse_rt),   // binding 3 (RGBA16F)
            make_sampled_image_info(lin_samp, targets_.raw_noisy_specular_rt),  // binding 4 (RGBA16F)
            make_sampled_image_info(lin_samp, targets_.svgf_atrous_diffuse[0]), // binding 5 (RGBA16F)
            make_sampled_image_info(lin_samp, targets_.svgf_atrous_specular[0]),// binding 6 (RGBA16F)
            make_sampled_image_info(samp,     targets_.linear_depth),           // binding 7 (R32F -> point)
            make_sampled_image_info(lin_samp, targets_.motion_vectors),         // binding 8 (RG16F)
            make_sampled_image_info(lin_samp, targets_.world_normal_roughness), // binding 9 (RGBA16F)
            make_sampled_image_info(lin_samp, targets_.diffuse_albedo),         // binding 10 (RGBA16F)
            make_sampled_image_info(lin_samp, targets_.specular_albedo),        // binding 11 (RGBA16F)
            make_sampled_image_info(samp,     targets_.specular_hit_distance),  // binding 12 (R32F -> point)
            make_sampled_image_info(lin_samp, targets_.reactive_mask),          // binding 13 (R8_UNORM)
            make_storage_image_info(targets_.scene_color_hdr),                  // binding 14
            make_storage_image_info(targets_.hudless_color)                     // binding 15
        }};

        std::array<VkWriteDescriptorSet, 16> writes{};
        writes[0] = make_buffer_write(dst_set, 0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &ubo_info);
        writes[1] = make_buffer_write(dst_set, 1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &mat_info);
        for (u32 i = 0u; i < 12u; ++i) {
            writes[2u + i] = make_image_write(
                dst_set, 2u + i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_infos[i]
            );
        }
        writes[14] = make_image_write(dst_set, 14u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &img_infos[12]);
        writes[15] = make_image_write(dst_set, 15u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &img_infos[13]);
        vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()), writes.data(), 0u, nullptr);
        composite_desc_dirty_mask_ &= ~slot_bit;
    }
}

void VkRtContext::update_frame_uniforms(
    u32 frame_slot,
    const RayTracingConfig& cfg,
    const VkRtDispatchParams& params,
    bool use_denoised_rt
) {
    if (!rt_supported_ || device_ == VK_NULL_HANDLE || !ensure_default_scene_buffers()) return;
    const u32 slot = frame_slot % kMaxFramesInFlight;
    if (frame_ubo_[slot].mapped == nullptr) return;

    const f32 clamped_pre_exp = std::clamp(
        std::isfinite(params.pre_exposure) ? params.pre_exposure : cfg.pre_exposure,
        1e-4f,
        65536.0f
    );

    u32 flags = 0u;
    if (cfg.shadows) flags |= kRtFlagShadows;
    if (cfg.reflections) flags |= kRtFlagReflections;
    if (cfg.ao) flags |= kRtFlagAo;
    if (cfg.gi) flags |= kRtFlagGi;
    if (cfg.emissive) flags |= kRtFlagEmissive;
    if (temporal_reset_pending_ || !history_valid_) flags |= kRtFlagResetHistory;
    if (use_denoised_rt) flags |= kRtFlagUseDenoised;
    if (params.output_srgb) flags |= kRtFlagSrgbEncode;

    VkRtFrameUniforms ubo{};
    std::memcpy(ubo.view_proj, params.view_proj.m.data(), sizeof(ubo.view_proj));
    std::memcpy(ubo.inv_view_proj, params.inv_view_proj.m.data(), sizeof(ubo.inv_view_proj));
    std::memcpy(ubo.prev_view_proj, params.prev_view_proj.m.data(), sizeof(ubo.prev_view_proj));

    ubo.camera_pos_near[0] = params.camera_pos_yup.x;
    ubo.camera_pos_near[1] = params.camera_pos_yup.y;
    ubo.camera_pos_near[2] = params.camera_pos_yup.z;
    ubo.camera_pos_near[3] = params.camera_near;

    ubo.camera_fwd_far[0] = params.camera_fwd_yup.x;
    ubo.camera_fwd_far[1] = params.camera_fwd_yup.y;
    ubo.camera_fwd_far[2] = params.camera_fwd_yup.z;
    ubo.camera_fwd_far[3] = params.camera_far;

    ubo.sun_dir_intensity[0] = sun_direction_yup_.x;
    ubo.sun_dir_intensity[1] = sun_direction_yup_.y;
    ubo.sun_dir_intensity[2] = sun_direction_yup_.z;
    ubo.sun_dir_intensity[3] = has_sun_light_ ? 1.0f : 0.0f;

    ubo.sun_color_angular[0] = sun_color_linear_.x;
    ubo.sun_color_angular[1] = sun_color_linear_.y;
    ubo.sun_color_angular[2] = sun_color_linear_.z;
    ubo.sun_color_angular[3] = params.sun_angular_radius;

    ubo.sky_ambient_exposure[0] = sky_ambient_linear_.x;
    ubo.sky_ambient_exposure[1] = sky_ambient_linear_.y;
    ubo.sky_ambient_exposure[2] = sky_ambient_linear_.z;
    ubo.sky_ambient_exposure[3] = clamped_pre_exp;

    const u32 rw = targets_.render_extent.width;
    const u32 rh = targets_.render_extent.height;
    ubo.dims_frame[0] = rw;
    ubo.dims_frame[1] = rh;
    ubo.dims_frame[2] = targets_.display_extent.width;
    ubo.dims_frame[3] = targets_.display_extent.height;

    ubo.inv_dims_jitter[0] = (rw > 0u) ? (1.0f / static_cast<f32>(rw)) : 0.0f;
    ubo.inv_dims_jitter[1] = (rh > 0u) ? (1.0f / static_cast<f32>(rh)) : 0.0f;
    ubo.inv_dims_jitter[2] = params.jitter_pixels.x;
    ubo.inv_dims_jitter[3] = params.jitter_pixels.y;

    ubo.rt_params[0] = static_cast<u32>(cfg.mode);
    ubo.rt_params[1] = flags;
    ubo.rt_params[2] = active_frame_light_count_;
    ubo.rt_params[3] = params.frame_index;

    ubo.debug_mat_params[0] = static_cast<u32>(cfg.debug_view);
    ubo.debug_mat_params[1] = std::max<u32>(scene_stats_.material_count, 1u);
    ubo.debug_mat_params[2] = params.ao_samples;
    ubo.debug_mat_params[3] = params.gi_rays;

    ubo.rt_tuning[0] = params.ao_radius;
    ubo.rt_tuning[1] = params.ao_strength;
    ubo.rt_tuning[2] = params.gi_intensity;
    ubo.rt_tuning[3] = params.refl_max_roughness;

    ubo.fog_color_density[0] = params.fog.color.x;
    ubo.fog_color_density[1] = params.fog.color.y;
    ubo.fog_color_density[2] = params.fog.color.z;
    ubo.fog_color_density[3] = params.fog.enabled ? params.fog.density : 0.0f;

    const f32 safe_gamma = std::clamp(std::isfinite(params.gamma) ? params.gamma : 2.2f, 1.0f, 4.0f);
    ubo.fog_range_gamma[0] = params.fog.start_dist;
    ubo.fog_range_gamma[1] = params.fog.end_dist;
    ubo.fog_range_gamma[2] = safe_gamma;
    ubo.fog_range_gamma[3] = params.brightness;

    ubo.tone_nvg_params[0] = (params.exposure_scale > 0.0f) ? params.exposure_scale : 1.0f;
    ubo.tone_nvg_params[1] = params.nightvision_on ? 1.0f : 0.0f;
    ubo.tone_nvg_params[2] = params.time_seconds;
    ubo.tone_nvg_params[3] = params.overbright_scale;

    std::memcpy(ubo.lightstyles, params.lightstyles.data(), sizeof(ubo.lightstyles));
    std::memcpy(frame_ubo_[slot].mapped, &ubo, sizeof(ubo));
}

bool VkRtContext::record_rt_lighting_pass(
    VkCommandBuffer cmd,
    u32 frame_slot,
    const RayTracingConfig& cfg,
    const VkRtDispatchParams& params
) {
    if (!rt_supported_ || !targets_allocated_ || cmd == VK_NULL_HANDLE ||
        cfg.mode == RayTracingMode::Off || !has_valid_tlas() ||
        !has_compute_pipeline(VkRtComputePass::Lighting)) {
        return false;
    }

    const u32 slot = frame_slot % kMaxFramesInFlight;
    const RtDenoiserBackend effective_denoiser = resolve_effective_rt_denoiser(cfg, rt_caps_);
    const bool use_denoised =
        (effective_denoiser == RtDenoiserBackend::Svgf) &&
        has_compute_pipeline(VkRtComputePass::SvgfTemporal) &&
        has_compute_pipeline(VkRtComputePass::SvgfAtrous);
    update_frame_uniforms(slot, cfg, params, use_denoised);
    refresh_lighting_descriptor_set(slot);

    constexpr VkPipelineStageFlags kRtWriteStages =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
        VK_PIPELINE_STAGE_TRANSFER_BIT;
    constexpr VkAccessFlags kRtWriteAccess =
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_SHADER_WRITE_BIT |
        VK_ACCESS_TRANSFER_WRITE_BIT;
    auto to_sampled = [&](VkRtImage& img) {
        record_image_layout_transition(
            cmd, img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            kRtWriteStages, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            kRtWriteAccess, VK_ACCESS_SHADER_READ_BIT
        );
    };
    auto to_storage = [&](VkRtImage& img) {
        record_image_layout_transition(
            cmd, img, VK_IMAGE_LAYOUT_GENERAL,
            kRtWriteStages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            kRtWriteAccess | VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT
        );
    };

    to_sampled(targets_.depth_hw);
    to_sampled(targets_.linear_depth);
    to_sampled(targets_.world_normal_roughness);
    to_sampled(targets_.diffuse_albedo);
    to_sampled(targets_.specular_albedo);
    to_sampled(targets_.reactive_mask);
    to_sampled(targets_.classic_scene_color);
    to_storage(targets_.raw_noisy_diffuse_rt);
    to_storage(targets_.raw_noisy_specular_rt);
    to_storage(targets_.specular_hit_distance);

    const std::size_t pass_idx = static_cast<std::size_t>(VkRtComputePass::Lighting);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compute_pipelines_[pass_idx]);
    vkCmdBindDescriptorSets(
        cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layouts_[pass_idx],
        0u, 1u, &lighting_desc_sets_[slot], 0u, nullptr
    );
    vkCmdDispatch(
        cmd,
        ceil_div(targets_.render_extent.width, kRtWorkgroupSizeX),
        ceil_div(targets_.render_extent.height, kRtWorkgroupSizeY),
        1u
    );
    record_compute_to_compute_barrier(cmd);
    return true;
}

bool VkRtContext::record_svgf_denoise_passes(
    VkCommandBuffer cmd,
    u32 frame_slot,
    const RayTracingConfig& cfg,
    const VkRtDispatchParams& params,
    bool ai_denoiser_active
) {
    if (!rt_supported_ || !targets_allocated_ || cmd == VK_NULL_HANDLE || cfg.mode == RayTracingMode::Off) {
        return false;
    }

    // Strict denoiser mutual exclusion (docs/specs/RAY_TRACING.md §5):
    // NEVER stack built-in SVGF with NVIDIA DLSS-RR (sl.dlss_d) or AMD FSR Ray Regeneration.
    const RtDenoiserBackend effective_denoiser = resolve_effective_rt_denoiser(cfg, rt_caps_);
    const bool skip_svgf_for_ai =
        ai_denoiser_active ||
        effective_denoiser == RtDenoiserBackend::DlssRayReconstruction ||
        effective_denoiser == RtDenoiserBackend::FsrRayRegeneration;
    if (skip_svgf_for_ai || effective_denoiser != RtDenoiserBackend::Svgf) {
        return false;
    }
    if (!has_compute_pipeline(VkRtComputePass::SvgfTemporal) ||
        !has_compute_pipeline(VkRtComputePass::SvgfAtrous)) {
        return false;
    }

    const u32 slot = frame_slot % kMaxFramesInFlight;
    refresh_svgf_and_composite_descriptor_sets(slot);

    constexpr VkPipelineStageFlags kRtWriteStages =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
        VK_PIPELINE_STAGE_TRANSFER_BIT;
    constexpr VkAccessFlags kRtWriteAccess =
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_SHADER_WRITE_BIT |
        VK_ACCESS_TRANSFER_WRITE_BIT;
    auto to_sampled = [&](VkRtImage& img) {
        record_image_layout_transition(
            cmd, img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            kRtWriteStages, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            kRtWriteAccess, VK_ACCESS_SHADER_READ_BIT
        );
    };
    auto to_storage = [&](VkRtImage& img) {
        record_image_layout_transition(
            cmd, img, VK_IMAGE_LAYOUT_GENERAL,
            kRtWriteStages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            kRtWriteAccess | VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT
        );
    };

    const u32 group_x = ceil_div(targets_.render_extent.width, kRtWorkgroupSizeX);
    const u32 group_y = ceil_div(targets_.render_extent.height, kRtWorkgroupSizeY);
    const u32 curr_parity = svgf_history_parity_ & 1u;
    const u32 prev_parity = curr_parity ^ 1u;

    // 1. SVGF Temporal Accumulation & Moments Pass.
    {
        to_sampled(targets_.raw_noisy_diffuse_rt);
        to_sampled(targets_.raw_noisy_specular_rt);
        to_sampled(targets_.linear_depth);
        to_sampled(targets_.world_normal_roughness);
        to_sampled(targets_.motion_vectors);
        to_sampled(targets_.reactive_mask);
        to_sampled(targets_.specular_hit_distance);
        to_sampled(targets_.prev_linear_depth);
        to_sampled(targets_.prev_world_normal_roughness);
        to_sampled(targets_.svgf_diffuse_history[prev_parity]);
        to_sampled(targets_.svgf_specular_history[prev_parity]);
        to_sampled(targets_.svgf_moments_history[prev_parity]);

        to_storage(targets_.svgf_diffuse_history[curr_parity]);
        to_storage(targets_.svgf_specular_history[curr_parity]);
        to_storage(targets_.svgf_moments_history[curr_parity]);

        const std::size_t pass_idx = static_cast<std::size_t>(VkRtComputePass::SvgfTemporal);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compute_pipelines_[pass_idx]);
        vkCmdBindDescriptorSets(
            cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layouts_[pass_idx],
            0u, 1u, &svgf_temporal_desc_sets_[slot * kRtSvgfHistoryCount + curr_parity], 0u, nullptr
        );
        vkCmdDispatch(cmd, group_x, group_y, 1u);
        record_compute_to_compute_barrier(cmd);

        // Snapshot current depth & normal/roughness for next frame's disocclusion checks.
        record_copy_image(cmd, targets_.linear_depth, targets_.prev_linear_depth);
        record_copy_image(cmd, targets_.world_normal_roughness, targets_.prev_world_normal_roughness);
    }

    // 2. SVGF À-Trous Edge-Stopping Wavelet Spatial Filter (odd count lands in atrous[0]).
    {
        const std::size_t pass_idx = static_cast<std::size_t>(VkRtComputePass::SvgfAtrous);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compute_pipelines_[pass_idx]);

        u32 iter_count = std::clamp(params.atrous_iterations, 1u, kRtMaxAtrousIterations);
        if ((iter_count & 1u) == 0u) {
            iter_count = std::min(iter_count + 1u, kRtMaxAtrousIterations - 1u);
        }

        for (u32 iter = 0u; iter < iter_count; ++iter) {
            const u32 stage = (iter == 0u) ? 0u : (((iter & 1u) != 0u) ? 1u : 2u);
            if (stage == 0u) {
                to_sampled(targets_.svgf_diffuse_history[curr_parity]);
                to_sampled(targets_.svgf_specular_history[curr_parity]);
                to_sampled(targets_.svgf_moments_history[curr_parity]);
                to_storage(targets_.svgf_atrous_diffuse[0]);
                to_storage(targets_.svgf_atrous_specular[0]);
                to_storage(targets_.svgf_atrous_moments[0]);
            } else if (stage == 1u) {
                to_sampled(targets_.svgf_atrous_diffuse[0]);
                to_sampled(targets_.svgf_atrous_specular[0]);
                to_sampled(targets_.svgf_atrous_moments[0]);
                to_storage(targets_.svgf_atrous_diffuse[1]);
                to_storage(targets_.svgf_atrous_specular[1]);
                to_storage(targets_.svgf_atrous_moments[1]);
            } else {
                to_sampled(targets_.svgf_atrous_diffuse[1]);
                to_sampled(targets_.svgf_atrous_specular[1]);
                to_sampled(targets_.svgf_atrous_moments[1]);
                to_storage(targets_.svgf_atrous_diffuse[0]);
                to_storage(targets_.svgf_atrous_specular[0]);
                to_storage(targets_.svgf_atrous_moments[0]);
            }

            const std::size_t set_idx =
                (static_cast<std::size_t>(slot) * kRtSvgfHistoryCount + curr_parity) * 3u + stage;
            vkCmdBindDescriptorSets(
                cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layouts_[pass_idx],
                0u, 1u, &svgf_atrous_desc_sets_[set_idx], 0u, nullptr
            );

            VkRtSvgfAtrousPushConstants pc{};
            pc.step_size = static_cast<i32>(1u << iter);
            pc.iteration_index = static_cast<i32>(iter);
            vkCmdPushConstants(
                cmd, pipeline_layouts_[pass_idx], VK_SHADER_STAGE_COMPUTE_BIT,
                0u, static_cast<u32>(sizeof(pc)), &pc
            );
            vkCmdDispatch(cmd, group_x, group_y, 1u);
            record_compute_to_compute_barrier(cmd);
        }
    }

    svgf_history_parity_ ^= 1u;
    history_valid_ = true;
    temporal_reset_pending_ = false;
    return true;
}

bool VkRtContext::record_composite_debug_pass(
    VkCommandBuffer cmd,
    u32 frame_slot,
    const RayTracingConfig& cfg,
    const VkRtDispatchParams& params,
    bool ai_denoiser_active,
    bool upscaler_active
) {
    if (!rt_supported_ || !targets_allocated_ || cmd == VK_NULL_HANDLE ||
        cfg.mode == RayTracingMode::Off || !has_compute_pipeline(VkRtComputePass::CompositeDebug)) {
        return false;
    }

    const u32 slot = frame_slot % kMaxFramesInFlight;
    const RtDenoiserBackend effective_denoiser = resolve_effective_rt_denoiser(cfg, rt_caps_);
    const bool ai_active =
        ai_denoiser_active ||
        effective_denoiser == RtDenoiserBackend::DlssRayReconstruction ||
        effective_denoiser == RtDenoiserBackend::FsrRayRegeneration;
    const bool use_denoised =
        !ai_active &&
        (effective_denoiser == RtDenoiserBackend::Svgf) &&
        has_compute_pipeline(VkRtComputePass::SvgfTemporal) &&
        has_compute_pipeline(VkRtComputePass::SvgfAtrous);

    // Ensure u_frame reflects the final denoiser/debug state (even if called standalone).
    update_frame_uniforms(slot, cfg, params, use_denoised);
    refresh_svgf_and_composite_descriptor_sets(slot);

    constexpr VkPipelineStageFlags kRtWriteStages =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
        VK_PIPELINE_STAGE_TRANSFER_BIT;
    constexpr VkAccessFlags kRtWriteAccess =
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_SHADER_WRITE_BIT |
        VK_ACCESS_TRANSFER_WRITE_BIT;
    auto to_sampled = [&](VkRtImage& img) {
        record_image_layout_transition(
            cmd, img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            kRtWriteStages, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            kRtWriteAccess, VK_ACCESS_SHADER_READ_BIT
        );
    };
    auto to_storage = [&](VkRtImage& img) {
        record_image_layout_transition(
            cmd, img, VK_IMAGE_LAYOUT_GENERAL,
            kRtWriteStages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            kRtWriteAccess | VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT
        );
    };

    to_sampled(targets_.classic_scene_color);
    to_sampled(targets_.raw_noisy_diffuse_rt);
    to_sampled(targets_.raw_noisy_specular_rt);
    to_sampled(targets_.svgf_atrous_diffuse[0]);
    to_sampled(targets_.svgf_atrous_specular[0]);
    to_sampled(targets_.linear_depth);
    to_sampled(targets_.motion_vectors);
    to_sampled(targets_.world_normal_roughness);
    to_sampled(targets_.diffuse_albedo);
    to_sampled(targets_.specular_albedo);
    to_sampled(targets_.specular_hit_distance);
    to_sampled(targets_.reactive_mask);
    to_storage(targets_.scene_color_hdr);
    to_storage(targets_.hudless_color);

    u32 output_flags = params.output_srgb ? kRtCompositeForceSrgbBit : kRtCompositeForceLinearBit;
    if (params.classic_scene_is_srgb) output_flags |= kRtCompositeClassicIsSrgbBit;
    (void)upscaler_active;

    VkRtCompositeDebugPushConstants pc{};
    pc.debug_override = static_cast<u32>(cfg.debug_view);
    pc.output_flags = output_flags;
    pc.exposure_scale = params.exposure_scale;

    const std::size_t pass_idx = static_cast<std::size_t>(VkRtComputePass::CompositeDebug);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compute_pipelines_[pass_idx]);
    vkCmdBindDescriptorSets(
        cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layouts_[pass_idx],
        0u, 1u, &composite_desc_sets_[slot], 0u, nullptr
    );
    vkCmdPushConstants(
        cmd, pipeline_layouts_[pass_idx], VK_SHADER_STAGE_COMPUTE_BIT,
        0u, static_cast<u32>(sizeof(pc)), &pc
    );

    const u32 dispatch_w = std::max(targets_.render_extent.width, targets_.display_extent.width);
    const u32 dispatch_h = std::max(targets_.render_extent.height, targets_.display_extent.height);
    vkCmdDispatch(cmd, ceil_div(dispatch_w, kRtWorkgroupSizeX), ceil_div(dispatch_h, kRtWorkgroupSizeY), 1u);
    record_compute_to_compute_barrier(cmd);

    temporal_reset_pending_ = false;
    return true;
}

bool VkRtContext::record_rt_passes(
    VkCommandBuffer cmd,
    u32 frame_slot,
    const RayTracingConfig& cfg,
    const VkRtDispatchParams& params,
    bool ai_denoiser_active,
    bool upscaler_active
) {
    if (!rt_supported_ || !targets_allocated_ || cfg.mode == RayTracingMode::Off) return false;
    if (!record_rt_lighting_pass(cmd, frame_slot, cfg, params)) return false;

    // Automatically bypassed whenever DLSS-RR / FSR-RR is active (never stacks denoisers).
    (void)record_svgf_denoise_passes(cmd, frame_slot, cfg, params, ai_denoiser_active);

    return record_composite_debug_pass(cmd, frame_slot, cfg, params, ai_denoiser_active, upscaler_active);
}

} // namespace gsr::rhi::vk

#endif // defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
