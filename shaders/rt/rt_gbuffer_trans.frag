#version 450

// =============================================================================
// GoldSrc Reborn — Vulkan 4-MRT Translucent / Additive / Decal G-Buffer Shader
// =============================================================================
// Blends translucent brush glass, additive beams/glows, and bullet/blood decals
// into Attachment 0 (classic_scene_color) and boosts reactive_mask in Attachment 3.a
// while pipeline write masks preserve opaque world_normal_roughness & diffuse_albedo.
// =============================================================================

layout(push_constant) uniform BspPushConstants {
    mat4 view_proj;
    vec4 params;         // x = overbright, y = flags (bit3:trans_color, bit4:has_rc, bit5:additive), z = time, w = alpha
    vec4 lightstyles[3]; // [2].yzw (9..11) carries render_color when has_rc is set
} pc;

layout(set = 0, binding = 0) uniform sampler2D g_diffuse;
layout(set = 0, binding = 1) uniform sampler2D g_lightmap;

layout(set = 1, binding = 0) uniform SceneFxUniforms {
    vec4 dlight_pos_radius[6];
    vec4 dlight_color_min[6];
    vec4 fog_color_density;
    vec4 fog_range_gamma;
    vec4 camera_nvg;
    vec4 fx_params;
} fx;

layout(location = 0) in vec3 in_normal;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_lm_uv;
layout(location = 3) flat in float in_flags;
layout(location = 4) in vec3 in_world_pos;
layout(location = 5) in vec4 in_clip_pos;

layout(location = 0) out vec4 out_classic_hdr;
layout(location = 1) out vec4 out_normal_rough;
layout(location = 2) out vec4 out_diffuse_albedo;
layout(location = 3) out vec4 out_specular_albedo;

vec3 srgb_to_linear(vec3 srgb) {
    vec3 c = clamp(srgb, 0.0, 1.0);
    bvec3 cutoff = lessThanEqual(c, vec3(0.04045));
    vec3 low = c / 12.92;
    vec3 high = pow(max((c + 0.055) / 1.055, vec3(1e-6)), vec3(2.4));
    return mix(high, low, cutoff);
}

void main() {
    int flags_bits = int(floor(pc.params.y + 0.5));
    bool is_fullbright = ((flags_bits & 1) != 0);
    bool is_trans_col  = ((flags_bits & 8) != 0);
    bool has_rc        = ((flags_bits & 16) != 0);
    bool is_additive   = ((flags_bits & 32) != 0);

    vec4 tex = texture(g_diffuse, in_uv);
    float alpha = clamp(pc.params.w, 0.0, 1.0) * tex.a;
    if (!is_additive && alpha < 0.01) {
        discard;
    }

    vec3 rc = has_rc ? vec3(pc.lightstyles[2].y, pc.lightstyles[2].z, pc.lightstyles[2].w) : vec3(1.0);
    vec3 base_srgb = is_trans_col ? rc : (tex.rgb * rc);
    vec3 lin_rgb = srgb_to_linear(base_srgb);

    if (!is_fullbright && !is_additive && in_flags < 0.5) {
        vec3 raw_lm = texture(g_lightmap, in_lm_uv).rgb;
        lin_rgb *= srgb_to_linear(clamp(raw_lm * pc.params.x, 0.0, 2.5));
    }

    float reactive = is_additive ? 0.85 : clamp(max(alpha, 0.65), 0.0, 1.0);
    float trans_w = is_additive ? clamp(max(lin_rgb.r, max(lin_rgb.g, lin_rgb.b)) * alpha, 0.0, 1.0) : alpha;
    out_classic_hdr = vec4(lin_rgb, trans_w);
    out_normal_rough = vec4(0.0, 1.0, 0.0, 0.12);
    out_diffuse_albedo = vec4(lin_rgb, 0.0);
    out_specular_albedo = vec4(0.04, 0.04, 0.04, reactive);
}
