#pragma once

#if defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12

#include <string>

namespace gsr::rhi::dx12 {

// ============================================================================
// Embedded SM 5.0 MRT G-Buffer HLSL Shaders (docs/specs/RAY_TRACING.md §3 & §4)
//
// Primary visibility rasterization writing all DLSS-RR / FSR 4 / SVGF guide
// buffers in a single geometry pass:
//   SV_TARGET0 : WorldNormalRoughness (R16G16B16A16_FLOAT) .xyz=unit Y-up N, .w=roughness
//   SV_TARGET1 : DiffuseAlbedo        (R16G16B16A16_FLOAT) .rgb=(1-m)*lin_albedo, .w=class/emissive
//   SV_TARGET2 : SpecularAlbedo       (R16G16B16A16_FLOAT) .rgb=F0, .w=metallic
//   SV_TARGET3 : LinearDepth          (R32_FLOAT)          camera-space depth in GoldSrc units (sky=far)
//   SV_TARGET4 : MotionVectors        (R16G16_FLOAT)       unjittered (prev_uv - cur_uv) * (render_w, render_h)
//   SV_TARGET5 : ReactiveMask         (R8_UNORM)           temporal reactivity [0, 1]
//   SV_TARGET6 : TransparencyMask     (R8_UNORM)           transparency & composition weight [0, 1]
//   SV_TARGET7 : SceneColorHDR        (R16G16B16A16_FLOAT) pre-exposed linear baked/emissive base (Hybrid mode)
//
// Supports:
//   - Static world vertices (vs_gbuffer_static: prev_pos == cur_pos)
//   - Dynamic moving brush submodels & skinned MDL entities (vs_gbuffer_dynamic: Slot 1 prev_pos stream)
//   - Rotational-only skybox reprojection (vs_gbuffer_skybox / ps_gbuffer_skybox)
//   - Viewmodel isolation with zero world motion vectors + reactive=1.0 (vs_gbuffer_viewmodel / ps_gbuffer_viewmodel)
//   - Strict Early-Z preservation on opaque geometry (zero discard in ps_gbuffer_opaque)
//   - Cotangent-frame Sobel micro-bump, micro-roughness cavity modulation, 4-octave Gerstner water ripples,
//     and glossy gunmetal viewmodel PBR
// ============================================================================
inline constexpr const char* kRtGbufferHlslPart1 = R"HLSL(
cbuffer RtGbufferFrameCB : register(b0) {
    column_major float4x4 cur_vp_jittered;
    column_major float4x4 cur_vp_unjittered;
    column_major float4x4 prev_vp_unjittered;
    column_major float4x4 cur_vp_rot_unjittered;
    column_major float4x4 prev_vp_rot_unjittered;
    float4 render_size_inv;    // xy = (render_w, render_h), zw = (1/render_w, 1/render_h)
    float4 camera_pos_near;    // xyz = camera_pos_yup, w = near_plane (4.0)
    float4 camera_params;      // x = far_plane (16384.0), y = pre_exposure, z = overbright, w = time_sec
    float4 flags_params;       // x = fullbright, y = reset_history, z = flashlight, w = is_viewmodel
    float4 lightstyles[3];     // 12 classic GoldSrc lightstyles
    float4 pad_cb[5];
};

cbuffer RtGbufferDrawCB : register(b1) {
    uint   material_index;
    uint   draw_flags;         // bit0:has_mat, bit1:dyn_ent, bit2:viewmodel, bit3:trans, bit4:add, bit5:has_rc, bit6:trans_col
    float  alpha_override;
    float  reactive_override;
    float  transparency_override;
    float3 render_color;
};

struct RtMaterialGpu {
    float  roughness;
    float  metallic;
    float  reactive_weight;
    float  transparency_weight;
    float3 emissive_rgb;
    float  emissive_strength;
    float3 f0_rgb;
    uint   surface_flags;
    uint   material_class;
    uint3  pad;
};

Texture2D<float4> g_diffuse                  : register(t0);
Texture2D<float4> g_lightmap                 : register(t1);
StructuredBuffer<RtMaterialGpu> g_materials  : register(t2);
SamplerState g_diffuse_sampler               : register(s0);
SamplerState g_lightmap_sampler              : register(s1);

struct VSStaticInput {
    float3 pos    : POSITION;
    float3 normal : NORMAL;
    float2 uv     : TEXCOORD0;
    float2 lm_uv  : TEXCOORD1;
    float  flags  : TEXCOORD2;
};

struct VSDynamicInput {
    float3 pos           : POSITION;
    float3 normal        : NORMAL;
    float2 uv            : TEXCOORD0;
    float2 lm_uv         : TEXCOORD1;
    float  flags         : TEXCOORD2;
    float4 prev_pos_flag : TEXCOORD3; // xyz = previous frame world pos (Y-up), w > 0.5 if valid
};

struct VSSkyboxInput {
    float3 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

struct VSOutput {
    float4 clip_pos        : SV_POSITION;
    float3 normal          : NORMAL;
    float2 uv              : TEXCOORD0;
    float2 lm_uv           : TEXCOORD1;
    nointerpolation float flags : TEXCOORD2;
    float3 world_pos       : TEXCOORD3;
    float4 cur_clip_unjit  : TEXCOORD4;
    float4 prev_clip_unjit : TEXCOORD5;
};

struct VSSkyboxOutput {
    float4 clip_pos        : SV_POSITION;
    float2 uv              : TEXCOORD0;
    float4 cur_clip_unjit  : TEXCOORD1;
    float4 prev_clip_unjit : TEXCOORD2;
};

struct PSOutput {
    float4 world_normal_roughness : SV_TARGET0;
    float4 diffuse_albedo         : SV_TARGET1;
    float4 specular_albedo        : SV_TARGET2;
    float  linear_depth           : SV_TARGET3;
    float2 motion_vectors         : SV_TARGET4;
    float  reactive_mask          : SV_TARGET5;
    float  transparency_mask      : SV_TARGET6;
    float4 scene_color_hdr        : SV_TARGET7;
};

float3 safe_normalize(float3 v) {
    float len = length(v);
    return (len > 1e-5) ? (v / len) : float3(0.0, 1.0, 0.0);
}

float calc_luma(float3 srgb) {
    return dot(srgb, float3(0.299, 0.587, 0.114));
}

float3 srgb_to_linear(float3 c) {
    float3 sc = saturate(c);
    float3 lo = sc / 12.92;
    float3 hi = pow(max((sc + 0.055) / 1.055, float3(0.0, 0.0, 0.0)), 2.4);
    return lerp(hi, lo, step(sc, float3(0.04045, 0.04045, 0.04045)));
}

float eval_lightstyle(int idx) {
    uint clamped = (uint)clamp(idx, 0, 11);
    float4 v = lightstyles[clamped >> 2u];
    uint c = clamped & 3u;
    if (c == 0u) return v.x;
    if (c == 1u) return v.y;
    if (c == 2u) return v.z;
    return v.w;
}

float3 unpack_studio_ambient(float2 lm_uv) {
    if (lm_uv.x < 0.5) {
        return float3(1.0, 1.0, 1.0);
    }
    float packed_rg = floor(lm_uv.x - 1.0 + 0.5);
    float rq = floor(packed_rg / 256.0);
    float gq = packed_rg - rq * 256.0;
    float bq = floor(lm_uv.y + 0.5);
    return float3(rq, gq, bq) * (2.0 / 254.0);
}

float compute_linear_depth(float d_ndc) {
    float z_near = max(camera_pos_near.w, 0.01);
    float z_far  = max(camera_params.x, z_near + 1.0);
    float denom  = max(z_far - saturate(d_ndc) * (z_far - z_near), 1e-4);
    return clamp((z_near * z_far) / denom, z_near, z_far);
}

float2 compute_motion_pixels(float4 cur_clip, float4 prev_clip, bool zero_motion) {
    if (zero_motion || flags_params.y > 0.5) {
        return float2(0.0, 0.0);
    }
    float cur_w  = (abs(cur_clip.w)  > 1e-6) ? cur_clip.w  : (cur_clip.w  < 0.0 ? -1e-6 : 1e-6);
    float prev_w = (abs(prev_clip.w) > 1e-6) ? prev_clip.w : (prev_clip.w < 0.0 ? -1e-6 : 1e-6);
    float2 cur_ndc  = cur_clip.xy  / cur_w;
    float2 prev_ndc = prev_clip.xy / prev_w;
    float2 cur_uv   = float2(cur_ndc.x  * 0.5 + 0.5, 0.5 - cur_ndc.y  * 0.5);
    float2 prev_uv  = float2(prev_ndc.x * 0.5 + 0.5, 0.5 - prev_ndc.y * 0.5);
    return (prev_uv - cur_uv) * render_size_inv.xy;
}

RtMaterialGpu fetch_material() {
    RtMaterialGpu m;
    if ((draw_flags & 1u) != 0u) {
        m = g_materials[material_index];
    } else {
        m.roughness = ((draw_flags & 2u) != 0u || (draw_flags & 4u) != 0u) ? 0.62 : 0.85;
        m.metallic = 0.0;
        m.reactive_weight = ((draw_flags & 4u) != 0u) ? 1.0 : 0.0;
        m.transparency_weight = 0.0;
        m.emissive_rgb = float3(0.0, 0.0, 0.0);
        m.emissive_strength = 0.0;
        m.f0_rgb = float3(0.04, 0.04, 0.04);
        m.surface_flags = 0u;
        m.material_class = 0u;
        m.pad = uint3(0u, 0u, 0u);
    }
    return m;
}

float get_micro_bump_scale(RtMaterialGpu mat, float transp) {
    // Sky (class 12), glass/translucent, and emissive surfaces receive zero micro-bump
    if (mat.material_class == 12u || transp > 0.05 || mat.emissive_strength > 0.001) {
        return 0.0;
    }
    // Smooth architectural/tech surfaces (tile, computer, glossy non-metallic panels)
    if (mat.roughness < 0.45 && mat.metallic < 0.25) {
        return 0.09;
    }
    // Concrete, brick, wood, metal, vent, grate
    return 0.16;
}

float3 perturb_micro_normal(
    float3 n,
    float2 uv,
    float3 dp_dx,
    float3 dp_dy,
    float2 duv_dx,
    float2 duv_dy,
    float center_luma,
    float bump_scale,
    out float out_micro_r)
{
    out_micro_r = 0.0;
    if (bump_scale <= 0.0001) {
        return n;
    }

    uint tw = 1u;
    uint th = 1u;
    g_diffuse.GetDimensions(tw, th);
    if (tw < 2u || th < 2u) {
        return n;
    }

    // Use pixel-footprint-clamped finite difference so 1024px HD textures never sub-pixel alias at low/mid render res
    float2 texel = float2(1.0 / (float)tw, 1.0 / (float)th);
    float2 footprint = max(abs(duv_dx), abs(duv_dy));
    float2 step_uv = max(texel, footprint * 0.55);
    float mip_fade = saturate(1.0 - max(footprint.x * (float)tw, footprint.y * (float)th) * 0.14);
    float eff_bump = bump_scale * lerp(0.28, 1.0, mip_fade);
    float hL = calc_luma(g_diffuse.SampleGrad(g_diffuse_sampler, uv - float2(step_uv.x, 0.0), duv_dx, duv_dy).rgb);
    float hR = calc_luma(g_diffuse.SampleGrad(g_diffuse_sampler, uv + float2(step_uv.x, 0.0), duv_dx, duv_dy).rgb);
    float hD = calc_luma(g_diffuse.SampleGrad(g_diffuse_sampler, uv - float2(0.0, step_uv.y), duv_dx, duv_dy).rgb);
    float hU = calc_luma(g_diffuse.SampleGrad(g_diffuse_sampler, uv + float2(0.0, step_uv.y), duv_dx, duv_dy).rgb);

    // Texture-driven micro-roughness modulation: dark crevices/grout roughen (+0.12), raised polished surfaces shine (-0.07)
    float avg_neighbor = 0.25 * (hL + hR + hD + hU);
    float cavity = clamp((center_luma - avg_neighbor) * 4.2, -1.0, 1.0) * mip_fade;
    out_micro_r = (cavity < 0.0) ? (-cavity * 0.12) : (-cavity * 0.07);

    float det = duv_dx.x * duv_dy.y - duv_dx.y * duv_dy.x;
    if (abs(det) < 1e-8) {
        return n;
    }

    float inv_det = 1.0 / det;
    float3 T = (dp_dx * duv_dy.y - dp_dy * duv_dx.y) * inv_det;
    float3 B = (dp_dy * duv_dx.x - dp_dx * duv_dy.x) * inv_det;

    // Orthogonalize tangent & bitangent against geometric normal
    T -= n * dot(T, n);
    B -= n * dot(B, n);
    float t_len2 = dot(T, T);
    float b_len2 = dot(B, B);
    if (t_len2 < 1e-10 || b_len2 < 1e-10) {
        return n;
    }
    T *= rsqrt(t_len2);
    B *= rsqrt(b_len2);

    float dh_du = clamp((hR - hL) * 0.5, -0.35, 0.35);
    float dh_dv = clamp((hU - hD) * 0.5, -0.35, 0.35);
    float slope_scale = eff_bump * 2.5;
    float3 n_out = safe_normalize(n - (T * (dh_du * slope_scale) + B * (dh_dv * slope_scale)));
    if (dot(n_out, n) < 0.90) {
        n_out = safe_normalize(lerp(n, n_out, 0.65));
        if (dot(n_out, n) < 0.90) {
            float3 ortho = n_out - n * dot(n_out, n);
            float o_len = length(ortho);
            n_out = (o_len > 1e-5)
                ? safe_normalize(n * 0.90 + (ortho / o_len) * 0.43588989)
                : n;
        }
    }
    return n_out;
}

)HLSL";

inline constexpr const char* kRtGbufferHlslPart1b = R"HLSL(
// Official NVIDIA DLSS-RR EnvBRDFApprox2 [Ray Tracing Gems, Ch. 32 / ProgrammingGuideDLSS_RR.md §4.2.1]
float3 env_brdf_approx2(float3 spec_f0, float alpha, float NoV) {
    float nv = abs(NoV);
    float4 X = float4(1.0, nv, nv * nv, nv * nv * nv);
    float4 Y = float4(1.0, alpha, alpha * alpha, alpha * alpha * alpha);
    float2x2 M1 = float2x2(0.99044, -1.28514, 1.29678, -0.755907);
    float3x3 M2 = float3x3(1.0, 2.92338, 59.4188, 20.3225, -27.0302, 222.592, 121.563, 626.13, 316.627);
    float2x2 M3 = float2x2(0.0365463, 3.32707, 9.0632, -9.04756);
    float3x3 M4 = float3x3(1.0, 3.59685, -1.36772, 9.04401, -16.3174, 9.22949, 5.56589, 19.7886, -20.2123);
    float bias  = dot(mul(M1, X.xy), Y.xy) / max(dot(mul(M2, X.xyw), Y.xyw), 1e-6);
    float scale = dot(mul(M3, X.xy), Y.xy) / max(dot(mul(M4, X.xzw), Y.xyw), 1e-6);
    bias *= saturate(spec_f0.g * 50.0);
    return saturate(spec_f0 * max(0.0, scale) + max(0.0, bias));
}

float3 eval_water_ripple_normal(float3 base_n, float3 world_pos, float time_sec) {
    float2 p = world_pos.xz;
    float t = time_sec * 1.4;

    float2 d1 = float2(0.840,  0.542);
    float2 d2 = float2(-0.622, 0.783);
    float2 d3 = float2(0.312, -0.950);
    float2 d4 = float2(-0.912, -0.410);

    float ph1 = dot(p, d1) * 0.045 + t * 1.65;
    float ph2 = dot(p, d2) * 0.095 + t * 2.20;
    float ph3 = dot(p, d3) * 0.195 - t * 3.10;
    float ph4 = dot(p, d4) * 0.410 + t * 4.35;

    float2 g1 = d1 * (cos(ph1) * (1.0 + 0.30 * sin(ph1)) * 0.048);
    float2 g2 = d2 * (cos(ph2) * (1.0 + 0.30 * sin(ph2)) * 0.036);
    float2 g3 = d3 * (cos(ph3) * (1.0 + 0.25 * sin(ph3)) * 0.024);
    float2 g4 = d4 * (cos(ph4) * 0.015);

    float2 grad = g1 + g2 + g3 + g4;
    return safe_normalize(base_n + float3(-grad.x, 0.0, -grad.y));
}

VSOutput vs_gbuffer_static(VSStaticInput input) {
    VSOutput o;
    float4 world4 = float4(input.pos, 1.0);
    o.clip_pos        = mul(cur_vp_jittered, world4);
    o.normal          = input.normal;
    o.uv              = input.uv;
    o.lm_uv           = input.lm_uv;
    o.flags           = input.flags;
    o.world_pos       = input.pos;
    o.cur_clip_unjit  = mul(cur_vp_unjittered, world4);
    o.prev_clip_unjit = mul(prev_vp_unjittered, world4);
    return o;
}

VSOutput vs_gbuffer_dynamic(VSDynamicInput input) {
    VSOutput o;
    float4 cur_world4  = float4(input.pos, 1.0);
    float3 prev_world3 = (input.prev_pos_flag.w > 0.5) ? input.prev_pos_flag.xyz : input.pos;
    float4 prev_world4 = float4(prev_world3, 1.0);
    o.clip_pos        = mul(cur_vp_jittered, cur_world4);
    o.normal          = input.normal;
    o.uv              = input.uv;
    o.lm_uv           = input.lm_uv;
    o.flags           = input.flags;
    o.world_pos       = input.pos;
    o.cur_clip_unjit  = mul(cur_vp_unjittered, cur_world4);
    o.prev_clip_unjit = mul(prev_vp_unjittered, prev_world4);
    return o;
}

VSOutput vs_gbuffer_viewmodel(VSStaticInput input) {
    VSOutput o;
    float4 pos4 = float4(input.pos, 1.0);
    float4 clip = mul(cur_vp_unjittered, pos4);
    o.clip_pos        = clip;
    o.normal          = input.normal;
    o.uv              = input.uv;
    o.lm_uv           = input.lm_uv;
    o.flags           = input.flags;
    o.world_pos       = input.pos;
    o.cur_clip_unjit  = clip;
    o.prev_clip_unjit = clip;
    return o;
}

VSSkyboxOutput vs_gbuffer_skybox(VSSkyboxInput input) {
    VSSkyboxOutput o;
    float4 pos4 = float4(input.pos, 1.0);
    float4 cur_clip  = mul(cur_vp_rot_unjittered, pos4);
    float4 prev_clip = mul(prev_vp_rot_unjittered, pos4);
    o.clip_pos        = float4(cur_clip.xy, cur_clip.w, cur_clip.w);
    o.uv              = input.uv;
    o.cur_clip_unjit  = cur_clip;
    o.prev_clip_unjit = prev_clip;
    return o;
}

PSOutput shade_gbuffer_common(VSOutput input, float4 tex_sample, bool is_viewmodel) {
    // Evaluate screen-space derivatives in uniform control flow before branching
    float3 dp_dx  = ddx(input.world_pos);
    float3 dp_dy  = ddy(input.world_pos);
    float2 duv_dx = ddx(input.uv);
    float2 duv_dy = ddy(input.uv);

    PSOutput o = (PSOutput)0;
    float pre_exp = max(camera_params.y, 1e-4);
    float overbright = camera_params.z;
    bool is_fullbright = (flags_params.x > 0.5);
    RtMaterialGpu mat = fetch_material();

    // Flag 3: Procedural sky fallback brush surface
    if (input.flags > 2.5 && input.flags < 3.5) {
        float3 dir = safe_normalize(input.world_pos - camera_pos_near.xyz);
        float h = saturate(dir.y * 0.5 + 0.5);
        float3 sky_srgb = lerp(float3(0.78, 0.62, 0.45), float3(0.20, 0.34, 0.58), pow(h, 0.68));
        o.world_normal_roughness = float4(0.0, 0.0, 0.0, 1.0);
        o.diffuse_albedo         = float4(0.0, 0.0, 0.0, 12.0);
        o.specular_albedo        = float4(0.0, 0.0, 0.0, 0.0);
        o.linear_depth           = camera_params.x;
        o.motion_vectors         = compute_motion_pixels(input.cur_clip_unjit, input.prev_clip_unjit, is_viewmodel);
        o.reactive_mask          = 0.0;
        o.transparency_mask      = 0.0;
        o.scene_color_hdr        = float4(srgb_to_linear(sky_srgb) * pre_exp, 1.0);
    } else {
        float3 n = safe_normalize(input.normal);
        float roughness = clamp(mat.roughness, 0.04, 0.94);
        float metallic  = saturate(mat.metallic);
        float reactive  = mat.reactive_weight;
        float transp    = mat.transparency_weight;

        float3 base_srgb = tex_sample.rgb;
        if ((draw_flags & 64u) != 0u) {
            base_srgb = render_color;
        } else if ((draw_flags & 32u) != 0u) {
            base_srgb *= render_color;
        }

        // Flag 4: Animated GoldSrc !water / !slime surface
        bool is_water = (input.flags > 3.5 && input.flags < 4.5);
        if (is_viewmodel) {
            float micro_r = 0.0;
            n = perturb_micro_normal(n, input.uv, dp_dx, dp_dy, duv_dx, duv_dy,
                                     calc_luma(base_srgb), 0.16, micro_r);
            roughness = clamp(0.24 + micro_r, 0.16, 0.42);
            metallic  = 0.62;
            reactive  = 1.0;
            transp    = 0.0;
        } else if (is_water) {
            n = eval_water_ripple_normal(n, input.world_pos, camera_params.w);
            roughness = 0.03;
            reactive  = max(reactive, 0.70);
        } else {
            float3 geom_n = n;
            float bump_scale = get_micro_bump_scale(mat, transp);
            float micro_r = 0.0;
            n = perturb_micro_normal(n, input.uv, dp_dx, dp_dy, duv_dx, duv_dy,
                                     calc_luma(base_srgb), bump_scale, micro_r);
            float3 view_dir = safe_normalize(camera_pos_near.xyz - input.world_pos);
            if (dot(geom_n, view_dir) > 0.001 && dot(n, view_dir) < 0.05) {
                float t_graz = saturate((0.05 - dot(n, view_dir)) / max(dot(geom_n, view_dir) - dot(n, view_dir), 1e-4));
                n = safe_normalize(lerp(n, geom_n, t_graz));
            }
            roughness = clamp(roughness + micro_r, 0.04, 0.94);
        }

        float3 lin_albedo = srgb_to_linear(base_srgb);
        float3 diffuse_albedo = (1.0 - metallic) * lin_albedo;
        float3 base_f0 = is_viewmodel ? float3(0.04, 0.04, 0.04) : max(mat.f0_rgb, float3(0.04, 0.04, 0.04));
        float3 f0 = lerp(base_f0, lin_albedo, metallic);

)HLSL";

inline constexpr const char* kRtGbufferHlslPart2 = R"HLSL(
        // Per-pixel chroma-aware metallic/enamel masking: painted markings on industrial
        // metal (red crosses, yellow hazard stripes, colored signage) become dielectric paint
        // while neutral steel/aluminum stays true brushed metal.
        float cmax = max(base_srgb.r, max(base_srgb.g, base_srgb.b));
        float cmin = min(base_srgb.r, min(base_srgb.g, base_srgb.b));
        float chroma_sat = (cmax > 1e-4) ? ((cmax - cmin) / cmax) : 0.0;
        if (metallic > 0.15 && !is_viewmodel && !is_water && transp <= 0.05 && mat.material_class != 12u) {
            if (chroma_sat > 0.18) {
                float paint_w = smoothstep(0.18, 0.48, chroma_sat);
                metallic *= (1.0 - 0.85 * paint_w);
                roughness = lerp(roughness, 0.44, 0.65 * paint_w);
                diffuse_albedo = (1.0 - metallic) * lin_albedo;
                f0 = lerp(base_f0, lin_albedo, metallic);
            }
        }

        // Pack material class (0..13) or emissive intensity (16.0 + strength) losslessly in FP16 .w
        float packed_class_or_emissive = (mat.emissive_strength > 0.001)
            ? (16.0 + min(mat.emissive_strength, 2000.0))
            : float(mat.material_class);

        // Compute pre-exposed linear baked lightmap / studio base radiance for Hybrid mode (r_rt_mode 1)
        float3 base_light_lin = float3(1.0, 1.0, 1.0);
        bool is_studio = (input.flags > 4.5 && input.flags < 6.0) || ((draw_flags & 2u) != 0u) || is_viewmodel;
        bool is_lit_world = (input.flags < 0.5) || (abs(input.flags - 2.0) < 0.5) || (input.flags >= 10.5);
        if (is_studio) {
            float ndl = max(dot(n, normalize(float3(0.45, 0.85, 0.35))), 0.0);
            float3 ambient = is_fullbright ? float3(1.0, 1.0, 1.0) : unpack_studio_ambient(input.lm_uv);
            float3 studio_srgb = ambient * (float3(0.42, 0.43, 0.46) + float3(0.76, 0.74, 0.70) * ndl);
            base_light_lin = srgb_to_linear(saturate(studio_srgb));
        } else if (!is_fullbright && is_lit_world) {
            float3 lm_srgb = g_lightmap.SampleLevel(g_lightmap_sampler, input.lm_uv, 0.0).rgb;
            float ls = 1.0;
            if (input.flags >= 10.5) {
                int style_idx = clamp((int)floor(input.flags - 9.5), 0, 11);
                ls = eval_lightstyle(style_idx);
            }
            base_light_lin = srgb_to_linear(saturate(lm_srgb * overbright * ls));
        } else if (is_fullbright) {
            float ndl = 0.75 + 0.25 * max(dot(n, normalize(float3(0.40, 0.85, 0.35))), 0.0);
            base_light_lin = float3(ndl, ndl, ndl);
        }

        float3 emissive_lin = mat.emissive_rgb * mat.emissive_strength;
        float3 base_hdr = (lin_albedo * base_light_lin + emissive_lin) * pre_exp;

        if (!is_viewmodel) {
            if (reactive_override >= 0.0) {
                reactive = reactive_override;
            }
            if (transparency_override >= 0.0) {
                transp = transparency_override;
            }
        }

        float3 view_n_dir = safe_normalize(camera_pos_near.xyz - input.world_pos);
        float  nov_brdf   = saturate(dot(n, view_n_dir));
        float3 spec_alb_rr = env_brdf_approx2(f0, roughness * roughness, nov_brdf);

        o.world_normal_roughness = float4(n, roughness);
        o.diffuse_albedo         = float4(diffuse_albedo, packed_class_or_emissive);
        o.specular_albedo        = float4(spec_alb_rr, metallic);
        o.linear_depth           = compute_linear_depth(input.clip_pos.z);
        o.motion_vectors         = compute_motion_pixels(input.cur_clip_unjit, input.prev_clip_unjit, is_viewmodel);
        o.reactive_mask          = saturate(reactive);
        o.transparency_mask      = saturate(transp);
        o.scene_color_hdr        = float4(base_hdr, saturate(tex_sample.a * alpha_override));
    }
    return o;
}

