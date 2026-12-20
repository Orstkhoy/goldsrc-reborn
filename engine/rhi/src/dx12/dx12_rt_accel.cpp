#include "dx12/dx12_rt_context.hpp"

#if defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12

#include "gsr/core/log.hpp"

#include <algorithm>
#include <cstring>
#include <string>

namespace gsr::rhi::dx12 {

namespace {

constexpr UINT64 kAsAlign = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT;

[[nodiscard]] constexpr UINT64 align_up(UINT64 v, UINT64 a) noexcept {
    return (v + (a - 1u)) & ~(a - 1u);
}

[[nodiscard]] D3D12_HEAP_PROPERTIES make_heap(D3D12_HEAP_TYPE type) noexcept {
    return D3D12_HEAP_PROPERTIES{
        type, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 1u, 1u
    };
}

[[nodiscard]] D3D12_RESOURCE_DESC make_buf_desc(
    UINT64 byte_size,
    D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE
) noexcept {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = std::max<UINT64>(byte_size, 256u);
    d.Height = 1u;
    d.DepthOrArraySize = 1u;
    d.MipLevels = 1u;
    d.SampleDesc.Count = 1u;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    d.Flags = flags;
    return d;
}

[[nodiscard]] D3D12_RESOURCE_BARRIER make_transition(
    ID3D12Resource* res,
    D3D12_RESOURCE_STATES before,
    D3D12_RESOURCE_STATES after
) noexcept {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {res, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    return b;
}

[[nodiscard]] D3D12_RESOURCE_BARRIER make_uav_barrier(ID3D12Resource* res) noexcept {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    b.UAV.pResource = res;
    return b;
}

[[nodiscard]] D3D12_RAYTRACING_GEOMETRY_DESC make_tri_geom(
    D3D12_GPU_VIRTUAL_ADDRESS vb_va,
    u32 vb_stride,
    u32 vert_count,
    D3D12_GPU_VIRTUAL_ADDRESS ib_va,
    u32 index_count,
    bool opaque
) noexcept {
    D3D12_RAYTRACING_GEOMETRY_DESC g{};
    g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    g.Flags = opaque ? D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE : D3D12_RAYTRACING_GEOMETRY_FLAG_NONE;
    g.Triangles.IndexFormat = (ib_va != 0u && index_count > 0u) ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_UNKNOWN;
    g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    g.Triangles.IndexCount = index_count;
    g.Triangles.VertexCount = vert_count;
    g.Triangles.IndexBuffer = ib_va;
    g.Triangles.VertexBuffer = {vb_va, vb_stride};
    return g;
}

[[nodiscard]] D3D12_RAYTRACING_INSTANCE_DESC make_instance(
    u32 instance_id,
    u32 mask,
    D3D12_RAYTRACING_INSTANCE_FLAGS flags,
    D3D12_GPU_VIRTUAL_ADDRESS blas_va
) noexcept {
    D3D12_RAYTRACING_INSTANCE_DESC d{};
    d.Transform[0][0] = 1.0f;
    d.Transform[1][1] = 1.0f;
    d.Transform[2][2] = 1.0f;
    d.InstanceID = instance_id;
    d.InstanceMask = mask;
    d.Flags = flags;
    d.AccelerationStructure = blas_va;
    return d;
}

void unmap_ring(
    std::array<ComPtr<ID3D12Resource>, kRtMaxFramesInFlight>& bufs,
    std::array<void*, kRtMaxFramesInFlight>& mapped
) noexcept {
    for (u32 i = 0u; i < kRtMaxFramesInFlight; ++i) {
        if (bufs[i] && mapped[i] != nullptr) {
            bufs[i]->Unmap(0u, nullptr);
        }
        mapped[i] = nullptr;
        bufs[i].Reset();
    }
}

} // namespace

Dx12RtContext::~Dx12RtContext() {
    shutdown();
}

bool Dx12RtContext::initialize(ID3D12Device5* device, bool dxr11_supported) {
    shutdown();
    if (device == nullptr) {
        return false;
    }
    device_ = device;
    dxr11_supported_ = dxr11_supported;
    return true;
}

void Dx12RtContext::shutdown() {
    release_targets();

    for (u32 i = 0u; i < kRtMaxFramesInFlight; ++i) {
        retired_resources_[i].clear();
        scratch_ring_[i].Reset();
        dyn_brush_blas_[i].Reset();
        dyn_ent_blas_[i].Reset();
        tlas_[i].Reset();
        prev_dirty_world_slices_[i].clear();
    }
    scratch_ring_bytes_.fill(0u);
    dyn_brush_blas_bytes_.fill(0u);
    dyn_brush_blas_built_.fill(false);
    dyn_brush_refit_counter_.fill(0u);
    dyn_ent_blas_bytes_.fill(0u);
    dyn_ent_blas_vert_count_.fill(0u);
    dyn_ent_refit_counter_.fill(0u);
    tlas_bytes_.fill(0u);
    tlas_valid_.fill(false);
    frame_lights_capacity_.fill(0u);
    frame_lights_count_.fill(0u);
    dyn_prev_pos_count_.fill(0u);

    unmap_ring(gbuffer_cb_, gbuffer_cb_mapped_);
    unmap_ring(rt_frame_cb_, rt_frame_cb_mapped_);
    unmap_ring(frame_lights_buf_, frame_lights_mapped_);
    unmap_ring(world_prev_pos_buf_, world_prev_pos_mapped_);
    unmap_ring(dyn_prev_pos_buf_, dyn_prev_pos_mapped_);
    unmap_ring(instance_descs_, instance_descs_mapped_);
    world_prev_pos_capacity_ = 0u;
    dyn_prev_pos_capacity_ = 0u;

    static_blas_uncompacted_.Reset();
    static_blas_compacted_.Reset();
    static_blas_uncompacted_bytes_ = 0u;
    static_blas_compacted_bytes_ = 0u;
    compaction_size_gpu_.Reset();
    compaction_size_readback_.Reset();
    static_blas_dirty_ = false;
    static_blas_compaction_pending_ = false;
    static_blas_compaction_wait_frames_ = 0u;
    static_blas_built_ = false;

    materials_staging_.Reset();
    materials_gpu_.Reset();
    materials_bytes_ = 0u;
    materials_gpu_ready_ = false;
    tri_surfaces_staging_.Reset();
    tri_surfaces_gpu_.Reset();
    tri_surfaces_bytes_ = 0u;
    tri_surface_count_ = 0u;
    tri_surfaces_gpu_ready_ = false;
    static_ib_staging_.Reset();
    static_ib_gpu_.Reset();
    static_ib_bytes_ = 0u;
    dyn_submodel_ib_staging_.Reset();
    dyn_submodel_ib_gpu_.Reset();
    dyn_submodel_ib_bytes_ = 0u;
    static_buffers_copy_pending_ = false;

    gbuffer_root_sig_.Reset();
    pso_gbuf_opaque_static_.Reset();
    pso_gbuf_opaque_dynamic_.Reset();
    pso_gbuf_alphatest_static_.Reset();
    pso_gbuf_alphatest_dynamic_.Reset();
    pso_gbuf_nocull_dynamic_.Reset();
    pso_gbuf_alphatest_nocull_dynamic_.Reset();
    pso_gbuf_translucent_.Reset();
    pso_gbuf_additive_.Reset();
    pso_gbuf_skybox_.Reset();
    pso_gbuf_viewmodel_.Reset();
    gbuffer_pipelines_ready_ = false;

    rt_compute_root_sig_.Reset();
    pso_rt_lighting_.Reset();
    pso_rt_svgf_temporal_.Reset();
    pso_rt_svgf_atrous_.Reset();
    pso_rt_composite_debug_.Reset();

    rt_srv_uav_heap_.Reset();
    rt_rtv_heap_.Reset();
    rt_dsv_heap_.Reset();
    rt_srv_uav_inc_ = 0u;
    rt_rtv_inc_ = 0u;
    rt_dsv_inc_ = 0u;
    heaps_ready_ = false;

    static_world_batches_.clear();
    dynamic_submodels_.clear();
    static_index_count_ = 0u;
    dyn_submodel_index_count_ = 0u;
    material_count_ = 0u;
    world_vertex_count_ = 0u;
    stats_ = {};
    device_ = nullptr;
    dxr11_supported_ = false;
}

bool Dx12RtContext::create_upload_buffer(
    UINT64 byte_size,
    ComPtr<ID3D12Resource>& out_res,
    void** out_mapped
) {
    if (device_ == nullptr) {
        return false;
    }
    const D3D12_HEAP_PROPERTIES hp = make_heap(D3D12_HEAP_TYPE_UPLOAD);
    const D3D12_RESOURCE_DESC bd = make_buf_desc(byte_size);
    if (FAILED(device_->CreateCommittedResource(
            &hp, D3D12_HEAP_FLAG_NONE, &bd,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&out_res)))) {
        return false;
    }
    if (out_mapped != nullptr) {
        const D3D12_RANGE read_none{0u, 0u};
        if (FAILED(out_res->Map(0u, &read_none, out_mapped))) {
            out_res.Reset();
            return false;
        }
    }
    return true;
}

bool Dx12RtContext::create_default_buffer(
    UINT64 byte_size,
    D3D12_RESOURCE_FLAGS flags,
    D3D12_RESOURCE_STATES initial_state,
    ComPtr<ID3D12Resource>& out_res
) {
    if (device_ == nullptr) {
        return false;
    }
    const D3D12_HEAP_PROPERTIES hp = make_heap(D3D12_HEAP_TYPE_DEFAULT);
    const D3D12_RESOURCE_DESC bd = make_buf_desc(byte_size, flags);
    return SUCCEEDED(device_->CreateCommittedResource(
        &hp, D3D12_HEAP_FLAG_NONE, &bd, initial_state, nullptr, IID_PPV_ARGS(&out_res)
    ));
}

void Dx12RtContext::retire_resource(u32 slot, ComPtr<ID3D12Resource> res) {
    if (res) {
        retired_resources_[slot % kRtMaxFramesInFlight].push_back(std::move(res));
    }
}

bool Dx12RtContext::ensure_scratch_buffer(u32 slot, UINT64 required_bytes) {
    const u32 s = slot % kRtMaxFramesInFlight;
    const UINT64 req = align_up(std::max<UINT64>(required_bytes, 65536u), kAsAlign);
    if (scratch_ring_[s] && scratch_ring_bytes_[s] >= req) {
        return true;
    }
    const UINT64 alloc = std::max(req, scratch_ring_bytes_[s] * 2u);
    ComPtr<ID3D12Resource> buf;
    if (!create_default_buffer(
            alloc, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, buf)) {
        return false;
    }
    retire_resource(s, std::move(scratch_ring_[s]));
    scratch_ring_[s] = std::move(buf);
    scratch_ring_bytes_[s] = alloc;
    return true;
}

bool Dx12RtContext::ensure_frame_lights_buffer(u32 slot, u32 required_lights) {
    const u32 s = slot % kRtMaxFramesInFlight;
    const u32 target = std::max<u32>(required_lights, 1u);
    if (frame_lights_buf_[s] && frame_lights_capacity_[s] >= target) {
        return true;
    }
    const u32 cap = std::max<u32>(target, std::max<u32>(frame_lights_capacity_[s] * 2u, 64u));
    ComPtr<ID3D12Resource> buf;
    void* mapped = nullptr;
    if (!create_upload_buffer(static_cast<UINT64>(cap) * sizeof(RtLightData), buf, &mapped)) {
        return false;
    }
    std::memset(mapped, 0, static_cast<std::size_t>(cap) * sizeof(RtLightData));
    if (frame_lights_buf_[s] && frame_lights_mapped_[s] != nullptr) {
        frame_lights_buf_[s]->Unmap(0u, nullptr);
    }
    retire_resource(s, std::move(frame_lights_buf_[s]));
    frame_lights_buf_[s] = std::move(buf);
    frame_lights_mapped_[s] = mapped;
    frame_lights_capacity_[s] = cap;
    return true;
}

bool Dx12RtContext::ensure_prev_pos_buffer(
    std::array<ComPtr<ID3D12Resource>, kRtMaxFramesInFlight>& buffers,
    std::array<void*, kRtMaxFramesInFlight>& mapped,
    u32& capacity,
    u32 required_verts
) {
    const u32 target = std::max<u32>(required_verts, 1u);
    if (capacity >= target && buffers[0]) {
        return true;
    }
    const u32 cap = std::max<u32>(target, capacity * 2u);
    const UINT64 bytes = static_cast<UINT64>(cap) * sizeof(Vec4);
    for (u32 i = 0u; i < kRtMaxFramesInFlight; ++i) {
        ComPtr<ID3D12Resource> buf;
        void* ptr = nullptr;
        if (!create_upload_buffer(bytes, buf, &ptr)) {
            return false;
        }
        std::memset(ptr, 0, static_cast<std::size_t>(bytes));
        if (buffers[i] && mapped[i] != nullptr) {
            buffers[i]->Unmap(0u, nullptr);
        }
        retire_resource(i, std::move(buffers[i]));
        buffers[i] = std::move(buf);
        mapped[i] = ptr;
    }
    capacity = cap;
    return true;
}

bool Dx12RtContext::ensure_default_fallback_buffers() {
    if (!materials_staging_) {
        void* ptr = nullptr;
        if (!create_upload_buffer(sizeof(RtMaterialData), materials_staging_, &ptr)) {
            return false;
        }
        const RtMaterialData def{};
        std::memcpy(ptr, &def, sizeof(RtMaterialData));
        materials_staging_->Unmap(0u, nullptr);
        materials_bytes_ = sizeof(RtMaterialData);
        materials_gpu_ready_ = false;
    }
    if (!tri_surfaces_staging_) {
        void* ptr = nullptr;
        if (!create_upload_buffer(sizeof(RtTriangleSurface), tri_surfaces_staging_, &ptr)) {
            return false;
        }
        const RtTriangleSurface def{0u, 0xFFB8B8B8u, 0u, 0u};
        std::memcpy(ptr, &def, sizeof(RtTriangleSurface));
        tri_surfaces_staging_->Unmap(0u, nullptr);
        tri_surfaces_bytes_ = sizeof(RtTriangleSurface);
        tri_surfaces_gpu_ready_ = false;
        if (heaps_ready_) {
            update_tri_surfaces_srv();
        }
    }
    for (u32 i = 0u; i < kRtMaxFramesInFlight; ++i) {
        if (!ensure_frame_lights_buffer(i, 1u)) {
            return false;
        }
        if (!instance_descs_[i]) {
            constexpr UINT64 kInstBytes = align_up(4u * sizeof(D3D12_RAYTRACING_INSTANCE_DESC), 256u);
            if (!create_upload_buffer(kInstBytes, instance_descs_[i], &instance_descs_mapped_[i])) {
                return false;
            }
            std::memset(instance_descs_mapped_[i], 0, static_cast<std::size_t>(kInstBytes));
        }
    }
    if (dxr11_supported_ && !compaction_size_gpu_) {
        if (!create_default_buffer(
                256u, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS, compaction_size_gpu_)) {
            return false;
        }
        const D3D12_HEAP_PROPERTIES rb_hp = make_heap(D3D12_HEAP_TYPE_READBACK);
        const D3D12_RESOURCE_DESC rb_bd = make_buf_desc(256u);
        if (FAILED(device_->CreateCommittedResource(
                &rb_hp, D3D12_HEAP_FLAG_NONE, &rb_bd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&compaction_size_readback_)))) {
            compaction_size_gpu_.Reset();
            return false;
        }
    }
    return true;
}

