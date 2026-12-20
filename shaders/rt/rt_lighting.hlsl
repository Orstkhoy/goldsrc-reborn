// ============================================================================
// GoldSrc Reborn - DX12 Inline RayQuery Path-Tracing Shader (SM 6.5)
// ============================================================================
// Target : cs_6_5, entry `main`, [numthreads(8, 8, 1)]
// Space  : Right-handed Y-up (+X right, +Y up, -Z forward), GoldSrc units.
// ABI    : 1:1 with Dx12RtContext unified compute root signature
//          (dx12_rt_context.hpp & dx12_rt_gbuffer.cpp: kRtTableLighting).
//
// Unified Root Signature Binding Map (kRtTableLighting):
//   b0  : RtFrameConstants        (512 bytes, Root CBV)
//   b1  : RtDispatchPushConstants (64 bytes, 16 Root 32-bit Constants)
//   t0  : RaytracingAccelerationStructure g_tlas        (Root SRV)
//   t1  : StructuredBuffer<RtMaterialData> g_materials  (Root SRV, 64B/entry)
//   t2  : StructuredBuffer<RtLightData>    g_lights     (Root SRV, 64B/entry)
//   t3  : Texture2D<float>  g_depth_hw                  (DepthHw, R32_FLOAT)
//   t4  : Texture2D<float>  g_linear_depth              (LinearDepth, R32_FLOAT)
//   t5  : Texture2D<float4> g_world_normal_roughness    (WorldNormalRoughness)
//   t6  : Texture2D<float4> g_diffuse_albedo            (DiffuseAlbedo)
//   t7  : Texture2D<float4> g_specular_albedo           (SpecularAlbedo, .w=metallic)
//   t8  : Texture2D<float>  g_reactive_mask             (ReactiveMask)
//   t9  : Texture2D<float>  g_transparency_mask         (TransparencyMask)
//   t10 : Texture2D<float4> g_scene_color_hdr           (Classic pre-exposed linear base)
//   t11 : Texture2D<float2> g_motion_vectors            (MotionVectors)
//   t12 : Texture2D<float>  g_prev_linear_depth         (PrevLinearDepth)
//   t13 : Texture2D<float4> g_prev_world_normal_rough   (PrevWorldNormalRoughness)
//   t14 : StructuredBuffer<RtTriangleSurface> g_tri_surfaces (16B/tri, slot 11)
//   u0  : RWTexture2D<float4> outRawDiffuseRT           (RGBA16F, .a = raw RTAO)
//   u1  : RWTexture2D<float4> outRawSpecularRT          (RGBA16F, .a = refl mask)
//   u2  : RWTexture2D<float>  outSpecHitDist            (R16F, world units)
//   s0  : SamplerState g_linear_clamp
//   s1  : SamplerState g_point_clamp
// ============================================================================

static const float kPi    = 3.14159265359;
static const float kTwoPi = 6.28318530718;
static const float kInvPi = 0.31830988618;

// RtLightType (matches gsr::rhi::RtLightType in rhi_types.hpp)
static const uint kRtLightPoint          = 0u;
static const uint kRtLightSpot           = 1u;
static const uint kRtLightDirectionalSun = 2u;
static const uint kRtLightAreaEmissive   = 3u;
static const uint kRtLightDynamicPoint   = 4u;
static const uint kRtLightFlashlightSpot = 5u;

// RtMaterialData::surface_flags (matches kRtMatFlag* in rhi_types.hpp)
static const uint kRtMatFlagAlphaTested = 1u << 0u;
static const uint kRtMatFlagTranslucent = 1u << 1u;
static const uint kRtMatFlagAdditive    = 1u << 2u;
static const uint kRtMatFlagWater       = 1u << 3u;
static const uint kRtMatFlagGlass       = 1u << 4u;
static const uint kRtMatFlagChrome      = 1u << 5u;
static const uint kRtMatFlagMetal       = 1u << 6u;
static const uint kRtMatFlagEmissive    = 1u << 7u;
static const uint kRtMatFlagSky         = 1u << 8u;

// Feature flags packed into g_feature_flags (matches dx12_rt_context.hpp)
static const uint kRtFlagShadows      = 1u << 0u;
static const uint kRtFlagReflections  = 1u << 1u;
static const uint kRtFlagAo           = 1u << 2u;
static const uint kRtFlagGi           = 1u << 3u;
static const uint kRtFlagEmissive     = 1u << 4u;
static const uint kRtFlagResetHistory = 1u << 5u;
static const uint kRtFlagSvgfActive   = 1u << 6u;
static const uint kRtFlagHasTlas      = 1u << 7u;
static const uint kRtFlagHasSun       = 1u << 8u;

// Maximum frame lights (matches gsr::rhi::kRtMaxFrameLights)
static const uint kRtMaxLights = 512u;

// Calibrated GoldSrc unit reference distance with soft area knee (4096) for rich rooms & zero near-lamp white clipping
static const float kGoldSrcLightRefDistSq = 18500.0;

