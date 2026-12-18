#pragma once

#if defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12

namespace gsr::rhi::dx12_detail {

// ============================================================================
// Embedded HLSL Shaders (SM 5.0 via D3DCompile)
// ============================================================================

inline constexpr const char* kWorldHlslSource = R"HLSL(
cbuffer BspConstants : register(b0) {
    column_major float4x4 view_proj;
    float4 params;
    float4 lightstyles[3];
};

cbuffer SceneFxConstants : register(b1) {
    float4 fx_dlight_pos_radius[6];
    float4 fx_dlight_color_min[6];
    float4 fx_fog_color_density;
    float4 fx_fog_range_gamma;
    float4 fx_camera_nvg;
    float4 fx_params;
};

Texture2D<float4> g_diffuse : register(t0);
Texture2D<float4> g_lightmap : register(t1);
SamplerState g_diffuse_sampler : register(s0);
SamplerState g_lightmap_sampler : register(s1);

struct VSInput {
    float3 pos    : POSITION;
    float3 normal : NORMAL;
    float2 uv     : TEXCOORD0;
    float2 lm_uv  : TEXCOORD1;
    float  flags  : TEXCOORD2;
};

struct VSOutput {
    float4 clip_pos  : SV_POSITION;
    float3 normal    : NORMAL;
    float2 uv        : TEXCOORD0;
    float2 lm_uv     : TEXCOORD1;
    nointerpolation float flags : TEXCOORD2;
    float3 world_pos : TEXCOORD3;
    float4 clip_out  : TEXCOORD4;
};

float3 safe_normalize(float3 v) {
    return length(v) > 1e-5 ? normalize(v) : float3(0.0, 1.0, 0.0);
}

float eval_lightstyle(int idx) {
    int clamped = clamp(idx, 0, 11);
    float4 v = lightstyles[clamped / 4];
    int c = clamped - (clamped / 4) * 4;
    if (c == 0) return v.x;
    if (c == 1) return v.y;
    if (c == 2) return v.z;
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

float3 eval_dlights(float3 world_pos, float3 normal, float ndl_weight) {
    if (fx_params.y > 0.5 || fx_params.x < 0.5) {
        return float3(0.0, 0.0, 0.0);
    }
    int count = clamp((int)floor(fx_params.x + 0.5), 0, 6);
    float3 n = safe_normalize(normal);
    float3 sum = float3(0.0, 0.0, 0.0);
    [unroll]
    for (int i = 0; i < 6; ++i) {
        if (i < count) {
            float4 pr = fx_dlight_pos_radius[i];
            if (pr.w > 0.5) {
                float3 to_light = pr.xyz - world_pos;
                float dist = length(to_light);
                if (dist < pr.w) {
                    float atten = 1.0 - (dist / pr.w);
                    atten *= atten;
                    float facing = 1.0;
                    if (ndl_weight > 0.01 && dist > 1e-3) {
                        float ndl = max(dot(n, to_light / dist), 0.0);
                        facing = lerp(1.0, 0.35 + 0.65 * ndl, ndl_weight);
                    }
                    float4 cm = fx_dlight_color_min[i];
                    sum += cm.rgb * max(atten * facing, cm.w);
                }
            }
        }
    }
    return sum;
}

float3 finalize_scene_rgb(float3 lit_rgb, float3 world_pos, bool is_additive) {
    float3 c = max(lit_rgb, float3(0.0, 0.0, 0.0));
    if (fx_camera_nvg.w > 0.5 && !is_additive) {
        float luma = dot(min(c, float3(1.5, 1.5, 1.5)), float3(0.299, 0.587, 0.114));
        float nvg_gain = pow(saturate(luma * 1.8 + 0.14), 0.62);
        c = lerp(c, float3(0.10, 0.96, 0.22) * nvg_gain + c * float3(0.08, 0.45, 0.10), 0.88);
    }
    float fog_d = fx_fog_color_density.w;
    if (abs(fog_d) > 1e-6 && fx_params.y < 0.5) {
        float cam_dist = length(world_pos - fx_camera_nvg.xyz);
        float fog_start = fx_fog_range_gamma.x;
        float fog_end = max(fx_fog_range_gamma.y, fog_start + 1.0);
        float linear_f = saturate((fog_end - cam_dist) / (fog_end - fog_start));
        float exp_f = (fog_d > 0.0) ? exp(-max(cam_dist - fog_start, 0.0) * fog_d) : 1.0;
        float fog_factor = saturate((fog_d > 0.0) ? min(linear_f, exp_f) : linear_f);
        c = is_additive ? (c * fog_factor) : lerp(fx_fog_color_density.rgb, c, fog_factor);
    }
    c = saturate(c);
    float gamma_exp = fx_fog_range_gamma.z;
    float bright_lift = fx_fog_range_gamma.w;
    if (abs(gamma_exp - 1.0) > 0.005 || bright_lift > 0.001) {
        c = saturate(pow(max(c + bright_lift * (1.0 - c), float3(0.0, 0.0, 0.0)), gamma_exp));
    }
    return c;
}

float3 eval_flashlight(float4 clip_out, float intensity) {
    if (intensity > 0.01 && clip_out.w > 1.0) {
        float2 ndc = clip_out.xy / clip_out.w;
        float sx = max(length(float3(view_proj._m00, view_proj._m01, view_proj._m02)), 1e-4);
        float sy = max(length(float3(view_proj._m10, view_proj._m11, view_proj._m12)), 1e-4);
        float r = length(float2(ndc.x / sx, ndc.y / sy) * 1.3333333);
        float cone = 1.0 - smoothstep(0.08, 0.58, r);
        float atten = 1.0 - smoothstep(24.0, 560.0, clip_out.w);
        return float3(1.15, 1.12, 1.02) * (cone * atten * intensity);
    }
    return float3(0.0, 0.0, 0.0);
}

VSOutput vs_main(VSInput input) {
    VSOutput output;
    float4 clip = mul(view_proj, float4(input.pos, 1.0));
    if (fx_params.z > 0.5 && fx_params.y < 0.5 && clip.w > 0.1) {
        float wt = fx_params.w;
        clip.x += sin(input.pos.y * 0.045 + wt * 2.6) * 0.018 * clip.w;
        clip.y += cos(input.pos.x * 0.045 + input.pos.z * 0.045 + wt * 2.2) * 0.018 * clip.w;
    }
    output.clip_pos  = clip;
    output.normal    = input.normal;
    output.uv        = input.uv;
    output.lm_uv     = input.lm_uv;
    output.flags     = input.flags;
    output.world_pos = input.pos;
    output.clip_out  = clip;
    return output;
}

float4 ps_opaque(VSOutput input) : SV_TARGET {
    int flags_bits = (int)floor(params.y + 0.5);
    bool is_fullbright = ((flags_bits & 1) != 0);
    float flash_amt = max(params.w, 0.0);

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
        float t = params.z * 1.8;
        float2 warped_uv = input.uv + float2(
            sin(input.uv.y * 6.2831 + t) * 0.045,
            cos(input.uv.x * 6.2831 + t * 1.15) * 0.045
        );
        float3 water_rgb = g_diffuse.Sample(g_diffuse_sampler, warped_uv).rgb;
        float shimmer = 0.92 + 0.08 * sin(input.world_pos.x * 0.05 + input.world_pos.z * 0.05 + t * 1.6);
        float3 water_lit = water_rgb * shimmer * (float3(1.0, 1.0, 1.0) + eval_flashlight(input.clip_out, flash_amt) + eval_dlights(input.world_pos, input.normal, 0.35));
        return float4(finalize_scene_rgb(water_lit, input.world_pos, false), 1.0);
    }

    // Flag 5: GoldSrc MDL v10 Studio Model (pure opaque)
    if (input.flags > 4.5 && input.flags < 6.0) {
        float4 skin = g_diffuse.Sample(g_diffuse_sampler, input.uv);
        float ndl = max(dot(safe_normalize(input.normal), normalize(float3(0.45, 0.85, 0.35))), 0.0);
        float muzzle = (params.w < -0.01) ? abs(params.w) : 0.0;
        float3 ambient = is_fullbright ? float3(1.0, 1.0, 1.0) : unpack_studio_ambient(input.lm_uv);
        if (fx_params.y > 0.5 && !is_fullbright) {
            ambient *= fx_fog_color_density.rgb;
        }
        float3 studio_light = ambient * (float3(0.42, 0.43, 0.46) + float3(0.76, 0.74, 0.70) * ndl)
                            + float3(1.10, 0.78, 0.35) * muzzle;
        studio_light += eval_flashlight(input.clip_out, flash_amt) + eval_dlights(input.world_pos, input.normal, 0.70);
        return float4(finalize_scene_rgb(skin.rgb * studio_light, input.world_pos, false), 1.0);
    }

    float4 albedo = g_diffuse.Sample(g_diffuse_sampler, input.uv);

    float3 light = float3(1.0, 1.0, 1.0);
    bool is_lit_world = (input.flags < 0.5) || (abs(input.flags - 2.0) < 0.5) || (input.flags >= 10.5);
    if (!is_fullbright && is_lit_world) {
        float3 lm = g_lightmap.SampleLevel(g_lightmap_sampler, input.lm_uv, 0.0).rgb;
        float ls = 1.0;
        if (input.flags >= 10.5) {
            int style_idx = (int)floor(input.flags - 9.5);
            ls = eval_lightstyle(style_idx);
        }
        light = lm * params.x * ls;
    } else if (is_fullbright) {
        float ndl = 0.75 + 0.25 * max(dot(safe_normalize(input.normal), normalize(float3(0.4, 0.85, 0.35))), 0.0);
        light = float3(ndl, ndl, ndl);
    }

    light += eval_flashlight(input.clip_out, flash_amt) + eval_dlights(input.world_pos, input.normal, 0.65);
    return float4(finalize_scene_rgb(albedo.rgb * light, input.world_pos, false), 1.0);
}

float4 ps_alphatest(VSOutput input) : SV_TARGET {
    int flags_bits = (int)floor(params.y + 0.5);
    bool is_fullbright = ((flags_bits & 1) != 0);
    float flash_amt = max(params.w, 0.0);

    if (input.flags > 4.5 && input.flags < 6.0) {
        float4 skin = g_diffuse.Sample(g_diffuse_sampler, input.uv);
        if (skin.a < 0.5) {
            discard;
        }
        float ndl = max(dot(safe_normalize(input.normal), normalize(float3(0.45, 0.85, 0.35))), 0.0);
        float muzzle = (params.w < -0.01) ? abs(params.w) : 0.0;
        float3 ambient = is_fullbright ? float3(1.0, 1.0, 1.0) : unpack_studio_ambient(input.lm_uv);
        if (fx_params.y > 0.5 && !is_fullbright) {
            ambient *= fx_fog_color_density.rgb;
        }
        float3 studio_light = ambient * (float3(0.42, 0.43, 0.46) + float3(0.76, 0.74, 0.70) * ndl)
                            + float3(1.10, 0.78, 0.35) * muzzle;
        studio_light += eval_flashlight(input.clip_out, flash_amt) + eval_dlights(input.world_pos, input.normal, 0.70);
        return float4(finalize_scene_rgb(skin.rgb * studio_light, input.world_pos, false), 1.0);
    }

    float4 albedo = g_diffuse.Sample(g_diffuse_sampler, input.uv);
    if (albedo.a < 0.5) {
        discard;
    }

    float3 light = float3(1.0, 1.0, 1.0);
    bool is_lit_world = (input.flags < 0.5) || (abs(input.flags - 2.0) < 0.5) || (input.flags >= 10.5);
    if (!is_fullbright && is_lit_world) {
        float3 lm = g_lightmap.SampleLevel(g_lightmap_sampler, input.lm_uv, 0.0).rgb;
        float ls = 1.0;
        if (input.flags >= 10.5) {
            int style_idx = (int)floor(input.flags - 9.5);
            ls = eval_lightstyle(style_idx);
        }
        light = lm * params.x * ls;
    } else if (is_fullbright) {
        float ndl = 0.75 + 0.25 * max(dot(safe_normalize(input.normal), normalize(float3(0.4, 0.85, 0.35))), 0.0);
        light = float3(ndl, ndl, ndl);
    }

    light += eval_flashlight(input.clip_out, flash_amt) + eval_dlights(input.world_pos, input.normal, 0.65);
    return float4(finalize_scene_rgb(albedo.rgb * light, input.world_pos, false), 1.0);
}

float4 ps_translucent(VSOutput input) : SV_TARGET {
    int flags_bits = (int)floor(params.y + 0.5);
    bool is_fullbright = ((flags_bits & 1) != 0);
    float flashlight_amt = ((flags_bits & 2) != 0) ? 1.0 : 0.0;
    bool is_trans_color = ((flags_bits & 8) != 0);
    bool has_render_color = ((flags_bits & 16) != 0);
    bool is_additive = ((flags_bits & 32) != 0);
    float3 render_color = has_render_color ? lightstyles[2].yzw : float3(1.0, 1.0, 1.0);

    float2 sample_uv = input.uv;
    float shimmer = 1.0;

    if (input.flags > 3.5 && input.flags < 4.5) {
        float t = params.z * 1.8;
        sample_uv += float2(
            sin(input.uv.y * 6.2831 + t) * 0.045,
            cos(input.uv.x * 6.2831 + t * 1.15) * 0.045
        );
        shimmer = 0.92 + 0.08 * sin(input.world_pos.x * 0.05 + input.world_pos.z * 0.05 + t * 1.6);
    }

    // Flag 5: GoldSrc MDL v10 Studio Model (translucent / additive / glowshell submodels)
    if (input.flags > 4.5 && input.flags < 5.5) {
        float4 skin = g_diffuse.Sample(g_diffuse_sampler, sample_uv);
        if (skin.a < 0.01) {
            discard;
        }
        float3 base_rgb = is_trans_color ? render_color : (skin.rgb * render_color);
        float ndl = max(dot(safe_normalize(input.normal), normalize(float3(0.45, 0.85, 0.35))), 0.0);
        float muzzle = (params.w < -0.01) ? abs(params.w) : 0.0;
        float3 ambient = is_fullbright ? float3(1.0, 1.0, 1.0) : unpack_studio_ambient(input.lm_uv);
        if (fx_params.y > 0.5 && !is_fullbright) {
            ambient *= fx_fog_color_density.rgb;
        }
        float3 studio_light = ambient * (float3(0.42, 0.43, 0.46) + float3(0.76, 0.74, 0.70) * ndl)
                            + float3(1.10, 0.78, 0.35) * muzzle;
        studio_light += eval_flashlight(input.clip_out, flashlight_amt) + eval_dlights(input.world_pos, input.normal, 0.70);
        float out_alpha = (params.w < -0.01) ? skin.a : (skin.a * params.w);
        return float4(finalize_scene_rgb(base_rgb * studio_light, input.world_pos, is_additive), out_alpha);
    }

    // Flag 6: Lightmapped & dynamic-point-lit oriented surface decals
    if (input.flags > 5.5 && input.flags < 6.5) {
        float4 decal = g_diffuse.Sample(g_diffuse_sampler, sample_uv);
        if (decal.a < 0.01) {
            discard;
        }
        float3 decal_light = is_fullbright ? float3(1.0, 1.0, 1.0) : unpack_studio_ambient(input.lm_uv);
        decal_light += eval_flashlight(input.clip_out, flashlight_amt) + eval_dlights(input.world_pos, input.normal, 0.55);
        return float4(finalize_scene_rgb(decal.rgb * decal_light, input.world_pos, false), decal.a * max(params.w, 0.0));
    }

    float4 albedo = g_diffuse.Sample(g_diffuse_sampler, sample_uv);

    if (input.flags > 1.5 && input.flags < 2.5 && albedo.a < 0.5) {
        discard;
    }

    float3 base_rgb = is_trans_color ? render_color : (albedo.rgb * render_color);
    float3 light = float3(1.0, 1.0, 1.0);
    bool is_lit_world = (input.flags < 0.5) || (abs(input.flags - 2.0) < 0.5) || (input.flags >= 10.5);
    if (!is_fullbright && is_lit_world && !is_trans_color) {
        float3 lm = g_lightmap.SampleLevel(g_lightmap_sampler, input.lm_uv, 0.0).rgb;
        float ls = 1.0;
        if (input.flags >= 10.5) {
            int max_ls = has_render_color ? 8 : 11;
            int style_idx = clamp((int)floor(input.flags - 9.5), 0, max_ls);
            ls = eval_lightstyle(style_idx);
        }
        light = lm * params.x * ls;
    } else if (is_fullbright) {
        float ndl = 0.75 + 0.25 * max(dot(safe_normalize(input.normal), normalize(float3(0.4, 0.85, 0.35))), 0.0);
        light = float3(ndl, ndl, ndl);
    }

    light += eval_flashlight(input.clip_out, flashlight_amt) + eval_dlights(input.world_pos, input.normal, 0.65);
    return float4(finalize_scene_rgb(base_rgb * shimmer * light, input.world_pos, is_additive), (is_trans_color ? 1.0 : albedo.a) * max(params.w, 0.0));
}
)HLSL";

