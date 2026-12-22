#include "vulkan/vk_rt_context.hpp"

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN

#include <algorithm>
#include <cstring>
#include <string>

namespace gsr::rhi::vk {

namespace {

constexpr VkDeviceSize kMinScratchRingCapacity = 2ull * 1024ull * 1024ull;

#if GSR_VK_HAS_RT_HEADERS
[[nodiscard]] VkTransformMatrixKHR make_identity_vk_transform() noexcept {
    VkTransformMatrixKHR m{};
    m.matrix[0][0] = 1.0f;
    m.matrix[1][1] = 1.0f;
    m.matrix[2][2] = 1.0f;
    return m;
}
#endif

} // namespace

void VkRtContext::destroy_acceleration_structures() {
#if GSR_VK_HAS_RT_HEADERS
    destroy_accel_struct(tlas_);
    tlas_instance_count_ = 0u;
    tlas_dirty_ = true;

    destroy_accel_struct(static_blas_);
    static_blas_dirty_ = false;
    static_blas_built_ = false;
    static_blas_compacted_ = false;
    static_blas_compaction_pending_ = false;
    static_blas_uncompacted_bytes_ = 0u;
    static_blas_compacted_bytes_ = 0u;

    for (auto& entry : dynamic_submodel_blases_) {
        destroy_accel_struct(entry.blas);
    }
    dynamic_submodel_blases_.clear();

    destroy_accel_struct(dynamic_entity_blas_);
    dynamic_entity_blas_vertex_count_ = 0u;
    dynamic_entity_blas_built_ = false;

    if (device_ != VK_NULL_HANDLE && compaction_query_pool_ != VK_NULL_HANDLE) {
        vkDestroyQueryPool(device_, compaction_query_pool_, nullptr);
        compaction_query_pool_ = VK_NULL_HANDLE;
    }
#endif
}

void VkRtContext::record_accel_to_accel_barrier(VkCommandBuffer cmd) const {
    if (!rt_supported_ || cmd == VK_NULL_HANDLE) return;
#if GSR_VK_HAS_RT_HEADERS
    VkMemoryBarrier mem_barrier{};
    mem_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mem_barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    mem_barrier.dstAccessMask =
        VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR |
        VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;

    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        0u,
        1u, &mem_barrier,
        0u, nullptr,
        0u, nullptr
    );
#endif
}

void VkRtContext::record_accel_to_compute_barrier(VkCommandBuffer cmd) const {
    if (!rt_supported_ || cmd == VK_NULL_HANDLE) return;
#if GSR_VK_HAS_RT_HEADERS
    VkMemoryBarrier mem_barrier{};
    mem_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mem_barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    mem_barrier.dstAccessMask =
        VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR |
        VK_ACCESS_SHADER_READ_BIT;

    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0u,
        1u, &mem_barrier,
        0u, nullptr,
        0u, nullptr
    );
#endif
}

#if GSR_VK_HAS_RT_HEADERS

void VkRtContext::destroy_accel_struct(VkRtAccelStruct& as) {
    if (device_ != VK_NULL_HANDLE &&
        as.handle != VK_NULL_HANDLE &&
        vkDestroyAccelerationStructureKHR != nullptr) {
        vkDestroyAccelerationStructureKHR(device_, as.handle, nullptr);
    }
    as.handle = VK_NULL_HANDLE;
    as.device_address = 0u;
    destroy_rt_buffer(as.storage);
}

void VkRtContext::defer_destroy_accel_struct(u32 frame_slot, VkRtAccelStruct& as) {
    const u32 slot = frame_slot % kMaxFramesInFlight;
    if (as.handle != VK_NULL_HANDLE) {
        deferred_destroy_[slot].accel_structs.push_back(as.handle);
        as.handle = VK_NULL_HANDLE;
    }
    as.device_address = 0u;
    defer_destroy_buffer(slot, as.storage);
}