D3D12_GPU_VIRTUAL_ADDRESS Dx12RtContext::materials_gpu_va() const noexcept {
    if (materials_gpu_ready_ && materials_gpu_) {
        return materials_gpu_->GetGPUVirtualAddress();
    }
    return materials_staging_ ? materials_staging_->GetGPUVirtualAddress() : 0u;
}

D3D12_GPU_VIRTUAL_ADDRESS Dx12RtContext::frame_lights_gpu_va(u32 slot) const noexcept {
    const u32 s = slot % kRtMaxFramesInFlight;
    return frame_lights_buf_[s] ? frame_lights_buf_[s]->GetGPUVirtualAddress() : 0u;
}

D3D12_VERTEX_BUFFER_VIEW Dx12RtContext::world_prev_pos_vbv(u32 frame_idx) const noexcept {
    const u32 s = frame_idx % kRtMaxFramesInFlight;
    if (!world_prev_pos_buf_[s] || world_prev_pos_capacity_ == 0u) return {};
    return {world_prev_pos_buf_[s]->GetGPUVirtualAddress(), world_prev_pos_capacity_ * 16u, 16u};
}

D3D12_VERTEX_BUFFER_VIEW Dx12RtContext::dyn_prev_pos_vbv(u32 frame_idx) const noexcept {
    const u32 s = frame_idx % kRtMaxFramesInFlight;
    if (!dyn_prev_pos_buf_[s] || dyn_prev_pos_capacity_ == 0u) return {};
    return {dyn_prev_pos_buf_[s]->GetGPUVirtualAddress(), dyn_prev_pos_capacity_ * 16u, 16u};
}