// Exact 64-byte match with gsr::rhi::RtMaterialData
struct RtMaterialData {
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

// Exact 64-byte match with gsr::rhi::RtLightData
struct RtLightData {
    float3 position_yup;
    float  radius;
    float3 direction_yup;
    float  range;
    float3 color_linear;
    float  intensity;
    float  cos_inner_cone;
    float  cos_outer_cone;
    uint   light_type;
    uint   lightstyle_index;
};

// Exact 16-byte match with gsr::rhi::RtTriangleSurface
struct RtTriangleSurface {
    uint packed_normal_oct;
    uint packed_albedo_rgba8;
    uint packed_emissive_rgba8;
    uint material_index;
};

// Exact 512-byte match with gsr::rhi::dx12::RtFrameConstants
cbuffer RtFrameConstants : register(b0) {
    column_major float4x4 g_view_proj;
    column_major float4x4 g_inv_view_proj;
    column_major float4x4 g_prev_view_proj;
    float4 g_camera_pos_near;       // .xyz = camera_pos_yup, .w = near
    float4 g_camera_fwd_far;        // .xyz = camera_fwd,     .w = far
    float4 g_camera_right_fov;      // .xyz = camera_right,   .w = fov_y_rad
    float4 g_camera_up_aspect;      // .xyz = camera_up,      .w = aspect
    float4 g_sky_ambient_time;      // .xyz = sky_ambient_lin,.w = time_sec
    float4 g_sun_dir_has_sun;       // .xyz = sun_dir_yup,    .w = has_sun (>0.5)
    float4 g_sun_color_pre_exp;     // .xyz = sun_color_lin,  .w = pre_exposure
    float4 g_jitter_mvec_scale;     // .xy  = jitter_px,      .zw = 1/render_dims
    float4 g_dims_and_inv;          // .xy  = render_dims,    .zw = 1/render_dims
    float4 g_display_dims_and_inv;  // .xy  = display_dims,   .zw = 1/display_dims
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
    uint  g_pass_param;             // tri_surface_count_ during rt_lighting
    uint  g_frame_counter;
    uint  g_light_count;
    uint  g_material_count;
    uint  g_history_parity;
    float g_pre_exposure;
    float g_camera_near;
    float g_camera_far;
    float g_mip_lod_bias;
};

RaytracingAccelerationStructure     g_tlas                    : register(t0);
StructuredBuffer<RtMaterialData>    g_materials               : register(t1);
StructuredBuffer<RtLightData>       g_lights                  : register(t2);

Texture2D<float>                    g_depth_hw                : register(t3);
Texture2D<float>                    g_linear_depth            : register(t4);
Texture2D<float4>                   g_world_normal_roughness  : register(t5);
Texture2D<float4>                   g_diffuse_albedo          : register(t6);
Texture2D<float4>                   g_specular_albedo         : register(t7);
Texture2D<float>                    g_reactive_mask           : register(t8);
Texture2D<float>                    g_transparency_mask       : register(t9);
Texture2D<float4>                   g_scene_color_hdr         : register(t10);
Texture2D<float2>                   g_motion_vectors          : register(t11);
Texture2D<float>                    g_prev_linear_depth       : register(t12);
Texture2D<float4>                   g_prev_world_normal_rough : register(t13);
StructuredBuffer<RtTriangleSurface> g_tri_surfaces            : register(t14);

RWTexture2D<float4>                 outRawDiffuseRT           : register(u0);
RWTexture2D<float4>                 outRawSpecularRT          : register(u1);
RWTexture2D<float>                  outSpecHitDist            : register(u2);

SamplerState                        g_linear_clamp            : register(s0);
SamplerState                        g_point_clamp             : register(s1);

// ----------------------------------------------------------------------------
// Math, Sanitization, Unpacking & Spatiotemporal Blue-Noise / PCG PRNG
// ----------------------------------------------------------------------------

float luminance_rgb(float3 c) {
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float3 sanitize_rgb(float3 c) {
    float3 clean = float3(
        isfinite(c.x) ? c.x : 0.0,
        isfinite(c.y) ? c.y : 0.0,
        isfinite(c.z) ? c.z : 0.0
    );
    return max(clean, float3(0.0, 0.0, 0.0));
}

float3 clamp_firefly_rgb(float3 c, float max_luma) {
    c = sanitize_rgb(c);
    float l = luminance_rgb(c);
    if (l > max_luma && l > 1e-6) {
        c *= (max_luma / l);
    }
    return c;
}

float3 safe_normalize(float3 v, float3 fallback) {
    float len_sq = dot(v, v);
    if (!(len_sq > 1e-10)) {
        return fallback;
    }
    return v * rsqrt(len_sq);
}

// Exact bit-for-bit match with C++ RtTriangleSurface octahedral normal encoder
float3 unpack_oct_normal(uint p) {
    int ix = (int)(p << 16u) >> 16;
    int iy = (int)p >> 16;
    float2 e = clamp(float2((float)ix, (float)iy) / 32767.0, -1.0, 1.0);
    float3 v = float3(e.x, e.y, 1.0 - abs(e.x) - abs(e.y));
    if (v.z < 0.0) {
        float2 s = float2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
        v.xy = (1.0 - abs(v.yx)) * s;
    }
    return normalize(v);
}

float4 unpack_rgba8(uint p) {
    return float4(
        float(p & 0xFFu) * (1.0 / 255.0),
        float((p >> 8u) & 0xFFu) * (1.0 / 255.0),
        float((p >> 16u) & 0xFFu) * (1.0 / 255.0),
        float((p >> 24u) & 0xFFu) * (1.0 / 255.0)
    );
}

// Branchless orthonormal basis (Duff et al. 2017)
void build_onb(float3 n, out float3 t, out float3 b) {
    float s = (n.z >= 0.0) ? 1.0 : -1.0;
    float a = -1.0 / (s + n.z);
    float bx = n.x * n.y * a;
    t = float3(1.0 + s * n.x * n.x * a, s * bx, -s * n.x);
    b = float3(bx, s + n.y * n.y * a, -n.y);
}

// PCG 32-bit hash
uint pcg_hash(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word  = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

uint rng_init(uint2 px, uint frame_idx, uint salt) {
    uint seed = px.x * 1973u + px.y * 9277u + frame_idx * 26699u + salt * 911u;
    return pcg_hash(seed);
}

uint rng_next_uint(inout uint state) {
    state = pcg_hash(state);
    return state;
}

float rng_next_float(inout uint state) {
    state = pcg_hash(state);
    return float(state & 0x00FFFFFFu) * (1.0 / 16777216.0);
}

float2 rng_next_float2(inout uint state) {
    return float2(rng_next_float(state), rng_next_float(state));
}

// Burley 2020 Owen-Scrambled 2D Sobol low-discrepancy sequence (zero diagonal IGN moire stripes!)
uint laine_karras_hash(uint x, uint seed) {
    x += seed;
    x ^= x * 0x6c50b47cu;
    x ^= x * 0xb82f1e52u;
    x ^= x * 0xc7afe638u;
    x ^= x * 0x8d22f6e6u;
    return x;
}

uint owen_scramble_u32(uint x, uint seed) {
    return reversebits(laine_karras_hash(reversebits(x), seed));
}

uint sobol_y_u32(uint idx) {
    uint r = 0u;
    uint v = 0x80000000u;
    [unroll]
    for (uint b = 0u; b < 8u; ++b) {
        if ((idx & (1u << b)) != 0u) {
            r ^= v;
        }
        v ^= (v >> 1u);
    }
    return r;
}

float2 blue_noise_2d(uint2 px, uint frame_idx, uint sample_slot) {
    // 64-frame Owen-scrambled 2D Sobol per pixel: optimal 2D temporal stratification, zero crawling stripes
    uint s_idx = frame_idx & 63u;
    uint px_seed = pcg_hash(px.x * 1973u + pcg_hash(px.y * 9277u + sample_slot * 26699u));
    uint x_raw = reversebits(s_idx);
    uint y_raw = sobol_y_u32(s_idx);
    uint x_scr = owen_scramble_u32(x_raw, px_seed ^ 0x9e3779b9u);
    uint y_scr = owen_scramble_u32(y_raw, px_seed ^ 0x85ebca6bu);
    return float2(float(x_scr >> 8u) * (1.0 / 16777216.0), float(y_scr >> 8u) * (1.0 / 16777216.0));
}

float2 sample_disk_concentric(float2 u) {
    float2 o = 2.0 * u - 1.0;
    if (abs(o.x) < 1e-6 && abs(o.y) < 1e-6) {
        return float2(0.0, 0.0);
    }
    float r, theta;
    if (abs(o.x) > abs(o.y)) {
        r = o.x;
        theta = (kPi * 0.25) * (o.y / o.x);
    } else {
        r = o.y;
        theta = (kPi * 0.5) - (kPi * 0.25) * (o.x / o.y);
    }
    return r * float2(cos(theta), sin(theta));
}

float3 sample_cosine_hemisphere(float2 u, float3 n) {
    float2 d = sample_disk_concentric(u);
    float z = sqrt(max(0.0, 1.0 - dot(d, d)));
    float3 t, b;
    build_onb(n, t, b);
    return safe_normalize(t * d.x + b * d.y + n * z, n);
}

float3 sample_cone_direction(float2 u, float3 axis, float angular_radius) {
    float sin_max = sin(clamp(angular_radius, 0.0, 0.5));
    float2 d = sample_disk_concentric(u) * sin_max;
    float z = sqrt(max(0.0, 1.0 - dot(d, d)));
    float3 t, b;
    build_onb(axis, t, b);
    return safe_normalize(t * d.x + b * d.y + axis * z, axis);
}

float henyey_greenstein(float cos_theta, float g) {
    float g2 = g * g;
    float denom = max(1.0 + g2 - 2.0 * g * cos_theta, 1e-3);
    return (1.0 - g2) / (4.0 * kPi * pow(denom, 1.5));
}

// ----------------------------------------------------------------------------
// Procedural Value Noise, fBm Clouds & Animated Water Caustics / Ripples
// ----------------------------------------------------------------------------

float hash21(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float value_noise2d(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + float2(1.0, 0.0));
    float c = hash21(i + float2(0.0, 1.0));
    float d = hash21(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float fbm4_clouds(float2 p) {
    float v = 0.0;
    float a = 0.52;
    // Domain rotation matrix to eliminate axis-aligned artifacts
    float2x2 rot = float2x2(0.80, -0.60, 0.60, 0.80);
    [unroll]
    for (int i = 0; i < 4; ++i) {
        v += a * value_noise2d(p);
        p = mul(rot, p) * 2.07 + float2(11.3, 7.1);
        a *= 0.50;
    }
    return v;
}

float eval_water_caustics(float2 xz, float time_sec) {
    float2 p0 = xz * 0.055 + float2(time_sec * 0.42, -time_sec * 0.31);
    float2 p1 = xz * 0.072 + float2(-time_sec * 0.35, time_sec * 0.48);
    float w0 = abs(sin(p0.x + sin(p0.y * 1.4)) * cos(p0.y + cos(p0.x * 1.2)));
    float w1 = abs(sin(p1.x * 1.3 - cos(p1.y)) * cos(p1.y * 1.1 + sin(p1.x)));
    float net = 1.0 - saturate(min(w0, w1) * 1.85);
    return pow(net, 3.0);
}

float3 perturb_water_normal(float3 n, float3 world_pos, float time_sec) {
    float2 uv0 = world_pos.xz * 0.08 + float2(time_sec * 0.55, time_sec * 0.35);
    float2 uv1 = world_pos.xz * 0.14 - float2(time_sec * 0.40, -time_sec * 0.65);
    float gx = cos(uv0.x * 3.1 + sin(uv0.y * 2.7)) * 0.045 + sin(uv1.x * 4.3) * 0.025;
    float gz = sin(uv0.y * 3.3 + cos(uv0.x * 2.5)) * 0.045 + cos(uv1.y * 4.1) * 0.025;
    return safe_normalize(n + float3(gx, 0.0, gz), n);
}

// ----------------------------------------------------------------------------
// GGX PBR BRDF & Heitz (2018) VNDF Importance Sampling
// ----------------------------------------------------------------------------

float3 fresnel_schlick(float cos_theta, float3 f0) {
    float x = saturate(1.0 - cos_theta);
    float x2 = x * x;
    return f0 + (1.0 - f0) * (x2 * x2 * x);
}

float smith_lambda_ggx(float cos_theta, float alpha) {
    float c = max(cos_theta, 1e-4);
    float tan2 = max(0.0, (1.0 - c * c) / (c * c));
    return 0.5 * (sqrt(1.0 + alpha * alpha * tan2) - 1.0);
}

bool sample_ggx_reflection(
    float3 n,
    float3 v,
    float  roughness,
    float3 f0,
    float2 u,
    out float3 out_l,
    out float3 out_weight
) {
    out_l = reflect(-v, n);
    out_weight = float3(0.0, 0.0, 0.0);

    float ndv = dot(n, v);
    if (ndv <= 1e-4) {
        return false;
    }

    float r = clamp(roughness, 0.04, 1.0);
    float alpha = max(r * r, 0.0016);

    float3 t, b;
    build_onb(n, t, b);

    float3 v_local = float3(dot(v, t), dot(v, b), ndv);
    float3 vh = safe_normalize(float3(alpha * v_local.x, alpha * v_local.y, v_local.z), float3(0.0, 0.0, 1.0));

    float lensq = vh.x * vh.x + vh.y * vh.y;
    float3 t1 = (lensq > 1e-7) ? (float3(-vh.y, vh.x, 0.0) * rsqrt(lensq)) : float3(1.0, 0.0, 0.0);
    float3 t2 = cross(vh, t1);

    float rad = sqrt(saturate(u.x));
    float phi = kTwoPi * u.y;
    float p1 = rad * cos(phi);
    float p2 = rad * sin(phi);
    float s  = 0.5 * (1.0 + vh.z);
    p2 = (1.0 - s) * sqrt(max(0.0, 1.0 - p1 * p1)) + s * p2;

    float3 nh = p1 * t1 + p2 * t2 + sqrt(max(0.0, 1.0 - p1 * p1 - p2 * p2)) * vh;

    float3 h_local = safe_normalize(float3(alpha * nh.x, alpha * nh.y, max(0.0, nh.z)), float3(0.0, 0.0, 1.0));
    float3 h = safe_normalize(t * h_local.x + b * h_local.y + n * h_local.z, n);

    float3 l = reflect(-v, h);
    float ndl = dot(n, l);
    // Lift grazing reflections safely above the surface plane so rays never dive into triangles
    if (ndl < 0.06) {
        l = safe_normalize(l + n * (0.08 - ndl), n);
        ndl = max(dot(n, l), 0.06);
    }

    float vdh = saturate(dot(v, h));
    float3 F = fresnel_schlick(vdh, f0);
    float lam_v = smith_lambda_ggx(ndv, alpha);
    float lam_l = smith_lambda_ggx(ndl, alpha);
    float g2_over_g1 = (1.0 + lam_v) / max(1.0 + lam_v + lam_l, 1e-4);

    out_l = l;
    out_weight = F * saturate(g2_over_g1);
    return true;
}

float3 eval_ggx_direct_specular(float3 n, float3 v, float3 l, float roughness, float3 f0) {
    float ndv = max(dot(n, v), 1e-4);
    float ndl = max(dot(n, l), 0.0);
    if (ndl <= 1e-5) {
        return float3(0.0, 0.0, 0.0);
    }

    float3 h = safe_normalize(v + l, n);
    float ndh = saturate(dot(n, h));
    float vdh = saturate(dot(v, h));

    float r = clamp(roughness, 0.04, 1.0);
    float a = max(r * r, 0.0016);
    float a2 = a * a;

    float denom = (ndh * ndh) * (a2 - 1.0) + 1.0;
    float D = a2 / max(kPi * denom * denom, 1e-6);

    float vis_v = ndl * sqrt(ndv * ndv * (1.0 - a2) + a2);
    float vis_l = ndv * sqrt(ndl * ndl * (1.0 - a2) + a2);
    float Vis = 0.5 / max(vis_v + vis_l, 1e-5);

    float3 F = fresnel_schlick(vdh, f0);
    return min(D * Vis * ndl, 16.0) * F;
}

// ----------------------------------------------------------------------------
// World Reconstruction, Physical Atmospheric Sky + Sunlit Clouds
// ----------------------------------------------------------------------------

float3 reconstruct_world_pos(uint2 px, float depth_hw) {
    float2 inv_ext = (g_dims_and_inv.z > 0.0 && g_dims_and_inv.w > 0.0)
        ? g_dims_and_inv.zw
        : (1.0 / max(float2(g_render_width, g_render_height), float2(1.0, 1.0)));
    float2 uv  = (float2(px) + 0.5) * inv_ext;
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 world_h = mul(g_inv_view_proj, float4(ndc, depth_hw, 1.0));
    float inv_w = (abs(world_h.w) > 1e-7) ? (1.0 / world_h.w) : 1.0;
    return world_h.xyz * inv_w;
}

float3 reconstruct_view_ray_dir(uint2 px) {
    float2 inv_ext = (g_dims_and_inv.z > 0.0 && g_dims_and_inv.w > 0.0)
        ? g_dims_and_inv.zw
        : (1.0 / max(float2(g_render_width, g_render_height), float2(1.0, 1.0)));
    float2 uv  = (float2(px) + 0.5) * inv_ext;
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 far_h = mul(g_inv_view_proj, float4(ndc, 0.98, 1.0));
    float3 far_p = far_h.xyz / ((abs(far_h.w) > 1e-7) ? far_h.w : 1.0);
    return safe_normalize(far_p - g_camera_pos_near.xyz, safe_normalize(g_camera_fwd_far.xyz, float3(0.0, 0.0, -1.0)));
}

bool has_directional_sun() {
    return ((g_feature_flags & kRtFlagHasSun) != 0u) || (g_sun_dir_has_sun.w > 0.5);
}

float3 eval_physical_sky(float3 ray_dir, bool include_sun_disk, bool include_clouds) {
    // Indoor maps without a directional sun use subtle neutral dark-slate ambient (zero electric blue bleed)
    if (!has_directional_sun()) {
        return sanitize_rgb(max(g_sky_ambient_time.rgb, float3(0.03, 0.035, 0.042)));
    }

    float3 d = safe_normalize(ray_dir, float3(0.0, 1.0, 0.0));
    float elev = saturate(d.y);
    float time_sec = g_sky_ambient_time.w;
    float3 amb = max(g_sky_ambient_time.rgb, float3(0.03, 0.04, 0.05));
    float amb_scale = clamp(luminance_rgb(amb) * 2.6, 0.35, 1.6);

    float3 sun_dir = safe_normalize(g_sun_dir_has_sun.xyz, float3(0.35, 0.85, 0.38));
    float3 sun_col = sanitize_rgb(g_sun_color_pre_exp.rgb);
    if (luminance_rgb(sun_col) < 0.05) {
        sun_col = float3(1.15, 0.96, 0.78);
    }

    // 1. Rayleigh atmospheric gradient: deep azure zenith -> warm luminous horizon
    float sun_elev = saturate(sun_dir.y);
    float3 zenith_col  = float3(0.055, 0.21, 0.68) * lerp(0.75, 1.25, sun_elev) * amb_scale;
    float3 mid_col     = float3(0.18, 0.48, 0.92) * amb_scale;
    float3 horizon_col = lerp(float3(0.68, 0.78, 0.90), sun_col * float3(0.95, 0.85, 0.72), 0.28) * amb_scale;

    float3 sky = lerp(horizon_col, mid_col, pow(elev, 0.38));
    sky = lerp(sky, zenith_col, pow(elev, 0.92));

    // Ground hemisphere subtle bounce below horizon
    if (d.y < 0.0) {
        float3 ground_col = amb * float3(0.55, 0.48, 0.42);
        sky = lerp(horizon_col, ground_col, saturate(-d.y * 3.0));
    }

    // 2. Golden Mie sun halo (Henyey-Greenstein forward scattering) & blazing HDR solar disc
    float s_dot = dot(d, sun_dir);
    float mie_wide = henyey_greenstein(s_dot, 0.58);
    float mie_tight = henyey_greenstein(s_dot, 0.90);
    float horizon_warmth = lerp(1.35, 0.65, elev);
    sky += sun_col * ((mie_wide * 0.55 + mie_tight * 0.18) * horizon_warmth);

    if (include_sun_disk) {
        float cos_outer = cos(0.026);
        float cos_inner = cos(0.016);
        float disk = smoothstep(cos_outer, cos_inner, s_dot);
        float limb = smoothstep(cos_outer, 0.99995, s_dot);
        sky += sun_col * (disk * lerp(6.0, 14.0, limb));
    }

    // 3. Animated multi-octave fBm sunlit procedural clouds (golden rims + cool undersides)
    if (include_clouds && d.y > 0.015) {
        float2 cloud_uv = d.xz / (d.y + 0.14) * 1.45 + float2(time_sec * 0.012, time_sec * 0.0045);
        float warp = fbm4_clouds(cloud_uv * 0.55 + float2(3.7, -1.9));
        float dens_raw = fbm4_clouds(cloud_uv + warp * 0.42);
        float cloud_alpha = smoothstep(0.47, 0.77, dens_raw);

        // Fade cleanly into atmospheric haze at the horizon
        float horizon_fade = smoothstep(0.015, 0.19, d.y);
        cloud_alpha *= horizon_fade * 0.88;

        if (cloud_alpha > 1e-3) {
            float2 sun_step = safe_normalize(float3(sun_dir.x, 0.0, sun_dir.z), float3(1.0, 0.0, 0.0)).xz * 0.065;
            float dens_sun = fbm4_clouds(cloud_uv + sun_step + warp * 0.42);
            float rim_lit = saturate(0.58 + (dens_raw - dens_sun) * 3.8);

            float3 cloud_dark = lerp(zenith_col, mid_col, 0.45) * 0.72 + amb * 0.35;
            float3 cloud_lit  = sun_col * 1.65 + horizon_col * 0.55;

            float fwd = pow(saturate(dot(d, sun_dir)), 6.0);
            cloud_lit += sun_col * (fwd * 1.25 * (1.0 - cloud_alpha * 0.4));

            float3 cloud_col = lerp(cloud_dark, cloud_lit, rim_lit);
            sky = lerp(sky, cloud_col, cloud_alpha);
        }
    }

    return sanitize_rgb(sky);
}

// Representative linear diffuse albedo by RtMaterialClass for non-static fallback hits
float3 fallback_albedo_for_class(uint mat_class) {
    if (mat_class == 1u)  return float3(0.36, 0.38, 0.42); // Metal
    if (mat_class == 2u)  return float3(0.34, 0.27, 0.19); // Dirt / Sand
    if (mat_class == 3u)  return float3(0.32, 0.34, 0.36); // Vent
    if (mat_class == 4u)  return float3(0.28, 0.30, 0.32); // Grate
    if (mat_class == 5u)  return float3(0.55, 0.54, 0.50); // Tile
    if (mat_class == 6u)  return float3(0.06, 0.28, 0.34); // Water
    if (mat_class == 7u)  return float3(0.38, 0.25, 0.14); // Wood
    if (mat_class == 8u)  return float3(0.22, 0.26, 0.30); // Computer
    if (mat_class == 9u)  return float3(0.18, 0.24, 0.26); // Glass
    if (mat_class == 10u) return float3(0.42, 0.28, 0.22); // Flesh
    if (mat_class == 11u) return float3(0.75, 0.78, 0.82); // Snow
    if (mat_class == 13u) return float3(0.70, 0.68, 0.62); // Emissive
    return float3(0.40, 0.39, 0.37);                       // Concrete / Default
}

// ----------------------------------------------------------------------------
// Inline DXR Tier 1.1 RayQuery Wrappers & Per-Triangle Off-Screen Shading
// ----------------------------------------------------------------------------

bool trace_shadow_ray(float3 origin, float3 dir, float t_min, float t_max) {
    if (t_max <= t_min) {
        return false;
    }

    RayDesc ray;
    ray.Origin    = origin;
    ray.Direction = dir;
    ray.TMin      = t_min;
    ray.TMax      = t_max;

    // Hardware-skip NON_OPAQUE translucent glass/water so sunlight & room lights stream through windows!
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER | RAY_FLAG_CULL_NON_OPAQUE> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFFu, ray);
    q.Proceed();
    return (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
}

float trace_ao_ray(float3 origin, float3 dir, float t_min, float t_max) {
    RayDesc ray;
    ray.Origin    = origin;
    ray.Direction = dir;
    ray.TMin      = t_min;
    ray.TMax      = t_max;

    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER | RAY_FLAG_CULL_NON_OPAQUE> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFFu, ray);
    q.Proceed();
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        return q.CommittedRayT();
    }
    return -1.0;
}

bool trace_translucent_pane(float3 origin, float3 dir, float t_min, float t_max, out float out_t) {
    out_t = -1.0;
    if (t_max <= t_min) {
        return false;
    }
    RayDesc ray;
    ray.Origin    = origin;
    ray.Direction = dir;
    ray.TMin      = t_min;
    ray.TMax      = t_max;

    RayQuery<RAY_FLAG_CULL_OPAQUE> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFFu, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            q.CommitNonOpaqueTriangleHit();
        }
    }
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        out_t = q.CommittedRayT();
        return true;
    }
    return false;
}

