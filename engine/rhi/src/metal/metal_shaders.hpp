#pragma once

#if defined(__APPLE__) && defined(GSR_HAS_METAL) && GSR_HAS_METAL

namespace gsr::rhi::metal_detail {

// Split embedded MSL source into compact chunks (< 4095 chars each) to stay -Wpedantic clean.
inline constexpr const char* kMslHeaderAndWorld = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct BspUniforms {
    float4x4 view_proj;
    float4 params;
    float4 lightstyles[3];
};

struct SceneFxUniforms {
    float4 dlight_pos_radius[6];
    float4 dlight_color_min[6];
    float4 fog_color_density;
    float4 fog_range_gamma;
    float4 camera_nvg;
    float4 fx_params;
};

struct BspVertexIn {
    float3 pos    [[attribute(0)]];
    float3 normal [[attribute(1)]];
    float2 uv     [[attribute(2)]];
    float2 lm_uv  [[attribute(3)]];
    float  flags  [[attribute(4)]];
};

struct BspVsOut {
    float4 position [[position]];
    float3 normal;
    float2 uv;
    float2 lm_uv;
    float  flags [[flat]];
    float3 world_pos;
    float4 clip_pos;
};

static inline float3 safe_normalize(float3 v) {
    return length(v) > 1e-5f ? normalize(v) : float3(0.0f, 1.0f, 0.0f);
}

static inline float sample_lightstyle_bounded(constant BspUniforms& u, float flags, int max_ls) {
    if (flags >= 10.5f) {
        int style_idx = clamp(int(floor(flags - 9.5f)), 0, max_ls);
        float4 vec = u.lightstyles[style_idx / 4];
        int comp = style_idx % 4;
        return (comp == 0) ? vec.x : ((comp == 1) ? vec.y : ((comp == 2) ? vec.z : vec.w));
    }
    return 1.0f;
}

static inline float3 eval_flashlight(constant BspUniforms& u, float4 clip_pos, float intensity) {
    if (intensity > 0.01f && clip_pos.w > 1.0f) {
        float2 ndc = clip_pos.xy / clip_pos.w;
        float sx = max(length(float3(u.view_proj[0][0], u.view_proj[1][0], u.view_proj[2][0])), 1e-4f);
        float sy = max(length(float3(u.view_proj[0][1], u.view_proj[1][1], u.view_proj[2][1])), 1e-4f);
        float r = length(float2(ndc.x / sx, ndc.y / sy) * 1.3333333f);
        float cone = 1.0f - smoothstep(0.08f, 0.58f, r);
        float atten = 1.0f - smoothstep(24.0f, 560.0f, clip_pos.w);
        return float3(1.15f, 1.12f, 1.02f) * (cone * atten * intensity);
    }
    return float3(0.0f);
}
)MSL";

inline constexpr const char* kMslFxHelpers = R"MSL(
static inline float3 unpack_studio_ambient(float2 lm_uv) {
    if (lm_uv.x < 0.5f) {
        return float3(1.0f);
    }
    float packed_rg = floor(lm_uv.x - 1.0f + 0.5f);
    float rq = floor(packed_rg / 256.0f);
    float gq = packed_rg - rq * 256.0f;
    float bq = floor(lm_uv.y + 0.5f);
    return float3(rq, gq, bq) * (2.0f / 254.0f);
}

