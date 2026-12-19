// ============================================================================
// GoldSrc Reborn - RT Linear HDR Composite, Bloom, SEUS/ACES Tonemap & Debug (SM 6.5)
// ============================================================================
// Target : cs_6_5, entry `main`, [numthreads(8, 8, 1)]
// ABI    : 1:1 with Dx12RtContext unified compute root signature
//          (dx12_rt_context.hpp & dx12_rt_gbuffer.cpp:
//           kRtTableCompositeSvgf / kRtTableCompositeRaw / kRtTableCompositeUpscaled).
//          Dispatched at display resolution (g_display_width x g_display_height),
//          or render resolution (g_render_width x g_render_height) during
//          kRtFlagPreUpscalerCompose.
//
// Modes (g_rt_mode):
//   1 (Hybrid)      : Re-modulates demodulated Hybrid diffuse (classic lightmap
//                     * RTAO + RT dynamic-light diffuse) by crisp full linear
//                     albedo + RT specular reflections.
//   2 (FullRelight) : Linear HDR denoised (or raw) diffuse * DiffuseAlbedo
//                     + Specular + Emissive (unpacked from DiffuseAlbedo.w > 16).
//
// Production Paths (g_debug_view == 0):
//   - kRtFlagPreUpscalerCompose : Dispatched at RENDER resolution. Reads 1:1
//                                 render-res guide & RT buffers, composes pure
//                                 un-bloomed pre-exposed linear HDR into
//                                 outSceneColorHDR[px] (u0) for DLSS-RR/FSR-RR,
//                                 plus basic ACES fallback into outHudlessColor[px]
//                                 when px < display dims.
//   - kRtFlagToneMapUpscaled    : Reads display-res pre-exposed linear HDR from
//                                 g_denoised_diffuse (t13 = upscaled_color_hdr_),
//                                 applies 16-tap golden-angle dual-radius HDR
//                                 Bloom + Cinematic SEUS/ACES Filmic tonemap +
//                                 neutral/warm grading + sRGB, writes ONLY
//                                 outHudlessColor[px] (u2).
//   - Default (SVGF / Native)   : Writes pure un-bloomed pre-exposed linear HDR
//                                 into outSceneColorHDR[px] (if px < render dims)
//                                 & outUpscaledColorHDR[px], and full 16-tap HDR
//                                 Bloom + Cinematic SEUS/ACES Filmic tonemap +
//                                 grading + sRGB into outHudlessColor[px].
//
// Debug Views (g_debug_view, matches gsr::rhi::RayTracingDebugView 0..10):
//   0 = Off (normal composite)       6 = SpecularAlbedo
//   1 = LinearDepth                  7 = SpecularHitDist
//   2 = MotionVectors (false-color)  8 = ReactiveMask
//   3 = WorldNormals                 9 = RawNoisyRT
//   4 = Roughness                   10 = DenoisedRT
//   5 = DiffuseAlbedo
//
// Unified Root Signature Binding Map:
//   b0  : RtFrameConstants        (512 bytes, Root CBV)
//   b1  : RtDispatchPushConstants (64 bytes, 16 Root 32-bit Constants)
//   t3  : Texture2D<float>  g_linear_depth           (LinearDepth)
//   t4  : Texture2D<float2> g_motion_vectors         (MotionVectors, render-pixel units)
//   t5  : Texture2D<float4> g_world_normal_roughness (WorldNormalRoughness)
//   t6  : Texture2D<float4> g_diffuse_albedo         (DiffuseAlbedo, .w=class or 16+emissive)
//   t7  : Texture2D<float4> g_specular_albedo        (SpecularAlbedo, .w=metallic)
//   t8  : Texture2D<float>  g_spec_hit_dist          (SpecularHitDistance)
//   t9  : Texture2D<float>  g_reactive_mask          (ReactiveMask)
//   t10 : Texture2D<float>  g_transparency_mask      (TransparencyMask)
//   t11 : Texture2D<float4> g_raw_diffuse            (RawNoisyDiffuseRT, .a=raw RTAO)
//   t12 : Texture2D<float4> g_raw_specular           (RawNoisySpecularRT)
//   t13 : Texture2D<float4> g_denoised_diffuse       (DenoisedDiffuse / UpscaledColorHDR)
//   t14 : Texture2D<float4> g_denoised_specular      (DenoisedSpecular)
//   u0  : RWTexture2D<float4> outSceneColorHDR       (RGBA16F, render res)
//   u1  : RWTexture2D<float4> outUpscaledColorHDR    (RGBA16F, display res)
//   u2  : RWTexture2D<float4> outHudlessColor        (RGBA8_UNORM, display res)
//   s0  : SamplerState g_linear_clamp
//   s1  : SamplerState g_point_clamp
// ============================================================================