bool VkRtContext::allocate_scratch_slice(
    u32 frame_slot,
    VkDeviceSize required_bytes,
    VkDeviceAddress& out_address
) {
    out_address = 0u;
    const u32 slot = frame_slot % kMaxFramesInFlight;
    const VkDeviceSize aligned_req = align_up(
        std::max<VkDeviceSize>(required_bytes, min_scratch_alignment_),
        min_scratch_alignment_
    );

    VkDeviceSize aligned_offset = align_up(scratch_ring_offset_[slot], min_scratch_alignment_);
    if (scratch_ring_[slot].buffer == VK_NULL_HANDLE ||
        aligned_offset + aligned_req > scratch_ring_[slot].capacity) {
        const VkDeviceSize new_cap = std::max<VkDeviceSize>(
            aligned_req,
            std::max<VkDeviceSize>(kMinScratchRingCapacity, scratch_ring_[slot].capacity * 2u)
        );
        VkRtBuffer next_scratch{};
        if (!create_rt_buffer(
                new_cap,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                false,
                next_scratch)) {
            return false;
        }
        defer_destroy_buffer(slot, scratch_ring_[slot]);
        scratch_ring_[slot] = next_scratch;
        scratch_ring_offset_[slot] = 0u;
        aligned_offset = 0u;
    }

    out_address = scratch_ring_[slot].device_address + aligned_offset;
    scratch_ring_offset_[slot] = aligned_offset + aligned_req;
    return out_address != 0u;
}

bool VkRtContext::create_accel_struct_storage(
    VkAccelerationStructureTypeKHR type,
    VkDeviceSize size,
    VkRtAccelStruct& out_as
) {
    out_as = {};
    const VkDeviceSize actual_size = std::max<VkDeviceSize>(size, 256u);
    if (!create_rt_buffer(
            actual_size,
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
            false,
            out_as.storage)) {
        return false;
    }

    VkAccelerationStructureCreateInfoKHR ci{};
    ci.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    ci.buffer = out_as.storage.buffer;
    ci.offset = 0u;
    ci.size = actual_size;
    ci.type = type;

    if (vkCreateAccelerationStructureKHR(device_, &ci, nullptr, &out_as.handle) != VK_SUCCESS) {
        destroy_rt_buffer(out_as.storage);
        out_as = {};
        return false;
    }

    out_as.device_address = get_acceleration_structure_device_address(out_as.handle);
    if (out_as.device_address == 0u) {
        destroy_accel_struct(out_as);
        return false;
    }
    return true;
}

