#include "dx12/dx12_device_internal.hpp"
#if defined(GSR_HAS_DXIL_SHADERS) && GSR_HAS_DXIL_SHADERS
#include "rt_lighting_dxil.hpp"
#include "rt_svgf_temporal_dxil.hpp"
#include "rt_svgf_atrous_dxil.hpp"
#include "rt_composite_debug_dxil.hpp"
#endif

#if defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12

namespace gsr::rhi::dx12_detail {

bool Dx12Device::record_rt_scene_frame(
    ID3D12GraphicsCommandList* cmd,
    ID3D12Resource* back_buffer,
    u32 slot,
    const FrameInput& input,
    FrameStats& stats
) {
    if (!command_list4_ || !device5_ || !rt_ctx_.is_initialized() || !info_.rt_caps.inline_ray_query_supported) {
        return false;
    }

    const auto sel = upscalers::UpscalerRegistry::resolve_selection(rt_config_, info_.rt_caps);
    const Extent2D render_ext = compute_upscaler_render_extent(
        extent_, sel.effective_upscaler, rt_config_.upscaler_quality
    );
    if (!rt_ctx_.ensure_targets(
            device5_.Get(),
            std::max<u32>(render_ext.width, 1u),
            std::max<u32>(render_ext.height, 1u),
            std::max<u32>(extent_.width, 1u),
            std::max<u32>(extent_.height, 1u))) {
        return false;
    }
    if (!rt_compute_psos_loaded_) {
#if defined(GSR_HAS_DXIL_SHADERS) && GSR_HAS_DXIL_SHADERS
        rt_compute_psos_loaded_ = rt_ctx_.build_compute_pipelines(
            std::span<const u8>(gsr::shaders::kRtLightingDxil.data(), gsr::shaders::kRtLightingDxil.size()),
            std::span<const u8>(gsr::shaders::kRtSvgfTemporalDxil.data(), gsr::shaders::kRtSvgfTemporalDxil.size()),
            std::span<const u8>(gsr::shaders::kRtSvgfAtrousDxil.data(), gsr::shaders::kRtSvgfAtrousDxil.size()),
            std::span<const u8>(gsr::shaders::kRtCompositeDebugDxil.data(), gsr::shaders::kRtCompositeDebugDxil.size())
        );
#else
        rt_compute_psos_loaded_ = rt_ctx_.build_compute_pipelines({}, {}, {}, {});
#endif
        if (!rt_compute_psos_loaded_) {
            return false;
        }
    }

    // 1. Build BLAS/TLAS acceleration structures + upload RT scene/motion structured buffers
    rt_ctx_.record_accel_builds(
        command_list4_.Get(),
        slot,
        world_vb_[slot].Get(),
        static_cast<u32>(sizeof(WorldVertexData)),
        dyn_ent_vb_[slot].Get(),
        dyn_ent_vertex_count_
    );

    // 2. Camera matrices: unjittered for exact MotionVectors, Halton (2, 3) jittered for primary G-buffer
    const f32 rw = static_cast<f32>(std::max<u32>(render_ext.width, 1u));
    const f32 rh = static_cast<f32>(std::max<u32>(render_ext.height, 1u));
    const f32 aspect = rw / rh;
    const f32 hfov_43_rad = std::clamp(input.fov_degrees, 50.0f, 130.0f) * math::kPi / 180.0f;
    const f32 fov_y_rad = 2.0f * std::atan(std::tan(hfov_43_rad * 0.5f) * 0.75f);
    constexpr f32 kNear = 4.0f;
    constexpr f32 kFar = 16384.0f;

    const math::Mat4 proj_unjittered = perspective_dx12(fov_y_rad, aspect, kNear, kFar);
    const bool use_temporal_jitter =
        (sel.svgf_bypassed_for_ai_denoiser || sel.effective_upscaler != UpscalerBackend::Off) &&
        (rt_config_.debug_view == RayTracingDebugView::Off);
    const u32 jitter_phases = compute_jitter_phase_count(render_ext.width, extent_.width);
    const Vec2 jitter_px = use_temporal_jitter
        ? halton_jitter_pixels(total_frame_counter_, jitter_phases)
        : Vec2{0.0f, 0.0f};
    math::Mat4 proj_jittered = proj_unjittered;
    // Right-handed -Z projection (w_clip = -z_view):
    //   x_ndc = x_clip/w - P[2,0],  y_ndc = y_clip/w - P[2,1]
    //   px = (x_ndc*0.5 + 0.5)*rw,  py = (0.5 - y_ndc*0.5)*rh
    // Shifting the rendered sample by (+jitter_px.x, +jitter_px.y) in screen-pixel space:
    //   P[2,0] -= (2*jx)/rw  ->  delta_px = +jx
    //   P[2,1] += (2*jy)/rh  ->  delta_py = +jy
    proj_jittered.at(2, 0) -= (2.0f * jitter_px.x) / rw;
    proj_jittered.at(2, 1) += (2.0f * jitter_px.y) / rh;

    const f32 pitch = std::clamp(input.camera_pitch, -1.52f, 1.52f);
    const Vec3 forward{
        std::cos(pitch) * std::sin(input.camera_yaw),
        std::sin(pitch),
        -std::cos(pitch) * std::cos(input.camera_yaw)
    };
    const Vec3 eye = input.camera_position;
    const Vec3 target{eye.x + forward.x, eye.y + forward.y, eye.z + forward.z};
    const Vec3 rolled_up = compute_camera_up_with_roll(
        forward, input.camera_roll, input.underwater_warp, input.time_seconds
    );
    const math::Mat4 view = math::look_at(eye, target, rolled_up);
    const math::Mat4 view_rot = math::look_at({0.0f, 0.0f, 0.0f}, forward, rolled_up);
    const math::Mat4 cur_vp = math::multiply(proj_unjittered, view);
    const math::Mat4 cur_vp_jit = math::multiply(proj_jittered, view);
    const math::Mat4 cur_vp_rot = math::multiply(proj_unjittered, view_rot);
    const bool reset_hist = temporal_reset_pending_ || !has_prev_vp_;
    const math::Mat4 prev_vp_use = reset_hist ? cur_vp : prev_vp_;
    const math::Mat4 prev_vp_rot_use = reset_hist ? cur_vp_rot : prev_vp_rot_unjittered_;

    const Vec3 cur_fwd = math::normalize(forward);
    const Vec3 cur_right = math::normalize(math::cross(cur_fwd, rolled_up));
    const Vec3 cur_up = math::normalize(math::cross(cur_right, cur_fwd));

    // 3. MRT G-Buffer Raster Pass (World + Skybox + Dynamic Entities + Isolated Viewmodel)
    dx12::RtGbufferFrameCB gcb{};
    std::memcpy(gcb.cur_vp_jittered, cur_vp_jit.m.data(), sizeof(gcb.cur_vp_jittered));
    std::memcpy(gcb.cur_vp_unjittered, cur_vp.m.data(), sizeof(gcb.cur_vp_unjittered));
    std::memcpy(gcb.prev_vp_unjittered, prev_vp_use.m.data(), sizeof(gcb.prev_vp_unjittered));
    std::memcpy(gcb.cur_vp_rot_unjittered, cur_vp_rot.m.data(), sizeof(gcb.cur_vp_rot_unjittered));
    std::memcpy(gcb.prev_vp_rot_unjittered, prev_vp_rot_use.m.data(), sizeof(gcb.prev_vp_rot_unjittered));
    gcb.render_size_inv[0] = rw; gcb.render_size_inv[1] = rh;
    gcb.render_size_inv[2] = 1.0f / rw; gcb.render_size_inv[3] = 1.0f / rh;
    gcb.camera_pos_near[0] = eye.x; gcb.camera_pos_near[1] = eye.y; gcb.camera_pos_near[2] = eye.z; gcb.camera_pos_near[3] = kNear;
    gcb.camera_params[0] = kFar;
    gcb.camera_params[1] = std::clamp(rt_config_.pre_exposure, 1e-4f, 65536.0f);
    gcb.camera_params[2] = input.overbright_scale;
    gcb.camera_params[3] = input.time_seconds;
    gcb.flags_params[0] = input.fullbright_mode ? 1.0f : 0.0f;
    // flags_params.y MUST be reset_hist (NOT has_world_lightmap_!) — dx12_rt_gbuffer_shaders.hpp
    // zeroes motion vectors when flags_params.y > 0.5!
    gcb.flags_params[1] = reset_hist ? 1.0f : 0.0f;
    gcb.flags_params[2] = has_world_lightmap_ ? 1.0f : 0.0f;
    for (std::size_t i = 0u; i < 12u; ++i) {
        gcb.lightstyles[i] = input.lightstyles[i];
    }

    ID3D12DescriptorHeap* main_heaps[2] = {srv_heap_.Get(), sampler_heap_.Get()};
    cmd->SetDescriptorHeaps(2u, main_heaps);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    rt_ctx_.begin_gbuffer_pass(cmd, slot, gcb);
    cmd->SetGraphicsRootDescriptorTable(3u, get_srv_gpu_handle(has_world_lightmap_ ? kSrvWorldLightmap : kSrvWhite));
    cmd->SetGraphicsRootDescriptorTable(5u, get_sampler_gpu_handle(kSamplerWorldDiffuse));
    cmd->SetGraphicsRootDescriptorTable(6u, get_sampler_gpu_handle(kSamplerLightmap));

    // 3a. Skybox G-buffer (rotational-only motion vectors, linear depth = far)
    if (input.enable_skybox && has_skybox_ && skybox_vb_ && rt_ctx_.pso_gbuffer_skybox()) {
        cmd->SetPipelineState(rt_ctx_.pso_gbuffer_skybox());
        const D3D12_VERTEX_BUFFER_VIEW sky_vbv{
            skybox_vb_->GetGPUVirtualAddress(),
            static_cast<UINT>(36u * sizeof(SkyboxVertex)),
            static_cast<UINT>(sizeof(SkyboxVertex))
        };
        cmd->IASetVertexBuffers(0u, 1u, &sky_vbv);
        dx12::RtGbufferDrawConstants sdc{};
        cmd->SetGraphicsRoot32BitConstants(1u, sizeof(sdc) / 4u, &sdc, 0u);
        for (u32 face = 0u; face < 6u; ++face) {
            cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(kSrvSkyboxBase + face));
            cmd->DrawInstanced(6u, 1u, face * 6u, 0u);
            ++stats.draw_calls;
            stats.triangles += 2u;
        }
    }

