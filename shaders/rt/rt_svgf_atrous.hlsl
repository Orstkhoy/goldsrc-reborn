// ============================================================================
// GoldSrc Reborn - Clean-Room SVGF Edge-Stopping A-Trous Wavelet Filter (SM 6.5)
// ============================================================================
// Target : cs_6_5, entry `main`, [numthreads(8, 8, 1)]
// ABI    : 1:1 with Dx12RtContext unified compute root signature
//          (dx12_rt_context.hpp & dx12_rt_gbuffer.cpp: kRtTableSvgfAtrousIter0..2).
//          Dispatched with g_pass_param = step_size = 1, 2, 4 (, 8, 16).
//
// Unified Root Signature Binding Map (kRtTableSvgfAtrousIter0..2):
//   b0  : RtFrameConstants        (512 bytes, Root CBV)
//   b1  : RtDispatchPushConstants (64 bytes, 16 Root 32-bit Constants; g_pass_param = step_size)
//   t3  : Texture2D<float4> g_in_diffuse             (RGBA16F: .rgb = diff, .w = diff variance)
//   t4  : Texture2D<float4> g_in_specular            (RGBA16F: .rgb = spec, .w = spec variance)
//   t5  : Texture2D<float>  g_linear_depth           (R32F:    LinearDepth)
//   t6  : Texture2D<float4> g_world_normal_roughness (RGBA16F: .xyz = normal, .w = roughness)
//   t7  : Texture2D<float4> g_diffuse_albedo         (RGBA16F: DiffuseAlbedo)
//   t8  : Texture2D<float4> g_specular_albedo        (RGBA16F: SpecularAlbedo)
//   t9  : Texture2D<float>  g_spec_hit_dist          (R16F:    SpecularHitDistance)
//   t10 : Texture2D<float>  g_reactive_mask          (R8:      ReactiveMask)
//   t11 : Texture2D<float4> g_moments                (RGBA16F: diffM1, diffM2, history_len, accum_ao)
//   u0  : RWTexture2D<float4> outDiffuse             (RGBA16F: filtered diffuse + variance)
//   u1  : RWTexture2D<float4> outSpecular            (RGBA16F: filtered specular + variance)
// ============================================================================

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
    uint  g_pass_param;     // A-Trous step_size (1, 2, 4, ...)
    uint  g_frame_counter;
    uint  g_light_count;
    uint  g_material_count;
    uint  g_history_parity;
    float g_pre_exposure;
    float g_camera_near;
    float g_camera_far;
    float g_mip_lod_bias;
};

Texture2D<float4> g_in_diffuse             : register(t3);
Texture2D<float4> g_in_specular            : register(t4);
Texture2D<float>  g_linear_depth           : register(t5);
Texture2D<float4> g_world_normal_roughness : register(t6);
Texture2D<float4> g_diffuse_albedo         : register(t7);
Texture2D<float4> g_specular_albedo        : register(t8);
Texture2D<float>  g_spec_hit_dist          : register(t9);
Texture2D<float>  g_reactive_mask          : register(t10);
Texture2D<float4> g_moments                : register(t11);

RWTexture2D<float4> outDiffuse             : register(u0);
RWTexture2D<float4> outSpecular            : register(u1);

// ----------------------------------------------------------------------------
// Helpers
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

bool in_bounds(int2 p, int2 dims) {
    return (p.x >= 0 && p.y >= 0 && p.x < dims.x && p.y < dims.y);
}

// 3x3 Gaussian variance pre-filter (Schied et al. 2017) excluding sky silhouettes
void compute_filtered_variance(int2 px, int2 dims, float far_plane, out float out_var_diff, out float out_var_spec) {
    static const float kGauss[2] = { 0.5, 0.25 };
    float sum_d = 0.0;
    float sum_s = 0.0;
    float sum_w = 0.0;

    [unroll]
    for (int yy = -1; yy <= 1; ++yy) {
        [unroll]
        for (int xx = -1; xx <= 1; ++xx) {
            int2 p = clamp(px + int2(xx, yy), int2(0, 0), dims - int2(1, 1));
            float tz = g_linear_depth.Load(int3(p, 0));
            if (!isfinite(tz) || tz >= far_plane * 0.995) {
                continue;
            }
            float w = kGauss[abs(xx)] * kGauss[abs(yy)];
            float vd = max(sanitize_scalar(g_in_diffuse.Load(int3(p, 0)).w, 0.0), 0.0);
            float vs = max(sanitize_scalar(g_in_specular.Load(int3(p, 0)).w, 0.0), 0.0);
            sum_d += vd * w;
            sum_s += vs * w;
            sum_w += w;
        }
    }

    float inv_w = (sum_w > 1e-6) ? (1.0 / sum_w) : 1.0;
    out_var_diff = max(sum_d * inv_w, 0.0);
    out_var_spec = max(sum_s * inv_w, 0.0);
}

