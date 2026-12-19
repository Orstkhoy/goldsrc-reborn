// ============================================================================
// GoldSrc Reborn - DX12 Inline RayQuery Lighting Compute Shader (SM 6.5)
// ============================================================================
// Target : cs_6_5, entry `main`, [numthreads(8, 8, 1)]
// Space  : Right-handed Y-up (+X right, +Y up, -Z forward), GoldSrc units.
// ABI    : 1:1 with Dx12RtContext unified compute root signature
//          (dx12_rt_context.hpp & dx12_rt_gbuffer.cpp: kRtTableLighting).
//
// Lighting Modes (g_rt_mode):
//   1 (Hybrid)      : Preserves baked BSP lightmaps from g_scene_color_hdr (t10).
//                     NEVER traces static-light shadow rays (zero double-darkening).
//                     Traces RT shadows strictly for dynamic lights (DynamicPoint=4,
//                     FlashlightSpot=5), short-range RTAO (output in outRawDiffuseRT.a),
//                     and GGX VNDF RT reflections + SpecularHitDistance.
//   2 (FullRelight) : Full linear-HDR direct lighting with soft-shadow jittered
//                     RT rays across all 6 RtLightType kinds (DirectionalSun,
//                     Point, Spot, AreaEmissive, DynamicPoint, FlashlightSpot),
//                     RTAO, 1-bounce cosine-weighted Diffuse GI, and GGX VNDF RT
//                     reflections + SpecularHitDistance.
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

// GoldSrc unit reference distance for physically grounded inverse-square falloff (~3.6m)
static const float kGoldSrcLightRefDistSq = 144.0 * 144.0;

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

RaytracingAccelerationStructure g_tlas                    : register(t0);
StructuredBuffer<RtMaterialData>g_materials               : register(t1);
StructuredBuffer<RtLightData>   g_lights                  : register(t2);

Texture2D<float>                g_depth_hw                : register(t3);
Texture2D<float>                g_linear_depth            : register(t4);
Texture2D<float4>               g_world_normal_roughness  : register(t5);
Texture2D<float4>               g_diffuse_albedo          : register(t6);
Texture2D<float4>               g_specular_albedo         : register(t7);
Texture2D<float>                g_reactive_mask           : register(t8);
Texture2D<float>                g_transparency_mask       : register(t9);
Texture2D<float4>               g_scene_color_hdr         : register(t10);
Texture2D<float2>               g_motion_vectors          : register(t11);
Texture2D<float>                g_prev_linear_depth       : register(t12);
Texture2D<float4>               g_prev_world_normal_rough : register(t13);

RWTexture2D<float4>             outRawDiffuseRT           : register(u0);
RWTexture2D<float4>             outRawSpecularRT          : register(u1);
RWTexture2D<float>              outSpecHitDist            : register(u2);

SamplerState                    g_linear_clamp            : register(s0);
SamplerState                    g_point_clamp             : register(s1);

// ----------------------------------------------------------------------------
// Math, Sanitization & Spatiotemporal Blue-Noise / PCG PRNG Utilities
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

float rng_next_float(inout uint state) {
    state = pcg_hash(state);
    return float(state & 0x00FFFFFFu) * (1.0 / 16777216.0);
}

float2 rng_next_float2(inout uint state) {
    return float2(rng_next_float(state), rng_next_float(state));
}