float2 maybe_warp_uv(VSOutput input) {
    if (input.flags > 3.5 && input.flags < 4.5) {
        float t = camera_params.w * 1.8;
        return input.uv + float2(
            sin(input.uv.y * 6.2831 + t) * 0.045,
            cos(input.uv.x * 6.2831 + t * 1.15) * 0.045
        );
    }
    return input.uv;
}

PSOutput ps_gbuffer_opaque(VSOutput input) {
    // Strictly zero discard in opaque pass to preserve hardware Early-Z / HSR.
    float4 tex_sample = g_diffuse.Sample(g_diffuse_sampler, maybe_warp_uv(input));
    return shade_gbuffer_common(input, tex_sample, false);
}

PSOutput ps_gbuffer_alphatest(VSOutput input) {
    float4 tex_sample = g_diffuse.Sample(g_diffuse_sampler, maybe_warp_uv(input));
    if (tex_sample.a < 0.5) {
        discard;
    }
    return shade_gbuffer_common(input, tex_sample, false);
}

PSOutput ps_gbuffer_translucent(VSOutput input) {
    float4 tex_sample = g_diffuse.Sample(g_diffuse_sampler, maybe_warp_uv(input));
    float out_alpha = ((draw_flags & 64u) != 0u) ? alpha_override : (tex_sample.a * alpha_override);
    if (out_alpha < 0.01) {
        discard;
    }
    PSOutput o = shade_gbuffer_common(input, tex_sample, false);
    o.reactive_mask     = max(o.reactive_mask, ((draw_flags & 16u) != 0u) ? 0.75 : 0.65);
    o.transparency_mask = max(o.transparency_mask, saturate(out_alpha));
    o.scene_color_hdr.a = saturate(out_alpha);
    return o;
}