bool Dx12RtContext::has_world_prev_pos_stream(u32 frame_idx) const noexcept {
    const u32 s = frame_idx % kRtMaxFramesInFlight;
    return world_prev_pos_buf_[s] != nullptr && world_vertex_count_ > 0u &&
           world_prev_pos_capacity_ >= world_vertex_count_;
}

bool Dx12RtContext::has_dyn_prev_pos_stream(u32 frame_idx) const noexcept {
    const u32 s = frame_idx % kRtMaxFramesInFlight;
    return dyn_prev_pos_buf_[s] != nullptr && dyn_prev_pos_count_[s] > 0u;
}

bool Dx12RtContext::upload_world_scene(
    const RtWorldSceneUpload& scene,
    ID3D12Resource* world_vb,
    u32 world_vb_stride,
    u32 world_vert_count
) {
    (void)world_vb;
    if (device_ == nullptr) {
        return false;
    }

    static_blas_uncompacted_.Reset();
    static_blas_compacted_.Reset();
    static_blas_uncompacted_bytes_ = 0u;
    static_blas_compacted_bytes_ = 0u;
    static_blas_dirty_ = false;
    static_blas_compaction_pending_ = false;
    static_blas_compaction_wait_frames_ = 0u;
    static_blas_built_ = false;

    for (u32 i = 0u; i < kRtMaxFramesInFlight; ++i) {
        dyn_brush_blas_[i].Reset();
        prev_dirty_world_slices_[i].clear();
    }
    dyn_brush_blas_bytes_.fill(0u);
    dyn_brush_blas_built_.fill(false);
    dyn_brush_refit_counter_.fill(0u);
    dyn_ent_blas_vert_count_.fill(0u);
    dyn_ent_refit_counter_.fill(0u);
    tlas_valid_.fill(false);

    static_world_batches_.assign(scene.static_world_batches.begin(), scene.static_world_batches.end());
    dynamic_submodels_.assign(scene.dynamic_submodels.begin(), scene.dynamic_submodels.end());
    sky_ambient_linear_ = scene.sky_ambient_linear;
    sun_direction_yup_ = scene.sun_direction_yup;
    sun_color_linear_ = scene.sun_color_linear;
    has_sun_light_ = scene.has_sun_light;
    static_index_count_ = static_cast<u32>(scene.static_world_indices.size());
    dyn_submodel_index_count_ = static_cast<u32>(scene.dynamic_submodel_indices.size());
    material_count_ = static_cast<u32>(scene.materials.size());
    u32 inferred_vert_count = world_vert_count;
    if (inferred_vert_count == 0u) {
        for (const u32 idx : scene.static_world_indices) {
            inferred_vert_count = std::max(inferred_vert_count, idx + 1u);
        }
        for (const u32 idx : scene.dynamic_submodel_indices) {
            inferred_vert_count = std::max(inferred_vert_count, idx + 1u);
        }
    }
    world_vertex_count_ = inferred_vert_count;
    world_vb_stride_ = (world_vb_stride > 0u) ? world_vb_stride : static_cast<u32>(sizeof(WorldVertexData));

    stats_ = {};
    stats_.static_world_triangles = static_index_count_ / 3u;
    stats_.static_world_batches = static_cast<u32>(static_world_batches_.size());
    stats_.dynamic_submodel_count = static_cast<u32>(dynamic_submodels_.size());
    stats_.dynamic_submodel_triangles = dyn_submodel_index_count_ / 3u;
    stats_.material_count = material_count_;
    stats_.static_light_count = static_cast<u32>(scene.static_lights.size());
    stats_.frame_light_count = std::min<u32>(stats_.static_light_count, kRtMaxFrameLights);
    stats_.has_sun_light = has_sun_light_;
    for (const auto& m : scene.materials) {
        if (m.emissive_strength > 0.001f || (m.surface_flags & kRtMatFlagEmissive) != 0u) {
            ++stats_.emissive_material_count;
        }
    }

    if (!ensure_default_fallback_buffers()) {
        return false;
    }

    auto stage_static_buf = [&](
        const void* src,
        UINT64 bytes,
        ComPtr<ID3D12Resource>& staging,
        ComPtr<ID3D12Resource>& gpu,
        UINT64& out_bytes
    ) -> bool {
        staging.Reset();
        gpu.Reset();
        out_bytes = 0u;
        if (bytes == 0u || src == nullptr) {
            return true;
        }
        void* ptr = nullptr;
        if (!create_upload_buffer(bytes, staging, &ptr)) {
            return false;
        }
        std::memcpy(ptr, src, static_cast<std::size_t>(bytes));
        staging->Unmap(0u, nullptr);
        if (!create_default_buffer(bytes, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, gpu)) {
            return false;
        }
        out_bytes = bytes;
        return true;
    };

    materials_gpu_ready_ = false;
    const RtMaterialData fallback_mat{};
    const void* mat_src = scene.materials.empty() ? static_cast<const void*>(&fallback_mat) : scene.materials.data();
    const UINT64 mat_bytes = static_cast<UINT64>(std::max<u32>(material_count_, 1u)) * sizeof(RtMaterialData);
    if (!stage_static_buf(mat_src, mat_bytes, materials_staging_, materials_gpu_, materials_bytes_)) {
        return false;
    }

    tri_surface_count_ = static_cast<u32>(scene.static_triangle_surfaces.size());
    tri_surfaces_gpu_ready_ = false;
    const RtTriangleSurface fallback_tri_surf{0u, 0xFFB8B8B8u, 0u, 0u};
    const void* tri_surf_src = scene.static_triangle_surfaces.empty()
        ? static_cast<const void*>(&fallback_tri_surf)
        : scene.static_triangle_surfaces.data();
    const UINT64 tri_surf_bytes =
        static_cast<UINT64>(std::max<u32>(tri_surface_count_, 1u)) * sizeof(RtTriangleSurface);
    if (!stage_static_buf(
            tri_surf_src, tri_surf_bytes, tri_surfaces_staging_, tri_surfaces_gpu_, tri_surfaces_bytes_)) {
        return false;
    }
    if (heaps_ready_) {
        update_tri_surfaces_srv();
    }

    if (!stage_static_buf(
            scene.static_world_indices.data(),
            static_cast<UINT64>(scene.static_world_indices.size()) * sizeof(u32),
            static_ib_staging_, static_ib_gpu_, static_ib_bytes_)) {
        return false;
    }
    static_blas_dirty_ = (static_ib_bytes_ > 0u);

    if (!stage_static_buf(
            scene.dynamic_submodel_indices.data(),
            static_cast<UINT64>(scene.dynamic_submodel_indices.size()) * sizeof(u32),
            dyn_submodel_ib_staging_, dyn_submodel_ib_gpu_, dyn_submodel_ib_bytes_)) {
        return false;
    }

    const u32 init_lights = std::min<u32>(static_cast<u32>(scene.static_lights.size()), kRtMaxFrameLights);
    for (u32 i = 0u; i < kRtMaxFramesInFlight; ++i) {
        if (!ensure_frame_lights_buffer(i, std::max<u32>(init_lights, 1u))) {
            return false;
        }
        if (init_lights > 0u && frame_lights_mapped_[i] != nullptr) {
            std::memcpy(frame_lights_mapped_[i], scene.static_lights.data(), init_lights * sizeof(RtLightData));
        }
        frame_lights_count_[i] = init_lights;
    }

    if (world_vertex_count_ > 0u) {
        if (!ensure_prev_pos_buffer(
                world_prev_pos_buf_, world_prev_pos_mapped_, world_prev_pos_capacity_, world_vertex_count_)) {
            return false;
        }
        for (u32 i = 0u; i < kRtMaxFramesInFlight; ++i) {
            if (world_prev_pos_mapped_[i] != nullptr) {
                std::memset(world_prev_pos_mapped_[i], 0, static_cast<std::size_t>(world_vertex_count_) * sizeof(Vec4));
            }
        }
    }

    static_buffers_copy_pending_ = true;
    return true;
}