bool VkRtContext::build_static_world_blas(
    VkCommandBuffer cmd,
    u32 frame_slot,
    VkDeviceAddress world_vb_bda,
    u32 world_vertex_count
) {
    if (world_vb_bda == 0u || world_vertex_count == 0u ||
        static_index_count_ < 3u || static_index_ssbo_.device_address == 0u) {
        return false;
    }

    const u32 max_vertex = world_vertex_count - 1u;
    std::vector<VkAccelerationStructureGeometryKHR> geometries;
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
    std::vector<u32> max_primitive_counts;

    auto append_geom = [&](u32 first_index, u32 tri_count, bool opaque) {
        VkAccelerationStructureGeometryTrianglesDataKHR tri{};
        tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        tri.vertexData.deviceAddress = world_vb_bda;
        tri.vertexStride = sizeof(WorldVertexData);
        tri.maxVertex = max_vertex;
        tri.indexType = VK_INDEX_TYPE_UINT32;
        tri.indexData.deviceAddress = static_index_ssbo_.device_address;

        VkAccelerationStructureGeometryKHR geom{};
        geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        geom.geometry.triangles = tri;
        geom.flags = opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0u;

        VkAccelerationStructureBuildRangeInfoKHR range{};
        range.primitiveCount = tri_count;
        range.primitiveOffset = first_index * static_cast<u32>(sizeof(u32));
        range.firstVertex = 0u;
        range.transformOffset = 0u;

        geometries.push_back(geom);
        ranges.push_back(range);
        max_primitive_counts.push_back(tri_count);
    };

    if (!static_world_batches_.empty()) {
        // Merge contiguous opaque static batches into Geometry 0 (OPAQUE) so prim_id matches
        // g_tri_surfaces[prim_id] 1:1, and translucent static batches into Geometry 1 (NON_OPAQUE).
        u32 opaque_first = 0u, opaque_cnt = 0u;
        u32 trans_first = 0u, trans_cnt = 0u;
        bool opaque_contiguous = true, trans_contiguous = true;
        for (const WorldBatchData& batch : static_world_batches_) {
            if (batch.is_sky || batch.index_count < 3u) continue;
            const u64 end_idx = static_cast<u64>(batch.first_index) + static_cast<u64>(batch.index_count);
            if (end_idx > static_cast<u64>(static_index_count_)) continue;
            if (batch.blend_mode == 0u) {
                if (opaque_cnt == 0u) opaque_first = batch.first_index;
                else if (batch.first_index != opaque_first + opaque_cnt) opaque_contiguous = false;
                opaque_cnt += batch.index_count;
            } else {
                if (trans_cnt == 0u) trans_first = batch.first_index;
                else if (batch.first_index != trans_first + trans_cnt) trans_contiguous = false;
                trans_cnt += batch.index_count;
            }
        }
        if (opaque_contiguous && trans_contiguous && (opaque_cnt >= 3u || trans_cnt >= 3u)) {
            geometries.reserve(2u);
            ranges.reserve(2u);
            max_primitive_counts.reserve(2u);
            if (opaque_cnt >= 3u) append_geom(opaque_first, opaque_cnt / 3u, true);
            if (trans_cnt >= 3u) append_geom(trans_first, trans_cnt / 3u, false);
        } else if (static_index_ssbo_.mapped != nullptr && (opaque_cnt >= 3u || trans_cnt >= 3u)) {
            const auto* src_idx = static_cast<const u32*>(static_index_ssbo_.mapped);
            std::vector<u32> gathered;
            gathered.reserve(static_cast<std::size_t>(opaque_cnt) + static_cast<std::size_t>(trans_cnt));
            for (const WorldBatchData& batch : static_world_batches_) {
                if (batch.is_sky || batch.index_count < 3u || batch.blend_mode != 0u) continue;
                const u64 end_idx = static_cast<u64>(batch.first_index) + static_cast<u64>(batch.index_count);
                if (end_idx > static_cast<u64>(static_index_count_)) continue;
                const u32 aligned_cnt = (batch.index_count / 3u) * 3u;
                gathered.insert(gathered.end(), src_idx + batch.first_index, src_idx + batch.first_index + aligned_cnt);
            }
            const u32 gathered_opaque = static_cast<u32>(gathered.size());
            for (const WorldBatchData& batch : static_world_batches_) {
                if (batch.is_sky || batch.index_count < 3u || batch.blend_mode == 0u) continue;
                const u64 end_idx = static_cast<u64>(batch.first_index) + static_cast<u64>(batch.index_count);
                if (end_idx > static_cast<u64>(static_index_count_)) continue;
                const u32 aligned_cnt = (batch.index_count / 3u) * 3u;
                gathered.insert(gathered.end(), src_idx + batch.first_index, src_idx + batch.first_index + aligned_cnt);
            }
            const u32 gathered_trans = static_cast<u32>(gathered.size()) - gathered_opaque;
            if (!gathered.empty() && static_index_ssbo_.capacity >= gathered.size() * sizeof(u32)) {
                std::memcpy(static_index_ssbo_.mapped, gathered.data(), gathered.size() * sizeof(u32));
                static_index_count_ = static_cast<u32>(gathered.size());
                if (gathered_opaque >= 3u) append_geom(0u, gathered_opaque / 3u, true);
                if (gathered_trans >= 3u) append_geom(gathered_opaque, gathered_trans / 3u, false);
            }
        }
    }

    if (geometries.empty()) {
        const u32 tri_count = static_index_count_ / 3u;
        if (tri_count == 0u) return false;
        append_geom(0u, tri_count, true);
    }

    VkAccelerationStructureBuildGeometryInfoKHR build_info{};
    build_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    build_info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    build_info.flags =
        VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
        VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
    build_info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build_info.geometryCount = static_cast<u32>(geometries.size());
    build_info.pGeometries = geometries.data();

    VkAccelerationStructureBuildSizesInfoKHR size_info{};
    size_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    vkGetAccelerationStructureBuildSizesKHR(
        device_,
        VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
        &build_info,
        max_primitive_counts.data(),
        &size_info
    );

    VkRtAccelStruct new_blas{};
    if (!create_accel_struct_storage(
            VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
            size_info.accelerationStructureSize,
            new_blas)) {
        core::log_warn("RHI/VulkanRT", "Failed to allocate static world BLAS storage.");
        return false;
    }

    VkDeviceAddress scratch_addr = 0u;
    if (!allocate_scratch_slice(frame_slot, size_info.buildScratchSize, scratch_addr)) {
        destroy_accel_struct(new_blas);
        core::log_warn("RHI/VulkanRT", "Failed to allocate scratch memory for static world BLAS.");
        return false;
    }

    build_info.dstAccelerationStructure = new_blas.handle;
    build_info.scratchData.deviceAddress = scratch_addr;

    const VkAccelerationStructureBuildRangeInfoKHR* range_ptr = ranges.data();
    vkCmdBuildAccelerationStructuresKHR(cmd, 1u, &build_info, &range_ptr);
    record_accel_to_accel_barrier(cmd);

    if (compaction_query_pool_ == VK_NULL_HANDLE) {
        VkQueryPoolCreateInfo qp_ci{};
        qp_ci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        qp_ci.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
        qp_ci.queryCount = 1u;
        if (vkCreateQueryPool(device_, &qp_ci, nullptr, &compaction_query_pool_) != VK_SUCCESS) {
            compaction_query_pool_ = VK_NULL_HANDLE;
        }
    }

    defer_destroy_accel_struct(frame_slot, static_blas_);
    static_blas_ = new_blas;
    static_blas_built_ = true;
    static_blas_compacted_ = false;
    static_blas_dirty_ = false;
    static_blas_uncompacted_bytes_ = static_cast<u64>(size_info.accelerationStructureSize);
    static_blas_compacted_bytes_ = 0u;
    tlas_dirty_ = true;

    if (compaction_query_pool_ != VK_NULL_HANDLE) {
        vkCmdResetQueryPool(cmd, compaction_query_pool_, 0u, 1u);
        vkCmdWriteAccelerationStructuresPropertiesKHR(
            cmd,
            1u,
            &static_blas_.handle,
            VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
            compaction_query_pool_,
            0u
        );
        static_blas_compaction_pending_ = true;
        static_blas_compaction_frame_ = frame_slot % kMaxFramesInFlight;
    } else {
        static_blas_compaction_pending_ = false;
    }
    return true;
}