// Blue-noise-like Interleaved Gradient Noise with R2 golden-ratio temporal offset
float2 blue_noise_2d(uint2 px, uint frame_idx, uint sample_slot) {
    uint f = (frame_idx + sample_slot * 17u) & 255u;
    float2 p = float2(px) + float2(float(f) * 5.588238, float(f) * 5.588238);
    float n0 = frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
    float2 p1 = float2(px) + float2(13.0, 29.0) + float2(float(f) * 7.123456, float(f) * 3.819660);
    float n1 = frac(52.9829189 * frac(dot(p1, float2(0.06711056, 0.00583715))));
    return float2(frac(n0 + 0.7548776662 * float(sample_slot)), frac(n1 + 0.5698402909 * float(sample_slot)));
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
    if (ndl <= 1e-4) {
        return false;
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
// World Reconstruction, Material Class Fallback & Sky Radiance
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

bool has_directional_sun() {
    return ((g_feature_flags & kRtFlagHasSun) != 0u) || (g_sun_dir_has_sun.w > 0.5);
}

float3 eval_sky_radiance(float3 ray_dir, bool include_sun_disk) {
    float3 d = safe_normalize(ray_dir, float3(0.0, 1.0, 0.0));
    float h = saturate(d.y * 0.5 + 0.5);

    float3 amb = max(g_sky_ambient_time.rgb, float3(0.025, 0.030, 0.040));
    float3 horizon = amb * 1.45;
    float3 zenith  = amb * float3(0.65, 0.85, 1.35);
    float3 sky = lerp(horizon, zenith, pow(saturate(h), 0.72));

    if (has_directional_sun()) {
        float3 sun_dir = safe_normalize(g_sun_dir_has_sun.xyz, float3(0.35, 0.85, 0.38));
        float s_dot = saturate(dot(d, sun_dir));
        float3 sun_col = sanitize_rgb(g_sun_color_pre_exp.rgb);
        sky += sun_col * (0.08 * pow(s_dot, 8.0));
        if (include_sun_disk) {
            float cos_disk = cos(0.025 * 1.5);
            float disk = smoothstep(cos_disk - 0.004, cos_disk + 0.001, s_dot);
            sky += sun_col * (disk * 4.0);
        }
    }
    return sanitize_rgb(sky);
}

// Representative linear diffuse albedo by RtMaterialClass for off-screen secondary hits
float3 fallback_albedo_for_class(uint mat_class) {
    if (mat_class == 1u)  return float3(0.36, 0.38, 0.42); // Metal
    if (mat_class == 2u)  return float3(0.34, 0.27, 0.19); // Dirt / Sand
    if (mat_class == 3u)  return float3(0.32, 0.34, 0.36); // Vent
    if (mat_class == 4u)  return float3(0.28, 0.30, 0.32); // Grate
    if (mat_class == 5u)  return float3(0.55, 0.54, 0.50); // Tile
    if (mat_class == 6u)  return float3(0.08, 0.22, 0.26); // Water
    if (mat_class == 7u)  return float3(0.38, 0.25, 0.14); // Wood
    if (mat_class == 8u)  return float3(0.22, 0.26, 0.30); // Computer
    if (mat_class == 9u)  return float3(0.18, 0.24, 0.26); // Glass
    if (mat_class == 10u) return float3(0.42, 0.28, 0.22); // Flesh
    if (mat_class == 11u) return float3(0.75, 0.78, 0.82); // Snow
    if (mat_class == 13u) return float3(0.70, 0.68, 0.62); // Emissive
    return float3(0.40, 0.39, 0.37);                       // Concrete / Default
}

// ----------------------------------------------------------------------------
// Inline DXR Tier 1.1 RayQuery Wrappers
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

    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFFu, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            q.CommitNonOpaqueTriangleHit();
        }
    }
    return (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
}

float trace_ao_ray(float3 origin, float3 dir, float t_min, float t_max) {
    RayDesc ray;
    ray.Origin    = origin;
    ray.Direction = dir;
    ray.TMin      = t_min;
    ray.TMax      = t_max;

    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFFu, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            q.CommitNonOpaqueTriangleHit();
        }
    }
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        return q.CommittedRayT();
    }
    return -1.0;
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
};

