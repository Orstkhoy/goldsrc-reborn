// GoldSrc Reborn — Unified BSP v30 World Shader (HLSL -> SPIR-V for Vulkan)
// Supports authentic GoldSrc 2x overbright lightmap blending while staying ready
// for future modern dynamic lighting passes.

struct FramePushConstants {
    float4x4 view_proj;      // 64 bytes
    float4   params;         // 16 bytes: x = overbright_scale, y = fullbright (0/1), z = time, w = >0 flashlight / <0 -muzzle_flash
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
    float4 albedo = g_diffuse_tex.Sample(g_diffuse_sampler, input.uv);
    if (input.flags > 1.5 && input.flags < 2.5 && albedo.a < 0.5) {
        discard;
    }

    float3 light = float3(1.0, 1.0, 1.0);
    bool is_lit_world = (input.flags < 0.5) || (input.flags >= 10.5);
    if (pc.params.y < 0.5 && is_lit_world) {
        float3 lightmap = g_lightmap_tex.Sample(g_lightmap_sampler, input.lm_uv).rgb;
        float ls = 1.0;
        if (input.flags >= 10.5) {
            int style_idx = clamp((int)floor(input.flags - 9.5), 0, 11);
            ls = pc.lightstyles[style_idx / 4][style_idx % 4];
        }
        light = lightmap * pc.params.x * ls;
    } else if (pc.params.y >= 0.5) {
        float3 n = length(input.normal) > 1e-5 ? normalize(input.normal) : float3(0.0, 1.0, 0.0);
        float ndl = 0.75 + 0.25 * max(dot(n, normalize(float3(0.4, 0.85, 0.35))), 0.0);
        light = float3(ndl, ndl, ndl);
    }

    float3 lit = saturate(albedo.rgb * light);
    return float4(lit, 1.0);
}
