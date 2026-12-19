#pragma once

#if defined(__APPLE__) && defined(GSR_HAS_METAL) && GSR_HAS_METAL

#include <array>
#include <cstddef>
#include <string_view>

namespace gsr::rhi::metal_detail {

// Embedded Metal Shading Language (MSL 2.4+ / metal::raytracing) source for
// Apple Silicon M1+ inline ray tracing, SVGF denoising, Linear HDR composite,
// and all 10 r_rt_debug guide-buffer views.
//
// Each raw string literal chunk is strictly < 4000 bytes (enforced via
// static_assert) so Clang -Wall -Wextra -Wpedantic (-Woverlength-strings)
// stays 100% clean, while joining at compile time into kMetalRtMslSource.
namespace rt_msl_detail {

inline constexpr std::string_view kChunk00Header = R"MSL(
#include <metal_stdlib>
#include <metal_raytracing>
using namespace metal;
using namespace metal::raytracing;

constant uint kRtMatFlagAlphaTested = 1u << 0u;
constant uint kRtMatFlagTranslucent = 1u << 1u;
constant uint kRtMatFlagAdditive    = 1u << 2u;
constant uint kRtMatFlagWater       = 1u << 3u;
constant uint kRtMatFlagGlass       = 1u << 4u;
constant uint kRtMatFlagChrome      = 1u << 5u;
constant uint kRtMatFlagMetal       = 1u << 6u;
constant uint kRtMatFlagEmissive    = 1u << 7u;
constant uint kRtMatFlagSky         = 1u << 8u;
constant uint kRtMatFlagAnimated    = 1u << 9u;
constant uint kRtMatFlagScrolling   = 1u << 10u;
constant uint kRtMatFlagDecal       = 1u << 11u;
constant uint kRtMatFlagViewmodel   = 1u << 12u;

constant uint kRtLightPoint          = 0u;
constant uint kRtLightSpot           = 1u;
constant uint kRtLightDirectionalSun = 2u;
constant uint kRtLightAreaEmissive   = 3u;
constant uint kRtLightDynamicPoint   = 4u;
constant uint kRtLightFlashlightSpot = 5u;
constant uint kRtMaxLights           = 512u;

constant uint kRtFlagShadows      = 1u << 2u;
constant uint kRtFlagReflections  = 1u << 3u;
constant uint kRtFlagAo           = 1u << 4u;
constant uint kRtFlagGi           = 1u << 5u;
constant uint kRtFlagEmissive     = 1u << 6u;
constant uint kRtFlagResetHistory = 1u << 7u;
constant uint kRtFlagSvgfActive   = 1u << 8u;
)MSL";

inline constexpr std::string_view kChunk01Structs = R"MSL(
// Exact 64-byte match with gsr::rhi::RtMaterialData (rhi_types.hpp).
struct RtMaterialData {
    float         roughness;
    float         metallic;
    float         reactive_weight;
    float         transparency_weight;
    packed_float3 emissive_rgb;
    float         emissive_strength;
    packed_float3 f0_rgb;
    uint          surface_flags;
    uint          material_class;
    uint          pad0;
    uint          pad1;
    uint          pad2;
};
static_assert(sizeof(RtMaterialData) == 64, "RtMaterialData must be 64 bytes");

// Exact 64-byte match with gsr::rhi::RtLightData (rhi_types.hpp).
struct RtLightData {
    packed_float3 position_yup;
    float         radius;
    packed_float3 direction_yup;
    float         range;
    packed_float3 color_linear;
    float         intensity;
    float         cos_inner_cone;
    float         cos_outer_cone;
    uint          light_type;
    uint          lightstyle_index;
};
static_assert(sizeof(RtLightData) == 64, "RtLightData must be 64 bytes");

// Exact 44-byte match with gsr::rhi::WorldVertexData (rhi_types.hpp).
struct RtWorldVertex {
    packed_float3 pos;
    packed_float3 normal;
    packed_float2 uv;
    packed_float2 lm_uv;
    float         flags;
};
static_assert(sizeof(RtWorldVertex) == 44, "RtWorldVertex must be 44 bytes");

struct RtFrameUniforms {
    float4x4 inv_view_proj;
    float4x4 view_proj;
    float4x4 prev_view_proj;
    float4   camera_pos_near;
    float4   camera_fwd_far;
    float4   sky_ambient_pre_exp;
    float4   sun_dir_enabled;
    float4   sun_color_ao_radius;
    float4   lightstyles[3];
    uint4    dims_frame;      // render_w, render_h, display_w, display_h
    uint4    counts_flags;    // frame_index, light_count, material_count, rt_flags
    uint4    scene_counts;    // static_tris, dyn_submodel_tris, dyn_entity_tris, debug_view
    float4   tonemap_params;  // exposure, gamma_inv, brightness_lift, ao_strength
    float4   svgf_params;     // alpha_color, alpha_moments, phi_normal, phi_depth
};

struct RtPassPushConstants {
    uint  atrous_step_size;
    uint  debug_view;
    uint  pass_flags;
    uint  pad;
    float phi_color;
    float phi_normal;
    float phi_depth;
    float history_clamp_k;
};
)MSL";

inline constexpr std::string_view kChunk02MathAndRng = R"MSL(
static inline float3 rt_safe_normalize(float3 v) {
    float len_sq = dot(v, v);
    return (len_sq > 1e-10f) ? (v * rsqrt(len_sq)) : float3(0.0f, 1.0f, 0.0f);
}

static inline float rt_luminance(float3 c) {
    return dot(max(c, float3(0.0f)), float3(0.2126f, 0.7152f, 0.0722f));
}

