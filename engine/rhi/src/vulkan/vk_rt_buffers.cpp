#include "vulkan/vk_rt_context.hpp"

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN

#include <algorithm>
#include <cstring>
#include <limits>
#include <string>

namespace gsr::rhi::vk {

namespace {

constexpr u32 kInvalidMemoryType = std::numeric_limits<u32>::max();

[[nodiscard]] bool ranges_overlap(u32 a_start, u32 a_count, u32 b_start, u32 b_count) noexcept {
    if (a_count == 0u || b_count == 0u) return false;
    const u64 a_end = static_cast<u64>(a_start) + static_cast<u64>(a_count);
    const u64 b_end = static_cast<u64>(b_start) + static_cast<u64>(b_count);
    return static_cast<u64>(a_start) < b_end && static_cast<u64>(b_start) < a_end;
}

} // namespace

VkRtContext::~VkRtContext() {
    shutdown();
}

bool VkRtContext::initialize(const VkRtInitDesc& desc) {
    if (initialized_) {
        shutdown();
    }
    if (desc.physical_device == VK_NULL_HANDLE || desc.device == VK_NULL_HANDLE) {
        core::log_warn("RHI/VulkanRT", "VkRtContext::initialize called with null Vulkan handles; no-op mode.");
        return false;
    }

    instance_ = desc.instance;
    physical_device_ = desc.physical_device;
    device_ = desc.device;
    graphics_queue_ = desc.graphics_queue;
    graphics_queue_family_ = desc.graphics_queue_family;
    graphics_queue_index_ = desc.graphics_queue_index;
    const bool has_dedicated_compute = (desc.compute_queue != VK_NULL_HANDLE);
    compute_queue_ = has_dedicated_compute ? desc.compute_queue : desc.graphics_queue;
    compute_queue_family_ = has_dedicated_compute ? desc.compute_queue_family : desc.graphics_queue_family;
    compute_queue_index_ = has_dedicated_compute ? desc.compute_queue_index : desc.graphics_queue_index;
    optical_flow_queue_ = desc.optical_flow_queue;
    optical_flow_queue_family_ = desc.optical_flow_queue_family;
    optical_flow_queue_index_ = desc.optical_flow_queue_index;
    use_native_optical_flow_ = desc.use_native_optical_flow;
    command_pool_ = desc.command_pool;
    pipeline_cache_ = desc.pipeline_cache;
    rt_caps_ = desc.rt_caps;
    api_version_ = desc.api_version;
    tile_based_gpu_ = desc.tile_based_gpu;
    min_scratch_alignment_ = kRtDefaultScratchAlignment;
    rt_supported_ = false;
    initialized_ = true;

#if GSR_VK_HAS_RT_HEADERS
    const bool has_bda_fn =
#if defined(VK_VERSION_1_2)
        (vkGetBufferDeviceAddress != nullptr) ||
#endif
#if defined(VK_KHR_buffer_device_address)
        (vkGetBufferDeviceAddressKHR != nullptr) ||
#endif
        false;

    const bool has_as_fns =
        (vkCreateAccelerationStructureKHR != nullptr) &&
        (vkDestroyAccelerationStructureKHR != nullptr) &&
        (vkGetAccelerationStructureBuildSizesKHR != nullptr) &&
        (vkGetAccelerationStructureDeviceAddressKHR != nullptr) &&
        (vkCmdBuildAccelerationStructuresKHR != nullptr) &&
        (vkCmdCopyAccelerationStructureKHR != nullptr) &&
        (vkCmdWriteAccelerationStructuresPropertiesKHR != nullptr);

    if (api_version_ >= VK_API_VERSION_1_2 && rt_caps_.inline_ray_query_supported && has_bda_fn && has_as_fns) {
        rt_supported_ = true;
        if (vkGetPhysicalDeviceProperties2 != nullptr) {
            VkPhysicalDeviceAccelerationStructurePropertiesKHR as_props{};
            as_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
            VkPhysicalDeviceProperties2 props2{};
            props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            props2.pNext = &as_props;
            vkGetPhysicalDeviceProperties2(physical_device_, &props2);
            if (as_props.minAccelerationStructureScratchOffsetAlignment >= 16u) {
                min_scratch_alignment_ = static_cast<VkDeviceSize>(
                    as_props.minAccelerationStructureScratchOffsetAlignment
                );
            }
        }
        core::log_info(
            "RHI/VulkanRT",
            "Vulkan 1.2+ RayQuery context ready (lazy zero-VRAM mode until r_rt_mode > 0; scratch alignment=" +
                std::to_string(static_cast<u64>(min_scratch_alignment_)) + "B)."
        );
    } else {
        core::log_info(
            "RHI/VulkanRT",
            "Vulkan RayQuery unavailable on Vulkan " +
                std::to_string(VK_VERSION_MAJOR(api_version_)) + "." +
                std::to_string(VK_VERSION_MINOR(api_version_)) + "; zero-VRAM no-op mode."
        );
    }
#else
    core::log_info("RHI/VulkanRT", "Built without VK_KHR_ray_query headers; VkRtContext no-op mode.");
#endif

    // Zero VRAM allocated during initialize() — targets, SSBOs, and ASes allocate lazily when r_rt_mode > 0.
    return true;
}

void VkRtContext::shutdown() {
    if (!initialized_ && device_ == VK_NULL_HANDLE) {
        return;
    }
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
    }