bool VkRtContext::try_compact_static_blas(
    VkCommandBuffer cmd,
    u32 frame_slot,
    bool wait_for_query
) {
    if (!rt_supported_ || cmd == VK_NULL_HANDLE || !static_blas_compaction_pending_ ||
        compaction_query_pool_ == VK_NULL_HANDLE || static_blas_.handle == VK_NULL_HANDLE) {
        return false;
    }

    VkDeviceSize compacted_size = 0u;
    const VkQueryResultFlags flags =
        VK_QUERY_RESULT_64_BIT | (wait_for_query ? VK_QUERY_RESULT_WAIT_BIT : 0u);
    const VkResult res = vkGetQueryPoolResults(
        device_,
        compaction_query_pool_,
        0u,
        1u,
        sizeof(VkDeviceSize),
        &compacted_size,
        sizeof(VkDeviceSize),
        flags
    );
    if (res == VK_NOT_READY) return false;
    static_blas_compaction_pending_ = false;

    if (res != VK_SUCCESS || compacted_size == 0u || compacted_size >= static_blas_.storage.size) {
        return false;
    }

    VkRtAccelStruct compact_blas{};
    if (!create_accel_struct_storage(
            VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
            compacted_size,
            compact_blas)) {
        return false;
    }

    VkCopyAccelerationStructureInfoKHR copy_info{};
    copy_info.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR;
    copy_info.src = static_blas_.handle;
    copy_info.dst = compact_blas.handle;
    copy_info.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
    vkCmdCopyAccelerationStructureKHR(cmd, &copy_info);
    record_accel_to_accel_barrier(cmd);

    defer_destroy_accel_struct(frame_slot, static_blas_);
    static_blas_ = compact_blas;
    static_blas_compacted_ = true;
    static_blas_compacted_bytes_ = static_cast<u64>(compacted_size);
    tlas_dirty_ = true;

    const u64 saved_bytes = (static_blas_uncompacted_bytes_ > static_blas_compacted_bytes_)
        ? (static_blas_uncompacted_bytes_ - static_blas_compacted_bytes_)
        : 0u;
    core::log_info(
        "RHI/VulkanRT",
        "Compacted static world BLAS: " +
            std::to_string(static_blas_uncompacted_bytes_ / 1024u) + " KiB -> " +
            std::to_string(static_blas_compacted_bytes_ / 1024u) + " KiB (saved " +
            std::to_string(saved_bytes / 1024u) + " KiB)."
    );
    return true;
}