PSOutput ps_gbuffer_viewmodel(VSOutput input) {
    float4 tex_sample = g_diffuse.Sample(g_diffuse_sampler, input.uv);
    if (tex_sample.a < 0.5 && (draw_flags & 8u) != 0u) {
        discard;
    }
    return shade_gbuffer_common(input, tex_sample, true);
}

PSOutput ps_gbuffer_skybox(VSSkyboxOutput input) {
    PSOutput o = (PSOutput)0;
    float pre_exp = max(camera_params.y, 1e-4);
    float3 sky_srgb = g_diffuse.Sample(g_diffuse_sampler, input.uv).rgb;
    o.world_normal_roughness = float4(0.0, 0.0, 0.0, 1.0);
    o.diffuse_albedo         = float4(0.0, 0.0, 0.0, 12.0);
    o.specular_albedo        = float4(0.0, 0.0, 0.0, 0.0);
    o.linear_depth           = camera_params.x;
    o.motion_vectors         = compute_motion_pixels(input.cur_clip_unjit, input.prev_clip_unjit, false);
    o.reactive_mask          = 0.0;
    o.transparency_mask      = 0.0;
    o.scene_color_hdr        = float4(srgb_to_linear(sky_srgb) * pre_exp, 1.0);
    return o;
}
)HLSL";