static inline uint pcg_hash(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

static inline uint rng_init(uint2 pixel, uint frame_idx, uint salt) {
    uint seed = pixel.x * 1973u + pixel.y * 9277u + frame_idx * 26699u + salt * 9187u;
    return pcg_hash(seed);
}

static inline float rng_next_f32(thread uint& state) {
    state = pcg_hash(state);
    return float(state & 0x00FFFFFFu) * (1.0f / 16777216.0f);
}

static inline void build_onb(float3 n, thread float3& t, thread float3& b) {
    float3 up = (abs(n.y) < 0.999f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    t = rt_safe_normalize(cross(up, n));
    b = cross(n, t);
}

static inline float3 sample_cosine_hemisphere(float3 n, float u1, float u2) {
    float r = sqrt(clamp(u1, 0.0f, 0.999999f));
    float phi = 6.28318530718f * u2;
    float x = r * cos(phi);
    float y = r * sin(phi);
    float z = sqrt(max(0.0f, 1.0f - u1));
    float3 t, b;
    build_onb(n, t, b);
    return rt_safe_normalize(t * x + b * y + n * z);
}

static inline float3 sample_ggx_half_vector(float3 n, float roughness, float u1, float u2) {
    float a = max(roughness * roughness, 0.002f);
    float a2 = a * a;
    float phi = 6.28318530718f * u1;
    float cos_theta = sqrt((1.0f - u2) / max(1.0f + (a2 - 1.0f) * u2, 1e-5f));
    float sin_theta = sqrt(max(0.0f, 1.0f - cos_theta * cos_theta));
    float3 t, b;
    build_onb(n, t, b);
    return rt_safe_normalize(t * (cos(phi) * sin_theta) + b * (sin(phi) * sin_theta) + n * cos_theta);
}
)MSL";

inline constexpr std::string_view kChunk03BrdfAndSky = R"MSL(
static inline float3 fresnel_schlick(float cos_theta, float3 f0) {
    float m = clamp(1.0f - cos_theta, 0.0f, 1.0f);
    float m2 = m * m;
    return f0 + (float3(1.0f) - f0) * (m2 * m2 * m);
}

static inline void eval_ggx_direct_split(
    float3 n,
    float3 v,
    float3 l,
    float3 diff_albedo,
    float3 f0,
    float roughness,
    thread float3& out_diff,
    thread float3& out_spec
) {
    float ndl = max(dot(n, l), 0.0f);
    float ndv = max(dot(n, v), 1e-4f);
    if (ndl <= 0.0f) {
        out_diff = float3(0.0f);
        out_spec = float3(0.0f);
        return;
    }
    float3 h = rt_safe_normalize(v + l);
    float ndh = max(dot(n, h), 0.0f);
    float vdh = max(dot(v, h), 0.0f);
    float a = max(roughness * roughness, 0.004f);
    float a2 = a * a;
    float denom = ndh * ndh * (a2 - 1.0f) + 1.0f;
    float d = a2 / max(3.14159265f * denom * denom, 1e-5f);
    float k = roughness + 1.0f;
    k = (k * k) * 0.125f;
    float gv = ndv / (ndv * (1.0f - k) + k);
    float gl = ndl / (ndl * (1.0f - k) + k);
    float3 f = fresnel_schlick(vdh, f0);
    float3 spec = (d * gv * gl * f) / max(4.0f * ndv * ndl, 1e-4f);
    float3 kd = max(float3(1.0f) - f, float3(0.0f));
    out_diff = (kd * diff_albedo * 0.318309886f) * ndl;
    out_spec = spec * ndl;
}

static inline float eval_lightstyle(constant RtFrameUniforms& u, uint style_idx) {
    if (style_idx >= 12u) return 1.0f;
    float4 v = u.lightstyles[style_idx >> 2u];
    uint c = style_idx & 3u;
    return (c == 0u) ? v.x : ((c == 1u) ? v.y : ((c == 2u) ? v.z : v.w));
}

static inline float3 eval_sky_radiance(constant RtFrameUniforms& u, float3 dir) {
    float3 d = rt_safe_normalize(dir);
    float h = clamp(d.y * 0.5f + 0.5f, 0.0f, 1.0f);
    float3 horizon = max(u.sky_ambient_pre_exp.xyz * 2.2f, float3(0.24f, 0.22f, 0.20f));
    float3 zenith  = max(u.sky_ambient_pre_exp.xyz * 1.15f, float3(0.09f, 0.14f, 0.24f));
    float3 sky = mix(horizon, zenith, pow(h, 0.72f));
    if (u.sun_dir_enabled.w > 0.5f) {
        float3 sun_dir = rt_safe_normalize(u.sun_dir_enabled.xyz);
        float sun_dot = max(dot(d, sun_dir), 0.0f);
        sky += u.sun_color_ao_radius.xyz * pow(sun_dot, 96.0f) * 3.0f;
    }
    return sky;
}

static inline float3 approx_material_class_albedo(uint mat_class) {
    switch (mat_class) {
        case 1u:  return float3(0.42f, 0.44f, 0.47f);
        case 2u:  return float3(0.32f, 0.26f, 0.19f);
        case 3u:  return float3(0.35f, 0.38f, 0.40f);
        case 4u:  return float3(0.28f, 0.30f, 0.32f);
        case 5u:  return float3(0.55f, 0.55f, 0.53f);
        case 6u:  return float3(0.14f, 0.28f, 0.34f);
        case 7u:  return float3(0.40f, 0.28f, 0.17f);
        case 8u:  return float3(0.22f, 0.26f, 0.28f);
        case 9u:  return float3(0.50f, 0.58f, 0.62f);
        case 10u: return float3(0.48f, 0.34f, 0.28f);
        case 11u: return float3(0.76f, 0.79f, 0.82f);
        default:  return float3(0.42f, 0.41f, 0.39f);
    }
}
)MSL";

inline constexpr std::string_view kChunk04RayTraceShadow = R"MSL(
static inline bool trace_shadow_occluded(
    instance_acceleration_structure tlas,
    float3 origin,
    float3 dir,
    float t_min,
    float t_max
) {
    if (t_max <= t_min) return false;
    ray shadow_ray;
    shadow_ray.origin = origin;
    shadow_ray.direction = dir;
    shadow_ray.min_distance = t_min;
    shadow_ray.max_distance = t_max;

    intersector<triangle_data, instancing> inter;
    inter.assume_geometry_type(geometry_type::triangle);
    inter.force_opacity(forced_opacity::opaque);
    inter.accept_any_intersection(true);
    auto res = inter.intersect(shadow_ray, tlas, 0xFFu);
    return (res.type != intersection_type::none);
}

static inline float3 shade_secondary_hit(
    constant RtFrameUniforms& u,
    const device RtLightData* lights,
    const device RtMaterialData* materials,
    instance_acceleration_structure tlas,
    const device RtWorldVertex* world_verts,
    const device uint* static_indices,
    const device uint* static_tri_materials,
    const device uint* dyn_indices,
    const device uint* dyn_tri_materials,
    float3 hit_pos,
    float3 incoming_dir,
    uint instance_id,
    uint primitive_id,
    float2 bary,
    bool front_facing,
    bool do_shadows,
    bool do_emissive
) {
    float3 hit_n = -incoming_dir;
    uint mat_idx = 0u;
    bool has_mat = false;

    if (instance_id == 0u && primitive_id < u.scene_counts.x) {
        uint base = primitive_id * 3u;
        uint i0 = static_indices[base + 0u];
        uint i1 = static_indices[base + 1u];
        uint i2 = static_indices[base + 2u];
        float w = max(0.0f, 1.0f - bary.x - bary.y);
        hit_n = rt_safe_normalize(
            float3(world_verts[i0].normal) * w +
            float3(world_verts[i1].normal) * bary.x +
            float3(world_verts[i2].normal) * bary.y
        );
        mat_idx = static_tri_materials[primitive_id];
        has_mat = (mat_idx < u.counts_flags.z);
    } else if (instance_id == 1u && primitive_id < u.scene_counts.y) {
        uint base = primitive_id * 3u;
        uint i0 = dyn_indices[base + 0u];
        uint i1 = dyn_indices[base + 1u];
        uint i2 = dyn_indices[base + 2u];
        float w = max(0.0f, 1.0f - bary.x - bary.y);
        hit_n = rt_safe_normalize(
            float3(world_verts[i0].normal) * w +
            float3(world_verts[i1].normal) * bary.x +
            float3(world_verts[i2].normal) * bary.y
        );
        mat_idx = dyn_tri_materials[primitive_id];
        has_mat = (mat_idx < u.counts_flags.z);
    }
    if (!front_facing) hit_n = -hit_n;
)MSL";