static const float kTwoPi       = 6.28318530718;
static const float kGoldenAngle = 2.39996322973;

// RayTracingDebugView (matches gsr::rhi::RayTracingDebugView in rhi_types.hpp)
static const uint kDebugOff             = 0u;
static const uint kDebugLinearDepth     = 1u;
static const uint kDebugMotionVectors   = 2u;
static const uint kDebugWorldNormals    = 3u;
static const uint kDebugRoughness       = 4u;
static const uint kDebugDiffuseAlbedo   = 5u;
static const uint kDebugSpecularAlbedo  = 6u;
static const uint kDebugSpecularHitDist = 7u;
static const uint kDebugReactiveMask    = 8u;
static const uint kDebugRawNoisyRt      = 9u;
static const uint kDebugDenoisedRt      = 10u;

// Feature flags packed into g_feature_flags (matches dx12_rt_context.hpp)
static const uint kRtFlagShadows            = (1u << 0u);
static const uint kRtFlagReflections        = (1u << 1u);
static const uint kRtFlagAo                 = (1u << 2u);
static const uint kRtFlagGi                 = (1u << 3u);
static const uint kRtFlagEmissive           = (1u << 4u);
static const uint kRtFlagResetHistory       = (1u << 5u);
static const uint kRtFlagSvgfActive         = (1u << 6u);
static const uint kRtFlagHasTlas            = (1u << 7u);
static const uint kRtFlagHasSun             = (1u << 8u);
static const uint kRtFlagToneMapUpscaled    = (1u << 9u);
static const uint kRtFlagPreUpscalerCompose = (1u << 10u);

// Exact 512-byte match with gsr::rhi::dx12::RtFrameConstants
cbuffer RtFrameConstants : register(b0) {
    column_major float4x4 g_view_proj;
    column_major float4x4 g_inv_view_proj;
    column_major float4x4 g_prev_view_proj;
    float4 g_camera_pos_near;
    float4 g_camera_fwd_far;
    float4 g_camera_right_fov;
    float4 g_camera_up_aspect;
    float4 g_sky_ambient_time;
    float4 g_sun_dir_has_sun;
    float4 g_sun_color_pre_exp;
    float4 g_jitter_mvec_scale;
    float4 g_dims_and_inv;
    float4 g_display_dims_and_inv;
    float4 g_pad_frame[10];
};

// Exact 64-byte match with gsr::rhi::dx12::RtDispatchPushConstants
cbuffer RtDispatchPushConstants : register(b1) {
    uint  g_render_width;
    uint  g_render_height;
    uint  g_display_width;
    uint  g_display_height;
    uint  g_rt_mode;
    uint  g_debug_view;
    uint  g_feature_flags;
    uint  g_pass_param;
    uint  g_frame_counter;
    uint  g_light_count;
    uint  g_material_count;
    uint  g_history_parity;
    float g_pre_exposure;
    float g_camera_near;
    float g_camera_far;
    float g_mip_lod_bias;
};

Texture2D<float>  g_linear_depth           : register(t3);
Texture2D<float2> g_motion_vectors         : register(t4);
Texture2D<float4> g_world_normal_roughness : register(t5);
Texture2D<float4> g_diffuse_albedo         : register(t6);
Texture2D<float4> g_specular_albedo        : register(t7);
Texture2D<float>  g_spec_hit_dist          : register(t8);
Texture2D<float>  g_reactive_mask          : register(t9);
Texture2D<float>  g_transparency_mask      : register(t10);
Texture2D<float4> g_raw_diffuse            : register(t11);
Texture2D<float4> g_raw_specular           : register(t12);
Texture2D<float4> g_denoised_diffuse       : register(t13);
Texture2D<float4> g_denoised_specular      : register(t14);

RWTexture2D<float4> outSceneColorHDR       : register(u0);
RWTexture2D<float4> outUpscaledColorHDR    : register(u1);
RWTexture2D<float4> outHudlessColor        : register(u2);

SamplerState g_linear_clamp                : register(s0);
SamplerState g_point_clamp                 : register(s1);

// ----------------------------------------------------------------------------
// Color Space, ACES Filmic, Neutral/Warm Grading, HDR Bloom & Debug Helpers
// ----------------------------------------------------------------------------

float3 sanitize_rgb(float3 c) {
    float3 clean = float3(
        isfinite(c.x) ? c.x : 0.0,
        isfinite(c.y) ? c.y : 0.0,
        isfinite(c.z) ? c.z : 0.0
    );
    return max(clean, float3(0.0, 0.0, 0.0));
}