struct HitSurface {
    bool   hit;
    bool   has_screen_radiance;
    float  t;
    float3 world_pos;
    float3 normal;
    float3 albedo;
    float3 emissive;
    float3 screen_radiance_lin;
    float  roughness;
    float  metallic;
    float3 f0;
    uint   surface_flags;
    uint   material_class;
};

// Full closest-hit RayQuery<RAY_FLAG_NONE> with g_tri_surfaces per-triangle
// off-screen shading + on-screen G-buffer refinement for crisp mirror reflections
HitSurface trace_closest_hit(float3 origin, float3 dir, float t_min, float t_max, float inv_pre_exp) {
    HitSurface hs;
    hs.hit                 = false;
    hs.has_screen_radiance = false;
    hs.t                   = 0.0;
    hs.world_pos           = origin;
    hs.normal              = -dir;
    hs.albedo              = float3(0.40, 0.39, 0.37);
    hs.emissive            = float3(0.0, 0.0, 0.0);
    hs.screen_radiance_lin = float3(0.0, 0.0, 0.0);
    hs.roughness           = 0.85;
    hs.metallic            = 0.0;
    hs.f0                  = float3(0.04, 0.04, 0.04);
    hs.surface_flags       = 0u;
    hs.material_class      = 0u;

    RayDesc ray;
    ray.Origin    = origin;
    ray.Direction = dir;
    ray.TMin      = t_min;
    ray.TMax      = t_max;

    RayQuery<RAY_FLAG_CULL_NON_OPAQUE> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFFu, ray);
    q.Proceed();

    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        return hs;
    }

    hs.hit       = true;
    hs.t         = q.CommittedRayT();
    hs.world_pos = origin + dir * hs.t;

    uint inst_id = q.CommittedInstanceID();
    uint geom_id = q.CommittedGeometryIndex();
    uint prim_id = q.CommittedPrimitiveIndex();
    // Static opaque worldspawn is merged into Geometry 0 -> 1:1 exact prim_id in g_tri_surfaces!
    bool has_tri_surface = (inst_id == 0u && geom_id == 0u && prim_id < g_pass_param);

    // 1. Resolve true per-triangle surface attributes from g_tri_surfaces (t14)
    uint mat_idx = inst_id;
    if (has_tri_surface) {
        RtTriangleSurface ts = g_tri_surfaces[prim_id];
        hs.normal = safe_normalize(unpack_oct_normal(ts.packed_normal_oct), -dir);
        if (dot(hs.normal, -dir) < 0.0) {
            hs.normal = -hs.normal;
        }

        float4 alb_srgb = unpack_rgba8(ts.packed_albedo_rgba8);
        hs.albedo = max(pow(max(alb_srgb.rgb, float3(0.0, 0.0, 0.0)), 2.2), float3(0.015, 0.015, 0.015));

        float4 em_rgba = unpack_rgba8(ts.packed_emissive_rgba8);
        float  em_str  = em_rgba.a * 16.0;
        if ((g_feature_flags & kRtFlagEmissive) != 0u && em_str > 0.001) {
            hs.emissive = sanitize_rgb(em_rgba.rgb * em_str);
        }

        mat_idx = ts.material_index;
    }

    // Fetch material parameters from g_materials (t1)
    if (g_material_count > 0u) {
        uint safe_mat = min(mat_idx, g_material_count - 1u);
        RtMaterialData mat = g_materials[safe_mat];
        hs.roughness      = clamp(mat.roughness, 0.04, 1.0);
        hs.metallic       = saturate(mat.metallic);
        hs.f0             = sanitize_rgb(mat.f0_rgb);
        hs.surface_flags  = mat.surface_flags;
        hs.material_class = mat.material_class;

        if ((mat.surface_flags & kRtMatFlagSky) != 0u) {
            hs.hit = false;
            hs.t   = 0.0;
            return hs;
        }

        if (!has_tri_surface) {
            hs.albedo = fallback_albedo_for_class(mat.material_class);
        }

        if ((g_feature_flags & kRtFlagEmissive) != 0u &&
            (mat.surface_flags & kRtMatFlagEmissive) != 0u &&
            mat.emissive_strength > 0.001) {
            float3 mat_em = sanitize_rgb(mat.emissive_rgb * mat.emissive_strength);
            hs.emissive = max(hs.emissive, mat_em);
        }
    }

    // 2. Refine with on-screen G-buffer when the hit projects cleanly with matching depth
    //    for pixel-sharp mirror reflections, seamlessly retaining g_tri_surfaces off-screen.
    float4 hit_clip = mul(g_view_proj, float4(hs.world_pos, 1.0));
    float  cam_near = max(g_camera_near, 0.1);
    float  cam_far  = max(g_camera_far, cam_near + 1.0);
    if (hit_clip.w > cam_near && hit_clip.w < cam_far) {
        float2 hit_ndc = hit_clip.xy / hit_clip.w;
        float2 hit_uv  = float2(hit_ndc.x * 0.5 + 0.5, 0.5 - hit_ndc.y * 0.5);
        if (hit_uv.x >= 0.005 && hit_uv.x <= 0.995 && hit_uv.y >= 0.005 && hit_uv.y <= 0.995) {
            float gbuf_z = g_linear_depth.SampleLevel(g_point_clamp, hit_uv, 0.0);
            float hit_z  = dot(hs.world_pos - g_camera_pos_near.xyz,
                               safe_normalize(g_camera_fwd_far.xyz, float3(0.0, 0.0, -1.0)));
            float z_tol  = max(14.0, abs(hit_z) * 0.08);
            if (isfinite(gbuf_z) && gbuf_z < cam_far * 0.995 && abs(gbuf_z - hit_z) <= z_tol) {
                float4 gbuf_nr  = g_world_normal_roughness.SampleLevel(g_point_clamp, hit_uv, 0.0);
                float4 gbuf_da  = g_diffuse_albedo.SampleLevel(g_linear_clamp, hit_uv, 0.0);
                float4 gbuf_sa  = g_specular_albedo.SampleLevel(g_linear_clamp, hit_uv, 0.0);
                float3 gbuf_hdr = sanitize_rgb(g_scene_color_hdr.SampleLevel(g_linear_clamp, hit_uv, 0.0).rgb) * inv_pre_exp;

                if (dot(gbuf_nr.xyz, gbuf_nr.xyz) > 0.01) {
                    hs.normal = safe_normalize(gbuf_nr.xyz, hs.normal);
                    if (dot(hs.normal, -dir) < 0.0) {
                        hs.normal = -hs.normal;
                    }
                    hs.roughness = clamp(gbuf_nr.w, 0.04, 1.0);
                }
                hs.metallic = saturate(gbuf_sa.w);
                hs.f0       = sanitize_rgb(gbuf_sa.rgb);
                hs.albedo   = max(sanitize_rgb(gbuf_da.rgb) + hs.metallic * hs.f0, float3(0.02, 0.02, 0.02));
                if ((g_feature_flags & kRtFlagEmissive) != 0u && gbuf_da.w > 16.001) {
                    float emit_str = gbuf_da.w - 16.0;
                    hs.emissive = max(hs.emissive, hs.albedo * emit_str);
                }
                hs.screen_radiance_lin = gbuf_hdr;
                hs.has_screen_radiance = true;
            }
        }
    }

    // Fallback normal only when neither g_tri_surfaces nor G-buffer matched
    if (!has_tri_surface && !hs.has_screen_radiance) {
        float3 dominant_axis = float3(
            (abs(dir.x) >= abs(dir.y) && abs(dir.x) >= abs(dir.z)) ? -sign(dir.x) : 0.0,
            (abs(dir.y) >  abs(dir.x) && abs(dir.y) >= abs(dir.z)) ? -sign(dir.y) : 0.0,
            (abs(dir.z) >  abs(dir.x) && abs(dir.z) >  abs(dir.y)) ? -sign(dir.z) : 0.0
        );
        hs.normal = safe_normalize(lerp(-dir, dominant_axis, 0.55), -dir);
        if (dot(hs.normal, -dir) < 0.0) {
            hs.normal = -hs.normal;
        }
    }

    return hs;
}