inline constexpr std::string_view kChunk04bSecondaryShade = R"MSL(
    float3 albedo = float3(0.40f, 0.39f, 0.37f);
    if (has_mat) {
        RtMaterialData m = materials[mat_idx];
        if ((m.surface_flags & kRtMatFlagSky) != 0u) {
            return eval_sky_radiance(u, incoming_dir);
        }
        if (do_emissive && (m.surface_flags & kRtMatFlagEmissive) != 0u && m.emissive_strength > 0.0f) {
            return float3(m.emissive_rgb) * m.emissive_strength;
        }
        albedo = approx_material_class_albedo(m.material_class);
    }

    float3 radiance = u.sky_ambient_pre_exp.xyz * albedo;
    float3 bias_origin = hit_pos + hit_n * 0.15f;
    if (u.sun_dir_enabled.w > 0.5f) {
        float3 sun_dir = rt_safe_normalize(u.sun_dir_enabled.xyz);
        float ndl = max(dot(hit_n, sun_dir), 0.0f);
        if (ndl > 0.0f) {
            bool occ = do_shadows && trace_shadow_occluded(tlas, bias_origin, sun_dir, 0.1f, 8192.0f);
            if (!occ) {
                radiance += (albedo * 0.318309886f) * u.sun_color_ao_radius.xyz * ndl;
            }
        }
    }

    uint light_count = min(u.counts_flags.y, 16u);
    for (uint i = 0u; i < light_count; ++i) {
        RtLightData lt = lights[i];
        if (lt.light_type == kRtLightDirectionalSun) continue;
        if (lt.light_type == kRtLightAreaEmissive && !do_emissive) continue;
        float3 to_l = float3(lt.position_yup) - hit_pos;
        float dist = length(to_l);
        if (dist <= 1e-3f || dist >= lt.range) continue;
        float3 l_dir = to_l / dist;
        float ndl = max(dot(hit_n, l_dir), 0.0f);
        if (ndl <= 0.0f) continue;
        float atten = 1.0f - (dist / max(lt.range, 1.0f));
        atten = (atten * atten) / (1.0f + dist * dist * 0.00025f);
        if (lt.light_type == kRtLightSpot || lt.light_type == kRtLightFlashlightSpot) {
            float cos_a = dot(-l_dir, rt_safe_normalize(float3(lt.direction_yup)));
            atten *= smoothstep(lt.cos_outer_cone, max(lt.cos_inner_cone, lt.cos_outer_cone + 1e-3f), cos_a);
        }
        float ls = eval_lightstyle(u, lt.lightstyle_index);
        if (atten * lt.intensity * ls <= 0.002f) continue;
        radiance += (albedo * 0.318309886f) * float3(lt.color_linear) * (lt.intensity * atten * ls * ndl);
    }
    return radiance;
}
)MSL";

inline constexpr std::string_view kChunk05LightingKernelSig = R"MSL(
kernel void rt_lighting_kernel(
    constant RtFrameUniforms&               u                    [[buffer(0)]],
    const device RtLightData*               lights               [[buffer(1)]],
    const device RtMaterialData*            materials            [[buffer(2)]],
    instance_acceleration_structure         tlas                 [[buffer(3)]],
    const device RtWorldVertex*             world_verts          [[buffer(4)]],
    const device uint*                      static_indices       [[buffer(5)]],
    const device uint*                      static_tri_materials [[buffer(6)]],
    const device uint*                      dyn_indices          [[buffer(7)]],
    const device uint*                      dyn_tri_materials    [[buffer(8)]],
    depth2d<float, access::read>            tex_depth_hw         [[texture(0)]],
    texture2d<float, access::read>          tex_linear_depth     [[texture(1)]],
    texture2d<float, access::read>          tex_normal_rough     [[texture(2)]],
    texture2d<float, access::read>          tex_diffuse_albedo   [[texture(3)]],
    texture2d<float, access::read>          tex_specular_albedo  [[texture(4)]],
    texture2d<float, access::read>          tex_raster_scene     [[texture(5)]],
    texture2d<float, access::write>         out_raw_diffuse      [[texture(6)]],
    texture2d<float, access::write>         out_raw_specular     [[texture(7)]],
    texture2d<float, access::write>         out_spec_hit_dist    [[texture(8)]],
    uint2                                   tid                  [[thread_position_in_grid]]
) {
    uint rw = u.dims_frame.x;
    uint rh = u.dims_frame.y;
    if (tid.x >= rw || tid.y >= rh) return;

    float depth_hw = tex_depth_hw.read(tid);
    float lin_depth = tex_linear_depth.read(tid).x;
    float far_plane = max(u.camera_fwd_far.w, 64.0f);
    float pre_exp = max(u.sky_ambient_pre_exp.w, 1e-4f);

    float2 uv = (float2(tid) + 0.5f) / float2(float(rw), float(rh));
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);

    if (depth_hw >= 0.99999f || lin_depth >= far_plane * 0.99f) {
        float4 far_w = u.inv_view_proj * float4(ndc, 1.0f, 1.0f);
        float3 view_dir = rt_safe_normalize((far_w.xyz / max(far_w.w, 1e-5f)) - u.camera_pos_near.xyz);
        float3 raster_sky = tex_raster_scene.read(tid).rgb;
        float3 sky_col = (dot(raster_sky, raster_sky) > 1e-6f) ? raster_sky : eval_sky_radiance(u, view_dir);
        out_raw_diffuse.write(float4(sky_col * pre_exp, 1.0f), tid);
        out_raw_specular.write(float4(0.0f, 0.0f, 0.0f, 0.0f), tid);
        out_spec_hit_dist.write(float4(0.0f, 0.0f, 0.0f, 0.0f), tid);
        return;
    }
)MSL";