inline constexpr const char* kSkyboxHlslSource = R"HLSL(
cbuffer SkyboxConstants : register(b0) {
    column_major float4x4 view_proj_rot;
};

Texture2D<float4> g_sky_face : register(t0);
SamplerState g_sky_sampler : register(s0);

struct VSInput {
    float3 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

struct VSOutput {
    float4 clip_pos : SV_POSITION;
    float2 uv       : TEXCOORD0;
};

VSOutput vs_main(VSInput input) {
    VSOutput output;
    float4 clip = mul(view_proj_rot, float4(input.pos, 1.0));
    output.clip_pos = float4(clip.xy, clip.w, clip.w);
    output.uv = input.uv;
    return output;
}

float4 ps_main(VSOutput input) : SV_TARGET {
    return float4(g_sky_face.Sample(g_sky_sampler, input.uv).rgb, 1.0);
}
)HLSL";

inline constexpr const char* kSpriteHlslSource = R"HLSL(
cbuffer SpriteConstants : register(b0) {
    column_major float4x4 view_proj;
    float4 cam_right;
    float4 cam_up;
};

Texture2D<float4> g_sprite_tex : register(t0);
SamplerState g_sprite_sampler : register(s0);

struct VSInput {
    float3 center : TEXCOORD0;
    float2 corner : TEXCOORD1;
    float2 uv     : TEXCOORD2;
    float4 color  : COLOR0;
};

