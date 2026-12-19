// ============================================================================
// GoldSrc Reborn - Clean-Room SVGF Temporal Accumulation & Moments Pass (SM 6.5)
// ============================================================================
// Target : cs_6_5, entry `main`, [numthreads(8, 8, 1)]
// ABI    : 1:1 with Dx12RtContext unified compute root signature
//          (dx12_rt_context.hpp & dx12_rt_gbuffer.cpp: kRtTableSvgfTemporalP0/P1).
//
// Unified Root Signature Binding Map (kRtTableSvgfTemporalP0/P1):
//   b0  : RtFrameConstants        (512 bytes, Root CBV)
//   b1  : RtDispatchPushConstants (64 bytes, 16 Root 32-bit Constants)
//   t3  : Texture2D<float4> g_raw_diffuse                 (RawNoisyDiffuseRT, .a = raw RTAO)
//   t4  : Texture2D<float4> g_raw_specular                (RawNoisySpecularRT)
//   t5  : Texture2D<float>  g_linear_depth                (Current LinearDepth)
//   t6  : Texture2D<float>  g_prev_linear_depth           (Previous LinearDepth)
//   t7  : Texture2D<float4> g_world_normal_roughness      (Current WorldNormalRoughness)
//   t8  : Texture2D<float4> g_prev_world_normal_roughness (Previous WorldNormalRoughness)
//   t9  : Texture2D<float2> g_motion_vectors              (Unjittered render-pixel units)
//   t10 : Texture2D<float>  g_reactive_mask               (ReactiveMask [0, 1])
//   t11 : Texture2D<float>  g_spec_hit_dist               (SpecularHitDistance)
//   t12 : Texture2D<float4> g_prev_history_diffuse        (Previous accumulated diffuse + var)
//   t13 : Texture2D<float4> g_prev_history_specular       (Previous accumulated specular + var)
//   t14 : Texture2D<float4> g_prev_moments                (diffM1, diffM2, history_len, accum_ao)
//   u0  : RWTexture2D<float4> outHistoryDiffuse           (RGBA16F: .rgb = diff, .w = diff variance)
//   u1  : RWTexture2D<float4> outHistorySpecular          (RGBA16F: .rgb = spec, .w = spec variance)
//   u2  : RWTexture2D<float4> outMoments                  (RGBA16F: diffM1, diffM2, history_len, accum_ao)
// ============================================================================

// Feature flags packed into g_feature_flags (matches dx12_rt_context.hpp)
static const uint kRtFlagResetHistory = 1u << 5u;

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

Texture2D<float4> g_raw_diffuse                 : register(t3);
Texture2D<float4> g_raw_specular                : register(t4);
Texture2D<float>  g_linear_depth                : register(t5);
Texture2D<float>  g_prev_linear_depth           : register(t6);
Texture2D<float4> g_world_normal_roughness      : register(t7);
Texture2D<float4> g_prev_world_normal_roughness : register(t8);
Texture2D<float2> g_motion_vectors              : register(t9);
Texture2D<float>  g_reactive_mask               : register(t10);
Texture2D<float>  g_spec_hit_dist               : register(t11);
Texture2D<float4> g_prev_history_diffuse        : register(t12);
Texture2D<float4> g_prev_history_specular       : register(t13);
Texture2D<float4> g_prev_moments                : register(t14);

RWTexture2D<float4> outHistoryDiffuse           : register(u0);
RWTexture2D<float4> outHistorySpecular          : register(u1);
RWTexture2D<float4> outMoments                  : register(u2);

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

float3 soft_firefly_clamp_rgb(float3 rgb, float thresh, float knee) {
    float l = luminance_rgb(rgb);
    if (l > thresh && l > 1e-5) {
        float excess = l - thresh;
        float soft_l = thresh + excess / (1.0 + excess / max(knee, 1e-3));
        return rgb * (soft_l / l);
    }
    return rgb;
}