bool VkRtContext::build_or_refit_dynamic_submodel_blas(
    VkCommandBuffer cmd,
    u32 frame_slot,
    VkDeviceAddress world_vb_bda,
    u32 world_vertex_count
) {
    if (world_vb_bda == 0u || world_vertex_count == 0u || dynamic_index_count_ < 3u ||
        dynamic_index_ssbo_.device_address == 0u || dynamic_submodel_blases_.empty()) {
        return false;
    }

    bool any_recorded = false;
    const u32 max_vertex = world_vertex_count - 1u;

    for (VkRtDynamicSubmodelBlas& entry : dynamic_submodel_blases_) {
        if (!entry.dirty_rebuild && !entry.dirty_refit) continue;
        const u64 end_idx = static_cast<u64>(entry.span.first_index) + static_cast<u64>(entry.span.index_count);
        const u32 tri_count = (entry.span.index_count >= 3u && end_idx <= static_cast<u64>(dynamic_index_count_))
            ? (entry.span.index_count / 3u)
            : 0u;
        if (tri_count == 0u) {
            entry.dirty_rebuild = false;
            entry.dirty_refit = false;
            continue;
        }

        VkAccelerationStructureGeometryTrianglesDataKHR tri{};
        tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        tri.vertexData.deviceAddress = world_vb_bda;
        tri.vertexStride = sizeof(WorldVertexData);
        tri.maxVertex = max_vertex;
        tri.indexType = VK_INDEX_TYPE_UINT32;
        tri.indexData.deviceAddress = dynamic_index_ssbo_.device_address;

        VkAccelerationStructureGeometryKHR geom{};
        geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        geom.geometry.triangles = tri;
        geom.flags = (entry.span.blend_mode == 0u)
            ? VK_GEOMETRY_OPAQUE_BIT_KHR
            : 0u;

        const bool can_refit =
            entry.built &&
            !entry.dirty_rebuild &&
            entry.blas.handle != VK_NULL_HANDLE &&
            entry.built_index_count == entry.span.index_count &&
            entry.built_first_index == entry.span.first_index &&
            entry.built_world_vertex_count == world_vertex_count;

        VkAccelerationStructureBuildGeometryInfoKHR build_info{};
        build_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        build_info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        build_info.flags =
            VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR |
            VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
        build_info.mode = can_refit
            ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR
            : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        build_info.geometryCount = 1u;
        build_info.pGeometries = &geom;

        VkAccelerationStructureBuildSizesInfoKHR size_info{};
        size_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
        vkGetAccelerationStructureBuildSizesKHR(
            device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build_info, &tri_count, &size_info
        );

        VkDeviceSize scratch_bytes = can_refit ? size_info.updateScratchSize : size_info.buildScratchSize;
        if (can_refit) {
            build_info.srcAccelerationStructure = entry.blas.handle;
            build_info.dstAccelerationStructure = entry.blas.handle;
        } else {
            VkRtAccelStruct next_blas{};
            if (!create_accel_struct_storage(
                    VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                    size_info.accelerationStructureSize,
                    next_blas)) {
                continue;
            }
            defer_destroy_accel_struct(frame_slot, entry.blas);
            entry.blas = next_blas;
            build_info.srcAccelerationStructure = VK_NULL_HANDLE;
            build_info.dstAccelerationStructure = entry.blas.handle;
            scratch_bytes = size_info.buildScratchSize;
        }

        VkDeviceAddress scratch_addr = 0u;
        if (!allocate_scratch_slice(frame_slot, scratch_bytes, scratch_addr)) continue;
        build_info.scratchData.deviceAddress = scratch_addr;

        VkAccelerationStructureBuildRangeInfoKHR range{};
        range.primitiveCount = tri_count;
        range.primitiveOffset = entry.span.first_index * static_cast<u32>(sizeof(u32));
        const VkAccelerationStructureBuildRangeInfoKHR* range_ptr = &range;
        vkCmdBuildAccelerationStructuresKHR(cmd, 1u, &build_info, &range_ptr);

        entry.built = true;
        entry.built_index_count = entry.span.index_count;
        entry.built_first_index = entry.span.first_index;
        entry.built_world_vertex_count = world_vertex_count;
        entry.dirty_rebuild = false;
        entry.dirty_refit = false;
        tlas_dirty_ = true;
        any_recorded = true;
        if (can_refit) ++dynamic_blas_refit_count_;
        else ++dynamic_blas_rebuild_count_;
    }

    return any_recorded;
}