struct VSOutput {
    float4 clip_pos : SV_POSITION;
    float2 uv       : TEXCOORD0;
    float4 color    : COLOR0;
};

VSOutput vs_main(VSInput input) {
    VSOutput output;
    float3 world_pos = input.center + cam_right.xyz * input.corner.x + cam_up.xyz * input.corner.y;
    output.clip_pos = mul(view_proj, float4(world_pos, 1.0));
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

float4 ps_main(VSOutput input) : SV_TARGET {
    float4 col = g_sprite_tex.Sample(g_sprite_sampler, input.uv) * input.color;
    if (col.a < 0.02) {
        discard;
    }
    return col;
}
)HLSL";

inline constexpr const char* kHudHlslSource = R"HLSL(
cbuffer HudConstants : register(b0) {
    column_major float4x4 ortho;
};

Texture2D<float4> g_ui_tex : register(t0);
SamplerState g_ui_sampler : register(s0);

struct VSInput {
    float2 pos   : POSITION;
    float2 uv    : TEXCOORD0;
    float4 color : COLOR0;
};

struct VSOutput {
    float4 clip_pos : SV_POSITION;
    float2 uv       : TEXCOORD0;
    float4 color    : COLOR0;
};

VSOutput vs_main(VSInput input) {
    VSOutput output;
    output.clip_pos = mul(ortho, float4(input.pos, 0.0, 1.0));
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

float4 ps_main(VSOutput input) : SV_TARGET {
    float4 col = g_ui_tex.Sample(g_ui_sampler, input.uv) * input.color;
    if (col.a < 0.01) {
        discard;
    }
    return col;
}
)HLSL";