bool is_tap_consistent(
    int2   tap_px,
    int2   dims,
    float  cur_z,
    float  cur_grad_z,
    float3 cur_n,
    float  far_plane,
    float  depth_rel_thresh,
    float  normal_thresh
) {
    if (!in_bounds(tap_px, dims)) {
        return false;
    }

    float prev_z = g_prev_linear_depth.Load(int3(tap_px, 0));
    if (!isfinite(prev_z) || prev_z <= 0.0 || prev_z >= far_plane * 0.995) {
        return false;
    }

    float max_z_diff = max(cur_z * depth_rel_thresh, cur_grad_z * 2.5 + 1.5);
    if (abs(prev_z - cur_z) > max_z_diff) {
        return false;
    }

    float3 prev_n_raw = g_prev_world_normal_roughness.Load(int3(tap_px, 0)).xyz;
    if (dot(prev_n_raw, prev_n_raw) < 0.01) {
        return false;
    }
    float3 prev_n = safe_normalize(prev_n_raw, float3(0.0, 1.0, 0.0));
    if (dot(cur_n, prev_n) < normal_thresh) {
        return false;
    }

    return true;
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

    static const float kMaxHistoryLenDiff  = 28.0;
    static const float kMaxHistoryLenSpec  = 16.0;
    static const float kMinAlphaColorDiff  = 0.045;
    static const float kMinAlphaColorSpec  = 0.08;
    static const float kMinAlphaMoments    = 0.16;
    static const float kDepthRejectThresh  = 0.12;
    static const float kNormalRejectThresh = 0.85;
    static const float kReactiveReject     = 0.90;

    float far_plane     = (g_camera_far > 1.0) ? g_camera_far : 16384.0;
    bool  reset_history = ((g_feature_flags & kRtFlagResetHistory) != 0u);

    float4 raw_diff_sample = g_raw_diffuse.Load(int3(px, 0));
    float4 raw_spec_sample = g_raw_specular.Load(int3(px, 0));
    float3 raw_diff = sanitize_rgb(raw_diff_sample.rgb);
    float  raw_ao   = saturate(sanitize_scalar(raw_diff_sample.a, 1.0));
    float3 raw_spec = sanitize_rgb(raw_spec_sample.rgb);

    float  cur_z  = g_linear_depth.Load(int3(px, 0));
    float4 cur_nr = g_world_normal_roughness.Load(int3(px, 0));
    bool   is_sky = (!isfinite(cur_z)) || (cur_z >= far_plane * 0.995) || (dot(cur_nr.xyz, cur_nr.xyz) < 0.01);

    // Sky pixels pass classic pre-exposed skybox color directly through without temporal blur
    if (is_sky) {
        outHistoryDiffuse[u_px]  = float4(raw_diff, 0.0);
        outHistorySpecular[u_px] = float4(0.0, 0.0, 0.0, 0.0);
        outMoments[u_px]         = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    float3 cur_n      = safe_normalize(cur_nr.xyz, float3(0.0, 1.0, 0.0));
    float  cur_rough  = clamp(cur_nr.w, 0.04, 1.0);
    float  reactive   = saturate(sanitize_scalar(g_reactive_mask.Load(int3(px, 0)), 0.0));
    float  spec_hit_t = max(sanitize_scalar(g_spec_hit_dist.Load(int3(px, 0)), 0.0), 0.0);

    // Local linear-depth slope via symmetric min-gradient to tolerate grazing surfaces
    int2 px_l = int2(max(px.x - 1, 0), px.y);
    int2 px_r = int2(min(px.x + 1, dims.x - 1), px.y);
    int2 px_u = int2(px.x, max(px.y - 1, 0));
    int2 px_d = int2(px.x, min(px.y + 1, dims.y - 1));

    float dz_x = min(abs(g_linear_depth.Load(int3(px_r, 0)) - cur_z),
                     abs(cur_z - g_linear_depth.Load(int3(px_l, 0))));
    float dz_y = min(abs(g_linear_depth.Load(int3(px_d, 0)) - cur_z),
                     abs(cur_z - g_linear_depth.Load(int3(px_u, 0))));
    float cur_grad_z = max(dz_x, dz_y);

    // ------------------------------------------------------------------------
    // 1. 3x3 Bilateral Neighborhood Analysis
    //    Drives tight soft firefly suppression (mean + 2.2 * stddev),
    //    anti-ghosting discrepancy detection, glossy specular history clamping,
    //    and low-history spatial variance bootstrap.
    // ------------------------------------------------------------------------
    float z_denom = max(cur_grad_z * 3.0, cur_z * 0.025) + 1e-3;

    float  nb_w_sum     = 0.0;
    float  nb_ld_sum    = 0.0;
    float  nb_ld2_sum   = 0.0;
    float  nb_ls_sum    = 0.0;
    float  nb_ls2_sum   = 0.0;
    float  nb_max_ld    = -1.0;
    float  nb_max_w_ld  = 0.0;
    float  nb_max_ls    = -1.0;
    float  nb_max_w_ls  = 0.0;
    float3 nb_spec_sum  = float3(0.0, 0.0, 0.0);
    float3 nb_spec2_sum = float3(0.0, 0.0, 0.0);

    float  sp_w_sum     = 0.0;
    float  sp_dm1       = 0.0;
    float  sp_dm2       = 0.0;
    float  sp_sm1       = 0.0;
    float  sp_sm2       = 0.0;

    [unroll]
    for (int yy = -1; yy <= 1; ++yy) {
        [unroll]
        for (int xx = -1; xx <= 1; ++xx) {
            if (xx == 0 && yy == 0) {
                continue;
            }
            int2 np = px + int2(xx, yy);
            if (!in_bounds(np, dims)) {
                continue;
            }
            float nz = g_linear_depth.Load(int3(np, 0));
            if (!isfinite(nz) || nz <= 0.0 || nz >= far_plane * 0.995) {
                continue;
            }
            float3 nn_raw = g_world_normal_roughness.Load(int3(np, 0)).xyz;
            if (dot(nn_raw, nn_raw) < 0.01) {
                continue;
            }
            float3 nn = safe_normalize(nn_raw, cur_n);

            float wz    = exp(-abs(cur_z - nz) / z_denom);
            float ndotn = saturate(dot(cur_n, nn));
            float wn    = pow(ndotn, 32.0);
            float w     = wz * wn;

            if (w > 1e-4) {
                float3 nd_rgb = sanitize_rgb(g_raw_diffuse.Load(int3(np, 0)).rgb);
                float3 ns_rgb = sanitize_rgb(g_raw_specular.Load(int3(np, 0)).rgb);
                float  ld     = luminance_rgb(nd_rgb);
                float  ls     = luminance_rgb(ns_rgb);

                nb_w_sum     += w;
                nb_ld_sum    += ld * w;
                nb_ld2_sum   += (ld * ld) * w;
                nb_ls_sum    += ls * w;
                nb_ls2_sum   += (ls * ls) * w;
                nb_spec_sum  += ns_rgb * w;
                nb_spec2_sum += (ns_rgb * ns_rgb) * w;

                if (ld > nb_max_ld) {
                    nb_max_ld   = ld;
                    nb_max_w_ld = w;
                }
                if (ls > nb_max_ls) {
                    nb_max_ls   = ls;
                    nb_max_w_ls = w;
                }

                float wn_sp = pow(ndotn, 48.0);
                float w_sp  = wz * wn_sp;
                if (w_sp > 1e-4) {
                    sp_dm1   += ld * w_sp;
                    sp_dm2   += (ld * ld) * w_sp;
                    sp_sm1   += ls * w_sp;
                    sp_sm2   += (ls * ls) * w_sp;
                    sp_w_sum += w_sp;
                }
            }
        }
    }

    // Tight 3x3 neighborhood soft firefly suppression (mean + 2.2 * stddev soft knee)
    // Top-1 outlier trimming prevents adjacent 2-bounce/emissive firefly pairs
    // from inflating neighborhood variance while preserving real sharp lighting edges.
    float nb_mean_ld = luminance_rgb(raw_diff);
    float nb_std_ld  = 0.0;
    float nb_mean_ls = luminance_rgb(raw_spec);
    float nb_std_ls  = 0.0;
    bool  has_nb     = (nb_w_sum > 0.15);

    if (has_nb) {
        float tw_d    = nb_w_sum;
        float tsum_d  = nb_ld_sum;
        float tsum2_d = nb_ld2_sum;
        if (nb_max_ld >= 0.0 && (nb_w_sum - nb_max_w_ld) > 1.0) {
            tw_d    -= nb_max_w_ld;
            tsum_d   = max(0.0, tsum_d  - nb_max_ld * nb_max_w_ld);
            tsum2_d  = max(0.0, tsum2_d - (nb_max_ld * nb_max_ld) * nb_max_w_ld);
        }
        float inv_tw_d = 1.0 / max(tw_d, 1e-4);
        nb_mean_ld     = tsum_d * inv_tw_d;
        nb_std_ld      = sqrt(max(0.0, tsum2_d * inv_tw_d - nb_mean_ld * nb_mean_ld));

        float tw_s    = nb_w_sum;
        float tsum_s  = nb_ls_sum;
        float tsum2_s = nb_ls2_sum;
        if (nb_max_ls >= 0.0 && (nb_w_sum - nb_max_w_ls) > 1.0) {
            tw_s    -= nb_max_w_ls;
            tsum_s   = max(0.0, tsum_s  - nb_max_ls * nb_max_w_ls);
            tsum2_s  = max(0.0, tsum2_s - (nb_max_ls * nb_max_ls) * nb_max_w_ls);
        }
        float inv_tw_s = 1.0 / max(tw_s, 1e-4);
        nb_mean_ls     = tsum_s * inv_tw_s;
        nb_std_ls      = sqrt(max(0.0, tsum2_s * inv_tw_s - nb_mean_ls * nb_mean_ls));

        float thresh_d = nb_mean_ld + max(2.2 * nb_std_ld, 0.65 * nb_mean_ld) + 0.12;
        float knee_d   = max(nb_std_ld * 1.1, thresh_d * 0.45) + 0.10;
        raw_diff       = soft_firefly_clamp_rgb(raw_diff, thresh_d, knee_d);

        float spec_k_std = lerp(3.2, 2.2, cur_rough);
        float thresh_s   = nb_mean_ls + max(spec_k_std * nb_std_ls, 1.0 * nb_mean_ls) + 0.20;
        float knee_s     = max(nb_std_ls * 1.25, thresh_s * 0.55) + 0.15;
        raw_spec         = soft_firefly_clamp_rgb(raw_spec, thresh_s, knee_s);
    }

    // ------------------------------------------------------------------------
    // 2. Reprojection via Unjittered MotionVectors (render-pixel units)
    //    MotionVectors = (prev_uv - cur_uv) * render_extent
    //    prev_px       = (px + 0.5) + MotionVectors
    // ------------------------------------------------------------------------
    float2 mv_px = g_motion_vectors.Load(int3(px, 0));
    if (!isfinite(mv_px.x) || !isfinite(mv_px.y)) {
        mv_px = float2(0.0, 0.0);
    }

    float2 prev_px = (float2(px) + 0.5) + mv_px;
    bool prev_in_bounds = (prev_px.x >= 0.0 && prev_px.y >= 0.0 &&
                           prev_px.x < float(dims.x) && prev_px.y < float(dims.y));

    bool can_reproject = (!reset_history) && prev_in_bounds && (reactive < kReactiveReject);

    float3 prev_diff     = float3(0.0, 0.0, 0.0);
    float3 prev_spec     = float3(0.0, 0.0, 0.0);
    float  prev_spec_var = 0.0;
    float4 prev_moments  = float4(0.0, 0.0, 0.0, 1.0);
    bool   history_valid = false;

    if (can_reproject) {
        // 2x2 bilinear footprint with per-tap geometry consistency checks
        float2 top_left_f = floor(prev_px - 0.5);
        float2 f          = saturate((prev_px - 0.5) - top_left_f);
        int2   base_px    = int2(top_left_f);

        float w_bilin[4] = {
            (1.0 - f.x) * (1.0 - f.y),
            f.x         * (1.0 - f.y),
            (1.0 - f.x) * f.y,
            f.x         * f.y
        };
        int2 offsets[4] = {
            int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1)
        };

        float  w_sum    = 0.0;
        float4 mom_sum  = float4(0.0, 0.0, 0.0, 0.0);
        float  svar_sum = 0.0;

        [unroll]
        for (int i = 0; i < 4; ++i) {
            int2 tap = base_px + offsets[i];
            if (is_tap_consistent(tap, dims, cur_z, cur_grad_z, cur_n, far_plane, kDepthRejectThresh, kNormalRejectThresh)) {
                float  w   = w_bilin[i];
                float4 pd  = g_prev_history_diffuse.Load(int3(tap, 0));
                float4 ps  = g_prev_history_specular.Load(int3(tap, 0));
                float4 pm  = g_prev_moments.Load(int3(tap, 0));
                prev_diff += sanitize_rgb(pd.rgb) * w;
                prev_spec += sanitize_rgb(ps.rgb) * w;
                svar_sum  += max(sanitize_scalar(ps.w, 0.0), 0.0) * w;
                mom_sum   += float4(
                    max(sanitize_scalar(pm.x, 0.0), 0.0),
                    max(sanitize_scalar(pm.y, 0.0), 0.0),
                    max(sanitize_scalar(pm.z, 0.0), 0.0),
                    saturate(sanitize_scalar(pm.w, 1.0))
                ) * w;
                w_sum     += w;
            }
        }

        if (w_sum > 1e-4) {
            float inv_w   = 1.0 / w_sum;
            prev_diff    *= inv_w;
            prev_spec    *= inv_w;
            prev_spec_var = svar_sum * inv_w;
            prev_moments  = mom_sum * inv_w;
            history_valid = (prev_moments.z > 0.5);
        } else {
            // Fallback: check 3x3 neighborhood around nearest previous pixel to rescue sub-pixel edges
            int2   center_prev = int2(floor(prev_px));
            float  fallback_w  = 0.0;
            float4 fb_mom      = float4(0.0, 0.0, 0.0, 0.0);
            float  fb_svar     = 0.0;

            [unroll]
            for (int oy = -1; oy <= 1; ++oy) {
                [unroll]
                for (int ox = -1; ox <= 1; ++ox) {
                    int2 tap = center_prev + int2(ox, oy);
                    if (is_tap_consistent(tap, dims, cur_z, cur_grad_z, cur_n, far_plane, kDepthRejectThresh, kNormalRejectThresh)) {
                        float4 pd  = g_prev_history_diffuse.Load(int3(tap, 0));
                        float4 ps  = g_prev_history_specular.Load(int3(tap, 0));
                        float4 pm  = g_prev_moments.Load(int3(tap, 0));
                        prev_diff += sanitize_rgb(pd.rgb);
                        prev_spec += sanitize_rgb(ps.rgb);
                        fb_svar   += max(sanitize_scalar(ps.w, 0.0), 0.0);
                        fb_mom    += float4(
                            max(sanitize_scalar(pm.x, 0.0), 0.0),
                            max(sanitize_scalar(pm.y, 0.0), 0.0),
                            max(sanitize_scalar(pm.z, 0.0), 0.0),
                            saturate(sanitize_scalar(pm.w, 1.0))
                        );
                        fallback_w += 1.0;
                    }
                }
            }

            if (fallback_w > 0.5) {
                float inv_w   = 1.0 / fallback_w;
                prev_diff    *= inv_w;
                prev_spec    *= inv_w;
                prev_spec_var = fb_svar * inv_w;
                prev_moments  = fb_mom * inv_w;
                history_valid = (prev_moments.z > 0.5);
            }
        }
    }

    // ------------------------------------------------------------------------
    // 3. Smooth Deep History Accumulation (28f Diffuse / 16f Specular)
    // ------------------------------------------------------------------------
    float eff_max_hist_diff = kMaxHistoryLenDiff;
    float eff_max_hist_spec = kMaxHistoryLenSpec;
    if (reactive > 0.20) {
        float t_react = saturate((reactive - 0.20) / (kReactiveReject - 0.20));
        eff_max_hist_diff = lerp(kMaxHistoryLenDiff, 2.0, t_react);
        eff_max_hist_spec = lerp(kMaxHistoryLenSpec, 2.0, t_react);
    }

    float l_diff = luminance_rgb(raw_diff);
    float l_spec = luminance_rgb(raw_spec);

    float3 accum_diff = raw_diff;
    float3 accum_spec = raw_spec;
    float  accum_ao   = raw_ao;
    float  diff_m1    = l_diff;
    float  diff_m2    = l_diff * l_diff;
    float  spec_var   = 0.0;
    float  hist_len   = 1.0;

    if (history_valid) {
        float prev_hist_len = prev_moments.z;
        float prev_ao       = saturate(prev_moments.w);
        hist_len = clamp(prev_hist_len + 1.0, 1.0, eff_max_hist_diff);

        // Coherent 3x3 neighborhood shift vs history -> boost alpha to prevent
        // ghosting on moving shadows, dynamic emissives, and volumetric god-rays.
        float ghost_factor = 0.0;
        if (has_nb) {
            float prev_l_diff     = luminance_rgb(prev_diff);
            float prev_diff_std   = sqrt(max(0.0, prev_moments.y - prev_moments.x * prev_moments.x));
            float expected_spread = max(nb_std_ld * 2.2, prev_diff_std * 2.2) + max(nb_mean_ld, prev_l_diff) * 0.15 + 0.06;
            float discrepancy     = max(0.0, abs(prev_l_diff - nb_mean_ld) - expected_spread);
            ghost_factor          = saturate(discrepancy / (expected_spread + 0.10));
        }

        if (ghost_factor > 0.0) {
            hist_len = lerp(hist_len, min(hist_len, 4.0), ghost_factor * 0.75);
        }

        // Specular converges faster on smooth/close-hit/reactive surfaces to minimize reflection lag
        float hit_relax     = (spec_hit_t > 0.001 && spec_hit_t < 64.0) ? 0.65 : 1.0;
        float spec_hist_cap = lerp(min(eff_max_hist_spec, 10.0 * hit_relax), eff_max_hist_spec, smoothstep(0.05, 0.45, cur_rough));
        float spec_hist_eff = min(hist_len, max(spec_hist_cap, 1.0));

        float alpha_diff    = max(1.0 / hist_len, kMinAlphaColorDiff);
        float alpha_spec    = max(1.0 / spec_hist_eff, lerp(0.14, kMinAlphaColorSpec, smoothstep(0.05, 0.35, cur_rough)));
        float alpha_moments = max(1.0 / hist_len, kMinAlphaMoments);

        if (ghost_factor > 0.0) {
            alpha_diff    = max(alpha_diff,    lerp(alpha_diff,    0.45, ghost_factor));
            alpha_moments = max(alpha_moments, lerp(alpha_moments, 0.50, ghost_factor));
        }

        if (reactive > 0.20) {
            float react_boost = saturate((reactive - 0.20) / (kReactiveReject - 0.20));
            alpha_diff = lerp(alpha_diff, 0.55, react_boost);
            alpha_spec = lerp(alpha_spec, 0.70, react_boost);
        }

        // Bilateral 3x3 neighborhood clamping for specular history on glossy/reactive surfaces
        if ((cur_rough < 0.35 || reactive > 0.20) && (nb_w_sum > 1e-4)) {
            float  spec_w_total = nb_w_sum + 1.0;
            float3 mu_spec      = (nb_spec_sum + raw_spec) / spec_w_total;
            float3 m2_spec      = (nb_spec2_sum + raw_spec * raw_spec) / spec_w_total;
            float3 sig_spec     = sqrt(max(m2_spec - mu_spec * mu_spec, float3(0.0, 0.0, 0.0)));
            float  k_box        = lerp(2.25, 4.0, cur_rough);
            prev_spec = clamp(prev_spec, max(mu_spec - sig_spec * k_box, float3(0.0, 0.0, 0.0)), mu_spec + sig_spec * k_box);
        }

        float prev_l_spec = luminance_rgb(prev_spec);

        accum_diff = lerp(prev_diff, raw_diff, alpha_diff);
        accum_spec = lerp(prev_spec, raw_spec, alpha_spec);
        accum_ao   = lerp(prev_ao,   raw_ao,   alpha_diff);

        diff_m1 = lerp(prev_moments.x, l_diff,          alpha_moments);
        diff_m2 = lerp(prev_moments.y, l_diff * l_diff, alpha_moments);

        // Online EMA variance estimate for specular channel
        float spec_delta = l_spec - prev_l_spec;
        spec_var = max(0.0, lerp(prev_spec_var, spec_delta * spec_delta, alpha_moments));
    }

    float diff_var = max(0.0, diff_m2 - diff_m1 * diff_m1);

    // ------------------------------------------------------------------------
    // 4. Spatial 3x3 Bilateral Variance Bootstrap for Low-History Pixels (< 4)
    // ------------------------------------------------------------------------
    if (hist_len < 4.0) {
        float sp_w_total = sp_w_sum + 1.0;
        float sp_dm1_tot = (sp_dm1 + l_diff) / sp_w_total;
        float sp_dm2_tot = (sp_dm2 + l_diff * l_diff) / sp_w_total;
        float sp_sm1_tot = (sp_sm1 + l_spec) / sp_w_total;
        float sp_sm2_tot = (sp_sm2 + l_spec * l_spec) / sp_w_total;

        float spatial_diff_var = max(0.0, sp_dm2_tot - sp_dm1_tot * sp_dm1_tot);
        float spatial_spec_var = max(0.0, sp_sm2_tot - sp_sm1_tot * sp_sm1_tot);

        float blend_spatial = saturate((4.0 - hist_len) / 3.0);
        float hist_boost    = 4.0 / max(hist_len, 1.0);
        diff_var = lerp(diff_var, spatial_diff_var * hist_boost, blend_spatial);
        spec_var = lerp(spec_var, spatial_spec_var * hist_boost, blend_spatial);
    }

    // Spatially-ready variance in .w; moments packs (diffM1, diffM2, history_len, accum_ao)
    outHistoryDiffuse[u_px]  = float4(sanitize_rgb(accum_diff), max(sanitize_scalar(diff_var, 0.0), 0.0));
    outHistorySpecular[u_px] = float4(sanitize_rgb(accum_spec), max(sanitize_scalar(spec_var, 0.0), 0.0));
    outMoments[u_px]         = float4(max(diff_m1, 0.0), max(diff_m2, 0.0), hist_len, saturate(accum_ao));
}
