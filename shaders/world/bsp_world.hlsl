// GoldSrc Reborn — Unified BSP v30 World Shader (HLSL reference synced with dx12_shaders.hpp)
// Supports authentic GoldSrc 2x overbright lightmap blending, Flag 2 alpha-mask,
// Flag 3 sky fallback, Flag 4 water warp, Flag 5 MDL studio lighting + R_LightPoint ambient,
// Flag 6 lightmapped decals, 3D dynamic point lights, env_fog, NightVision, gamma/brightness,
// kRenderTransColor + rendercolor, and underwater clip-space warp.

struct FramePushConstants {
    float4x4 view_proj;      // 64 bytes
    float4   params;         // 16 bytes
    float4   lightstyles[3]; // 48 bytes
};                           // Total: 128 bytes

[[vk::push_constant]]
ConstantBuffer<FramePushConstants> pc;

struct SceneFxConstants {
    float4 dlight_pos_radius[6];
    float4 dlight_color_min[6];
    float4 fog_color_density;
    float4 fog_range_gamma;
    float4 camera_nvg;
    float4 fx_params;
};

[[vk::binding(0, 1)]]
ConstantBuffer<SceneFxConstants> fx;

[[vk::combinedImageSampler]][[vk::binding(0, 0)]] Texture2D<float4> g_diffuse_tex;
[[vk::combinedImageSampler]][[vk::binding(0, 0)]] SamplerState      g_diffuse_sampler;
[[vk::combinedImageSampler]][[vk::binding(1, 0)]] Texture2D<float4> g_lightmap_tex;
[[vk::combinedImageSampler]][[vk::binding(1, 0)]] SamplerState      g_lightmap_sampler;

struct VSInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal   : NORMAL;
    [[vk::location(2)]] float2 uv       : TEXCOORD0;
    [[vk::location(3)]] float2 lm_uv    : TEXCOORD1;
    [[vk::location(4)]] float  flags    : TEXCOORD2;
};

struct VSOutput {
    float4 clip_pos  : SV_POSITION;
    [[vk::location(0)]] float3 normal    : NORMAL;
    [[vk::location(1)]] float2 uv        : TEXCOORD0;
    [[vk::location(2)]] float2 lm_uv     : TEXCOORD1;
    [[vk::location(3)]] float  flags     : TEXCOORD2;
    [[vk::location(4)]] float3 world_pos : TEXCOORD3;
    [[vk::location(5)]] float4 clip_out  : TEXCOORD4;
};

float3 safe_normalize(float3 v) {
    return length(v) > 1e-5 ? normalize(v) : float3(0.0, 1.0, 0.0);
}

float3 unpack_studio_ambient(float2 lm_uv) {
    if (lm_uv.x < 0.5) return float3(1.0, 1.0, 1.0);
    float packed_rg = floor(lm_uv.x - 1.0 + 0.5);
    float rq = floor(packed_rg / 256.0);
    float gq = packed_rg - rq * 256.0;
    float bq = floor(lm_uv.y + 0.5);
    return float3(rq, gq, bq) * (2.0 / 254.0);
}

float3 eval_dlights(float3 world_pos, float3 normal, float ndl_weight) {
    if (fx.fx_params.y > 0.5 || fx.fx_params.x < 0.5) return float3(0.0, 0.0, 0.0);
    int count = clamp((int)floor(fx.fx_params.x + 0.5), 0, 6);
    float3 n = safe_normalize(normal);
    float3 sum = float3(0.0, 0.0, 0.0);
    [unroll]
    for (int i = 0; i < 6; ++i) {
        if (i < count) {
            float4 pr = fx.dlight_pos_radius[i];
            if (pr.w > 0.5) {
                float3 to_light = pr.xyz - world_pos;
                float dist = length(to_light);
                if (dist < pr.w) {
                    float atten = 1.0 - (dist / pr.w);
                    atten *= atten;
                    float facing = 1.0;
                    if (ndl_weight > 0.01 && dist > 1e-3) {
                        float ndl = max(dot(n, to_light / dist), 0.0);
                        facing = lerp(1.0, 0.35 + 0.65 * ndl, ndl_weight);
                    }
                    float4 cm = fx.dlight_color_min[i];
                    sum += cm.rgb * max(atten * facing, cm.w);
                }
            }
        }
    }
    return sum;
}

