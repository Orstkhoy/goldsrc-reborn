#include "vulkan/vk_device_internal.hpp"

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN

namespace gsr::rhi::vk_detail {

bool VulkanDevice::render_demo_frame(const FrameInput& input) {
    if (surface_ == VK_NULL_HANDLE) {
        return true;
    }
    if (requested_width_ == 0 || requested_height_ == 0) {
        return true;
    }

    if (needs_recreate_ || swapchain_ == VK_NULL_HANDLE) {
        if (!recreate_swapchain()) {
            return false;
        }
    }
    if (swapchain_ == VK_NULL_HANDLE) {
        return true;
    }

    const u32 frame_slot = current_frame_;
    FrameSync& frame = frames_[frame_slot];
    if (vkWaitForFences(device_, 1, &frame.in_flight, VK_TRUE, std::numeric_limits<u64>::max()) != VK_SUCCESS) {
        return false;
    }

    u32 image_index = 0;
    const VkResult acq = vkAcquireNextImageKHR(
        device_,
        swapchain_,
        std::numeric_limits<u64>::max(),
        frame.image_available,
        VK_NULL_HANDLE,
        &image_index
    );

    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        if (!recreate_swapchain()) {
            needs_recreate_ = true;
            return false;
        }
        return true;
    }
    if (acq == VK_SUBOPTIMAL_KHR) {
        needs_recreate_ = true;
    } else if (acq != VK_SUCCESS) {
        recover_failed_frame_sync(frame);
        return false;
    }

    if (image_index >= render_finished_semaphores_.size() || image_index >= images_in_flight_.size()) {
        recover_failed_frame_sync(frame);
        return false;
    }

    if (images_in_flight_[image_index] != VK_NULL_HANDLE) {
        if (vkWaitForFences(device_, 1, &images_in_flight_[image_index], VK_TRUE, std::numeric_limits<u64>::max()) != VK_SUCCESS) {
            recover_failed_frame_sync(frame);
            return false;
        }
    }
    images_in_flight_[image_index] = frame.in_flight;

    flush_dynamic_buffers(frame_slot);

    if (vkResetFences(device_, 1, &frame.in_flight) != VK_SUCCESS) {
        recover_failed_frame_sync(frame);
        return false;
    }
    if (vkResetCommandBuffer(frame.cmd_buffer, 0) != VK_SUCCESS) {
        recover_failed_frame_sync(frame);
        return false;
    }
    if (!record_frame_commands(frame.cmd_buffer, image_index, frame_slot, input)) {
        recover_failed_frame_sync(frame);
        return false;
    }

    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &frame.image_available;
    submit.pWaitDstStageMask = &wait_stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &frame.cmd_buffer;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &render_finished_semaphores_[image_index];

    if (vkQueueSubmit(graphics_queue_, 1, &submit, frame.in_flight) != VK_SUCCESS) {
        recover_failed_frame_sync(frame);
        return false;
    }

    VkPresentInfoKHR present{};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &render_finished_semaphores_[image_index];
    present.swapchainCount = 1;
    present.pSwapchains = &swapchain_;
    present.pImageIndices = &image_index;

    const VkResult pres = vkQueuePresentKHR(present_queue_, &present);
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR || pres == VK_ERROR_SURFACE_LOST_KHR) {
        needs_recreate_ = true;
    } else if (pres != VK_SUCCESS) {
        return false;
    }

    if (temporal_reset_pending_) {
        temporal_reset_pending_ = false;
    }
    ++total_frame_counter_;
    current_frame_ = (current_frame_ + 1) % kMaxFramesInFlight;
    return true;
}

