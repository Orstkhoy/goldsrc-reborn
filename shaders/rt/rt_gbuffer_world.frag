#version 450

// =============================================================================
// GoldSrc Reborn — Vulkan 4-MRT TBDR-Safe RT G-Buffer Opaque Fragment Shader
// =============================================================================
// Zero `discard` in opaque shader so mobile TBDR Early-Z / HSR stays 100% intact.
// Uses exact `world_pipeline_layout_` & `BspPushConstants` (128 bytes).
//   location 0 : classic_scene_color    (RGBA16F) linear HDR lightmapped base, .a = transparency (0)
//   location 1 : world_normal_roughness (RGBA16F) .xyz = unit Y-up normal, .w = roughness [0.04..1]
//   location 2 : diffuse_albedo         (RGBA16F) .rgb = (1-m)*linear_albedo, .a = emissive_strength
//   location 3 : specular_albedo        (RGBA16F) .rgb = Fresnel F0, .a = reactive_weight [0..1]
// =============================================================================

layout(push_constant) uniform BspPushConstants {
    mat4 view_proj;
    vec4 params;         // x = overbright_scale, y = bit0:fullbright | bit1:flashlight | bit6:packed_mat, z = time, w = packed_mat_u32
    vec4 lightstyles[3]; // GoldSrc dynamic lightstyles 0..11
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

float calc_luma(vec3 srgb) {
    return dot(srgb, vec3(0.299, 0.587, 0.114));
}

vec3 srgb_to_linear(vec3 srgb) {
    vec3 c = clamp(srgb, 0.0, 1.0);
    bvec3 cutoff = lessThanEqual(c, vec3(0.04045));
    vec3 low = c / 12.92;
    vec3 high = pow(max((c + 0.055) / 1.055, vec3(1e-6)), vec3(2.4));
    return mix(high, low, cutoff);
}

vec3 unpack_studio_ambient(vec2 lm_uv) {
    if (lm_uv.x < 0.5) {
        return vec3(1.0);
    }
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

void unpack_material_hint(
    int flags_bits,
    out float roughness,
    out float metallic,
    out float reactive,
    out float emissive_strength
) {
    roughness = 0.78;
    metallic = 0.0;
    reactive = 0.0;
    emissive_strength = 0.0;
    if ((flags_bits & 64) != 0) {
        uint packed = floatBitsToUint(pc.params.w);
        roughness = clamp(float(packed & 0xFFu) / 255.0, 0.04, 1.0);
        metallic = clamp(float((packed >> 8u) & 0xFFu) / 255.0, 0.0, 1.0);
        reactive = clamp(float((packed >> 16u) & 0xFFu) / 255.0, 0.0, 1.0);
        uint mflags = (packed >> 24u) & 0xFFu;
        if ((mflags & 1u) != 0u) {
            emissive_strength = float((mflags >> 1u) & 0x7Fu) * 0.25;
        }
    }
}

vec3 perturb_micro_normal(vec3 n, vec2 uv, float center_luma, float bump_scale, out float out_micro_r) {
    out_micro_r = 0.0;
    if (bump_scale <= 0.0001) return n;
    ivec2 tsize = textureSize(g_diffuse, 0);
    if (tsize.x < 2 || tsize.y < 2) return n;

    vec3 dp_dx = dFdx(in_world_pos);
    vec3 dp_dy = dFdy(in_world_pos);
    vec2 duv_dx = dFdx(uv);
    vec2 duv_dy = dFdy(uv);

    vec2 texel = 1.0 / vec2(tsize);
    vec2 footprint = max(abs(duv_dx), abs(duv_dy));
    vec2 step_uv = max(texel, footprint * 0.55);
    float mip_fade = clamp(1.0 - max(footprint.x * float(tsize.x), footprint.y * float(tsize.y)) * 0.14, 0.0, 1.0);
    float eff_bump = bump_scale * mix(0.28, 1.0, mip_fade);

    float hL = calc_luma(textureGrad(g_diffuse, uv - vec2(step_uv.x, 0.0), duv_dx, duv_dy).rgb);
    float hR = calc_luma(textureGrad(g_diffuse, uv + vec2(step_uv.x, 0.0), duv_dx, duv_dy).rgb);
    float hD = calc_luma(textureGrad(g_diffuse, uv - vec2(0.0, step_uv.y), duv_dx, duv_dy).rgb);
    float hU = calc_luma(textureGrad(g_diffuse, uv + vec2(0.0, step_uv.y), duv_dx, duv_dy).rgb);

    float avg_nb = 0.25 * (hL + hR + hD + hU);
    float cavity = clamp((center_luma - avg_nb) * 4.2, -1.0, 1.0) * mip_fade;
    out_micro_r = (cavity < 0.0) ? (-cavity * 0.12) : (-cavity * 0.07);

    float det = duv_dx.x * duv_dy.y - duv_dx.y * duv_dy.x;
    if (abs(det) < 1e-8) return n;
    float inv_det = 1.0 / det;
    vec3 T = (dp_dx * duv_dy.y - dp_dy * duv_dx.y) * inv_det;
    vec3 B = (dp_dy * duv_dx.x - dp_dx * duv_dy.x) * inv_det;
    T = safe_normalize(T - n * dot(n, T));
    B = safe_normalize(B - n * dot(n, B));
    float dHdU = (hR - hL) * eff_bump;
    float dHdV = (hU - hD) * eff_bump;
    return safe_normalize(n - T * dHdU - B * dHdV);
}

void main() {
    int flags_bits = int(floor(pc.params.y + 0.5));
    bool is_fullbright = ((flags_bits & 1) != 0);

    // Flag 3: Sky brush fallback gradient
    if (in_flags > 2.5 && in_flags < 3.5) {
        vec3 dir = safe_normalize(in_world_pos);
        float h = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);
        vec3 sky_srgb = clamp(mix(vec3(0.78, 0.62, 0.45), vec3(0.20, 0.34, 0.58), pow(max(h, 1e-6), 0.68)), 0.0, 1.0);
        out_classic_hdr = vec4(srgb_to_linear(sky_srgb), 0.0);
        out_normal_rough = vec4(0.0, 0.0, 0.0, 1.0);
        out_diffuse_albedo = vec4(0.0);
        out_specular_albedo = vec4(0.0);
        return;
    }

    vec3 geom_n = safe_normalize(in_normal);

    // Flag 4: Animated GoldSrc !water / !slime
    if (in_flags > 3.5 && in_flags < 4.5) {
        float t = pc.params.z * 1.8;
        vec2 warped_uv = in_uv + vec2(
            sin(in_uv.y * 6.2831 + t) * 0.045,
            cos(in_uv.x * 6.2831 + t * 1.15) * 0.045
        );
        vec3 water_lin = srgb_to_linear(texture(g_diffuse, warped_uv).rgb);
        float shimmer = 0.92 + 0.08 * sin(in_world_pos.x * 0.05 + in_world_pos.z * 0.05 + t * 1.6);
        out_classic_hdr = vec4(water_lin * shimmer, 0.0);
        out_normal_rough = vec4(geom_n, 0.06);
        out_diffuse_albedo = vec4(water_lin * 0.85, 0.0);
        out_specular_albedo = vec4(0.04, 0.04, 0.04, 0.70);
        return;
    }

    // Flag 5: StudioMDL v10 dynamic actor/entity
    if (in_flags > 4.5 && in_flags < 6.0) {
        vec4 skin = texture(g_diffuse, in_uv);
        vec3 lin_alb = srgb_to_linear(skin.rgb);
        float ndl = max(dot(geom_n, normalize(vec3(0.45, 0.85, 0.35))), 0.0);
        vec3 ambient = is_fullbright ? vec3(1.0) : unpack_studio_ambient(in_lm_uv);
        vec3 studio_light = ambient * (vec3(0.42, 0.43, 0.46) + vec3(0.76, 0.74, 0.70) * ndl);
        bool is_chrome = (in_flags > 5.25);
        float rough = is_chrome ? 0.18 : 0.60;
        float metal = is_chrome ? 0.85 : 0.08;
        vec3 f0 = mix(vec3(0.04), max(lin_alb, vec3(0.04)), metal);
        out_classic_hdr = vec4(lin_alb * studio_light, 0.0);
        out_normal_rough = vec4(geom_n, rough);
        out_diffuse_albedo = vec4(lin_alb * (1.0 - metal), 0.0);
        out_specular_albedo = vec4(f0, 0.45);
        return;
    }

    // Standard static / brush BSP surface
    float rough, metal, reactive, emissive_str;
    unpack_material_hint(flags_bits, rough, metal, reactive, emissive_str);

    vec4 tex_srgb = texture(g_diffuse, in_uv);
    vec3 lin_alb = srgb_to_linear(tex_srgb.rgb);
    float micro_r = 0.0;
    float bump_scale = (emissive_str > 0.001) ? 0.0 : ((rough < 0.45 && metal < 0.25) ? 0.09 : 0.16);
    vec3 N = perturb_micro_normal(geom_n, in_uv, calc_luma(tex_srgb.rgb), bump_scale, micro_r);
    rough = clamp(rough + micro_r, 0.04, 1.0);

    vec3 lm_rgb = vec3(1.0);
    if (!is_fullbright && in_flags < 0.5) {
        int style_idx = clamp(int(floor(-in_flags + 0.5)), 0, 11);
        float ls = eval_lightstyle(style_idx);
        vec3 raw_lm = texture(g_lightmap, in_lm_uv).rgb;
        lm_rgb = srgb_to_linear(clamp(raw_lm * pc.params.x, 0.0, 2.5)) * max(ls, 0.0);
    }

    vec3 f0 = mix(vec3(0.04), max(lin_alb, vec3(0.04)), metal);
    out_classic_hdr = vec4(lin_alb * lm_rgb, 0.0);
    out_normal_rough = vec4(N, rough);
    out_diffuse_albedo = vec4(lin_alb * (1.0 - metal), emissive_str);
    out_specular_albedo = vec4(f0, reactive);
}