static inline float3 eval_dlights(constant SceneFxUniforms& fx, float3 world_pos, float3 normal, float ndl_weight) {
    if (fx.fx_params.y > 0.5f || fx.fx_params.x < 0.5f) {
        return float3(0.0f);
    }
    int count = clamp(int(floor(fx.fx_params.x + 0.5f)), 0, 6);
    float3 n = safe_normalize(normal);
    float3 sum = float3(0.0f);
    for (int i = 0; i < 6; ++i) {
        if (i >= count) break;
        float4 pr = fx.dlight_pos_radius[i];
        if (pr.w <= 0.5f) continue;
        float3 to_light = pr.xyz - world_pos;
        float dist = length(to_light);
        if (dist >= pr.w) continue;
        float atten = 1.0f - (dist / pr.w);
        atten *= atten;
        float facing = 1.0f;
        if (ndl_weight > 0.01f && dist > 1e-3f) {
            float ndl = max(dot(n, to_light / dist), 0.0f);
            facing = mix(1.0f, 0.35f + 0.65f * ndl, ndl_weight);
        }
        float4 cm = fx.dlight_color_min[i];
        sum += cm.rgb * max(atten * facing, cm.w);
    }
    return sum;
}

static inline float3 finalize_scene_rgb(constant SceneFxUniforms& fx, float3 lit_rgb, float3 world_pos, bool is_additive) {
    float3 c = max(lit_rgb, float3(0.0f));
    if (fx.camera_nvg.w > 0.5f && !is_additive) {
        float luma = dot(min(c, float3(1.5f)), float3(0.299f, 0.587f, 0.114f));
        float nvg_gain = pow(clamp(luma * 1.8f + 0.14f, 0.0f, 1.0f), 0.62f);
        c = mix(c, float3(0.10f, 0.96f, 0.22f) * nvg_gain + c * float3(0.08f, 0.45f, 0.10f), 0.88f);
    }
    float fog_d = fx.fog_color_density.w;
    if (abs(fog_d) > 1e-6f && fx.fx_params.y < 0.5f) {
        float cam_dist = length(world_pos - fx.camera_nvg.xyz);
        float fog_start = fx.fog_range_gamma.x;
        float fog_end = max(fx.fog_range_gamma.y, fog_start + 1.0f);
        float linear_f = clamp((fog_end - cam_dist) / (fog_end - fog_start), 0.0f, 1.0f);
        float exp_f = (fog_d > 0.0f) ? exp(-max(cam_dist - fog_start, 0.0f) * fog_d) : 1.0f;
        float fog_factor = clamp((fog_d > 0.0f) ? min(linear_f, exp_f) : linear_f, 0.0f, 1.0f);
        c = is_additive ? (c * fog_factor) : mix(fx.fog_color_density.rgb, c, fog_factor);
    }
    c = clamp(c, 0.0f, 1.0f);
    float gamma_exp = fx.fog_range_gamma.z;
    float bright_lift = fx.fog_range_gamma.w;
    if (abs(gamma_exp - 1.0f) > 0.005f || bright_lift > 0.001f) {
        c = clamp(pow(max(c + float3(bright_lift * (1.0f - c)), float3(0.0f)), float3(gamma_exp)), 0.0f, 1.0f);
    }
    return c;
}

vertex BspVsOut bsp_world_vert(
    BspVertexIn in [[stage_in]],
    constant BspUniforms& u [[buffer(1)]],
    constant SceneFxUniforms& fx [[buffer(2)]]
) {
    BspVsOut out;
    float4 clip = u.view_proj * float4(in.pos, 1.0f);
    if (fx.fx_params.z > 0.5f && fx.fx_params.y < 0.5f && clip.w > 0.1f) {
        float wt = fx.fx_params.w;
        clip.x += sin(in.pos.y * 0.045f + wt * 2.6f) * 0.018f * clip.w;
        clip.y += cos(in.pos.x * 0.045f + in.pos.z * 0.045f + wt * 2.2f) * 0.018f * clip.w;
    }
    out.position = clip;
    out.normal = in.normal;
    out.uv = in.uv;
    out.lm_uv = in.lm_uv;
    out.flags = in.flags;
    out.world_pos = in.pos;
    out.clip_pos = clip;
    return out;
}
)MSL";