void VulkanDevice::record_world_buffer_uploads(VkCommandBuffer cmd, u32 frame_slot) {
    if (!has_world_) {
        return;
    }
    const u32 slot_bit = 1u << frame_slot;
    const VkMemoryPropertyFlags host_flags =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    std::array<VkBufferMemoryBarrier, 2> barriers{};
    u32 barrier_count = 0u;

    if (world_ib_device_local_ && (world_ib_dirty_mask_ & slot_bit) != 0 && world_ib_[frame_slot] != VK_NULL_HANDLE) {
        const std::size_t count = std::min(world_ib_cpu_.size(), world_ib_capacity_);
        if (count > 0) {
            const VkDeviceSize full_ib_bytes = static_cast<VkDeviceSize>(world_ib_capacity_ * sizeof(u32));
            const VkDeviceSize copy_bytes = static_cast<VkDeviceSize>(count * sizeof(u32));
            if (world_ib_staging_[frame_slot] == VK_NULL_HANDLE) {
                if (create_buffer(
                        full_ib_bytes,
                        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                        host_flags,
                        world_ib_staging_[frame_slot],
                        world_ib_staging_mem_[frame_slot])) {
                    if (vkMapMemory(
                            device_,
                            world_ib_staging_mem_[frame_slot],
                            0,
                            full_ib_bytes,
                            0,
                            &world_ib_staging_mapped_[frame_slot]) != VK_SUCCESS) {
                        vkDestroyBuffer(device_, world_ib_staging_[frame_slot], nullptr);
                        vkFreeMemory(device_, world_ib_staging_mem_[frame_slot], nullptr);
                        world_ib_staging_[frame_slot] = VK_NULL_HANDLE;
                        world_ib_staging_mem_[frame_slot] = VK_NULL_HANDLE;
                        world_ib_staging_mapped_[frame_slot] = nullptr;
                    }
                }
            }
            if (world_ib_staging_mapped_[frame_slot] != nullptr) {
                std::memcpy(world_ib_staging_mapped_[frame_slot], world_ib_cpu_.data(), static_cast<std::size_t>(copy_bytes));
                VkBufferCopy region{0u, 0u, copy_bytes};
                vkCmdCopyBuffer(cmd, world_ib_staging_[frame_slot], world_ib_[frame_slot], 1u, &region);

                VkBufferMemoryBarrier b{};
                b.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                b.dstAccessMask = VK_ACCESS_INDEX_READ_BIT;
                b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.buffer = world_ib_[frame_slot];
                b.offset = 0u;
                b.size = copy_bytes;
                barriers[barrier_count++] = b;
            }
        }
        world_ib_dirty_mask_ &= ~slot_bit;
    }

    if (world_vb_device_local_ && world_vb_[frame_slot] != VK_NULL_HANDLE && !world_vb_pending_slices_[frame_slot].empty()) {
        auto& queue = world_vb_pending_slices_[frame_slot];
        VkDeviceSize total_bytes = 0u;
        for (const auto& slice : queue) {
            const std::size_t first = static_cast<std::size_t>(slice.first_vertex);
            if (!slice.vertices.empty() && first <= world_vb_capacity_ && slice.vertices.size() <= world_vb_capacity_ - first) {
                total_bytes += static_cast<VkDeviceSize>(slice.vertices.size() * sizeof(WorldVertexData));
            }
        }
        if (total_bytes > 0u) {
            if (total_bytes > world_vb_slice_staging_capacity_[frame_slot]) {
                if (world_vb_slice_staging_mapped_[frame_slot] != nullptr && world_vb_slice_staging_mem_[frame_slot] != VK_NULL_HANDLE) {
                    vkUnmapMemory(device_, world_vb_slice_staging_mem_[frame_slot]);
                    world_vb_slice_staging_mapped_[frame_slot] = nullptr;
                }
                if (world_vb_slice_staging_[frame_slot] != VK_NULL_HANDLE) {
                    vkDestroyBuffer(device_, world_vb_slice_staging_[frame_slot], nullptr);
                    world_vb_slice_staging_[frame_slot] = VK_NULL_HANDLE;
                }
                if (world_vb_slice_staging_mem_[frame_slot] != VK_NULL_HANDLE) {
                    vkFreeMemory(device_, world_vb_slice_staging_mem_[frame_slot], nullptr);
                    world_vb_slice_staging_mem_[frame_slot] = VK_NULL_HANDLE;
                }
                world_vb_slice_staging_capacity_[frame_slot] = 0u;

                const VkDeviceSize new_cap = std::max<VkDeviceSize>(total_bytes, 65536u);
                if (create_buffer(
                        new_cap,
                        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                        host_flags,
                        world_vb_slice_staging_[frame_slot],
                        world_vb_slice_staging_mem_[frame_slot])) {
                    if (vkMapMemory(
                            device_,
                            world_vb_slice_staging_mem_[frame_slot],
                            0,
                            new_cap,
                            0,
                            &world_vb_slice_staging_mapped_[frame_slot]) == VK_SUCCESS) {
                        world_vb_slice_staging_capacity_[frame_slot] = new_cap;
                    } else {
                        vkDestroyBuffer(device_, world_vb_slice_staging_[frame_slot], nullptr);
                        vkFreeMemory(device_, world_vb_slice_staging_mem_[frame_slot], nullptr);
                        world_vb_slice_staging_[frame_slot] = VK_NULL_HANDLE;
                        world_vb_slice_staging_mem_[frame_slot] = VK_NULL_HANDLE;
                        world_vb_slice_staging_mapped_[frame_slot] = nullptr;
                    }
                }
            }
            if (world_vb_slice_staging_mapped_[frame_slot] != nullptr) {
                auto* dst_bytes = static_cast<u8*>(world_vb_slice_staging_mapped_[frame_slot]);
                std::vector<VkBufferCopy> regions;
                regions.reserve(queue.size());
                VkDeviceSize src_offset = 0u;
                for (const auto& slice : queue) {
                    const std::size_t first = static_cast<std::size_t>(slice.first_vertex);
                    if (!slice.vertices.empty() && first <= world_vb_capacity_ && slice.vertices.size() <= world_vb_capacity_ - first) {
                        const VkDeviceSize bytes = static_cast<VkDeviceSize>(slice.vertices.size() * sizeof(WorldVertexData));
                        std::memcpy(dst_bytes + src_offset, slice.vertices.data(), static_cast<std::size_t>(bytes));
                        regions.push_back(VkBufferCopy{
                            src_offset,
                            static_cast<VkDeviceSize>(first * sizeof(WorldVertexData)),
                            bytes
                        });
                        src_offset += bytes;
                    }
                }
                if (!regions.empty()) {
                    vkCmdCopyBuffer(
                        cmd,
                        world_vb_slice_staging_[frame_slot],
                        world_vb_[frame_slot],
                        static_cast<u32>(regions.size()),
                        regions.data()
                    );
                    VkBufferMemoryBarrier b{};
                    b.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    b.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
                    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    b.buffer = world_vb_[frame_slot];
                    b.offset = 0u;
                    b.size = VK_WHOLE_SIZE;
                    barriers[barrier_count++] = b;
                }
            }
        }
        queue.clear();
    }

    if (barrier_count > 0u) {
        vkCmdPipelineBarrier(
            cmd,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
            0,
            0, nullptr,
            barrier_count, barriers.data(),
            0, nullptr
        );
    }
}