inline constexpr std::string_view kChunk05bLightingKernelAo = R"MSL(
    float4 world_h = u.inv_view_proj * float4(ndc, depth_hw, 1.0f);
    float3 world_pos = world_h.xyz / max(world_h.w, 1e-5f);

    float4 nr = tex_normal_rough.read(tid);
    float3 n = rt_safe_normalize(nr.xyz);
    float roughness = clamp(nr.w, 0.04f, 1.0f);
    float4 diff_sample = tex_diffuse_albedo.read(tid);
    float3 diff_albedo = max(diff_sample.rgb, float3(0.0f));
    float3 f0 = clamp(tex_specular_albedo.read(tid).rgb, float3(0.02f), float3(1.0f));
    float3 v = rt_safe_normalize(u.camera_pos_near.xyz - world_pos);
    float3 ray_origin = world_pos + n * max(0.08f, lin_depth * 0.0005f);

    uint rt_flags = u.counts_flags.w;
    uint rt_mode = rt_flags & 3u;
    bool do_shadows  = (rt_flags & kRtFlagShadows) != 0u;
    bool do_refl     = (rt_flags & kRtFlagReflections) != 0u;
    bool do_ao       = (rt_flags & kRtFlagAo) != 0u;
    bool do_gi       = (rt_flags & kRtFlagGi) != 0u;
    bool do_emissive = (rt_flags & kRtFlagEmissive) != 0u;

    uint rng = rng_init(tid, u.counts_flags.x, 1u);

    // Hardware RTAO (2 cosine-weighted short-range rays).
    float ao_vis = 1.0f;
    if (do_ao) {
        float ao_radius = max(u.sun_color_ao_radius.w, 16.0f);
        float ao_sum = 0.0f;
        intersector<triangle_data, instancing> ao_inter;
        ao_inter.assume_geometry_type(geometry_type::triangle);
        ao_inter.force_opacity(forced_opacity::opaque);
        ao_inter.accept_any_intersection(false);
        for (int s = 0; s < 2; ++s) {
            float u1 = rng_next_f32(rng);
            float u2 = rng_next_f32(rng);
            ray ao_ray;
            ao_ray.origin = ray_origin;
            ao_ray.direction = sample_cosine_hemisphere(n, u1, u2);
            ao_ray.min_distance = 0.05f;
            ao_ray.max_distance = ao_radius;
            auto res = ao_inter.intersect(ao_ray, tlas, 0xFFu);
            ao_sum += (res.type != intersection_type::none) ? clamp(res.distance / ao_radius, 0.0f, 1.0f) : 1.0f;
        }
        ao_vis = ao_sum * 0.5f;
    }

    float3 diffuse_rad = float3(0.0f);
    float3 specular_rad = float3(0.0f);
    float spec_hit_dist = 0.0f;
    uint light_count = min(u.counts_flags.y, kRtMaxLights);
)MSL";

inline constexpr std::string_view kChunk06LightingKernelHybrid = R"MSL(
    if (rt_mode == 1u) {
        // MODE 1 (Hybrid): Preserve baked BSP lightmaps untouched by static
        // shadow rays (never double-darken static lightmaps).
        float3 baked_base = max(tex_raster_scene.read(tid).rgb, float3(0.0f));
        float ao_mod = mix(1.0f, ao_vis, clamp(u.tonemap_params.w, 0.0f, 1.0f));
        diffuse_rad = baked_base * ao_mod;

        for (uint i = 0u; i < light_count; ++i) {
            RtLightData lt = lights[i];
            if (lt.light_type != kRtLightDynamicPoint && lt.light_type != kRtLightFlashlightSpot) {
                continue;
            }
            float3 to_l = float3(lt.position_yup) - world_pos;
            float dist = length(to_l);
            if (dist <= 1e-3f || dist >= lt.range) continue;
            float3 l_dir = to_l / dist;
            float ndl = max(dot(n, l_dir), 0.0f);
            if (ndl <= 0.0f) continue;

            float atten = 1.0f - (dist / max(lt.range, 1.0f));
            atten = (atten * atten) / (1.0f + dist * dist * 0.00018f);
            if (lt.light_type == kRtLightFlashlightSpot) {
                float cos_a = dot(-l_dir, rt_safe_normalize(float3(lt.direction_yup)));
                atten *= smoothstep(lt.cos_outer_cone, max(lt.cos_inner_cone, lt.cos_outer_cone + 1e-3f), cos_a);
            }
            float weight = atten * lt.intensity;
            if (weight <= 0.001f) continue;

            bool occ = false;
            if (do_shadows) {
                float3 t_ax, b_ax;
                build_onb(l_dir, t_ax, b_ax);
                float jitter_r = min(lt.radius, dist * 0.2f);
                float ang = 6.28318530718f * rng_next_f32(rng);
                float rad = sqrt(rng_next_f32(rng)) * jitter_r;
                float3 target = float3(lt.position_yup) + (t_ax * cos(ang) + b_ax * sin(ang)) * rad;
                float3 s_vec = target - ray_origin;
                float s_dist = length(s_vec);
                occ = trace_shadow_occluded(tlas, ray_origin, s_vec / max(s_dist, 1e-4f), 0.05f, max(s_dist - 0.5f, 0.05f));
            }
            if (!occ) {
                float3 rad_c = float3(lt.color_linear) * weight;
                float3 bd, bs;
                eval_ggx_direct_split(n, v, l_dir, diff_albedo, f0, roughness, bd, bs);
                diffuse_rad  += bd * rad_c;
                specular_rad += bs * rad_c;
            }
        }
    } else if (rt_mode == 2u) {
)MSL";

inline constexpr std::string_view kChunk07LightingKernelFull = R"MSL(
        // MODE 2 (Full RT Relighting): Sun + Point + Spot + Area Emissive + Dynamic + Flashlight.
        if (do_emissive && diff_sample.w > 0.5f) {
            diffuse_rad += diff_albedo * (diff_sample.w * 2.0f);
        }

        bool saw_sun_light = false;
        for (uint i = 0u; i < light_count; ++i) {
            RtLightData lt = lights[i];
            if (lt.light_type == kRtLightAreaEmissive && !do_emissive) continue;

            float ls = eval_lightstyle(u, lt.lightstyle_index);
            if (ls <= 0.001f) continue;

            float3 l_dir;
            float max_t;
            float atten = 1.0f;

            if (lt.light_type == kRtLightDirectionalSun) {
                saw_sun_light = true;
                l_dir = rt_safe_normalize(-float3(lt.direction_yup));
                max_t = 12288.0f;
            } else {
                float3 to_l = float3(lt.position_yup) - world_pos;
                float dist = length(to_l);
                if (dist <= 1e-3f || dist >= lt.range) continue;
                l_dir = to_l / dist;
                max_t = max(dist - 0.5f, 0.05f);
                atten = 1.0f - (dist / max(lt.range, 1.0f));
                atten = (atten * atten) / (1.0f + dist * dist * 0.00022f);
                if (lt.light_type == kRtLightSpot || lt.light_type == kRtLightFlashlightSpot) {
                    float cos_a = dot(-l_dir, rt_safe_normalize(float3(lt.direction_yup)));
                    atten *= smoothstep(lt.cos_outer_cone, max(lt.cos_inner_cone, lt.cos_outer_cone + 1e-3f), cos_a);
                }
            }

            float ndl = max(dot(n, l_dir), 0.0f);
            float weight = atten * lt.intensity * ls;
            if (ndl <= 0.0f || weight <= 0.0015f) continue;

            bool occ = false;
            if (do_shadows) {
                float3 s_dir = l_dir;
                float s_max = max_t;
                if (lt.radius > 0.25f) {
                    float3 t_ax, b_ax;
                    build_onb(l_dir, t_ax, b_ax);
                    float ang = 6.28318530718f * rng_next_f32(rng);
                    float r_j = sqrt(rng_next_f32(rng)) * (lt.light_type == kRtLightDirectionalSun ? 0.012f : min(lt.radius, max_t * 0.18f));
                    if (lt.light_type == kRtLightDirectionalSun) {
                        s_dir = rt_safe_normalize(l_dir + (t_ax * cos(ang) + b_ax * sin(ang)) * r_j);
                    } else {
                        float3 target = float3(lt.position_yup) + (t_ax * cos(ang) + b_ax * sin(ang)) * r_j;
                        float3 sv = target - ray_origin;
                        float sl = length(sv);
                        s_dir = sv / max(sl, 1e-4f);
                        s_max = max(sl - 0.5f, 0.05f);
                    }
                }
                occ = trace_shadow_occluded(tlas, ray_origin, s_dir, 0.05f, s_max);
            }

            if (!occ) {
                float3 rad_c = float3(lt.color_linear) * weight;
                float3 bd, bs;
                eval_ggx_direct_split(n, v, l_dir, diff_albedo, f0, roughness, bd, bs);
                diffuse_rad  += bd * rad_c;
                specular_rad += bs * rad_c;
            }
        }

        if (!saw_sun_light && u.sun_dir_enabled.w > 0.5f) {
            float3 sun_dir = rt_safe_normalize(u.sun_dir_enabled.xyz);
            if (dot(n, sun_dir) > 0.0f) {
                bool occ = do_shadows && trace_shadow_occluded(tlas, ray_origin, sun_dir, 0.05f, 12288.0f);
                if (!occ) {
                    float3 bd, bs;
                    eval_ggx_direct_split(n, v, sun_dir, diff_albedo, f0, roughness, bd, bs);
                    diffuse_rad  += bd * u.sun_color_ao_radius.xyz;
                    specular_rad += bs * u.sun_color_ao_radius.xyz;
                }
            }
        }
)MSL";