inline const std::string& rt_gbuffer_hlsl_source() {
    static const std::string src =
        std::string(kRtGbufferHlslPart1) +
        std::string(kRtGbufferHlslPart1b) +
        std::string(kRtGbufferHlslPart2);
    return src;
}

// ============================================================================
// Embedded SM 5.0 Composite + Guide-Buffer Debug Visualizer Compute Shader
// Fallback used automatically if external DXIL composite_dxil is not supplied,
// enabling full r_rt_debug 1..10 visualization and linear ACES HDR -> HudlessColor
// tonemapping using the exact unified RT compute root signature!
// ============================================================================
inline constexpr const char* kRtCompositeDebugCsHlslSource = R"HLSL(
cbuffer RtFrameCB : register(b0) {
    column_major float4x4 view_proj;
    column_major float4x4 inv_view_proj;
    column_major float4x4 prev_view_proj;
    float4 camera_pos_near;
    float4 camera_fwd_far;
    float4 camera_right_fov;
    float4 camera_up_aspect;
    float4 sky_ambient_time;
    float4 sun_dir_has_sun;
    float4 sun_color_pre_exp;
    float4 jitter_mvec_scale;
    float4 dims_and_inv;
    float4 display_dims_and_inv;
    float4 pad_frame[10];
};

cbuffer RtDispatchPC : register(b1) {
    uint  render_width;
    uint  render_height;
    uint  display_width;
    uint  display_height;
    uint  rt_mode;
    uint  debug_view;
    uint  feature_flags;
    uint  pass_param;
    uint  frame_counter;
    uint  light_count;
    uint  material_count;
    uint  history_parity;
    float pre_exposure;
    float camera_near;
    float camera_far;
    float mip_lod_bias;
};