    destroy_compute_pipelines();
    destroy_descriptor_layouts_and_pool();
    destroy_targets();
    destroy_samplers();
    destroy_acceleration_structures();
    destroy_scene_buffers();

    for (u32 slot = 0u; slot < kMaxFramesInFlight; ++slot) {
        flush_deferred_destroy_slot(slot);
        destroy_rt_buffer(scratch_ring_[slot]);
        scratch_ring_offset_[slot] = 0u;
        destroy_rt_buffer(tlas_instance_ring_[slot]);
    }

    static_world_batches_.clear();
    static_lights_cpu_.clear();
    materials_cpu_.clear();
    tri_surfaces_cpu_.clear();
    scene_stats_ = {};
    active_frame_light_count_ = 0u;
    allocated_vram_bytes_ = 0u;
    current_frame_slot_ = 0u;
    svgf_history_parity_ = 0u;
    history_valid_ = false;
    temporal_reset_pending_ = true;

    instance_ = VK_NULL_HANDLE;
    physical_device_ = VK_NULL_HANDLE;
    device_ = VK_NULL_HANDLE;
    graphics_queue_ = VK_NULL_HANDLE;
    compute_queue_ = VK_NULL_HANDLE;
    optical_flow_queue_ = VK_NULL_HANDLE;
    command_pool_ = VK_NULL_HANDLE;
    pipeline_cache_ = VK_NULL_HANDLE;
    rt_caps_ = {};
    api_version_ = VK_API_VERSION_1_0;
    rt_supported_ = false;
    initialized_ = false;
}

VkRtStreamlineVulkanInfo VkRtContext::streamline_vulkan_info() const noexcept {
    VkRtStreamlineVulkanInfo info{};
    info.instance = instance_;
    info.physical_device = physical_device_;
    info.device = device_;
    info.graphics_queue = graphics_queue_;
    info.graphics_queue_family = graphics_queue_family_;
    info.graphics_queue_index = graphics_queue_index_;
    info.compute_queue = compute_queue_;
    info.compute_queue_family = compute_queue_family_;
    info.compute_queue_index = compute_queue_index_;
    info.optical_flow_queue = optical_flow_queue_;
    info.optical_flow_queue_family = optical_flow_queue_family_;
    info.optical_flow_queue_index = optical_flow_queue_index_;
    info.use_native_optical_flow = use_native_optical_flow_;
    info.manual_hooking_enabled = true;
    return info;
}

void VkRtContext::begin_frame_slot(u32 frame_slot) {
    if (!initialized_) return;
    const u32 slot = frame_slot % kMaxFramesInFlight;
    current_frame_slot_ = slot;
    flush_deferred_destroy_slot(slot);
    scratch_ring_offset_[slot] = 0u;
}

void VkRtContext::request_temporal_reset() noexcept {
    temporal_reset_pending_ = true;
    history_valid_ = false;
    ++scene_stats_.temporal_reset_count;
}

u32 VkRtContext::find_memory_type(u32 type_bits, VkMemoryPropertyFlags props) const noexcept {
    if (physical_device_ == VK_NULL_HANDLE) return kInvalidMemoryType;
    VkPhysicalDeviceMemoryProperties mem_props{};
    vkGetPhysicalDeviceMemoryProperties(physical_device_, &mem_props);
    for (u32 i = 0u; i < mem_props.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) != 0u && (mem_props.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return kInvalidMemoryType;
}

VkDeviceSize VkRtContext::align_up(VkDeviceSize value, VkDeviceSize alignment) noexcept {
    if (alignment <= 1u) return value;
    return ((value + alignment - 1u) / alignment) * alignment;
}

VkDeviceAddress VkRtContext::get_buffer_device_address(VkBuffer buffer) const noexcept {
    if (!rt_supported_ || device_ == VK_NULL_HANDLE || buffer == VK_NULL_HANDLE) return 0u;
#if defined(VK_VERSION_1_2) || defined(VK_KHR_buffer_device_address)
    VkBufferDeviceAddressInfo addr_info{};
    addr_info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    addr_info.buffer = buffer;
#if defined(VK_VERSION_1_2)
    if (vkGetBufferDeviceAddress != nullptr) return vkGetBufferDeviceAddress(device_, &addr_info);
#endif
#if defined(VK_KHR_buffer_device_address)
    if (vkGetBufferDeviceAddressKHR != nullptr) return vkGetBufferDeviceAddressKHR(device_, &addr_info);
#endif
#endif
    return 0u;
}

#if GSR_VK_HAS_RT_HEADERS
VkDeviceAddress VkRtContext::get_acceleration_structure_device_address(
    VkAccelerationStructureKHR accel
) const noexcept {
    if (!rt_supported_ || device_ == VK_NULL_HANDLE || accel == VK_NULL_HANDLE ||
        vkGetAccelerationStructureDeviceAddressKHR == nullptr) {
        return 0u;
    }
    VkAccelerationStructureDeviceAddressInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
    info.accelerationStructure = accel;
    return vkGetAccelerationStructureDeviceAddressKHR(device_, &info);
}
#endif

bool VkRtContext::create_rt_buffer(
    VkDeviceSize size,
    VkBufferUsageFlags usage,
    VkMemoryPropertyFlags mem_props,
    bool host_map,
    VkRtBuffer& out_buf
) {
    out_buf = {};
    if (device_ == VK_NULL_HANDLE || physical_device_ == VK_NULL_HANDLE) return false;

    const VkDeviceSize actual_size = std::max<VkDeviceSize>(size, 16u);
    VkBufferCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    ci.size = actual_size;
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device_, &ci, nullptr, &out_buf.buffer) != VK_SUCCESS) {
        out_buf = {};
        return false;
    }

    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, out_buf.buffer, &req);
    const u32 mem_type = find_memory_type(req.memoryTypeBits, mem_props);
    if (mem_type == kInvalidMemoryType) {
        vkDestroyBuffer(device_, out_buf.buffer, nullptr);
        out_buf = {};
        return false;
    }

    VkMemoryAllocateInfo alloc_info{};
    alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc_info.allocationSize = req.size;
    alloc_info.memoryTypeIndex = mem_type;