// Full closest-hit RayQuery<RAY_FLAG_NONE> with G-buffer screen-space cache + g_materials lookup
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

    RayDesc ray;
    ray.Origin    = origin;
    ray.Direction = dir;
    ray.TMin      = t_min;
    ray.TMax      = t_max;

    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFFu, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            q.CommitNonOpaqueTriangleHit();
        }
    }

    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        return hs;
    }

    hs.hit       = true;
    hs.t         = q.CommittedRayT();
    hs.world_pos = origin + dir * hs.t;

    // 1. Resolve material metadata from g_materials via CommittedInstanceID()
    uint mat_idx = q.CommittedInstanceID();
    if (g_material_count > 0u && mat_idx < g_material_count) {
        RtMaterialData mat = g_materials[mat_idx];
        hs.roughness = clamp(mat.roughness, 0.04, 1.0);
        hs.metallic  = saturate(mat.metallic);
        hs.f0        = mat.f0_rgb;
        hs.albedo    = fallback_albedo_for_class(mat.material_class);
        if ((g_feature_flags & kRtFlagEmissive) != 0u &&
            (mat.surface_flags & kRtMatFlagEmissive) != 0u &&
            mat.emissive_strength > 0.001) {
            hs.emissive = sanitize_rgb(mat.emissive_rgb * mat.emissive_strength);
        }
        if ((mat.surface_flags & kRtMatFlagSky) != 0u) {
            hs.hit = false;
            hs.t   = 0.0;
            return hs;
        }
    }

    // 2. Reproject hit point into current G-buffer for exact on-screen texture albedo,
    //    world shading normal, emissive strength, and baked/lit radiance cache.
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
                    hs.normal = safe_normalize(gbuf_nr.xyz, -dir);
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

    // Off-screen fallback normal faces incoming ray smoothly
    if (!hs.has_screen_radiance) {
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
// Light Evaluation & Soft-Shadow Ray Generation (All 6 RtLightType Kinds)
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
        ev.radiance     = sanitize_rgb(lt.color_linear * (lt.intensity * 2.2));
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
    float atten = window * kGoldSrcLightRefDistSq / (dist_sq + eff_radius * eff_radius + 1024.0);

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
        float emit_cos = dot(-L, emit_n);
        if (emit_cos <= 1e-4) {
            return ev;
        }
        atten *= emit_cos;
    }

    float3 rad = sanitize_rgb(lt.color_linear * (lt.intensity * atten));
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

bool is_light_occluded(RtLightData lt, LightEval ev, float3 ray_origin, float ray_bias, float2 jitter_u) {
    if ((g_feature_flags & kRtFlagShadows) == 0u) {
        return false;
    }

    float3 shadow_dir  = ev.dir_to_light;
    float  shadow_tmax = ev.dist;

    if (lt.light_type == kRtLightDirectionalSun) {
        float ang_r = (lt.radius > 1e-4) ? lt.radius : 0.025;
        shadow_dir  = sample_cone_direction(jitter_u, ev.dir_to_light, ang_r);
        shadow_tmax = ev.dist;
    } else {
        float src_r = clamp(lt.radius, 0.0, min(ev.dist * 0.45, 48.0));
        float3 sample_pos = lt.position_yup;
        if (src_r > 0.25) {
            float2 d = sample_disk_concentric(jitter_u) * src_r;
            float3 axis = (lt.light_type == kRtLightAreaEmissive)
                ? safe_normalize(lt.direction_yup, -ev.dir_to_light)
                : ev.dir_to_light;
            float3 t, b;
            build_onb(axis, t, b);
            sample_pos += t * d.x + b * d.y;
        }
        float3 to_sample = sample_pos - ray_origin;
        float d_len = length(to_sample);
        if (d_len <= ray_bias * 2.5) {
            return false;
        }
        shadow_dir  = to_sample / d_len;
        shadow_tmax = max(d_len - ray_bias * 2.0, 0.05);
    }

    return trace_shadow_ray(ray_origin, shadow_dir, 0.02, shadow_tmax);
}

// ----------------------------------------------------------------------------
// Secondary Hit-Point Shading (for 1-Bounce Diffuse GI & RT Reflections)
// ----------------------------------------------------------------------------

