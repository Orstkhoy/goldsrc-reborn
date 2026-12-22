#include "vulkan/vk_device_internal.hpp"

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN

#if defined(GSR_HAS_SHADERS) && GSR_HAS_SHADERS
#include "bsp_world_vert_spv.hpp"
#include "rt_gbuffer_alphatest_frag_spv.hpp"
#include "rt_gbuffer_finalize_frag_spv.hpp"
#include "rt_gbuffer_finalize_vert_spv.hpp"
#include "rt_gbuffer_skybox_frag_spv.hpp"
#include "rt_gbuffer_trans_frag_spv.hpp"
#include "rt_gbuffer_world_frag_spv.hpp"
#include "skybox_vert_spv.hpp"
#include "sprite_frag_spv.hpp"
#include "sprite_vert_spv.hpp"
#endif

namespace gsr::rhi::vk_detail {

namespace {

struct RtGuideFinalizePushConstants {
    f32 cur_to_prev_clip[16]{};
    f32 params[4]{};
    f32 render_dims[4]{};
};
static_assert(
    sizeof(RtGuideFinalizePushConstants) == 96u && sizeof(RtGuideFinalizePushConstants) <= 128u,
    "RtGuideFinalizePushConstants must stay <= 128 bytes for mobile Vulkan"
);

} // namespace

void VulkanDevice::destroy_rt_gbuffer_framebuffers() {
    if (device_ == VK_NULL_HANDLE) return;
    if (rt_gbuf_.finalize_framebuffer != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(device_, rt_gbuf_.finalize_framebuffer, nullptr);
        rt_gbuf_.finalize_framebuffer = VK_NULL_HANDLE;
    }
    if (rt_gbuf_.geom_framebuffer != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(device_, rt_gbuf_.geom_framebuffer, nullptr);
        rt_gbuf_.geom_framebuffer = VK_NULL_HANDLE;
    }
    rt_gbuf_.fb_extent = {};
    rt_gbuf_.bound_depth_view = VK_NULL_HANDLE;
    rt_gbuf_.bound_classic_view = VK_NULL_HANDLE;
    rt_gbuf_.bound_hudless_view = VK_NULL_HANDLE;
}

void VulkanDevice::destroy_rt_gbuffer_pass_resources() {
    if (device_ == VK_NULL_HANDLE) {
        rt_gbuf_ = {};
        return;
    }
    destroy_rt_gbuffer_framebuffers();

    auto destroy_pipe = [&](VkPipeline& p) {
        if (p != VK_NULL_HANDLE) {
            vkDestroyPipeline(device_, p, nullptr);
            p = VK_NULL_HANDLE;
        }
    };
    destroy_pipe(rt_gbuf_.finalize_pipeline);
    destroy_pipe(rt_gbuf_.sprite_additive);
    destroy_pipe(rt_gbuf_.sprite_alpha);
    destroy_pipe(rt_gbuf_.skybox);
    destroy_pipe(rt_gbuf_.decal);
    destroy_pipe(rt_gbuf_.world_additive);
    destroy_pipe(rt_gbuf_.world_alpha);
    destroy_pipe(rt_gbuf_.world_alphatest_nocull);
    destroy_pipe(rt_gbuf_.world_alphatest);
    destroy_pipe(rt_gbuf_.world_opaque_nocull);
    destroy_pipe(rt_gbuf_.world_opaque);

    if (rt_gbuf_.finalize_pipeline_layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device_, rt_gbuf_.finalize_pipeline_layout, nullptr);
        rt_gbuf_.finalize_pipeline_layout = VK_NULL_HANDLE;
    }
    if (rt_gbuf_.desc_pool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, rt_gbuf_.desc_pool, nullptr);
        rt_gbuf_.desc_pool = VK_NULL_HANDLE;
    }
    rt_gbuf_.finalize_desc_set = VK_NULL_HANDLE;
    rt_gbuf_.hudless_quad_desc_set = VK_NULL_HANDLE;

    if (rt_gbuf_.finalize_desc_layout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device_, rt_gbuf_.finalize_desc_layout, nullptr);
        rt_gbuf_.finalize_desc_layout = VK_NULL_HANDLE;
    }
    if (rt_gbuf_.hudless_quad_vb != VK_NULL_HANDLE) {
        vkDestroyBuffer(device_, rt_gbuf_.hudless_quad_vb, nullptr);
        rt_gbuf_.hudless_quad_vb = VK_NULL_HANDLE;
    }
    if (rt_gbuf_.hudless_quad_vb_mem != VK_NULL_HANDLE) {
        vkFreeMemory(device_, rt_gbuf_.hudless_quad_vb_mem, nullptr);
        rt_gbuf_.hudless_quad_vb_mem = VK_NULL_HANDLE;
    }
    if (rt_gbuf_.finalize_render_pass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(device_, rt_gbuf_.finalize_render_pass, nullptr);
        rt_gbuf_.finalize_render_pass = VK_NULL_HANDLE;
    }
    if (rt_gbuf_.geom_render_pass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(device_, rt_gbuf_.geom_render_pass, nullptr);
        rt_gbuf_.geom_render_pass = VK_NULL_HANDLE;
    }
}

