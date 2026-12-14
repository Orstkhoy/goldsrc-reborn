// GoldSrc Reborn — Unified BSP v30 World Shader (HLSL -> SPIR-V for Vulkan)
// Synced with kWorldHlslSource in engine/rhi/src/dx12/dx12_device.cpp.
// Supports authentic GoldSrc 2x overbright lightmap blending, Flag 2 alpha-mask,
// Flag 3 sky fallback, Flag 4 water warp, Flag 5 MDL studio lighting + muzzle flash,
// dynamic lightstyles 0..11, HEV flashlight cone, and translucent/additive passes.

struct FramePushConstants {
    float4x4 view_proj;      // 64 bytes
    float4   params;         // 16 bytes: x = overbright_scale, y = fullbright (0/1 or bitmask in ps_translucent), z = time, w = >0 flashlight / <0 -muzzle_flash / alpha in ps_translucent
    float4   lightstyles[3]; // 48 bytes: GoldSrc dynamic lightstyles 0..11
};                           // Total: 128 bytes (matches BspPushConstants in vk_device.cpp)

[[vk::push_constant]]
ConstantBuffer<FramePushConstants> pc;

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
    output.clip_pos  = mul(pc.view_proj, float4(input.position, 1.0));
    output.normal    = input.normal;
    output.uv        = input.uv;
    output.lm_uv     = input.lm_uv;
    output.flags     = input.flags;
    output.world_pos = input.position;
    output.clip_out  = output.clip_pos;
    return output;
}

float4 ps_main(VSOutput input) : SV_TARGET {
    // Flag 3: Sky fallback horizon gradient
    if (input.flags > 2.5 && input.flags < 3.5) {
        float3 dir = safe_normalize(input.world_pos);
        float h = saturate(dir.y * 0.5 + 0.5);
        float3 horizon = float3(0.78, 0.62, 0.45);
        float3 zenith  = float3(0.20, 0.34, 0.58);
        return float4(lerp(horizon, zenith, pow(h, 0.68)), 1.0);
    }

    // Flag 4: Animated GoldSrc !water / !slime sinusoidal UV warp
    if (input.flags > 3.5 && input.flags < 4.5) {
        float t = pc.params.z * 1.8;
        float2 warped_uv = input.uv + float2(
            sin(input.uv.y * 6.2831 + t) * 0.045,
            cos(input.uv.x * 6.2831 + t * 1.15) * 0.045
        );
        float3 water_rgb = g_diffuse_tex.Sample(g_diffuse_sampler, warped_uv).rgb;
        float shimmer = 0.92 + 0.08 * sin(input.world_pos.x * 0.05 + input.world_pos.z * 0.05 + t * 1.6);
        return float4(saturate(water_rgb * shimmer), 1.0);
    }

    // Flag 5: GoldSrc MDL v10 Studio Model
    if (input.flags > 4.5 && input.flags < 6.0) {
        float4 skin = g_diffuse_tex.Sample(g_diffuse_sampler, input.uv);
        if (skin.a < 0.5) {
            discard;
        }
        float ndl = max(dot(safe_normalize(input.normal), normalize(float3(0.45, 0.85, 0.35))), 0.0);
        float muzzle = (pc.params.w < -0.01) ? abs(pc.params.w) : 0.0;
        float3 studio_light = float3(0.38, 0.40, 0.44)
                            + float3(0.85, 0.80, 0.72) * ndl
                            + float3(1.10, 0.78, 0.35) * muzzle;
        studio_light += eval_flashlight(input.clip_out, max(pc.params.w, 0.0));
        return float4(saturate(skin.rgb * studio_light), 1.0);
    }

    float4 albedo = g_diffuse_tex.Sample(g_diffuse_sampler, input.uv);

    // Flag 2: Alpha-masked GoldSrc '{' textures
    if (input.flags > 1.5 && input.flags < 2.5 && albedo.a < 0.5) {
        discard;
    }

    float3 light = float3(1.0, 1.0, 1.0);
    bool is_lit_world = (input.flags < 0.5) || (abs(input.flags - 2.0) < 0.5) || (input.flags >= 10.5);
    if (pc.params.y < 0.5 && is_lit_world) {
        float3 lightmap = g_lightmap_tex.SampleLevel(g_lightmap_sampler, input.lm_uv, 0.0).rgb;
        float ls = 1.0;
        if (input.flags >= 10.5) {
            int style_idx = (int)floor(input.flags - 9.5);
            ls = eval_lightstyle(style_idx);
        }
        light = lightmap * pc.params.x * ls;
    } else if (pc.params.y >= 0.5) {
        float ndl = 0.75 + 0.25 * max(dot(safe_normalize(input.normal), normalize(float3(0.4, 0.85, 0.35))), 0.0);
        light = float3(ndl, ndl, ndl);
    }

    light += eval_flashlight(input.clip_out, max(pc.params.w, 0.0));
    float3 lit = saturate(albedo.rgb * light);
    return float4(lit, 1.0);
}