float3 finalize_scene_rgb(float3 lit_rgb, float3 world_pos, bool is_additive) {
    float3 c = max(lit_rgb, float3(0.0, 0.0, 0.0));
    if (fx.camera_nvg.w > 0.5 && !is_additive) {
        float luma = dot(min(c, float3(1.5, 1.5, 1.5)), float3(0.299, 0.587, 0.114));
        float nvg_gain = pow(saturate(luma * 1.8 + 0.14), 0.62);
        c = lerp(c, float3(0.10, 0.96, 0.22) * nvg_gain + c * float3(0.08, 0.45, 0.10), 0.88);
    }
    float fog_d = fx.fog_color_density.w;
    if (abs(fog_d) > 1e-6 && fx.fx_params.y < 0.5) {
        float cam_dist = length(world_pos - fx.camera_nvg.xyz);
        float fog_start = fx.fog_range_gamma.x;
        float fog_end = max(fx.fog_range_gamma.y, fog_start + 1.0);
        float linear_f = saturate((fog_end - cam_dist) / (fog_end - fog_start));
        float exp_f = (fog_d > 0.0) ? exp(-max(cam_dist - fog_start, 0.0) * fog_d) : 1.0;
        float fog_factor = saturate((fog_d > 0.0) ? min(linear_f, exp_f) : linear_f);
        c = is_additive ? (c * fog_factor) : lerp(fx.fog_color_density.rgb, c, fog_factor);
    }
    c = saturate(c);
    float gamma_exp = fx.fog_range_gamma.z;
    float bright_lift = fx.fog_range_gamma.w;
    if (abs(gamma_exp - 1.0) > 0.005 || bright_lift > 0.001) {
        c = saturate(pow(max(c + bright_lift * (1.0 - c), float3(0.0, 0.0, 0.0)), gamma_exp));
    }
    return c;
}

float eval_lightstyle(int idx) {
    int clamped = clamp(idx, 0, 11);
    float4 v = pc.lightstyles[clamped / 4];
    int c = clamped - (clamped / 4) * 4;
    if (c == 0) return v.x;
    if (c == 1) return v.y;
    if (c == 2) return v.z;
    return v.w;
}

float3 eval_flashlight(float4 clip_out, float intensity) {
    if (intensity > 0.01 && clip_out.w > 1.0) {
        float2 ndc = clip_out.xy / clip_out.w;
        float r = length(ndc);
        float cone = 1.0 - smoothstep(0.08, 0.58, r);
        float atten = 1.0 - smoothstep(24.0, 560.0, clip_out.w);
        return float3(1.15, 1.12, 1.02) * (cone * atten * intensity);
    }
    return float3(0.0, 0.0, 0.0);
}

VSOutput vs_main(VSInput input) {
    VSOutput output;
    float4 clip = mul(pc.view_proj, float4(input.position, 1.0));
    if (fx.fx_params.z > 0.5 && fx.fx_params.y < 0.5 && clip.w > 0.1) {
        float wt = fx.fx_params.w;
        clip.x += sin(input.position.y * 0.045 + wt * 2.6) * 0.018 * clip.w;
        clip.y += cos(input.position.x * 0.045 + input.position.z * 0.045 + wt * 2.2) * 0.018 * clip.w;
    }
    output.clip_pos  = clip;
    output.normal    = input.normal;
    output.uv        = input.uv;
    output.lm_uv     = input.lm_uv;
    output.flags     = input.flags;
    output.world_pos = input.position;
    output.clip_out  = clip;
    return output;
}