// ----------------------------------------------------------------------------
// Light Evaluation & Anti-Self-Occlusion Soft-Shadow Ray Generation
// ----------------------------------------------------------------------------

struct LightEval {
    bool   valid;
    float3 dir_to_light;
    float  dist;
    float3 radiance;      // Unshadowed incident irradiance (excluding NdotL)
    float  ndotl;
};

LightEval eval_light_unshadowed(RtLightData lt, float3 world_pos, float3 normal, float max_ray_dist) {
    LightEval ev;
    ev.valid        = false;
    ev.dir_to_light = float3(0.0, 1.0, 0.0);
    ev.dist         = 0.0;
    ev.radiance     = float3(0.0, 0.0, 0.0);
    ev.ndotl        = 0.0;

    if (lt.intensity <= 1e-4) {
        return ev;
    }

    if (lt.light_type == kRtLightDirectionalSun) {
        float3 L = safe_normalize(lt.direction_yup, float3(0.35, 0.85, 0.38));
        float ndl = dot(normal, L);
        if (ndl <= 1e-4) {
            return ev;
        }
        ev.valid        = true;
        ev.dir_to_light = L;
        ev.dist         = max_ray_dist;
        ev.ndotl        = ndl;
        ev.radiance     = sanitize_rgb(lt.color_linear * (lt.intensity * 1.85));
        return ev;
    }

    float3 to_light = lt.position_yup - world_pos;
    float dist_sq = dot(to_light, to_light);
    float range = max(lt.range, 16.0);
    if (dist_sq >= range * range || dist_sq < 1e-6) {
        return ev;
    }

    float dist = sqrt(dist_sq);
    float3 L = to_light / dist;
    float ndl = dot(normal, L);
    if (ndl <= 1e-4) {
        return ev;
    }

    // Smooth Karis / Lagarde windowed inverse-square attenuation calibrated for GoldSrc units
    float ratio = dist / range;
    float r2 = ratio * ratio;
    float window = saturate(1.0 - r2 * r2);
    window *= window;

    float eff_radius = max(lt.radius, 10.0);
    // Soft area-light near-field knee (4096 = 64u^2) keeps mid-room bright without blowing out ceilings right beside lamps
    float atten = window * kGoldSrcLightRefDistSq / (dist_sq + eff_radius * eff_radius + 4096.0);

    if (lt.light_type == kRtLightSpot || lt.light_type == kRtLightFlashlightSpot) {
        float3 spot_dir = safe_normalize(lt.direction_yup, float3(0.0, -1.0, 0.0));
        float cos_theta = dot(-L, spot_dir);
        float cone = smoothstep(lt.cos_outer_cone, max(lt.cos_inner_cone, lt.cos_outer_cone + 1e-4), cos_theta);
        if (cone <= 1e-4) {
            return ev;
        }
        atten *= cone;
    } else if (lt.light_type == kRtLightAreaEmissive) {
        float3 emit_n = safe_normalize(lt.direction_yup, float3(0.0, -1.0, 0.0));
        float raw_cos = dot(-L, emit_n);
        if (raw_cos <= -0.08) {
            return ev;
        }
        // Soft frosted-glass sconce wrap so wall/ceiling trims beside fixtures receive smooth natural light
        float emit_cos = saturate(raw_cos * 0.85 + 0.15);
        atten *= emit_cos;
    }

    // Crisp 1.45x punch for dynamic muzzle flashes, rockets, and explosions
    float light_punch = (lt.light_type == kRtLightDynamicPoint) ? 1.45 : 1.0;

    float3 rad = sanitize_rgb(lt.color_linear * (lt.intensity * atten * light_punch));
    if (luminance_rgb(rad) <= 1e-5) {
        return ev;
    }

    ev.valid        = true;
    ev.dir_to_light = L;
    ev.dist         = dist;
    ev.ndotl        = ndl;
    ev.radiance     = rad;
    return ev;
}

