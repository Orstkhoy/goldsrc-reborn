#include "dx12/dx12_device_internal.hpp"

#if defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12

namespace gsr::rhi::dx12_detail {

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

    if (!use_dlss5) {
        const D3D12_RESOURCE_BARRIER to_rt = make_transition_barrier(
            back_buffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET
        );
        cmd->ResourceBarrier(1u, &to_rt);
    }

    const f32 clear_color[4] = {
        has_world_ ? 0.14f : 0.05f,
        has_world_ ? 0.19f : 0.06f,
        has_world_ ? 0.27f : 0.08f,
        1.0f
    };
    cmd->ClearRenderTargetView(scene_rtv, clear_color, 0u, nullptr);
    cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0u, 0u, nullptr);
    cmd->OMSetRenderTargets(1u, &scene_rtv, FALSE, &dsv);

    const f32 disp_w = static_cast<f32>(std::max<u32>(extent_.width, 1u));
    const f32 disp_h = static_cast<f32>(std::max<u32>(extent_.height, 1u));
    const f32 aspect = disp_w / disp_h;

    D3D12_VIEWPORT viewport{};
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = disp_w;
    viewport.Height = disp_h;
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    cmd->RSSetViewports(1u, &viewport);

    D3D12_RECT scissor{0, 0, static_cast<LONG>(extent_.width), static_cast<LONG>(extent_.height)};
    cmd->RSSetScissorRects(1u, &scissor);

    ID3D12DescriptorHeap* heaps[2] = {srv_heap_.Get(), sampler_heap_.Get()};
    cmd->SetDescriptorHeaps(2u, heaps);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    FrameStats stats{};

    math::Mat4 cur_proj = make_identity_mat4();
    math::Mat4 cur_vp = make_identity_mat4();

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

    // Pass 3.75: Live Picture-in-Picture (PiP) Bot Camera Sub-Viewport (kViewMaskPip)
    if (has_world_ && pso_world_opaque_ && input.pip_camera.enabled) {
        const u32 px = std::min(input.pip_camera.rect_x, extent_.width);
        const u32 py = std::min(input.pip_camera.rect_y, extent_.height);
        const u32 pw = std::min(input.pip_camera.rect_w, extent_.width - px);
        const u32 ph = std::min(input.pip_camera.rect_h, extent_.height - py);
        if (pw >= 16u && ph >= 16u) {
            const D3D12_CPU_DESCRIPTOR_HANDLE pip_rtv = use_dlss5 ? bb_rtv : scene_rtv;
            const D3D12_RECT pip_rect{
                static_cast<LONG>(px),
                static_cast<LONG>(py),
                static_cast<LONG>(px + pw),
                static_cast<LONG>(py + ph)
            };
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
            if (use_dlss5) {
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
            for (const auto& batch : hud_batches_) {
                if (batch.first_vertex >= hud_vertex_count_ || batch.vertex_count == 0u) {
                    continue;
                }
                const u32 count = std::min(batch.vertex_count, hud_vertex_count_ - batch.first_vertex);
                if (count == 0u) {
                    continue;
                }
                ID3D12PipelineState* target_pso =
                    batch.additive ? pso_hud_additive_.Get() : pso_hud_alpha_.Get();
                if (target_pso != bound_hud_pso) {
                    cmd->SetPipelineState(target_pso);
                    bound_hud_pso = target_pso;
                }
                const std::size_t raw_slot = static_cast<std::size_t>(batch.texture);
                const u32 target_srv =
                    (raw_slot < kUiTextureSlotCount && ui_texture_valid_[raw_slot])
                        ? (kSrvUiTexBase + static_cast<u32>(raw_slot))
                        : kSrvUiTexBase;
                if (target_srv != bound_srv) {
                    cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(target_srv));
                    bound_srv = target_srv;
                }
                cmd->DrawInstanced(count, 1u, batch.first_vertex, 0u);
                ++stats.draw_calls;
                stats.triangles += count / 3u;
            }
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
    command_queue_->ExecuteCommandLists(1u, lists);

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
    const HRESULT present_hr = swapchain_->Present(sync_interval, present_flags);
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