#if defined(VK_VERSION_1_2) || defined(VK_KHR_buffer_device_address)
    VkMemoryAllocateFlagsInfo flags_info{};
    if ((usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) != 0u) {
        flags_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
        flags_info.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
        alloc_info.pNext = &flags_info;
    }
#endif

    if (vkAllocateMemory(device_, &alloc_info, nullptr, &out_buf.memory) != VK_SUCCESS ||
        vkBindBufferMemory(device_, out_buf.buffer, out_buf.memory, 0u) != VK_SUCCESS) {
        if (out_buf.memory != VK_NULL_HANDLE) vkFreeMemory(device_, out_buf.memory, nullptr);
        vkDestroyBuffer(device_, out_buf.buffer, nullptr);
        out_buf = {};
        return false;
    }

    out_buf.size = actual_size;
    out_buf.capacity = actual_size;
    out_buf.alloc_size = req.size;
    out_buf.host_visible = (mem_props & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0u;

    if (host_map && out_buf.host_visible) {
        if (vkMapMemory(device_, out_buf.memory, 0u, actual_size, 0u, &out_buf.mapped) != VK_SUCCESS) {
            vkDestroyBuffer(device_, out_buf.buffer, nullptr);
            vkFreeMemory(device_, out_buf.memory, nullptr);
            out_buf = {};
            return false;
        }
    }

#if defined(VK_VERSION_1_2) || defined(VK_KHR_buffer_device_address)
    if ((usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) != 0u) {
        out_buf.device_address = get_buffer_device_address(out_buf.buffer);
    }
#endif

    allocated_vram_bytes_ += static_cast<u64>(out_buf.alloc_size);
    return true;
}

void VkRtContext::destroy_rt_buffer(VkRtBuffer& buf) {
    if (device_ != VK_NULL_HANDLE) {
        if (buf.mapped != nullptr && buf.memory != VK_NULL_HANDLE) {
            vkUnmapMemory(device_, buf.memory);
        }
        if (buf.buffer != VK_NULL_HANDLE) vkDestroyBuffer(device_, buf.buffer, nullptr);
        if (buf.memory != VK_NULL_HANDLE) vkFreeMemory(device_, buf.memory, nullptr);
    }
    allocated_vram_bytes_ = (allocated_vram_bytes_ >= static_cast<u64>(buf.alloc_size))
        ? (allocated_vram_bytes_ - static_cast<u64>(buf.alloc_size))
        : 0u;
    buf = {};
}

void VkRtContext::defer_destroy_buffer(u32 frame_slot, VkRtBuffer& buf) {
    if (buf.buffer == VK_NULL_HANDLE && buf.memory == VK_NULL_HANDLE) {
        buf = {};
        return;
    }
    deferred_destroy_[frame_slot % kMaxFramesInFlight].buffers.push_back(buf);
    buf = {};
}

bool VkRtContext::ensure_host_ssbo(
    VkRtBuffer& buf,
    VkDeviceSize required_bytes,
    VkBufferUsageFlags usage,
    u32 frame_slot,
    bool defer_old
) {
    const VkDeviceSize needed = std::max<VkDeviceSize>(required_bytes, 64u);
    if (buf.buffer != VK_NULL_HANDLE && buf.capacity >= needed && buf.mapped != nullptr) {
        buf.size = needed;
        return true;
    }

    const VkDeviceSize new_capacity = std::max<VkDeviceSize>(needed, buf.capacity * 2u);
    VkRtBuffer next{};
    if (!create_rt_buffer(
            new_capacity,
            usage,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            true,
            next)) {
        return false;
    }
    next.size = needed;

    if (defer_old) {
        defer_destroy_buffer(frame_slot, buf);
    } else {
        destroy_rt_buffer(buf);
    }
    buf = next;
    return true;
}