bool is_light_occluded(RtLightData lt, LightEval ev, float3 shadow_origin, float2 jitter_u) {
    if ((g_feature_flags & kRtFlagShadows) == 0u) {
        return false;
    }

    float3 shadow_dir  = ev.dir_to_light;
    float  shadow_tmax = ev.dist;

    if (lt.light_type == kRtLightDirectionalSun) {
        // Crisp-near / soft-far SEUS-PTGI solar disk angular radius
        float ang_r = (lt.radius > 1e-4) ? lt.radius : 0.024;
        shadow_dir  = sample_cone_direction(jitter_u, ev.dir_to_light, ang_r);
        shadow_tmax = ev.dist;
    } else if (lt.light_type == kRtLightAreaEmissive) {
        // Compact aperture-mouth disk jitter + proportional clearance (zero hard circles, zero recessed-bezel self-occlusion!)
        float3 emit_n    = safe_normalize(lt.direction_yup, -ev.dir_to_light);
        float  src_r     = min(clamp(lt.radius * 0.30, 1.5, 5.5), ev.dist * 0.08);

        float3 sample_pos = lt.position_yup + emit_n * 3.0;
        if (src_r > 0.25) {
            float2 d = sample_disk_concentric(jitter_u) * src_r;
            float3 t, b;
            build_onb(emit_n, t, b);
            sample_pos += t * d.x + b * d.y;
        }

        float3 to_sample = sample_pos - shadow_origin;
        float d_len = length(to_sample);
        if (d_len <= 2.5) {
            return false;
        }
        float clearance = min(d_len * 0.24, 18.0);
        shadow_dir  = to_sample / d_len;
        shadow_tmax = max(d_len - clearance, 0.5);
    } else {
        // Soft area disk shadow jitter for point/spot/dynamic lights with smooth proportional fixture clearance
        float src_r = min(clamp(lt.radius * 0.40, 2.0, 7.5), ev.dist * 0.12);

        float3 sample_pos = lt.position_yup;
        if (src_r > 0.25) {
            float2 d = sample_disk_concentric(jitter_u) * src_r;
            float3 t, b;
            build_onb(ev.dir_to_light, t, b);
            sample_pos += t * d.x + b * d.y;
        }

        float3 to_sample = sample_pos - shadow_origin;
        float d_len = length(to_sample);
        if (d_len <= 2.5) {
            return false;
        }
        float clearance = min(d_len * 0.18, max(lt.radius * 0.85, 10.0));
        shadow_dir  = to_sample / d_len;
        shadow_tmax = max(d_len - clearance, 0.5);
    }

    return trace_shadow_ray(shadow_origin, shadow_dir, 0.05, shadow_tmax);
}

// ----------------------------------------------------------------------------
// Secondary Hit-Point Shading (Shadowed Colored GI & Crisp RT Reflections)
// ----------------------------------------------------------------------------

float3 shade_secondary_hit(
    HitSurface hs,
    uint       light_count,
    float      max_ray_dist,
    inout uint rng,
    bool       hybrid_mode,
    bool       is_specular_ray
) {
    // In Hybrid mode, on-screen hits directly reuse the pre-lit textured G-buffer radiance
    if (hybrid_mode && hs.has_screen_radiance) {
        float em_w = is_specular_ray ? 0.50 : 0.08;
        return clamp_firefly_rgb(hs.screen_radiance_lin + hs.emissive * em_w, 24.0);
    }

    float3 hit_n = hs.normal;
    float3 hit_origin = hs.world_pos + hit_n * max(1.25, hs.t * 0.0008);

    // 2nd-bounce hemisphere sky + ground bounce (neutral indoor floor when no sun)
    float3 amb_base = max(g_sky_ambient_time.rgb, float3(0.028, 0.032, 0.038));
    float3 diffuse_irrad_over_pi;
    if (has_directional_sun()) {
        float3 sky_amb = eval_physical_sky(lerp(hit_n, float3(0.0, 1.0, 0.0), 0.35), false, false);
        float  sky_vis = saturate(hit_n.y * 0.5 + 0.5);
        float3 ground_bounce = amb_base * float3(0.45, 0.42, 0.38);
        diffuse_irrad_over_pi = lerp(ground_bounce, sky_amb, sky_vis) * (hybrid_mode ? 0.45 : 0.56);
    } else {
        diffuse_irrad_over_pi = amb_base * 0.42;
    }

    // Direct Sun contribution at secondary hit with 1 shadow ray
    if (has_directional_sun()) {
        float3 sun_dir = safe_normalize(g_sun_dir_has_sun.xyz, float3(0.35, 0.85, 0.38));
        float ndl = dot(hit_n, sun_dir);
        if (ndl > 1e-3) {
            float3 sun_ray_dir = sample_cone_direction(rng_next_float2(rng), sun_dir, 0.024);
            bool blocked = ((g_feature_flags & kRtFlagShadows) != 0u)
                ? trace_shadow_ray(hit_origin, sun_ray_dir, 0.05, max_ray_dist)
                : false;
            if (!blocked) {
                diffuse_irrad_over_pi += sanitize_rgb(g_sun_color_pre_exp.rgb * (1.85 * ndl * kInvPi));
            }
        }
    }

    // Shadowed Top-2 local light evaluation at secondary hit:
    // eliminates multi-room wall light leaks while remaining fast and deterministic!
    if (light_count > 0u) {
        uint  sec_idx[2]   = { 0xFFFFFFFFu, 0xFFFFFFFFu };
        float sec_score[2] = { 0.0, 0.0 };
        uint  max_scan     = min(light_count, 256u);

        for (uint i = 0u; i < max_scan; ++i) {
            RtLightData lt = g_lights[i];
            if (lt.light_type == kRtLightDirectionalSun || lt.intensity <= 1e-4) {
                continue;
            }
            if (lt.light_type == kRtLightAreaEmissive && (g_feature_flags & kRtFlagEmissive) == 0u) {
                continue;
            }
            float3 to_l = lt.position_yup - hs.world_pos;
            float  d2   = dot(to_l, to_l);
            float  r_l  = max(lt.range, 16.0);
            if (d2 >= r_l * r_l || d2 < 1e-6) {
                continue;
            }
            LightEval ev = eval_light_unshadowed(lt, hs.world_pos, hit_n, max_ray_dist);
            if (!ev.valid) {
                continue;
            }
            float sc = luminance_rgb(ev.radiance) * ev.ndotl;
            if (sc > sec_score[0]) {
                sec_score[1] = sec_score[0]; sec_idx[1] = sec_idx[0];
                sec_score[0] = sc;           sec_idx[0] = i;
            } else if (sc > sec_score[1]) {
                sec_score[1] = sc;           sec_idx[1] = i;
            }
        }

        [unroll]
        for (uint k = 0u; k < 2u; ++k) {
            if (sec_idx[k] == 0xFFFFFFFFu) {
                continue;
            }
            RtLightData lt = g_lights[sec_idx[k]];
            LightEval ev = eval_light_unshadowed(lt, hs.world_pos, hit_n, max_ray_dist);
            if (!ev.valid) {
                continue;
            }
            // Trace true hardware visibility ray at secondary hit (zero light leaking through walls!)
            float3 tgt_pos  = (lt.light_type == kRtLightAreaEmissive)
                ? (lt.position_yup + safe_normalize(lt.direction_yup, -ev.dir_to_light) * 3.0)
                : lt.position_yup;
            float3 to_tgt   = tgt_pos - hit_origin;
            float  d_tgt    = length(to_tgt);
            bool   occluded = false;
            if ((g_feature_flags & kRtFlagShadows) != 0u && d_tgt > 2.5) {
                float clearance = (lt.light_type == kRtLightAreaEmissive)
                    ? min(d_tgt * 0.24, 18.0)
                    : min(d_tgt * 0.18, max(lt.radius * 0.85, 10.0));
                occluded = trace_shadow_ray(hit_origin, to_tgt / d_tgt, 0.05, max(d_tgt - clearance, 0.5));
            }
            if (!occluded) {
                float3 l_contrib = ev.radiance * (ev.ndotl * kInvPi);
                if (lt.light_type == kRtLightDynamicPoint) {
                    l_contrib *= float3(1.22, 1.06, 0.88);
                }
                diffuse_irrad_over_pi += clamp_firefly_rgb(l_contrib, 8.0);
            }
        }
    }

    float3 hit_albedo = hs.albedo;
    if ((hs.surface_flags & kRtMatFlagWater) != 0u) {
        float3 water_tint = float3(0.05, 0.34, 0.42);
        float  caustic = has_directional_sun() ? eval_water_caustics(hs.world_pos.xz, g_sky_ambient_time.w) : 0.0;
        hit_albedo = lerp(hit_albedo, water_tint, 0.68) + water_tint * (caustic * 0.55);
    }

    float3 diffuse_albedo = hit_albedo * (1.0 - hs.metallic);
    // NEE energy conservation: emissive fixtures are already explicitly sampled via AreaEmissive
    // direct lighting; diffuse GI keeps only 6% emissive glow (kills 16x firefly noise & 2x washout),
    // while specular reflection rays keep 100% emissive so lamps reflect crisply in glossy floors/glass!
    float3 emit_term = is_specular_ray ? hs.emissive : (hs.emissive * 0.06);
    float3 lit = emit_term + diffuse_albedo * diffuse_irrad_over_pi;
    return clamp_firefly_rgb(lit, is_specular_ray ? 28.0 : 12.0);
}