// 5x5 B3-spline 1D wavelet weights { 3/8, 1/4, 1/16 }
float atrous_kernel_1d(int d) {
    int ad = abs(d);
    if (ad == 0) return 0.375;
    if (ad == 1) return 0.25;
    return 0.0625;
}

// ----------------------------------------------------------------------------
// Main Compute Entry Point
// ----------------------------------------------------------------------------

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint2 u_px = tid.xy;
    if (u_px.x >= g_render_width || u_px.y >= g_render_height) {
        return;
    }

    int2 px   = int2(u_px);
    int2 dims = int2(g_render_width, g_render_height);

    int step_size = int(max(g_pass_param, 1u));

    // Tight geometric edge-stopping keeps micro-bump normal detail and silhouettes razor sharp,
    // while variance-guided diffuse luminance weight smoothly denoises 2-bounce GI and volumetric shafts.
    static const float kPhiDepth         = 0.68;
    static const float kPhiNormalDiff    = 192.0;
    static const float kPhiNormalSpecMin = 136.0;
    static const float kPhiNormalSpecMax = 512.0;
    static const float kPhiLumaDiff      = 6.25;
    static const float kPhiSpecAlbedo    = 0.16;

    float far_plane = (g_camera_far > 1.0) ? g_camera_far : 16384.0;

    float4 center_diff = g_in_diffuse.Load(int3(px, 0));
    float4 center_spec = g_in_specular.Load(int3(px, 0));
    float  center_z    = g_linear_depth.Load(int3(px, 0));
    float4 center_nr   = g_world_normal_roughness.Load(int3(px, 0));

    float3 c_diff_rgb  = sanitize_rgb(center_diff.rgb);
    float  c_diff_var  = max(sanitize_scalar(center_diff.w, 0.0), 0.0);
    float3 c_spec_rgb  = sanitize_rgb(center_spec.rgb);
    float  c_spec_var  = max(sanitize_scalar(center_spec.w, 0.0), 0.0);

    bool is_sky = (!isfinite(center_z)) ||
                  (center_z >= far_plane * 0.995) ||
                  (dot(center_nr.xyz, center_nr.xyz) < 0.01);

    // Preserve skybox radiance untouched across A-Trous passes
    if (is_sky) {
        outDiffuse[u_px]  = float4(c_diff_rgb, 0.0);
        outSpecular[u_px] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    float3 center_n        = safe_normalize(center_nr.xyz, float3(0.0, 1.0, 0.0));
    float  center_rough    = clamp(center_nr.w, 0.04, 1.0);
    float3 center_spec_alb = sanitize_rgb(g_specular_albedo.Load(int3(px, 0)).rgb);
    float  center_hit_t    = max(sanitize_scalar(g_spec_hit_dist.Load(int3(px, 0)), 0.0), 0.0);
    float  center_react    = saturate(sanitize_scalar(g_reactive_mask.Load(int3(px, 0)), 0.0));
    float  center_hist     = max(sanitize_scalar(g_moments.Load(int3(px, 0)).z, 1.0), 1.0);

    // Directional linear-depth slope via symmetric min-difference (prevents silhouette inflation)
    int2 px_l = int2(max(px.x - 1, 0), px.y);
    int2 px_r = int2(min(px.x + 1, dims.x - 1), px.y);
    int2 px_u = int2(px.x, max(px.y - 1, 0));
    int2 px_d = int2(px.x, min(px.y + 1, dims.y - 1));

    float zl = sanitize_scalar(g_linear_depth.Load(int3(px_l, 0)), center_z);
    float zr = sanitize_scalar(g_linear_depth.Load(int3(px_r, 0)), center_z);
    float zu = sanitize_scalar(g_linear_depth.Load(int3(px_u, 0)), center_z);
    float zd = sanitize_scalar(g_linear_depth.Load(int3(px_d, 0)), center_z);

    float dz_xl = center_z - zl;
    float dz_xr = zr - center_z;
    float dz_dx = (abs(dz_xl) < abs(dz_xr)) ? dz_xl : dz_xr;

    float dz_yu = center_z - zu;
    float dz_yd = zd - center_z;
    float dz_dy = (abs(dz_yu) < abs(dz_yd)) ? dz_yu : dz_yd;

    // Pre-filtered 3x3 Gaussian variance for stable luminance edge-stopping
    float filt_var_diff, filt_var_spec;
    compute_filtered_variance(px, dims, far_plane, filt_var_diff, filt_var_spec);

    float c_luma_diff = luminance_rgb(c_diff_rgb);
    float c_luma_spec = luminance_rgb(c_spec_rgb);

    // Relax luminance threshold on fresh disocclusions (< 4 frames history) to clear 1-spp GI/shaft noise
    float hist_relax   = lerp(1.90, 1.0, saturate((center_hist - 1.0) / 3.0));
    float sigma_l_diff = (kPhiLumaDiff * hist_relax) * sqrt(max(filt_var_diff, 0.0)) + c_luma_diff * 0.0035 + 1e-4;

    // Crisp micro-bump normal preservation on fine diffuse steps, slightly wider on coarse steps
    float phi_n_diff = kPhiNormalDiff * ((step_size <= 2) ? 1.15 : 0.95);

    // ------------------------------------------------------------------------
    // Roughness- & Hit-Distance-Aware Specular Parameters
    //   1) Smooth mirrors/water/glass (roughness < 0.14) with far hit distance:
    //      - Skip wide A-Trous blur steps (step_size >= 4) so mirror reflections stay 100% tack-sharp.
    //      - Tighten specular normal, depth, roughness, hit-distance, and luma rejection on fine steps.
    //   2) Satin tiles & brushed metal (roughness 0.25..0.55):
    //      - Wide lobe radius and smooth variance-guided filtering across all iterations (1..16)
    //        so reflections look glass-smooth with zero sparkle.
    // ------------------------------------------------------------------------
    float mirror_mask  = 1.0 - smoothstep(0.06, 0.16, center_rough);
    float satin_mask   = smoothstep(0.14, 0.28, center_rough);
    float far_hit_mask = (center_hit_t > 0.001) ? smoothstep(4.0, 48.0, center_hit_t) : 1.0;

    bool skip_spec_wide = (center_rough < 0.14) && (step_size >= 4) && (center_hit_t > 4.0 || center_hit_t <= 0.001);

    float phi_luma_spec = lerp(
        lerp(1.40, 0.80, far_hit_mask),
        4.20,
        satin_mask
    );
    float sigma_l_spec = (phi_luma_spec * hist_relax) * sqrt(max(filt_var_spec, 0.0))
                       + c_luma_spec * lerp(0.0008, 0.0045, satin_mask)
                       + 1e-4;

    float phi_n_spec = lerp(
        lerp(320.0, kPhiNormalSpecMax, far_hit_mask),
        kPhiNormalSpecMin,
        smoothstep(0.12, 0.65, center_rough)
    );

    float spec_depth_scale = lerp(1.0, 0.35, mirror_mask * far_hit_mask);
    float phi_rough_spec   = lerp(0.04, 0.14, satin_mask);

    float hit_dist_norm = (center_hit_t > 0.001)
        ? saturate(center_hit_t / (center_z * 0.35 + 24.0))
        : 0.65;

    float mirror_lobe_r = lerp(2.25, 0.85, far_hit_mask);
    float satin_lobe_r  = lerp(8.0, 42.0, smoothstep(0.14, 0.55, center_rough) * (0.35 + 0.65 * hit_dist_norm));
    float spec_lobe_radius = lerp(mirror_lobe_r, satin_lobe_r, satin_mask);
    float spec_rad_sq      = max(spec_lobe_radius * spec_lobe_radius, 0.5);

    float hit_dist_sigma = lerp(
        max(center_hit_t, 4.0) * 0.12,
        max(center_hit_t, 16.0) * (0.28 + center_rough * 2.15),
        satin_mask
    );

    float k_center = atrous_kernel_1d(0) * atrous_kernel_1d(0);

    float3 sum_diff     = c_diff_rgb * k_center;
    float  sum_var_diff = c_diff_var * (k_center * k_center);
    float  sum_w_diff   = k_center;

    float3 sum_spec     = c_spec_rgb * k_center;
    float  sum_var_spec = c_spec_var * (k_center * k_center);
    float  sum_w_spec   = k_center;

    [unroll]
    for (int yy = -2; yy <= 2; ++yy) {
        float ky = atrous_kernel_1d(yy);
        [unroll]
        for (int xx = -2; xx <= 2; ++xx) {
            if (xx == 0 && yy == 0) {
                continue;
            }

            int2 offset = int2(xx, yy) * step_size;
            int2 tap_px = px + offset;
            if (!in_bounds(tap_px, dims)) {
                continue;
            }

            float tap_z = g_linear_depth.Load(int3(tap_px, 0));
            if (!isfinite(tap_z) || tap_z >= far_plane * 0.995) {
                continue;
            }

            float4 tap_nr = g_world_normal_roughness.Load(int3(tap_px, 0));
            if (dot(tap_nr.xyz, tap_nr.xyz) < 0.01) {
                continue;
            }
            float3 tap_n     = safe_normalize(tap_nr.xyz, center_n);
            float  tap_rough = clamp(tap_nr.w, 0.04, 1.0);

            float k_w = atrous_kernel_1d(xx) * ky;

            // 1. Tight directional depth edge-stopping weight
            float planar_dz = abs(dz_dx * float(offset.x) + dz_dy * float(offset.y));
            float z_err     = abs(center_z - tap_z);
            float z_sigma   = kPhiDepth * max(planar_dz * 1.15, center_z * 0.0022) + 1e-4;
            float w_z       = exp(-z_err / z_sigma);

            // 2. Crisp normal dot product for micro-bump and corner preservation
            float n_dot     = saturate(dot(center_n, tap_n));
            float w_n_diff  = pow(n_dot, phi_n_diff);

            // 3. Reactive mask boundary stop (prevents viewmodel / sprite / water bleed)
            float tap_react = saturate(sanitize_scalar(g_reactive_mask.Load(int3(tap_px, 0)), 0.0));
            float w_react   = (abs(center_react - tap_react) > 0.35) ? 0.12 : 1.0;

            float w_geom_diff = k_w * w_z * w_n_diff * w_react;
            if (w_geom_diff > 1e-6) {
                // 4. Diffuse tap (wide & silky variance-guided GI filtering while respecting micro-bumps)
                float4 tap_diff     = g_in_diffuse.Load(int3(tap_px, 0));
                float3 tap_diff_rgb = sanitize_rgb(tap_diff.rgb);
                float  tap_diff_var = max(sanitize_scalar(tap_diff.w, 0.0), 0.0);
                float  w_l_diff     = exp(-abs(c_luma_diff - luminance_rgb(tap_diff_rgb)) / sigma_l_diff);
                float  w_diff       = w_geom_diff * w_l_diff;

                sum_diff     += tap_diff_rgb * w_diff;
                sum_var_diff += tap_diff_var * (w_diff * w_diff);
                sum_w_diff   += w_diff;
            }

            if (skip_spec_wide) {
                continue;
            }

            // 5. Specular tap (roughness- & hit-distance-aware normal/depth/luma + lobe footprint)
            float w_z_spec    = exp(-z_err / max(z_sigma * spec_depth_scale, 1e-4));
            float w_n_spec    = pow(n_dot, phi_n_spec);
            float w_geom_spec = k_w * w_z_spec * w_n_spec * w_react;
            if (w_geom_spec <= 1e-6) {
                continue;
            }

            float4 tap_spec     = g_in_specular.Load(int3(tap_px, 0));
            float3 tap_spec_rgb = sanitize_rgb(tap_spec.rgb);
            float  tap_spec_var = max(sanitize_scalar(tap_spec.w, 0.0), 0.0);

            float  w_l_spec     = exp(-abs(c_luma_spec - luminance_rgb(tap_spec_rgb)) / sigma_l_spec);
            float  w_rough      = exp(-abs(center_rough - tap_rough) / phi_rough_spec);

            float3 tap_spec_alb = sanitize_rgb(g_specular_albedo.Load(int3(tap_px, 0)).rgb);
            float  w_spec_alb   = exp(-length(center_spec_alb - tap_spec_alb) / kPhiSpecAlbedo);

            float offset_sq     = dot(float2(offset), float2(offset));
            float w_lobe_clamp  = exp(-offset_sq / spec_rad_sq);

            float tap_hit_t = max(sanitize_scalar(g_spec_hit_dist.Load(int3(tap_px, 0)), 0.0), 0.0);
            float w_hit     = 1.0;
            if (center_hit_t > 0.001 && tap_hit_t > 0.001) {
                w_hit = exp(-abs(center_hit_t - tap_hit_t) / max(hit_dist_sigma, 1.0));
            } else if ((center_hit_t > 0.001) != (tap_hit_t > 0.001)) {
                w_hit = lerp(0.05, 0.45, satin_mask);
            }

            float w_spec = w_geom_spec * w_l_spec * w_rough * w_spec_alb * w_lobe_clamp * w_hit;
            sum_spec     += tap_spec_rgb * w_spec;
            sum_var_spec += tap_spec_var * (w_spec * w_spec);
            sum_w_spec   += w_spec;
        }
    }

    float inv_w_diff = 1.0 / max(sum_w_diff, 1e-6);
    float3 out_diff_rgb = sanitize_rgb(sum_diff * inv_w_diff);
    float  out_diff_var = max(sum_var_diff * (inv_w_diff * inv_w_diff), 0.0);

    float3 out_spec_rgb = c_spec_rgb;
    float  out_spec_var = c_spec_var;
    if (!skip_spec_wide) {
        float inv_w_spec = 1.0 / max(sum_w_spec, 1e-6);
        out_spec_rgb = sanitize_rgb(sum_spec * inv_w_spec);
        out_spec_var = max(sum_var_spec * (inv_w_spec * inv_w_spec), 0.0);
    }

    outDiffuse[u_px]  = float4(out_diff_rgb, out_diff_var);
    outSpecular[u_px] = float4(out_spec_rgb, out_spec_var);
}