Texture2D<float>  g_linear_depth      : register(t3);
Texture2D<float2> g_motion_vectors    : register(t4);
Texture2D<float4> g_normal_roughness  : register(t5);
Texture2D<float4> g_diffuse_albedo    : register(t6);
Texture2D<float4> g_specular_albedo   : register(t7);
Texture2D<float>  g_spec_hit_dist     : register(t8);
Texture2D<float>  g_reactive_mask     : register(t9);
Texture2D<float>  g_transparency_mask : register(t10);
Texture2D<float4> g_raw_diffuse       : register(t11);
Texture2D<float4> g_raw_specular      : register(t12);
Texture2D<float4> g_denoised_diffuse  : register(t13);
Texture2D<float4> g_denoised_specular : register(t14);

RWTexture2D<float4> g_scene_color_hdr    : register(u0);
RWTexture2D<float4> g_upscaled_color_hdr : register(u1);
RWTexture2D<float4> g_hudless_color      : register(u2);

SamplerState g_linear_clamp : register(s0);
SamplerState g_point_clamp  : register(s1);

float3 linear_to_srgb(float3 c) {
    float3 x = max(c, float3(0.0, 0.0, 0.0));
    float3 lo = x * 12.92;
    float3 hi = 1.055 * pow(x, 1.0 / 2.4) - 0.055;
    return saturate(lerp(hi, lo, step(x, float3(0.0031308, 0.0031308, 0.0031308))));
}