float3 shade_secondary_hit(
    HitSurface hs,
    uint       light_count,
    float      max_ray_dist,
    inout uint rng,
    bool       hybrid_mode
) {
    // In Hybrid mode, on-screen hits directly reuse the true pre-lit textured G-buffer radiance
    if (hybrid_mode && hs.has_screen_radiance) {
        return clamp_firefly_rgb(hs.screen_radiance_lin + hs.emissive * 0.25, 24.0);
    }

    float3 hit_n = hs.normal;
    float3 hit_origin = hs.world_pos + hit_n * max(0.10, hs.t * 0.0005);

    float3 amb_base = max(g_sky_ambient_time.rgb, float3(0.03, 0.035, 0.04));
    float3 diffuse_irrad_over_pi = amb_base * (hybrid_mode ? 1.15 : 0.45);

    // Direct Sun contribution at secondary hit (with 1 fast jittered shadow ray when facing sun)
    if (has_directional_sun()) {
        float3 sun_dir = safe_normalize(g_sun_dir_has_sun.xyz, float3(0.35, 0.85, 0.38));
        float ndl = dot(hit_n, sun_dir);
        if (ndl > 1e-3) {
            float3 sun_ray_dir = sample_cone_direction(rng_next_float2(rng), sun_dir, 0.025);
            bool blocked = ((g_feature_flags & kRtFlagShadows) != 0u)
                ? trace_shadow_ray(hit_origin, sun_ray_dir, 0.05, max_ray_dist)
                : false;
            if (!blocked) {
                diffuse_irrad_over_pi += sanitize_rgb(g_sun_color_pre_exp.rgb * (2.2 * ndl * kInvPi));
            }
        }
    }

    // Fast analytic local-light illumination at hit point (capped scan for indoor GI & reflections)
    uint scan_limit = min(light_count, 64u);
    for (uint i = 0u; i < scan_limit; ++i) {
        RtLightData lt = g_lights[i];
        if (lt.light_type == kRtLightDirectionalSun) {
            continue;
        }
        if (lt.light_type == kRtLightAreaEmissive && (g_feature_flags & kRtFlagEmissive) == 0u) {
            continue;
        }
        LightEval ev = eval_light_unshadowed(lt, hs.world_pos, hit_n, max_ray_dist);
        if (!ev.valid) {
            continue;
        }
        diffuse_irrad_over_pi += ev.radiance * (ev.ndotl * kInvPi);
    }

    float3 diffuse_albedo = hs.albedo * (1.0 - hs.metallic);
    float3 lit = hs.emissive + diffuse_albedo * diffuse_irrad_over_pi;
    return clamp_firefly_rgb(lit, 24.0);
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

    float far_plane = (g_camera_far > 1.0) ? g_camera_far : 16384.0;
    bool is_sky = (depth_hw >= 0.99999) ||
                  (linear_depth >= far_plane * 0.995) ||
                  (dot(norm_rough.xyz, norm_rough.xyz) < 0.01);

    // Sky pixels pass classic pre-exposed skybox radiance cleanly through diffuse buffer
    if (is_sky || g_rt_mode == 0u || (g_feature_flags & kRtFlagHasTlas) == 0u) {
        outRawDiffuseRT[px]  = float4(classic_hdr, 1.0);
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

    float3 world_pos = reconstruct_world_pos(px, depth_hw);
    float3 V         = safe_normalize(g_camera_pos_near.xyz - world_pos, float3(0.0, 0.0, 1.0));

    if (dot(N, V) < 0.0) {
        N = -N;
    }

    float  ray_bias   = max(0.05, linear_depth * 0.0005);
    float3 ray_origin = world_pos + N * ray_bias;

    float pre_exposure = (g_pre_exposure > 1e-4) ? g_pre_exposure : max(g_sun_color_pre_exp.w, 1e-4);
    float inv_pre_exp  = 1.0 / pre_exposure;
    float ao_radius    = 64.0;
    float ao_strength  = 1.0;
    float gi_intensity = 1.0;
    float refl_max_r   = 0.65;
    float max_ray_dist = min(far_plane, 8192.0);

    uint light_count = min(g_light_count, kRtMaxLights);
    uint rng = rng_init(px, g_frame_counter, 0u);

    float3 diffuse_rt  = float3(0.0, 0.0, 0.0);
    float3 specular_rt = float3(0.0, 0.0, 0.0);
    float  rtao        = 1.0;
    float  spec_hit_t  = 0.0;
    float  refl_mask   = 0.0;

    // ========================================================================
    // 1. Short-Range Cosine-Weighted RTAO (Active in both Mode 1 & Mode 2)
    // ========================================================================
    if ((g_feature_flags & kRtFlagAo) != 0u) {
        float occ_sum = 0.0;
        static const uint kAoSamples = 2u;
        [unroll]
        for (uint s = 0u; s < kAoSamples; ++s) {
            float2 u_ao   = blue_noise_2d(px, g_frame_counter, s + 1u);
            float3 ao_dir = sample_cosine_hemisphere(u_ao, N);
            float  hit_t  = trace_ao_ray(ray_origin, ao_dir, 0.05, ao_radius);
            if (hit_t > 0.0) {
                occ_sum += (1.0 - smoothstep(0.0, ao_radius, hit_t));
            }
        }
        rtao = saturate(1.0 - (occ_sum / float(kAoSamples)) * ao_strength);
    }

    // ========================================================================
    // 2. Direct Lighting + Soft RT Shadows
    //    Mode 1 (Hybrid)     : ONLY dynamic lights (DynamicPoint=4, FlashlightSpot=5)
    //                          NEVER static lights (preserves baked BSP lightmaps!)
    //    Mode 2 (FullRelight): Sun + Dynamic + Static (exact <=3, 2-RIS >3)
    // ========================================================================
    if (g_rt_mode == 1u) {
        // Hybrid mode: strictly dynamic lights only
        for (uint i = 0u; i < light_count; ++i) {
            RtLightData lt = g_lights[i];
            if (lt.light_type != kRtLightDynamicPoint && lt.light_type != kRtLightFlashlightSpot) {
                continue;
            }
            LightEval ev = eval_light_unshadowed(lt, world_pos, N, max_ray_dist);
            if (!ev.valid) {
                continue;
            }
            float2 jitter_u = rng_next_float2(rng);
            if (!is_light_occluded(lt, ev, ray_origin, ray_bias, jitter_u)) {
                diffuse_rt  += ev.radiance * (ev.ndotl * kInvPi);
                specular_rt += eval_ggx_direct_specular(N, V, ev.dir_to_light, roughness, spec_f0) * ev.radiance;
            }
        }

        // Demodulate baked classic lightmap color by full linear albedo so SVGF
        // denoises RTAO + dynamic light shadows without blurring crisp WAD3 textures.
        float3 mod_alb   = max(diff_alb + metallic * spec_f0, float3(0.04, 0.04, 0.04));
        float  max_f0    = max(spec_f0.r, max(spec_f0.g, spec_f0.b));
        float  refl_keep = ((g_feature_flags & kRtFlagReflections) != 0u)
            ? (1.0 - saturate(max_f0 * (1.0 - roughness) * 0.65))
            : 1.0;
        float3 classic_demod_lin = (classic_hdr * inv_pre_exp) / mod_alb;
        diffuse_rt = classic_demod_lin * (rtao * refl_keep) + diffuse_rt;
    } else if (g_rt_mode == 2u) {
        bool evaluated_sun_in_list = false;

        // Track up to 3 contributing static local lights for zero-variance exact evaluation,
        // and simultaneously run 2 unbiased RIS reservoirs for rooms with > 3 lights.
        uint  small_idx[3] = { 0u, 0u, 0u };
        uint  small_cnt    = 0u;

        uint  ris_idx0 = 0u, ris_idx1 = 0u;
        float ris_w0   = 0.0, ris_w1  = 0.0;
        float ris_sum  = 0.0;

        for (uint i = 0u; i < light_count; ++i) {
            RtLightData lt = g_lights[i];

            if (lt.light_type == kRtLightAreaEmissive && (g_feature_flags & kRtFlagEmissive) == 0u) {
                continue;
            }

            LightEval ev = eval_light_unshadowed(lt, world_pos, N, max_ray_dist);
            if (!ev.valid) {
                continue;
            }

            // DirectionalSun & Dynamic lights are always evaluated directly
            if (lt.light_type == kRtLightDirectionalSun ||
                lt.light_type == kRtLightDynamicPoint ||
                lt.light_type == kRtLightFlashlightSpot) {
                if (lt.light_type == kRtLightDirectionalSun) {
                    evaluated_sun_in_list = true;
                }
                float2 jitter_u = (lt.light_type == kRtLightDirectionalSun)
                    ? blue_noise_2d(px, g_frame_counter, 4u)
                    : rng_next_float2(rng);
                if (!is_light_occluded(lt, ev, ray_origin, ray_bias, jitter_u)) {
                    diffuse_rt  += ev.radiance * (ev.ndotl * kInvPi);
                    specular_rt += eval_ggx_direct_specular(N, V, ev.dir_to_light, roughness, spec_f0) * ev.radiance;
                }
                continue;
            }

            // Static local lights: Point (0), Spot (1), AreaEmissive (3)
            if (small_cnt < 3u) {
                small_idx[small_cnt] = i;
            }
            small_cnt += 1u;

            float target_pdf = luminance_rgb(ev.radiance * (ev.ndotl * kInvPi) * max(diff_alb, float3(0.15, 0.15, 0.15)))
                             + luminance_rgb(ev.radiance * spec_f0) * 0.25;
            target_pdf = max(target_pdf, 1e-6);

            ris_sum += target_pdf;
            if (rng_next_float(rng) * ris_sum < target_pdf) {
                ris_idx0 = i;
                ris_w0   = target_pdf;
            }
            if (rng_next_float(rng) * ris_sum < target_pdf) {
                ris_idx1 = i;
                ris_w1   = target_pdf;
            }
        }

        // Fallback DirectionalSun from FrameCB if host populated sun_color without an entry in g_lights
        if (!evaluated_sun_in_list && has_directional_sun() && luminance_rgb(g_sun_color_pre_exp.rgb) > 1e-5) {
            RtLightData sun_lt;
            sun_lt.position_yup     = float3(0.0, 0.0, 0.0);
            sun_lt.radius           = 0.025;
            sun_lt.direction_yup    = safe_normalize(g_sun_dir_has_sun.xyz, float3(0.35, 0.85, 0.38));
            sun_lt.range            = 0.0;
            sun_lt.color_linear     = sanitize_rgb(g_sun_color_pre_exp.rgb);
            sun_lt.intensity        = 1.0;
            sun_lt.cos_inner_cone   = 1.0;
            sun_lt.cos_outer_cone   = 1.0;
            sun_lt.light_type       = kRtLightDirectionalSun;
            sun_lt.lightstyle_index = 0u;

            LightEval sun_ev = eval_light_unshadowed(sun_lt, world_pos, N, max_ray_dist);
            if (sun_ev.valid) {
                float2 sun_u = blue_noise_2d(px, g_frame_counter, 4u);
                if (!is_light_occluded(sun_lt, sun_ev, ray_origin, ray_bias, sun_u)) {
                    diffuse_rt  += sun_ev.radiance * (sun_ev.ndotl * kInvPi);
                    specular_rt += eval_ggx_direct_specular(N, V, sun_ev.dir_to_light, roughness, spec_f0) * sun_ev.radiance;
                }
            }
        }

        // Resolve static local lights
        if (small_cnt > 0u && small_cnt <= 3u) {
            for (uint k = 0u; k < small_cnt; ++k) {
                RtLightData lt = g_lights[small_idx[k]];
                LightEval ev = eval_light_unshadowed(lt, world_pos, N, max_ray_dist);
                if (ev.valid) {
                    float2 j_u = blue_noise_2d(px, g_frame_counter, 5u + k);
                    if (!is_light_occluded(lt, ev, ray_origin, ray_bias, j_u)) {
                        diffuse_rt  += ev.radiance * (ev.ndotl * kInvPi);
                        specular_rt += eval_ggx_direct_specular(N, V, ev.dir_to_light, roughness, spec_f0) * ev.radiance;
                    }
                }
            }
        } else if (small_cnt > 3u) {
            if (ris_w0 > 0.0 && ris_idx0 == ris_idx1 && ris_w1 > 0.0) {
                float weight = 0.5 * (ris_sum / ris_w0 + ris_sum / ris_w1);
                RtLightData lt = g_lights[ris_idx0];
                LightEval ev = eval_light_unshadowed(lt, world_pos, N, max_ray_dist);
                if (ev.valid && !is_light_occluded(lt, ev, ray_origin, ray_bias, blue_noise_2d(px, g_frame_counter, 5u))) {
                    diffuse_rt  += ev.radiance * (ev.ndotl * kInvPi * weight);
                    specular_rt += eval_ggx_direct_specular(N, V, ev.dir_to_light, roughness, spec_f0) * (ev.radiance * weight);
                }
            } else {
                if (ris_w0 > 0.0) {
                    float weight0 = 0.5 * (ris_sum / ris_w0);
                    RtLightData lt0 = g_lights[ris_idx0];
                    LightEval ev0 = eval_light_unshadowed(lt0, world_pos, N, max_ray_dist);
                    if (ev0.valid && !is_light_occluded(lt0, ev0, ray_origin, ray_bias, blue_noise_2d(px, g_frame_counter, 5u))) {
                        diffuse_rt  += ev0.radiance * (ev0.ndotl * kInvPi * weight0);
                        specular_rt += eval_ggx_direct_specular(N, V, ev0.dir_to_light, roughness, spec_f0) * (ev0.radiance * weight0);
                    }
                }
                if (ris_w1 > 0.0) {
                    float weight1 = 0.5 * (ris_sum / ris_w1);
                    RtLightData lt1 = g_lights[ris_idx1];
                    LightEval ev1 = eval_light_unshadowed(lt1, world_pos, N, max_ray_dist);
                    if (ev1.valid && !is_light_occluded(lt1, ev1, ray_origin, ray_bias, blue_noise_2d(px, g_frame_counter, 6u))) {
                        diffuse_rt  += ev1.radiance * (ev1.ndotl * kInvPi * weight1);
                        specular_rt += eval_ggx_direct_specular(N, V, ev1.dir_to_light, roughness, spec_f0) * (ev1.radiance * weight1);
                    }
                }
            }
        }

        // ====================================================================
        // 3. 1-Bounce Cosine-Weighted Diffuse GI (Mode 2 FullRelight)
        // ====================================================================
        if ((g_feature_flags & kRtFlagGi) != 0u) {
            float2 u_gi   = blue_noise_2d(px, g_frame_counter, 8u);
            float3 gi_dir = sample_cosine_hemisphere(u_gi, N);
            HitSurface gi_hit = trace_closest_hit(ray_origin, gi_dir, 0.05, max_ray_dist, inv_pre_exp);

            float3 gi_radiance = gi_hit.hit
                ? shade_secondary_hit(gi_hit, light_count, max_ray_dist, rng, false)
                : eval_sky_radiance(gi_dir, false);

            // Cosine-weighted hemisphere PDF (cos / PI) cancels Lambertian (cos / PI)
            diffuse_rt += gi_radiance * (gi_intensity * lerp(0.45, 1.0, rtao));
        } else {
            diffuse_rt += max(g_sky_ambient_time.rgb, float3(0.03, 0.035, 0.04)) * rtao;
        }
    }

    // ========================================================================
    // 4. Hardware RT Reflections (GGX VNDF, Active in Mode 1 & Mode 2)
    // ========================================================================
    if ((g_feature_flags & kRtFlagReflections) != 0u) {
        float max_f0 = max(spec_f0.r, max(spec_f0.g, spec_f0.b));
        float rough_cutoff = (max_f0 > 0.15 || metallic > 0.35) ? max(refl_max_r, 0.80) : refl_max_r;
        if (roughness <= rough_cutoff) {
            float2 u_refl = blue_noise_2d(px, g_frame_counter, 11u);
            float3 refl_dir;
            float3 refl_weight;
            if (sample_ggx_reflection(N, V, roughness, spec_f0, u_refl, refl_dir, refl_weight)) {
                float rough_fade = 1.0 - smoothstep(rough_cutoff * 0.72, rough_cutoff, roughness);
                refl_weight *= rough_fade;

                if (luminance_rgb(refl_weight) > 1e-4) {
                    HitSurface refl_hit = trace_closest_hit(ray_origin, refl_dir, 0.05, max_ray_dist, inv_pre_exp);
                    float3 refl_rad;
                    if (refl_hit.hit) {
                        spec_hit_t = refl_hit.t;
                        refl_rad   = shade_secondary_hit(refl_hit, light_count, max_ray_dist, rng, (g_rt_mode == 1u));
                    } else {
                        spec_hit_t = 0.0;
                        refl_rad   = eval_sky_radiance(refl_dir, true);
                    }
                    specular_rt += refl_rad * refl_weight;
                    refl_mask = saturate(rough_fade);
                }
            }
        }
    }

    // ========================================================================
    // 5. Firefly Clamping, Pre-Exposure Scaling & Output
    // ========================================================================
    diffuse_rt  = clamp_firefly_rgb(diffuse_rt, 48.0) * pre_exposure;
    specular_rt = clamp_firefly_rgb(specular_rt, 64.0) * pre_exposure;

    outRawDiffuseRT[px]  = float4(sanitize_rgb(diffuse_rt), saturate(rtao));
    outRawSpecularRT[px] = float4(sanitize_rgb(specular_rt), refl_mask);
    outSpecHitDist[px]   = isfinite(spec_hit_t) ? max(spec_hit_t, 0.0) : 0.0;
}
