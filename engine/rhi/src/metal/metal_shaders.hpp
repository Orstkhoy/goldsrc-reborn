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

static inline float sample_lightstyle(constant BspUniforms& u, float flags) {
    if (flags >= 10.5f) {
        int style_idx = clamp(int(floor(flags - 9.5f)), 0, 11);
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

vertex BspVsOut bsp_world_vert(
    BspVertexIn in [[stage_in]],
    constant BspUniforms& u [[buffer(1)]]
) {
    BspVsOut out;
    float4 clip = u.view_proj * float4(in.pos, 1.0f);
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
    texture2d<float> g_diffuse [[texture(0)]],
    texture2d<float> g_lightmap [[texture(1)]],
    sampler g_diffuse_sampler [[sampler(0)]],
    sampler g_lightmap_sampler [[sampler(1)]]
) {
    // Flag 3: Sky surface (atmospheric Half-Life desert horizon gradient)
    if (in.flags > 2.5f && in.flags < 3.5f) {
        float3 dir = safe_normalize(in.world_pos);
        float h = clamp(dir.y * 0.5f + 0.5f, 0.0f, 1.0f);
        float3 horizon = float3(0.78f, 0.62f, 0.45f);
        float3 zenith  = float3(0.20f, 0.34f, 0.58f);
        return float4(mix(horizon, zenith, pow(h, 0.68f)), 1.0f);
    }

    // Flag 4: Animated GoldSrc !water / !slime sinusoidal UV warp
    if (in.flags > 3.5f && in.flags < 4.5f) {
        float t = u.params.z * 1.8f;
        float2 warped_uv = in.uv + float2(
            sin(in.uv.y * 6.2831f + t) * 0.045f,
            cos(in.uv.x * 6.2831f + t * 1.15f) * 0.045f
        );
        float3 water_rgb = g_diffuse.sample(g_diffuse_sampler, warped_uv).rgb;
        float shimmer = 0.92f + 0.08f * sin(in.world_pos.x * 0.05f + in.world_pos.z * 0.05f + t * 1.6f);
        float3 water_lit = water_rgb * shimmer * (float3(1.0f) + eval_flashlight(u, in.clip_pos, max(u.params.w, 0.0f)));
        return float4(clamp(water_lit, 0.0f, 1.0f), 1.0f);
    }

    // Flag 5: GoldSrc MDL v10 Studio Model (pure opaque — zero discard_fragment!)
    if (in.flags > 4.5f && in.flags < 6.0f) {
        float4 skin = g_diffuse.sample(g_diffuse_sampler, in.uv);
        float ndl = max(dot(safe_normalize(in.normal), normalize(float3(0.45f, 0.85f, 0.35f))), 0.0f);
        float muzzle = u.params.w < -0.01f ? abs(u.params.w) : 0.0f;
        float3 studio_light = float3(0.38f, 0.40f, 0.44f) +
                              float3(0.85f, 0.80f, 0.72f) * ndl +
                              float3(1.10f, 0.78f, 0.35f) * muzzle;
        studio_light += eval_flashlight(u, in.clip_pos, max(u.params.w, 0.0f));
        return float4(clamp(skin.rgb * studio_light, 0.0f, 1.0f), 1.0f);
    }

    float4 albedo = g_diffuse.sample(g_diffuse_sampler, in.uv);

    float3 light = float3(1.0f);
    bool is_lit_world = (in.flags < 0.5f) || (abs(in.flags - 2.0f) < 0.5f) || (in.flags >= 10.5f);
    if (u.params.y < 0.5f && is_lit_world) {
        float3 lm = g_lightmap.sample(g_lightmap_sampler, in.lm_uv, level(0.0f)).rgb;
        float ls = sample_lightstyle(u, in.flags);
        light = lm * u.params.x * ls;
    } else if (u.params.y >= 0.5f) {
        float ndl = 0.75f + 0.25f * max(dot(safe_normalize(in.normal), normalize(float3(0.4f, 0.85f, 0.35f))), 0.0f);
        light = float3(ndl);
    }

    light += eval_flashlight(u, in.clip_pos, max(u.params.w, 0.0f));
    return float4(clamp(albedo.rgb * light, 0.0f, 1.0f), 1.0f);
}
)MSL";

inline constexpr const char* kMslWorldAlphaTestFrag = R"MSL(
fragment float4 bsp_world_alphatest_frag(
    BspVsOut in [[stage_in]],
    constant BspUniforms& u [[buffer(1)]],
    texture2d<float> g_diffuse [[texture(0)]],
    texture2d<float> g_lightmap [[texture(1)]],
    sampler g_diffuse_sampler [[sampler(0)]],
    sampler g_lightmap_sampler [[sampler(1)]]
) {
    if (in.flags > 4.5f && in.flags < 6.0f) {
        float4 skin = g_diffuse.sample(g_diffuse_sampler, in.uv);
        if (skin.a < 0.5f) {
            discard_fragment();
        }
        float ndl = max(dot(safe_normalize(in.normal), normalize(float3(0.45f, 0.85f, 0.35f))), 0.0f);
        float muzzle = u.params.w < -0.01f ? abs(u.params.w) : 0.0f;
        float3 studio_light = float3(0.38f, 0.40f, 0.44f) +
                              float3(0.85f, 0.80f, 0.72f) * ndl +
                              float3(1.10f, 0.78f, 0.35f) * muzzle;
        studio_light += eval_flashlight(u, in.clip_pos, max(u.params.w, 0.0f));
        return float4(clamp(skin.rgb * studio_light, 0.0f, 1.0f), 1.0f);
    }

    float4 albedo = g_diffuse.sample(g_diffuse_sampler, in.uv);
    if (albedo.a < 0.5f) {
        discard_fragment();
    }

    float3 light = float3(1.0f);
    bool is_lit_world = (in.flags < 0.5f) || (abs(in.flags - 2.0f) < 0.5f) || (in.flags >= 10.5f);
    if (u.params.y < 0.5f && is_lit_world) {
        float3 lm = g_lightmap.sample(g_lightmap_sampler, in.lm_uv, level(0.0f)).rgb;
        float ls = sample_lightstyle(u, in.flags);
        light = lm * u.params.x * ls;
    } else if (u.params.y >= 0.5f) {
        float ndl = 0.75f + 0.25f * max(dot(safe_normalize(in.normal), normalize(float3(0.4f, 0.85f, 0.35f))), 0.0f);
        light = float3(ndl);
    }

    light += eval_flashlight(u, in.clip_pos, max(u.params.w, 0.0f));
    return float4(clamp(albedo.rgb * light, 0.0f, 1.0f), 1.0f);
}
)MSL";