inline constexpr const char* kMslWorldFrag = R"MSL(
fragment float4 bsp_world_frag(
    BspVsOut in [[stage_in]],
    constant BspUniforms& u [[buffer(1)]],
    constant SceneFxUniforms& fx [[buffer(2)]],
    texture2d<float> g_diffuse [[texture(0)]],
    texture2d<float> g_lightmap [[texture(1)]],
    sampler g_diffuse_sampler [[sampler(0)]],
    sampler g_lightmap_sampler [[sampler(1)]]
) {
    int flags_bits = int(floor(u.params.y + 0.5f));
    bool is_fullbright = ((flags_bits & 1) != 0);
    float flash_amt = max(u.params.w, 0.0f);

    if (in.flags > 2.5f && in.flags < 3.5f) {
        float3 dir = safe_normalize(in.world_pos);
        float h = clamp(dir.y * 0.5f + 0.5f, 0.0f, 1.0f);
        float3 horizon = float3(0.78f, 0.62f, 0.45f);
        float3 zenith  = float3(0.20f, 0.34f, 0.58f);
        return float4(mix(horizon, zenith, pow(h, 0.68f)), 1.0f);
    }

    if (in.flags > 3.5f && in.flags < 4.5f) {
        float t = u.params.z * 1.8f;
        float2 warped_uv = in.uv + float2(
            sin(in.uv.y * 6.2831f + t) * 0.045f,
            cos(in.uv.x * 6.2831f + t * 1.15f) * 0.045f
        );
        float3 water_rgb = g_diffuse.sample(g_diffuse_sampler, warped_uv).rgb;
        float shimmer = 0.92f + 0.08f * sin(in.world_pos.x * 0.05f + in.world_pos.z * 0.05f + t * 1.6f);
        float3 water_lit = water_rgb * shimmer * (float3(1.0f) + eval_flashlight(u, in.clip_pos, flash_amt) + eval_dlights(fx, in.world_pos, in.normal, 0.35f));
        return float4(finalize_scene_rgb(fx, water_lit, in.world_pos, false), 1.0f);
    }

    if (in.flags > 4.5f && in.flags < 6.0f) {
        float4 skin = g_diffuse.sample(g_diffuse_sampler, in.uv);
        float ndl = max(dot(safe_normalize(in.normal), normalize(float3(0.45f, 0.85f, 0.35f))), 0.0f);
        float muzzle = u.params.w < -0.01f ? abs(u.params.w) : 0.0f;
        float3 ambient = is_fullbright ? float3(1.0f) : unpack_studio_ambient(in.lm_uv);
        if (fx.fx_params.y > 0.5f && !is_fullbright) {
            ambient *= fx.fog_color_density.rgb;
        }
        float3 studio_light = ambient * (float3(0.42f, 0.43f, 0.46f) + float3(0.76f, 0.74f, 0.70f) * ndl) +
                              float3(1.10f, 0.78f, 0.35f) * muzzle;
        studio_light += eval_flashlight(u, in.clip_pos, flash_amt) + eval_dlights(fx, in.world_pos, in.normal, 0.70f);
        return float4(finalize_scene_rgb(fx, skin.rgb * studio_light, in.world_pos, false), 1.0f);
    }

    float4 albedo = g_diffuse.sample(g_diffuse_sampler, in.uv);

    float3 light = float3(1.0f);
    bool is_lit_world = (in.flags < 0.5f) || (abs(in.flags - 2.0f) < 0.5f) || (in.flags >= 10.5f);
    if (!is_fullbright && is_lit_world) {
        float3 lm = g_lightmap.sample(g_lightmap_sampler, in.lm_uv, level(0.0f)).rgb;
        float ls = sample_lightstyle_bounded(u, in.flags, 11);
        light = lm * u.params.x * ls;
    } else if (is_fullbright) {
        float ndl = 0.75f + 0.25f * max(dot(safe_normalize(in.normal), normalize(float3(0.4f, 0.85f, 0.35f))), 0.0f);
        light = float3(ndl);
    }

    light += eval_flashlight(u, in.clip_pos, flash_amt) + eval_dlights(fx, in.world_pos, in.normal, 0.65f);
    return float4(finalize_scene_rgb(fx, albedo.rgb * light, in.world_pos, false), 1.0f);
}
)MSL";