inline constexpr std::string_view kChunk08LightingKernelGiAndRefl = R"MSL(
        // 1-Bounce RT Diffuse GI.
        if (do_gi) {
            float3 gi_dir = sample_cosine_hemisphere(n, rng_next_f32(rng), rng_next_f32(rng));
            ray gi_ray;
            gi_ray.origin = ray_origin;
            gi_ray.direction = gi_dir;
            gi_ray.min_distance = 0.08f;
            gi_ray.max_distance = 4096.0f;

            intersector<triangle_data, instancing> gi_inter;
            gi_inter.assume_geometry_type(geometry_type::triangle);
            gi_inter.force_opacity(forced_opacity::opaque);
            gi_inter.accept_any_intersection(false);
            auto hit = gi_inter.intersect(gi_ray, tlas, 0xFFu);

            if (hit.type != intersection_type::none) {
                float3 hp = ray_origin + gi_dir * hit.distance;
                float3 bounce = shade_secondary_hit(
                    u, lights, materials, tlas, world_verts,
                    static_indices, static_tri_materials, dyn_indices, dyn_tri_materials,
                    hp, gi_dir, hit.instance_id, hit.primitive_id,
                    hit.triangle_barycentric_coord, hit.triangle_front_facing,
                    do_shadows, do_emissive
                );
                diffuse_rad += bounce * diff_albedo;
            } else {
                diffuse_rad += eval_sky_radiance(u, gi_dir) * diff_albedo * ao_vis;
            }
        } else {
            diffuse_rad += u.sky_ambient_pre_exp.xyz * diff_albedo * ao_vis;
        }
    }

    // Hardware RT Reflections + SpecularHitDistance (Mode 1 & Mode 2).
    float max_f0 = max(f0.x, max(f0.y, f0.z));
    bool reflective_surface = (roughness < 0.72f) || (max_f0 > 0.08f);
    if (do_refl && reflective_surface) {
        float3 h = (roughness < 0.06f) ? n : sample_ggx_half_vector(n, roughness, rng_next_f32(rng), rng_next_f32(rng));
        float3 r_dir = reflect(-v, h);
        if (dot(r_dir, n) <= 0.01f) {
            r_dir = reflect(-v, n);
        }
        r_dir = rt_safe_normalize(r_dir);

        ray refl_ray;
        refl_ray.origin = ray_origin;
        refl_ray.direction = r_dir;
        refl_ray.min_distance = 0.08f;
        refl_ray.max_distance = 8192.0f;

        intersector<triangle_data, instancing> refl_inter;
        refl_inter.assume_geometry_type(geometry_type::triangle);
        refl_inter.force_opacity(forced_opacity::opaque);
        refl_inter.accept_any_intersection(false);
        auto rhit = refl_inter.intersect(refl_ray, tlas, 0xFFu);

        float3 env_col = float3(0.0f);
        if (rhit.type != intersection_type::none) {
            spec_hit_dist = rhit.distance;
            float3 hp = ray_origin + r_dir * rhit.distance;
            env_col = shade_secondary_hit(
                u, lights, materials, tlas, world_verts,
                static_indices, static_tri_materials, dyn_indices, dyn_tri_materials,
                hp, r_dir, rhit.instance_id, rhit.primitive_id,
                rhit.triangle_barycentric_coord, rhit.triangle_front_facing,
                do_shadows, do_emissive
            );
        } else {
            spec_hit_dist = 0.0f;
            env_col = eval_sky_radiance(u, r_dir);
        }

        float ndv = max(dot(n, v), 0.0f);
        float3 f_term = fresnel_schlick(ndv, f0);
        float rough_atten = clamp(1.0f - roughness * 0.75f, 0.12f, 1.0f);
        specular_rad += env_col * f_term * rough_atten;
    }

    out_raw_diffuse.write(float4(diffuse_rad * pre_exp, ao_vis), tid);
    out_raw_specular.write(float4(specular_rad * pre_exp, roughness), tid);
    out_spec_hit_dist.write(float4(spec_hit_dist, 0.0f, 0.0f, 0.0f), tid);
}
)MSL";