float4 ps_main(VSOutput input) : SV_TARGET {
    if (input.flags > 2.5 && input.flags < 3.5) {
        float3 dir = safe_normalize(input.world_pos);
        float h = saturate(dir.y * 0.5 + 0.5);
        float3 horizon = float3(0.78, 0.62, 0.45);
        float3 zenith  = float3(0.20, 0.34, 0.58);
        return float4(lerp(horizon, zenith, pow(h, 0.68)), 1.0);
    }
    if (input.flags > 3.5 && input.flags < 4.5) {
        float t = pc.params.z * 1.8;
        float2 warped_uv = input.uv + float2(
            sin(input.uv.y * 6.2831 + t) * 0.045,
            cos(input.uv.x * 6.2831 + t * 1.15) * 0.045
        );
        float3 water_rgb = g_diffuse_tex.Sample(g_diffuse_sampler, warped_uv).rgb;
        float shimmer = 0.92 + 0.08 * sin(input.world_pos.x * 0.05 + input.world_pos.z * 0.05 + t * 1.6);
        float3 water_lit = water_rgb * shimmer * (float3(1.0, 1.0, 1.0) + eval_dlights(input.world_pos, input.normal, 0.35));
        return float4(finalize_scene_rgb(water_lit, input.world_pos, false), 1.0);
    }
    if (input.flags > 4.5 && input.flags < 6.0) {
        float4 skin = g_diffuse_tex.Sample(g_diffuse_sampler, input.uv);
        if (skin.a < 0.5) discard;
        float ndl = max(dot(safe_normalize(input.normal), normalize(float3(0.45, 0.85, 0.35))), 0.0);
        float muzzle = (pc.params.w < -0.01) ? abs(pc.params.w) : 0.0;
        float3 ambient = (pc.params.y >= 0.5) ? float3(1.0, 1.0, 1.0) : unpack_studio_ambient(input.lm_uv);
        if (fx.fx_params.y > 0.5 && pc.params.y < 0.5) ambient *= fx.fog_color_density.rgb;
        float3 studio_light = ambient * (float3(0.42, 0.43, 0.46) + float3(0.76, 0.74, 0.70) * ndl)
                            + float3(1.10, 0.78, 0.35) * muzzle
                            + eval_flashlight(input.clip_out, max(pc.params.w, 0.0))
                            + eval_dlights(input.world_pos, input.normal, 0.70);
        return float4(finalize_scene_rgb(skin.rgb * studio_light, input.world_pos, false), 1.0);
    }
    float4 albedo = g_diffuse_tex.Sample(g_diffuse_sampler, input.uv);
    if (input.flags > 1.5 && input.flags < 2.5 && albedo.a < 0.5) discard;
    float3 light = float3(1.0, 1.0, 1.0);
    bool is_lit_world = (input.flags < 0.5) || (abs(input.flags - 2.0) < 0.5) || (input.flags >= 10.5);
    if (pc.params.y < 0.5 && is_lit_world) {
        float3 lightmap = g_lightmap_tex.SampleLevel(g_lightmap_sampler, input.lm_uv, 0.0).rgb;
        float ls = (input.flags >= 10.5) ? eval_lightstyle((int)floor(input.flags - 9.5)) : 1.0;
        light = lightmap * pc.params.x * ls;
    } else if (pc.params.y >= 0.5) {
        float ndl = 0.75 + 0.25 * max(dot(safe_normalize(input.normal), normalize(float3(0.4, 0.85, 0.35))), 0.0);
        light = float3(ndl, ndl, ndl);
    }
    light += eval_flashlight(input.clip_out, max(pc.params.w, 0.0)) + eval_dlights(input.world_pos, input.normal, 0.65);
    return float4(finalize_scene_rgb(albedo.rgb * light, input.world_pos, false), 1.0);
}