bool VkRtContext::ensure_default_scene_buffers() {
    if (!rt_supported_ || device_ == VK_NULL_HANDLE) return false;

    const VkBufferUsageFlags ssbo_usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    VkBufferUsageFlags index_ssbo_usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
#if GSR_VK_HAS_RT_HEADERS
    index_ssbo_usage |=
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
#endif

    bool recreated = false;
    if (material_ssbo_.buffer == VK_NULL_HANDLE) {
        if (!ensure_host_ssbo(material_ssbo_, sizeof(RtMaterialData), ssbo_usage, 0u, false)) return false;
        const RtMaterialData fallback_mat{};
        std::memcpy(material_ssbo_.mapped, &fallback_mat, sizeof(fallback_mat));
        recreated = true;
    }
    if (tri_surfaces_ssbo_.buffer == VK_NULL_HANDLE) {
        if (!ensure_host_ssbo(tri_surfaces_ssbo_, sizeof(RtTriangleSurface), ssbo_usage, 0u, false)) return false;
        std::memset(tri_surfaces_ssbo_.mapped, 0, static_cast<std::size_t>(tri_surfaces_ssbo_.size));
        const RtTriangleSurface fallback_surf{0u, 0xFFB8B8B8u, 0u, 0u};
        std::memcpy(tri_surfaces_ssbo_.mapped, &fallback_surf, sizeof(fallback_surf));
        recreated = true;
    }
    if (static_index_ssbo_.buffer == VK_NULL_HANDLE) {
        if (!ensure_host_ssbo(static_index_ssbo_, 64u, index_ssbo_usage, 0u, false)) return false;
        std::memset(static_index_ssbo_.mapped, 0, 64u);
        recreated = true;
    }
    if (dynamic_index_ssbo_.buffer == VK_NULL_HANDLE) {
        if (!ensure_host_ssbo(dynamic_index_ssbo_, 64u, index_ssbo_usage, 0u, false)) return false;
        std::memset(dynamic_index_ssbo_.mapped, 0, 64u);
        recreated = true;
    }

    for (u32 slot = 0u; slot < kMaxFramesInFlight; ++slot) {
        if (frame_ubo_[slot].buffer == VK_NULL_HANDLE) {
            if (!create_rt_buffer(
                    sizeof(VkRtFrameUniforms),
                    VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                    true,
                    frame_ubo_[slot])) {
                return false;
            }
            const VkRtFrameUniforms defaults{};
            std::memcpy(frame_ubo_[slot].mapped, &defaults, sizeof(defaults));
            recreated = true;
        }
        if (light_ssbo_[slot].buffer == VK_NULL_HANDLE) {
            const VkDeviceSize light_bytes =
                static_cast<VkDeviceSize>(kRtMaxFrameLights) * sizeof(RtLightData);
            if (!ensure_host_ssbo(light_ssbo_[slot], light_bytes, ssbo_usage, slot, false)) return false;
            std::memset(light_ssbo_[slot].mapped, 0, static_cast<std::size_t>(light_bytes));
            recreated = true;
        }
        if (world_motion_slice_ssbo_[slot].buffer == VK_NULL_HANDLE) {
            const VkDeviceSize bytes = sizeof(VkRtMotionSliceGpu) * 64u;
            if (!ensure_host_ssbo(world_motion_slice_ssbo_[slot], bytes, ssbo_usage, slot, false)) return false;
            std::memset(world_motion_slice_ssbo_[slot].mapped, 0, static_cast<std::size_t>(bytes));
        }
        if (prev_world_pos_ssbo_[slot].buffer == VK_NULL_HANDLE) {
            const VkDeviceSize bytes = sizeof(VkRtPrevVertexPosGpu) * 64u;
            if (!ensure_host_ssbo(prev_world_pos_ssbo_[slot], bytes, ssbo_usage, slot, false)) return false;
            std::memset(prev_world_pos_ssbo_[slot].mapped, 0, static_cast<std::size_t>(bytes));
        }
        if (prev_dyn_ent_pos_ssbo_[slot].buffer == VK_NULL_HANDLE) {
            const VkDeviceSize bytes = sizeof(VkRtPrevVertexPosGpu) * 64u;
            if (!ensure_host_ssbo(prev_dyn_ent_pos_ssbo_[slot], bytes, ssbo_usage, slot, false)) return false;
            std::memset(prev_dyn_ent_pos_ssbo_[slot].mapped, 0, static_cast<std::size_t>(bytes));
        }
    }

    if (recreated) {
        mark_all_descriptors_dirty();
    }
    return true;
}