inline constexpr std::string_view kChunk09SvgfTemporalPart1 = R"MSL(
kernel void rt_svgf_temporal_kernel(
    constant RtFrameUniforms&       u                  [[buffer(0)]],
    constant RtPassPushConstants&   pc                 [[buffer(1)]],
    texture2d<float, access::read>  tex_raw_diff       [[texture(0)]],
    texture2d<float, access::read>  tex_raw_spec       [[texture(1)]],
    texture2d<float, access::read>  tex_mvec           [[texture(2)]],
    texture2d<float, access::read>  tex_lin_depth      [[texture(3)]],
    texture2d<float, access::read>  tex_norm_rough     [[texture(4)]],
    texture2d<float, access::read>  tex_reactive       [[texture(5)]],
    texture2d<float, access::read>  tex_prev_diff      [[texture(6)]],
    texture2d<float, access::read>  tex_prev_spec      [[texture(7)]],
    texture2d<float, access::read>  tex_prev_moments   [[texture(8)]],
    texture2d<float, access::read>  tex_prev_lin_depth [[texture(9)]],
    texture2d<float, access::read>  tex_prev_norm_rgh  [[texture(10)]],
    texture2d<float, access::write> out_diff           [[texture(11)]],
    texture2d<float, access::write> out_spec           [[texture(12)]],
    texture2d<float, access::write> out_moments        [[texture(13)]],
    uint2                           tid                [[thread_position_in_grid]]
) {
    uint rw = u.dims_frame.x;
    uint rh = u.dims_frame.y;
    if (tid.x >= rw || tid.y >= rh) return;

    float3 cur_diff = max(tex_raw_diff.read(tid).rgb, float3(0.0f));
    float3 cur_spec = max(tex_raw_spec.read(tid).rgb, float3(0.0f));
    float cur_z = tex_lin_depth.read(tid).x;
    float3 cur_n = rt_safe_normalize(tex_norm_rough.read(tid).xyz);
    float reactive = clamp(tex_reactive.read(tid).x, 0.0f, 1.0f);
    float2 mvec_px = tex_mvec.read(tid).xy;

    float3 diff_mean = float3(0.0f);
    float3 diff_m2 = float3(0.0f);
    float3 spec_mean = float3(0.0f);
    float3 spec_m2 = float3(0.0f);
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            uint2 p = uint2(
                uint(clamp(int(tid.x) + dx, 0, int(rw) - 1)),
                uint(clamp(int(tid.y) + dy, 0, int(rh) - 1))
            );
            float3 dc = max(tex_raw_diff.read(p).rgb, float3(0.0f));
            float3 sc = max(tex_raw_spec.read(p).rgb, float3(0.0f));
            diff_mean += dc;
            diff_m2 += dc * dc;
            spec_mean += sc;
            spec_m2 += sc * sc;
        }
    }
    diff_mean *= (1.0f / 9.0f);
    spec_mean *= (1.0f / 9.0f);
    float3 diff_std = sqrt(max(diff_m2 * (1.0f / 9.0f) - diff_mean * diff_mean, float3(0.0f)));
    float3 spec_std = sqrt(max(spec_m2 * (1.0f / 9.0f) - spec_mean * spec_mean, float3(0.0f)));

    bool reset = ((u.counts_flags.w & kRtFlagResetHistory) != 0u) || (reactive >= 0.96f);
    float2 prev_coord = (float2(tid) + 0.5f) + mvec_px - 0.5f;
    int2 base_i = int2(floor(prev_coord));
    float2 frac_p = fract(prev_coord);
)MSL";

inline constexpr std::string_view kChunk10SvgfTemporalPart2 = R"MSL(
    float3 hist_diff = float3(0.0f);
    float3 hist_spec = float3(0.0f);
    float4 hist_mom = float4(0.0f);
    float w_sum = 0.0f;

    if (!reset && prev_coord.x >= -0.5f && prev_coord.y >= -0.5f &&
        prev_coord.x < float(rw) && prev_coord.y < float(rh)) {
        float bw[4] = {
            (1.0f - frac_p.x) * (1.0f - frac_p.y),
            frac_p.x * (1.0f - frac_p.y),
            (1.0f - frac_p.x) * frac_p.y,
            frac_p.x * frac_p.y
        };
        int2 offs[4] = { int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1) };
        for (int k = 0; k < 4; ++k) {
            int2 tp = base_i + offs[k];
            if (tp.x < 0 || tp.y < 0 || tp.x >= int(rw) || tp.y >= int(rh)) continue;
            uint2 utp = uint2(tp);
            float pz = tex_prev_lin_depth.read(utp).x;
            float3 pn = rt_safe_normalize(tex_prev_norm_rgh.read(utp).xyz);
            float z_rel = abs(pz - cur_z) / max(cur_z, 1.0f);
            float n_dot = dot(pn, cur_n);
            if (z_rel < 0.08f && n_dot > 0.85f) {
                float w = bw[k];
                hist_diff += tex_prev_diff.read(utp).rgb * w;
                hist_spec += tex_prev_spec.read(utp).rgb * w;
                hist_mom  += tex_prev_moments.read(utp) * w;
                w_sum += w;
            }
        }
    }

    float l_diff = rt_luminance(cur_diff);
    float l_spec = rt_luminance(cur_spec);
    float clamp_k = max(pc.history_clamp_k, 0.75f);

    float3 out_d = cur_diff;
    float3 out_s = cur_spec;
    float m1 = l_diff;
    float m2 = l_diff * l_diff;
    float s1 = l_spec;
    float hist_len = 1.0f;

    if (w_sum > 1e-4f) {
        float inv_w = 1.0f / w_sum;
        hist_diff *= inv_w;
        hist_spec *= inv_w;
        hist_mom  *= inv_w;

        hist_diff = clamp(hist_diff, max(diff_mean - diff_std * clamp_k, float3(0.0f)), diff_mean + diff_std * clamp_k);
        hist_spec = clamp(hist_spec, max(spec_mean - spec_std * clamp_k, float3(0.0f)), spec_mean + spec_std * clamp_k);

        hist_len = min(hist_mom.w + 1.0f, 32.0f);
        float base_alpha_c = max(u.svgf_params.x, 1.0f / hist_len);
        float base_alpha_m = max(u.svgf_params.y, 1.0f / hist_len);
        float alpha_c = mix(base_alpha_c, 1.0f, reactive * 0.85f);
        float alpha_m = mix(base_alpha_m, 1.0f, reactive * 0.85f);

        out_d = mix(hist_diff, cur_diff, alpha_c);
        out_s = mix(hist_spec, cur_spec, clamp(alpha_c * 1.25f, 0.05f, 1.0f));
        m1 = mix(hist_mom.x, l_diff, alpha_m);
        m2 = mix(hist_mom.y, l_diff * l_diff, alpha_m);
        s1 = mix(hist_mom.z, l_spec, alpha_m);
    }

    float spatial_var = rt_luminance(diff_std * diff_std);
    float temp_var = max(0.0f, m2 - m1 * m1);
    float var_d = (hist_len < 4.0f) ? max(temp_var, spatial_var) : temp_var;
    float var_s = max(rt_luminance(spec_std * spec_std), (l_spec - s1) * (l_spec - s1));

    out_diff.write(float4(out_d, var_d), tid);
    out_spec.write(float4(out_s, var_s), tid);
    out_moments.write(float4(m1, m2, s1, hist_len), tid);
}
)MSL";