    // 3b. World Geometry G-buffer (opaque + alpha-tested + translucent/additive)
    if (has_world_ && world_vb_[slot] && world_ib_[slot] && !world_batches_.empty()) {
        const bool has_prev_stream = rt_ctx_.has_world_prev_pos_stream(slot);
        D3D12_VERTEX_BUFFER_VIEW vbvs[2]{};
        vbvs[0] = {
            world_vb_[slot]->GetGPUVirtualAddress(),
            static_cast<UINT>(world_vb_cpu_.size() * sizeof(WorldVertexData)),
            static_cast<UINT>(sizeof(WorldVertexData))
        };
        if (has_prev_stream) {
            vbvs[1] = rt_ctx_.world_prev_pos_vbv(slot);
            cmd->IASetVertexBuffers(0u, 2u, vbvs);
        } else {
            cmd->IASetVertexBuffers(0u, 1u, vbvs);
        }
        const D3D12_INDEX_BUFFER_VIEW ibv{
            world_ib_[slot]->GetGPUVirtualAddress(),
            static_cast<UINT>(world_ib_cpu_.size() * sizeof(u32)),
            DXGI_FORMAT_R32_UINT
        };
        cmd->IASetIndexBuffer(&ibv);

        auto draw_world_batch = [&](const WorldBatchData& wb, ID3D12PipelineState* pso) {
            if (pso == nullptr || wb.index_count == 0u || wb.is_sky) return;
            const u32 tex_srv = (wb.texture_index < world_textures_.size())
                ? (kSrvWorldTexBase + wb.texture_index)
                : kSrvWhite;
            dx12::RtGbufferDrawConstants dc{};
            dc.material_index = wb.texture_index;
            dc.draw_flags = dx12::kRtGbufFlagHasMaterial |
                ((wb.blend_mode == 1u) ? dx12::kRtGbufFlagTranslucent : 0u) |
                ((wb.blend_mode == 2u) ? (dx12::kRtGbufFlagTranslucent | dx12::kRtGbufFlagAdditive) : 0u);
            dc.alpha_override = wb.alpha;
            dc.render_color[0] = wb.render_color.x;
            dc.render_color[1] = wb.render_color.y;
            dc.render_color[2] = wb.render_color.z;
            cmd->SetPipelineState(pso);
            cmd->SetGraphicsRoot32BitConstants(1u, sizeof(dc) / 4u, &dc, 0u);
            cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(tex_srv));
            cmd->DrawIndexedInstanced(wb.index_count, 1u, wb.first_index, 0, 0u);
            ++stats.draw_calls;
            ++stats.world_batches;
            stats.triangles += wb.index_count / 3u;
        };