void VkRtContext::destroy_scene_buffers() {
    destroy_rt_buffer(material_ssbo_);
    destroy_rt_buffer(tri_surfaces_ssbo_);
    destroy_rt_buffer(static_index_ssbo_);
    destroy_rt_buffer(dynamic_index_ssbo_);
    static_index_count_ = 0u;
    dynamic_index_count_ = 0u;

    destroy_rt_buffer(owned_world_vb_);
    owned_world_vertex_count_ = 0u;
    destroy_rt_buffer(owned_dyn_ent_vb_);
    owned_dyn_ent_vertex_count_ = 0u;
    owned_dyn_ent_dirty_ = false;

    for (u32 slot = 0u; slot < kMaxFramesInFlight; ++slot) {
        destroy_rt_buffer(frame_ubo_[slot]);
        destroy_rt_buffer(light_ssbo_[slot]);
        destroy_rt_buffer(world_motion_slice_ssbo_[slot]);
        destroy_rt_buffer(prev_world_pos_ssbo_[slot]);
        destroy_rt_buffer(prev_dyn_ent_pos_ssbo_[slot]);
    }
}

void VkRtContext::flush_deferred_destroy_slot(u32 slot) {
    auto& queue = deferred_destroy_[slot % kMaxFramesInFlight];
#if GSR_VK_HAS_RT_HEADERS
    if (device_ != VK_NULL_HANDLE && vkDestroyAccelerationStructureKHR != nullptr) {
        for (VkAccelerationStructureKHR as : queue.accel_structs) {
            if (as != VK_NULL_HANDLE) {
                vkDestroyAccelerationStructureKHR(device_, as, nullptr);
            }
        }
    }
    queue.accel_structs.clear();
#endif
    for (VkRtBuffer& buf : queue.buffers) {
        destroy_rt_buffer(buf);
    }
    queue.buffers.clear();
}