float3 aces_tonemap(float3 hdr) {
    float3 x = max(hdr, float3(0.0, 0.0, 0.0));
    float3 num = x * (2.51 * x + 0.03);
    float3 den = x * (2.43 * x + 0.59) + 0.14;
    return saturate(num / max(den, float3(1e-5, 1e-5, 1e-5)));
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= display_width || tid.y >= display_height) {
        return;
    }

    float inv_pre_exp = 1.0 / max(pre_exposure, 1e-4);

    // kRtFlagToneMapUpscaled (1u << 9u = 512u): post-upscaler HDR tonemap only
    if ((feature_flags & 512u) != 0u && debug_view == 0u) {
        float3 up_hdr = g_denoised_diffuse.Load(int3(tid.xy, 0)).rgb;
        float3 ldr = linear_to_srgb(aces_tonemap(up_hdr * inv_pre_exp));
        g_hudless_color[tid.xy] = float4(ldr, 1.0);
        return;
    }

    float2 uv = (float2(tid.xy) + 0.5) / max(float2(display_width, display_height), float2(1.0, 1.0));
    float  lin_d   = g_linear_depth.SampleLevel(g_point_clamp, uv, 0.0);
    float2 mvec    = g_motion_vectors.SampleLevel(g_point_clamp, uv, 0.0);
    float4 nr      = g_normal_roughness.SampleLevel(g_point_clamp, uv, 0.0);
    float4 diff_a  = g_diffuse_albedo.SampleLevel(g_linear_clamp, uv, 0.0);
    float4 spec_a  = g_specular_albedo.SampleLevel(g_linear_clamp, uv, 0.0);
    float  hit_d   = g_spec_hit_dist.SampleLevel(g_point_clamp, uv, 0.0);
    float  react   = g_reactive_mask.SampleLevel(g_point_clamp, uv, 0.0);
    float  transp  = g_transparency_mask.SampleLevel(g_point_clamp, uv, 0.0);
    float4 raw_d   = g_raw_diffuse.SampleLevel(g_linear_clamp, uv, 0.0);
    float4 raw_s   = g_raw_specular.SampleLevel(g_linear_clamp, uv, 0.0);
    float4 den_d   = g_denoised_diffuse.SampleLevel(g_linear_clamp, uv, 0.0);
    float4 den_s   = g_denoised_specular.SampleLevel(g_linear_clamp, uv, 0.0);

    bool is_sky = (length(nr.xyz) < 0.01) || (lin_d >= camera_far * 0.995);

    // Combine demodulated or direct RT radiance in linear HDR
    bool use_denoised = ((feature_flags & 64u) != 0u);
    float3 rt_diff = use_denoised ? den_d.rgb : raw_d.rgb;
    float3 rt_spec = use_denoised ? den_s.rgb : raw_s.rgb;
    float3 hdr_rgb = rt_diff + rt_spec;

    // Fallback visualization when RT lighting pass has not yet populated raw/denoised buffers
    if (dot(hdr_rgb, float3(1.0, 1.0, 1.0)) <= 1e-5 && !is_sky) {
        float ndl = 0.25 + 0.75 * max(dot(normalize(nr.xyz), normalize(sun_dir_has_sun.xyz)), 0.0);
        hdr_rgb = (diff_a.rgb * (ndl + sky_ambient_time.rgb)) * pre_exposure;
    }

    // kRtFlagPreUpscalerCompose (1u << 10u = 1024u): write pre-exposed render-res HDR + basic fallback
    if ((feature_flags & 1024u) != 0u && debug_view == 0u) {
        if (tid.x < render_width && tid.y < render_height) {
            float2 r_uv = (float2(tid.xy) + 0.5) / max(float2(render_width, render_height), float2(1.0, 1.0));
            float4 r_nr = g_normal_roughness.SampleLevel(g_point_clamp, r_uv, 0.0);
            float  r_d  = g_linear_depth.SampleLevel(g_point_clamp, r_uv, 0.0);
            float4 r_da = g_diffuse_albedo.SampleLevel(g_linear_clamp, r_uv, 0.0);
            float3 r_dd = use_denoised ? g_denoised_diffuse.SampleLevel(g_linear_clamp, r_uv, 0.0).rgb
                                       : g_raw_diffuse.SampleLevel(g_linear_clamp, r_uv, 0.0).rgb;
            float3 r_ds = use_denoised ? g_denoised_specular.SampleLevel(g_linear_clamp, r_uv, 0.0).rgb
                                       : g_raw_specular.SampleLevel(g_linear_clamp, r_uv, 0.0).rgb;
            float3 r_hdr = r_dd + r_ds;
            bool r_sky = (length(r_nr.xyz) < 0.01) || (r_d >= camera_far * 0.995);
            if (dot(r_hdr, float3(1.0, 1.0, 1.0)) <= 1e-5 && !r_sky) {
                float ndl = 0.25 + 0.75 * max(dot(normalize(r_nr.xyz), normalize(sun_dir_has_sun.xyz)), 0.0);
                r_hdr = (r_da.rgb * (ndl + sky_ambient_time.rgb)) * pre_exposure;
            }
            g_scene_color_hdr[tid.xy] = float4(r_hdr, 1.0);
        }
        g_hudless_color[tid.xy] = float4(linear_to_srgb(aces_tonemap(hdr_rgb * inv_pre_exp)), 1.0);
        return;
    }

    if (tid.x < render_width && tid.y < render_height && render_width == display_width && render_height == display_height) {
        g_scene_color_hdr[tid.xy] = float4(hdr_rgb, 1.0);
    }
    g_upscaled_color_hdr[tid.xy] = float4(hdr_rgb, 1.0);

    // Default tonemapped pre-UI output
    float3 ldr_out = linear_to_srgb(aces_tonemap(hdr_rgb * inv_pre_exp));

    // Live r_rt_debug 1..10 guide-buffer visualizations
    if (debug_view == 1u) {
        float log_z = saturate(log2(max(lin_d / max(camera_near, 0.1), 1.0)) / log2(max(camera_far / max(camera_near, 0.1), 2.0)));
        ldr_out = float3(1.0 - log_z, 1.0 - log_z, 1.0 - log_z);
    } else if (debug_view == 2u) {
        float2 mv_vis = saturate(mvec * 0.04 + 0.5);
        float mag = saturate(length(mvec) * 0.08);
        ldr_out = float3(mv_vis.x, mv_vis.y, mag);
    } else if (debug_view == 3u) {
        ldr_out = is_sky ? float3(0.05, 0.08, 0.16) : saturate(nr.xyz * 0.5 + 0.5);
    } else if (debug_view == 4u) {
        float r = saturate(nr.w);
        ldr_out = float3(r, r, r);
    } else if (debug_view == 5u) {
        ldr_out = linear_to_srgb(diff_a.rgb);
    } else if (debug_view == 6u) {
        ldr_out = linear_to_srgb(spec_a.rgb * 2.0);
    } else if (debug_view == 7u) {
        float h = (hit_d > 0.001) ? saturate(log2(1.0 + hit_d) / 11.0) : 0.0;
        ldr_out = float3(h, h * 0.85, 1.0 - h * 0.5) * step(0.001, hit_d);
    } else if (debug_view == 8u) {
        ldr_out = float3(saturate(react), saturate(transp), 0.0);
    } else if (debug_view == 9u) {
        ldr_out = linear_to_srgb(aces_tonemap((raw_d.rgb + raw_s.rgb) * inv_pre_exp));
    } else if (debug_view == 10u) {
        ldr_out = linear_to_srgb(aces_tonemap((den_d.rgb + den_s.rgb) * inv_pre_exp));
    }

    g_hudless_color[tid.xy] = float4(ldr_out, 1.0);
}
)HLSL";

} // namespace gsr::rhi::dx12

#endif // defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12