inline constexpr const char* kMslWorldAlphaTestFrag = R"MSL(
fragment float4 bsp_world_alphatest_frag(
    BspVsOut in [[stage_in]],
    constant BspUniforms& u [[buffer(1)]],
    constant SceneFxUniforms& fx [[buffer(2)]],
    texture2d<float> g_diffuse [[texture(0)]],
    texture2d<float> g_lightmap [[texture(1)]],
    sampler g_diffuse_sampler [[sampler(0)]],
    sampler g_lightmap_sampler [[sampler(1)]]
) {
    int flags_bits = int(floor(u.params.y + 0.5f));
    bool is_fullbright = ((flags_bits & 1) != 0);
    float flash_amt = max(u.params.w, 0.0f);

    if (in.flags > 4.5f && in.flags < 6.0f) {
        float4 skin = g_diffuse.sample(g_diffuse_sampler, in.uv);
        if (skin.a < 0.5f) {
            discard_fragment();
        }
        float ndl = max(dot(safe_normalize(in.normal), normalize(float3(0.45f, 0.85f, 0.35f))), 0.0f);
        float muzzle = u.params.w < -0.01f ? abs(u.params.w) : 0.0f;
        float3 ambient = is_fullbright ? float3(1.0f) : unpack_studio_ambient(in.lm_uv);
        if (fx.fx_params.y > 0.5f && !is_fullbright) {
            ambient *= fx.fog_color_density.rgb;
        }
        float3 studio_light = ambient * (float3(0.42f, 0.43f, 0.46f) + float3(0.76f, 0.74f, 0.70f) * ndl) +
                              float3(1.10f, 0.78f, 0.35f) * muzzle;
        studio_light += eval_flashlight(u, in.clip_pos, flash_amt) + eval_dlights(fx, in.world_pos, in.normal, 0.70f);
        return float4(finalize_scene_rgb(fx, skin.rgb * studio_light, in.world_pos, false), 1.0f);
    }

    float4 albedo = g_diffuse.sample(g_diffuse_sampler, in.uv);
    if (albedo.a < 0.5f) {
        discard_fragment();
    }

    float3 light = float3(1.0f);
    bool is_lit_world = (in.flags < 0.5f) || (abs(in.flags - 2.0f) < 0.5f) || (in.flags >= 10.5f);
    if (!is_fullbright && is_lit_world) {
        float3 lm = g_lightmap.sample(g_lightmap_sampler, in.lm_uv, level(0.0f)).rgb;
        float ls = sample_lightstyle_bounded(u, in.flags, 11);
        light = lm * u.params.x * ls;
    } else if (is_fullbright) {
        float ndl = 0.75f + 0.25f * max(dot(safe_normalize(in.normal), normalize(float3(0.4f, 0.85f, 0.35f))), 0.0f);
        light = float3(ndl);
    }

    light += eval_flashlight(u, in.clip_pos, flash_amt) + eval_dlights(fx, in.world_pos, in.normal, 0.65f);
    return float4(finalize_scene_rgb(fx, albedo.rgb * light, in.world_pos, false), 1.0f);
}
)MSL";