inline constexpr const char* kMvecHlslSource = R"HLSL(
cbuffer MvecConstants : register(b0) {
    column_major float4x4 clip_to_prev_clip;
    float2 inv_dims;
    float has_viewmodel;
    float pad;
};

Texture2D<float> g_depth    : register(t0);
Texture2D<float> g_vm_depth : register(t1);

struct VSOutput {
    float4 pos : SV_POSITION;
};

struct PSOutput {
    float2 mvec  : SV_TARGET0;
    float  depth : SV_TARGET1;
};

VSOutput VSMain(uint vid : SV_VertexID) {
    float2 uv = float2((vid << 1) & 2, vid & 2);
    VSOutput o;
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

PSOutput PSMain(VSOutput i) {
    int2 px = int2(i.pos.xy);
    float world_depth = g_depth.Load(int3(px, 0));
    float vm_depth = (has_viewmodel > 0.5) ? g_vm_depth.Load(int3(px, 0)) : 1.0;

    PSOutput o;
    if (vm_depth < 0.99999) {
        o.mvec = float2(0.0, 0.0);
        o.depth = lerp(0.001, 0.05, saturate(vm_depth));
        return o;
    }

    float2 cur_uv = (float2(px) + 0.5) * inv_dims;
    float2 cur_ndc = float2(cur_uv.x * 2.0 - 1.0, 1.0 - cur_uv.y * 2.0);
    float4 prev_clip = mul(clip_to_prev_clip, float4(cur_ndc, world_depth, 1.0));
    float denom = abs(prev_clip.w) > 1e-6 ? prev_clip.w : (prev_clip.w < 0.0 ? -1e-6 : 1e-6);
    float2 prev_ndc = prev_clip.xy / denom;
    float2 prev_uv = float2(prev_ndc.x * 0.5 + 0.5, 0.5 - prev_ndc.y * 0.5);
    o.mvec = prev_uv - cur_uv;
    o.depth = world_depth;
    return o;
}
)HLSL";

} // namespace gsr::rhi::dx12_detail

#endif