// ----------------------------------------------------------------------------
// Fast Volumetric Ray-Traced God-Rays (Sun + At Most 1 Flashlight, 3 Steps)
// ----------------------------------------------------------------------------

float3 compute_volumetric_shafts(
    uint2  px,
    float3 cam_pos,
    float3 view_dir,
    float  linear_depth,
    float  max_ray_dist,
    uint   light_count,
    bool   sky_only
) {
    if (g_rt_mode < 1u || (g_feature_flags & kRtFlagShadows) == 0u || linear_depth < 40.0) {
        return float3(0.0, 0.0, 0.0);
    }

    float t_start = 16.0;
    float t_end   = min(linear_depth, 1800.0);
    if (t_end <= t_start + 8.0) {
        return float3(0.0, 0.0, 0.0);
    }

    bool   sun_active = has_directional_sun();
    float3 sun_dir    = safe_normalize(g_sun_dir_has_sun.xyz, float3(0.35, 0.85, 0.38));
    float3 sun_col    = sanitize_rgb(g_sun_color_pre_exp.rgb);
    bool   use_sun    = sun_active && (luminance_rgb(sun_col) > 1e-4);
    float  sun_phase  = use_sun ? henyey_greenstein(dot(view_dir, sun_dir), 0.72) : 0.0;

    // On sky pixels: ZERO light buffer reads, only sun shafts (3 rays total).
    // On geometry pixels: scan only the last min(light_count, 16u) lights for the player flashlight.
    uint flash_idx = 0xFFFFFFFFu;
    if (!sky_only && light_count > 0u) {
        uint tail_count = min(light_count, 16u);
        uint scan_start = light_count - tail_count;
        for (uint i = light_count; i > scan_start; ) {
            --i;
            RtLightData lt = g_lights[i];
            if (lt.light_type == kRtLightFlashlightSpot && lt.intensity > 1e-4) {
                flash_idx = i;
                break;
            }
        }
    }

    bool has_flashlight = (flash_idx != 0xFFFFFFFFu);
    if (!use_sun && !has_flashlight) {
        return float3(0.0, 0.0, 0.0);
    }

    RtLightData flash_lt = (RtLightData)0;
    if (has_flashlight) {
        flash_lt = g_lights[flash_idx];
    }

    float3 scatter_accum = float3(0.0, 0.0, 0.0);
    float  march_span    = t_end - t_start;
    static const uint kVolSteps = 3u;
    float  inv_steps     = 1.0 / float(kVolSteps);

    [unroll]
    for (uint s = 0u; s < kVolSteps; ++s) {
        float jitter = blue_noise_2d(px, g_frame_counter, 24u + s).x;
        float u0 = float(s) * inv_steps;
        float u1 = float(s + 1u) * inv_steps;
        float uq = lerp(u0, u1, jitter);

        // Quadratic spacing concentrates precision near the camera & portals
        float t  = t_start + (uq * uq) * march_span;
        float dt = (u1 * u1 - u0 * u0) * march_span;
        float3 sample_pos = cam_pos + view_dir * t;

        // Height-attenuated atmospheric dust density (keeps air crisp and clear)
        float rel_y = sample_pos.y - cam_pos.y;
        float dust  = clamp(exp(-max(rel_y + 96.0, 0.0) * 0.0016), 0.25, 1.0);

        if (use_sun) {
            if (!trace_shadow_ray(sample_pos, sun_dir, 0.1, max_ray_dist)) {
                scatter_accum += sun_col * (sun_phase * dust * dt * 0.00042);
            }
        }

        if (has_flashlight) {
            float3 to_lt = flash_lt.position_yup - sample_pos;
            float  d2    = dot(to_lt, to_lt);
            float  rng_l = max(flash_lt.range, 16.0);
            if (d2 < rng_l * rng_l && d2 >= 16.0) {
                float  d     = sqrt(d2);
                float3 L     = to_lt / d;
                float3 s_dir = safe_normalize(flash_lt.direction_yup, float3(0.0, -1.0, 0.0));
                float  cone  = smoothstep(flash_lt.cos_outer_cone,
                                          max(flash_lt.cos_inner_cone, flash_lt.cos_outer_cone + 1e-4),
                                          dot(-L, s_dir));
                if (cone > 1e-4) {
                    float ratio  = d / rng_l;
                    float r2     = ratio * ratio;
                    float win    = saturate(1.0 - r2 * r2);
                    win *= win;
                    float eff_r  = max(flash_lt.radius, 10.0);
                    float atten  = win * kGoldSrcLightRefDistSq / (d2 + eff_r * eff_r + 1024.0);
                    float phase  = henyey_greenstein(dot(view_dir, L), 0.62);
                    float clearance = max(flash_lt.radius * 1.5, 18.0);
                    if (d <= clearance + 1.0 || !trace_shadow_ray(sample_pos, L, 0.1, d - clearance)) {
                        scatter_accum += flash_lt.color_linear * (flash_lt.intensity * atten * cone * phase * dust * dt * 0.00075);
                    }
                }
            }
        }
    }

    return clamp_firefly_rgb(scatter_accum, 2.2);
}