bool VkRtContext::build_or_refit_dynamic_entity_blas(
    VkCommandBuffer cmd,
    u32 frame_slot,
    VkDeviceAddress dyn_ent_vb_bda,
    u32 dyn_ent_vertex_count
) {
    if (dyn_ent_vb_bda == 0u || dyn_ent_vertex_count < 3u) {
        if (dynamic_entity_blas_built_) {
            defer_destroy_accel_struct(frame_slot, dynamic_entity_blas_);
            dynamic_entity_blas_built_ = false;
            dynamic_entity_blas_vertex_count_ = 0u;
            tlas_dirty_ = true;
        }
        owned_dyn_ent_dirty_ = false;
        return false;
    }

    const u32 tri_count = dyn_ent_vertex_count / 3u;
    if (tri_count == 0u) {
        owned_dyn_ent_dirty_ = false;
        return false;
    }

    VkAccelerationStructureGeometryTrianglesDataKHR tri{};
    tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    tri.vertexData.deviceAddress = dyn_ent_vb_bda;
    tri.vertexStride = sizeof(WorldVertexData);
    tri.maxVertex = dyn_ent_vertex_count - 1u;
    tri.indexType = VK_INDEX_TYPE_NONE_KHR;

    VkAccelerationStructureGeometryKHR geom{};
    geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geom.geometry.triangles = tri;
    geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;

    const bool can_refit =
        dynamic_entity_blas_built_ &&
        dynamic_entity_blas_.handle != VK_NULL_HANDLE &&
        dynamic_entity_blas_vertex_count_ == dyn_ent_vertex_count;

    VkAccelerationStructureBuildGeometryInfoKHR build_info{};
    build_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    build_info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    build_info.flags =
        VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR |
        VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    build_info.mode = can_refit
        ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR
        : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build_info.geometryCount = 1u;
    build_info.pGeometries = &geom;

    VkAccelerationStructureBuildSizesInfoKHR size_info{};
    size_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    vkGetAccelerationStructureBuildSizesKHR(
        device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build_info, &tri_count, &size_info
    );

    VkDeviceSize scratch_bytes = can_refit ? size_info.updateScratchSize : size_info.buildScratchSize;
    if (can_refit) {
        build_info.srcAccelerationStructure = dynamic_entity_blas_.handle;
        build_info.dstAccelerationStructure = dynamic_entity_blas_.handle;
    } else {
        VkRtAccelStruct next_blas{};
        if (!create_accel_struct_storage(
                VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                size_info.accelerationStructureSize,
                next_blas)) {
            return false;
        }
        defer_destroy_accel_struct(frame_slot, dynamic_entity_blas_);
        dynamic_entity_blas_ = next_blas;
        build_info.srcAccelerationStructure = VK_NULL_HANDLE;
        build_info.dstAccelerationStructure = dynamic_entity_blas_.handle;
        scratch_bytes = size_info.buildScratchSize;
    }

    VkDeviceAddress scratch_addr = 0u;
    if (!allocate_scratch_slice(frame_slot, scratch_bytes, scratch_addr)) return false;
    build_info.scratchData.deviceAddress = scratch_addr;

    VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = tri_count;
    const VkAccelerationStructureBuildRangeInfoKHR* range_ptr = &range;
    vkCmdBuildAccelerationStructuresKHR(cmd, 1u, &build_info, &range_ptr);

    dynamic_entity_blas_built_ = true;
    dynamic_entity_blas_vertex_count_ = dyn_ent_vertex_count;
    owned_dyn_ent_dirty_ = false;
    tlas_dirty_ = true;
    if (can_refit) ++dynamic_blas_refit_count_;
    else ++dynamic_blas_rebuild_count_;
    return true;
}

