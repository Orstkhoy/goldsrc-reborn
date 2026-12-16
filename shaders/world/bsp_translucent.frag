#version 450

layout(push_constant) uniform BspPushConstants {
    mat4 view_proj;
    vec4 params; // x = overbright_scale, y = bit0: fullbright | bit1: flashlight | bit2: srgb_out, z = time, w = per-draw alpha
    vec4 lightstyles[3]; // GoldSrc dynamic lightstyles 0..11
} pc;

layout(set = 0, binding = 0) uniform sampler2D g_diffuse;
layout(set = 0, binding = 1) uniform sampler2D g_lightmap;

layout(location = 0) in vec3 in_normal;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_lm_uv;
layout(location = 3) flat in float in_flags;
layout(location = 4) in vec3 in_world_pos;
layout(location = 5) in vec4 in_clip_pos;

layout(location = 0) out vec4 out_frag_color;

vec3 safe_normalize(vec3 v) {
    return length(v) > 1e-5 ? normalize(v) : vec3(0.0, 1.0, 0.0);
}

vec3 srgb_to_linear(vec3 srgb) {
    vec3 c = clamp(srgb, 0.0, 1.0);
    bvec3 cutoff = lessThanEqual(c, vec3(0.04045));
    vec3 low = c / 12.92;
    vec3 high = pow((c + 0.055) / 1.055, vec3(2.4));
    return mix(high, low, cutoff);
}

vec3 encode_swapchain_rgb(vec3 gamma_rgb, bool is_srgb) {
    vec3 c = clamp(gamma_rgb, 0.0, 1.0);
    return is_srgb ? srgb_to_linear(c) : c;
}

vec3 eval_flashlight(float intensity) {
    if (intensity > 0.01 && in_clip_pos.w > 1.0) {
        vec2 ndc = in_clip_pos.xy / in_clip_pos.w;
        float sx = max(length(vec3(pc.view_proj[0][0], pc.view_proj[1][0], pc.view_proj[2][0])), 1e-4);
        float sy = max(length(vec3(pc.view_proj[0][1], pc.view_proj[1][1], pc.view_proj[2][1])), 1e-4);
        float r = length(vec2(ndc.x / sx, ndc.y / sy) * 1.3333333);
        float cone = 1.0 - smoothstep(0.08, 0.58, r);
        float atten = 1.0 - smoothstep(24.0, 560.0, in_clip_pos.w);
        return vec3(1.15, 1.12, 1.02) * (cone * atten * intensity);
    }
    return vec3(0.0);
}

void main() {
    int flags_bits = int(floor(pc.params.y + 0.5));
    bool is_fullbright = ((flags_bits & 1) != 0);
    float flashlight_amt = ((flags_bits & 2) != 0) ? 1.0 : 0.0;
    bool is_srgb = ((flags_bits & 4) != 0);

    vec2 sample_uv = in_uv;
    float shimmer = 1.0;

    // Flag 4: Animated GoldSrc !water / !slime sinusoidal UV warp
    if (in_flags > 3.5 && in_flags < 4.5) {
        float t = pc.params.z * 1.8;
        sample_uv += vec2(
            sin(in_uv.y * 6.2831 + t) * 0.045,
            cos(in_uv.x * 6.2831 + t * 1.15) * 0.045
        );
        shimmer = 0.92 + 0.08 * sin(in_world_pos.x * 0.05 + in_world_pos.z * 0.05 + t * 1.6);
    }

    // Flag 5: GoldSrc MDL v10 Studio Model (translucent / additive submodels)
    if (in_flags > 4.5 && in_flags < 6.0) {
        vec4 skin = texture(g_diffuse, sample_uv);
        if (skin.a < 0.01) {
            discard;
        }
        float ndl = max(dot(safe_normalize(in_normal), normalize(vec3(0.45, 0.85, 0.35))), 0.0);
        float muzzle = (pc.params.w < -0.01) ? abs(pc.params.w) : 0.0;
        vec3 studio_light = vec3(0.38, 0.40, 0.44)
                          + vec3(0.85, 0.80, 0.72) * ndl
                          + vec3(1.10, 0.78, 0.35) * muzzle;
        studio_light += eval_flashlight(flashlight_amt);
        float out_alpha = (pc.params.w < -0.01) ? skin.a : (skin.a * pc.params.w);
        out_frag_color = vec4(encode_swapchain_rgb(skin.rgb * studio_light, is_srgb), out_alpha);
        return;
    }

    vec4 albedo = texture(g_diffuse, sample_uv);

    // Flag 2: Alpha-masked GoldSrc '{' textures
    if (in_flags > 1.5 && in_flags < 2.5 && albedo.a < 0.5) {
        discard;
    }

    vec3 light = vec3(1.0);
    bool is_lit_world = (in_flags < 0.5) || (abs(in_flags - 2.0) < 0.5) || (in_flags >= 10.5);
    if (!is_fullbright && is_lit_world) {
        vec3 lm = textureLod(g_lightmap, in_lm_uv, 0.0).rgb;
        float ls = 1.0;
        if (in_flags >= 10.5) {
            int style_idx = clamp(int(floor(in_flags - 9.5)), 0, 11);
            ls = pc.lightstyles[style_idx / 4][style_idx % 4];
        }
        light = lm * pc.params.x * ls;
    } else if (is_fullbright) {
        float ndl = 0.75 + 0.25 * max(dot(safe_normalize(in_normal), normalize(vec3(0.4, 0.85, 0.35))), 0.0);
        light = vec3(ndl);
    }

    light += eval_flashlight(flashlight_amt);

    vec3 color = encode_swapchain_rgb(albedo.rgb * shimmer * light, is_srgb);
    out_frag_color = vec4(color, albedo.a * pc.params.w);
}
