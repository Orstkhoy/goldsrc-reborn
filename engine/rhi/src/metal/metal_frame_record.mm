#include "metal/metal_device_internal.hpp"
#include "metal/metal_rt_context.hpp"

#if defined(__APPLE__) && defined(GSR_HAS_METAL) && GSR_HAS_METAL

namespace gsr::rhi::metal_detail {

bool MetalDevice::render_demo_frame(const FrameInput& input) {
    if (!metal_layer_) {
        last_frame_stats_ = {};
        return true;
    }

    dispatch_semaphore_wait(frame_semaphore_, DISPATCH_TIME_FOREVER);

    @autoreleasepool {
        CAMetalLayer* layer = metal_layer_.get();
        id<CAMetalDrawable> drawable = [layer nextDrawable];
        if (drawable == nil || drawable.texture == nil) {
            dispatch_semaphore_signal(frame_semaphore_);
            return true;
        }

        const u32 fb_w = static_cast<u32>(std::max<NSUInteger>(drawable.texture.width, 1u));
        const u32 fb_h = static_cast<u32>(std::max<NSUInteger>(drawable.texture.height, 1u));
        if (fb_w != display_extent_.width || fb_h != display_extent_.height) {
            display_extent_ = {fb_w, fb_h};
            depth_dirty_ = true;
        }
        if (depth_dirty_ || !depth_tex_ ||
            depth_tex_.get().width != fb_w || depth_tex_.get().height != fb_h) {
            ensure_depth_texture(fb_w, fb_h);
        }
        if (!depth_tex_) {
            dispatch_semaphore_signal(frame_semaphore_);
            return false;
        }

        const u32 slot = frame_slot_;
        frame_slot_ = (frame_slot_ + 1u) % kMaxFramesInFlight;
        sync_frame_buffers(slot);

        id<MTLCommandBuffer> cmd_buf = [command_queue_.get() commandBuffer];
        if (cmd_buf == nil) {
            dispatch_semaphore_signal(frame_semaphore_);
            return false;
        }

        dispatch_semaphore_t sem = frame_semaphore_;
        [cmd_buf addCompletedHandler:^(id<MTLCommandBuffer> _Nonnull) {
            dispatch_semaphore_signal(sem);
        }];

        FrameStats stats{};

        const f32 disp_w = static_cast<f32>(fb_w);
        const f32 disp_h = static_cast<f32>(fb_h);
        const f32 aspect = disp_w / disp_h;
        const MTLViewport viewport{0.0, 0.0, static_cast<double>(fb_w), static_cast<double>(fb_h), 0.0, 1.0};
        const MTLScissorRect scissor{0u, 0u, static_cast<NSUInteger>(fb_w), static_cast<NSUInteger>(fb_h)};

        bool has_frame_vp = false;
        math::Mat4 frame_vp{};
        Vec3 frame_forward{0.0f, 0.0f, -1.0f};

        auto record_mtl_3d_scene = [&](
            id<MTLRenderCommandEncoder> target_enc,
            const FrameInput& pass_input,
            f32 pass_aspect,
            u8 active_view_mask
        ) {
            if (!has_world_ || !world_opaque_pso_ || !world_vb_[slot] || !world_ib_[slot]) {
                return;
            }
            const f32 hfov_43_rad = std::clamp(pass_input.fov_degrees, 50.0f, 130.0f) * math::kPi / 180.0f;
            const f32 fov_y_rad = 2.0f * std::atan(std::tan(hfov_43_rad * 0.5f) * 0.75f);
            const math::Mat4 proj = perspective_metal(fov_y_rad, pass_aspect, 4.0f, 16384.0f);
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
            if ((active_view_mask & kViewMaskMain) != 0u) {
                frame_vp = vp;
                frame_forward = forward;
                has_frame_vp = true;
            }
            const SceneFxUniforms world_fx = build_scene_fx_uniforms(pass_input, false);

            const bool draw_skybox = has_skybox_ && pass_input.enable_skybox && static_cast<bool>(skybox_pso_);

            BspUniforms pc{};
            std::memcpy(pc.view_proj, vp.m.data(), sizeof(pc.view_proj));
            pc.params[0] = pass_input.overbright_scale;
            pc.params[1] = pass_input.fullbright_mode ? 1.0f : 0.0f;
            pc.params[2] = pass_input.time_seconds;
            pc.params[3] = pass_input.flashlight_on ? 1.0f : 0.0f;
            std::memcpy(pc.lightstyles, pass_input.lightstyles.data(), sizeof(pc.lightstyles));

            id<MTLTexture> lm_tex = world_lightmap_tex_ ? world_lightmap_tex_.get() : fallback_white_tex_.get();

            [target_enc setDepthStencilState:ds_less_write_.get()];
            [target_enc setCullMode:MTLCullModeBack];
            [target_enc setVertexBuffer:world_vb_[slot].get() offset:0 atIndex:0];
            [target_enc setVertexBytes:&pc length:sizeof(pc) atIndex:1];
            [target_enc setFragmentBytes:&pc length:sizeof(pc) atIndex:1];
            [target_enc setVertexBytes:&world_fx length:sizeof(world_fx) atIndex:2];
            [target_enc setFragmentBytes:&world_fx length:sizeof(world_fx) atIndex:2];

            const f32 base_trans_y = (pass_input.fullbright_mode ? 1.0f : 0.0f) + (pass_input.flashlight_on ? 2.0f : 0.0f);
            auto configure_mtl_trans_pc = [&](BspUniforms& dst_pc, const WorldBatchData& b, bool is_additive) {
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
            [target_enc setFragmentTexture:lm_tex atIndex:1];
            [target_enc setFragmentSamplerState:diffuse_sampler_.get() atIndex:0];
            [target_enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:1];

            const std::size_t max_indices = world_cpu_indices_.size();
            auto draw_mtl_world = [&](bool want_masked, id<MTLRenderPipelineState> pso) {
                if (pso == nil) return;
                bool bound = false;
                for (const auto& batch : world_batches_) {
                    if ((batch.view_mask & active_view_mask) == 0u) continue;
                    if (batch.blend_mode != 0u || batch.alpha_masked != want_masked) continue;
                    if (draw_skybox && batch.is_sky) continue;
                    if (batch.texture_index >= world_textures_.size()) continue;
                    if (batch.index_count == 0u ||
                        batch.first_index > max_indices ||
                        batch.index_count > max_indices - batch.first_index) {
                        continue;
                    }
                    if (!bound) {
                        [target_enc setRenderPipelineState:pso];
                        bound = true;
                    }
                    [target_enc setFragmentTexture:world_textures_[batch.texture_index].get() atIndex:0];
                    [target_enc drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                    indexCount:batch.index_count
                                     indexType:MTLIndexTypeUInt32
                                   indexBuffer:world_ib_[slot].get()
                             indexBufferOffset:static_cast<NSUInteger>(batch.first_index) * sizeof(u32)];
                    ++stats.draw_calls;
                    ++stats.world_batches;
                    stats.triangles += batch.index_count / 3u;
                }
            };
            draw_mtl_world(false, world_opaque_pso_.get());
            draw_mtl_world(true, world_alphatest_pso_ ? world_alphatest_pso_.get() : world_opaque_pso_.get());

            const bool has_dyn_ents = (dyn_ent_vertex_count_ > 0u && static_cast<bool>(dyn_ent_vb_[slot]));
            if (has_dyn_ents) {
                [target_enc setCullMode:MTLCullModeNone];
                [target_enc setDepthStencilState:ds_less_write_.get()];
                [target_enc setVertexBuffer:dyn_ent_vb_[slot].get() offset:0 atIndex:0];
                [target_enc setVertexBytes:&pc length:sizeof(pc) atIndex:1];
                [target_enc setFragmentBytes:&pc length:sizeof(pc) atIndex:1];
                [target_enc setFragmentTexture:fallback_white_tex_.get() atIndex:1];
                [target_enc setFragmentSamplerState:diffuse_sampler_.get() atIndex:0];
                [target_enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:1];

                if (!dyn_ent_batches_.empty()) {
                    u8 bound_masked = 255u;
                    for (const auto& db : dyn_ent_batches_) {
                        if ((db.view_mask & active_view_mask) == 0u) continue;
                        if (db.blend_mode != 0u) continue;
                        if (db.index_count == 0u ||
                            db.first_index > dyn_ent_vertex_count_ ||
                            db.index_count > dyn_ent_vertex_count_ - db.first_index) {
                            continue;
                        }
                        id<MTLTexture> tex = nil;
                        if (db.texture_index == 0xFFFFFFFFu) {
                            tex = dyn_ent_fallback_tex_.get();
                        } else if (db.texture_index < dyn_ent_model_textures_.size()) {
                            tex = dyn_ent_model_textures_[db.texture_index].get();
                        } else {
                            continue;
                        }
                        const u8 want_m = (db.alpha_masked && world_alphatest_pso_) ? 1u : 0u;
                        if (want_m != bound_masked) {
                            [target_enc setRenderPipelineState:(want_m ? world_alphatest_pso_.get() : world_opaque_pso_.get())];
                            bound_masked = want_m;
                        }
                        [target_enc setFragmentTexture:tex atIndex:0];
                        [target_enc drawPrimitives:MTLPrimitiveTypeTriangle
                                vertexStart:db.first_index
                                vertexCount:db.index_count];
                        ++stats.draw_calls;
                        ++stats.dyn_batches;
                        stats.triangles += db.index_count / 3u;
                    }
                } else {
                    [target_enc setRenderPipelineState:world_opaque_pso_.get()];
                    [target_enc setFragmentTexture:dyn_ent_fallback_tex_.get() atIndex:0];
                    [target_enc drawPrimitives:MTLPrimitiveTypeTriangle
                            vertexStart:0u
                            vertexCount:dyn_ent_vertex_count_];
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

                SkyboxUniforms spc{};
                std::memcpy(spc.view_proj_rot, sky_vp.m.data(), sizeof(spc.view_proj_rot));

                [target_enc setRenderPipelineState:skybox_pso_.get()];
                [target_enc setDepthStencilState:ds_lequal_nowrite_.get()];
                [target_enc setCullMode:MTLCullModeNone];
                [target_enc setVertexBuffer:skybox_vb_.get() offset:0 atIndex:0];
                [target_enc setVertexBytes:&spc length:sizeof(spc) atIndex:1];
                [target_enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:0];

                for (u32 face = 0u; face < 6u; ++face) {
                    if (!skybox_textures_[face]) continue;
                    [target_enc setFragmentTexture:skybox_textures_[face].get() atIndex:0];
                    [target_enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:face * 6u vertexCount:6u];
                    ++stats.draw_calls;
                    stats.triangles += 2u;
                }
            }

            if (world_alpha_pso_ && world_additive_pso_) {
                const auto trans_order = sort_translucent_back_to_front(eye, world_batches_, active_view_mask);
                if (!trans_order.alpha_indices.empty() || !trans_order.additive_indices.empty()) {
                    BspUniforms trans_pc = pc;
                    [target_enc setVertexBytes:&world_fx length:sizeof(world_fx) atIndex:2];
                    [target_enc setFragmentBytes:&world_fx length:sizeof(world_fx) atIndex:2];
                    [target_enc setDepthStencilState:ds_less_nowrite_.get()];
                    [target_enc setCullMode:MTLCullModeNone];
                    [target_enc setVertexBuffer:world_vb_[slot].get() offset:0 atIndex:0];
                    [target_enc setFragmentTexture:lm_tex atIndex:1];
                    [target_enc setFragmentSamplerState:diffuse_sampler_.get() atIndex:0];
                    [target_enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:1];

                    if (!trans_order.alpha_indices.empty()) {
                        [target_enc setRenderPipelineState:world_alpha_pso_.get()];
                        for (const std::size_t bi : trans_order.alpha_indices) {
                            const auto& batch = world_batches_[bi];
                            if (batch.texture_index >= world_textures_.size()) continue;
                            if (batch.index_count == 0u ||
                                batch.first_index > max_indices ||
                                batch.index_count > max_indices - batch.first_index) {
                                continue;
                            }
                            configure_mtl_trans_pc(trans_pc, batch, false);
                            [target_enc setVertexBytes:&trans_pc length:sizeof(trans_pc) atIndex:1];
                            [target_enc setFragmentBytes:&trans_pc length:sizeof(trans_pc) atIndex:1];
                            [target_enc setFragmentTexture:world_textures_[batch.texture_index].get() atIndex:0];
                            [target_enc drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                            indexCount:batch.index_count
                                             indexType:MTLIndexTypeUInt32
                                           indexBuffer:world_ib_[slot].get()
                                     indexBufferOffset:static_cast<NSUInteger>(batch.first_index) * sizeof(u32)];
                            ++stats.draw_calls;
                            ++stats.world_batches;
                            stats.triangles += batch.index_count / 3u;
                        }
                    }

                    if (!trans_order.additive_indices.empty()) {
                        [target_enc setRenderPipelineState:world_additive_pso_.get()];
                        for (const std::size_t bi : trans_order.additive_indices) {
                            const auto& batch = world_batches_[bi];
                            if (batch.texture_index >= world_textures_.size()) continue;
                            if (batch.index_count == 0u ||
                                batch.first_index > max_indices ||
                                batch.index_count > max_indices - batch.first_index) {
                                continue;
                            }
                            configure_mtl_trans_pc(trans_pc, batch, true);
                            [target_enc setVertexBytes:&trans_pc length:sizeof(trans_pc) atIndex:1];
                            [target_enc setFragmentBytes:&trans_pc length:sizeof(trans_pc) atIndex:1];
                            [target_enc setFragmentTexture:world_textures_[batch.texture_index].get() atIndex:0];
                            [target_enc drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                            indexCount:batch.index_count
                                             indexType:MTLIndexTypeUInt32
                                           indexBuffer:world_ib_[slot].get()
                                     indexBufferOffset:static_cast<NSUInteger>(batch.first_index) * sizeof(u32)];
                            ++stats.draw_calls;
                            ++stats.world_batches;
                            stats.triangles += batch.index_count / 3u;
                        }
                    }
                }

                if (has_dyn_ents && !dyn_ent_batches_.empty()) {
                    const auto dyn_trans = sort_translucent_back_to_front(eye, dyn_ent_batches_, active_view_mask);
                    if (!dyn_trans.alpha_indices.empty() || !dyn_trans.additive_indices.empty()) {
                        BspUniforms dyn_pc = pc;
                        [target_enc setVertexBytes:&world_fx length:sizeof(world_fx) atIndex:2];
                        [target_enc setFragmentBytes:&world_fx length:sizeof(world_fx) atIndex:2];
                        [target_enc setDepthStencilState:ds_less_nowrite_.get()];
                        [target_enc setCullMode:MTLCullModeNone];
                        [target_enc setVertexBuffer:dyn_ent_vb_[slot].get() offset:0 atIndex:0];
                        [target_enc setFragmentTexture:fallback_white_tex_.get() atIndex:1];
                        [target_enc setFragmentSamplerState:diffuse_sampler_.get() atIndex:0];
                        [target_enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:1];

                        auto draw_mtl_dyn_blended = [&](const std::vector<std::size_t>& order, id<MTLRenderPipelineState> pso, bool is_add) {
                            if (order.empty() || pso == nil) return;
                            [target_enc setRenderPipelineState:pso];
                            for (const std::size_t bi : order) {
                                const auto& db = dyn_ent_batches_[bi];
                                if (db.index_count == 0u ||
                                    db.first_index > dyn_ent_vertex_count_ ||
                                    db.index_count > dyn_ent_vertex_count_ - db.first_index) {
                                    continue;
                                }
                                id<MTLTexture> tex = nil;
                                if (db.texture_index == 0xFFFFFFFFu) {
                                    tex = dyn_ent_fallback_tex_.get();
                                } else if (db.texture_index < dyn_ent_model_textures_.size()) {
                                    tex = dyn_ent_model_textures_[db.texture_index].get();
                                } else {
                                    continue;
                                }
                                configure_mtl_trans_pc(dyn_pc, db, is_add);
                                [target_enc setVertexBytes:&dyn_pc length:sizeof(dyn_pc) atIndex:1];
                                [target_enc setFragmentBytes:&dyn_pc length:sizeof(dyn_pc) atIndex:1];
                                [target_enc setFragmentTexture:tex atIndex:0];
                                [target_enc drawPrimitives:MTLPrimitiveTypeTriangle
                                        vertexStart:db.first_index
                                        vertexCount:db.index_count];
                                ++stats.draw_calls;
                                ++stats.dyn_batches;
                                stats.triangles += db.index_count / 3u;
                            }
                        };
                        draw_mtl_dyn_blended(dyn_trans.alpha_indices, world_alpha_pso_.get(), false);
                        draw_mtl_dyn_blended(dyn_trans.additive_indices, world_additive_pso_.get(), true);
                    }
                }
            }

            // Pass 2.75: Oriented Bullet Impact Decals
            if (decal_vertex_count_ > 0u && decal_vb_[slot] && world_alpha_pso_) {
                BspUniforms decal_pc = pc;
                decal_pc.params[0] = 1.0f;
                decal_pc.params[1] = (pass_input.fullbright_mode ? 1.0f : 0.0f) + (pass_input.flashlight_on ? 2.0f : 0.0f);
                decal_pc.params[3] = 1.0f;

                [target_enc setRenderPipelineState:world_alpha_pso_.get()];
                [target_enc setDepthStencilState:ds_less_nowrite_.get()];
                [target_enc setCullMode:MTLCullModeNone];
                [target_enc setDepthBias:-1.5f slopeScale:-1.5f clamp:0.0f];
                [target_enc setVertexBuffer:decal_vb_[slot].get() offset:0 atIndex:0];
                [target_enc setVertexBytes:&decal_pc length:sizeof(decal_pc) atIndex:1];
                [target_enc setFragmentBytes:&decal_pc length:sizeof(decal_pc) atIndex:1];
                [target_enc setVertexBytes:&world_fx length:sizeof(world_fx) atIndex:2];
                [target_enc setFragmentBytes:&world_fx length:sizeof(world_fx) atIndex:2];
                [target_enc setFragmentTexture:decal_tex_.get() atIndex:0];
                [target_enc setFragmentTexture:fallback_white_tex_.get() atIndex:1];
                [target_enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:0];
                [target_enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:1];
                [target_enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0u vertexCount:decal_vertex_count_];
                [target_enc setDepthBias:0.0f slopeScale:0.0f clamp:0.0f];
                ++stats.draw_calls;
                stats.triangles += decal_vertex_count_ / 3u;
            }

            // Pass 3: Camera-Facing Billboard Sprites + Dynamic Impact Sparks
            const bool has_static_sprites = !sprite_batches_.empty() && static_cast<bool>(sprite_vb_);
            const bool has_dyn_sprites = dyn_sprite_vertex_count_ > 0u && static_cast<bool>(dyn_sprite_vb_[slot]);
            if ((has_static_sprites || has_dyn_sprites) && sprite_additive_pso_ && sprite_alpha_pso_) {
                const Vec3 cam_right = math::normalize(math::cross(forward, rolled_up));
                const Vec3 cam_up = math::normalize(math::cross(cam_right, forward));

                SpriteUniforms spc{};
                std::memcpy(spc.view_proj, vp.m.data(), sizeof(spc.view_proj));
                spc.cam_right[0] = cam_right.x; spc.cam_right[1] = cam_right.y; spc.cam_right[2] = cam_right.z;
                spc.cam_up[0] = cam_up.x;       spc.cam_up[1] = cam_up.y;       spc.cam_up[2] = cam_up.z;

                [target_enc setDepthStencilState:ds_less_nowrite_.get()];
                [target_enc setCullMode:MTLCullModeNone];
                [target_enc setVertexBytes:&spc length:sizeof(spc) atIndex:1];
                [target_enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:0];

                if (has_static_sprites) {
                    [target_enc setVertexBuffer:sprite_vb_.get() offset:0 atIndex:0];
                    for (const auto& sb : sprite_batches_) {
                        if (sb.texture_index >= sprite_textures_.size()) continue;
                        if (sb.vertex_count == 0u || sb.first_vertex + sb.vertex_count > sprite_vertex_count_) {
                            continue;
                        }
                        [target_enc setRenderPipelineState:(sb.additive ? sprite_additive_pso_.get() : sprite_alpha_pso_.get())];
                        [target_enc setFragmentTexture:sprite_textures_[sb.texture_index].get() atIndex:0];
                        [target_enc drawPrimitives:MTLPrimitiveTypeTriangle
                                vertexStart:sb.first_vertex
                                vertexCount:sb.vertex_count];
                        ++stats.draw_calls;
                        stats.triangles += sb.vertex_count / 3u;
                    }
                }

                if (has_dyn_sprites) {
                    [target_enc setRenderPipelineState:sprite_additive_pso_.get()];
                    [target_enc setVertexBuffer:dyn_sprite_vb_[slot].get() offset:0 atIndex:0];
                    [target_enc setFragmentTexture:dyn_sprite_glow_tex_.get() atIndex:0];
                    [target_enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0u vertexCount:dyn_sprite_vertex_count_];
                    ++stats.draw_calls;
                    stats.triangles += dyn_sprite_vertex_count_ / 3u;
                }
            }
        };

        // =========================================================================
        // Render Pass 1: Main 3D World (kViewMaskMain)
        // =========================================================================
        MTLRenderPassDescriptor* rp1 = [MTLRenderPassDescriptor renderPassDescriptor];
        rp1.colorAttachments[0].texture = drawable.texture;
        rp1.colorAttachments[0].loadAction = MTLLoadActionClear;
        rp1.colorAttachments[0].storeAction = MTLStoreActionStore;
        rp1.colorAttachments[0].clearColor = has_world_
            ? MTLClearColorMake(0.14, 0.19, 0.27, 1.0)
            : MTLClearColorMake(0.05, 0.06, 0.08, 1.0);
        rp1.depthAttachment.texture = depth_tex_.get();
        rp1.depthAttachment.loadAction = MTLLoadActionClear;
        rp1.depthAttachment.storeAction = MTLStoreActionDontCare;
        rp1.depthAttachment.clearDepth = 1.0;

        id<MTLRenderCommandEncoder> enc = [cmd_buf renderCommandEncoderWithDescriptor:rp1];
        if (enc == nil) {
            dispatch_semaphore_signal(frame_semaphore_);
            return false;
        }
        [enc setViewport:viewport];
        [enc setScissorRect:scissor];
        [enc setFrontFacingWinding:MTLWindingCounterClockwise];

        record_mtl_3d_scene(enc, input, aspect, kViewMaskMain);

        [enc endEncoding];

        // =========================================================================
        // Optional Compute Inline Ray Tracing + SVGF + HDR Composite (r_rt_mode > 0)
        // Untouched classic raster path when r_rt_mode == 0 (zero RT VRAM / zero work).
        // =========================================================================
        if (rt_config_.mode != RayTracingMode::Off &&
            has_frame_vp &&
            has_world_ &&
            world_vb_[slot] &&
            rt_ctx_ &&
            rt_ctx_->is_supported()) {
            const bool rt_ready = rt_ctx_->is_pipeline_ready() ||
                (!rt_pipeline_init_attempted_ &&
                 (rt_pipeline_init_attempted_ = true, rt_ctx_->ensure_pipelines()));
            if (rt_ready) {
                if (temporal_reset_pending_) {
                    rt_ctx_->request_temporal_reset();
                }
                const UpscalerBackend eff_upscaler = resolve_effective_upscaler(rt_config_, info_.rt_caps);
                const Extent2D rt_render_extent = compute_upscaler_render_extent(
                    display_extent_, eff_upscaler, rt_config_.upscaler_quality
                );

                MetalRtDispatchInputs rt_in{};
                rt_in.command_buffer = cmd_buf;
                rt_in.frame_slot = slot;
                rt_in.render_extent = rt_render_extent;
                rt_in.display_extent = display_extent_;
                rt_in.config = rt_config_;
                rt_in.caps = info_.rt_caps;
                rt_in.frame_input = input;
                rt_in.view_proj = frame_vp;
                rt_in.inv_view_proj = invert_mat4(frame_vp);
                rt_in.prev_view_proj = has_prev_view_proj_ ? prev_view_proj_ : frame_vp;
                rt_in.camera_forward = frame_forward;
                rt_in.camera_near = 4.0f;
                rt_in.camera_far = 16384.0f;
                rt_in.world_vb = world_vb_[slot].get();
                rt_in.world_vertex_count = static_cast<u32>(world_cpu_vertices_.size());
                rt_in.dyn_ent_vb = dyn_ent_vb_[slot] ? dyn_ent_vb_[slot].get() : nil;
                rt_in.dyn_ent_vertex_count = dyn_ent_vertex_count_;
                rt_in.raster_scene_input = nil; // Avoids reading framebufferOnly drawable directly.
                rt_in.atrous_iterations = 4u;

                (void)rt_ctx_->encode_rt_frame(rt_in);
                prev_view_proj_ = frame_vp;
                has_prev_view_proj_ = true;
            }
        } else {
            has_prev_view_proj_ = false;
        }

        // =========================================================================
        // Render Pass 2: Cleared-Depth 3D Viewmodels + Optional PiP + 2D HUD / VGUI2
        // =========================================================================
        const bool want_viewmodel = has_world_ && input.draw_viewmodel && has_viewmodel_ &&
                                    !vm_batches_.empty() && static_cast<bool>(vm_vb_[slot]) &&
                                    static_cast<bool>(vm_ib_);
        const u32 pip_x = std::min(input.pip_camera.rect_x, fb_w);
        const u32 pip_y = std::min(input.pip_camera.rect_y, fb_h);
        const u32 pip_w = std::min(input.pip_camera.rect_w, fb_w - pip_x);
        const u32 pip_h = std::min(input.pip_camera.rect_h, fb_h - pip_y);
        const bool want_pip = has_world_ && input.pip_camera.enabled && pip_w >= 16u && pip_h >= 16u &&
                              static_cast<bool>(world_opaque_pso_) && static_cast<bool>(world_vb_[slot]) &&
                              static_cast<bool>(world_ib_[slot]);
        const bool want_hud = hud_vertex_count_ > 0u && static_cast<bool>(hud_vb_[slot]) &&
                              static_cast<bool>(hud_alpha_pso_);

        auto record_mtl_hud = [&](id<MTLRenderCommandEncoder> hud_enc) {
            if (!want_hud) return;
            [hud_enc setViewport:viewport];
            [hud_enc setScissorRect:scissor];
            math::Mat4 ortho{};
            ortho.m.fill(0.0f);
            ortho.at(0, 0) = 2.0f / disp_w;
            ortho.at(1, 1) = -2.0f / disp_h; // Top-left (0,0) -> Metal NDC (-1,+1)
            ortho.at(2, 2) = 1.0f;
            ortho.at(3, 0) = -1.0f;
            ortho.at(3, 1) = 1.0f;
            ortho.at(3, 3) = 1.0f;

            HudUniforms hpc{};
            std::memcpy(hpc.ortho, ortho.m.data(), sizeof(hpc.ortho));

            [hud_enc setDepthStencilState:ds_always_nowrite_.get()];
            [hud_enc setCullMode:MTLCullModeNone];
            [hud_enc setVertexBuffer:hud_vb_[slot].get() offset:0 atIndex:0];
            [hud_enc setVertexBytes:&hpc length:sizeof(hpc) atIndex:1];
            [hud_enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:0];

            id<MTLTexture> default_ui = ui_textures_[0] ? ui_textures_[0].get() : fallback_white_tex_.get();
            if (hud_batches_.empty()) {
                [hud_enc setRenderPipelineState:hud_alpha_pso_.get()];
                [hud_enc setFragmentTexture:default_ui atIndex:0];
                [hud_enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0u vertexCount:hud_vertex_count_];
                ++stats.draw_calls;
                stats.triangles += hud_vertex_count_ / 3u;
            } else {
                int bound_additive = -1;
                id<MTLTexture> bound_tex = nil;
                bool active_clip = false;
                for (const auto& batch : hud_batches_) {
                    if (batch.first_vertex >= hud_vertex_count_ || batch.vertex_count == 0u) {
                        continue;
                    }
                    const u32 count = std::min(batch.vertex_count, hud_vertex_count_ - batch.first_vertex);
                    if (count == 0u) continue;

                    if (batch.has_clip) {
                        const u32 cx = std::min(batch.clip_x, fb_w);
                        const u32 cy = std::min(batch.clip_y, fb_h);
                        const u32 cw = std::min(batch.clip_w, fb_w - cx);
                        const u32 ch = std::min(batch.clip_h, fb_h - cy);
                        if (cw == 0u || ch == 0u) continue;
                        const MTLScissorRect csc{cx, cy, cw, ch};
                        [hud_enc setScissorRect:csc];
                        active_clip = true;
                    } else if (active_clip) {
                        [hud_enc setScissorRect:scissor];
                        active_clip = false;
                    }

                    const int want_add = (batch.additive && static_cast<bool>(hud_additive_pso_)) ? 1 : 0;
                    if (want_add != bound_additive) {
                        [hud_enc setRenderPipelineState:(want_add ? hud_additive_pso_.get() : hud_alpha_pso_.get())];
                        bound_additive = want_add;
                    }

                    const std::size_t slot_idx = static_cast<std::size_t>(batch.texture);
                    id<MTLTexture> tex = (slot_idx < static_cast<std::size_t>(UiTextureSlot::Count) && ui_textures_[slot_idx])
                        ? ui_textures_[slot_idx].get()
                        : default_ui;
                    if (tex != bound_tex) {
                        [hud_enc setFragmentTexture:tex atIndex:0];
                        bound_tex = tex;
                    }

                    [hud_enc drawPrimitives:MTLPrimitiveTypeTriangle
                             vertexStart:batch.first_vertex
                             vertexCount:count];
                    ++stats.draw_calls;
                    stats.triangles += count / 3u;
                }
                if (active_clip) {
                    [hud_enc setScissorRect:scissor];
                }
            }
        };

        if (want_viewmodel || (!want_pip && want_hud)) {
            MTLRenderPassDescriptor* rp2 = [MTLRenderPassDescriptor renderPassDescriptor];
            rp2.colorAttachments[0].texture = drawable.texture;
            rp2.colorAttachments[0].loadAction = MTLLoadActionLoad;
            rp2.colorAttachments[0].storeAction = MTLStoreActionStore;
            rp2.depthAttachment.texture = depth_tex_.get();
            rp2.depthAttachment.loadAction = MTLLoadActionClear;
            rp2.depthAttachment.storeAction = MTLStoreActionDontCare;
            rp2.depthAttachment.clearDepth = 1.0;

            id<MTLRenderCommandEncoder> enc2 = [cmd_buf renderCommandEncoderWithDescriptor:rp2];
            if (enc2 != nil) {
                [enc2 setViewport:viewport];
                [enc2 setScissorRect:scissor];
                [enc2 setFrontFacingWinding:MTLWindingCounterClockwise];

                // Pass 3.5: First-Person 3D Weapon Viewmodel (Cleared Depth)
                if (want_viewmodel) {
                    const SceneFxUniforms vm_fx = build_scene_fx_uniforms(input, true);
                    const f32 clamped_fov = std::clamp(input.viewmodel_fov_degrees, 30.0f, 120.0f);
                    const f32 vm_fov_y = clamped_fov * math::kPi / 180.0f;
                    math::Mat4 vm_proj = perspective_metal(vm_fov_y, aspect, 0.5f, 512.0f);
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

                    BspUniforms vmpc{};
                    std::memcpy(vmpc.view_proj, vm_mvp.m.data(), sizeof(vmpc.view_proj));
                    vmpc.params[0] = 1.0f;
                    vmpc.params[1] = 0.0f;
                    vmpc.params[2] = input.time_seconds;
                    vmpc.params[3] = input.muzzle_flash ? -1.0f : 0.0f;
                    std::memcpy(vmpc.lightstyles, input.lightstyles.data(), sizeof(vmpc.lightstyles));

                    [enc2 setCullMode:MTLCullModeNone];
                    [enc2 setVertexBuffer:vm_vb_[slot].get() offset:0 atIndex:0];
                    [enc2 setVertexBytes:&vm_fx length:sizeof(vm_fx) atIndex:2];
                    [enc2 setFragmentBytes:&vm_fx length:sizeof(vm_fx) atIndex:2];
                    [enc2 setFragmentTexture:fallback_white_tex_.get() atIndex:1];
                    [enc2 setFragmentSamplerState:diffuse_sampler_.get() atIndex:0];
                    [enc2 setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:1];

                    u8 bound_vm_mode = 255u;
                    f32 last_vm_w = 0.0f;
                    bool vm_pc_pushed = false;
                    const f32 opaque_vm_w = input.muzzle_flash ? -1.0f : 0.0f;

                    for (const auto& vb : vm_batches_) {
                        if (vb.texture_index >= vm_textures_.size() ||
                            vb.index_count == 0u ||
                            vb.first_index > vm_index_count_ ||
                            vb.index_count > vm_index_count_ - vb.first_index) continue;
                        u8 target_mode = (vb.alpha_masked && world_alphatest_pso_) ? 3u : 0u;
                        f32 target_w = opaque_vm_w;
                        if (vb.blend_mode == 1u && world_alpha_pso_) {
                            target_mode = 1u;
                            target_w = vb.alpha;
                        } else if (vb.blend_mode == 2u && world_additive_pso_) {
                            target_mode = 2u;
                            target_w = vb.alpha;
                        }

                        if (target_mode != bound_vm_mode) {
                            if (target_mode == 1u) {
                                [enc2 setRenderPipelineState:world_alpha_pso_.get()];
                                [enc2 setDepthStencilState:ds_less_nowrite_.get()];
                            } else if (target_mode == 2u) {
                                [enc2 setRenderPipelineState:world_additive_pso_.get()];
                                [enc2 setDepthStencilState:ds_less_nowrite_.get()];
                            } else if (target_mode == 3u) {
                                [enc2 setRenderPipelineState:world_alphatest_pso_.get()];
                                [enc2 setDepthStencilState:ds_less_write_.get()];
                            } else {
                                [enc2 setRenderPipelineState:world_opaque_pso_.get()];
                                [enc2 setDepthStencilState:ds_less_write_.get()];
                            }
                            bound_vm_mode = target_mode;
                        }

                        if (!vm_pc_pushed || target_w != last_vm_w) {
                            vmpc.params[3] = target_w;
                            [enc2 setVertexBytes:&vmpc length:sizeof(vmpc) atIndex:1];
                            [enc2 setFragmentBytes:&vmpc length:sizeof(vmpc) atIndex:1];
                            last_vm_w = target_w;
                            vm_pc_pushed = true;
                        }

                        [enc2 setFragmentTexture:vm_textures_[vb.texture_index].get() atIndex:0];
                        [enc2 drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                         indexCount:vb.index_count
                                          indexType:MTLIndexTypeUInt32
                                        indexBuffer:vm_ib_.get()
                                  indexBufferOffset:static_cast<NSUInteger>(vb.first_index) * sizeof(u32)];
                        ++stats.draw_calls;
                        stats.triangles += vb.index_count / 3u;
                    }
                }

                if (!want_pip) {
                    record_mtl_hud(enc2);
                }
                [enc2 endEncoding];
            }
        }

        // Pass 3.75 + Pass 4: Live PiP Sub-Viewport (Cleared Depth) followed by Full-Screen HUD
        if (want_pip) {
            MTLRenderPassDescriptor* rp_pip = [MTLRenderPassDescriptor renderPassDescriptor];
            rp_pip.colorAttachments[0].texture = drawable.texture;
            rp_pip.colorAttachments[0].loadAction = MTLLoadActionLoad;
            rp_pip.colorAttachments[0].storeAction = MTLStoreActionStore;
            rp_pip.depthAttachment.texture = depth_tex_.get();
            rp_pip.depthAttachment.loadAction = MTLLoadActionClear;
            rp_pip.depthAttachment.storeAction = MTLStoreActionDontCare;
            rp_pip.depthAttachment.clearDepth = 1.0;

            id<MTLRenderCommandEncoder> enc_pip = [cmd_buf renderCommandEncoderWithDescriptor:rp_pip];
            if (enc_pip != nil) {
                const MTLViewport pip_vp{
                    static_cast<double>(pip_x),
                    static_cast<double>(pip_y),
                    static_cast<double>(pip_w),
                    static_cast<double>(pip_h),
                    0.0,
                    1.0
                };
                const MTLScissorRect pip_sc{
                    static_cast<NSUInteger>(pip_x),
                    static_cast<NSUInteger>(pip_y),
                    static_cast<NSUInteger>(pip_w),
                    static_cast<NSUInteger>(pip_h)
                };
                [enc_pip setViewport:pip_vp];
                [enc_pip setScissorRect:pip_sc];
                [enc_pip setFrontFacingWinding:MTLWindingCounterClockwise];

                if (hud_alpha_pso_ && fallback_white_tex_) {
                    const HudVertexData bg_quad[6] = {
                        {{-1.0f, -1.0f}, {0.0f, 0.0f}, {0.08f, 0.11f, 0.16f, 1.0f}},
                        {{ 1.0f, -1.0f}, {1.0f, 0.0f}, {0.08f, 0.11f, 0.16f, 1.0f}},
                        {{ 1.0f,  1.0f}, {1.0f, 1.0f}, {0.08f, 0.11f, 0.16f, 1.0f}},
                        {{-1.0f, -1.0f}, {0.0f, 0.0f}, {0.08f, 0.11f, 0.16f, 1.0f}},
                        {{ 1.0f,  1.0f}, {1.0f, 1.0f}, {0.08f, 0.11f, 0.16f, 1.0f}},
                        {{-1.0f,  1.0f}, {0.0f, 1.0f}, {0.08f, 0.11f, 0.16f, 1.0f}},
                    };
                    HudUniforms id_ortho{};
                    id_ortho.ortho[0] = 1.0f;
                    id_ortho.ortho[5] = 1.0f;
                    id_ortho.ortho[10] = 1.0f;
                    id_ortho.ortho[15] = 1.0f;
                    [enc_pip setRenderPipelineState:hud_alpha_pso_.get()];
                    [enc_pip setDepthStencilState:ds_always_nowrite_.get()];
                    [enc_pip setCullMode:MTLCullModeNone];
                    [enc_pip setVertexBytes:bg_quad length:sizeof(bg_quad) atIndex:0];
                    [enc_pip setVertexBytes:&id_ortho length:sizeof(id_ortho) atIndex:1];
                    [enc_pip setFragmentTexture:fallback_white_tex_.get() atIndex:0];
                    [enc_pip setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:0];
                    [enc_pip drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0u vertexCount:6u];
                }

                FrameInput pip_in = input;
                pip_in.camera_position = input.pip_camera.camera_position;
                pip_in.camera_yaw = input.pip_camera.camera_yaw;
                pip_in.camera_pitch = input.pip_camera.camera_pitch;
                pip_in.camera_roll = input.pip_camera.camera_roll;
                pip_in.fov_degrees = input.pip_camera.fov_degrees;
                pip_in.flashlight_on = false;
                pip_in.nightvision_on = false;
                pip_in.underwater_warp = false;

                const f32 pip_aspect = static_cast<f32>(pip_w) / static_cast<f32>(pip_h);
                record_mtl_3d_scene(enc_pip, pip_in, pip_aspect, kViewMaskPip);

                record_mtl_hud(enc_pip);
                [enc_pip endEncoding];
            }
        }

        [cmd_buf presentDrawable:drawable];
        [cmd_buf commit];

        if (temporal_reset_pending_) {
            temporal_reset_pending_ = false;
        }
        last_frame_stats_ = stats;
        return true;
    }
}

} // namespace gsr::rhi::metal_detail

#endif