inline constexpr std::string_view kChunk11SvgfAtrous = R"MSL(
kernel void rt_svgf_atrous_kernel(
    constant RtFrameUniforms&       u              [[buffer(0)]],
    constant RtPassPushConstants&   pc             [[buffer(1)]],
    texture2d<float, access::read>  tex_in_diff    [[texture(0)]],
    texture2d<float, access::read>  tex_in_spec    [[texture(1)]],
    texture2d<float, access::read>  tex_lin_depth  [[texture(2)]],
    texture2d<float, access::read>  tex_norm_rough [[texture(3)]],
    texture2d<float, access::write> out_diff       [[texture(4)]],
    texture2d<float, access::write> out_spec       [[texture(5)]],
    uint2                           tid            [[thread_position_in_grid]]
) {
    uint rw = u.dims_frame.x;
    uint rh = u.dims_frame.y;
    if (tid.x >= rw || tid.y >= rh) return;

    float4 c_diff = tex_in_diff.read(tid);
    float4 c_spec = tex_in_spec.read(tid);
    float c_z = tex_lin_depth.read(tid).x;
    float4 c_nr = tex_norm_rough.read(tid);
    float3 c_n = rt_safe_normalize(c_nr.xyz);
    float c_rough = clamp(c_nr.w, 0.04f, 1.0f);

    if (c_z >= max(u.camera_fwd_far.w, 64.0f) * 0.99f) {
        out_diff.write(c_diff, tid);
        out_spec.write(c_spec, tid);
        return;
    }

    float var_blur = 0.0f;
    float g3[3] = { 0.25f, 0.5f, 0.25f };
    for (int ky = -1; ky <= 1; ++ky) {
        for (int kx = -1; kx <= 1; ++kx) {
            uint2 p = uint2(
                uint(clamp(int(tid.x) + kx, 0, int(rw) - 1)),
                uint(clamp(int(tid.y) + ky, 0, int(rh) - 1))
            );
            var_blur += max(tex_in_diff.read(p).w, 0.0f) * g3[kx + 1] * g3[ky + 1];
        }
    }

    float sigma_d = sqrt(max(var_blur, 1e-6f));
    float sigma_s = sqrt(max(c_spec.w, 1e-6f));
    float c_luma_d = rt_luminance(c_diff.rgb);
    float c_luma_s = rt_luminance(c_spec.rgb);

    uint2 px_r = uint2(min(tid.x + 1u, rw - 1u), tid.y);
    uint2 px_u = uint2(tid.x, min(tid.y + 1u, rh - 1u));
    float grad_z = max(abs(tex_lin_depth.read(px_r).x - c_z), abs(tex_lin_depth.read(px_u).x - c_z));
    grad_z = max(grad_z, c_z * 0.004f);

    int step = max(int(pc.atrous_step_size), 1);
    float k_w[5] = { 0.0625f, 0.25f, 0.375f, 0.25f, 0.0625f };

    float3 sum_d = c_diff.rgb;
    float  sum_vd = c_diff.w;
    float  sum_wd = 1.0f;

    float3 sum_s = c_spec.rgb;
    float  sum_vs = c_spec.w;
    float  sum_ws = 1.0f;

    float phi_n_spec = pc.phi_normal * mix(2.5f, 0.75f, c_rough);
    float phi_c_spec = pc.phi_color * mix(0.45f, 1.0f, c_rough);

    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            if (dx == 0 && dy == 0) continue;
            int2 qp = int2(tid) + int2(dx, dy) * step;
            if (qp.x < 0 || qp.y < 0 || qp.x >= int(rw) || qp.y >= int(rh)) continue;
            uint2 uqp = uint2(qp);

            float qz = tex_lin_depth.read(uqp).x;
            float3 qn = rt_safe_normalize(tex_norm_rough.read(uqp).xyz);
            float4 qd = tex_in_diff.read(uqp);
            float4 qs = tex_in_spec.read(uqp);

            float kw = k_w[dx + 2] * k_w[dy + 2];
            float wz = exp(-abs(c_z - qz) / max(pc.phi_depth * grad_z * float(step) + 1e-4f, 1e-4f));
            float ndot = max(0.0f, dot(c_n, qn));
            float wn_d = pow(ndot, pc.phi_normal);
            float wl_d = exp(-abs(c_luma_d - rt_luminance(qd.rgb)) / max(pc.phi_color * sigma_d + 1e-4f, 1e-4f));
            float wd = kw * wz * wn_d * wl_d;

            sum_d  += qd.rgb * wd;
            sum_vd += qd.w * wd * wd;
            sum_wd += wd;

            float wn_s = pow(ndot, phi_n_spec);
            float wl_s = exp(-abs(c_luma_s - rt_luminance(qs.rgb)) / max(phi_c_spec * sigma_s + 1e-4f, 1e-4f));
            float ws = kw * wz * wn_s * wl_s;

            sum_s  += qs.rgb * ws;
            sum_vs += qs.w * ws * ws;
            sum_ws += ws;
        }
    }

    out_diff.write(float4(sum_d / sum_wd, sum_vd / (sum_wd * sum_wd)), tid);
    out_spec.write(float4(sum_s / sum_ws, sum_vs / (sum_ws * sum_ws)), tid);
}
)MSL";

inline constexpr std::string_view kChunk12CompositePart1 = R"MSL(
static inline float3 aces_filmic_tonemap(float3 x) {
    float3 v = max(x, float3(0.0f));
    float3 num = v * (2.51f * v + 0.03f);
    float3 den = v * (2.43f * v + 0.59f) + 0.14f;
    return clamp(num / max(den, float3(1e-5f)), 0.0f, 1.0f);
}

static inline float3 linear_to_srgb(float3 c) {
    float3 lo = c * 12.92f;
    float3 hi = 1.055f * pow(max(c, float3(1e-6f)), float3(1.0f / 2.4f)) - 0.055f;
    return clamp(select(hi, lo, c <= float3(0.0031308f)), 0.0f, 1.0f);
}

static inline float3 finalize_ldr(constant RtFrameUniforms& u, float3 hdr_linear) {
    float3 exposed = max(hdr_linear, float3(0.0f)) * max(u.tonemap_params.x, 0.01f);
    float3 mapped = aces_filmic_tonemap(exposed);
    float3 srgb = linear_to_srgb(mapped);
    float gamma_exp = u.tonemap_params.y;
    float lift = u.tonemap_params.z;
    if (abs(gamma_exp - 1.0f) > 0.005f || lift > 0.001f) {
        srgb = clamp(pow(max(srgb + float3(lift * (1.0f - srgb)), float3(0.0f)), float3(gamma_exp)), 0.0f, 1.0f);
    }
    return srgb;
}

kernel void rt_composite_debug_kernel(
    constant RtFrameUniforms&       u                    [[buffer(0)]],
    constant RtPassPushConstants&   pc                   [[buffer(1)]],
    texture2d<float, access::read>  tex_lin_depth        [[texture(0)]],
    texture2d<float, access::read>  tex_mvec             [[texture(1)]],
    texture2d<float, access::read>  tex_norm_rough       [[texture(2)]],
    texture2d<float, access::read>  tex_diff_albedo      [[texture(3)]],
    texture2d<float, access::read>  tex_spec_albedo      [[texture(4)]],
    texture2d<float, access::read>  tex_spec_hit_dist    [[texture(5)]],
    texture2d<float, access::read>  tex_reactive         [[texture(6)]],
    texture2d<float, access::read>  tex_transparency     [[texture(7)]],
    texture2d<float, access::read>  tex_raw_diff         [[texture(8)]],
    texture2d<float, access::read>  tex_raw_spec         [[texture(9)]],
    texture2d<float, access::read>  tex_denoised_diff    [[texture(10)]],
    texture2d<float, access::read>  tex_denoised_spec    [[texture(11)]],
    texture2d<float, access::write> out_upscaled_hdr     [[texture(12)]],
    texture2d<float, access::write> out_hudless_color    [[texture(13)]],
    uint2                           tid                  [[thread_position_in_grid]]
) {
    uint dw = u.dims_frame.z;
    uint dh = u.dims_frame.w;
    if (tid.x >= dw || tid.y >= dh) return;

    uint rw = max(u.dims_frame.x, 1u);
    uint rh = max(u.dims_frame.y, 1u);
    float2 uv = (float2(tid) + 0.5f) / float2(float(dw), float(dh));
    uint2 rtid = uint2(
        min(uint(uv.x * float(rw)), rw - 1u),
        min(uint(uv.y * float(rh)), rh - 1u)
    );

    float inv_pre_exp = 1.0f / max(u.sky_ambient_pre_exp.w, 1e-4f);
    bool use_denoised = ((u.counts_flags.w & kRtFlagSvgfActive) != 0u) || ((pc.pass_flags & 1u) != 0u);
    float3 raw_hdr = (tex_raw_diff.read(rtid).rgb + tex_raw_spec.read(rtid).rgb) * inv_pre_exp;
    float3 den_hdr = (tex_denoised_diff.read(rtid).rgb + tex_denoised_spec.read(rtid).rgb) * inv_pre_exp;
    float3 composite_hdr = use_denoised ? den_hdr : raw_hdr;

    out_upscaled_hdr.write(float4(max(composite_hdr, float3(0.0f)), 1.0f), tid);
)MSL";