        ID3D12PipelineState* pso_op = has_prev_stream ? rt_ctx_.pso_gbuffer_opaque_dynamic() : rt_ctx_.pso_gbuffer_opaque_static();
        ID3D12PipelineState* pso_at = has_prev_stream ? rt_ctx_.pso_gbuffer_alphatest_dynamic() : rt_ctx_.pso_gbuffer_alphatest_static();
        for (const auto& wb : world_batches_) {
            if ((wb.view_mask & kViewMaskMain) == 0u || wb.blend_mode != 0u || wb.is_sky) continue;
            draw_world_batch(wb, wb.alpha_masked ? pso_at : pso_op);
        }
        const auto trans_order = sort_translucent_back_to_front(eye, world_batches_, kViewMaskMain);
        for (std::size_t idx : trans_order.alpha_indices) {
            draw_world_batch(world_batches_[idx], rt_ctx_.pso_gbuffer_translucent());
        }
        for (std::size_t idx : trans_order.additive_indices) {
            draw_world_batch(world_batches_[idx], rt_ctx_.pso_gbuffer_additive());
        }
    }

    // 3c. Dynamic Skinned Entities G-buffer (with real per-vertex previous-frame world positions!)
    if (dyn_ent_vertex_count_ > 0u && dyn_ent_vb_[slot]) {
        const bool has_dyn_prev = rt_ctx_.has_dyn_prev_pos_stream(slot);
        D3D12_VERTEX_BUFFER_VIEW dvb[2]{};
        dvb[0] = {
            dyn_ent_vb_[slot]->GetGPUVirtualAddress(),
            static_cast<UINT>(dyn_ent_vertex_count_ * sizeof(WorldVertexData)),
            static_cast<UINT>(sizeof(WorldVertexData))
        };
        if (has_dyn_prev) {
            dvb[1] = rt_ctx_.dyn_prev_pos_vbv(slot);
            cmd->IASetVertexBuffers(0u, 2u, dvb);
        } else {
            cmd->IASetVertexBuffers(0u, 1u, dvb);
        }
        ID3D12PipelineState* pso_dyn_op = has_dyn_prev ? rt_ctx_.pso_gbuffer_nocull_dynamic() : rt_ctx_.pso_gbuffer_opaque_static();
        ID3D12PipelineState* pso_dyn_at = has_dyn_prev ? rt_ctx_.pso_gbuffer_alphatest_nocull_dynamic() : rt_ctx_.pso_gbuffer_alphatest_static();
        for (const auto& db : dyn_ent_batches_) {
            if ((db.view_mask & kViewMaskMain) == 0u ||
                db.index_count == 0u ||
                db.first_index + db.index_count > dyn_ent_vertex_count_) continue;
            const u32 tex_srv = (db.texture_index < dyn_ent_textures_.size())
                ? (kSrvDynEntTexBase + db.texture_index)
                : kSrvHevFallback;
            dx12::RtGbufferDrawConstants dc{};
            dc.draw_flags = dx12::kRtGbufFlagDynamicEntity;
            dc.alpha_override = db.alpha;
            cmd->SetPipelineState(db.alpha_masked ? pso_dyn_at : pso_dyn_op);
            cmd->SetGraphicsRoot32BitConstants(1u, sizeof(dc) / 4u, &dc, 0u);
            cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(tex_srv));
            cmd->DrawInstanced(db.index_count, 1u, db.first_index, 0u);
            ++stats.draw_calls;
            ++stats.dyn_batches;
            stats.triangles += db.index_count / 3u;
        }
    }

    // 3d. Isolated First-Person Viewmodel G-buffer (dedicated ViewmodelDepthHw, zero world motion vectors, reactive=1.0)
    if (input.draw_viewmodel && has_viewmodel_ && vm_vb_[slot] && vm_ib_ && !vm_batches_.empty() &&
        rt_ctx_.pso_gbuffer_viewmodel()) {
        rt_ctx_.begin_viewmodel_gbuffer_pass(cmd, slot);
        cmd->SetGraphicsRootDescriptorTable(3u, get_srv_gpu_handle(kSrvWhite));
        cmd->SetGraphicsRootDescriptorTable(5u, get_sampler_gpu_handle(kSamplerWorldDiffuse));
        cmd->SetGraphicsRootDescriptorTable(6u, get_sampler_gpu_handle(kSamplerClampLinear));
        cmd->SetPipelineState(rt_ctx_.pso_gbuffer_viewmodel());

        const D3D12_VERTEX_BUFFER_VIEW vm_vbv{
            vm_vb_[slot]->GetGPUVirtualAddress(),
            static_cast<UINT>(vm_cpu_vertices_.size() * sizeof(WorldVertexData)),
            static_cast<UINT>(sizeof(WorldVertexData))
        };
        const D3D12_INDEX_BUFFER_VIEW vm_ibv{
            vm_ib_->GetGPUVirtualAddress(),
            static_cast<UINT>(vm_index_count_ * sizeof(u32)),
            DXGI_FORMAT_R32_UINT
        };
        cmd->IASetVertexBuffers(0u, 1u, &vm_vbv);
        cmd->IASetIndexBuffer(&vm_ibv);

        for (const auto& vb : vm_batches_) {
            if (vb.index_count == 0u) continue;
            const u32 tex_srv = (vb.texture_index < vm_textures_.size())
                ? (kSrvVmTexBase + vb.texture_index)
                : kSrvWhite;
            dx12::RtGbufferDrawConstants vdc{};
            vdc.draw_flags = dx12::kRtGbufFlagViewmodel;
            vdc.reactive_override = 1.0f;
            cmd->SetGraphicsRoot32BitConstants(1u, sizeof(vdc) / 4u, &vdc, 0u);
            cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(tex_srv));
            cmd->DrawIndexedInstanced(vb.index_count, 1u, vb.first_index, 0, 0u);
            ++stats.draw_calls;
            stats.triangles += vb.index_count / 3u;
        }
    }

    rt_ctx_.end_gbuffer_pass(cmd);

    // 4. Inline DXR 1.1 RayQuery Lighting + Built-in SVGF (mutually exclusive with DLSS-RR / FSR-RR) + Linear HDR Composite
    dx12::RtPassDispatchParams dp{};
    dp.frame_idx = slot;
    dp.frame_counter = total_frame_counter_;
    dp.config = rt_config_;
    dp.active_denoiser = sel.effective_denoiser;
    dp.reset_history = reset_hist;
    // Use the exact jittered VP that rasterized depth_hw_ so RT primary ray origins lock 1:1
    // to the G-buffer surface with zero sub-pixel wobble.
    const math::Mat4 inv_cur_vp_unjit = invert_mat4(cur_vp);
    dp.view_proj = cur_vp_jit;
    dp.inv_view_proj = invert_mat4(cur_vp_jit);
    dp.prev_view_proj = prev_vp_use;
    dp.camera_pos = eye;
    dp.camera_fwd = cur_fwd;
    dp.camera_right = cur_right;
    dp.camera_up = cur_up;
    dp.camera_near = kNear;
    dp.camera_far = kFar;
    dp.camera_fov_y_rad = fov_y_rad;
    dp.camera_aspect = aspect;
    dp.time_seconds = input.time_seconds;
    dp.jitter_pixels = jitter_px;
    dp.mip_lod_bias = compute_upscaler_mip_bias(render_ext.width, extent_.width);

    const bool expect_ai_denoiser =
        sel.svgf_bypassed_for_ai_denoiser && (rt_config_.debug_view == RayTracingDebugView::Off);
    const bool expect_dlss5 =
        info_.rt_caps.dlss_nr_available &&
        (neural_config_.enabled || sel.effective_upscaler == UpscalerBackend::DlssNeuralRender) &&
        (rt_config_.debug_view == RayTracingDebugView::Off);
    const bool expect_upscaler =
        ((sel.effective_upscaler != UpscalerBackend::Off) || expect_dlss5) &&
        (rt_config_.debug_view == RayTracingDebugView::Off);

    const bool lighting_ran = rt_ctx_.record_rt_passes_pre_upscale(
        command_list4_.Get(), dp, expect_ai_denoiser, expect_upscaler
    );

    // 5. Optional Vendor AI Denoiser / Upscaler / Frame Gen pass (Streamline or FidelityFX SDK 2.4 when DLLs present)
    if (expect_ai_denoiser || expect_upscaler || sel.effective_frame_gen != FrameGenMode::Off) {
        upscalers::AdapterFrameInputs ai_in{};
        ai_in.native_cmd_list = cmd;
        ai_in.frame_index = total_frame_counter_;
        ai_in.render_extent = render_ext;
        ai_in.display_extent = extent_;
        ai_in.jitter_pixels = jitter_px;
        ai_in.pre_exposure = dp.config.pre_exposure;
        ai_in.camera_near = kNear;
        ai_in.camera_far = kFar;
        ai_in.camera_fov_y_radians = fov_y_rad;
        ai_in.camera_aspect = aspect;
        ai_in.camera_pos = eye;
        ai_in.camera_fwd = cur_fwd;
        ai_in.camera_up = cur_up;
        ai_in.camera_right = cur_right;
        ai_in.view = view;
        ai_in.proj = proj_unjittered;
        ai_in.inv_proj = invert_mat4(proj_unjittered);
        // Streamline matrices must stay strictly unjittered!
        ai_in.clip_to_prev_clip = reset_hist ? make_identity_mat4() : math::multiply(prev_vp_use, inv_cur_vp_unjit);
        ai_in.prev_clip_to_clip = reset_hist ? make_identity_mat4() : invert_mat4(ai_in.clip_to_prev_clip);
        ai_in.reset_history = reset_hist;
        ai_in.depth_hw = rt_ctx_.depth_hw();
        ai_in.linear_depth = rt_ctx_.linear_depth();
        ai_in.motion_vectors = rt_ctx_.motion_vectors();
        ai_in.world_normal_roughness = rt_ctx_.world_normal_roughness();
        ai_in.diffuse_albedo = rt_ctx_.diffuse_albedo();
        ai_in.specular_albedo = rt_ctx_.specular_albedo();
        ai_in.specular_hit_distance = rt_ctx_.specular_hit_distance();
        ai_in.reactive_mask = rt_ctx_.reactive_mask();
        ai_in.transparency_mask = rt_ctx_.transparency_mask();
        ai_in.color_input = rt_ctx_.scene_color_hdr();
        ai_in.color_output = rt_ctx_.upscaled_color_hdr();
        ai_in.hudless_color = rt_ctx_.hudless_color();

        RayTracingConfig eval_cfg = rt_config_;
        if (rt_config_.debug_view != RayTracingDebugView::Off) {
            eval_cfg.denoiser = RtDenoiserBackend::Svgf;
            eval_cfg.upscaler = UpscalerBackend::Off;
        }
        const auto eval_res = upscalers_.evaluate(eval_cfg, info_.rt_caps, ai_in);
        dlss_nr_last_frame_active_ = eval_res.dlss_nr_executed;
        if (eval_res.ai_denoiser_executed || eval_res.upscaler_executed || eval_res.dlss_nr_executed) {
            rt_ctx_.record_rt_post_upscaler_tonemap(command_list4_.Get(), dp);
        } else if ((expect_ai_denoiser || expect_upscaler) && lighting_ran) {
            rt_ctx_.record_rt_svgf_fallback(command_list4_.Get(), dp);
        }
    }

    rt_ctx_.record_rt_history_snapshot(command_list4_.Get());

    // 6. Blit display-resolution HudlessColor to backbuffer & restore state for crisp Pass 4 (Hud2D)
    rt_ctx_.copy_hudless_to_backbuffer(
        cmd,
        back_buffer,
        D3D12_RESOURCE_STATE_PRESENT,
        D3D12_RESOURCE_STATE_RENDER_TARGET
    );
    // Tag finalized current-frame HudlessColor (now in NON_PIXEL_SHADER_RESOURCE) for DLSS-G Present()
    if (sel.effective_frame_gen == FrameGenMode::DlssG && rt_config_.debug_view == RayTracingDebugView::Off) {
        upscalers_.tag_hudless_for_present(cmd, rt_ctx_.hudless_color(), extent_, total_frame_counter_);
    }

    const D3D12_CPU_DESCRIPTOR_HANDLE bb_rtv = get_rtv_handle(slot);
    const D3D12_VIEWPORT disp_vp{
        0.0f, 0.0f,
        static_cast<f32>(std::max<u32>(extent_.width, 1u)),
        static_cast<f32>(std::max<u32>(extent_.height, 1u)),
        0.0f, 1.0f
    };
    const D3D12_RECT disp_sc{0, 0, static_cast<LONG>(extent_.width), static_cast<LONG>(extent_.height)};
    cmd->SetDescriptorHeaps(2u, main_heaps);
    cmd->RSSetViewports(1u, &disp_vp);
    cmd->RSSetScissorRects(1u, &disp_sc);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->OMSetRenderTargets(1u, &bb_rtv, FALSE, nullptr);

    prev_vp_ = cur_vp;
    prev_vp_rot_unjittered_ = cur_vp_rot;
    has_prev_vp_ = true;
    temporal_reset_pending_ = false;
    ++total_frame_counter_;
    return true;
}