void VkRtContext::upload_rt_world_scene(const RtWorldSceneUpload& scene) {
    const u32 prev_resets = scene_stats_.temporal_reset_count;
    scene_stats_ = {};
    scene_stats_.temporal_reset_count = prev_resets + 1u;
    scene_stats_.static_world_triangles = static_cast<u32>(scene.static_world_indices.size() / 3u);
    scene_stats_.static_world_batches = static_cast<u32>(scene.static_world_batches.size());
    scene_stats_.dynamic_submodel_count = static_cast<u32>(scene.dynamic_submodels.size());
    scene_stats_.dynamic_submodel_triangles = static_cast<u32>(scene.dynamic_submodel_indices.size() / 3u);
    scene_stats_.material_count = static_cast<u32>(scene.materials.size());
    scene_stats_.static_light_count = static_cast<u32>(scene.static_lights.size());
    scene_stats_.frame_light_count = std::min<u32>(scene_stats_.static_light_count, kRtMaxFrameLights);
    scene_stats_.has_sun_light = scene.has_sun_light;

    u32 emissive_count = 0u;
    for (const RtMaterialData& m : scene.materials) {
        if ((m.surface_flags & kRtMatFlagEmissive) != 0u || m.emissive_strength > 0.0f) {
            ++emissive_count;
        }
    }
    scene_stats_.emissive_material_count = emissive_count;

    sky_ambient_linear_ = scene.sky_ambient_linear;
    sun_direction_yup_ = scene.sun_direction_yup;
    sun_color_linear_ = scene.sun_color_linear;
    has_sun_light_ = scene.has_sun_light;
    static_world_batches_.assign(scene.static_world_batches.begin(), scene.static_world_batches.end());
    static_lights_cpu_.assign(scene.static_lights.begin(), scene.static_lights.end());
    materials_cpu_.assign(scene.materials.begin(), scene.materials.end());
    tri_surfaces_cpu_.assign(
        scene.static_triangle_surfaces.begin(),
        scene.static_triangle_surfaces.end()
    );
    active_frame_light_count_ = scene_stats_.frame_light_count;
    temporal_reset_pending_ = true;
    history_valid_ = false;

    if (!rt_supported_ || device_ == VK_NULL_HANDLE) return;

#if GSR_VK_HAS_RT_HEADERS
    if (static_blas_built_ || !dynamic_submodel_blases_.empty() || tlas_.handle != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        destroy_acceleration_structures();
        for (u32 slot = 0u; slot < kMaxFramesInFlight; ++slot) {
            flush_deferred_destroy_slot(slot);
        }
    }
#endif

    if (!ensure_default_scene_buffers()) {
        core::log_warn("RHI/VulkanRT", "Failed to allocate RT scene SSBOs during upload_rt_world_scene.");
        return;
    }

    if (!materials_cpu_.empty()) {
        const VkDeviceSize mat_bytes =
            static_cast<VkDeviceSize>(materials_cpu_.size()) * sizeof(RtMaterialData);
        if (ensure_host_ssbo(material_ssbo_, mat_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, current_frame_slot_, true)) {
            std::memcpy(material_ssbo_.mapped, materials_cpu_.data(), static_cast<std::size_t>(mat_bytes));
        }
    } else if (material_ssbo_.mapped != nullptr) {
        const RtMaterialData fallback_mat{};
        std::memcpy(material_ssbo_.mapped, &fallback_mat, sizeof(fallback_mat));
    }

    if (!tri_surfaces_cpu_.empty()) {
        const VkDeviceSize surf_bytes =
            static_cast<VkDeviceSize>(tri_surfaces_cpu_.size()) * sizeof(RtTriangleSurface);
        if (ensure_host_ssbo(tri_surfaces_ssbo_, surf_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, current_frame_slot_, true)) {
            std::memcpy(tri_surfaces_ssbo_.mapped, tri_surfaces_cpu_.data(), static_cast<std::size_t>(surf_bytes));
        }
    } else {
        const RtTriangleSurface fallback_surf{0u, 0xFFB8B8B8u, 0u, 0u};
        if (ensure_host_ssbo(
                tri_surfaces_ssbo_, sizeof(RtTriangleSurface), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, current_frame_slot_, true)) {
            std::memset(tri_surfaces_ssbo_.mapped, 0, static_cast<std::size_t>(tri_surfaces_ssbo_.size));
            std::memcpy(tri_surfaces_ssbo_.mapped, &fallback_surf, sizeof(fallback_surf));
        }
    }
    lighting_desc_dirty_mask_ = kAllRtFrameSlotsMask;

    VkBufferUsageFlags idx_usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
#if GSR_VK_HAS_RT_HEADERS
    idx_usage |=
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
#endif

    static_index_count_ = static_cast<u32>(scene.static_world_indices.size());
    if (!scene.static_world_indices.empty()) {
        const VkDeviceSize idx_bytes = static_cast<VkDeviceSize>(static_index_count_) * sizeof(u32);
        if (ensure_host_ssbo(static_index_ssbo_, idx_bytes, idx_usage, current_frame_slot_, true)) {
            std::memcpy(static_index_ssbo_.mapped, scene.static_world_indices.data(), static_cast<std::size_t>(idx_bytes));
        }
    }

    dynamic_index_count_ = static_cast<u32>(scene.dynamic_submodel_indices.size());
    if (!scene.dynamic_submodel_indices.empty()) {
        const VkDeviceSize idx_bytes = static_cast<VkDeviceSize>(dynamic_index_count_) * sizeof(u32);
        if (ensure_host_ssbo(dynamic_index_ssbo_, idx_bytes, idx_usage, current_frame_slot_, true)) {
            std::memcpy(dynamic_index_ssbo_.mapped, scene.dynamic_submodel_indices.data(), static_cast<std::size_t>(idx_bytes));
        }
    }

    const u32 light_count = std::min<u32>(static_cast<u32>(static_lights_cpu_.size()), kRtMaxFrameLights);
    if (light_count > 0u) {
        const VkDeviceSize light_bytes = static_cast<VkDeviceSize>(light_count) * sizeof(RtLightData);
        for (u32 slot = 0u; slot < kMaxFramesInFlight; ++slot) {
            if (light_ssbo_[slot].mapped != nullptr && light_ssbo_[slot].capacity >= light_bytes) {
                std::memcpy(light_ssbo_[slot].mapped, static_lights_cpu_.data(), static_cast<std::size_t>(light_bytes));
            }
        }
    }

#if GSR_VK_HAS_RT_HEADERS
    const std::size_t submodel_limit = std::min<std::size_t>(
        scene.dynamic_submodels.size(),
        static_cast<std::size_t>(kRtMaxDynamicSubmodelBlas)
    );
    dynamic_submodel_blases_.clear();
    dynamic_submodel_blases_.reserve(submodel_limit);
    for (std::size_t i = 0u; i < submodel_limit; ++i) {
        VkRtDynamicSubmodelBlas entry{};
        entry.span = scene.dynamic_submodels[i];
        entry.dirty_rebuild = (entry.span.index_count >= 3u);
        dynamic_submodel_blases_.push_back(entry);
    }
    static_blas_dirty_ = (static_index_count_ >= 3u);
    tlas_dirty_ = true;
#endif

    mark_all_descriptors_dirty();
}

void VkRtContext::upload_world_vertices(std::span<const WorldVertexData> vertices) {
    if (!rt_supported_ || device_ == VK_NULL_HANDLE || vertices.empty()) return;

    VkBufferUsageFlags vb_usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
#if GSR_VK_HAS_RT_HEADERS
    vb_usage |=
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
#endif

    const VkDeviceSize byte_size = static_cast<VkDeviceSize>(vertices.size()) * sizeof(WorldVertexData);
    if (owned_world_vb_.buffer != VK_NULL_HANDLE && owned_world_vb_.capacity < byte_size) {
        vkDeviceWaitIdle(device_);
    }
    if (!ensure_host_ssbo(owned_world_vb_, byte_size, vb_usage, current_frame_slot_, true)) {
        core::log_warn("RHI/VulkanRT", "Failed to allocate RT world vertex buffer.");
        return;
    }

    std::memcpy(owned_world_vb_.mapped, vertices.data(), static_cast<std::size_t>(byte_size));
    const u32 new_count = static_cast<u32>(vertices.size());
#if GSR_VK_HAS_RT_HEADERS
    const bool count_changed = (new_count != owned_world_vertex_count_);
#endif
    owned_world_vertex_count_ = new_count;

#if GSR_VK_HAS_RT_HEADERS
    if (static_index_count_ >= 3u) static_blas_dirty_ = true;
    if (count_changed) {
        for (auto& entry : dynamic_submodel_blases_) {
            entry.dirty_rebuild = (entry.span.index_count >= 3u);
        }
    }
    tlas_dirty_ = true;
#endif
}