bool VulkanDevice::record_frame_commands(VkCommandBuffer cmd, u32 image_index, u32 frame_slot, const FrameInput& input) {
    VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, 0, nullptr};
    if (vkBeginCommandBuffer(cmd, &begin_info) != VK_SUCCESS) {
        return false;
    }

    record_world_buffer_uploads(cmd, frame_slot);

    FrameStats stats{};

    // Use true display orientation aspect ratio (e.g. 2400/1080 on landscape phones)
    // combined with clip-space pre-rotation so pixels remain exactly 1:1 square!
    const f32 disp_w = static_cast<f32>(std::max<u32>(display_extent_.width, 1u));
    const f32 disp_h = static_cast<f32>(std::max<u32>(display_extent_.height, 1u));
    const f32 aspect = disp_w / disp_h;
    const math::Mat4 pre_rot = make_pre_transform_matrix(pre_transform_);

    // Zero overhead when r_rt_mode == 0: classic raster path stays 100% untouched.
    const bool rt_active =
        (rt_config_.mode != RayTracingMode::Off) &&
        rt_ctx_.is_rt_supported() &&
        rt_ctx_.all_compute_pipelines_ready();
    bool rt_world_rendered = false;
    math::Mat4 rt_world_proj{};
    math::Mat4 rt_world_view{};
    Vec3 rt_world_eye{};
    Vec3 rt_world_forward{0.0f, 0.0f, -1.0f};
    Vec3 rt_world_up{0.0f, 1.0f, 0.0f};
    f32 rt_world_fov_y_rad = 1.28f;

    Extent2D rt_disp_ext{
        std::max<u32>(display_extent_.width, 1u),
        std::max<u32>(display_extent_.height, 1u)
    };
    Extent2D rt_render_ext = rt_disp_ext;
    if (rt_active && has_world_) {
        rt_ctx_.begin_frame_slot(frame_slot);
        sync_pending_rt_vertices();
        rt_render_ext = resolve_rt_render_extent(rt_disp_ext);
        if (rt_ctx_.has_targets()) {
            const auto& cur_t = rt_ctx_.targets();
            if (cur_t.render_extent.width != rt_render_ext.width ||
                cur_t.render_extent.height != rt_render_ext.height ||
                cur_t.display_extent.width != rt_disp_ext.width ||
                cur_t.display_extent.height != rt_disp_ext.height) {
                destroy_rt_gbuffer_framebuffers();
            }
        }
        if (rt_ctx_.ensure_targets(rt_config_, rt_render_ext, rt_disp_ext)) {
            (void)rt_ctx_.record_acceleration_structure_builds(cmd, frame_slot);
            rt_world_rendered = record_rt_gbuffer_passes(
                cmd,
                frame_slot,
                input,
                rt_render_ext,
                aspect,
                rt_world_proj,
                rt_world_view,
                rt_world_eye,
                rt_world_forward,
                rt_world_up,
                rt_world_fov_y_rad,
                stats
            );
            if (rt_world_rendered) {
                record_rt_post_world_passes(
                    cmd,
                    frame_slot,
                    input,
                    rt_render_ext,
                    rt_disp_ext,
                    rt_world_proj,
                    rt_world_view,
                    rt_world_eye,
                    rt_world_forward,
                    rt_world_up,
                    rt_world_fov_y_rad,
                    aspect
                );
                rt_ctx_.record_image_layout_transition(
                    cmd,
                    rt_ctx_.mutable_targets().hudless_color,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_SHADER_WRITE_BIT,
                    VK_ACCESS_SHADER_READ_BIT
                );
            }
        }
    }

    std::array<VkClearValue, 2> clears{};
    const std::array<f32, 3> raw_clear = has_world_
        ? std::array<f32, 3>{0.14f, 0.19f, 0.27f}
        : std::array<f32, 3>{0.05f, 0.06f, 0.08f};
    clears[0].color = swapchain_is_srgb_
        ? VkClearColorValue{{srgb_channel_to_linear(raw_clear[0]), srgb_channel_to_linear(raw_clear[1]), srgb_channel_to_linear(raw_clear[2]), 1.0f}}
        : VkClearColorValue{{raw_clear[0], raw_clear[1], raw_clear[2], 1.0f}};
    clears[1].depthStencil = {1.0f, 0};

    VkRenderPassBeginInfo rp_begin{};
    rp_begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp_begin.renderPass = render_pass_;
    rp_begin.framebuffer = framebuffers_[image_index];
    rp_begin.renderArea = {{0, 0}, swapchain_extent_};
    rp_begin.clearValueCount = 2;
    rp_begin.pClearValues = clears.data();

    vkCmdBeginRenderPass(cmd, &rp_begin, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport{0.0f, 0.0f, static_cast<f32>(swapchain_extent_.width), static_cast<f32>(swapchain_extent_.height), 0.0f, 1.0f};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    VkRect2D scissor{{0, 0}, swapchain_extent_};
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    auto record_3d_scene = [&](
        const FrameInput& pass_input,
        f32 pass_aspect,
        u32 fx_slot,
        u8 active_view_mask
    ) {
        if (!has_world_ || world_pipeline_ == VK_NULL_HANDLE) {
            return;
        }
        const f32 hfov_43_rad = std::clamp(pass_input.fov_degrees, 50.0f, 130.0f) * math::kPi / 180.0f;
        const f32 fov_y_rad = 2.0f * std::atan(std::tan(hfov_43_rad * 0.5f) * 0.75f);
        const math::Mat4 proj = math::multiply(
            pre_rot,
            math::perspective_vk(fov_y_rad, pass_aspect, 4.0f, 16384.0f)
        );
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


        if (scene_fx_ubo_mapped_[fx_slot] != nullptr) {
            const SceneFxUniforms world_fx = build_scene_fx_uniforms(pass_input, false);
            std::memcpy(scene_fx_ubo_mapped_[fx_slot], &world_fx, sizeof(SceneFxUniforms));
        }

        const bool draw_skybox = has_skybox_ && pass_input.enable_skybox && skybox_pipeline_ != VK_NULL_HANDLE;
        const f32 srgb_bit = swapchain_is_srgb_ ? 4.0f : 0.0f;
        const f32 opaque_flags_y = (pass_input.fullbright_mode ? 1.0f : 0.0f) + srgb_bit;
        const f32 trans_flags_y = (pass_input.fullbright_mode ? 1.0f : 0.0f) + (pass_input.flashlight_on ? 2.0f : 0.0f) + srgb_bit;

        const VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &world_vb_[frame_slot], &offset);
        vkCmdBindIndexBuffer(cmd, world_ib_[frame_slot], 0, VK_INDEX_TYPE_UINT32);

        BspPushConstants pc{};
        std::memcpy(pc.view_proj, vp.m.data(), sizeof(pc.view_proj));
        pc.params[0] = pass_input.overbright_scale;
        pc.params[1] = opaque_flags_y;
        pc.params[2] = pass_input.time_seconds;
        pc.params[3] = pass_input.flashlight_on ? 1.0f : 0.0f;
        std::memcpy(pc.lightstyles, pass_input.lightstyles.data(), sizeof(pc.lightstyles));

        if (scene_fx_desc_sets_[fx_slot] != VK_NULL_HANDLE) {
            vkCmdBindDescriptorSets(
                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                1u, 1u, &scene_fx_desc_sets_[fx_slot], 0u, nullptr
            );
        }
        vkCmdPushConstants(
            cmd, world_pipeline_layout_,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0, sizeof(BspPushConstants), &pc
        );

        auto configure_translucent_pc = [&](BspPushConstants& dst_pc, const WorldBatchData& b, bool is_additive) {
            const bool is_trans_col = (b.render_mode == 1u);
            const bool has_rc = is_trans_col ||
                (std::abs(b.render_color.x - 1.0f) > 0.005f) ||
                (std::abs(b.render_color.y - 1.0f) > 0.005f) ||
                (std::abs(b.render_color.z - 1.0f) > 0.005f);
            dst_pc.params[1] = trans_flags_y +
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

        const std::size_t max_world_indices = world_ib_cpu_.empty()
            ? world_ib_capacity_
            : std::min(world_ib_cpu_.size(), world_ib_capacity_);

        auto draw_world_pass = [&](bool want_masked, VkPipeline pipe) {
            if (pipe == VK_NULL_HANDLE) return;
            bool bound = false;
            for (const auto& batch : world_batches_) {
                if ((batch.view_mask & active_view_mask) == 0u) continue;
                if (batch.blend_mode != 0u || batch.alpha_masked != want_masked) continue;
                if (draw_skybox && batch.is_sky) continue;
                if (batch.texture_index >= world_desc_sets_.size()) continue;
                if (batch.index_count == 0u ||
                    batch.first_index > max_world_indices ||
                    batch.index_count > max_world_indices - batch.first_index) {
                    continue;
                }
                if (!bound) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
                    bound = true;
                }
                vkCmdBindDescriptorSets(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                    0, 1, &world_desc_sets_[batch.texture_index], 0, nullptr
                );
                vkCmdDrawIndexed(cmd, batch.index_count, 1, batch.first_index, 0, 0);
                ++stats.draw_calls;
                ++stats.world_batches;
                stats.triangles += batch.index_count / 3u;
            }
        };
        draw_world_pass(false, world_pipeline_);
        draw_world_pass(true, (world_pipeline_alphatest_ != VK_NULL_HANDLE) ? world_pipeline_alphatest_ : world_pipeline_);

        const bool has_dyn_ents =
            dyn_ent_vertex_count_ > 0 && dyn_ent_vb_[frame_slot] != VK_NULL_HANDLE && dyn_ent_desc_set_ != VK_NULL_HANDLE;
        if (has_dyn_ents) {
            const VkPipeline opaque_dyn_pipe =
                (world_pipeline_nocull_ != VK_NULL_HANDLE) ? world_pipeline_nocull_ : world_pipeline_;
            const VkPipeline masked_dyn_pipe =
                (world_pipeline_alphatest_nocull_ != VK_NULL_HANDLE) ? world_pipeline_alphatest_nocull_ : opaque_dyn_pipe;
            vkCmdBindVertexBuffers(cmd, 0, 1, &dyn_ent_vb_[frame_slot], &offset);
            if (!dyn_ent_batches_.empty()) {
                VkPipeline bound_dyn_pipe = VK_NULL_HANDLE;
                for (const auto& db : dyn_ent_batches_) {
                    if ((db.view_mask & active_view_mask) == 0u) continue;
                    if (db.blend_mode != 0u) continue;
                    if (db.index_count == 0u ||
                        db.first_index > dyn_ent_vertex_count_ ||
                        db.index_count > dyn_ent_vertex_count_ - db.first_index) continue;
                    VkDescriptorSet ds = VK_NULL_HANDLE;
                    if (db.texture_index == 0xFFFFFFFFu) {
                        ds = dyn_ent_desc_set_;
                    } else if (db.texture_index < dyn_ent_model_desc_sets_.size()) {
                        ds = dyn_ent_model_desc_sets_[db.texture_index];
                    } else {
                        continue;
                    }
                    const VkPipeline target_pipe = db.alpha_masked ? masked_dyn_pipe : opaque_dyn_pipe;
                    if (target_pipe != bound_dyn_pipe) {
                        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipe);
                        bound_dyn_pipe = target_pipe;
                    }
                    vkCmdBindDescriptorSets(
                        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                        0, 1, &ds, 0, nullptr
                    );
                    vkCmdDraw(cmd, db.index_count, 1, db.first_index, 0);
                    ++stats.draw_calls;
                    ++stats.dyn_batches;
                    stats.triangles += db.index_count / 3u;
                }
            } else {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, opaque_dyn_pipe);
                vkCmdBindDescriptorSets(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                    0, 1, &dyn_ent_desc_set_, 0, nullptr
                );
                vkCmdDraw(cmd, dyn_ent_vertex_count_, 1, 0, 0);
                ++stats.draw_calls;
                ++stats.dyn_batches;
                stats.triangles += dyn_ent_vertex_count_ / 3u;
            }
        }

        if (draw_skybox) {
            math::Mat4 view_rot = view;
            view_rot.at(3, 0) = 0.0f;
            view_rot.at(3, 1) = 0.0f;
            view_rot.at(3, 2) = 0.0f;
            const math::Mat4 sky_vp = math::multiply(proj, view_rot);

            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skybox_pipeline_);
            vkCmdBindVertexBuffers(cmd, 0, 1, &skybox_vb_, &offset);

            SkyboxPushConstants spc{};
            std::memcpy(spc.view_proj_rot, sky_vp.m.data(), sizeof(spc.view_proj_rot));
            spc.params[0] = swapchain_is_srgb_ ? 1.0f : 0.0f;
            vkCmdPushConstants(
                cmd, skybox_pipeline_layout_,
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0, sizeof(spc), &spc
            );

            for (u32 face = 0; face < 6u; ++face) {
                vkCmdBindDescriptorSets(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skybox_pipeline_layout_,
                    0, 1, &skybox_desc_sets_[face], 0, nullptr
                );
                vkCmdDraw(cmd, 6u, 1u, face * 6u, 0u);
                ++stats.draw_calls;
                stats.triangles += 2u;
            }
        }

        if (world_pipeline_alpha_ != VK_NULL_HANDLE && world_pipeline_additive_ != VK_NULL_HANDLE) {
            const auto trans_order = sort_translucent_back_to_front(eye, world_batches_, active_view_mask);
            if (!trans_order.alpha_indices.empty() || !trans_order.additive_indices.empty()) {
                BspPushConstants trans_pc = pc;
                if (scene_fx_desc_sets_[fx_slot] != VK_NULL_HANDLE) {
                    vkCmdBindDescriptorSets(
                        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                        1u, 1u, &scene_fx_desc_sets_[fx_slot], 0u, nullptr
                    );
                }
                vkCmdBindVertexBuffers(cmd, 0, 1, &world_vb_[frame_slot], &offset);
                vkCmdBindIndexBuffer(cmd, world_ib_[frame_slot], 0, VK_INDEX_TYPE_UINT32);

                if (!trans_order.alpha_indices.empty()) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_alpha_);
                    for (const std::size_t bi : trans_order.alpha_indices) {
                        const auto& batch = world_batches_[bi];
                        if (batch.texture_index >= world_desc_sets_.size()) continue;
                        if (batch.index_count == 0u ||
                            batch.first_index > max_world_indices ||
                            batch.index_count > max_world_indices - batch.first_index) continue;
                        configure_translucent_pc(trans_pc, batch, false);
                        vkCmdPushConstants(
                            cmd, world_pipeline_layout_,
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                            0, sizeof(BspPushConstants), &trans_pc
                        );
                        vkCmdBindDescriptorSets(
                            cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                            0, 1, &world_desc_sets_[batch.texture_index], 0, nullptr
                        );
                        vkCmdDrawIndexed(cmd, batch.index_count, 1, batch.first_index, 0, 0);
                        ++stats.draw_calls;
                        ++stats.world_batches;
                        stats.triangles += batch.index_count / 3u;
                    }
                }

                if (!trans_order.additive_indices.empty()) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_additive_);
                    for (const std::size_t bi : trans_order.additive_indices) {
                        const auto& batch = world_batches_[bi];
                        if (batch.texture_index >= world_desc_sets_.size()) continue;
                        if (batch.index_count == 0u ||
                            batch.first_index > max_world_indices ||
                            batch.index_count > max_world_indices - batch.first_index) continue;
                        configure_translucent_pc(trans_pc, batch, true);
                        vkCmdPushConstants(
                            cmd, world_pipeline_layout_,
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                            0, sizeof(BspPushConstants), &trans_pc
                        );
                        vkCmdBindDescriptorSets(
                            cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                            0, 1, &world_desc_sets_[batch.texture_index], 0, nullptr
                        );
                        vkCmdDrawIndexed(cmd, batch.index_count, 1, batch.first_index, 0, 0);
                        ++stats.draw_calls;
                        ++stats.world_batches;
                        stats.triangles += batch.index_count / 3u;
                    }
                }
            }

            if (has_dyn_ents && !dyn_ent_batches_.empty()) {
                const auto dyn_trans = sort_translucent_back_to_front(eye, dyn_ent_batches_, active_view_mask);
                if (!dyn_trans.alpha_indices.empty() || !dyn_trans.additive_indices.empty()) {
                    BspPushConstants dyn_pc = pc;
                    if (scene_fx_desc_sets_[fx_slot] != VK_NULL_HANDLE) {
                        vkCmdBindDescriptorSets(
                            cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                            1u, 1u, &scene_fx_desc_sets_[fx_slot], 0u, nullptr
                        );
                    }
                    vkCmdBindVertexBuffers(cmd, 0, 1, &dyn_ent_vb_[frame_slot], &offset);

                    auto draw_dyn_blended = [&](const std::vector<std::size_t>& order, VkPipeline pipe, bool is_add) {
                        if (order.empty() || pipe == VK_NULL_HANDLE) return;
                        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
                        for (const std::size_t bi : order) {
                            const auto& db = dyn_ent_batches_[bi];
                            if (db.index_count == 0u ||
                                db.first_index > dyn_ent_vertex_count_ ||
                                db.index_count > dyn_ent_vertex_count_ - db.first_index) continue;
                            VkDescriptorSet ds = VK_NULL_HANDLE;
                            if (db.texture_index == 0xFFFFFFFFu) {
                                ds = dyn_ent_desc_set_;
                            } else if (db.texture_index < dyn_ent_model_desc_sets_.size()) {
                                ds = dyn_ent_model_desc_sets_[db.texture_index];
                            } else {
                                continue;
                            }
                            configure_translucent_pc(dyn_pc, db, is_add);
                            vkCmdPushConstants(
                                cmd, world_pipeline_layout_,
                                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                0, sizeof(BspPushConstants), &dyn_pc
                            );
                            vkCmdBindDescriptorSets(
                                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                                0, 1, &ds, 0, nullptr
                            );
                            vkCmdDraw(cmd, db.index_count, 1, db.first_index, 0);
                            ++stats.draw_calls;
                            ++stats.dyn_batches;
                            stats.triangles += db.index_count / 3u;
                        }
                    };
                    draw_dyn_blended(dyn_trans.alpha_indices, world_pipeline_alpha_, false);
                    draw_dyn_blended(dyn_trans.additive_indices, world_pipeline_additive_, true);
                }
            }
        }

        if (decal_vertex_count_ > 0u && decal_vb_[frame_slot] != VK_NULL_HANDLE &&
            decal_desc_set_ != VK_NULL_HANDLE && world_pipeline_alpha_ != VK_NULL_HANDLE) {
            if (scene_fx_desc_sets_[fx_slot] != VK_NULL_HANDLE) {
                vkCmdBindDescriptorSets(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                    1u, 1u, &scene_fx_desc_sets_[fx_slot], 0u, nullptr
                );
            }
            vkCmdBindPipeline(
                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                (decal_pipeline_ != VK_NULL_HANDLE) ? decal_pipeline_ : world_pipeline_alpha_
            );
            vkCmdBindVertexBuffers(cmd, 0, 1, &decal_vb_[frame_slot], &offset);
            BspPushConstants decal_pc = pc;
            decal_pc.params[0] = 1.0f;
            decal_pc.params[1] = trans_flags_y;
            decal_pc.params[3] = 1.0f;
            vkCmdPushConstants(
                cmd, world_pipeline_layout_,
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0, sizeof(BspPushConstants), &decal_pc
            );
            vkCmdBindDescriptorSets(
                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                0, 1, &decal_desc_set_, 0, nullptr
            );
            vkCmdDraw(cmd, decal_vertex_count_, 1u, 0u, 0u);
            ++stats.draw_calls;
            stats.triangles += decal_vertex_count_ / 3u;
        }

        // Pass 3: Camera-Facing Blended SPR v2 Sprites + Dynamic Impact Sparks
        const bool has_static_sprites = !sprite_batches_.empty() && sprite_vb_ != VK_NULL_HANDLE;
        const bool has_dyn_sprites = dyn_sprite_vertex_count_ > 0u &&
                                     dyn_sprite_vb_[frame_slot] != VK_NULL_HANDLE &&
                                     dyn_sprite_desc_set_ != VK_NULL_HANDLE;
        if ((has_static_sprites || has_dyn_sprites) && sprite_pipeline_additive_ != VK_NULL_HANDLE) {
            const Vec3 cam_right = math::normalize(math::cross(forward, rolled_up));
            const Vec3 cam_up = math::normalize(math::cross(cam_right, forward));

            SpritePushConstants spc{};
            std::memcpy(spc.view_proj, vp.m.data(), sizeof(spc.view_proj));
            spc.cam_right[0] = cam_right.x; spc.cam_right[1] = cam_right.y; spc.cam_right[2] = cam_right.z;
            spc.cam_right[3] = swapchain_is_srgb_ ? 1.0f : 0.0f;
            spc.cam_up[0] = cam_up.x;       spc.cam_up[1] = cam_up.y;       spc.cam_up[2] = cam_up.z;

            if (has_static_sprites) {
                vkCmdBindVertexBuffers(cmd, 0, 1, &sprite_vb_, &offset);
                for (const auto& sb : sprite_batches_) {
                    if (sb.texture_index >= sprite_desc_sets_.size()) continue;
                    vkCmdBindPipeline(
                        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                        sb.additive ? sprite_pipeline_additive_ : sprite_pipeline_alpha_
                    );
                    vkCmdPushConstants(
                        cmd, sprite_pipeline_layout_,
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                        0, sizeof(spc), &spc
                    );
                    vkCmdBindDescriptorSets(
                        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sprite_pipeline_layout_,
                        0, 1, &sprite_desc_sets_[sb.texture_index], 0, nullptr
                    );
                    vkCmdDraw(cmd, sb.vertex_count, 1, sb.first_vertex, 0);
                    ++stats.draw_calls;
                    stats.triangles += sb.vertex_count / 3u;
                }
            }

            if (has_dyn_sprites) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sprite_pipeline_additive_);
                vkCmdBindVertexBuffers(cmd, 0, 1, &dyn_sprite_vb_[frame_slot], &offset);
                vkCmdPushConstants(
                    cmd, sprite_pipeline_layout_,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0, sizeof(spc), &spc
                );
                vkCmdBindDescriptorSets(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sprite_pipeline_layout_,
                    0, 1, &dyn_sprite_desc_set_, 0, nullptr
                );
                vkCmdDraw(cmd, dyn_sprite_vertex_count_, 1u, 0u, 0u);
                ++stats.draw_calls;
                stats.triangles += dyn_sprite_vertex_count_ / 3u;
            }
        }
    };

    // Main 3D Gameplay Viewport: pre-rotated RT HudlessColor quad when RT rendered, else classic raster
    if (rt_world_rendered) {
        record_rt_hudless_swapchain_quad(cmd, pre_rot, stats);
    } else {
        record_3d_scene(input, aspect, frame_slot * 3u + 0u, kViewMaskMain);
    }

    // Pass 3.5: First-Person 3D Weapon Viewmodel (Cleared Tile Depth so gun never clips walls!)
    if (has_world_ && input.draw_viewmodel && has_viewmodel_ && world_pipeline_ != VK_NULL_HANDLE && !vm_batches_.empty()) {
        VkClearAttachment depth_clear{};
        depth_clear.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        depth_clear.clearValue.depthStencil = {1.0f, 0};
        VkClearRect clear_rect{};
        clear_rect.rect = {{0, 0}, swapchain_extent_};
        clear_rect.baseArrayLayer = 0;
        clear_rect.layerCount = 1;
        vkCmdClearAttachments(cmd, 1, &depth_clear, 1, &clear_rect);

        const u32 vm_fx_slot = frame_slot * 3u + 1u;
        if (scene_fx_ubo_mapped_[vm_fx_slot] != nullptr) {
            const SceneFxUniforms vm_fx = build_scene_fx_uniforms(input, true);
            std::memcpy(scene_fx_ubo_mapped_[vm_fx_slot], &vm_fx, sizeof(SceneFxUniforms));
        }
        if (scene_fx_desc_sets_[vm_fx_slot] != VK_NULL_HANDLE) {
            vkCmdBindDescriptorSets(
                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                1u, 1u, &scene_fx_desc_sets_[vm_fx_slot], 0u, nullptr
            );
        }
        const f32 clamped_fov = std::clamp(input.viewmodel_fov_degrees, 30.0f, 120.0f);
        const f32 vm_fov_y = clamped_fov * math::kPi / 180.0f;
        math::Mat4 raw_vm_proj = math::perspective_vk(vm_fov_y, aspect, 0.5f, 512.0f);
        if (input.viewmodel_mirror_x) {
            raw_vm_proj.at(0, 0) = -raw_vm_proj.at(0, 0);
        }
        const math::Mat4 vm_proj = math::multiply(pre_rot, raw_vm_proj);
        const f32 sc = std::clamp(input.viewmodel_scale, 0.05f, 5.0f);
        math::Mat4 vm_scale_m{};
        vm_scale_m.at(0, 0) = sc;
        vm_scale_m.at(1, 1) = sc;
        vm_scale_m.at(2, 2) = sc;
        math::Mat4 vm_rot = math::multiply(
            math::rotate_z(input.viewmodel_euler_radians.z),
            math::multiply(
                math::rotate_y(input.viewmodel_euler_radians.y),
                math::rotate_x(input.viewmodel_euler_radians.x + input.viewmodel_pitch_kick)
            )
        );
        math::Mat4 vm_model = math::multiply(
            math::translate(input.viewmodel_offset),
            math::multiply(vm_rot, vm_scale_m)
        );
        const math::Mat4 vm_mvp = math::multiply(vm_proj, vm_model);

        BspPushConstants vmpc{};
        std::memcpy(vmpc.view_proj, vm_mvp.m.data(), sizeof(vmpc.view_proj));
        vmpc.params[0] = 1.0f;
        vmpc.params[1] = swapchain_is_srgb_ ? 4.0f : 0.0f;
        vmpc.params[2] = input.time_seconds;
        vmpc.params[3] = input.muzzle_flash ? -1.0f : 0.0f;
        std::memcpy(vmpc.lightstyles, input.lightstyles.data(), sizeof(vmpc.lightstyles));

        const VkPipeline default_vm_pipe =
            (world_pipeline_nocull_ != VK_NULL_HANDLE) ? world_pipeline_nocull_ : world_pipeline_;
        const VkPipeline masked_vm_pipe =
            (world_pipeline_alphatest_nocull_ != VK_NULL_HANDLE) ? world_pipeline_alphatest_nocull_ : default_vm_pipe;
        const VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &vm_vb_[frame_slot], &offset);
        vkCmdBindIndexBuffer(cmd, vm_ib_, 0, VK_INDEX_TYPE_UINT32);

        VkPipeline bound_vm_pipe = VK_NULL_HANDLE;
        f32 last_vm_w = 0.0f;
        bool vm_pc_pushed = false;
        const f32 opaque_vm_w = input.muzzle_flash ? -1.0f : 0.0f;
        for (const auto& vb : vm_batches_) {
            if (vb.texture_index >= vm_desc_sets_.size() ||
                vb.index_count == 0u ||
                vb.first_index > vm_index_count_ ||
                vb.index_count > vm_index_count_ - vb.first_index) continue;
            VkPipeline target_pipe = vb.alpha_masked ? masked_vm_pipe : default_vm_pipe;
            f32 target_w = opaque_vm_w;
            if (vb.blend_mode == 1u && world_pipeline_alpha_ != VK_NULL_HANDLE) {
                target_pipe = world_pipeline_alpha_;
                target_w = vb.alpha;
            } else if (vb.blend_mode == 2u && world_pipeline_additive_ != VK_NULL_HANDLE) {
                target_pipe = world_pipeline_additive_;
                target_w = vb.alpha;
            }
            if (target_pipe != bound_vm_pipe) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipe);
                bound_vm_pipe = target_pipe;
            }
            if (!vm_pc_pushed || target_w != last_vm_w) {
                vmpc.params[3] = target_w;
                vkCmdPushConstants(
                    cmd, world_pipeline_layout_,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0, sizeof(BspPushConstants), &vmpc
                );
                last_vm_w = target_w;
                vm_pc_pushed = true;
            }
            vkCmdBindDescriptorSets(
                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                0, 1, &vm_desc_sets_[vb.texture_index], 0, nullptr
            );
            vkCmdDrawIndexed(cmd, vb.index_count, 1, vb.first_index, 0, 0);
            ++stats.draw_calls;
            stats.triangles += vb.index_count / 3u;
        }
    }

    // Pass 3.75: Live Picture-in-Picture (PiP) Bot Camera Sub-Viewport (kViewMaskPip)
    if (has_world_ && world_pipeline_ != VK_NULL_HANDLE && input.pip_camera.enabled) {
        const u32 disp_wu = std::max<u32>(display_extent_.width, 1u);
        const u32 disp_hu = std::max<u32>(display_extent_.height, 1u);
        const u32 lx = std::min(input.pip_camera.rect_x, disp_wu);
        const u32 ly = std::min(input.pip_camera.rect_y, disp_hu);
        const u32 lw = std::min(input.pip_camera.rect_w, disp_wu - lx);
        const u32 lh = std::min(input.pip_camera.rect_h, disp_hu - ly);
        if (lw >= 16u && lh >= 16u) {
            u32 px = lx;
            u32 py = ly;
            u32 pw = lw;
            u32 ph = lh;
            if (pre_transform_ == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR) {
                px = swapchain_extent_.width - std::min(swapchain_extent_.width, ly + lh);
                py = lx;
                pw = lh;
                ph = lw;
            } else if (pre_transform_ == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR) {
                px = swapchain_extent_.width - std::min(swapchain_extent_.width, lx + lw);
                py = swapchain_extent_.height - std::min(swapchain_extent_.height, ly + lh);
            } else if (pre_transform_ == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR) {
                px = ly;
                py = swapchain_extent_.height - std::min(swapchain_extent_.height, lx + lw);
                pw = lh;
                ph = lw;
            }
            px = std::min(px, swapchain_extent_.width);
            py = std::min(py, swapchain_extent_.height);
            pw = std::min(pw, swapchain_extent_.width - px);
            ph = std::min(ph, swapchain_extent_.height - py);

            if (pw >= 16u && ph >= 16u) {
                VkRect2D pip_rect{
                    {static_cast<i32>(px), static_cast<i32>(py)},
                    {pw, ph}
                };
                std::array<VkClearAttachment, 2> pip_clears{};
                pip_clears[0].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                pip_clears[0].colorAttachment = 0u;
                pip_clears[0].clearValue = clears[0];
                pip_clears[1].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
                pip_clears[1].clearValue.depthStencil = {1.0f, 0u};

                VkClearRect pip_clear_rect{};
                pip_clear_rect.rect = pip_rect;
                pip_clear_rect.baseArrayLayer = 0u;
                pip_clear_rect.layerCount = 1u;
                vkCmdClearAttachments(cmd, 2u, pip_clears.data(), 1u, &pip_clear_rect);

                VkViewport pip_vp{
                    static_cast<f32>(px),
                    static_cast<f32>(py),
                    static_cast<f32>(pw),
                    static_cast<f32>(ph),
                    0.0f,
                    1.0f
                };
                vkCmdSetViewport(cmd, 0u, 1u, &pip_vp);
                vkCmdSetScissor(cmd, 0u, 1u, &pip_rect);

                FrameInput pip_in = input;
                pip_in.camera_position = input.pip_camera.camera_position;
                pip_in.camera_yaw = input.pip_camera.camera_yaw;
                pip_in.camera_pitch = input.pip_camera.camera_pitch;
                pip_in.camera_roll = input.pip_camera.camera_roll;
                pip_in.fov_degrees = input.pip_camera.fov_degrees;
                pip_in.flashlight_on = false;
                pip_in.nightvision_on = false;
                pip_in.underwater_warp = false;

                const f32 pip_aspect = static_cast<f32>(lw) / static_cast<f32>(lh);
                record_3d_scene(pip_in, pip_aspect, frame_slot * 3u + 2u, kViewMaskPip);

                vkCmdSetViewport(cmd, 0u, 1u, &viewport);
                vkCmdSetScissor(cmd, 0u, 1u, &scissor);
            }
        }
    }

    // Pass 4: 2D Orthographic HUD & Multi-Texture UI Overlay (Pre-Rotation Aware!)
    if (hud_vertex_count_ > 0 && hud_pipeline_ != VK_NULL_HANDLE &&
        hud_vb_[frame_slot] != VK_NULL_HANDLE && ui_desc_sets_[0] != VK_NULL_HANDLE) {
        math::Mat4 ortho{};
        ortho.m.fill(0.0f);
        ortho.at(0, 0) = 2.0f / disp_w;
        ortho.at(1, 1) = 2.0f / disp_h;
        ortho.at(2, 2) = 1.0f;
        ortho.at(3, 0) = -1.0f;
        ortho.at(3, 1) = -1.0f;
        ortho.at(3, 3) = 1.0f;
        const math::Mat4 ortho_rot = math::multiply(pre_rot, ortho);

        HudPushConstants hpc{};
        std::memcpy(hpc.ortho_pre_rot, ortho_rot.m.data(), sizeof(hpc.ortho_pre_rot));
        hpc.params[0] = swapchain_is_srgb_ ? 1.0f : 0.0f;

        const VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &hud_vb_[frame_slot], &offset);
        vkCmdPushConstants(
            cmd, hud_pipeline_layout_,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0, sizeof(hpc), &hpc
        );

        if (hud_batches_.empty()) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, hud_pipeline_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, hud_pipeline_layout_, 0, 1, &ui_desc_sets_[0], 0, nullptr);
            vkCmdDraw(cmd, hud_vertex_count_, 1, 0, 0);
            ++stats.draw_calls;
            stats.triangles += hud_vertex_count_ / 3u;
        } else {
            VkPipeline bound_pipeline = VK_NULL_HANDLE;
            VkDescriptorSet bound_desc = VK_NULL_HANDLE;
            int bound_additive = -1;
            bool active_clip = false;
            u32 last_cx = 0u, last_cy = 0u, last_cw = 0u, last_ch = 0u;
            const u32 disp_wu = static_cast<u32>(std::max(1.0f, disp_w));
            const u32 disp_hu = static_cast<u32>(std::max(1.0f, disp_h));

            for (const auto& batch : hud_batches_) {
                if (batch.first_vertex >= hud_vertex_count_ || batch.vertex_count == 0u) {
                    continue;
                }
                const u32 max_count = hud_vertex_count_ - batch.first_vertex;
                const u32 count = std::min(batch.vertex_count, max_count);
                if (count == 0u) {
                    continue;
                }

                if (batch.has_clip) {
                    const u32 lx = std::min(batch.clip_x, disp_wu);
                    const u32 ly = std::min(batch.clip_y, disp_hu);
                    const u32 lw = std::min(batch.clip_w, disp_wu - lx);
                    const u32 lh = std::min(batch.clip_h, disp_hu - ly);
                    if (lw == 0u || lh == 0u) {
                        continue;
                    }
                    if (!active_clip || lx != last_cx || ly != last_cy || lw != last_cw || lh != last_ch) {
                        u32 px = lx, py = ly, pw = lw, ph = lh;
                        if (pre_transform_ == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR) {
                            px = swapchain_extent_.width - std::min(swapchain_extent_.width, ly + lh);
                            py = lx; pw = lh; ph = lw;
                        } else if (pre_transform_ == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR) {
                            px = swapchain_extent_.width - std::min(swapchain_extent_.width, lx + lw);
                            py = swapchain_extent_.height - std::min(swapchain_extent_.height, ly + lh);
                        } else if (pre_transform_ == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR) {
                            px = ly;
                            py = swapchain_extent_.height - std::min(swapchain_extent_.height, lx + lw);
                            pw = lh; ph = lw;
                        }
                        px = std::min(px, swapchain_extent_.width);
                        py = std::min(py, swapchain_extent_.height);
                        pw = std::min(pw, swapchain_extent_.width - px);
                        ph = std::min(ph, swapchain_extent_.height - py);
                        if (pw == 0u || ph == 0u) {
                            continue;
                        }
                        const VkRect2D clip_sc{{static_cast<i32>(px), static_cast<i32>(py)}, {pw, ph}};
                        vkCmdSetScissor(cmd, 0u, 1u, &clip_sc);
                        active_clip = true;
                        last_cx = lx; last_cy = ly; last_cw = lw; last_ch = lh;
                    }
                } else if (active_clip) {
                    vkCmdSetScissor(cmd, 0u, 1u, &scissor);
                    active_clip = false;
                }

                const bool use_add = (batch.additive && hud_additive_pipeline_ != VK_NULL_HANDLE);
                const VkPipeline target_pipeline = use_add ? hud_additive_pipeline_ : hud_pipeline_;
                if (target_pipeline != bound_pipeline) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipeline);
                    bound_pipeline = target_pipeline;
                }
                const int want_add_flag = use_add ? 1 : 0;
                if (want_add_flag != bound_additive) {
                    hpc.params[1] = use_add ? 1.0f : 0.0f;
                    vkCmdPushConstants(
                        cmd, hud_pipeline_layout_,
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                        0, sizeof(hpc), &hpc
                    );
                    bound_additive = want_add_flag;
                }

                const std::size_t raw_slot = static_cast<std::size_t>(batch.texture);
                VkDescriptorSet target_desc =
                    (raw_slot < kUiTextureSlotCount && ui_desc_sets_[raw_slot] != VK_NULL_HANDLE)
                        ? ui_desc_sets_[raw_slot]
                        : ui_desc_sets_[0];
                if (target_desc != bound_desc) {
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, hud_pipeline_layout_, 0, 1, &target_desc, 0, nullptr);
                    bound_desc = target_desc;
                }

                vkCmdDraw(cmd, count, 1, batch.first_vertex, 0);
                ++stats.draw_calls;
                stats.triangles += count / 3u;
            }
            if (active_clip) {
                vkCmdSetScissor(cmd, 0u, 1u, &scissor);
            }
        }
    }

    vkCmdEndRenderPass(cmd);

    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        return false;
    }
    last_frame_stats_ = stats;
    return true;
}

