// GoldSrc Reborn — Unified BSP v30 World Shader (HLSL -> SPIR-V for Vulkan)
// Supports authentic GoldSrc 2x overbright lightmap blending while staying ready
// for future modern dynamic lighting passes.

struct FramePushConstants {
    float4x4 view_proj;
    float    overbright_scale; // Classic GoldSrc uses ~2.0 overbright scaling
    float    gamma;
    float2   _pad;
};

[[vk::push_constant]]
ConstantBuffer<FramePushConstants> pc;

[[vk::binding(0, 0)]] Texture2D<float4> g_albedo_tex;
[[vk::binding(1, 0)]] Texture2D<float4> g_lightmap_tex;
[[vk::binding(2, 0)]] SamplerState      g_linear_sampler;

struct VSInput {
    float3 position : POSITION;
    float2 uv       : TEXCOORD0;
    float2 lm_uv    : TEXCOORD1;
};

struct VSOutput {
    float4 clip_pos : SV_POSITION;
    float2 uv       : TEXCOORD0;
    float2 lm_uv    : TEXCOORD1;
};

VSOutput vs_main(VSInput input) {
    VSOutput output;
    output.clip_pos = mul(pc.view_proj, float4(input.position, 1.0));
    output.uv       = input.uv;
    output.lm_uv    = input.lm_uv;
    return output;
}

float4 ps_main(VSOutput input) : SV_TARGET {
    float4 albedo   = g_albedo_tex.Sample(g_linear_sampler, input.uv);
    float3 lightmap = g_lightmap_tex.Sample(g_linear_sampler, input.lm_uv).rgb;

    float3 lit = albedo.rgb * lightmap * pc.overbright_scale;
    return float4(lit, albedo.a);
}