float4 ps_translucent(VSOutput input) : SV_TARGET {
    float2 sample_uv = input.uv;
    float shimmer = 1.0;

    if (input.flags > 3.5 && input.flags < 4.5) {
        float t = pc.params.z * 1.8;
        sample_uv += float2(
            sin(input.uv.y * 6.2831 + t) * 0.045,
            cos(input.uv.x * 6.2831 + t * 1.15) * 0.045
        );
        shimmer = 0.92 + 0.08 * sin(input.world_pos.x * 0.05 + input.world_pos.z * 0.05 + t * 1.6);
    }

    // Flag 5: GoldSrc MDL v10 Studio Model (translucent / additive submodels)
    if (input.flags > 4.5 && input.flags < 6.0) {
        float4 skin = g_diffuse_tex.Sample(g_diffuse_sampler, sample_uv);
        if (skin.a < 0.01) {
            discard;
        }
        float ndl = max(dot(safe_normalize(input.normal), normalize(float3(0.45, 0.85, 0.35))), 0.0);
        float muzzle = (pc.params.w < -0.01) ? abs(pc.params.w) : 0.0;
        float flashlight_amt = (pc.params.y >= 1.5) ? 1.0 : 0.0;
        float3 studio_light = float3(0.38, 0.40, 0.44)
                            + float3(0.85, 0.80, 0.72) * ndl
                            + float3(1.10, 0.78, 0.35) * muzzle;
        studio_light += eval_flashlight(input.clip_out, flashlight_amt);
        float out_alpha = (pc.params.w < -0.01) ? skin.a : (skin.a * pc.params.w);
        return float4(saturate(skin.rgb * studio_light), out_alpha);
    }

    float4 albedo = g_diffuse_tex.Sample(g_diffuse_sampler, sample_uv);

    if (input.flags > 1.5 && input.flags < 2.5 && albedo.a < 0.5) {
        discard;
    }

    bool is_fullbright = (fmod(floor(pc.params.y + 0.5), 2.0) >= 0.5);
    float flashlight_amt = (pc.params.y >= 1.5) ? 1.0 : 0.0;

    float3 light = float3(1.0, 1.0, 1.0);
    bool is_lit_world = (input.flags < 0.5) || (abs(input.flags - 2.0) < 0.5) || (input.flags >= 10.5);
    if (!is_fullbright && is_lit_world) {
        float3 lm = g_lightmap_tex.SampleLevel(g_lightmap_sampler, input.lm_uv, 0.0).rgb;
        float ls = 1.0;
        if (input.flags >= 10.5) {
            int style_idx = (int)floor(input.flags - 9.5);
            ls = eval_lightstyle(style_idx);
        }
        light = lm * pc.params.x * ls;
    } else if (is_fullbright) {
        float ndl = 0.75 + 0.25 * max(dot(safe_normalize(input.normal), normalize(float3(0.4, 0.85, 0.35))), 0.0);
        light = float3(ndl, ndl, ndl);
    }

    light += eval_flashlight(input.clip_out, flashlight_amt);
    return float4(saturate(albedo.rgb * shimmer * light), albedo.a * pc.params.w);
}