// ----------------------------------------------------------------------------
// Main Compute Entry Point
// ----------------------------------------------------------------------------

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint2 px = tid.xy;
    if (px.x >= g_render_width || px.y >= g_render_height) {
        return;
    }

    float  depth_hw     = g_depth_hw.Load(int3(px, 0));
    float  linear_depth = g_linear_depth.Load(int3(px, 0));
    float4 norm_rough   = g_world_normal_roughness.Load(int3(px, 0));
    float3 classic_hdr  = sanitize_rgb(g_scene_color_hdr.Load(int3(px, 0)).rgb);

    float far_plane    = (g_camera_far > 1.0) ? g_camera_far : 16384.0;
    float max_ray_dist = min(far_plane, 8192.0);
    float pre_exposure = (g_pre_exposure > 1e-4) ? g_pre_exposure : max(g_sun_color_pre_exp.w, 1e-4);
    float inv_pre_exp  = 1.0 / pre_exposure;
    uint  light_count  = min(g_light_count, kRtMaxLights);

    bool is_sky = (depth_hw >= 0.99999) ||
                  (linear_depth >= far_plane * 0.995) ||
                  (dot(norm_rough.xyz, norm_rough.xyz) < 0.01);

    // Sky pixels: vivid physical atmospheric sky + clouds in Mode 2 + volumetric sun shafts (ZERO light reads)
    if (is_sky || g_rt_mode == 0u || (g_feature_flags & kRtFlagHasTlas) == 0u) {
        float3 sky_out = classic_hdr;
        if (is_sky && g_rt_mode == 2u) {
            float3 view_dir = reconstruct_view_ray_dir(px);
            float3 phys_sky = eval_physical_sky(view_dir, true, true);
            float3 classic_lin = classic_hdr * inv_pre_exp;
            float  blend_w = has_directional_sun() ? 0.97 : 0.72;
            sky_out = lerp(classic_lin, phys_sky, blend_w) * pre_exposure;
        }
        if (is_sky && g_rt_mode >= 1u && (g_feature_flags & kRtFlagHasTlas) != 0u) {
            float3 view_dir = reconstruct_view_ray_dir(px);
            float3 vol_sky  = compute_volumetric_shafts(px, g_camera_pos_near.xyz, view_dir, 1800.0, max_ray_dist, light_count, true);
            sky_out += vol_sky * pre_exposure;
        }
        outRawDiffuseRT[px]  = float4(sanitize_rgb(sky_out), 1.0);
        outRawSpecularRT[px] = float4(0.0, 0.0, 0.0, 0.0);
        outSpecHitDist[px]   = 0.0;
        return;
    }

    float3 N         = safe_normalize(norm_rough.xyz, float3(0.0, 1.0, 0.0));
    float  roughness = clamp(norm_rough.w, 0.04, 1.0);
    float4 diff_a4   = g_diffuse_albedo.Load(int3(px, 0));
    float4 spec_a4   = g_specular_albedo.Load(int3(px, 0));
    float3 diff_alb  = sanitize_rgb(diff_a4.rgb);
    float3 spec_f0   = sanitize_rgb(spec_a4.rgb);
    float  metallic  = saturate(spec_a4.w);
    float  transp    = g_transparency_mask.Load(int3(px, 0));

    float3 world_pos = reconstruct_world_pos(px, depth_hw);
    float3 view_vec  = world_pos - g_camera_pos_near.xyz;
    float3 view_dir  = safe_normalize(view_vec, safe_normalize(g_camera_fwd_far.xyz, float3(0.0, 0.0, -1.0)));
    float3 V         = -view_dir;

    if (dot(N, V) < 0.0) {
        N = -N;
    }

    // Detect primary water surface for animated wave normals, turquoise Beer-Lambert tint & caustics
    bool is_water = (transp > 0.15 && roughness <= 0.16 && metallic < 0.15 && abs(N.y) > 0.65);
    bool is_glass = (transp > 0.25 && roughness <= 0.14 && !is_water);
    float3 N_shade = is_water ? perturb_water_normal(N, world_pos, g_sky_ambient_time.w) : N;
    if (is_water) {
        roughness = min(roughness, 0.05);
        spec_f0   = max(spec_f0, float3(0.025, 0.025, 0.025));
    } else if (is_glass) {
        roughness = min(roughness, 0.06);
        spec_f0   = max(spec_f0, float3(0.06, 0.06, 0.06));
    }

    float  ray_bias      = max(0.35, linear_depth * 0.0012);
    float3 ray_origin    = world_pos + N * ray_bias;
    float3 shadow_origin = world_pos + N * max(1.25, ray_bias);

    float ao_radius    = 50.0;
    float ao_strength  = 1.0;
    float gi_intensity = 1.15;
    float refl_max_r   = 0.60;

    uint rng = rng_init(px, g_frame_counter, 0u);

    float3 diffuse_rt  = float3(0.0, 0.0, 0.0);
    float3 specular_rt = float3(0.0, 0.0, 0.0);
    float  rtao        = 1.0;
    float  spec_hit_t  = 0.0;
    float  refl_mask   = 0.0;

    // ========================================================================
    // 1. Short-Range 2-SPP Stratified Cosine-Weighted RTAO (Crisp Contact Depth)
    // ========================================================================
    if ((g_feature_flags & kRtFlagAo) != 0u) {
        float occ_sum = 0.0;
        static const uint kAoSamples = 2u;
        [unroll]
        for (uint s = 0u; s < kAoSamples; ++s) {
            float2 u_ao   = blue_noise_2d(px, g_frame_counter, s + 1u);
            u_ao.x        = (float(s) + u_ao.x) * (1.0 / float(kAoSamples));
            float3 ao_dir = sample_cosine_hemisphere(u_ao, N);
            float  hit_t  = trace_ao_ray(ray_origin, ao_dir, 0.05, ao_radius);
            if (hit_t > 0.0) {
                occ_sum += (1.0 - smoothstep(0.0, ao_radius, hit_t));
            }
        }
        rtao = pow(saturate(1.0 - (occ_sum / float(kAoSamples)) * ao_strength), 1.35);
    }

    // ========================================================================
    // 2. Direct Lighting + Visibility-Aware Top-8 -> 4 Shadowed Static Lights (Mode 2)
    // ========================================================================
    if (g_rt_mode == 1u) {
        // Hybrid mode: strictly dynamic lights only (preserves baked BSP lightmaps)
        for (uint i = 0u; i < light_count; ++i) {
            RtLightData lt = g_lights[i];
            if (lt.light_type != kRtLightDynamicPoint && lt.light_type != kRtLightFlashlightSpot) {
                continue;
            }
            LightEval ev = eval_light_unshadowed(lt, world_pos, N_shade, max_ray_dist);
            if (!ev.valid) {
                continue;
            }
            float2 jitter_u = rng_next_float2(rng);
            if (!is_light_occluded(lt, ev, shadow_origin, jitter_u)) {
                diffuse_rt  += ev.radiance * (ev.ndotl * kInvPi);
                specular_rt += eval_ggx_direct_specular(N_shade, V, ev.dir_to_light, roughness, spec_f0) * ev.radiance;
            }
        }

        // Demodulate baked classic lightmap color by linear albedo + smooth Fresnel conservation
        float3 mod_alb   = max(diff_alb + metallic * spec_f0, float3(0.04, 0.04, 0.04));
        float3 F_view    = fresnel_schlick(saturate(dot(N_shade, V)), spec_f0);
        float  f_luma    = max(F_view.r, max(F_view.g, F_view.b));
        float  refl_keep = ((g_feature_flags & kRtFlagReflections) != 0u)
            ? (1.0 - saturate(f_luma * (1.0 - roughness * 0.85) * 0.75))
            : 1.0;
        float3 classic_demod_lin = (classic_hdr * inv_pre_exp) / mod_alb;
        float  hybrid_ao = lerp(0.32, 1.0, rtao);
        diffuse_rt = classic_demod_lin * (hybrid_ao * refl_keep) + diffuse_rt;

        if ((g_feature_flags & kRtFlagGi) != 0u) {
            float2 u_gi   = blue_noise_2d(px, g_frame_counter, 8u);
            float3 gi_dir = sample_cosine_hemisphere(u_gi, N);
            HitSurface gi_hit = trace_closest_hit(ray_origin, gi_dir, 0.25, max_ray_dist, inv_pre_exp);
            float3 gi_rad = gi_hit.hit
                ? shade_secondary_hit(gi_hit, light_count, max_ray_dist, rng, true, false)
                : eval_physical_sky(gi_dir, false, false);
            diffuse_rt += gi_rad * (0.18 * lerp(0.45, 1.0, rtao));
        }
    } else if (g_rt_mode == 2u) {
        bool evaluated_sun_in_list = false;

        // Maintain deterministic Top-8 static local light candidates, then trace shadow rays in
        // descending score order until 4 VISIBLE unoccluded lights are shaded (prevents behind-wall
        // lights from stealing slots & popping walls on/off as the player moves; zero residual leak!)
        static const uint kMaxLightCands = 8u;
        uint  top_idx[kMaxLightCands];
        float top_score[kMaxLightCands];
        [unroll]
        for (uint c_i = 0u; c_i < kMaxLightCands; ++c_i) {
            top_idx[c_i]   = 0xFFFFFFFFu;
            top_score[c_i] = -1.0;
        }
        uint top_cnt = 0u;

        for (uint i = 0u; i < light_count; ++i) {
            RtLightData lt = g_lights[i];

            if (lt.light_type == kRtLightAreaEmissive && (g_feature_flags & kRtFlagEmissive) == 0u) {
                continue;
            }

            LightEval ev = eval_light_unshadowed(lt, world_pos, N_shade, max_ray_dist);
            if (!ev.valid) {
                continue;
            }

            if (lt.light_type == kRtLightDirectionalSun ||
                lt.light_type == kRtLightDynamicPoint ||
                lt.light_type == kRtLightFlashlightSpot) {
                if (lt.light_type == kRtLightDirectionalSun) {
                    evaluated_sun_in_list = true;
                }
                float2 jitter_u = (lt.light_type == kRtLightDirectionalSun)
                    ? blue_noise_2d(px, g_frame_counter, 4u)
                    : rng_next_float2(rng);
                if (!is_light_occluded(lt, ev, shadow_origin, jitter_u)) {
                    diffuse_rt  += ev.radiance * (ev.ndotl * kInvPi);
                    specular_rt += eval_ggx_direct_specular(N_shade, V, ev.dir_to_light, roughness, spec_f0) * ev.radiance;
                }
                continue;
            }

            float score = luminance_rgb(ev.radiance) * ev.ndotl;
            if (score > top_score[kMaxLightCands - 1u]) {
                uint ins = kMaxLightCands - 1u;
                [unroll]
                for (uint m = kMaxLightCands - 1u; m > 0u; --m) {
                    if (score > top_score[m - 1u]) {
                        top_score[m] = top_score[m - 1u];
                        top_idx[m]   = top_idx[m - 1u];
                        ins = m - 1u;
                    }
                }
                top_score[ins] = score;
                top_idx[ins]   = i;
                top_cnt        = min(top_cnt + 1u, kMaxLightCands);
            }
        }

        // Fallback DirectionalSun from FrameCB if host populated sun_color without an entry in g_lights
        if (!evaluated_sun_in_list && has_directional_sun() && luminance_rgb(g_sun_color_pre_exp.rgb) > 1e-5) {
            RtLightData sun_lt;
            sun_lt.position_yup     = float3(0.0, 0.0, 0.0);
            sun_lt.radius           = 0.024;
            sun_lt.direction_yup    = safe_normalize(g_sun_dir_has_sun.xyz, float3(0.35, 0.85, 0.38));
            sun_lt.range            = 0.0;
            sun_lt.color_linear     = sanitize_rgb(g_sun_color_pre_exp.rgb);
            sun_lt.intensity        = 1.0;
            sun_lt.cos_inner_cone   = 1.0;
            sun_lt.cos_outer_cone   = 1.0;
            sun_lt.light_type       = kRtLightDirectionalSun;
            sun_lt.lightstyle_index = 0u;

            LightEval sun_ev = eval_light_unshadowed(sun_lt, world_pos, N_shade, max_ray_dist);
            if (sun_ev.valid) {
                float2 sun_u = blue_noise_2d(px, g_frame_counter, 4u);
                if (!is_light_occluded(sun_lt, sun_ev, shadow_origin, sun_u)) {
                    diffuse_rt  += sun_ev.radiance * (sun_ev.ndotl * kInvPi);
                    specular_rt += eval_ggx_direct_specular(N_shade, V, sun_ev.dir_to_light, roughness, spec_f0) * sun_ev.radiance;
                }
            }
        }

        // Trace deterministic soft area shadows until 4 VISIBLE unoccluded lights are accumulated
        uint visible_lit = 0u;
        for (uint k = 0u; k < top_cnt; ++k) {
            uint li = top_idx[k];
            if (li == 0xFFFFFFFFu) {
                break;
            }
            RtLightData lt = g_lights[li];
            LightEval ev = eval_light_unshadowed(lt, world_pos, N_shade, max_ray_dist);
            if (ev.valid) {
                float2 j_u = blue_noise_2d(px, g_frame_counter, 5u + (k & 3u));
                if (!is_light_occluded(lt, ev, shadow_origin, j_u)) {
                    diffuse_rt  += ev.radiance * (ev.ndotl * kInvPi);
                    specular_rt += eval_ggx_direct_specular(N_shade, V, ev.dir_to_light, roughness, spec_f0) * ev.radiance;
                    ++visible_lit;
                    if (visible_lit >= 4u) {
                        break;
                    }
                }
            }
        }

        // ====================================================================
        // 3. 1-SPP Shadowed Colored Diffuse GI (Energy-Conserving Bounce)
        // ====================================================================
        if ((g_feature_flags & kRtFlagGi) != 0u) {
            float2 u_gi   = blue_noise_2d(px, g_frame_counter, 8u);
            float3 gi_dir = sample_cosine_hemisphere(u_gi, N);
            HitSurface gi_hit = trace_closest_hit(ray_origin, gi_dir, 0.25, max_ray_dist, inv_pre_exp);

            float3 gi_rad = gi_hit.hit
                ? shade_secondary_hit(gi_hit, light_count, max_ray_dist, rng, false, false)
                : eval_physical_sky(gi_dir, false, false);
            diffuse_rt += gi_rad * (gi_intensity * lerp(0.42, 1.0, rtao));
            // Subtle RTAO-sculpted indoor multi-bounce floor so dim rooms stay readable while corners stay deep
            diffuse_rt += max(g_sky_ambient_time.rgb, float3(0.032, 0.036, 0.042)) * (0.50 * rtao);
        } else {
            diffuse_rt += max(g_sky_ambient_time.rgb, float3(0.040, 0.044, 0.050)) * (0.85 * rtao);
        }
    }

    // ========================================================================
    // 4. Crisp Hardware RT Reflections (<= rough_cutoff) & Analytical Fresnel (> rough_cutoff)
    // ========================================================================
    if ((g_feature_flags & kRtFlagReflections) != 0u) {
        float  max_f0       = max(spec_f0.r, max(spec_f0.g, spec_f0.b));
        float  rough_cutoff = (max_f0 > 0.15 || metallic > 0.35) ? 0.78 : refl_max_r;
        float3 F_view       = fresnel_schlick(saturate(dot(N_shade, V)), spec_f0);
        float3 env_fallback = has_directional_sun()
            ? eval_physical_sky(reflect(-V, N_shade), false, false)
            : max(g_sky_ambient_time.rgb, float3(0.03, 0.035, 0.042));
        float  env_boost    = is_glass ? 0.32 : 0.16;

        if (roughness <= rough_cutoff) {
            float2 u_refl = blue_noise_2d(px, g_frame_counter, 11u);
            float3 refl_dir;
            float3 refl_weight;
            float  rough_fade = 1.0 - smoothstep(rough_cutoff * 0.70, rough_cutoff, roughness);
            if (sample_ggx_reflection(N_shade, V, roughness, spec_f0, u_refl, refl_dir, refl_weight)) {
                // Ensure reflection rays also clear the geometric surface normal to prevent grazing black fringes
                float ndr_geom = dot(refl_dir, N);
                if (ndr_geom < 0.06) {
                    refl_dir = safe_normalize(refl_dir + N * (0.08 - ndr_geom), N);
                }

                // Fresnel energy conservation at grazing angles for crisp glossy/mirror sheen
                refl_weight = lerp(refl_weight, max(refl_weight, F_view * 0.85), saturate(1.0 - roughness * 1.15));
                if (is_glass) {
                    refl_weight = max(refl_weight, F_view * 1.25);
                }
                refl_weight *= rough_fade;

                if (luminance_rgb(refl_weight) > 1e-4) {
                    HitSurface refl_hit = trace_closest_hit(ray_origin, refl_dir, 0.25, max_ray_dist, inv_pre_exp);
                    float3 refl_rad;
                    if (refl_hit.hit) {
                        spec_hit_t = refl_hit.t;
                        refl_rad   = shade_secondary_hit(refl_hit, light_count, max_ray_dist, rng, (g_rt_mode == 1u), true);
                    } else {
                        spec_hit_t = min(max_ray_dist, 4096.0);
                        refl_rad   = eval_physical_sky(refl_dir, true, true);
                    }
                    specular_rt += refl_rad * refl_weight;
                    refl_mask = saturate(rough_fade);
                }
            }
            specular_rt += env_fallback * F_view * (1.0 - roughness) * env_boost * rtao * (1.0 - rough_fade);
        } else {
            specular_rt += env_fallback * F_view * (1.0 - roughness) * env_boost * rtao;
        }

        // Translucent architectural glass pane RT reflection (keeps opaque G-buffer behind glass intact!)
        if (transp > 0.08 && !is_water) {
            float glass_t = -1.0;
            float max_glass_t = max(length(view_vec) - 0.5, 1.0);
            if (trace_translucent_pane(g_camera_pos_near.xyz, view_dir, 1.0, max_glass_t, glass_t)) {
                float3 glass_pos = g_camera_pos_near.xyz + view_dir * glass_t;
                // Reconstruct exact 3D glass plane normal via 2 adjacent screen-pixel non-opaque rays
                uint2 px_r = uint2(min(px.x + 1u, g_render_width - 1u), px.y);
                uint2 px_u = uint2(px.x, min(px.y + 1u, g_render_height - 1u));
                float3 dir_r = reconstruct_view_ray_dir(px_r);
                float3 dir_u = reconstruct_view_ray_dir(px_u);
                float  tr = -1.0, tu = -1.0;
                float3 glass_n = -view_dir;
                if (trace_translucent_pane(g_camera_pos_near.xyz, dir_r, 1.0, max_glass_t + 32.0, tr) &&
                    trace_translucent_pane(g_camera_pos_near.xyz, dir_u, 1.0, max_glass_t + 32.0, tu)) {
                    float3 pr = g_camera_pos_near.xyz + dir_r * tr;
                    float3 pu = g_camera_pos_near.xyz + dir_u * tu;
                    glass_n = safe_normalize(cross(pr - glass_pos, pu - glass_pos), -view_dir);
                    if (dot(glass_n, -view_dir) < 0.0) {
                        glass_n = -glass_n;
                    }
                }
                float ndv_g   = saturate(dot(glass_n, -view_dir));
                float3 F_gl   = fresnel_schlick(ndv_g, float3(0.055, 0.062, 0.068));
                float3 g_rdir = reflect(view_dir, glass_n);
                HitSurface g_hit = trace_closest_hit(glass_pos + glass_n * 0.65, g_rdir, 0.25, max_ray_dist, inv_pre_exp);
                float3 g_rad = g_hit.hit
                    ? shade_secondary_hit(g_hit, light_count, max_ray_dist, rng, (g_rt_mode == 1u), true)
                    : eval_physical_sky(g_rdir, true, true);
                // Subtle architectural glass tint on transmitted interior + crisp Fresnel reflection
                float3 glass_tint = lerp(float3(1.0, 1.0, 1.0), float3(0.84, 0.94, 0.96), saturate(transp * 0.55));
                diffuse_rt  *= glass_tint;
                specular_rt  = specular_rt * (1.0 - F_gl) + clamp_firefly_rgb(g_rad * (F_gl * 1.15), 24.0);
                if (g_hit.hit) {
                    spec_hit_t = g_hit.t;
                }
                refl_mask = max(refl_mask, 0.85);
            }
        }
    }

    // Water turquoise Beer-Lambert underwater tint + animated caustics
    if (is_water) {
        float  ndv_w = saturate(dot(N_shade, V));
        float  fres_w = fresnel_schlick(ndv_w, float3(0.02, 0.02, 0.02)).r;
        float3 turquoise_absorb = float3(0.05, 0.36, 0.44);
        float  caustic = has_directional_sun() ? eval_water_caustics(world_pos.xz, g_sky_ambient_time.w) : 0.0;
        float3 sun_c   = has_directional_sun() ? sanitize_rgb(g_sun_color_pre_exp.rgb) : float3(0.35, 0.65, 0.80);
        diffuse_rt = lerp(diffuse_rt * float3(0.45, 0.95, 1.05), turquoise_absorb * (0.65 + caustic * 0.85), 0.55 * (1.0 - fres_w));
        specular_rt += sun_c * (turquoise_absorb * caustic * 0.35 * (1.0 - fres_w));
    }

    // ========================================================================
    // 5. Fast Volumetric Ray-Traced God-Rays & Flashlight Shafts (3 Steps)
    // ========================================================================
    float3 vol_shafts = compute_volumetric_shafts(px, g_camera_pos_near.xyz, view_dir, linear_depth, max_ray_dist, light_count, false);
    specular_rt += vol_shafts;

    // ========================================================================
    // 6. Firefly Clamping, Pre-Exposure Scaling & Output
    // ========================================================================
    diffuse_rt  = clamp_firefly_rgb(diffuse_rt, 48.0) * pre_exposure;
    specular_rt = clamp_firefly_rgb(specular_rt, 64.0) * pre_exposure;

    outRawDiffuseRT[px]  = float4(sanitize_rgb(diffuse_rt), saturate(rtao));
    outRawSpecularRT[px] = float4(sanitize_rgb(specular_rt), refl_mask);
    outSpecHitDist[px]   = isfinite(spec_hit_t) ? max(spec_hit_t, 0.0) : 0.0;
}