void Dx12RtContext::update_frame_motion(const RtFrameMotionData& motion, u32 frame_idx) {
    if (device_ == nullptr) {
        return;
    }
    const u32 slot = frame_idx % kRtMaxFramesInFlight;

    const u32 light_cnt = std::min<u32>(static_cast<u32>(motion.frame_lights.size()), kRtMaxFrameLights);
    if (ensure_frame_lights_buffer(slot, std::max<u32>(light_cnt, 1u))) {
        if (light_cnt > 0u && frame_lights_mapped_[slot] != nullptr) {
            std::memcpy(frame_lights_mapped_[slot], motion.frame_lights.data(), light_cnt * sizeof(RtLightData));
        }
        frame_lights_count_[slot] = light_cnt;
    }

    u32 total_world_motion_verts = 0u;
    if (world_prev_pos_mapped_[slot] != nullptr && world_prev_pos_capacity_ > 0u) {
        auto* dst = static_cast<Vec4*>(world_prev_pos_mapped_[slot]);
        for (const auto& old : prev_dirty_world_slices_[slot]) {
            if (old.first_vertex < world_prev_pos_capacity_) {
                const u32 n = std::min<u32>(old.vertex_count, world_prev_pos_capacity_ - old.first_vertex);
                std::memset(dst + old.first_vertex, 0, static_cast<std::size_t>(n) * sizeof(Vec4));
            }
        }
        prev_dirty_world_slices_[slot].clear();

        for (const auto& sl : motion.world_motion_slices) {
            if (sl.vertex_count == 0u || sl.first_vertex >= world_prev_pos_capacity_ ||
                sl.prev_pos_offset >= motion.prev_world_slice_positions.size()) {
                continue;
            }
            const u32 avail_dst = world_prev_pos_capacity_ - sl.first_vertex;
            const u32 avail_src = static_cast<u32>(motion.prev_world_slice_positions.size()) - sl.prev_pos_offset;
            const u32 cnt = std::min<u32>(sl.vertex_count, std::min<u32>(avail_dst, avail_src));
            const Vec3* src = motion.prev_world_slice_positions.data() + sl.prev_pos_offset;
            for (u32 v = 0u; v < cnt; ++v) {
                dst[sl.first_vertex + v] = Vec4{src[v].x, src[v].y, src[v].z, 1.0f};
            }
            prev_dirty_world_slices_[slot].push_back(RtVertexMotionSlice{sl.first_vertex, cnt, 0u});
            total_world_motion_verts += cnt;
        }
    }

    const u32 dyn_prev_cnt = static_cast<u32>(motion.prev_dynamic_entity_positions.size());
    if (dyn_prev_cnt > 0u &&
        ensure_prev_pos_buffer(dyn_prev_pos_buf_, dyn_prev_pos_mapped_, dyn_prev_pos_capacity_, dyn_prev_cnt)) {
        auto* dst = static_cast<Vec4*>(dyn_prev_pos_mapped_[slot]);
        const Vec3* src = motion.prev_dynamic_entity_positions.data();
        for (u32 v = 0u; v < dyn_prev_cnt; ++v) {
            dst[v] = Vec4{src[v].x, src[v].y, src[v].z, 1.0f};
        }
        dyn_prev_pos_count_[slot] = dyn_prev_cnt;
    } else {
        dyn_prev_pos_count_[slot] = 0u;
    }

    stats_.frame_light_count = light_cnt;
    stats_.world_motion_slice_count = static_cast<u32>(motion.world_motion_slices.size());
    stats_.world_motion_vertex_count = total_world_motion_verts;
    stats_.dynamic_entity_motion_vertex_count = dyn_prev_cnt;
    stats_.viewmodel_isolated =
        motion.viewmodel_isolation.active_this_frame && motion.viewmodel_isolation.isolate_from_world_tlas;
    if (motion.camera_discontinuity_reset) {
        ++stats_.temporal_reset_count;
    }
}