inline constexpr const char* kMslTranslucentSkyboxSpriteHud = R"MSL(
fragment float4 bsp_translucent_frag(
    BspVsOut in [[stage_in]],
    constant BspUniforms& u [[buffer(1)]],
    constant SceneFxUniforms& fx [[buffer(2)]],
    texture2d<float> g_diffuse [[texture(0)]],
    texture2d<float> g_lightmap [[texture(1)]],
    sampler g_diffuse_sampler [[sampler(0)]],
    sampler g_lightmap_sampler [[sampler(1)]]
) {
    int flags_bits = int(floor(u.params.y + 0.5f));
    bool is_fullbright = ((flags_bits & 1) != 0);
    float flashlight_amt = ((flags_bits & 2) != 0) ? 1.0f : 0.0f;
    bool is_trans_color = ((flags_bits & 8) != 0);
    bool has_render_color = ((flags_bits & 16) != 0);
    bool is_additive = ((flags_bits & 32) != 0);
    float3 render_color = has_render_color ? u.lightstyles[2].yzw : float3(1.0f);

    float2 sample_uv = in.uv;
    float shimmer = 1.0f;

    if (in.flags > 3.5f && in.flags < 4.5f) {
        float t = u.params.z * 1.8f;
        sample_uv += float2(
            sin(in.uv.y * 6.2831f + t) * 0.045f,
            cos(in.uv.x * 6.2831f + t * 1.15f) * 0.045f
        );
        shimmer = 0.92f + 0.08f * sin(in.world_pos.x * 0.05f + in.world_pos.z * 0.05f + t * 1.6f);
    }

    if (in.flags > 4.5f && in.flags < 5.5f) {
        float4 skin = g_diffuse.sample(g_diffuse_sampler, sample_uv);
        if (skin.a < 0.01f) {
            discard_fragment();
        }
        float3 base_rgb = is_trans_color ? render_color : (skin.rgb * render_color);
        float ndl = max(dot(safe_normalize(in.normal), normalize(float3(0.45f, 0.85f, 0.35f))), 0.0f);
        float muzzle = u.params.w < -0.01f ? abs(u.params.w) : 0.0f;
        float3 ambient = is_fullbright ? float3(1.0f) : unpack_studio_ambient(in.lm_uv);
        if (fx.fx_params.y > 0.5f && !is_fullbright) {
            ambient *= fx.fog_color_density.rgb;
        }
        float3 studio_light = ambient * (float3(0.42f, 0.43f, 0.46f) + float3(0.76f, 0.74f, 0.70f) * ndl) +
                              float3(1.10f, 0.78f, 0.35f) * muzzle;
        studio_light += eval_flashlight(u, in.clip_pos, flashlight_amt) + eval_dlights(fx, in.world_pos, in.normal, 0.70f);
        float out_alpha = (u.params.w < -0.01f) ? skin.a : (skin.a * u.params.w);
        return float4(finalize_scene_rgb(fx, base_rgb * studio_light, in.world_pos, is_additive), out_alpha);
    }

    if (in.flags > 5.5f && in.flags < 6.5f) {
        float4 decal = g_diffuse.sample(g_diffuse_sampler, sample_uv);
        if (decal.a < 0.01f) {
            discard_fragment();
        }
        float3 decal_light = is_fullbright ? float3(1.0f) : unpack_studio_ambient(in.lm_uv);
        decal_light += eval_flashlight(u, in.clip_pos, flashlight_amt) + eval_dlights(fx, in.world_pos, in.normal, 0.55f);
        return float4(finalize_scene_rgb(fx, decal.rgb * decal_light, in.world_pos, false), decal.a * max(u.params.w, 0.0f));
    }

    float4 albedo = g_diffuse.sample(g_diffuse_sampler, sample_uv);
    if (in.flags > 1.5f && in.flags < 2.5f && albedo.a < 0.5f) {
        discard_fragment();
    }

    float3 base_rgb = is_trans_color ? render_color : (albedo.rgb * render_color);
    float3 light = float3(1.0f);
    bool is_lit_world = (in.flags < 0.5f) || (abs(in.flags - 2.0f) < 0.5f) || (in.flags >= 10.5f);
    if (!is_fullbright && is_lit_world && !is_trans_color) {
        float3 lm = g_lightmap.sample(g_lightmap_sampler, in.lm_uv, level(0.0f)).rgb;
        float ls = sample_lightstyle_bounded(u, in.flags, has_render_color ? 8 : 11);
        light = lm * u.params.x * ls;
    } else if (is_fullbright) {
        float ndl = 0.75f + 0.25f * max(dot(safe_normalize(in.normal), normalize(float3(0.4f, 0.85f, 0.35f))), 0.0f);
        light = float3(ndl);
    }

    light += eval_flashlight(u, in.clip_pos, flashlight_amt) + eval_dlights(fx, in.world_pos, in.normal, 0.65f);
    float3 color = finalize_scene_rgb(fx, base_rgb * shimmer * light, in.world_pos, is_additive);
    return float4(color, (is_trans_color ? 1.0f : albedo.a) * max(u.params.w, 0.0f));
}
)MSL";