void VkRtContext::update_world_vertex_slice(u32 first_vertex, std::span<const WorldVertexData> vertices) {
    if (!rt_supported_ || vertices.empty() || owned_world_vb_.mapped == nullptr) return;
    const u64 end_vertex = static_cast<u64>(first_vertex) + static_cast<u64>(vertices.size());
    if (end_vertex > static_cast<u64>(owned_world_vertex_count_)) return;

    auto* dst = static_cast<WorldVertexData*>(owned_world_vb_.mapped);
    std::memcpy(dst + first_vertex, vertices.data(), vertices.size() * sizeof(WorldVertexData));

#if GSR_VK_HAS_RT_HEADERS
    const u32 slice_count = static_cast<u32>(vertices.size());
    for (auto& entry : dynamic_submodel_blases_) {
        if (ranges_overlap(first_vertex, slice_count, entry.span.first_vertex, entry.span.vertex_count)) {
            entry.dirty_refit = true;
            tlas_dirty_ = true;
        }
    }
#endif
}

void VkRtContext::upload_dynamic_entity_vertices(std::span<const WorldVertexData> vertices) {
    if (!rt_supported_ || device_ == VK_NULL_HANDLE) return;
    if (vertices.empty()) {
        if (owned_dyn_ent_vertex_count_ != 0u) {
            owned_dyn_ent_vertex_count_ = 0u;
            owned_dyn_ent_dirty_ = true;
#if GSR_VK_HAS_RT_HEADERS
            tlas_dirty_ = true;
#endif
        }
        return;
    }

    VkBufferUsageFlags vb_usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
#if GSR_VK_HAS_RT_HEADERS
    vb_usage |=
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
#endif

    const VkDeviceSize byte_size = static_cast<VkDeviceSize>(vertices.size()) * sizeof(WorldVertexData);
    if (!ensure_host_ssbo(owned_dyn_ent_vb_, byte_size, vb_usage, current_frame_slot_, true)) {
        core::log_warn("RHI/VulkanRT", "Failed to allocate RT dynamic entity vertex buffer.");
        return;
    }

    std::memcpy(owned_dyn_ent_vb_.mapped, vertices.data(), static_cast<std::size_t>(byte_size));
    owned_dyn_ent_vertex_count_ = static_cast<u32>(vertices.size());
    owned_dyn_ent_dirty_ = true;
#if GSR_VK_HAS_RT_HEADERS
    tlas_dirty_ = true;
#endif
}