void Dx12RtContext::record_accel_builds(
    ID3D12GraphicsCommandList4* cmd,
    u32 frame_idx,
    ID3D12Resource* world_vb,
    u32 world_vb_stride,
    ID3D12Resource* dyn_vb,
    u32 dyn_vert_count
) {
    if (device_ == nullptr || cmd == nullptr) {
        return;
    }
    const u32 slot = frame_idx % kRtMaxFramesInFlight;
    retired_resources_[slot].clear();

    // 1. Copy staged static buffers into fast DEFAULT VRAM
    if (static_buffers_copy_pending_) {
        std::array<D3D12_RESOURCE_BARRIER, 4> post_copy{};
        UINT cnt = 0u;
        auto copy_one = [&](ID3D12Resource* src, ID3D12Resource* dst, UINT64 bytes, D3D12_RESOURCE_STATES after) {
            if (src != nullptr && dst != nullptr && bytes > 0u) {
                cmd->CopyBufferRegion(dst, 0u, src, 0u, bytes);
                post_copy[cnt++] = make_transition(dst, D3D12_RESOURCE_STATE_COPY_DEST, after);
            }
        };
        copy_one(materials_staging_.Get(), materials_gpu_.Get(), materials_bytes_,
                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if (materials_gpu_ && materials_bytes_ > 0u) materials_gpu_ready_ = true;
        copy_one(tri_surfaces_staging_.Get(), tri_surfaces_gpu_.Get(), tri_surfaces_bytes_,
                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if (tri_surfaces_gpu_ && tri_surfaces_bytes_ > 0u) {
            tri_surfaces_gpu_ready_ = true;
            if (heaps_ready_) {
                update_tri_surfaces_srv();
            }
        }
        copy_one(static_ib_staging_.Get(), static_ib_gpu_.Get(), static_ib_bytes_,
                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        copy_one(dyn_submodel_ib_staging_.Get(), dyn_submodel_ib_gpu_.Get(), dyn_submodel_ib_bytes_,
                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if (cnt > 0u) {
            cmd->ResourceBarrier(cnt, post_copy.data());
        }
        static_buffers_copy_pending_ = false;
    }

    if (!dxr11_supported_ || !ensure_default_fallback_buffers()) {
        tlas_valid_[slot] = false;
        return;
    }

    const u32 stride = (world_vb_stride > 0u) ? world_vb_stride : world_vb_stride_;

    // 2. Finalize deferred static BLAS compaction once readback fence has retired (zero GPU stall)
    if (static_blas_compaction_pending_) {
        if (static_blas_compaction_wait_frames_ > 0u) {
            --static_blas_compaction_wait_frames_;
        }
        if (static_blas_compaction_wait_frames_ == 0u && compaction_size_readback_ && static_blas_uncompacted_) {
            UINT64 compacted = 0u;
            const D3D12_RANGE r_read{0u, sizeof(UINT64)};
            void* ptr = nullptr;
            if (SUCCEEDED(compaction_size_readback_->Map(0u, &r_read, &ptr)) && ptr != nullptr) {
                std::memcpy(&compacted, ptr, sizeof(UINT64));
                const D3D12_RANGE r_none{0u, 0u};
                compaction_size_readback_->Unmap(0u, &r_none);
            }
            static_blas_compaction_pending_ = false;

            const UINT64 aligned_c = align_up(compacted, kAsAlign);
            if (aligned_c > 0u && aligned_c < static_blas_uncompacted_bytes_) {
                ComPtr<ID3D12Resource> compact_res;
                if (create_default_buffer(
                        aligned_c, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                        D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, compact_res)) {
                    cmd->CopyRaytracingAccelerationStructure(
                        compact_res->GetGPUVirtualAddress(),
                        static_blas_uncompacted_->GetGPUVirtualAddress(),
                        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT
                    );
                    const D3D12_RESOURCE_BARRIER uav = make_uav_barrier(compact_res.Get());
                    cmd->ResourceBarrier(1u, &uav);
                    const UINT64 saved_kb = (static_blas_uncompacted_bytes_ - aligned_c) / 1024u;
                    retire_resource(slot, std::move(static_blas_uncompacted_));
                    static_blas_compacted_ = std::move(compact_res);
                    static_blas_compacted_bytes_ = aligned_c;
                    core::log_info(
                        "RHI/DX12/RT",
                        "Compacted static world BLAS: " + std::to_string(aligned_c / 1024u) +
                            " KB (saved " + std::to_string(saved_kb) + " KB)."
                    );
                }
            }
        }
    }

    auto ensure_as_buffer = [&](ComPtr<ID3D12Resource>& res, UINT64& cap, UINT64 req, bool grow2x) -> bool {
        const UINT64 need = align_up(req, kAsAlign);
        if (need == 0u) return false;
        if (res && cap >= need) return true;
        const UINT64 alloc = grow2x ? std::max(need, cap * 2u) : need;
        ComPtr<ID3D12Resource> fresh;
        if (!create_default_buffer(
                alloc, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, fresh)) {
            return false;
        }
        retire_resource(slot, std::move(res));
        res = std::move(fresh);
        cap = alloc;
        return true;
    };

    // 3a. Static World BLAS (PREFER_FAST_TRACE | ALLOW_COMPACTION)
    std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> static_geoms;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS static_in{};
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO static_pb{};
    bool build_static = false;
    if (static_blas_dirty_ && world_vb != nullptr && static_ib_gpu_ && static_index_count_ >= 3u) {
        const D3D12_GPU_VIRTUAL_ADDRESS vb_va = world_vb->GetGPUVirtualAddress();
        const D3D12_GPU_VIRTUAL_ADDRESS ib_va = static_ib_gpu_->GetGPUVirtualAddress();
        if (!static_world_batches_.empty()) {
            // Merge contiguous opaque (blend_mode == 0) static batches into ONE single OPAQUE
            // geometry desc (GeometryIndex == 0) so CommittedPrimitiveIndex() matches g_tri_surfaces[prim_id] 1:1,
            // and place translucent static batches (blend_mode != 0) into GeometryIndex == 1 (NON_OPAQUE).
            u32 opaque_first = 0u;
            u32 opaque_cnt = 0u;
            bool opaque_contiguous = true;
            u32 trans_first = 0u;
            u32 trans_cnt = 0u;
            bool trans_contiguous = true;
            for (const auto& b : static_world_batches_) {
                if (b.is_sky || b.index_count < 3u || (b.index_count % 3u) != 0u ||
                    b.first_index > static_index_count_ || b.index_count > static_index_count_ - b.first_index) {
                    continue;
                }
                if (b.blend_mode == 0u) {
                    if (opaque_cnt == 0u) {
                        opaque_first = b.first_index;
                    } else if (b.first_index != opaque_first + opaque_cnt) {
                        opaque_contiguous = false;
                    }
                    opaque_cnt += b.index_count;
                } else {
                    if (trans_cnt == 0u) {
                        trans_first = b.first_index;
                    } else if (b.first_index != trans_first + trans_cnt) {
                        trans_contiguous = false;
                    }
                    trans_cnt += b.index_count;
                }
            }

            if (opaque_contiguous && trans_contiguous && (opaque_cnt > 0u || trans_cnt > 0u)) {
                static_geoms.reserve(2u);
                if (opaque_cnt > 0u) {
                    static_geoms.push_back(make_tri_geom(
                        vb_va, stride, world_vertex_count_,
                        ib_va + static_cast<UINT64>(opaque_first) * sizeof(u32), opaque_cnt, true
                    ));
                }
                if (trans_cnt > 0u) {
                    static_geoms.push_back(make_tri_geom(
                        vb_va, stride, world_vertex_count_,
                        ib_va + static_cast<UINT64>(trans_first) * sizeof(u32), trans_cnt, false
                    ));
                }
            } else {
                static_geoms.reserve(static_world_batches_.size());
                for (const auto& b : static_world_batches_) {
                    if (b.is_sky || b.index_count < 3u || (b.index_count % 3u) != 0u ||
                        b.first_index > static_index_count_ || b.index_count > static_index_count_ - b.first_index) {
                        continue;
                    }
                    static_geoms.push_back(make_tri_geom(
                        vb_va, stride, world_vertex_count_,
                        ib_va + static_cast<UINT64>(b.first_index) * sizeof(u32), b.index_count,
                        b.blend_mode == 0u
                    ));
                }
            }
        } else {
            static_geoms.push_back(make_tri_geom(
                vb_va, stride, world_vertex_count_, ib_va, (static_index_count_ / 3u) * 3u, true
            ));
        }
        if (!static_geoms.empty()) {
            static_in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
            static_in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE |
                              D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION;
            static_in.NumDescs = static_cast<UINT>(static_geoms.size());
            static_in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
            static_in.pGeometryDescs = static_geoms.data();
            device_->GetRaytracingAccelerationStructurePrebuildInfo(&static_in, &static_pb);
            build_static = ensure_as_buffer(
                static_blas_uncompacted_, static_blas_uncompacted_bytes_,
                static_pb.ResultDataMaxSizeInBytes, false
            );
        }
    }

    // 3b. Dynamic Brush Submodel BLAS (ALLOW_UPDATE refit / periodic rebuild)
    std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> brush_geoms;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS brush_in{};
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO brush_pb{};
    bool build_brush = false;
    bool refit_brush = false;
    if (!dynamic_submodels_.empty() && world_vb != nullptr && dyn_submodel_ib_gpu_ && dyn_submodel_index_count_ >= 3u) {
        const D3D12_GPU_VIRTUAL_ADDRESS vb_va = world_vb->GetGPUVirtualAddress();
        const D3D12_GPU_VIRTUAL_ADDRESS ib_va = dyn_submodel_ib_gpu_->GetGPUVirtualAddress();
        brush_geoms.reserve(dynamic_submodels_.size());
        for (const auto& sm : dynamic_submodels_) {
            if (sm.index_count < 3u || (sm.index_count % 3u) != 0u ||
                sm.first_index > dyn_submodel_index_count_ ||
                sm.index_count > dyn_submodel_index_count_ - sm.first_index) {
                continue;
            }
            brush_geoms.push_back(make_tri_geom(
                vb_va, stride, world_vertex_count_,
                ib_va + static_cast<UINT64>(sm.first_index) * sizeof(u32), sm.index_count,
                sm.blend_mode == 0u
            ));
        }
        if (!brush_geoms.empty()) {
            refit_brush = dyn_brush_blas_built_[slot] && dyn_brush_blas_[slot] != nullptr &&
                          dyn_brush_refit_counter_[slot] < 64u;
            brush_in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
            brush_in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE |
                             D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD |
                             (refit_brush ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE
                                          : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_NONE);
            brush_in.NumDescs = static_cast<UINT>(brush_geoms.size());
            brush_in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
            brush_in.pGeometryDescs = brush_geoms.data();
            device_->GetRaytracingAccelerationStructurePrebuildInfo(&brush_in, &brush_pb);
            build_brush = refit_brush || ensure_as_buffer(
                dyn_brush_blas_[slot], dyn_brush_blas_bytes_[slot], brush_pb.ResultDataMaxSizeInBytes, false
            );
        }
    }

    // 3c. Dynamic Skinned Entity BLAS (non-indexed; viewmodel is strictly excluded!)
    D3D12_RAYTRACING_GEOMETRY_DESC ent_geom{};
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS ent_in{};
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO ent_pb{};
    bool build_ent = false;
    bool refit_ent = false;
    const u32 usable_dyn_verts = (dyn_vert_count / 3u) * 3u;
    if (dyn_vb != nullptr && usable_dyn_verts >= 3u) {
        ent_geom = make_tri_geom(
            dyn_vb->GetGPUVirtualAddress(), static_cast<u32>(sizeof(WorldVertexData)),
            usable_dyn_verts, 0u, 0u, true
        );
        refit_ent = (dyn_ent_blas_[slot] != nullptr) &&
                    (dyn_ent_blas_vert_count_[slot] == usable_dyn_verts) &&
                    (dyn_ent_refit_counter_[slot] < 32u);
        ent_in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        ent_in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE |
                       D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD |
                       (refit_ent ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE
                                  : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_NONE);
        ent_in.NumDescs = 1u;
        ent_in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        ent_in.pGeometryDescs = &ent_geom;
        device_->GetRaytracingAccelerationStructurePrebuildInfo(&ent_in, &ent_pb);
        build_ent = refit_ent || ensure_as_buffer(
            dyn_ent_blas_[slot], dyn_ent_blas_bytes_[slot], ent_pb.ResultDataMaxSizeInBytes, true
        );
    } else {
        dyn_ent_blas_vert_count_[slot] = 0u;
    }

    // 3d. Build active TLAS instance list (Static World + Dynamic Brushes + Dynamic Entities)
    ID3D12Resource* static_as = static_blas_compacted_ ? static_blas_compacted_.Get() : static_blas_uncompacted_.Get();
    std::array<D3D12_RAYTRACING_INSTANCE_DESC, 3> insts{};
    u32 inst_cnt = 0u;
    if (static_as != nullptr && (static_blas_built_ || build_static)) {
        insts[inst_cnt++] = make_instance(
            0u, 0x01u, D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_FRONT_COUNTERCLOCKWISE, static_as->GetGPUVirtualAddress()
        );
    }
    if (build_brush && dyn_brush_blas_[slot]) {
        insts[inst_cnt++] = make_instance(
            1u, 0x02u, D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_FRONT_COUNTERCLOCKWISE,
            dyn_brush_blas_[slot]->GetGPUVirtualAddress()
        );
    }
    if (build_ent && dyn_ent_blas_[slot]) {
        insts[inst_cnt++] = make_instance(
            2u, 0x04u, D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE,
            dyn_ent_blas_[slot]->GetGPUVirtualAddress()
        );
    }
    if (inst_cnt == 0u) {
        tlas_valid_[slot] = false;
        return;
    }

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS tlas_in{};
    tlas_in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    tlas_in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    tlas_in.NumDescs = inst_cnt;
    tlas_in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    tlas_in.InstanceDescs = instance_descs_[slot]->GetGPUVirtualAddress();
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO tlas_pb{};
    device_->GetRaytracingAccelerationStructurePrebuildInfo(&tlas_in, &tlas_pb);

    ID3D12Resource* prev_tlas_ptr = tlas_[slot].Get();
    if (!ensure_as_buffer(tlas_[slot], tlas_bytes_[slot], tlas_pb.ResultDataMaxSizeInBytes, false)) {
        tlas_valid_[slot] = false;
        return;
    }
    if (tlas_[slot].Get() != prev_tlas_ptr && heaps_ready_) {
        update_tlas_srv(slot);
    }

    // 4. Bump-allocate non-overlapping 256B-aligned per-frame scratch slices
    const UINT64 s_static = build_static ? align_up(static_pb.ScratchDataSizeInBytes, kAsAlign) : 0u;
    const UINT64 s_brush = build_brush
        ? align_up(refit_brush ? brush_pb.UpdateScratchDataSizeInBytes : brush_pb.ScratchDataSizeInBytes, kAsAlign)
        : 0u;
    const UINT64 s_ent = build_ent
        ? align_up(refit_ent ? ent_pb.UpdateScratchDataSizeInBytes : ent_pb.ScratchDataSizeInBytes, kAsAlign)
        : 0u;
    const UINT64 s_tlas = align_up(tlas_pb.ScratchDataSizeInBytes, kAsAlign);

    if (!ensure_scratch_buffer(slot, s_static + s_brush + s_ent + s_tlas)) {
        tlas_valid_[slot] = false;
        return;
    }

    UINT64 scratch_va = scratch_ring_[slot]->GetGPUVirtualAddress();
    std::array<D3D12_RESOURCE_BARRIER, 4> uav_barriers{};
    UINT uav_cnt = 0u;

    // 5. Record BLAS builds/refits + consolidated explicit UAV barriers
    if (build_static) {
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bd{
            static_blas_uncompacted_->GetGPUVirtualAddress(), static_in, 0u, scratch_va
        };
        scratch_va += s_static;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC pb{
            compaction_size_gpu_->GetGPUVirtualAddress(),
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE
        };
        cmd->BuildRaytracingAccelerationStructure(&bd, 1u, &pb);
        uav_barriers[uav_cnt++] = make_uav_barrier(static_blas_uncompacted_.Get());
        uav_barriers[uav_cnt++] = make_uav_barrier(compaction_size_gpu_.Get());
        static_blas_dirty_ = false;
        static_blas_built_ = true;
        static_blas_compaction_pending_ = true;
        static_blas_compaction_wait_frames_ = kRtMaxFramesInFlight;
    }
    if (build_brush) {
        const D3D12_GPU_VIRTUAL_ADDRESS dst_va = dyn_brush_blas_[slot]->GetGPUVirtualAddress();
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bd{
            dst_va, brush_in, refit_brush ? dst_va : 0u, scratch_va
        };
        scratch_va += s_brush;
        cmd->BuildRaytracingAccelerationStructure(&bd, 0u, nullptr);
        uav_barriers[uav_cnt++] = make_uav_barrier(dyn_brush_blas_[slot].Get());
        dyn_brush_blas_built_[slot] = true;
        dyn_brush_refit_counter_[slot] = refit_brush ? (dyn_brush_refit_counter_[slot] + 1u) : 0u;
    }
    if (build_ent) {
        const D3D12_GPU_VIRTUAL_ADDRESS dst_va = dyn_ent_blas_[slot]->GetGPUVirtualAddress();
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bd{
            dst_va, ent_in, refit_ent ? dst_va : 0u, scratch_va
        };
        scratch_va += s_ent;
        cmd->BuildRaytracingAccelerationStructure(&bd, 0u, nullptr);
        uav_barriers[uav_cnt++] = make_uav_barrier(dyn_ent_blas_[slot].Get());
        dyn_ent_blas_vert_count_[slot] = usable_dyn_verts;
        dyn_ent_refit_counter_[slot] = refit_ent ? (dyn_ent_refit_counter_[slot] + 1u) : 0u;
    }
    if (uav_cnt > 0u) {
        cmd->ResourceBarrier(uav_cnt, uav_barriers.data());
    }
    if (build_static && compaction_size_gpu_ && compaction_size_readback_) {
        const D3D12_RESOURCE_BARRIER to_src = make_transition(
            compaction_size_gpu_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE
        );
        cmd->ResourceBarrier(1u, &to_src);
        cmd->CopyBufferRegion(compaction_size_readback_.Get(), 0u, compaction_size_gpu_.Get(), 0u, sizeof(UINT64));
        const D3D12_RESOURCE_BARRIER to_uav = make_transition(
            compaction_size_gpu_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS
        );
        cmd->ResourceBarrier(1u, &to_uav);
    }

    // 6. Upload instance descriptors, build TLAS, and emit explicit UAV barrier before RayQuery
    std::memcpy(instance_descs_mapped_[slot], insts.data(), inst_cnt * sizeof(D3D12_RAYTRACING_INSTANCE_DESC));
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC tlas_bd{
        tlas_[slot]->GetGPUVirtualAddress(), tlas_in, 0u, scratch_va
    };
    cmd->BuildRaytracingAccelerationStructure(&tlas_bd, 0u, nullptr);
    const D3D12_RESOURCE_BARRIER tlas_uav = make_uav_barrier(tlas_[slot].Get());
    cmd->ResourceBarrier(1u, &tlas_uav);
    tlas_valid_[slot] = true;
}

RtSceneStats Dx12RtContext::stats() const noexcept {
    return stats_;
}

} // namespace gsr::rhi::dx12

#endif // defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12