bool VkRtContext::build_tlas(VkCommandBuffer cmd, u32 frame_slot) {
    const u32 slot = frame_slot % kMaxFramesInFlight;
    const VkTransformMatrixKHR identity = make_identity_vk_transform();

    std::vector<VkAccelerationStructureInstanceKHR> instances;
    instances.reserve(1u + dynamic_submodel_blases_.size() + 1u);

    auto push_instance = [&](u32 custom_index, u32 mask, VkDeviceAddress blas_addr) {
        VkAccelerationStructureInstanceKHR inst{};
        inst.transform = identity;
        inst.instanceCustomIndex = custom_index & 0x00FFFFFFu;
        inst.mask = mask & 0xFFu;
        inst.instanceShaderBindingTableRecordOffset = 0u;
        inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        inst.accelerationStructureReference = blas_addr;
        instances.push_back(inst);
    };

    if (static_blas_built_ && static_blas_.device_address != 0u) {
        push_instance(0u, kRtInstanceMaskStaticWorld, static_blas_.device_address);
    }
    for (const VkRtDynamicSubmodelBlas& entry : dynamic_submodel_blases_) {
        if (!entry.built || entry.blas.device_address == 0u) continue;
        const u32 mask = (entry.span.blend_mode != 0u)
            ? kRtInstanceMaskTranslucent
            : kRtInstanceMaskDynamicSubmodel;
        push_instance(entry.span.model_index, mask, entry.blas.device_address);
    }
    // Dynamic skinned .mdl entities (first-person viewmodel strictly excluded per §3 Contract).
    if (dynamic_entity_blas_built_ &&
        dynamic_entity_blas_.device_address != 0u &&
        dynamic_entity_blas_vertex_count_ >= 3u) {
        push_instance(0x00800000u, kRtInstanceMaskDynamicEntity, dynamic_entity_blas_.device_address);
    }

    if (instances.size() > static_cast<std::size_t>(kRtMaxTlasInstances)) {
        instances.resize(static_cast<std::size_t>(kRtMaxTlasInstances));
    }

    const u32 instance_count = static_cast<u32>(instances.size());
    const VkDeviceSize instance_bytes = std::max<VkDeviceSize>(
        static_cast<VkDeviceSize>(instance_count) * sizeof(VkAccelerationStructureInstanceKHR),
        sizeof(VkAccelerationStructureInstanceKHR)
    );

    if (!ensure_host_ssbo(
            tlas_instance_ring_[slot],
            instance_bytes,
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            slot,
            true)) {
        core::log_warn("RHI/VulkanRT", "Failed to allocate per-frame TLAS instance buffer.");
        return false;
    }

    if (instance_count > 0u) {
        std::memcpy(
            tlas_instance_ring_[slot].mapped,
            instances.data(),
            static_cast<std::size_t>(instance_count) * sizeof(VkAccelerationStructureInstanceKHR)
        );
    } else {
        std::memset(tlas_instance_ring_[slot].mapped, 0, sizeof(VkAccelerationStructureInstanceKHR));
    }

    VkAccelerationStructureGeometryInstancesDataKHR inst_data{};
    inst_data.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    inst_data.arrayOfPointers = VK_FALSE;
    inst_data.data.deviceAddress = tlas_instance_ring_[slot].device_address;

    VkAccelerationStructureGeometryKHR tlas_geom{};
    tlas_geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    tlas_geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    tlas_geom.geometry.instances = inst_data;

    VkAccelerationStructureBuildGeometryInfoKHR build_info{};
    build_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    build_info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    build_info.flags =
        VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
        VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    build_info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build_info.geometryCount = 1u;
    build_info.pGeometries = &tlas_geom;

    VkAccelerationStructureBuildSizesInfoKHR size_info{};
    size_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    vkGetAccelerationStructureBuildSizesKHR(
        device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build_info, &instance_count, &size_info
    );

    if (tlas_.handle == VK_NULL_HANDLE || tlas_.storage.size < size_info.accelerationStructureSize) {
        VkRtAccelStruct next_tlas{};
        if (!create_accel_struct_storage(
                VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
                size_info.accelerationStructureSize,
                next_tlas)) {
            core::log_warn("RHI/VulkanRT", "Failed to allocate TLAS storage.");
            return false;
        }
        defer_destroy_accel_struct(slot, tlas_);
        tlas_ = next_tlas;
        lighting_desc_dirty_mask_ = kAllRtFrameSlotsMask;
    }

    VkDeviceAddress scratch_addr = 0u;
    if (!allocate_scratch_slice(slot, size_info.buildScratchSize, scratch_addr)) {
        core::log_warn("RHI/VulkanRT", "Failed to allocate scratch memory for TLAS build.");
        return false;
    }

    build_info.srcAccelerationStructure = VK_NULL_HANDLE;
    build_info.dstAccelerationStructure = tlas_.handle;
    build_info.scratchData.deviceAddress = scratch_addr;

    VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = instance_count;
    const VkAccelerationStructureBuildRangeInfoKHR* range_ptr = &range;
    vkCmdBuildAccelerationStructuresKHR(cmd, 1u, &build_info, &range_ptr);

    tlas_instance_count_ = instance_count;
    tlas_dirty_ = false;
    return true;
}

