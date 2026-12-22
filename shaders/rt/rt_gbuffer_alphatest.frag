#version 450

// =============================================================================
// GoldSrc Reborn — Vulkan 4-MRT Alpha-Tested (`{` Masked) RT G-Buffer Shader
// =============================================================================

layout(push_constant) uniform BspPushConstants {
    mat4 view_proj;
    vec4 params;
    vec4 lightstyles[3];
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

vec3 safe_normalize(vec3 v) {
    float l2 = dot(v, v);
    return (l2 > 1e-10) ? (v * inversesqrt(l2)) : vec3(0.0, 1.0, 0.0);
}

vec3 srgb_to_linear(vec3 srgb) {
    vec3 c = clamp(srgb, 0.0, 1.0);
    bvec3 cutoff = lessThanEqual(c, vec3(0.04045));
    vec3 low = c / 12.92;
    vec3 high = pow(max((c + 0.055) / 1.055, vec3(1e-6)), vec3(2.4));
    return mix(high, low, cutoff);
}

vec3 unpack_studio_ambient(vec2 lm_uv) {
    if (lm_uv.x < 0.5) return vec3(1.0);
    float packed_rg = floor(lm_uv.x - 1.0 + 0.5);
    float rq = floor(packed_rg / 256.0);
    float gq = packed_rg - rq * 256.0;
    float bq = floor(lm_uv.y + 0.5);
    return vec3(rq, gq, bq) * (2.0 / 254.0);
}

float eval_lightstyle(int idx) {
    int c = clamp(idx, 0, 11);
    vec4 v = pc.lightstyles[c >> 2];
    int comp = c & 3;
    if (comp == 0) return v.x;
    if (comp == 1) return v.y;
    if (comp == 2) return v.z;
    return v.w;
}

void main() {
    vec4 tex_srgb = texture(g_diffuse, in_uv);
    if (tex_srgb.a < 0.5) {
        discard;
    }

    int flags_bits = int(floor(pc.params.y + 0.5));
    bool is_fullbright = ((flags_bits & 1) != 0);
    vec3 geom_n = safe_normalize(in_normal);
    vec3 lin_alb = srgb_to_linear(tex_srgb.rgb);

    if (in_flags > 4.5 && in_flags < 6.0) {
        float ndl = max(dot(geom_n, normalize(vec3(0.45, 0.85, 0.35))), 0.0);
        vec3 ambient = is_fullbright ? vec3(1.0) : unpack_studio_ambient(in_lm_uv);
        vec3 studio_light = ambient * (vec3(0.42, 0.43, 0.46) + vec3(0.76, 0.74, 0.70) * ndl);
        out_classic_hdr = vec4(lin_alb * studio_light, 0.0);
        out_normal_rough = vec4(geom_n, 0.58);
        out_diffuse_albedo = vec4(lin_alb, 0.0);
        out_specular_albedo = vec4(0.04, 0.04, 0.04, 0.45);
        return;
    }

    float rough = 0.62;
    float metal = 0.25;
    float reactive = 0.20;
    float emissive_str = 0.0;
    if ((flags_bits & 64) != 0) {
        uint packed = floatBitsToUint(pc.params.w);
        rough = clamp(float(packed & 0xFFu) / 255.0, 0.04, 1.0);
        metal = clamp(float((packed >> 8u) & 0xFFu) / 255.0, 0.0, 1.0);
        reactive = clamp(float((packed >> 16u) & 0xFFu) / 255.0, 0.0, 1.0);
        uint mflags = (packed >> 24u) & 0xFFu;
        if ((mflags & 1u) != 0u) {
            emissive_str = float((mflags >> 1u) & 0x7Fu) * 0.25;
        }
    }

    vec3 lm_rgb = vec3(1.0);
    if (!is_fullbright && in_flags < 0.5) {
        int style_idx = clamp(int(floor(-in_flags + 0.5)), 0, 11);
        float ls = eval_lightstyle(style_idx);
        vec3 raw_lm = texture(g_lightmap, in_lm_uv).rgb;
        lm_rgb = srgb_to_linear(clamp(raw_lm * pc.params.x, 0.0, 2.5)) * max(ls, 0.0);
    }

    vec3 f0 = mix(vec3(0.04), max(lin_alb, vec3(0.04)), metal);
    out_classic_hdr = vec4(lin_alb * lm_rgb, 0.0);
    out_normal_rough = vec4(geom_n, rough);
    out_diffuse_albedo = vec4(lin_alb * (1.0 - metal), emissive_str);
    out_specular_albedo = vec4(f0, reactive);
}