bool Dx12Device::render_demo_frame(const FrameInput& input) {
    if (device_removed_) {
        last_frame_stats_ = {};
        return false;
    }
    if (!swapchain_ || !command_list_ || !command_queue_ || !swapchain_valid_ || !depth_valid_) {
        last_frame_stats_ = {};
        return true;
    }

    const u32 slot = frame_index_;
    wait_for_fence_value(fence_values_[slot]);

    // Capture the exact Streamline frame index for this frame so Reflex/PCL markers
    // (SimStart..PresentEnd), slSetConstants, and slSetTagForFrame match 1:1.
    const u32 sl_frame_idx = total_frame_counter_;
    upscalers_.begin_frame_low_latency(rt_config_, info_.rt_caps, sl_frame_idx);
    upscalers_.set_reflex_marker(0u /* eSimulationStart */, sl_frame_idx);
    upscalers_.set_reflex_marker(1u /* eSimulationEnd */, sl_frame_idx);

    // Flush dirty CPU staging arrays into the current frame slot's upload buffers.
    flush_frame_buffers(slot);

    if (FAILED(command_allocators_[slot]->Reset())) {
        return false;
    }
    if (FAILED(command_list_->Reset(command_allocators_[slot].Get(), nullptr))) {
        return false;
    }

    ID3D12GraphicsCommandList* cmd = command_list_.Get();
    ID3D12Resource* back_buffer = back_buffers_[slot].Get();
    if (back_buffer == nullptr) {
        cmd->Close();
        return false;
    }

    constexpr bool use_dlss5 = kUseDlss5;
    dlss_nr_last_frame_active_ = false;

    const D3D12_CPU_DESCRIPTOR_HANDLE bb_rtv = get_rtv_handle(slot);
    const D3D12_CPU_DESCRIPTOR_HANDLE scene_rtv = use_dlss5 ? get_rtv_handle(kRtvSceneColor) : bb_rtv;
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = get_dsv_handle(kDsvWorld);
    const f32 disp_w = static_cast<f32>(std::max<u32>(extent_.width, 1u));
    const f32 disp_h = static_cast<f32>(std::max<u32>(extent_.height, 1u));
    const f32 aspect = disp_w / disp_h;
    const f32 clear_color[4] = {
        has_world_ ? 0.14f : 0.05f,
        has_world_ ? 0.19f : 0.06f,
        has_world_ ? 0.27f : 0.08f,
        1.0f
    };

    D3D12_VIEWPORT viewport{};
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = disp_w;
    viewport.Height = disp_h;
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    D3D12_RECT scissor{0, 0, static_cast<LONG>(extent_.width), static_cast<LONG>(extent_.height)};
    ID3D12DescriptorHeap* heaps[2] = {srv_heap_.Get(), sampler_heap_.Get()};

    FrameStats stats{};
    math::Mat4 cur_proj = make_identity_mat4();
    math::Mat4 cur_vp = make_identity_mat4();

    // Active Hardware Ray Tracing path (r_rt_mode 1/2 on DXR Tier 1.1 GPUs).
    // When r_rt_mode == 0 (default), skips completely and runs untouched classic raster with zero RT VRAM.
    const bool rt_frame_rendered =
        (rt_config_.mode != RayTracingMode::Off &&
         info_.rt_caps.inline_ray_query_supported &&
         has_world_ &&
         record_rt_scene_frame(cmd, back_buffer, slot, input, stats));

    auto record_dx12_3d_scene = [&](
        const FrameInput& pass_input,
        f32 pass_aspect,
        u32 fx_slot_index,
        u8 active_view_mask,
        bool save_main_matrices
    ) {
        if (!has_world_ || !pso_world_opaque_) {
            return;
        }
        const f32 hfov_43_rad = std::clamp(pass_input.fov_degrees, 50.0f, 130.0f) * math::kPi / 180.0f;
        const f32 fov_y_rad = 2.0f * std::atan(std::tan(hfov_43_rad * 0.5f) * 0.75f);
        const math::Mat4 proj = perspective_dx12(fov_y_rad, pass_aspect, 4.0f, 16384.0f);
        const f32 pitch = std::clamp(pass_input.camera_pitch, -1.52f, 1.52f);
        const Vec3 forward{
            std::cos(pitch) * std::sin(pass_input.camera_yaw),
            std::sin(pitch),
            -std::cos(pitch) * std::cos(pass_input.camera_yaw)
        };
        const Vec3 eye = pass_input.camera_position;
        const Vec3 target{eye.x + forward.x, eye.y + forward.y, eye.z + forward.z};
        const Vec3 rolled_up = compute_camera_up_with_roll(
            forward, pass_input.camera_roll, pass_input.underwater_warp, pass_input.time_seconds
        );
        const math::Mat4 view = math::look_at(eye, target, rolled_up);
        const math::Mat4 vp = math::multiply(proj, view);
        const Vec3 pass_fwd = math::normalize(forward);
        const Vec3 pass_right = math::normalize(math::cross(pass_fwd, rolled_up));
        const Vec3 pass_up = math::normalize(math::cross(pass_right, pass_fwd));
        if (save_main_matrices) {
            cur_proj = proj;
            cur_vp = vp;
        }

        const std::size_t fx_byte_offset = static_cast<std::size_t>(fx_slot_index) * sizeof(SceneFxUniforms);
        if (scene_fx_cb_mapped_[slot] != nullptr) {
            const SceneFxUniforms world_fx = build_scene_fx_uniforms(pass_input, false);
            std::memcpy(static_cast<u8*>(scene_fx_cb_mapped_[slot]) + fx_byte_offset, &world_fx, sizeof(SceneFxUniforms));
        }
        const D3D12_GPU_VIRTUAL_ADDRESS world_fx_va =
            scene_fx_cb_[slot] ? (scene_fx_cb_[slot]->GetGPUVirtualAddress() + fx_byte_offset) : 0u;

        const bool draw_skybox = has_skybox_ && pass_input.enable_skybox && pso_skybox_;

        const D3D12_VERTEX_BUFFER_VIEW world_vbv{
            world_vb_[slot]->GetGPUVirtualAddress(),
            static_cast<UINT>(world_vb_cpu_.size() * sizeof(WorldVertexData)),
            static_cast<UINT>(sizeof(WorldVertexData))
        };
        const D3D12_INDEX_BUFFER_VIEW world_ibv{
            world_ib_[slot]->GetGPUVirtualAddress(),
            static_cast<UINT>(world_ib_cpu_.size() * sizeof(u32)),
            DXGI_FORMAT_R32_UINT
        };

        BspRootConstants pc{};
        std::memcpy(pc.view_proj, vp.m.data(), sizeof(pc.view_proj));
        pc.params[0] = pass_input.overbright_scale;
        pc.params[1] = pass_input.fullbright_mode ? 1.0f : 0.0f;
        pc.params[2] = pass_input.time_seconds;
        pc.params[3] = pass_input.flashlight_on ? 1.0f : 0.0f;
        std::memcpy(pc.lightstyles, pass_input.lightstyles.data(), sizeof(pc.lightstyles));

        const u32 lm_srv = has_world_lightmap_ ? kSrvWorldLightmap : kSrvWhite;

        cmd->SetGraphicsRootSignature(world_root_sig_.Get());
        if (world_fx_va != 0u) cmd->SetGraphicsRootConstantBufferView(5u, world_fx_va);
        cmd->IASetVertexBuffers(0u, 1u, &world_vbv);
        cmd->IASetIndexBuffer(&world_ibv);
        cmd->SetGraphicsRoot32BitConstants(0u, 32u, &pc, 0u);
        cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(lm_srv));
        cmd->SetGraphicsRootDescriptorTable(3u, get_sampler_gpu_handle(kSamplerWorldDiffuse));
        cmd->SetGraphicsRootDescriptorTable(4u, get_sampler_gpu_handle(kSamplerLightmap));

        const f32 base_trans_y = (pass_input.fullbright_mode ? 1.0f : 0.0f) + (pass_input.flashlight_on ? 2.0f : 0.0f);
        auto configure_dx12_trans_pc = [&](BspRootConstants& dst_pc, const WorldBatchData& b, bool is_additive) {
            const bool is_trans_col = (b.render_mode == 1u);
            const bool has_rc = is_trans_col ||
                (std::abs(b.render_color.x - 1.0f) > 0.005f) ||
                (std::abs(b.render_color.y - 1.0f) > 0.005f) ||
                (std::abs(b.render_color.z - 1.0f) > 0.005f);
            dst_pc.params[1] = base_trans_y +
                (is_trans_col ? 8.0f : 0.0f) +
                (has_rc ? 16.0f : 0.0f) +
                (is_additive ? 32.0f : 0.0f);
            dst_pc.params[3] = evaluate_goldsrc_renderfx_alpha(
                b.render_fx, b.alpha, pass_input.time_seconds, b.center_yup, eye
            );
            if (has_rc) {
                dst_pc.lightstyles[9]  = std::clamp(b.render_color.x, 0.0f, 1.0f);
                dst_pc.lightstyles[10] = std::clamp(b.render_color.y, 0.0f, 1.0f);
                dst_pc.lightstyles[11] = std::clamp(b.render_color.z, 0.0f, 1.0f);
            } else {
                dst_pc.lightstyles[9]  = pass_input.lightstyles[9];
                dst_pc.lightstyles[10] = pass_input.lightstyles[10];
                dst_pc.lightstyles[11] = pass_input.lightstyles[11];
            }
        };

        auto draw_dx12_world = [&](bool want_masked, ID3D12PipelineState* pso) {
            if (!pso) return;
            bool bound = false;
            for (const auto& batch : world_batches_) {
                if ((batch.view_mask & active_view_mask) == 0u) continue;
                if (batch.blend_mode != 0u || batch.alpha_masked != want_masked) continue;
                if (draw_skybox && batch.is_sky) continue;
                if (batch.texture_index >= world_textures_.size() ||
                    batch.index_count == 0u ||
                    batch.first_index > world_ib_cpu_.size() ||
                    batch.index_count > world_ib_cpu_.size() - batch.first_index) {
                    continue;
                }
                if (!bound) {
                    cmd->SetPipelineState(pso);
                    bound = true;
                }
                cmd->SetGraphicsRootDescriptorTable(
                    1u, get_srv_gpu_handle(kSrvWorldTexBase + batch.texture_index)
                );
                cmd->DrawIndexedInstanced(batch.index_count, 1u, batch.first_index, 0, 0u);
                ++stats.draw_calls;
                ++stats.world_batches;
                stats.triangles += batch.index_count / 3u;
            }
        };
        draw_dx12_world(false, pso_world_opaque_.Get());
        draw_dx12_world(true, pso_world_alphatest_ ? pso_world_alphatest_.Get() : pso_world_opaque_.Get());

        const bool has_dyn_ents = (dyn_ent_vertex_count_ > 0u && dyn_ent_vb_[slot]);
        if (has_dyn_ents) {
            const D3D12_VERTEX_BUFFER_VIEW dyn_vbv{
                dyn_ent_vb_[slot]->GetGPUVirtualAddress(),
                static_cast<UINT>(dyn_ent_vertex_count_ * sizeof(WorldVertexData)),
                static_cast<UINT>(sizeof(WorldVertexData))
            };
            cmd->IASetVertexBuffers(0u, 1u, &dyn_vbv);
            cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(kSrvWhite));

            if (!dyn_ent_batches_.empty()) {
                ID3D12PipelineState* bound_pso = nullptr;
                for (const auto& db : dyn_ent_batches_) {
                    if ((db.view_mask & active_view_mask) == 0u) continue;
                    if (db.blend_mode != 0u) continue;
                    if (db.index_count == 0u ||
                        db.first_index > dyn_ent_vertex_count_ ||
                        db.index_count > dyn_ent_vertex_count_ - db.first_index) {
                        continue;
                    }
                    u32 srv_idx = kSrvHevFallback;
                    if (db.texture_index == 0xFFFFFFFFu) {
                        srv_idx = kSrvHevFallback;
                    } else if (db.texture_index < dyn_ent_textures_.size()) {
                        srv_idx = kSrvDynEntTexBase + db.texture_index;
                    } else {
                        continue;
                    }
                    ID3D12PipelineState* target_pso =
                        (db.alpha_masked && pso_world_alphatest_nocull_)
                            ? pso_world_alphatest_nocull_.Get()
                            : pso_world_nocull_.Get();
                    if (target_pso != bound_pso) {
                        cmd->SetPipelineState(target_pso);
                        bound_pso = target_pso;
                    }
                    cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(srv_idx));
                    cmd->DrawInstanced(db.index_count, 1u, db.first_index, 0u);
                    ++stats.draw_calls;
                    ++stats.dyn_batches;
                    stats.triangles += db.index_count / 3u;
                }
            } else {
                cmd->SetPipelineState(pso_world_nocull_.Get());
                cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(kSrvHevFallback));
                cmd->DrawInstanced(dyn_ent_vertex_count_, 1u, 0u, 0u);
                ++stats.draw_calls;
                ++stats.dyn_batches;
                stats.triangles += dyn_ent_vertex_count_ / 3u;
            }
        }

        if (draw_skybox && skybox_vb_) {
            math::Mat4 view_rot = view;
            view_rot.at(3, 0) = 0.0f;
            view_rot.at(3, 1) = 0.0f;
            view_rot.at(3, 2) = 0.0f;
            const math::Mat4 sky_vp = math::multiply(proj, view_rot);

            SkyboxRootConstants spc{};
            std::memcpy(spc.view_proj_rot, sky_vp.m.data(), sizeof(spc.view_proj_rot));

            const D3D12_VERTEX_BUFFER_VIEW sky_vbv{
                skybox_vb_->GetGPUVirtualAddress(),
                static_cast<UINT>(36u * sizeof(SkyboxVertex)),
                static_cast<UINT>(sizeof(SkyboxVertex))
            };

            cmd->SetGraphicsRootSignature(skybox_root_sig_.Get());
            cmd->SetPipelineState(pso_skybox_.Get());
            cmd->IASetVertexBuffers(0u, 1u, &sky_vbv);
            cmd->SetGraphicsRoot32BitConstants(0u, 16u, &spc, 0u);
            cmd->SetGraphicsRootDescriptorTable(2u, get_sampler_gpu_handle(kSamplerClampLinear));

            for (u32 face = 0u; face < 6u; ++face) {
                cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(kSrvSkyboxBase + face));
                cmd->DrawInstanced(6u, 1u, face * 6u, 0u);
                ++stats.draw_calls;
                stats.triangles += 2u;
            }
        }

        {
            const auto trans_order = sort_translucent_back_to_front(eye, world_batches_, active_view_mask);
            if (!trans_order.alpha_indices.empty() || !trans_order.additive_indices.empty()) {
                BspRootConstants trans_pc = pc;

                cmd->SetGraphicsRootSignature(world_root_sig_.Get());
                if (world_fx_va != 0u) cmd->SetGraphicsRootConstantBufferView(5u, world_fx_va);
                cmd->IASetVertexBuffers(0u, 1u, &world_vbv);
                cmd->IASetIndexBuffer(&world_ibv);
                cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(lm_srv));
                cmd->SetGraphicsRootDescriptorTable(3u, get_sampler_gpu_handle(kSamplerWorldDiffuse));
                cmd->SetGraphicsRootDescriptorTable(4u, get_sampler_gpu_handle(kSamplerLightmap));

                if (!trans_order.alpha_indices.empty()) {
                    cmd->SetPipelineState(pso_world_alpha_.Get());
                    for (const std::size_t bi : trans_order.alpha_indices) {
                        const auto& batch = world_batches_[bi];
                        if (batch.texture_index >= world_textures_.size() ||
                            batch.index_count == 0u ||
                            batch.first_index > world_ib_cpu_.size() ||
                            batch.index_count > world_ib_cpu_.size() - batch.first_index) {
                            continue;
                        }
                        configure_dx12_trans_pc(trans_pc, batch, false);
                        cmd->SetGraphicsRoot32BitConstants(0u, 32u, &trans_pc, 0u);
                        cmd->SetGraphicsRootDescriptorTable(
                            1u, get_srv_gpu_handle(kSrvWorldTexBase + batch.texture_index)
                        );
                        cmd->DrawIndexedInstanced(batch.index_count, 1u, batch.first_index, 0, 0u);
                        ++stats.draw_calls;
                        ++stats.world_batches;
                        stats.triangles += batch.index_count / 3u;
                    }
                }

                if (!trans_order.additive_indices.empty()) {
                    cmd->SetPipelineState(pso_world_additive_.Get());
                    for (const std::size_t bi : trans_order.additive_indices) {
                        const auto& batch = world_batches_[bi];
                        if (batch.texture_index >= world_textures_.size() ||
                            batch.index_count == 0u ||
                            batch.first_index > world_ib_cpu_.size() ||
                            batch.index_count > world_ib_cpu_.size() - batch.first_index) {
                            continue;
                        }
                        configure_dx12_trans_pc(trans_pc, batch, true);
                        cmd->SetGraphicsRoot32BitConstants(0u, 32u, &trans_pc, 0u);
                        cmd->SetGraphicsRootDescriptorTable(
                            1u, get_srv_gpu_handle(kSrvWorldTexBase + batch.texture_index)
                        );
                        cmd->DrawIndexedInstanced(batch.index_count, 1u, batch.first_index, 0, 0u);
                        ++stats.draw_calls;
                        ++stats.world_batches;
                        stats.triangles += batch.index_count / 3u;
                    }
                }
            }

            if (has_dyn_ents && !dyn_ent_batches_.empty()) {
                const auto dyn_trans = sort_translucent_back_to_front(eye, dyn_ent_batches_, active_view_mask);
                if (!dyn_trans.alpha_indices.empty() || !dyn_trans.additive_indices.empty()) {
                    const D3D12_VERTEX_BUFFER_VIEW dyn_vbv{
                        dyn_ent_vb_[slot]->GetGPUVirtualAddress(),
                        static_cast<UINT>(dyn_ent_vertex_count_ * sizeof(WorldVertexData)),
                        static_cast<UINT>(sizeof(WorldVertexData))
                    };
                    BspRootConstants dyn_pc = pc;
                    cmd->SetGraphicsRootSignature(world_root_sig_.Get());
                    if (world_fx_va != 0u) cmd->SetGraphicsRootConstantBufferView(5u, world_fx_va);
                    cmd->IASetVertexBuffers(0u, 1u, &dyn_vbv);
                    cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(kSrvWhite));
                    cmd->SetGraphicsRootDescriptorTable(3u, get_sampler_gpu_handle(kSamplerWorldDiffuse));
                    cmd->SetGraphicsRootDescriptorTable(4u, get_sampler_gpu_handle(kSamplerLightmap));

                    auto draw_dx12_dyn_blended = [&](const std::vector<std::size_t>& order, ID3D12PipelineState* pso, bool is_add) {
                        if (order.empty() || !pso) return;
                        cmd->SetPipelineState(pso);
                        for (const std::size_t bi : order) {
                            const auto& db = dyn_ent_batches_[bi];
                            if (db.index_count == 0u ||
                                db.first_index > dyn_ent_vertex_count_ ||
                                db.index_count > dyn_ent_vertex_count_ - db.first_index) {
                                continue;
                            }
                            u32 srv_idx = kSrvHevFallback;
                            if (db.texture_index == 0xFFFFFFFFu) {
                                srv_idx = kSrvHevFallback;
                            } else if (db.texture_index < dyn_ent_textures_.size()) {
                                srv_idx = kSrvDynEntTexBase + db.texture_index;
                            } else {
                                continue;
                            }
                            configure_dx12_trans_pc(dyn_pc, db, is_add);
                            cmd->SetGraphicsRoot32BitConstants(0u, 32u, &dyn_pc, 0u);
                            cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(srv_idx));
                            cmd->DrawInstanced(db.index_count, 1u, db.first_index, 0u);
                            ++stats.draw_calls;
                            ++stats.dyn_batches;
                            stats.triangles += db.index_count / 3u;
                        }
                    };
                    draw_dx12_dyn_blended(dyn_trans.alpha_indices, pso_world_alpha_.Get(), false);
                    draw_dx12_dyn_blended(dyn_trans.additive_indices, pso_world_additive_.Get(), true);
                }
            }
        }

        // Pass 2.75: Oriented Bullet Impact Decals
        if (decal_vertex_count_ > 0u && decal_vb_[slot]) {
            const D3D12_VERTEX_BUFFER_VIEW decal_vbv{
                decal_vb_[slot]->GetGPUVirtualAddress(),
                static_cast<UINT>(decal_vertex_count_ * sizeof(WorldVertexData)),
                static_cast<UINT>(sizeof(WorldVertexData))
            };
            BspRootConstants decal_pc = pc;
            decal_pc.params[0] = 1.0f;
            decal_pc.params[1] = (pass_input.fullbright_mode ? 1.0f : 0.0f) + (pass_input.flashlight_on ? 2.0f : 0.0f);
            decal_pc.params[3] = 1.0f;

            cmd->SetGraphicsRootSignature(world_root_sig_.Get());
            if (world_fx_va != 0u) cmd->SetGraphicsRootConstantBufferView(5u, world_fx_va);
            cmd->SetPipelineState(pso_decal_ ? pso_decal_.Get() : pso_world_alpha_.Get());
            cmd->IASetVertexBuffers(0u, 1u, &decal_vbv);
            cmd->SetGraphicsRoot32BitConstants(0u, 32u, &decal_pc, 0u);
            cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(kSrvDecal));
            cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(kSrvWhite));
            cmd->SetGraphicsRootDescriptorTable(3u, get_sampler_gpu_handle(kSamplerClampLinear));
            cmd->SetGraphicsRootDescriptorTable(4u, get_sampler_gpu_handle(kSamplerClampLinear));
            cmd->DrawInstanced(decal_vertex_count_, 1u, 0u, 0u);
            ++stats.draw_calls;
            stats.triangles += decal_vertex_count_ / 3u;
        }

        // Pass 3: Camera-Facing Billboard Sprites + Dynamic Sparks
        const bool has_static_sprites = !sprite_batches_.empty() && sprite_vb_ && sprite_vertex_count_ > 0u;
        const bool has_dyn_sprites = dyn_sprite_vertex_count_ > 0u && dyn_sprite_vb_[slot];
        if (has_static_sprites || has_dyn_sprites) {
            SpriteRootConstants spc{};
            std::memcpy(spc.view_proj, vp.m.data(), sizeof(spc.view_proj));
            spc.cam_right[0] = pass_right.x;
            spc.cam_right[1] = pass_right.y;
            spc.cam_right[2] = pass_right.z;
            spc.cam_up[0] = pass_up.x;
            spc.cam_up[1] = pass_up.y;
            spc.cam_up[2] = pass_up.z;

            cmd->SetGraphicsRootSignature(sprite_root_sig_.Get());
            cmd->SetGraphicsRoot32BitConstants(0u, 24u, &spc, 0u);
            cmd->SetGraphicsRootDescriptorTable(2u, get_sampler_gpu_handle(kSamplerClampLinear));

            if (has_static_sprites) {
                const D3D12_VERTEX_BUFFER_VIEW sprite_vbv{
                    sprite_vb_->GetGPUVirtualAddress(),
                    static_cast<UINT>(sprite_vertex_count_ * sizeof(SpriteVertexData)),
                    static_cast<UINT>(sizeof(SpriteVertexData))
                };
                cmd->IASetVertexBuffers(0u, 1u, &sprite_vbv);
                for (const auto& sb : sprite_batches_) {
                    if (sb.texture_index >= sprite_textures_.size()) {
                        continue;
                    }
                    cmd->SetPipelineState(
                        sb.additive ? pso_sprite_additive_.Get() : pso_sprite_alpha_.Get()
                    );
                    cmd->SetGraphicsRootDescriptorTable(
                        1u, get_srv_gpu_handle(kSrvSpriteTexBase + sb.texture_index)
                    );
                    cmd->DrawInstanced(sb.vertex_count, 1u, sb.first_vertex, 0u);
                    ++stats.draw_calls;
                    stats.triangles += sb.vertex_count / 3u;
                }
            }

            if (has_dyn_sprites) {
                const D3D12_VERTEX_BUFFER_VIEW dyn_sprite_vbv{
                    dyn_sprite_vb_[slot]->GetGPUVirtualAddress(),
                    static_cast<UINT>(dyn_sprite_vertex_count_ * sizeof(SpriteVertexData)),
                    static_cast<UINT>(sizeof(SpriteVertexData))
                };
                cmd->SetPipelineState(pso_sprite_additive_.Get());
                cmd->IASetVertexBuffers(0u, 1u, &dyn_sprite_vbv);
                cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(kSrvDynSpriteGlow));
                cmd->DrawInstanced(dyn_sprite_vertex_count_, 1u, 0u, 0u);
                ++stats.draw_calls;
                stats.triangles += dyn_sprite_vertex_count_ / 3u;
            }
        }
    };

    if (!rt_frame_rendered) {
    if (!use_dlss5) {
        const D3D12_RESOURCE_BARRIER to_rt = make_transition_barrier(
            back_buffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET
        );
        cmd->ResourceBarrier(1u, &to_rt);
    }

    cmd->ClearRenderTargetView(scene_rtv, clear_color, 0u, nullptr);
    cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0u, 0u, nullptr);
    cmd->OMSetRenderTargets(1u, &scene_rtv, FALSE, &dsv);
    cmd->RSSetViewports(1u, &viewport);
    cmd->RSSetScissorRects(1u, &scissor);
    cmd->SetDescriptorHeaps(2u, heaps);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    // Main 3D Gameplay Viewport (kViewMaskMain)
    record_dx12_3d_scene(input, aspect, 0u, kViewMaskMain, true);

    // Pass 3.5: First-Person 3D Weapon Viewmodel (Dedicated Depth Buffer to Preserve World Depth)
    bool drew_viewmodel = false;
    if (has_world_ && input.draw_viewmodel && has_viewmodel_ && !vm_batches_.empty() && vm_vb_[slot] && vm_ib_) {
        drew_viewmodel = true;
        const D3D12_CPU_DESCRIPTOR_HANDLE vm_dsv =
            vm_depth_buffer_ ? get_dsv_handle(kDsvViewmodel) : dsv;
        cmd->OMSetRenderTargets(1u, &scene_rtv, FALSE, &vm_dsv);
        cmd->ClearDepthStencilView(vm_dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0u, 0u, nullptr);

        if (scene_fx_cb_mapped_[slot] != nullptr) {
            const SceneFxUniforms vm_fx = build_scene_fx_uniforms(input, true);
            std::memcpy(static_cast<u8*>(scene_fx_cb_mapped_[slot]) + sizeof(SceneFxUniforms), &vm_fx, sizeof(SceneFxUniforms));
        }
        const f32 clamped_fov = std::clamp(input.viewmodel_fov_degrees, 30.0f, 120.0f);
        const f32 vm_fov_y = clamped_fov * math::kPi / 180.0f;
        math::Mat4 vm_proj = perspective_dx12(vm_fov_y, aspect, 0.5f, 512.0f);
        if (input.viewmodel_mirror_x) {
            vm_proj.at(0, 0) = -vm_proj.at(0, 0);
        }
        const f32 sc = std::clamp(input.viewmodel_scale, 0.05f, 5.0f);
        math::Mat4 vm_scale_m{};
        vm_scale_m.at(0, 0) = sc;
        vm_scale_m.at(1, 1) = sc;
        vm_scale_m.at(2, 2) = sc;
        const math::Mat4 vm_rot = math::multiply(
            math::rotate_z(input.viewmodel_euler_radians.z),
            math::multiply(
                math::rotate_y(input.viewmodel_euler_radians.y),
                math::rotate_x(input.viewmodel_euler_radians.x + input.viewmodel_pitch_kick)
            )
        );
        const math::Mat4 vm_model = math::multiply(
            math::translate(input.viewmodel_offset),
            math::multiply(vm_rot, vm_scale_m)
        );
        const math::Mat4 vm_mvp = math::multiply(vm_proj, vm_model);

        BspRootConstants vmpc{};
        std::memcpy(vmpc.view_proj, vm_mvp.m.data(), sizeof(vmpc.view_proj));
        vmpc.params[0] = 1.0f;
        vmpc.params[1] = 0.0f;
        vmpc.params[2] = input.time_seconds;
        const f32 opaque_vm_w = input.muzzle_flash ? -1.0f : 0.0f;
        vmpc.params[3] = opaque_vm_w;
        std::memcpy(vmpc.lightstyles, input.lightstyles.data(), sizeof(vmpc.lightstyles));

        const D3D12_VERTEX_BUFFER_VIEW vm_vbv{
            vm_vb_[slot]->GetGPUVirtualAddress(),
            static_cast<UINT>(vm_cpu_vertices_.size() * sizeof(WorldVertexData)),
            static_cast<UINT>(sizeof(WorldVertexData))
        };
        const D3D12_INDEX_BUFFER_VIEW vm_ibv{
            vm_ib_->GetGPUVirtualAddress(),
            static_cast<UINT>(vm_index_count_ * sizeof(u32)),
            DXGI_FORMAT_R32_UINT
        };

        cmd->SetGraphicsRootSignature(world_root_sig_.Get());
        if (scene_fx_cb_[slot]) {
            cmd->SetGraphicsRootConstantBufferView(
                5u, scene_fx_cb_[slot]->GetGPUVirtualAddress() + sizeof(SceneFxUniforms)
            );
        }
        cmd->IASetVertexBuffers(0u, 1u, &vm_vbv);
        cmd->IASetIndexBuffer(&vm_ibv);
        cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(kSrvWhite));
        cmd->SetGraphicsRootDescriptorTable(3u, get_sampler_gpu_handle(kSamplerWorldDiffuse));
        cmd->SetGraphicsRootDescriptorTable(4u, get_sampler_gpu_handle(kSamplerClampLinear));

        ID3D12PipelineState* bound_vm_pso = nullptr;
        f32 last_vm_w = 0.0f;
        bool vm_pc_pushed = false;
        for (const auto& vb : vm_batches_) {
            if (vb.texture_index >= vm_textures_.size() ||
                vb.index_count == 0u ||
                vb.first_index > vm_index_count_ ||
                vb.index_count > vm_index_count_ - vb.first_index) {
                continue;
            }
            ID3D12PipelineState* target_pso =
                (vb.alpha_masked && pso_world_alphatest_nocull_)
                    ? pso_world_alphatest_nocull_.Get()
                    : pso_world_nocull_.Get();
            f32 target_w = opaque_vm_w;
            if (vb.blend_mode == 1u) {
                target_pso = pso_world_alpha_.Get();
                target_w = vb.alpha;
            } else if (vb.blend_mode == 2u) {
                target_pso = pso_world_additive_.Get();
                target_w = vb.alpha;
            }
            if (target_pso != bound_vm_pso) {
                cmd->SetPipelineState(target_pso);
                bound_vm_pso = target_pso;
            }
            if (!vm_pc_pushed || target_w != last_vm_w) {
                vmpc.params[3] = target_w;
                cmd->SetGraphicsRoot32BitConstants(0u, 32u, &vmpc, 0u);
                last_vm_w = target_w;
                vm_pc_pushed = true;
            }
            cmd->SetGraphicsRootDescriptorTable(
                1u, get_srv_gpu_handle(kSrvVmTexBase + vb.texture_index)
            );
            cmd->DrawIndexedInstanced(vb.index_count, 1u, vb.first_index, 0, 0u);
            ++stats.draw_calls;
            stats.triangles += vb.index_count / 3u;
        }
    }

    if (use_dlss5) {
        const bool reset_hist = temporal_reset_pending_ || !has_prev_vp_;
        const math::Mat4 inv_cur_vp = invert_mat4(cur_vp);
        const math::Mat4 clip_to_prev = reset_hist ? make_identity_mat4() : math::multiply(prev_vp_, inv_cur_vp);

        // 1. World & Viewmodel Depth -> SRV, Mvec & Merged DLSS Depth -> RT
        D3D12_RESOURCE_BARRIER pre_mvec[4] = {
            make_transition_barrier(depth_buffer_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE,
                                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
            make_transition_barrier(vm_depth_buffer_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE,
                                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
            make_transition_barrier(mvec_buffer_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                    D3D12_RESOURCE_STATE_RENDER_TARGET),
            make_transition_barrier(dlss_depth_buffer_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                    D3D12_RESOURCE_STATE_RENDER_TARGET),
        };
        cmd->ResourceBarrier(4u, pre_mvec);

        const D3D12_CPU_DESCRIPTOR_HANDLE mvec_rtvs[2] = {
            get_rtv_handle(kRtvMvec),
            get_rtv_handle(kRtvDlssDepth),
        };
        cmd->OMSetRenderTargets(2u, mvec_rtvs, FALSE, nullptr);
        cmd->SetGraphicsRootSignature(mvec_root_sig_.Get());
        cmd->SetPipelineState(pso_mvec_.Get());
        MvecRootConstants mpc{};
        std::memcpy(mpc.clip_to_prev_clip, clip_to_prev.m.data(), sizeof(mpc.clip_to_prev_clip));
        mpc.inv_width = 1.0f / disp_w;
        mpc.inv_height = 1.0f / disp_h;
        mpc.has_viewmodel = drew_viewmodel ? 1.0f : 0.0f;
        cmd->SetGraphicsRoot32BitConstants(0u, 20u, &mpc, 0u);
        cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(kSrvSceneDepth));
        cmd->DrawInstanced(3u, 1u, 0u, 0u);

        // 2. Restore hardware DSVs -> DEPTH_WRITE and transition Mvec, DLSS Depth, SceneColor, UpliftOutput for Streamline
        D3D12_RESOURCE_BARRIER pre_sl[6] = {
            make_transition_barrier(depth_buffer_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                    D3D12_RESOURCE_STATE_DEPTH_WRITE),
            make_transition_barrier(vm_depth_buffer_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                    D3D12_RESOURCE_STATE_DEPTH_WRITE),
            make_transition_barrier(mvec_buffer_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            make_transition_barrier(dlss_depth_buffer_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            make_transition_barrier(scene_color_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            make_transition_barrier(scene_uplift_out_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        };
        cmd->ResourceBarrier(6u, pre_sl);

        const bool sl_ok = false;
        dlss_nr_last_frame_active_ = sl_ok;

        // 3. Copy uplifted (or fallback raw scene) color to swapchain backbuffer
        if (sl_ok) {
            D3D12_RESOURCE_BARRIER to_copy[2] = {
                make_transition_barrier(scene_uplift_out_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                        D3D12_RESOURCE_STATE_COPY_SOURCE),
                make_transition_barrier(back_buffer, D3D12_RESOURCE_STATE_PRESENT,
                                        D3D12_RESOURCE_STATE_COPY_DEST),
            };
            cmd->ResourceBarrier(2u, to_copy);
            cmd->CopyResource(back_buffer, scene_uplift_out_.Get());
        } else {
            D3D12_RESOURCE_BARRIER to_copy[3] = {
                make_transition_barrier(scene_uplift_out_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                        D3D12_RESOURCE_STATE_COPY_SOURCE),
                make_transition_barrier(scene_color_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                        D3D12_RESOURCE_STATE_COPY_SOURCE),
                make_transition_barrier(back_buffer, D3D12_RESOURCE_STATE_PRESENT,
                                        D3D12_RESOURCE_STATE_COPY_DEST),
            };
            cmd->ResourceBarrier(3u, to_copy);
            cmd->CopyResource(back_buffer, scene_color_.Get());
            const D3D12_RESOURCE_BARRIER restore_sc = make_transition_barrier(
                scene_color_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
            );
            cmd->ResourceBarrier(1u, &restore_sc);
        }

        // 4. Restore backbuffer -> RT for crisp 2D HUD, plus scene_color_ for next frame
        D3D12_RESOURCE_BARRIER post_sl[2] = {
            make_transition_barrier(back_buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                    D3D12_RESOURCE_STATE_RENDER_TARGET),
            make_transition_barrier(scene_color_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                    D3D12_RESOURCE_STATE_RENDER_TARGET),
        };
        cmd->ResourceBarrier(2u, post_sl);

        // Re-bind descriptor heaps & state after Streamline evaluation
        cmd->SetDescriptorHeaps(2u, heaps);
        cmd->RSSetViewports(1u, &viewport);
        cmd->RSSetScissorRects(1u, &scissor);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->OMSetRenderTargets(1u, &bb_rtv, FALSE, nullptr);

        prev_vp_ = cur_vp;
        has_prev_vp_ = true;
        temporal_reset_pending_ = false;
    } else if (has_world_) {
        prev_vp_ = cur_vp;
        has_prev_vp_ = true;
    }
    } // end if (!rt_frame_rendered)

    // Pass 3.75: Live Picture-in-Picture (PiP) Bot Camera Sub-Viewport (kViewMaskPip)
    if (has_world_ && pso_world_opaque_ && input.pip_camera.enabled) {
        const u32 px = std::min(input.pip_camera.rect_x, extent_.width);
        const u32 py = std::min(input.pip_camera.rect_y, extent_.height);
        const u32 pw = std::min(input.pip_camera.rect_w, extent_.width - px);
        const u32 ph = std::min(input.pip_camera.rect_h, extent_.height - py);
        if (pw >= 16u && ph >= 16u) {
            const D3D12_CPU_DESCRIPTOR_HANDLE pip_rtv = (rt_frame_rendered || use_dlss5) ? bb_rtv : scene_rtv;
            const D3D12_RECT pip_rect{
                static_cast<LONG>(px),
                static_cast<LONG>(py),
                static_cast<LONG>(px + pw),
                static_cast<LONG>(py + ph)
            };
            cmd->SetDescriptorHeaps(2u, heaps);
            cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            cmd->OMSetRenderTargets(1u, &pip_rtv, FALSE, &dsv);
            cmd->ClearRenderTargetView(pip_rtv, clear_color, 1u, &pip_rect);
            cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0u, 1u, &pip_rect);

            D3D12_VIEWPORT pip_vp{};
            pip_vp.TopLeftX = static_cast<f32>(px);
            pip_vp.TopLeftY = static_cast<f32>(py);
            pip_vp.Width = static_cast<f32>(pw);
            pip_vp.Height = static_cast<f32>(ph);
            pip_vp.MinDepth = 0.0f;
            pip_vp.MaxDepth = 1.0f;
            cmd->RSSetViewports(1u, &pip_vp);
            cmd->RSSetScissorRects(1u, &pip_rect);

            FrameInput pip_in = input;
            pip_in.camera_position = input.pip_camera.camera_position;
            pip_in.camera_yaw = input.pip_camera.camera_yaw;
            pip_in.camera_pitch = input.pip_camera.camera_pitch;
            pip_in.camera_roll = input.pip_camera.camera_roll;
            pip_in.fov_degrees = input.pip_camera.fov_degrees;
            pip_in.flashlight_on = false;
            pip_in.nightvision_on = false;
            pip_in.underwater_warp = false;

            const f32 pip_aspect = static_cast<f32>(pw) / static_cast<f32>(ph);
            record_dx12_3d_scene(pip_in, pip_aspect, 2u, kViewMaskPip, false);

            cmd->RSSetViewports(1u, &viewport);
            cmd->RSSetScissorRects(1u, &scissor);
            if (rt_frame_rendered || use_dlss5) {
                cmd->OMSetRenderTargets(1u, &bb_rtv, FALSE, nullptr);
            }
        }
    }

    // Pass 4: 2D Orthographic HUD & VGUI2 Overlay (Top-Left Origin -> DX12 NDC)
    if (hud_vertex_count_ > 0u && hud_vb_[slot] && ui_texture_valid_[0]) {
        math::Mat4 ortho{};
        ortho.m.fill(0.0f);
        ortho.at(0, 0) = 2.0f / disp_w;
        ortho.at(1, 1) = -2.0f / disp_h;
        ortho.at(2, 2) = 1.0f;
        ortho.at(3, 0) = -1.0f;
        ortho.at(3, 1) = 1.0f;
        ortho.at(3, 3) = 1.0f;

        HudRootConstants hpc{};
        std::memcpy(hpc.ortho, ortho.m.data(), sizeof(hpc.ortho));

        const D3D12_VERTEX_BUFFER_VIEW hud_vbv{
            hud_vb_[slot]->GetGPUVirtualAddress(),
            static_cast<UINT>(hud_vertex_count_ * sizeof(HudVertexData)),
            static_cast<UINT>(sizeof(HudVertexData))
        };

        cmd->SetGraphicsRootSignature(hud_root_sig_.Get());
        cmd->IASetVertexBuffers(0u, 1u, &hud_vbv);
        cmd->SetGraphicsRoot32BitConstants(0u, 16u, &hpc, 0u);
        cmd->SetGraphicsRootDescriptorTable(2u, get_sampler_gpu_handle(kSamplerClampLinear));

        if (hud_batches_.empty()) {
            cmd->SetPipelineState(pso_hud_alpha_.Get());
            cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(kSrvUiTexBase));
            cmd->DrawInstanced(hud_vertex_count_, 1u, 0u, 0u);
            ++stats.draw_calls;
            stats.triangles += hud_vertex_count_ / 3u;
        } else {
            ID3D12PipelineState* bound_hud_pso = nullptr;
            u32 bound_srv = std::numeric_limits<u32>::max();
            bool active_clip = false;
            for (const auto& batch : hud_batches_) {
                if (batch.first_vertex >= hud_vertex_count_ || batch.vertex_count == 0u) continue;
                const u32 count = std::min(batch.vertex_count, hud_vertex_count_ - batch.first_vertex);
                if (count == 0u) continue;
                if (batch.has_clip) {
                    const u32 cx = std::min(batch.clip_x, extent_.width);
                    const u32 cy = std::min(batch.clip_y, extent_.height);
                    const u32 cw = std::min(batch.clip_w, extent_.width - cx);
                    const u32 ch = std::min(batch.clip_h, extent_.height - cy);
                    if (cw == 0u || ch == 0u) continue;
                    const D3D12_RECT csc{static_cast<LONG>(cx), static_cast<LONG>(cy),
                                         static_cast<LONG>(cx + cw), static_cast<LONG>(cy + ch)};
                    cmd->RSSetScissorRects(1u, &csc);
                    active_clip = true;
                } else if (active_clip) {
                    cmd->RSSetScissorRects(1u, &scissor);
                    active_clip = false;
                }
                ID3D12PipelineState* target_pso = batch.additive ? pso_hud_additive_.Get() : pso_hud_alpha_.Get();
                if (target_pso != bound_hud_pso) {
                    cmd->SetPipelineState(target_pso);
                    bound_hud_pso = target_pso;
                }
                const std::size_t raw_slot = static_cast<std::size_t>(batch.texture);
                const u32 target_srv = (raw_slot < kUiTextureSlotCount && ui_texture_valid_[raw_slot])
                    ? (kSrvUiTexBase + static_cast<u32>(raw_slot)) : kSrvUiTexBase;
                if (target_srv != bound_srv) {
                    cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(target_srv));
                    bound_srv = target_srv;
                }
                cmd->DrawInstanced(count, 1u, batch.first_vertex, 0u);
                ++stats.draw_calls;
                stats.triangles += count / 3u;
            }
            if (active_clip) cmd->RSSetScissorRects(1u, &scissor);
        }
    }

    const D3D12_RESOURCE_BARRIER to_present = make_transition_barrier(
        back_buffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT
    );
    cmd->ResourceBarrier(1u, &to_present);

    if (FAILED(cmd->Close())) {
        return false;
    }

    ID3D12CommandList* lists[1] = {cmd};
    upscalers_.set_reflex_marker(2u /* eRenderSubmitStart */, sl_frame_idx);
    command_queue_->ExecuteCommandLists(1u, lists);
    upscalers_.set_reflex_marker(3u /* eRenderSubmitEnd */, sl_frame_idx);

    const UINT64 signal_val = next_fence_value_++;
    command_queue_->Signal(fence_.Get(), signal_val);
    fence_values_[slot] = signal_val;

    BOOL fullscreen = FALSE;
    if (FAILED(swapchain_->GetFullscreenState(&fullscreen, nullptr))) {
        fullscreen = FALSE;
    }
    const UINT sync_interval = vsync_enabled_ ? 1u : 0u;
    const UINT present_flags = (!vsync_enabled_ && allow_tearing_ && fullscreen == FALSE)
        ? DXGI_PRESENT_ALLOW_TEARING
        : 0u;
    upscalers_.set_reflex_marker(4u /* ePresentStart */, sl_frame_idx);
    const HRESULT present_hr = swapchain_->Present(sync_interval, present_flags);
    upscalers_.set_reflex_marker(5u /* ePresentEnd */, sl_frame_idx);
    if (present_hr == DXGI_ERROR_DEVICE_REMOVED || present_hr == DXGI_ERROR_DEVICE_RESET) {
        device_removed_ = true;
        swapchain_valid_ = false;
        core::log_warn("RHI/DX12", "DX12 device removed/reset during Present.");
        return false;
    }
    if (FAILED(present_hr) && present_hr != DXGI_STATUS_OCCLUDED) {
        core::log_warn("RHI/DX12", "Swapchain Present returned failure.");
        return false;
    }

    frame_index_ = swapchain_->GetCurrentBackBufferIndex();
    last_frame_stats_ = stats;
    return true;
}

} // namespace gsr::rhi::dx12_detail

#endif