float sanitize_scalar(float v, float fallback) {
    return isfinite(v) ? v : fallback;
}

float3 safe_normalize(float3 v, float3 fallback) {
    float len_sq = dot(v, v);
    if (!(len_sq > 1e-10)) {
        return fallback;
    }
    return v * rsqrt(len_sq);
}

float luminance_rec709(float3 c) {
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

// Exact IEC 61966-2-1 sRGB -> Linear
float srgb_to_linear_ch(float c) {
    float x = saturate(c);
    return (x <= 0.04045) ? (x / 12.92) : pow(max((x + 0.055) / 1.055, 0.0), 2.4);
}

float3 srgb_to_linear(float3 c) {
    return float3(srgb_to_linear_ch(c.r), srgb_to_linear_ch(c.g), srgb_to_linear_ch(c.b));
}

// Exact IEC 61966-2-1 Linear -> sRGB
float linear_to_srgb_ch(float c) {
    float x = saturate(c);
    return (x <= 0.0031308) ? (x * 12.92) : (1.055 * pow(max(x, 0.0), 1.0 / 2.4) - 0.055);
}

float3 linear_to_srgb(float3 c) {
    return float3(linear_to_srgb_ch(c.r), linear_to_srgb_ch(c.g), linear_to_srgb_ch(c.b));
}

// Stephen Hill ACES Filmic RRT + ODT fit (hue-preserving in bright highlights)
static const float3x3 kAcesInputMat = float3x3(
    0.59719, 0.35458, 0.04823,
    0.07600, 0.90834, 0.01566,
    0.02840, 0.13383, 0.83777
);

static const float3x3 kAcesOutputMat = float3x3(
     1.60475, -0.53108, -0.07367,
    -0.10208,  1.10813, -0.00605,
    -0.00327, -0.07276,  1.07602
);

float3 rrt_and_odt_fit(float3 v) {
    float3 a = v * (v + 0.0245786) - 0.000090537;
    float3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
    return a / b;
}

float3 aces_filmic_tonemap(float3 hdr_linear) {
    float3 c = mul(kAcesInputMat, sanitize_rgb(hdr_linear));
    c = rrt_and_odt_fit(c);
    c = mul(kAcesOutputMat, c);
    return saturate(c);
}

// Cinematic ACES Filmic tonemap with neutral-clean shadows and naturally warm highlights
float3 cinematic_seus_aces_tonemap(float3 hdr_linear) {
    float3 c = sanitize_rgb(hdr_linear);
    float luma = luminance_rec709(c);

    // Keep shadows neutral-clean (zero cyan/blue push) and warm only high-intensity highlights
    float highlight_w = saturate((luma - 0.75) * 0.50);
    float3 warm_tint  = float3(1.030, 1.002, 0.962);
    c *= lerp(float3(1.0, 1.0, 1.0), warm_tint, highlight_w * 0.55);

    // Preserve natural vibrance without oversaturating bright emissives or white surfaces
    float c_luma = luminance_rec709(c);
    float sat_boost = lerp(1.05, 1.0, saturate(c_luma * 0.45));
    c = max(lerp(float3(c_luma, c_luma, c_luma), c, sat_boost), float3(0.0, 0.0, 0.0));

    // Stephen Hill ACES Filmic curve
    float3 filmic = aces_filmic_tonemap(c);

    // Gentle filmic contrast S-curve for rich dark shadows and crisp midtone separation
    float3 scurve = filmic * filmic * (3.0 - 2.0 * filmic);
    filmic = lerp(filmic, scurve, 0.08);

    return saturate(filmic);
}

// Soft-knee HDR bloom extraction (luma > 2.35, soft-knee 1.4) so ONLY genuine
// glowing lights, screens, lava, muzzle flashes, and the sun bloom — never normal floors.
float3 bloom_extract_hdr(float3 hdr_linear) {
    float3 c = sanitize_rgb(hdr_linear);
    float luma = luminance_rec709(c);

    const float threshold = 2.35;
    const float knee      = 1.40;
    float rq = clamp(luma - threshold + knee, 0.0, 2.0 * knee);
    rq = (rq * rq) / (4.0 * knee);
    float weight = max(rq, luma - threshold) / max(luma, 1e-5);

    // Smoothly compress extreme HDR spikes so bloom remains silky and halo-free
    float3 extracted = c * weight;
    float ext_luma = luminance_rec709(extracted);
    if (ext_luma > 6.0) {
        float compressed_luma = 6.0 + (ext_luma - 6.0) / (1.0 + (ext_luma - 6.0) * 0.25);
        extracted *= (compressed_luma / ext_luma);
    }
    return min(extracted, float3(10.0, 10.0, 10.0));
}

// Core pre-exposed linear HDR shading composition shared by 1:1 pixel & UV paths
float3 compose_scene_hdr_core(
    float  lin_depth,
    float4 norm_rough,
    float3 diff_alb,
    float  diff_a_w,
    float3 spec_alb,
    float  metallic,
    float3 active_diff,
    float3 active_spec,
    float  pre_exposure,
    float  far_plane)
{
    bool is_sky = (lin_depth >= far_plane * 0.995) || (dot(norm_rough.xyz, norm_rough.xyz) < 0.01);
    float3 hdr_pre_exposed = float3(0.0, 0.0, 0.0);

    if (is_sky) {
        hdr_pre_exposed = active_diff;
        if (dot(hdr_pre_exposed, float3(1.0, 1.0, 1.0)) <= 1e-6) {
            float3 amb = max(g_sky_ambient_time.rgb, float3(0.05, 0.07, 0.11));
            hdr_pre_exposed = amb * pre_exposure;
        }
    } else if (g_rt_mode == 1u) {
        float3 mod_alb = max(diff_alb + metallic * spec_alb, float3(0.04, 0.04, 0.04));
        hdr_pre_exposed = active_diff * mod_alb + active_spec;
    } else if (g_rt_mode == 2u) {
        float3 emissive_pre = float3(0.0, 0.0, 0.0);
        if ((g_feature_flags & kRtFlagEmissive) != 0u && isfinite(diff_a_w) && diff_a_w > 16.001) {
            float  emissive_strength = diff_a_w - 16.0;
            float3 emit_base         = max(diff_alb + metallic * spec_alb, float3(0.25, 0.25, 0.25));
            emissive_pre             = emit_base * emissive_strength * pre_exposure;
        }
        hdr_pre_exposed = active_diff * diff_alb + active_spec + emissive_pre;
    }

    if (!is_sky && (g_rt_mode == 0u || ((g_feature_flags & kRtFlagHasTlas) == 0u &&
        dot(active_diff + active_spec, float3(1.0, 1.0, 1.0)) <= 1e-5))) {
        float3 n = safe_normalize(norm_rough.xyz, float3(0.0, 1.0, 0.0));
        float3 sun_dir = safe_normalize(g_sun_dir_has_sun.xyz, float3(0.35, 0.85, 0.38));
        float  ndl = 0.25 + 0.75 * max(dot(n, sun_dir), 0.0);
        hdr_pre_exposed = (diff_alb * (ndl + max(g_sky_ambient_time.rgb, float3(0.08, 0.09, 0.11)))) * pre_exposure;
    }

    return sanitize_rgb(hdr_pre_exposed);
}

// Compose pre-exposed linear HDR from render-res guide + RT buffers at exact pixel px (1:1)
float3 compose_scene_hdr_at_px(uint2 px, float pre_exposure, float far_plane, bool use_denoised) {
    int3 coord = int3(px, 0);
    float  lin_depth  = sanitize_scalar(g_linear_depth.Load(coord), far_plane);
    float4 norm_rough = g_world_normal_roughness.Load(coord);
    float4 diff_a4    = g_diffuse_albedo.Load(coord);
    float4 spec_a4    = g_specular_albedo.Load(coord);

    float3 diff_alb = sanitize_rgb(diff_a4.rgb);
    float3 spec_alb = sanitize_rgb(spec_a4.rgb);
    float  metallic = saturate(sanitize_scalar(spec_a4.w, 0.0));

    float3 active_diff = use_denoised
        ? sanitize_rgb(g_denoised_diffuse.Load(coord).rgb)
        : sanitize_rgb(g_raw_diffuse.Load(coord).rgb);
    float3 active_spec = use_denoised
        ? sanitize_rgb(g_denoised_specular.Load(coord).rgb)
        : sanitize_rgb(g_raw_specular.Load(coord).rgb);

    return compose_scene_hdr_core(
        lin_depth, norm_rough, diff_alb, diff_a4.w, spec_alb, metallic,
        active_diff, active_spec, pre_exposure, far_plane);
}

// Compose pre-exposed linear HDR from guide + RT buffers at arbitrary UV
float3 compose_scene_hdr_at_uv(float2 uv, float pre_exposure, float far_plane, bool use_denoised) {
    float  lin_depth  = sanitize_scalar(g_linear_depth.SampleLevel(g_point_clamp, uv, 0.0), far_plane);
    float4 norm_rough = g_world_normal_roughness.SampleLevel(g_point_clamp, uv, 0.0);
    float4 diff_a_lin = g_diffuse_albedo.SampleLevel(g_linear_clamp, uv, 0.0);
    float  diff_a_w   = g_diffuse_albedo.SampleLevel(g_point_clamp, uv, 0.0).w;
    float4 spec_a4    = g_specular_albedo.SampleLevel(g_linear_clamp, uv, 0.0);

    float3 diff_alb = sanitize_rgb(diff_a_lin.rgb);
    float3 spec_alb = sanitize_rgb(spec_a4.rgb);
    float  metallic = saturate(sanitize_scalar(spec_a4.w, 0.0));

    float3 active_diff = use_denoised
        ? sanitize_rgb(g_denoised_diffuse.SampleLevel(g_linear_clamp, uv, 0.0).rgb)
        : sanitize_rgb(g_raw_diffuse.SampleLevel(g_linear_clamp, uv, 0.0).rgb);
    float3 active_spec = use_denoised
        ? sanitize_rgb(g_denoised_specular.SampleLevel(g_linear_clamp, uv, 0.0).rgb)
        : sanitize_rgb(g_raw_specular.SampleLevel(g_linear_clamp, uv, 0.0).rgb);

    return compose_scene_hdr_core(
        lin_depth, norm_rough, diff_alb, diff_a_w, spec_alb, metallic,
        active_diff, active_spec, pre_exposure, far_plane);
}

// 16-tap golden-angle dual-radius HDR Bloom gather on pre-composited display buffer (t13)
float3 gather_bloom_upscaled_t13(float2 uv, float2 inv_disp, float inv_pre_exp, float exposure_mul) {
    float2 uv_min = inv_disp * 0.5;
    float2 uv_max = 1.0 - uv_min;

    float3 inner_accum = float3(0.0, 0.0, 0.0);
    float3 outer_accum = float3(0.0, 0.0, 0.0);

    // Inner ring: 8 taps across 3.0..6.0 px for crisp filament / glint glow
    [unroll]
    for (uint i = 0u; i < 8u; ++i) {
        float t = (float(i) + 0.5) / 8.0;
        float r_px = lerp(3.0, 6.0, t);
        float theta = (float(i) + 0.5) * kGoldenAngle;
        float2 tap_uv = clamp(uv + float2(cos(theta), sin(theta)) * r_px * inv_disp, uv_min, uv_max);
        float3 tap_hdr = g_denoised_diffuse.SampleLevel(g_linear_clamp, tap_uv, 0.0).rgb * inv_pre_exp * exposure_mul;
        inner_accum += bloom_extract_hdr(tap_hdr);
    }

    // Outer ring: 8 taps across 10.0..22.0 px for wide atmospheric halo
    [unroll]
    for (uint j = 0u; j < 8u; ++j) {
        float t = (float(j) + 0.5) / 8.0;
        float r_px = lerp(10.0, 22.0, t);
        float theta = (float(j + 8u) + 0.5) * kGoldenAngle;
        float2 tap_uv = clamp(uv + float2(cos(theta), sin(theta)) * r_px * inv_disp, uv_min, uv_max);
        float3 tap_hdr = g_denoised_diffuse.SampleLevel(g_linear_clamp, tap_uv, 0.0).rgb * inv_pre_exp * exposure_mul;
        outer_accum += bloom_extract_hdr(tap_hdr);
    }

    float3 bloom = ((inner_accum * (0.65 / 8.0)) + (outer_accum * (0.35 / 8.0))) * 0.16;
    return min(bloom, float3(1.5, 1.5, 1.5));
}

// 16-tap golden-angle dual-radius HDR Bloom gather on native/SVGF composite buffers
float3 gather_bloom_native(float2 uv, float2 inv_disp, float pre_exposure, float inv_pre_exp,
                           float exposure_mul, float far_plane, bool use_denoised) {
    float2 uv_min = inv_disp * 0.5;
    float2 uv_max = 1.0 - uv_min;

    float3 inner_accum = float3(0.0, 0.0, 0.0);
    float3 outer_accum = float3(0.0, 0.0, 0.0);

    // Inner ring: 8 taps across 3.0..6.0 px
    [unroll]
    for (uint i = 0u; i < 8u; ++i) {
        float t = (float(i) + 0.5) / 8.0;
        float r_px = lerp(3.0, 6.0, t);
        float theta = (float(i) + 0.5) * kGoldenAngle;
        float2 tap_uv = clamp(uv + float2(cos(theta), sin(theta)) * r_px * inv_disp, uv_min, uv_max);
        float3 tap_hdr = compose_scene_hdr_at_uv(tap_uv, pre_exposure, far_plane, use_denoised) * inv_pre_exp * exposure_mul;
        inner_accum += bloom_extract_hdr(tap_hdr);
    }

    // Outer ring: 8 taps across 10.0..22.0 px
    [unroll]
    for (uint j = 0u; j < 8u; ++j) {
        float t = (float(j) + 0.5) / 8.0;
        float r_px = lerp(10.0, 22.0, t);
        float theta = (float(j + 8u) + 0.5) * kGoldenAngle;
        float2 tap_uv = clamp(uv + float2(cos(theta), sin(theta)) * r_px * inv_disp, uv_min, uv_max);
        float3 tap_hdr = compose_scene_hdr_at_uv(tap_uv, pre_exposure, far_plane, use_denoised) * inv_pre_exp * exposure_mul;
        outer_accum += bloom_extract_hdr(tap_hdr);
    }

    float3 bloom = ((inner_accum * (0.65 / 8.0)) + (outer_accum * (0.35 / 8.0))) * 0.16;
    return min(bloom, float3(1.5, 1.5, 1.5));
}

float3 hsv_to_rgb(float3 hsv) {
    float h = frac(hsv.x) * 6.0;
    float s = saturate(hsv.y);
    float v = saturate(hsv.z);
    float c = v * s;
    float x = c * (1.0 - abs(fmod(h, 2.0) - 1.0));
    float3 rgb;
    if (h < 1.0)      rgb = float3(c, x, 0.0);
    else if (h < 2.0) rgb = float3(x, c, 0.0);
    else if (h < 3.0) rgb = float3(0.0, c, x);
    else if (h < 4.0) rgb = float3(0.0, x, c);
    else if (h < 5.0) rgb = float3(x, 0.0, c);
    else              rgb = float3(c, 0.0, x);
    return rgb + (v - c);
}

// Perceptual 5-stop heatmap for SpecularHitDistance visualization
float3 heatmap_turbo_approx(float t) {
    float x = saturate(t);
    float3 c0 = float3(0.11, 0.16, 0.52);
    float3 c1 = float3(0.08, 0.62, 0.85);
    float3 c2 = float3(0.24, 0.86, 0.42);
    float3 c3 = float3(0.98, 0.78, 0.16);
    float3 c4 = float3(0.92, 0.18, 0.12);
    if (x < 0.25) return lerp(c0, c1, x * 4.0);
    if (x < 0.50) return lerp(c1, c2, (x - 0.25) * 4.0);
    if (x < 0.75) return lerp(c2, c3, (x - 0.50) * 4.0);
    return lerp(c3, c4, (x - 0.75) * 4.0);
}

// High-contrast 4-stop ramp for ReactiveMask visualization
float3 reactive_ramp(float r) {
    float x = saturate(r);
    float3 c0 = float3(0.03, 0.04, 0.06);
    float3 c1 = float3(0.06, 0.68, 0.72);
    float3 c2 = float3(0.98, 0.72, 0.10);
    float3 c3 = float3(1.00, 0.12, 0.62);
    if (x < 0.33) return lerp(c0, c1, x * 3.0);
    if (x < 0.66) return lerp(c1, c2, (x - 0.33) * 3.0);
    return lerp(c2, c3, (x - 0.66) * 3.0);
}

// ----------------------------------------------------------------------------
// Main Compute Entry Point
// ----------------------------------------------------------------------------

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint2 px = tid.xy;

    float pre_exposure = (g_pre_exposure > 1e-4) ? g_pre_exposure : max(g_sun_color_pre_exp.w, 1e-4);
    float inv_pre_exp  = 1.0 / pre_exposure;
    float exposure_mul = (g_rt_mode == 2u) ? 0.82 : 1.0;
    float near_plane   = (g_camera_near > 0.01) ? g_camera_near : 4.0;
    float far_plane    = (g_camera_far > near_plane + 1.0) ? g_camera_far : 16384.0;
    bool  use_denoised = ((g_feature_flags & kRtFlagSvgfActive) != 0u);

    // ========================================================================
    // 1. Pre-Upscaler Linear HDR Compose Path (kRtFlagPreUpscalerCompose)
    //    Dispatched at RENDER resolution (g_render_width x g_render_height).
    // ========================================================================
    if ((g_feature_flags & kRtFlagPreUpscalerCompose) != 0u && g_debug_view == kDebugOff) {
        if (px.x >= g_render_width || px.y >= g_render_height) {
            return;
        }

        float3 scene_hdr = compose_scene_hdr_at_px(px, pre_exposure, far_plane, use_denoised);
        outSceneColorHDR[px] = float4(scene_hdr, 1.0);

        if (px.x < g_display_width && px.y < g_display_height) {
            float3 fallback_srgb = linear_to_srgb(aces_filmic_tonemap(scene_hdr * inv_pre_exp * exposure_mul));
            outHudlessColor[px] = float4(saturate(fallback_srgb), 1.0);
        }
        return;
    }

    // All remaining paths are dispatched at DISPLAY resolution (g_display_width x g_display_height).
    if (px.x >= g_display_width || px.y >= g_display_height) {
        return;
    }

    float2 inv_disp = (g_display_dims_and_inv.z > 0.0 && g_display_dims_and_inv.w > 0.0)
        ? g_display_dims_and_inv.zw
        : (1.0 / max(float2(g_display_width, g_display_height), float2(1.0, 1.0)));
    float2 uv = (float2(px) + 0.5) * inv_disp;

    // ========================================================================
    // 2. Live Guide-Buffer & RT Stage Debug Views (r_rt_debug 1..10)
    // ========================================================================
    if (g_debug_view != kDebugOff) {
        float  lin_depth  = sanitize_scalar(g_linear_depth.SampleLevel(g_point_clamp, uv, 0.0), far_plane);
        float2 mvec       = g_motion_vectors.SampleLevel(g_point_clamp, uv, 0.0);
        float4 norm_rough = g_world_normal_roughness.SampleLevel(g_point_clamp, uv, 0.0);
        float4 diff_a_lin = g_diffuse_albedo.SampleLevel(g_linear_clamp, uv, 0.0);
        float4 spec_a4    = g_specular_albedo.SampleLevel(g_linear_clamp, uv, 0.0);
        float  hit_dist   = max(sanitize_scalar(g_spec_hit_dist.SampleLevel(g_point_clamp, uv, 0.0), 0.0), 0.0);
        float  reactive   = saturate(sanitize_scalar(g_reactive_mask.SampleLevel(g_point_clamp, uv, 0.0), 0.0));
        float  transp     = saturate(sanitize_scalar(g_transparency_mask.SampleLevel(g_point_clamp, uv, 0.0), 0.0));

        float3 diff_alb   = sanitize_rgb(diff_a_lin.rgb);
        float3 spec_alb   = sanitize_rgb(spec_a4.rgb);
        float3 raw_diff   = sanitize_rgb(g_raw_diffuse.SampleLevel(g_linear_clamp, uv, 0.0).rgb);
        float3 raw_spec   = sanitize_rgb(g_raw_specular.SampleLevel(g_linear_clamp, uv, 0.0).rgb);
        float3 den_diff   = sanitize_rgb(g_denoised_diffuse.SampleLevel(g_linear_clamp, uv, 0.0).rgb);
        float3 den_spec   = sanitize_rgb(g_denoised_specular.SampleLevel(g_linear_clamp, uv, 0.0).rgb);

        bool is_sky = (lin_depth >= far_plane * 0.995) || (dot(norm_rough.xyz, norm_rough.xyz) < 0.01);
        float3 dbg_srgb = float3(0.0, 0.0, 0.0);

        if (g_debug_view == kDebugLinearDepth) {
            if (is_sky) {
                dbg_srgb = float3(0.02, 0.03, 0.06);
            } else {
                float d_clamped = clamp(lin_depth, near_plane, far_plane);
                float log_t = saturate(log2(d_clamped / near_plane) / max(log2(far_plane / near_plane), 1e-4));
                float v = 1.0 - log_t;
                dbg_srgb = float3(v, v, v);
            }
        } else if (g_debug_view == kDebugMotionVectors) {
            if (!isfinite(mvec.x) || !isfinite(mvec.y)) {
                mvec = float2(0.0, 0.0);
            }
            float mag = length(mvec);
            if (mag < 0.02) {
                dbg_srgb = float3(0.06, 0.07, 0.09);
            } else {
                float angle = atan2(mvec.y, mvec.x);
                float hue   = frac(angle / kTwoPi + 1.0);
                float val   = saturate(0.20 + 0.80 * saturate(mag / 12.0));
                dbg_srgb    = hsv_to_rgb(float3(hue, 0.92, val));
            }
        } else if (g_debug_view == kDebugWorldNormals) {
            if (is_sky) {
                dbg_srgb = float3(0.0, 0.0, 0.0);
            } else {
                float3 n = safe_normalize(norm_rough.xyz, float3(0.0, 1.0, 0.0));
                dbg_srgb = saturate(n * 0.5 + 0.5);
            }
        } else if (g_debug_view == kDebugRoughness) {
            float r = is_sky ? 0.0 : clamp(sanitize_scalar(norm_rough.w, 0.85), 0.0, 1.0);
            dbg_srgb = float3(r, r, r);
        } else if (g_debug_view == kDebugDiffuseAlbedo) {
            dbg_srgb = is_sky ? float3(0.02, 0.03, 0.05) : linear_to_srgb(diff_alb);
        } else if (g_debug_view == kDebugSpecularAlbedo) {
            dbg_srgb = is_sky ? float3(0.02, 0.03, 0.05) : linear_to_srgb(spec_alb);
        } else if (g_debug_view == kDebugSpecularHitDist) {
            if (hit_dist <= 0.001) {
                dbg_srgb = float3(0.04, 0.04, 0.06);
            } else {
                float norm_d = saturate(log2(1.0 + hit_dist / 8.0) / log2(1.0 + 2048.0 / 8.0));
                dbg_srgb = heatmap_turbo_approx(norm_d);
            }
        } else if (g_debug_view == kDebugReactiveMask) {
            dbg_srgb = reactive_ramp(max(reactive, transp * 0.5));
        } else if (g_debug_view == kDebugRawNoisyRt) {
            dbg_srgb = is_sky
                ? linear_to_srgb(aces_filmic_tonemap(raw_diff * inv_pre_exp * exposure_mul))
                : linear_to_srgb(aces_filmic_tonemap((raw_diff + raw_spec) * inv_pre_exp * exposure_mul));
        } else if (g_debug_view == kDebugDenoisedRt) {
            dbg_srgb = is_sky
                ? linear_to_srgb(aces_filmic_tonemap(den_diff * inv_pre_exp * exposure_mul))
                : linear_to_srgb(aces_filmic_tonemap((den_diff + den_spec) * inv_pre_exp * exposure_mul));
        }

        float4 dbg_hdr = float4(srgb_to_linear(dbg_srgb) * pre_exposure, 1.0);
        if (px.x < g_render_width && px.y < g_render_height) {
            outSceneColorHDR[px] = dbg_hdr;
        }
        outUpscaledColorHDR[px] = dbg_hdr;
        outHudlessColor[px]     = float4(saturate(dbg_srgb), 1.0);
        return;
    }

    // ========================================================================
    // 3. Post-Upscaler Tonemap & Bloom Path (kRtFlagToneMapUpscaled)
    // ========================================================================
    if ((g_feature_flags & kRtFlagToneMapUpscaled) != 0u) {
        float3 upscaled_pre_exp = sanitize_rgb(g_denoised_diffuse.SampleLevel(g_linear_clamp, uv, 0.0).rgb);
        float3 hdr_linear       = upscaled_pre_exp * inv_pre_exp * exposure_mul;
        float3 bloom            = gather_bloom_upscaled_t13(uv, inv_disp, inv_pre_exp, exposure_mul);
        float3 tonemapped       = cinematic_seus_aces_tonemap(hdr_linear + bloom);
        float3 hudless_srgb     = linear_to_srgb(tonemapped);

        outHudlessColor[px] = float4(saturate(hudless_srgb), 1.0);
        return;
    }

    // ========================================================================
    // 4. Default SVGF / Native RT Production Composite + 16-Tap HDR Bloom
    // ========================================================================
    float3 hdr_pre_exposed = compose_scene_hdr_at_uv(uv, pre_exposure, far_plane, use_denoised);

    // Write pure un-bloomed pre-exposed linear HDR outputs (render-bounds guarded)
    if (px.x < g_render_width && px.y < g_render_height) {
        outSceneColorHDR[px] = float4(hdr_pre_exposed, 1.0);
    }
    outUpscaledColorHDR[px] = float4(hdr_pre_exposed, 1.0);

    // Apply 16-tap HDR Bloom gather -> Cinematic ACES Filmic -> linear-to-sRGB
    float3 hdr_linear   = hdr_pre_exposed * inv_pre_exp * exposure_mul;
    float3 bloom        = gather_bloom_native(uv, inv_disp, pre_exposure, inv_pre_exp, exposure_mul, far_plane, use_denoised);
    float3 tonemapped   = cinematic_seus_aces_tonemap(hdr_linear + bloom);
    float3 hudless_srgb = linear_to_srgb(tonemapped);

    outHudlessColor[px] = float4(saturate(hudless_srgb), 1.0);
}