bool VulkanDevice::ensure_rt_gbuffer_pass_resources() {
#if defined(GSR_HAS_SHADERS) && GSR_HAS_SHADERS
    if (rt_gbuf_.geom_render_pass != VK_NULL_HANDLE &&
        rt_gbuf_.finalize_render_pass != VK_NULL_HANDLE &&
        rt_gbuf_.world_opaque != VK_NULL_HANDLE &&
        rt_gbuf_.finalize_pipeline != VK_NULL_HANDLE &&
        rt_gbuf_.hudless_quad_vb != VK_NULL_HANDLE) {
        return true;
    }
    if (device_ == VK_NULL_HANDLE ||
        world_pipeline_layout_ == VK_NULL_HANDLE ||
        skybox_pipeline_layout_ == VK_NULL_HANDLE ||
        sprite_pipeline_layout_ == VK_NULL_HANDLE ||
        single_tex_desc_layout_ == VK_NULL_HANDLE) {
        return false;
    }

    // 1. Pass 1 RenderPass: 4 Color MRTs (RGBA16F) + 1 Depth (D32_SFLOAT) — <= 4 color attachments for mobile TBDR GPUs.
    {
        std::array<VkAttachmentDescription, 5> atts{};
        for (u32 i = 0u; i < 4u; ++i) {
            atts[i].format = VK_FORMAT_R16G16B16A16_SFLOAT;
            atts[i].samples = VK_SAMPLE_COUNT_1_BIT;
            atts[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            atts[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            atts[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            atts[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            atts[i].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            atts[i].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        atts[4].format = VK_FORMAT_D32_SFLOAT;
        atts[4].samples = VK_SAMPLE_COUNT_1_BIT;
        atts[4].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        atts[4].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        atts[4].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        atts[4].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        atts[4].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        atts[4].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        std::array<VkAttachmentReference, 4> color_refs = {{
            {0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
            {1u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
            {2u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
            {3u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}
        }};
        VkAttachmentReference depth_ref{4u, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = static_cast<u32>(color_refs.size());
        subpass.pColorAttachments = color_refs.data();
        subpass.pDepthStencilAttachment = &depth_ref;

        std::array<VkSubpassDependency, 2> deps{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0u;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                               VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

        deps[1].srcSubpass = 0u;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        VkRenderPassCreateInfo rp_ci{};
        rp_ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rp_ci.attachmentCount = static_cast<u32>(atts.size());
        rp_ci.pAttachments = atts.data();
        rp_ci.subpassCount = 1u;
        rp_ci.pSubpasses = &subpass;
        rp_ci.dependencyCount = static_cast<u32>(deps.size());
        rp_ci.pDependencies = deps.data();

        if (vkCreateRenderPass(device_, &rp_ci, nullptr, &rt_gbuf_.geom_render_pass) != VK_SUCCESS) {
            destroy_rt_gbuffer_pass_resources();
            return false;
        }
    }

    // 2. Pass 2 RenderPass: 4 Guide MRTs (R32F linear_depth, RG16F motion_vectors, R8 reactive, R8 transparency).
    {
        const std::array<VkFormat, 4> guide_formats = {
            VK_FORMAT_R32_SFLOAT,
            VK_FORMAT_R16G16_SFLOAT,
            VK_FORMAT_R8_UNORM,
            VK_FORMAT_R8_UNORM
        };
        std::array<VkAttachmentDescription, 4> atts{};
        std::array<VkAttachmentReference, 4> color_refs{};
        for (u32 i = 0u; i < 4u; ++i) {
            atts[i].format = guide_formats[i];
            atts[i].samples = VK_SAMPLE_COUNT_1_BIT;
            atts[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            atts[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            atts[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            atts[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            atts[i].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            atts[i].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            color_refs[i] = {i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        }

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = static_cast<u32>(color_refs.size());
        subpass.pColorAttachments = color_refs.data();

        std::array<VkSubpassDependency, 2> deps{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0u;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        deps[1].srcSubpass = 0u;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        VkRenderPassCreateInfo rp_ci{};
        rp_ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rp_ci.attachmentCount = static_cast<u32>(atts.size());
        rp_ci.pAttachments = atts.data();
        rp_ci.subpassCount = 1u;
        rp_ci.pSubpasses = &subpass;
        rp_ci.dependencyCount = static_cast<u32>(deps.size());
        rp_ci.pDependencies = deps.data();

        if (vkCreateRenderPass(device_, &rp_ci, nullptr, &rt_gbuf_.finalize_render_pass) != VK_SUCCESS) {
            destroy_rt_gbuffer_pass_resources();
            return false;
        }
    }

    auto make_module = [&](std::span<const u32> spv) -> VkShaderModule {
        VkShaderModuleCreateInfo ci{
            VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0u,
            spv.size() * sizeof(u32), spv.data()
        };
        VkShaderModule mod = VK_NULL_HANDLE;
        if (vkCreateShaderModule(device_, &ci, nullptr, &mod) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        return mod;
    };

    const std::array<VkDynamicState, 2> dyn_states = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0u,
        static_cast<u32>(dyn_states.size()), dyn_states.data()
    };
    VkPipelineInputAssemblyStateCreateInfo ia{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0u,
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE
    };
    VkPipelineViewportStateCreateInfo vp{
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0u, 1u, nullptr, 1u, nullptr
    };
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // 3. Pass 1 Geometry Pipelines (Opaque, AlphaTest, Translucent, Decal, Skybox, Sprites).
    {
        VkShaderModule vs_world = make_module(shaders::kBspWorldVertSpv);
        VkShaderModule fs_world = make_module(shaders::kRtGbufferWorldFragSpv);
        VkShaderModule fs_alpha = make_module(shaders::kRtGbufferAlphaTestFragSpv);
        VkShaderModule fs_trans = make_module(shaders::kRtGbufferTransFragSpv);
        VkShaderModule vs_sky   = make_module(shaders::kSkyboxVertSpv);
        VkShaderModule fs_sky   = make_module(shaders::kRtGbufferSkyboxFragSpv);
        VkShaderModule vs_spr   = make_module(shaders::kSpriteVertSpv);
        VkShaderModule fs_spr   = make_module(shaders::kSpriteFragSpv);

        auto cleanup_mods = [&]() {
            for (VkShaderModule m : {vs_world, fs_world, fs_alpha, fs_trans, vs_sky, fs_sky, vs_spr, fs_spr}) {
                if (m != VK_NULL_HANDLE) vkDestroyShaderModule(device_, m, nullptr);
            }
        };

        if (!vs_world || !fs_world || !fs_alpha || !fs_trans || !vs_sky || !fs_sky || !vs_spr || !fs_spr) {
            cleanup_mods();
            destroy_rt_gbuffer_pass_resources();
            return false;
        }

        VkVertexInputBindingDescription w_bind{0u, sizeof(WorldVertexData), VK_VERTEX_INPUT_RATE_VERTEX};
        std::array<VkVertexInputAttributeDescription, 5> w_attrs = {{
            {0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, static_cast<u32>(offsetof(WorldVertexData, pos))},
            {1u, 0u, VK_FORMAT_R32G32B32_SFLOAT, static_cast<u32>(offsetof(WorldVertexData, normal))},
            {2u, 0u, VK_FORMAT_R32G32_SFLOAT,    static_cast<u32>(offsetof(WorldVertexData, uv))},
            {3u, 0u, VK_FORMAT_R32G32_SFLOAT,    static_cast<u32>(offsetof(WorldVertexData, lm_uv))},
            {4u, 0u, VK_FORMAT_R32_SFLOAT,       static_cast<u32>(offsetof(WorldVertexData, flags))}
        }};
        VkPipelineVertexInputStateCreateInfo w_vi{
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0u,
            1u, &w_bind, static_cast<u32>(w_attrs.size()), w_attrs.data()
        };

        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_BACK_BIT;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;

        VkPipelineRasterizationStateCreateInfo rs_nocull = rs;
        rs_nocull.cullMode = VK_CULL_MODE_NONE;

        VkPipelineDepthStencilStateCreateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_TRUE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS;

        std::array<VkPipelineColorBlendAttachmentState, 4> opaque_atts{};
        for (auto& a : opaque_atts) {
            a.blendEnable = VK_FALSE;
            a.colorWriteMask = 0xFu;
        }
        VkPipelineColorBlendStateCreateInfo cb{};
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.attachmentCount = 4u;
        cb.pAttachments = opaque_atts.data();

        std::array<VkPipelineShaderStageCreateInfo, 2> stages = {{
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0u, VK_SHADER_STAGE_VERTEX_BIT, vs_world, "main", nullptr},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0u, VK_SHADER_STAGE_FRAGMENT_BIT, fs_world, "main", nullptr}
        }};

        VkGraphicsPipelineCreateInfo gp{};
        gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gp.stageCount = 2u;
        gp.pStages = stages.data();
        gp.pVertexInputState = &w_vi;
        gp.pInputAssemblyState = &ia;
        gp.pViewportState = &vp;
        gp.pRasterizationState = &rs;
        gp.pMultisampleState = &ms;
        gp.pDepthStencilState = &ds;
        gp.pColorBlendState = &cb;
        gp.pDynamicState = &dyn;
        gp.layout = world_pipeline_layout_;
        gp.renderPass = rt_gbuf_.geom_render_pass;

        bool ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1u, &gp, nullptr, &rt_gbuf_.world_opaque) == VK_SUCCESS;
        if (ok) {
            gp.pRasterizationState = &rs_nocull;
            ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1u, &gp, nullptr, &rt_gbuf_.world_opaque_nocull) == VK_SUCCESS;
        }
        if (ok) {
            stages[1].module = fs_alpha;
            gp.pRasterizationState = &rs;
            ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1u, &gp, nullptr, &rt_gbuf_.world_alphatest) == VK_SUCCESS;
        }
        if (ok) {
            gp.pRasterizationState = &rs_nocull;
            ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1u, &gp, nullptr, &rt_gbuf_.world_alphatest_nocull) == VK_SUCCESS;
        }

        // Translucent, additive, and decal pipelines: blend Attachment 0 (classic_scene_color),
        // boost reactive mask in Attachment 3.a when independentBlend is enabled, preserve opaque normals/albedo.
        if (ok) {
            stages[1].module = fs_trans;
            VkPipelineDepthStencilStateCreateInfo tds = ds;
            tds.depthWriteEnable = VK_FALSE;

            VkPipelineColorBlendAttachmentState alpha0{};
            alpha0.blendEnable = VK_TRUE;
            alpha0.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            alpha0.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            alpha0.colorBlendOp = VK_BLEND_OP_ADD;
            alpha0.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            alpha0.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            alpha0.alphaBlendOp = VK_BLEND_OP_ADD;
            alpha0.colorWriteMask = 0xFu;

            std::array<VkPipelineColorBlendAttachmentState, 4> trans_atts{};
            if (independent_blend_supported_) {
                trans_atts[0] = alpha0;
                trans_atts[1].colorWriteMask = 0u;
                trans_atts[2].colorWriteMask = 0u;
                trans_atts[3].blendEnable = VK_TRUE;
                trans_atts[3].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
                trans_atts[3].dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
                trans_atts[3].colorBlendOp = VK_BLEND_OP_ADD;
                trans_atts[3].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                trans_atts[3].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                trans_atts[3].alphaBlendOp = VK_BLEND_OP_MAX;
                trans_atts[3].colorWriteMask = VK_COLOR_COMPONENT_A_BIT;
            } else {
                trans_atts.fill(alpha0);
            }

            VkPipelineColorBlendStateCreateInfo tcb = cb;
            tcb.pAttachments = trans_atts.data();

            gp.pRasterizationState = &rs_nocull;
            gp.pDepthStencilState = &tds;
            gp.pColorBlendState = &tcb;
            ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1u, &gp, nullptr, &rt_gbuf_.world_alpha) == VK_SUCCESS;

            if (ok) {
                VkPipelineRasterizationStateCreateInfo drs = rs_nocull;
                drs.depthBiasEnable = VK_TRUE;
                drs.depthBiasConstantFactor = -1.5f;
                drs.depthBiasSlopeFactor = -1.5f;
                gp.pRasterizationState = &drs;
                ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1u, &gp, nullptr, &rt_gbuf_.decal) == VK_SUCCESS;
                gp.pRasterizationState = &rs_nocull;
            }

            if (ok) {
                VkPipelineColorBlendAttachmentState add0 = alpha0;
                add0.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                add0.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
                add0.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                add0.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                if (independent_blend_supported_) {
                    trans_atts[0] = add0;
                } else {
                    trans_atts.fill(add0);
                }
                ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1u, &gp, nullptr, &rt_gbuf_.world_additive) == VK_SUCCESS;
            }
        }

        // Skybox pipeline (writes sky linear color to attachment 0 and zero normal to attachment 1).
        if (ok) {
            std::array<VkPipelineShaderStageCreateInfo, 2> sky_stages = {{
                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0u, VK_SHADER_STAGE_VERTEX_BIT, vs_sky, "main", nullptr},
                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0u, VK_SHADER_STAGE_FRAGMENT_BIT, fs_sky, "main", nullptr}
            }};
            VkVertexInputBindingDescription s_bind{0u, sizeof(SkyboxVertex), VK_VERTEX_INPUT_RATE_VERTEX};
            std::array<VkVertexInputAttributeDescription, 2> s_attrs = {{
                {0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, static_cast<u32>(offsetof(SkyboxVertex, pos))},
                {1u, 0u, VK_FORMAT_R32G32_SFLOAT,    static_cast<u32>(offsetof(SkyboxVertex, uv))}
            }};
            VkPipelineVertexInputStateCreateInfo s_vi{
                VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0u,
                1u, &s_bind, static_cast<u32>(s_attrs.size()), s_attrs.data()
            };
            VkPipelineDepthStencilStateCreateInfo s_ds = ds;
            s_ds.depthWriteEnable = VK_FALSE;
            s_ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

            VkGraphicsPipelineCreateInfo sgp = gp;
            sgp.pStages = sky_stages.data();
            sgp.pVertexInputState = &s_vi;
            sgp.pRasterizationState = &rs_nocull;
            sgp.pDepthStencilState = &s_ds;
            sgp.pColorBlendState = &cb;
            sgp.layout = skybox_pipeline_layout_;
            ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1u, &sgp, nullptr, &rt_gbuf_.skybox) == VK_SUCCESS;
        }

        // Sprite pipelines (only created when independentBlend is supported so attachments 1..3 mask to 0).
        if (ok && independent_blend_supported_) {
            std::array<VkPipelineShaderStageCreateInfo, 2> spr_stages = {{
                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0u, VK_SHADER_STAGE_VERTEX_BIT, vs_spr, "main", nullptr},
                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0u, VK_SHADER_STAGE_FRAGMENT_BIT, fs_spr, "main", nullptr}
            }};
            VkVertexInputBindingDescription sp_bind{0u, sizeof(SpriteVertexData), VK_VERTEX_INPUT_RATE_VERTEX};
            std::array<VkVertexInputAttributeDescription, 4> sp_attrs = {{
                {0u, 0u, VK_FORMAT_R32G32B32_SFLOAT,    static_cast<u32>(offsetof(SpriteVertexData, center))},
                {1u, 0u, VK_FORMAT_R32G32_SFLOAT,       static_cast<u32>(offsetof(SpriteVertexData, corner))},
                {2u, 0u, VK_FORMAT_R32G32_SFLOAT,       static_cast<u32>(offsetof(SpriteVertexData, uv))},
                {3u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<u32>(offsetof(SpriteVertexData, color))}
            }};
            VkPipelineVertexInputStateCreateInfo sp_vi{
                VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0u,
                1u, &sp_bind, static_cast<u32>(sp_attrs.size()), sp_attrs.data()
            };
            VkPipelineDepthStencilStateCreateInfo sp_ds = ds;
            sp_ds.depthWriteEnable = VK_FALSE;

            std::array<VkPipelineColorBlendAttachmentState, 4> spr_atts{};
            spr_atts[0].blendEnable = VK_TRUE;
            spr_atts[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            spr_atts[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            spr_atts[0].colorBlendOp = VK_BLEND_OP_ADD;
            spr_atts[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            spr_atts[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            spr_atts[0].alphaBlendOp = VK_BLEND_OP_ADD;
            spr_atts[0].colorWriteMask = 0xFu;
            spr_atts[1].colorWriteMask = 0u;
            spr_atts[2].colorWriteMask = 0u;
            spr_atts[3].colorWriteMask = 0u;

            VkPipelineColorBlendStateCreateInfo sp_cb = cb;
            sp_cb.pAttachments = spr_atts.data();

            VkGraphicsPipelineCreateInfo sp_gp = gp;
            sp_gp.pStages = spr_stages.data();
            sp_gp.pVertexInputState = &sp_vi;
            sp_gp.pRasterizationState = &rs_nocull;
            sp_gp.pDepthStencilState = &sp_ds;
            sp_gp.pColorBlendState = &sp_cb;
            sp_gp.layout = sprite_pipeline_layout_;
            ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1u, &sp_gp, nullptr, &rt_gbuf_.sprite_additive) == VK_SUCCESS;
            if (ok) {
                spr_atts[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1u, &sp_gp, nullptr, &rt_gbuf_.sprite_alpha) == VK_SUCCESS;
            }
        }

        cleanup_mods();
        if (!ok) {
            destroy_rt_gbuffer_pass_resources();
            return false;
        }
    }

    // 4. Pass 2 Guide Finalize Descriptor Layout, Pipeline & HudlessColor Fullscreen Quad Resources.
    {
        std::array<VkDescriptorSetLayoutBinding, 3> bindings{};
        for (u32 i = 0u; i < 3u; ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            bindings[i].descriptorCount = 1u;
            bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        VkDescriptorSetLayoutCreateInfo dsl_ci{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0u,
            static_cast<u32>(bindings.size()), bindings.data()
        };
        if (vkCreateDescriptorSetLayout(device_, &dsl_ci, nullptr, &rt_gbuf_.finalize_desc_layout) != VK_SUCCESS) {
            destroy_rt_gbuffer_pass_resources();
            return false;
        }

        VkPushConstantRange pc_range{
            VK_SHADER_STAGE_FRAGMENT_BIT, 0u, static_cast<u32>(sizeof(RtGuideFinalizePushConstants))
        };
        VkPipelineLayoutCreateInfo pl_ci{
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0u,
            1u, &rt_gbuf_.finalize_desc_layout, 1u, &pc_range
        };
        if (vkCreatePipelineLayout(device_, &pl_ci, nullptr, &rt_gbuf_.finalize_pipeline_layout) != VK_SUCCESS) {
            destroy_rt_gbuffer_pass_resources();
            return false;
        }

        VkShaderModule vs_fin = make_module(shaders::kRtGbufferFinalizeVertSpv);
        VkShaderModule fs_fin = make_module(shaders::kRtGbufferFinalizeFragSpv);
        if (!vs_fin || !fs_fin) {
            if (vs_fin) vkDestroyShaderModule(device_, vs_fin, nullptr);
            if (fs_fin) vkDestroyShaderModule(device_, fs_fin, nullptr);
            destroy_rt_gbuffer_pass_resources();
            return false;
        }

        std::array<VkPipelineShaderStageCreateInfo, 2> stages = {{
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0u, VK_SHADER_STAGE_VERTEX_BIT, vs_fin, "main", nullptr},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0u, VK_SHADER_STAGE_FRAGMENT_BIT, fs_fin, "main", nullptr}
        }};
        VkPipelineVertexInputStateCreateInfo empty_vi{
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0u, 0u, nullptr, 0u, nullptr
        };
        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;

        VkPipelineDepthStencilStateCreateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;

        std::array<VkPipelineColorBlendAttachmentState, 4> fin_atts{};
        for (auto& a : fin_atts) a.colorWriteMask = 0xFu;
        VkPipelineColorBlendStateCreateInfo cb{};
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.attachmentCount = 4u;
        cb.pAttachments = fin_atts.data();

        VkGraphicsPipelineCreateInfo gp{};
        gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gp.stageCount = 2u;
        gp.pStages = stages.data();
        gp.pVertexInputState = &empty_vi;
        gp.pInputAssemblyState = &ia;
        gp.pViewportState = &vp;
        gp.pRasterizationState = &rs;
        gp.pMultisampleState = &ms;
        gp.pDepthStencilState = &ds;
        gp.pColorBlendState = &cb;
        gp.pDynamicState = &dyn;
        gp.layout = rt_gbuf_.finalize_pipeline_layout;
        gp.renderPass = rt_gbuf_.finalize_render_pass;

        const bool pipe_ok =
            vkCreateGraphicsPipelines(device_, pipeline_cache_, 1u, &gp, nullptr, &rt_gbuf_.finalize_pipeline) == VK_SUCCESS;
        vkDestroyShaderModule(device_, vs_fin, nullptr);
        vkDestroyShaderModule(device_, fs_fin, nullptr);
        if (!pipe_ok) {
            destroy_rt_gbuffer_pass_resources();
            return false;
        }

        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4u};
        VkDescriptorPoolCreateInfo dp_ci{};
        dp_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dp_ci.maxSets = 2u;
        dp_ci.poolSizeCount = 1u;
        dp_ci.pPoolSizes = &pool_size;
        if (vkCreateDescriptorPool(device_, &dp_ci, nullptr, &rt_gbuf_.desc_pool) != VK_SUCCESS) {
            destroy_rt_gbuffer_pass_resources();
            return false;
        }

        const std::array<VkDescriptorSetLayout, 2> set_layouts = {
            rt_gbuf_.finalize_desc_layout,
            single_tex_desc_layout_
        };
        std::array<VkDescriptorSet, 2> sets{};
        VkDescriptorSetAllocateInfo ds_ai{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr,
            rt_gbuf_.desc_pool, 2u, set_layouts.data()
        };
        if (vkAllocateDescriptorSets(device_, &ds_ai, sets.data()) != VK_SUCCESS) {
            destroy_rt_gbuffer_pass_resources();
            return false;
        }
        rt_gbuf_.finalize_desc_set = sets[0];
        rt_gbuf_.hudless_quad_desc_set = sets[1];

        // 6-vertex normalized [0..1] fullscreen quad for pre-rotated HudlessColor swapchain composite.
        const std::array<HudVertexData, 6> quad_verts = {{
            {{0.0f, 0.0f}, {0.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
            {{1.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
            {{1.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
            {{0.0f, 0.0f}, {0.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
            {{1.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
            {{0.0f, 1.0f}, {0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}}
        }};
        const VkDeviceSize vb_bytes = sizeof(quad_verts);
        if (!create_buffer(
                vb_bytes,
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                rt_gbuf_.hudless_quad_vb,
                rt_gbuf_.hudless_quad_vb_mem)) {
            destroy_rt_gbuffer_pass_resources();
            return false;
        }
        void* mapped = nullptr;
        if (vkMapMemory(device_, rt_gbuf_.hudless_quad_vb_mem, 0u, vb_bytes, 0u, &mapped) != VK_SUCCESS) {
            destroy_rt_gbuffer_pass_resources();
            return false;
        }
        std::memcpy(mapped, quad_verts.data(), sizeof(quad_verts));
        vkUnmapMemory(device_, rt_gbuf_.hudless_quad_vb_mem);
    }

    return true;
#else
    return false;
#endif
}

bool VulkanDevice::record_rt_gbuffer_passes(
    VkCommandBuffer cmd,
    u32 frame_slot,
    const FrameInput& input,
    Extent2D render_extent,
    f32 aspect,
    math::Mat4& out_proj_unrotated,
    math::Mat4& out_view,
    Vec3& out_eye,
    Vec3& out_forward,
    Vec3& out_up,
    f32& out_fov_y_rad,
    FrameStats& stats
) {
    if (!has_world_ || !rt_ctx_.has_targets() || !ensure_rt_gbuffer_pass_resources()) {
        return false;
    }

    vk::VkRtTargets& t = rt_ctx_.mutable_targets();
    if (render_extent.width == 0u || render_extent.height == 0u ||
        t.depth_hw.view == VK_NULL_HANDLE || t.classic_scene_color.view == VK_NULL_HANDLE) {
        return false;
    }

    // Lazily create or refresh framebuffers & descriptor bindings when RT targets allocate/resize.
    if (rt_gbuf_.geom_framebuffer == VK_NULL_HANDLE ||
        rt_gbuf_.finalize_framebuffer == VK_NULL_HANDLE ||
        rt_gbuf_.fb_extent.width != render_extent.width ||
        rt_gbuf_.fb_extent.height != render_extent.height ||
        rt_gbuf_.bound_depth_view != t.depth_hw.view ||
        rt_gbuf_.bound_classic_view != t.classic_scene_color.view ||
        rt_gbuf_.bound_hudless_view != t.hudless_color.view) {
        destroy_rt_gbuffer_framebuffers();

        const std::array<VkImageView, 5> geom_views = {
            t.classic_scene_color.view,
            t.world_normal_roughness.view,
            t.diffuse_albedo.view,
            t.specular_albedo.view,
            t.depth_hw.view
        };
        VkFramebufferCreateInfo gfb_ci{};
        gfb_ci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        gfb_ci.renderPass = rt_gbuf_.geom_render_pass;
        gfb_ci.attachmentCount = static_cast<u32>(geom_views.size());
        gfb_ci.pAttachments = geom_views.data();
        gfb_ci.width = render_extent.width;
        gfb_ci.height = render_extent.height;
        gfb_ci.layers = 1u;
        if (vkCreateFramebuffer(device_, &gfb_ci, nullptr, &rt_gbuf_.geom_framebuffer) != VK_SUCCESS) {
            destroy_rt_gbuffer_framebuffers();
            return false;
        }

        const std::array<VkImageView, 4> fin_views = {
            t.linear_depth.view,
            t.motion_vectors.view,
            t.reactive_mask.view,
            t.transparency_mask.view
        };
        VkFramebufferCreateInfo ffb_ci{};
        ffb_ci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        ffb_ci.renderPass = rt_gbuf_.finalize_render_pass;
        ffb_ci.attachmentCount = static_cast<u32>(fin_views.size());
        ffb_ci.pAttachments = fin_views.data();
        ffb_ci.width = render_extent.width;
        ffb_ci.height = render_extent.height;
        ffb_ci.layers = 1u;
        if (vkCreateFramebuffer(device_, &ffb_ci, nullptr, &rt_gbuf_.finalize_framebuffer) != VK_SUCCESS) {
            destroy_rt_gbuffer_framebuffers();
            return false;
        }

        const VkSampler pt_samp =
            (rt_ctx_.clamp_point_sampler() != VK_NULL_HANDLE) ? rt_ctx_.clamp_point_sampler() : lightmap_sampler_;
        const VkSampler lin_samp =
            (rt_ctx_.clamp_linear_sampler() != VK_NULL_HANDLE) ? rt_ctx_.clamp_linear_sampler() : lightmap_sampler_;

        const std::array<VkDescriptorImageInfo, 4> desc_imgs = {{
            {pt_samp,  t.depth_hw.view,            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {pt_samp,  t.specular_albedo.view,     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {pt_samp,  t.classic_scene_color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {lin_samp, t.hudless_color.view,       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
        }};
        std::array<VkWriteDescriptorSet, 4> writes{};
        for (u32 i = 0u; i < 3u; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = rt_gbuf_.finalize_desc_set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1u;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo = &desc_imgs[i];
        }
        writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[3].dstSet = rt_gbuf_.hudless_quad_desc_set;
        writes[3].dstBinding = 0u;
        writes[3].descriptorCount = 1u;
        writes[3].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[3].pImageInfo = &desc_imgs[3];
        vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()), writes.data(), 0u, nullptr);

        rt_gbuf_.fb_extent = render_extent;
        rt_gbuf_.bound_depth_view = t.depth_hw.view;
        rt_gbuf_.bound_classic_view = t.classic_scene_color.view;
        rt_gbuf_.bound_hudless_view = t.hudless_color.view;
    }

    // Unrotated camera matrices in true landscape display orientation (pre_rot is applied ONLY when
    // compositing HudlessColor + Viewmodel + HUD onto the swapchain!).
    constexpr f32 kNear = 4.0f;
    constexpr f32 kFar = 16384.0f;
    const f32 hfov_43_rad = std::clamp(input.fov_degrees, 50.0f, 130.0f) * math::kPi / 180.0f;
    const f32 fov_y_rad = 2.0f * std::atan(std::tan(hfov_43_rad * 0.5f) * 0.75f);
    const math::Mat4 proj = math::perspective_vk(fov_y_rad, aspect, kNear, kFar);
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
    const math::Mat4 vp_mat = math::multiply(proj, view);

    out_proj_unrotated = proj;
    out_view = view;
    out_eye = eye;
    out_forward = forward;
    out_up = rolled_up;
    out_fov_y_rad = fov_y_rad;

    const u32 fx_slot = frame_slot * 3u + 0u;
    if (scene_fx_ubo_mapped_[fx_slot] != nullptr) {
        const SceneFxUniforms world_fx = build_scene_fx_uniforms(input, false);
        std::memcpy(scene_fx_ubo_mapped_[fx_slot], &world_fx, sizeof(SceneFxUniforms));
    }

    // -------------------------------------------------------------------------
    // Pass 1: 4-MRT TBDR-Safe World Geometry + Skybox + Translucent + Decals
    // -------------------------------------------------------------------------
    std::array<VkClearValue, 5> clears{};
    clears[0].color = {{0.04f, 0.06f, 0.09f, 0.0f}};
    clears[1].color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    clears[2].color = {{0.0f, 0.0f, 0.0f, 0.0f}};
    clears[3].color = {{0.0f, 0.0f, 0.0f, 0.0f}};
    clears[4].depthStencil = {1.0f, 0u};

    const VkExtent2D vk_ext{render_extent.width, render_extent.height};
    VkRenderPassBeginInfo rp_begin{};
    rp_begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp_begin.renderPass = rt_gbuf_.geom_render_pass;
    rp_begin.framebuffer = rt_gbuf_.geom_framebuffer;
    rp_begin.renderArea = {{0, 0}, vk_ext};
    rp_begin.clearValueCount = static_cast<u32>(clears.size());
    rp_begin.pClearValues = clears.data();

    vkCmdBeginRenderPass(cmd, &rp_begin, VK_SUBPASS_CONTENTS_INLINE);

    const VkViewport viewport{
        0.0f, 0.0f, static_cast<f32>(render_extent.width), static_cast<f32>(render_extent.height), 0.0f, 1.0f
    };
    const VkRect2D scissor{{0, 0}, vk_ext};
    vkCmdSetViewport(cmd, 0u, 1u, &viewport);
    vkCmdSetScissor(cmd, 0u, 1u, &scissor);

    const bool draw_skybox = has_skybox_ && input.enable_skybox && rt_gbuf_.skybox != VK_NULL_HANDLE;
    const f32 base_flags_y = input.fullbright_mode ? 1.0f : 0.0f;
    const VkDeviceSize offset = 0u;

    vkCmdBindVertexBuffers(cmd, 0u, 1u, &world_vb_[frame_slot], &offset);
    vkCmdBindIndexBuffer(cmd, world_ib_[frame_slot], 0u, VK_INDEX_TYPE_UINT32);

    BspPushConstants pc{};
    std::memcpy(pc.view_proj, vp_mat.m.data(), sizeof(pc.view_proj));
    pc.params[0] = input.overbright_scale;
    pc.params[1] = base_flags_y;
    pc.params[2] = input.time_seconds;
    pc.params[3] = 0.0f;
    std::memcpy(pc.lightstyles, input.lightstyles.data(), sizeof(pc.lightstyles));

    if (scene_fx_desc_sets_[fx_slot] != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(
            cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
            1u, 1u, &scene_fx_desc_sets_[fx_slot], 0u, nullptr
        );
    }

    const std::size_t max_world_indices = world_ib_cpu_.empty()
        ? world_ib_capacity_
        : std::min(world_ib_cpu_.size(), world_ib_capacity_);

    auto draw_world_pass = [&](bool want_masked, VkPipeline pipe) {
        if (pipe == VK_NULL_HANDLE) return;
        bool bound = false;
        u32 last_tex = 0xFFFFFFFFu;
        for (const auto& batch : world_batches_) {
            if ((batch.view_mask & kViewMaskMain) == 0u) continue;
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
            if (batch.texture_index != last_tex) {
                bool has_mat = false;
                const f32 packed_mat = rt_ctx_.packed_material_hint(batch.texture_index, has_mat);
                pc.params[1] = base_flags_y + (has_mat ? 64.0f : 0.0f);
                pc.params[3] = packed_mat;
                vkCmdPushConstants(
                    cmd, world_pipeline_layout_,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0u, sizeof(BspPushConstants), &pc
                );
                vkCmdBindDescriptorSets(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                    0u, 1u, &world_desc_sets_[batch.texture_index], 0u, nullptr
                );
                last_tex = batch.texture_index;
            }
            vkCmdDrawIndexed(cmd, batch.index_count, 1u, batch.first_index, 0, 0u);
            ++stats.draw_calls;
            ++stats.world_batches;
            stats.triangles += batch.index_count / 3u;
        }
    };
    draw_world_pass(false, rt_gbuf_.world_opaque);
    draw_world_pass(true, rt_gbuf_.world_alphatest);

    // Dynamic StudioMDL v10 actors/props (flag 5 in vertices).
    const bool has_dyn_ents =
        dyn_ent_vertex_count_ > 0u && dyn_ent_vb_[frame_slot] != VK_NULL_HANDLE && dyn_ent_desc_set_ != VK_NULL_HANDLE;
    if (has_dyn_ents) {
        pc.params[1] = base_flags_y;
        pc.params[3] = 0.0f;
        vkCmdPushConstants(
            cmd, world_pipeline_layout_,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0u, sizeof(BspPushConstants), &pc
        );
        vkCmdBindVertexBuffers(cmd, 0u, 1u, &dyn_ent_vb_[frame_slot], &offset);
        if (!dyn_ent_batches_.empty()) {
            VkPipeline bound_dyn_pipe = VK_NULL_HANDLE;
            for (const auto& db : dyn_ent_batches_) {
                if ((db.view_mask & kViewMaskMain) == 0u || db.blend_mode != 0u) continue;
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
                const VkPipeline target_pipe =
                    db.alpha_masked ? rt_gbuf_.world_alphatest_nocull : rt_gbuf_.world_opaque_nocull;
                if (target_pipe != bound_dyn_pipe) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipe);
                    bound_dyn_pipe = target_pipe;
                }
                vkCmdBindDescriptorSets(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                    0u, 1u, &ds, 0u, nullptr
                );
                vkCmdDraw(cmd, db.index_count, 1u, db.first_index, 0u);
                ++stats.draw_calls;
                ++stats.dyn_batches;
                stats.triangles += db.index_count / 3u;
            }
        } else {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, rt_gbuf_.world_opaque_nocull);
            vkCmdBindDescriptorSets(
                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                0u, 1u, &dyn_ent_desc_set_, 0u, nullptr
            );
            vkCmdDraw(cmd, dyn_ent_vertex_count_, 1u, 0u, 0u);
            ++stats.draw_calls;
            ++stats.dyn_batches;
            stats.triangles += dyn_ent_vertex_count_ / 3u;
        }
    }

    // 6-sided Skybox (zero normal marks sky pixels cleanly for RT & Composite passes).
    if (draw_skybox) {
        math::Mat4 view_rot = view;
        view_rot.at(3, 0) = 0.0f;
        view_rot.at(3, 1) = 0.0f;
        view_rot.at(3, 2) = 0.0f;
        const math::Mat4 sky_vp = math::multiply(proj, view_rot);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, rt_gbuf_.skybox);
        vkCmdBindVertexBuffers(cmd, 0u, 1u, &skybox_vb_, &offset);

        SkyboxPushConstants spc{};
        std::memcpy(spc.view_proj_rot, sky_vp.m.data(), sizeof(spc.view_proj_rot));
        spc.params[0] = 0.0f;
        vkCmdPushConstants(
            cmd, skybox_pipeline_layout_,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0u, sizeof(spc), &spc
        );
        for (u32 face = 0u; face < 6u; ++face) {
            vkCmdBindDescriptorSets(
                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skybox_pipeline_layout_,
                0u, 1u, &skybox_desc_sets_[face], 0u, nullptr
            );
            vkCmdDraw(cmd, 6u, 1u, face * 6u, 0u);
            ++stats.draw_calls;
            stats.triangles += 2u;
        }
    }

    // Back-to-front translucent glass, additive beams, and bullet/blood decals.
    auto configure_translucent_pc = [&](BspPushConstants& dst_pc, const WorldBatchData& b, bool is_additive) {
        const bool is_trans_col = (b.render_mode == 1u);
        const bool has_rc = is_trans_col ||
            (std::abs(b.render_color.x - 1.0f) > 0.005f) ||
            (std::abs(b.render_color.y - 1.0f) > 0.005f) ||
            (std::abs(b.render_color.z - 1.0f) > 0.005f);
        dst_pc.params[1] = base_flags_y +
            (is_trans_col ? 8.0f : 0.0f) +
            (has_rc ? 16.0f : 0.0f) +
            (is_additive ? 32.0f : 0.0f);
        dst_pc.params[3] = evaluate_goldsrc_renderfx_alpha(
            b.render_fx, b.alpha, input.time_seconds, b.center_yup, eye
        );
        if (has_rc) {
            dst_pc.lightstyles[9]  = std::clamp(b.render_color.x, 0.0f, 1.0f);
            dst_pc.lightstyles[10] = std::clamp(b.render_color.y, 0.0f, 1.0f);
            dst_pc.lightstyles[11] = std::clamp(b.render_color.z, 0.0f, 1.0f);
        } else {
            dst_pc.lightstyles[9]  = input.lightstyles[9];
            dst_pc.lightstyles[10] = input.lightstyles[10];
            dst_pc.lightstyles[11] = input.lightstyles[11];
        }
    };

    if (rt_gbuf_.world_alpha != VK_NULL_HANDLE && rt_gbuf_.world_additive != VK_NULL_HANDLE) {
        const auto trans_order = sort_translucent_back_to_front(eye, world_batches_, kViewMaskMain);
        if (!trans_order.alpha_indices.empty() || !trans_order.additive_indices.empty()) {
            BspPushConstants trans_pc = pc;
            if (scene_fx_desc_sets_[fx_slot] != VK_NULL_HANDLE) {
                vkCmdBindDescriptorSets(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                    1u, 1u, &scene_fx_desc_sets_[fx_slot], 0u, nullptr
                );
            }
            vkCmdBindVertexBuffers(cmd, 0u, 1u, &world_vb_[frame_slot], &offset);
            vkCmdBindIndexBuffer(cmd, world_ib_[frame_slot], 0u, VK_INDEX_TYPE_UINT32);

            auto draw_world_blended = [&](const std::vector<std::size_t>& order, VkPipeline pipe, bool is_add) {
                if (order.empty() || pipe == VK_NULL_HANDLE) return;
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
                for (const std::size_t bi : order) {
                    const auto& batch = world_batches_[bi];
                    if (batch.texture_index >= world_desc_sets_.size()) continue;
                    if (batch.index_count == 0u ||
                        batch.first_index > max_world_indices ||
                        batch.index_count > max_world_indices - batch.first_index) continue;
                    configure_translucent_pc(trans_pc, batch, is_add);
                    vkCmdPushConstants(
                        cmd, world_pipeline_layout_,
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                        0u, sizeof(BspPushConstants), &trans_pc
                    );
                    vkCmdBindDescriptorSets(
                        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                        0u, 1u, &world_desc_sets_[batch.texture_index], 0u, nullptr
                    );
                    vkCmdDrawIndexed(cmd, batch.index_count, 1u, batch.first_index, 0, 0u);
                    ++stats.draw_calls;
                    ++stats.world_batches;
                    stats.triangles += batch.index_count / 3u;
                }
            };
            draw_world_blended(trans_order.alpha_indices, rt_gbuf_.world_alpha, false);
            draw_world_blended(trans_order.additive_indices, rt_gbuf_.world_additive, true);
        }

        if (has_dyn_ents && !dyn_ent_batches_.empty()) {
            const auto dyn_trans = sort_translucent_back_to_front(eye, dyn_ent_batches_, kViewMaskMain);
            if (!dyn_trans.alpha_indices.empty() || !dyn_trans.additive_indices.empty()) {
                BspPushConstants dyn_pc = pc;
                if (scene_fx_desc_sets_[fx_slot] != VK_NULL_HANDLE) {
                    vkCmdBindDescriptorSets(
                        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                        1u, 1u, &scene_fx_desc_sets_[fx_slot], 0u, nullptr
                    );
                }
                vkCmdBindVertexBuffers(cmd, 0u, 1u, &dyn_ent_vb_[frame_slot], &offset);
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
                            0u, sizeof(BspPushConstants), &dyn_pc
                        );
                        vkCmdBindDescriptorSets(
                            cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                            0u, 1u, &ds, 0u, nullptr
                        );
                        vkCmdDraw(cmd, db.index_count, 1u, db.first_index, 0u);
                        ++stats.draw_calls;
                        ++stats.dyn_batches;
                        stats.triangles += db.index_count / 3u;
                    }
                };
                draw_dyn_blended(dyn_trans.alpha_indices, rt_gbuf_.world_alpha, false);
                draw_dyn_blended(dyn_trans.additive_indices, rt_gbuf_.world_additive, true);
            }
        }
    }

    if (decal_vertex_count_ > 0u && decal_vb_[frame_slot] != VK_NULL_HANDLE &&
        decal_desc_set_ != VK_NULL_HANDLE && rt_gbuf_.decal != VK_NULL_HANDLE) {
        if (scene_fx_desc_sets_[fx_slot] != VK_NULL_HANDLE) {
            vkCmdBindDescriptorSets(
                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                1u, 1u, &scene_fx_desc_sets_[fx_slot], 0u, nullptr
            );
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, rt_gbuf_.decal);
        vkCmdBindVertexBuffers(cmd, 0u, 1u, &decal_vb_[frame_slot], &offset);
        BspPushConstants decal_pc = pc;
        decal_pc.params[0] = 1.0f;
        decal_pc.params[1] = base_flags_y;
        decal_pc.params[3] = 1.0f;
        vkCmdPushConstants(
            cmd, world_pipeline_layout_,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0u, sizeof(BspPushConstants), &decal_pc
        );
        vkCmdBindDescriptorSets(
            cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
            0u, 1u, &decal_desc_set_, 0u, nullptr
        );
        vkCmdDraw(cmd, decal_vertex_count_, 1u, 0u, 0u);
        ++stats.draw_calls;
        stats.triangles += decal_vertex_count_ / 3u;
    }

    // Camera-facing SPR v2 sprites & dynamic impact sparks (linearized via cam_right.w = 1.0).
    const bool has_static_sprites = !sprite_batches_.empty() && sprite_vb_ != VK_NULL_HANDLE;
    const bool has_dyn_sprites = dyn_sprite_vertex_count_ > 0u &&
                                 dyn_sprite_vb_[frame_slot] != VK_NULL_HANDLE &&
                                 dyn_sprite_desc_set_ != VK_NULL_HANDLE;
    if ((has_static_sprites || has_dyn_sprites) && rt_gbuf_.sprite_additive != VK_NULL_HANDLE) {
        const Vec3 cam_right = math::normalize(math::cross(forward, rolled_up));
        const Vec3 cam_up = math::normalize(math::cross(cam_right, forward));
        SpritePushConstants spc{};
        std::memcpy(spc.view_proj, vp_mat.m.data(), sizeof(spc.view_proj));
        spc.cam_right[0] = cam_right.x; spc.cam_right[1] = cam_right.y; spc.cam_right[2] = cam_right.z;
        spc.cam_right[3] = 1.0f; // Convert sRGB sprite texels to linear HDR classic_scene_color
        spc.cam_up[0] = cam_up.x;       spc.cam_up[1] = cam_up.y;       spc.cam_up[2] = cam_up.z;

        if (has_static_sprites) {
            vkCmdBindVertexBuffers(cmd, 0u, 1u, &sprite_vb_, &offset);
            for (const auto& sb : sprite_batches_) {
                if (sb.texture_index >= sprite_desc_sets_.size()) continue;
                vkCmdBindPipeline(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                    sb.additive ? rt_gbuf_.sprite_additive : rt_gbuf_.sprite_alpha
                );
                vkCmdPushConstants(
                    cmd, sprite_pipeline_layout_,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0u, sizeof(spc), &spc
                );
                vkCmdBindDescriptorSets(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sprite_pipeline_layout_,
                    0u, 1u, &sprite_desc_sets_[sb.texture_index], 0u, nullptr
                );
                vkCmdDraw(cmd, sb.vertex_count, 1u, sb.first_vertex, 0u);
                ++stats.draw_calls;
                stats.triangles += sb.vertex_count / 3u;
            }
        }
        if (has_dyn_sprites) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, rt_gbuf_.sprite_additive);
            vkCmdBindVertexBuffers(cmd, 0u, 1u, &dyn_sprite_vb_[frame_slot], &offset);
            vkCmdPushConstants(
                cmd, sprite_pipeline_layout_,
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0u, sizeof(spc), &spc
            );
            vkCmdBindDescriptorSets(
                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sprite_pipeline_layout_,
                0u, 1u, &dyn_sprite_desc_set_, 0u, nullptr
            );
            vkCmdDraw(cmd, dyn_sprite_vertex_count_, 1u, 0u, 0u);
            ++stats.draw_calls;
            stats.triangles += dyn_sprite_vertex_count_ / 3u;
        }
    }

    vkCmdEndRenderPass(cmd);
    t.classic_scene_color.current_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    t.world_normal_roughness.current_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    t.diffuse_albedo.current_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    t.specular_albedo.current_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    t.depth_hw.current_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    // -------------------------------------------------------------------------
    // Pass 2: Fullscreen-Triangle 4-MRT Guide Finalizer
    // (linear_depth, motion_vectors, reactive_mask, transparency_mask)
    // -------------------------------------------------------------------------
    const bool reset_hist = temporal_reset_pending_ || !has_prev_vp_ || rt_ctx_.temporal_reset_pending();
    const math::Mat4 inv_cur_vp = invert_mat4(vp_mat);
    const math::Mat4 cur_to_prev = reset_hist ? math::Mat4{} : math::multiply(prev_vp_unjittered_, inv_cur_vp);

    RtGuideFinalizePushConstants fin_pc{};
    std::memcpy(fin_pc.cur_to_prev_clip, cur_to_prev.m.data(), sizeof(fin_pc.cur_to_prev_clip));
    fin_pc.params[0] = kNear;
    fin_pc.params[1] = kFar;
    fin_pc.params[2] = reset_hist ? 1.0f : 0.0f;
    fin_pc.params[3] = 0.0f;
    fin_pc.render_dims[0] = static_cast<f32>(render_extent.width);
    fin_pc.render_dims[1] = static_cast<f32>(render_extent.height);
    fin_pc.render_dims[2] = 1.0f / static_cast<f32>(std::max<u32>(render_extent.width, 1u));
    fin_pc.render_dims[3] = 1.0f / static_cast<f32>(std::max<u32>(render_extent.height, 1u));

    VkRenderPassBeginInfo fin_begin{};
    fin_begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    fin_begin.renderPass = rt_gbuf_.finalize_render_pass;
    fin_begin.framebuffer = rt_gbuf_.finalize_framebuffer;
    fin_begin.renderArea = {{0, 0}, vk_ext};
    fin_begin.clearValueCount = 0u;
    fin_begin.pClearValues = nullptr;

    vkCmdBeginRenderPass(cmd, &fin_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdSetViewport(cmd, 0u, 1u, &viewport);
    vkCmdSetScissor(cmd, 0u, 1u, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, rt_gbuf_.finalize_pipeline);
    vkCmdBindDescriptorSets(
        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, rt_gbuf_.finalize_pipeline_layout,
        0u, 1u, &rt_gbuf_.finalize_desc_set, 0u, nullptr
    );
    vkCmdPushConstants(
        cmd, rt_gbuf_.finalize_pipeline_layout,
        VK_SHADER_STAGE_FRAGMENT_BIT, 0u, sizeof(fin_pc), &fin_pc
    );
    vkCmdDraw(cmd, 3u, 1u, 0u, 0u);
    ++stats.draw_calls;
    stats.triangles += 1u;
    vkCmdEndRenderPass(cmd);

    t.linear_depth.current_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    t.motion_vectors.current_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    t.reactive_mask.current_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    t.transparency_mask.current_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    return true;
}

void VulkanDevice::record_rt_hudless_swapchain_quad(
    VkCommandBuffer cmd,
    const math::Mat4& pre_rot,
    FrameStats& stats
) {
    if (hud_pipeline_ == VK_NULL_HANDLE ||
        hud_pipeline_layout_ == VK_NULL_HANDLE ||
        rt_gbuf_.hudless_quad_vb == VK_NULL_HANDLE ||
        rt_gbuf_.hudless_quad_desc_set == VK_NULL_HANDLE) {
        return;
    }

    math::Mat4 unit_ortho{};
    unit_ortho.m.fill(0.0f);
    unit_ortho.at(0, 0) = 2.0f;
    unit_ortho.at(1, 1) = 2.0f;
    unit_ortho.at(2, 2) = 1.0f;
    unit_ortho.at(3, 0) = -1.0f;
    unit_ortho.at(3, 1) = -1.0f;
    unit_ortho.at(3, 3) = 1.0f;
    const math::Mat4 ortho_rot = math::multiply(pre_rot, unit_ortho);

    HudPushConstants hpc{};
    std::memcpy(hpc.ortho_pre_rot, ortho_rot.m.data(), sizeof(hpc.ortho_pre_rot));
    // HudlessColor stores 8-bit sRGB (dp.output_srgb = true): linearize only for _SRGB swapchain attachments.
    hpc.params[0] = swapchain_is_srgb_ ? 1.0f : 0.0f;
    hpc.params[1] = 0.0f;

    const VkDeviceSize offset = 0u;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, hud_pipeline_);
    vkCmdBindVertexBuffers(cmd, 0u, 1u, &rt_gbuf_.hudless_quad_vb, &offset);
    vkCmdBindDescriptorSets(
        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, hud_pipeline_layout_,
        0u, 1u, &rt_gbuf_.hudless_quad_desc_set, 0u, nullptr
    );
    vkCmdPushConstants(
        cmd, hud_pipeline_layout_,
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        0u, sizeof(hpc), &hpc
    );
    vkCmdDraw(cmd, 6u, 1u, 0u, 0u);
    ++stats.draw_calls;
    stats.triangles += 2u;
}

} // namespace gsr::rhi::vk_detail

#endif // defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