#else

bool VkRtContext::try_compact_static_blas(VkCommandBuffer, u32, bool) {
    return false;
}

#endif // GSR_VK_HAS_RT_HEADERS

bool VkRtContext::record_acceleration_structure_builds(
    VkCommandBuffer cmd,
    u32 frame_slot,
    const VkRtExternalGeometryBuffers* external_geom
) {
    if (!rt_supported_ || cmd == VK_NULL_HANDLE) return false;
#if GSR_VK_HAS_RT_HEADERS
    if (!ensure_default_scene_buffers()) return false;

    const u32 slot = frame_slot % kMaxFramesInFlight;
    const bool use_ext_world = (external_geom != nullptr && external_geom->world_vb_address != 0u);
    const VkDeviceAddress world_vb_bda = use_ext_world
        ? external_geom->world_vb_address
        : owned_world_vb_.device_address;
    const u32 world_vertex_count = use_ext_world
        ? external_geom->world_vertex_count
        : owned_world_vertex_count_;

    const bool use_ext_dyn = (external_geom != nullptr && external_geom->dynamic_entity_vb_address != 0u);
    const VkDeviceAddress dyn_ent_vb_bda = use_ext_dyn
        ? external_geom->dynamic_entity_vb_address
        : owned_dyn_ent_vb_.device_address;
    const u32 dyn_ent_vertex_count = use_ext_dyn
        ? external_geom->dynamic_entity_vertex_count
        : owned_dyn_ent_vertex_count_;

    bool any_blas_work = false;
    if (static_blas_compaction_pending_ && !static_blas_dirty_) {
        if (try_compact_static_blas(cmd, slot, false)) any_blas_work = true;
    }
    if (static_blas_dirty_ && world_vb_bda != 0u && world_vertex_count > 0u) {
        if (build_static_world_blas(cmd, slot, world_vb_bda, world_vertex_count)) any_blas_work = true;
    }
    if (world_vb_bda != 0u && world_vertex_count > 0u) {
        if (build_or_refit_dynamic_submodel_blas(cmd, slot, world_vb_bda, world_vertex_count)) {
            any_blas_work = true;
        }
    }
    if (use_ext_dyn || owned_dyn_ent_dirty_) {
        if (build_or_refit_dynamic_entity_blas(cmd, slot, dyn_ent_vb_bda, dyn_ent_vertex_count)) {
            any_blas_work = true;
        }
    }

    if (any_blas_work) {
        record_accel_to_accel_barrier(cmd);
    }

    bool recorded_tlas = false;
    if (tlas_dirty_ || tlas_.handle == VK_NULL_HANDLE) {
        recorded_tlas = build_tlas(cmd, slot);
    }

    if (any_blas_work || recorded_tlas) {
        record_accel_to_compute_barrier(cmd);
    }
    return tlas_.handle != VK_NULL_HANDLE;
#else
    (void)frame_slot;
    (void)external_geom;
    return false;
#endif
}

} // namespace gsr::rhi::vk

#endif // defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
