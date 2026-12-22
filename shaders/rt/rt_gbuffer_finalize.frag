#version 450

// =============================================================================
// GoldSrc Reborn — Vulkan 4-MRT Guide Finalizer (Depth, Motion, Reactive, Trans)
// =============================================================================
// Populates the 4 secondary guide buffers as standard COLOR_ATTACHMENT_BIT
// targets (100% Vulkan 1.0-1.3 Table 50 mandatory formats on all mobile TBDR GPUs,
// zero STORAGE_IMAGE_BIT required on R16G16_SFLOAT / R8_UNORM):
//   location 0 : linear_depth      (R32_SFLOAT)
//   location 1 : motion_vectors    (R16G16_SFLOAT) render-pixel velocity (prev - cur)
//   location 2 : reactive_mask     (R8_UNORM)
//   location 3 : transparency_mask (R8_UNORM)
// =============================================================================

layout(push_constant) uniform RtGuideFinalizePC {
    mat4 cur_to_prev_clip; // 64 bytes: prev_vp_unjittered * inv_cur_vp_unjittered
    vec4 params;           // 16 bytes: x = z_near, y = z_far, z = reset_history, w = unused
    vec4 render_dims;      // 16 bytes: x = render_w, y = render_h, z = 1/render_w, w = 1/render_h
} pc;                      // Total: 96 bytes (<= 128 bytes mobile Vulkan guarantee)

layout(set = 0, binding = 0) uniform sampler2D g_depth_hw;
layout(set = 0, binding = 1) uniform sampler2D g_specular_albedo;
layout(set = 0, binding = 2) uniform sampler2D g_classic_scene;

layout(location = 0) in vec2 in_uv;

layout(location = 0) out float out_linear_depth;
layout(location = 1) out vec2  out_motion_vectors;
layout(location = 2) out float out_reactive_mask;
layout(location = 3) out float out_transparency_mask;

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);
    float d_hw = texelFetch(g_depth_hw, px, 0).r;
    float z_near = max(pc.params.x, 0.01);
    float z_far  = max(pc.params.y, z_near + 1.0);

    bool is_sky = (d_hw >= 0.99999);
    if (is_sky) {
        out_linear_depth = z_far;
    } else {
        float denom = max(z_far - clamp(d_hw, 0.0, 1.0) * (z_far - z_near), 1e-4);
        out_linear_depth = clamp((z_near * z_far) / denom, z_near, z_far);
    }

    vec2 mv_px = vec2(0.0);
    if (pc.params.z < 0.5) {
        vec2 cur_uv = (vec2(px) + 0.5) * pc.render_dims.zw;
        vec4 cur_clip = vec4(cur_uv * 2.0 - 1.0, is_sky ? 1.0 : d_hw, 1.0);
        vec4 prev_clip = pc.cur_to_prev_clip * cur_clip;
        float pw = (abs(prev_clip.w) > 1e-6) ? prev_clip.w : ((prev_clip.w < 0.0) ? -1e-6 : 1e-6);
        vec2 prev_ndc = prev_clip.xy / pw;
        vec2 prev_uv = prev_ndc * 0.5 + 0.5;
        mv_px = (prev_uv - cur_uv) * pc.render_dims.xy;
    }
    out_motion_vectors = mv_px;

    out_reactive_mask     = clamp(texelFetch(g_specular_albedo, px, 0).a, 0.0, 1.0);
    out_transparency_mask = clamp(texelFetch(g_classic_scene, px, 0).a, 0.0, 1.0);
}