void VulkanDevice::record_rt_post_world_passes(
    VkCommandBuffer cmd,
    u32 frame_slot,
    const FrameInput& input,
    Extent2D render_extent,
    Extent2D display_extent,
    const math::Mat4& proj_unjittered,
    const math::Mat4& view,
    const Vec3& eye,
    const Vec3& forward,
    const Vec3& rolled_up,
    f32 fov_y_rad,
    f32 aspect
) {
    constexpr f32 kNear = 4.0f;
    constexpr f32 kFar = 16384.0f;

    const math::Mat4 cur_vp = math::multiply(proj_unjittered, view);
    const math::Mat4 inv_vp = invert_mat4(cur_vp);
    const bool reset_hist = temporal_reset_pending_ || !has_prev_vp_;
    const math::Mat4 prev_vp_use = reset_hist ? cur_vp : prev_vp_unjittered_;
    const u32 jitter_phases = compute_jitter_phase_count(render_extent.width, display_extent.width);
    const Vec2 jitter_px = halton_jitter_pixels(total_frame_counter_, jitter_phases);

    vk::VkRtDispatchParams dp{};
    dp.view_proj = cur_vp;
    dp.inv_view_proj = inv_vp;
    dp.prev_view_proj = prev_vp_use;
    dp.camera_pos_yup = eye;
    dp.camera_fwd_yup = math::normalize(forward);
    dp.camera_near = kNear;
    dp.camera_far = kFar;
    dp.jitter_pixels = jitter_px;
    dp.time_seconds = input.time_seconds;
    dp.pre_exposure = rt_config_.pre_exposure;
    dp.overbright_scale = input.overbright_scale;
    dp.gamma = input.gamma;
    dp.brightness = input.brightness;
    dp.fog = input.fog;
    dp.nightvision_on = input.nightvision_on;
    dp.lightstyles = input.lightstyles;
    dp.frame_index = total_frame_counter_;
    dp.output_srgb = true;

    const auto sel = upscalers::UpscalerRegistry::resolve_selection(rt_config_, info_.rt_caps);
    const bool expect_ai_denoiser = sel.svgf_bypassed_for_ai_denoiser;
    const bool expect_upscaler = (sel.effective_upscaler != UpscalerBackend::Off);

    // 1. Dispatch inline RayQuery Lighting + Built-in SVGF (strictly bypassed when DLSS-RR / FSR-RR active)
    //    + Linear HDR / HudlessColor Composite so all targets are populated & transitioned before vendor plugins.
    (void)rt_ctx_.record_rt_passes(cmd, frame_slot, rt_config_, dp, expect_ai_denoiser, expect_upscaler);

    // 2. Optional Vendor AI Denoiser / Upscaler / Frame Gen pass (Streamline / FidelityFX when DLLs present).
    dlss_nr_last_frame_active_ = false;
    if (upscalers_ &&
        (expect_ai_denoiser || expect_upscaler || sel.effective_frame_gen != FrameGenMode::Off)) {
        const Vec3 cur_fwd = math::normalize(forward);
        const Vec3 cur_right = math::normalize(math::cross(cur_fwd, rolled_up));
        const Vec3 cur_up = math::normalize(math::cross(cur_right, cur_fwd));
        const vk::VkRtTargets& t = rt_ctx_.targets();

        upscalers::AdapterFrameInputs ai_in{};
        ai_in.render_extent = render_extent;
        ai_in.display_extent = display_extent;
        ai_in.frame_index = total_frame_counter_;
        ai_in.pre_exposure = rt_config_.pre_exposure;
        ai_in.jitter_pixels = jitter_px;
        ai_in.reset_history = reset_hist;
        ai_in.is_hdr_input = true;
        ai_in.proj = proj_unjittered;
        ai_in.inv_proj = invert_mat4(proj_unjittered);
        ai_in.view = view;
        ai_in.clip_to_prev_clip = reset_hist ? math::Mat4{} : math::multiply(prev_vp_use, inv_vp);
        ai_in.prev_clip_to_clip = reset_hist ? math::Mat4{} : invert_mat4(ai_in.clip_to_prev_clip);
        ai_in.camera_pos = eye;
        ai_in.camera_fwd = cur_fwd;
        ai_in.camera_right = cur_right;
        ai_in.camera_up = cur_up;
        ai_in.camera_near = kNear;
        ai_in.camera_far = kFar;
        ai_in.camera_fov_y_radians = fov_y_rad;
        ai_in.camera_aspect = aspect;
        ai_in.native_cmd_list = vk_handle_to_void_ptr(cmd);
        ai_in.color_input = vk_handle_to_void_ptr(t.scene_color_hdr.image);
        ai_in.color_output = vk_handle_to_void_ptr(t.upscaled_color_hdr.image);
        ai_in.depth_hw = vk_handle_to_void_ptr(t.depth_hw.image);
        ai_in.linear_depth = vk_handle_to_void_ptr(t.linear_depth.image);
        ai_in.motion_vectors = vk_handle_to_void_ptr(t.motion_vectors.image);
        ai_in.world_normal_roughness = vk_handle_to_void_ptr(t.world_normal_roughness.image);
        ai_in.diffuse_albedo = vk_handle_to_void_ptr(t.diffuse_albedo.image);
        ai_in.specular_albedo = vk_handle_to_void_ptr(t.specular_albedo.image);
        ai_in.specular_hit_distance = vk_handle_to_void_ptr(t.specular_hit_distance.image);
        ai_in.reactive_mask = vk_handle_to_void_ptr(t.reactive_mask.image);
        ai_in.transparency_mask = vk_handle_to_void_ptr(t.transparency_mask.image);
        ai_in.hudless_color = vk_handle_to_void_ptr(t.hudless_color.image);

        const auto eval = upscalers_->evaluate(rt_config_, info_.rt_caps, ai_in);
        dlss_nr_last_frame_active_ =
            eval.upscaler_executed && sel.effective_upscaler == UpscalerBackend::DlssNeuralRender;
    }

    prev_vp_unjittered_ = cur_vp;
    has_prev_vp_ = true;
}

} // namespace gsr::rhi::vk_detail

#endif