inline constexpr const char* kMslTranslucentSkyboxSpriteHud = R"MSL(
fragment float4 bsp_translucent_frag(
    BspVsOut in [[stage_in]],
    constant BspUniforms& u [[buffer(1)]],
    texture2d<float> g_diffuse [[texture(0)]],
    texture2d<float> g_lightmap [[texture(1)]],
    sampler g_diffuse_sampler [[sampler(0)]],
    sampler g_lightmap_sampler [[sampler(1)]]
) {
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

    // Flag 5: GoldSrc MDL v10 Studio Model (translucent / additive submodels)
    if (in.flags > 4.5f && in.flags < 6.0f) {
        float4 skin = g_diffuse.sample(g_diffuse_sampler, sample_uv);
        if (skin.a < 0.01f) {
            discard_fragment();
        }
        float ndl = max(dot(safe_normalize(in.normal), normalize(float3(0.45f, 0.85f, 0.35f))), 0.0f);
        float muzzle = u.params.w < -0.01f ? abs(u.params.w) : 0.0f;
        float flashlight_amt = (u.params.y >= 1.5f) ? 1.0f : 0.0f;
        float3 studio_light = float3(0.38f, 0.40f, 0.44f) +
                              float3(0.85f, 0.80f, 0.72f) * ndl +
                              float3(1.10f, 0.78f, 0.35f) * muzzle;
        studio_light += eval_flashlight(u, in.clip_pos, flashlight_amt);
        float out_alpha = (u.params.w < -0.01f) ? skin.a : (skin.a * u.params.w);
        return float4(clamp(skin.rgb * studio_light, 0.0f, 1.0f), out_alpha);
    }

    float4 albedo = g_diffuse.sample(g_diffuse_sampler, sample_uv);
    if (in.flags > 1.5f && in.flags < 2.5f && albedo.a < 0.5f) {
        discard_fragment();
    }

    bool is_fullbright = (fmod(floor(u.params.y + 0.5f), 2.0f) >= 0.5f);
    float flashlight_amt = (u.params.y >= 1.5f) ? 1.0f : 0.0f;

    float3 light = float3(1.0f);
    bool is_lit_world = (in.flags < 0.5f) || (abs(in.flags - 2.0f) < 0.5f) || (in.flags >= 10.5f);
    if (!is_fullbright && is_lit_world) {
        float3 lm = g_lightmap.sample(g_lightmap_sampler, in.lm_uv, level(0.0f)).rgb;
        float ls = sample_lightstyle(u, in.flags);
        light = lm * u.params.x * ls;
    } else if (is_fullbright) {
        float ndl = 0.75f + 0.25f * max(dot(safe_normalize(in.normal), normalize(float3(0.4f, 0.85f, 0.35f))), 0.0f);
        light = float3(ndl);
    }

    light += eval_flashlight(u, in.clip_pos, flashlight_amt);
    float3 color = clamp(albedo.rgb * shimmer * light, 0.0f, 1.0f);
    return float4(color, albedo.a * u.params.w);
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