void VkRtContext::update_rt_frame_motion(u32 frame_slot, const RtFrameMotionData& motion) {
    scene_stats_.world_motion_slice_count = static_cast<u32>(motion.world_motion_slices.size());
    scene_stats_.world_motion_vertex_count = static_cast<u32>(motion.prev_world_slice_positions.size());
    scene_stats_.dynamic_entity_motion_vertex_count =
        static_cast<u32>(motion.prev_dynamic_entity_positions.size());
    scene_stats_.viewmodel_isolated =
        motion.viewmodel_isolation.isolate_from_world_tlas &&
        motion.viewmodel_isolation.isolate_depth_buffer;

    const std::span<const RtLightData> active_lights =
        motion.frame_lights.empty() ? std::span<const RtLightData>(static_lights_cpu_) : motion.frame_lights;
    active_frame_light_count_ = std::min<u32>(static_cast<u32>(active_lights.size()), kRtMaxFrameLights);
    scene_stats_.frame_light_count = active_frame_light_count_;

    if (motion.camera_discontinuity_reset) {
        request_temporal_reset();
    }
    if (!rt_supported_ || device_ == VK_NULL_HANDLE || !ensure_default_scene_buffers()) return;

    const u32 slot = frame_slot % kMaxFramesInFlight;
    const u32 slot_bit = 1u << slot;

    if (active_frame_light_count_ > 0u) {
        const VkDeviceSize light_bytes = static_cast<VkDeviceSize>(active_frame_light_count_) * sizeof(RtLightData);
        const VkBuffer prev_buf = light_ssbo_[slot].buffer;
        if (ensure_host_ssbo(light_ssbo_[slot], light_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, slot, true)) {
            std::memcpy(light_ssbo_[slot].mapped, active_lights.data(), static_cast<std::size_t>(light_bytes));
            if (light_ssbo_[slot].buffer != prev_buf) {
                lighting_desc_dirty_mask_ |= slot_bit;
            }
        }
    }

    if (!motion.world_motion_slices.empty()) {
        const VkDeviceSize slice_bytes =
            static_cast<VkDeviceSize>(motion.world_motion_slices.size()) * sizeof(VkRtMotionSliceGpu);
        if (ensure_host_ssbo(world_motion_slice_ssbo_[slot], slice_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, slot, true)) {
            auto* dst = static_cast<VkRtMotionSliceGpu*>(world_motion_slice_ssbo_[slot].mapped);
            for (std::size_t i = 0u; i < motion.world_motion_slices.size(); ++i) {
                const RtVertexMotionSlice& s = motion.world_motion_slices[i];
                dst[i] = VkRtMotionSliceGpu{s.first_vertex, s.vertex_count, s.prev_pos_offset, 0u};
#if GSR_VK_HAS_RT_HEADERS
                for (auto& entry : dynamic_submodel_blases_) {
                    if (ranges_overlap(s.first_vertex, s.vertex_count, entry.span.first_vertex, entry.span.vertex_count)) {
                        entry.dirty_refit = true;
                        tlas_dirty_ = true;
                    }
                }
#endif
            }
        }
    }

    if (!motion.prev_world_slice_positions.empty()) {
        const VkDeviceSize pos_bytes =
            static_cast<VkDeviceSize>(motion.prev_world_slice_positions.size()) * sizeof(VkRtPrevVertexPosGpu);
        if (ensure_host_ssbo(prev_world_pos_ssbo_[slot], pos_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, slot, true)) {
            auto* dst = static_cast<VkRtPrevVertexPosGpu*>(prev_world_pos_ssbo_[slot].mapped);
            for (std::size_t i = 0u; i < motion.prev_world_slice_positions.size(); ++i) {
                const Vec3& p = motion.prev_world_slice_positions[i];
                dst[i] = VkRtPrevVertexPosGpu{{p.x, p.y, p.z}, 1.0f};
            }
        }
    }

    if (!motion.prev_dynamic_entity_positions.empty()) {
        const VkDeviceSize pos_bytes =
            static_cast<VkDeviceSize>(motion.prev_dynamic_entity_positions.size()) * sizeof(VkRtPrevVertexPosGpu);
        if (ensure_host_ssbo(prev_dyn_ent_pos_ssbo_[slot], pos_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, slot, true)) {
            auto* dst = static_cast<VkRtPrevVertexPosGpu*>(prev_dyn_ent_pos_ssbo_[slot].mapped);
            for (std::size_t i = 0u; i < motion.prev_dynamic_entity_positions.size(); ++i) {
                const Vec3& p = motion.prev_dynamic_entity_positions[i];
                dst[i] = VkRtPrevVertexPosGpu{{p.x, p.y, p.z}, 1.0f};
            }
        }
    }
}


f32 VkRtContext::packed_material_hint(u32 texture_index, bool& out_valid) const noexcept {
    if (texture_index >= materials_cpu_.size()) {
        out_valid = false;
        return 0.0f;
    }
    out_valid = true;
    const RtMaterialData& m = materials_cpu_[texture_index];
    const u32 r_q = static_cast<u32>(std::clamp(m.roughness, 0.04f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
    const u32 m_q = static_cast<u32>(std::clamp(m.metallic, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
    const u32 w_q = static_cast<u32>(std::clamp(m.reactive_weight, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
    u32 e_flags = 0u;
    if ((m.surface_flags & kRtMatFlagEmissive) != 0u && m.emissive_strength > 0.01f) {
        const u32 e_q = std::clamp<u32>(static_cast<u32>(m.emissive_strength * 4.0f + 0.5f), 1u, 127u);
        e_flags = 1u | (e_q << 1u);
    }
    const u32 packed = r_q | (m_q << 8u) | (w_q << 16u) | (e_flags << 24u);
    f32 as_float = 0.0f;
    std::memcpy(&as_float, &packed, sizeof(f32));
    return as_float;
}

VkRtAccelStats VkRtContext::accel_stats() const noexcept {
    VkRtAccelStats stats{};
    stats.allocated_vram_bytes = allocated_vram_bytes_;
#if GSR_VK_HAS_RT_HEADERS
    stats.static_blas_built = static_blas_built_;
    stats.static_blas_compacted = static_blas_compacted_;
    stats.tlas_built = (tlas_.handle != VK_NULL_HANDLE);
    u32 built_submodels = 0u;
    for (const auto& entry : dynamic_submodel_blases_) {
        if (entry.built) ++built_submodels;
    }
    stats.dynamic_submodel_blas_count = built_submodels;
    stats.tlas_instance_count = tlas_instance_count_;
    stats.static_blas_uncompacted_bytes = static_blas_uncompacted_bytes_;
    stats.static_blas_compacted_bytes = static_blas_compacted_bytes_;
    stats.dynamic_blas_refit_count = dynamic_blas_refit_count_;
    stats.dynamic_blas_rebuild_count = dynamic_blas_rebuild_count_;
#endif
    return stats;
}

} // namespace gsr::rhi::vk

#endif // defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
