#version 450

layout(push_constant) uniform BspPushConstants {
    mat4 view_proj;
    vec4 params; // x = overbright_scale, y = bit0:fullbright | bit1:flashlight | bit2:srgb | bit3:trans_color | bit4:has_rendercolor | bit5:additive, z = time, w = alpha
    vec4 lightstyles[3]; // GoldSrc dynamic lightstyles 0..11 (or rendercolor in [2].yzw when bit4 set)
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

vec3 eval_dlights(vec3 world_pos, vec3 normal, float ndl_weight) {
    if (fx.fx_params.y > 0.5 || fx.fx_params.x < 0.5) {
        return vec3(0.0);
    }
    int count = clamp(int(floor(fx.fx_params.x + 0.5)), 0, 6);
    vec3 n = safe_normalize(normal);
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 6; ++i) {
        if (i >= count) break;
        vec4 pr = fx.dlight_pos_radius[i];
        if (pr.w <= 0.5) continue;
        vec3 to_light = pr.xyz - world_pos;
        float dist = length(to_light);
        if (dist >= pr.w) continue;
        float atten = 1.0 - (dist / pr.w);
        atten *= atten;
        float facing = 1.0;
        if (ndl_weight > 0.01 && dist > 1e-3) {
            float ndl = max(dot(n, to_light / dist), 0.0);
            facing = mix(1.0, 0.35 + 0.65 * ndl, ndl_weight);
        }
        vec4 cm = fx.dlight_color_min[i];
        sum += cm.rgb * max(atten * facing, cm.w);
    }
    return sum;
}

vec3 finalize_scene_rgb(vec3 lit_rgb, vec3 world_pos, bool is_srgb, bool is_additive) {
    vec3 c = max(lit_rgb, vec3(0.0));
    if (fx.camera_nvg.w > 0.5 && !is_additive) {
        float luma = dot(min(c, vec3(1.5)), vec3(0.299, 0.587, 0.114));
        float nvg_gain = pow(clamp(luma * 1.8 + 0.14, 0.0, 1.0), 0.62);
        c = mix(c, vec3(0.10, 0.96, 0.22) * nvg_gain + c * vec3(0.08, 0.45, 0.10), 0.88);
    }
    float fog_d = fx.fog_color_density.w;
    if (abs(fog_d) > 1e-6 && fx.fx_params.y < 0.5) {
        float cam_dist = length(world_pos - fx.camera_nvg.xyz);
        float fog_start = fx.fog_range_gamma.x;
        float fog_end = max(fx.fog_range_gamma.y, fog_start + 1.0);
        float linear_f = clamp((fog_end - cam_dist) / (fog_end - fog_start), 0.0, 1.0);
        float exp_f = (fog_d > 0.0) ? exp(-max(cam_dist - fog_start, 0.0) * fog_d) : 1.0;
        float fog_factor = clamp((fog_d > 0.0) ? min(linear_f, exp_f) : linear_f, 0.0, 1.0);
        c = is_additive ? (c * fog_factor) : mix(fx.fog_color_density.rgb, c, fog_factor);
    }
    c = clamp(c, 0.0, 1.0);
    float gamma_exp = fx.fog_range_gamma.z;
    float bright_lift = fx.fog_range_gamma.w;
    if (abs(gamma_exp - 1.0) > 0.005 || bright_lift > 0.001) {
        c = clamp(pow(max(c + vec3(bright_lift * (1.0 - c)), vec3(1e-6)), vec3(gamma_exp)), 0.0, 1.0);
    }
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
    bool is_trans_color = ((flags_bits & 8) != 0);
    bool has_render_color = ((flags_bits & 16) != 0);
    bool is_additive = ((flags_bits & 32) != 0);
    vec3 render_color = has_render_color ? pc.lightstyles[2].yzw : vec3(1.0);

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

    // Flag 5: GoldSrc MDL v10 Studio Model (translucent / additive / glowshell submodels)
    if (in_flags > 4.5 && in_flags < 5.5) {
        vec4 skin = texture(g_diffuse, sample_uv);
        if (skin.a < 0.01) {
            discard;
        }
        vec3 base_rgb = is_trans_color ? render_color : (skin.rgb * render_color);
        float ndl = max(dot(safe_normalize(in_normal), normalize(vec3(0.45, 0.85, 0.35))), 0.0);
        float muzzle = (pc.params.w < -0.01) ? abs(pc.params.w) : 0.0;
        vec3 ambient = is_fullbright ? vec3(1.0) : unpack_studio_ambient(in_lm_uv);
        if (fx.fx_params.y > 0.5 && !is_fullbright) {
            ambient *= fx.fog_color_density.rgb;
        }
        vec3 studio_light = ambient * (vec3(0.42, 0.43, 0.46) + vec3(0.76, 0.74, 0.70) * ndl)
                          + vec3(1.10, 0.78, 0.35) * muzzle;
        studio_light += eval_flashlight(flashlight_amt) + eval_dlights(in_world_pos, in_normal, 0.70);
        float out_alpha = (pc.params.w < -0.01) ? skin.a : (skin.a * pc.params.w);
        out_frag_color = vec4(finalize_scene_rgb(base_rgb * studio_light, in_world_pos, is_srgb, is_additive), out_alpha);
        return;
    }

    // Flag 6: Lightmapped & dynamic-point-lit oriented surface decals
    if (in_flags > 5.5 && in_flags < 6.5) {
        vec4 decal = texture(g_diffuse, sample_uv);
        if (decal.a < 0.01) {
            discard;
        }
        vec3 decal_light = is_fullbright ? vec3(1.0) : unpack_studio_ambient(in_lm_uv);
        decal_light += eval_flashlight(flashlight_amt) + eval_dlights(in_world_pos, in_normal, 0.55);
        vec3 col = finalize_scene_rgb(decal.rgb * decal_light, in_world_pos, is_srgb, false);
        out_frag_color = vec4(col, decal.a * max(pc.params.w, 0.0));
        return;
    }

    vec4 albedo = texture(g_diffuse, sample_uv);

    // Flag 2: Alpha-masked GoldSrc '{' textures
    if (in_flags > 1.5 && in_flags < 2.5 && albedo.a < 0.5) {
        discard;
    }

    vec3 base_rgb = is_trans_color ? render_color : (albedo.rgb * render_color);
    vec3 light = vec3(1.0);
    bool is_lit_world = (in_flags < 0.5) || (abs(in_flags - 2.0) < 0.5) || (in_flags >= 10.5);
    if (!is_fullbright && is_lit_world && !is_trans_color) {
        vec3 lm = textureLod(g_lightmap, in_lm_uv, 0.0).rgb;
        float ls = 1.0;
        if (in_flags >= 10.5) {
            int max_ls = has_render_color ? 8 : 11;
            int style_idx = clamp(int(floor(in_flags - 9.5)), 0, max_ls);
            ls = pc.lightstyles[style_idx / 4][style_idx % 4];
        }
        light = lm * pc.params.x * ls;
    } else if (is_fullbright) {
        float ndl = 0.75 + 0.25 * max(dot(safe_normalize(in_normal), normalize(vec3(0.4, 0.85, 0.35))), 0.0);
        light = vec3(ndl);
    }

    light += eval_flashlight(flashlight_amt) + eval_dlights(in_world_pos, in_normal, 0.65);

    vec3 color = finalize_scene_rgb(base_rgb * shimmer * light, in_world_pos, is_srgb, is_additive);
    out_frag_color = vec4(color, (is_trans_color ? 1.0 : albedo.a) * max(pc.params.w, 0.0));
}