inline constexpr const char* kMslSkyboxSpriteHud = R"MSL(
struct SkyboxUniforms {
    float4x4 view_proj_rot;
};

struct SkyboxVertexIn {
    float3 pos [[attribute(0)]];
    float2 uv  [[attribute(1)]];
};

struct SkyboxVsOut {
    float4 position [[position]];
    float2 uv;
};

vertex SkyboxVsOut skybox_vert(
    SkyboxVertexIn in [[stage_in]],
    constant SkyboxUniforms& u [[buffer(1)]]
) {
    SkyboxVsOut out;
    float4 clip = u.view_proj_rot * float4(in.pos, 1.0f);
    out.position = float4(clip.xy, clip.w, clip.w);
    out.uv = in.uv;
    return out;
}

fragment float4 skybox_frag(
    SkyboxVsOut in [[stage_in]],
    texture2d<float> g_sky_face [[texture(0)]],
    sampler g_sky_sampler [[sampler(0)]]
) {
    return float4(g_sky_face.sample(g_sky_sampler, in.uv).rgb, 1.0f);
}

struct SpriteUniforms {
    float4x4 view_proj;
    float4 cam_right;
    float4 cam_up;
};

struct SpriteVertexIn {
    float3 center [[attribute(0)]];
    float2 corner [[attribute(1)]];
    float2 uv     [[attribute(2)]];
    float4 color  [[attribute(3)]];
};

struct SpriteVsOut {
    float4 position [[position]];
    float2 uv;
    float4 color;
};

vertex SpriteVsOut sprite_vert(
    SpriteVertexIn in [[stage_in]],
    constant SpriteUniforms& u [[buffer(1)]]
) {
    SpriteVsOut out;
    float3 world_pos = in.center + u.cam_right.xyz * in.corner.x + u.cam_up.xyz * in.corner.y;
    out.position = u.view_proj * float4(world_pos, 1.0f);
    out.uv = in.uv;
    out.color = in.color;
    return out;
}

fragment float4 sprite_frag(
    SpriteVsOut in [[stage_in]],
    texture2d<float> g_sprite_tex [[texture(0)]],
    sampler g_sprite_sampler [[sampler(0)]]
) {
    float4 out_c = g_sprite_tex.sample(g_sprite_sampler, in.uv) * in.color;
    if (out_c.a < 0.02f) {
        discard_fragment();
    }
    return out_c;
}

struct HudUniforms {
    float4x4 ortho;
};

struct HudVertexIn {
    float2 pos   [[attribute(0)]];
    float2 uv    [[attribute(1)]];
    float4 color [[attribute(2)]];
};

struct HudVsOut {
    float4 position [[position]];
    float2 uv;
    float4 color;
};

vertex HudVsOut hud_vert(
    HudVertexIn in [[stage_in]],
    constant HudUniforms& u [[buffer(1)]]
) {
    HudVsOut out;
    out.position = u.ortho * float4(in.pos, 0.0f, 1.0f);
    out.uv = in.uv;
    out.color = in.color;
    return out;
}

fragment float4 hud_frag(
    HudVsOut in [[stage_in]],
    texture2d<float> g_ui_tex [[texture(0)]],
    sampler g_ui_sampler [[sampler(0)]]
) {
    float4 col = g_ui_tex.sample(g_ui_sampler, in.uv) * in.color;
    if (col.a < 0.01f) {
        discard_fragment();
    }
    return col;
}
)MSL";

} // namespace gsr::rhi::metal_detail

#endif