inline constexpr std::string_view kChunk13CompositeDebugViews = R"MSL(
    uint dbg = pc.debug_view;
    float3 ldr = float3(0.0f);

    if (dbg == 0u) {
        ldr = finalize_ldr(u, composite_hdr);
    } else if (dbg == 1u) {
        // 1: LinearDepth
        float z = tex_lin_depth.read(rtid).x;
        float far_p = max(u.camera_fwd_far.w, 64.0f);
        float d_norm = clamp(log2(1.0f + max(z, 0.0f)) / log2(1.0f + far_p), 0.0f, 1.0f);
        float contour = 0.88f + 0.12f * smoothstep(0.92f, 1.0f, abs(sin(z * 0.049087f)));
        ldr = mix(float3(0.06f, 0.82f, 0.92f), float3(0.10f, 0.08f, 0.24f), d_norm) * contour;
    } else if (dbg == 2u) {
        // 2: MotionVectors (render-pixel velocity)
        float2 mv = tex_mvec.read(rtid).xy;
        float2 scaled = mv * 0.08f;
        float mag = clamp(length(scaled), 0.0f, 1.0f);
        ldr = float3(
            clamp(scaled.x * 0.5f + 0.5f, 0.0f, 1.0f),
            clamp(scaled.y * 0.5f + 0.5f, 0.0f, 1.0f),
            mag
        );
    } else if (dbg == 3u) {
        // 3: WorldNormals (Y-up [0, 1])
        float3 n = rt_safe_normalize(tex_norm_rough.read(rtid).xyz);
        ldr = n * 0.5f + 0.5f;
    } else if (dbg == 4u) {
        // 4: Roughness
        float r = clamp(tex_norm_rough.read(rtid).w, 0.0f, 1.0f);
        ldr = mix(float3(0.10f, 0.72f, 0.96f), float3(0.96f, 0.92f, 0.86f), r);
    } else if (dbg == 5u) {
        // 5: DiffuseAlbedo
        ldr = linear_to_srgb(clamp(tex_diff_albedo.read(rtid).rgb, 0.0f, 1.0f));
    } else if (dbg == 6u) {
        // 6: SpecularAlbedo (F0)
        ldr = linear_to_srgb(clamp(tex_spec_albedo.read(rtid).rgb, 0.0f, 1.0f));
    } else if (dbg == 7u) {
        // 7: SpecularHitDist
        float hit_d = tex_spec_hit_dist.read(rtid).x;
        if (hit_d <= 1e-4f) {
            ldr = float3(0.02f, 0.02f, 0.04f);
        } else {
            float t = clamp(hit_d / 512.0f, 0.0f, 1.0f);
            ldr = mix(float3(1.0f, 0.78f, 0.18f), float3(0.08f, 0.65f, 0.95f), t);
        }
    } else if (dbg == 8u) {
        // 8: ReactiveMask (+ TransparencyMask blue channel hint)
        float react = clamp(tex_reactive.read(rtid).x, 0.0f, 1.0f);
        float trans = clamp(tex_transparency.read(rtid).x, 0.0f, 1.0f);
        ldr = float3(react, react * (1.0f - 0.65f * react), max(trans, react * 0.6f));
    } else if (dbg == 9u) {
        // 9: RawNoisyRT
        ldr = finalize_ldr(u, raw_hdr);
    } else {
        // 10: DenoisedRT
        ldr = finalize_ldr(u, den_hdr);
    }

    out_hudless_color.write(float4(clamp(ldr, 0.0f, 1.0f), 1.0f), tid);
}
)MSL";

inline constexpr std::array<std::string_view, 16> kAllChunks = {{
    kChunk00Header,
    kChunk01Structs,
    kChunk02MathAndRng,
    kChunk03BrdfAndSky,
    kChunk04RayTraceShadow,
    kChunk04bSecondaryShade,
    kChunk05LightingKernelSig,
    kChunk05bLightingKernelAo,
    kChunk06LightingKernelHybrid,
    kChunk07LightingKernelFull,
    kChunk08LightingKernelGiAndRefl,
    kChunk09SvgfTemporalPart1,
    kChunk10SvgfTemporalPart2,
    kChunk11SvgfAtrous,
    kChunk12CompositePart1,
    kChunk13CompositeDebugViews
}};

template <std::size_t N>
consteval bool all_chunks_pedantic_safe(const std::array<std::string_view, N>& chunks) noexcept {
    for (std::string_view s : chunks) {
        if (s.size() >= 4095u) return false;
    }
    return true;
}
static_assert(all_chunks_pedantic_safe(kAllChunks), "Every MSL literal chunk must stay < 4095 bytes for -Wpedantic");

template <std::size_t N>
consteval std::size_t total_chunk_bytes(const std::array<std::string_view, N>& chunks) noexcept {
    std::size_t total = 0u;
    for (std::string_view s : chunks) {
        total += s.size();
    }
    return total;
}

template <std::size_t TotalLen, std::size_t N>
consteval std::array<char, TotalLen + 1u> join_msl_chunks(
    const std::array<std::string_view, N>& chunks
) noexcept {
    std::array<char, TotalLen + 1u> buf{};
    std::size_t pos = 0u;
    for (std::string_view s : chunks) {
        for (char c : s) {
            buf[pos++] = c;
        }
    }
    buf[pos] = '\0';
    return buf;
}

inline constexpr std::size_t kMetalRtMslLength = total_chunk_bytes(kAllChunks);
inline constexpr auto kMetalRtMslBuffer = join_msl_chunks<kMetalRtMslLength>(kAllChunks);

} // namespace rt_msl_detail

// Contiguous null-terminated MSL 2.4+ ray tracing source compiled at runtime into MTLLibrary.
inline constexpr const char* kMetalRtMslSource = rt_msl_detail::kMetalRtMslBuffer.data();
inline constexpr std::size_t kMetalRtMslSourceLength = rt_msl_detail::kMetalRtMslLength;

} // namespace gsr::rhi::metal_detail

#endif // defined(__APPLE__) && defined(GSR_HAS_METAL) && GSR_HAS_METAL
