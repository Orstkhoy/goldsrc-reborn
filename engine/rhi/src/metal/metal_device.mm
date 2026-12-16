#include "metal/metal_device.hpp"

#if !defined(__APPLE__) || !defined(GSR_HAS_METAL) || !GSR_HAS_METAL

namespace gsr::rhi {

Result<std::unique_ptr<Device>> create_metal_device(const DeviceCreateDesc&) {
    return Error{"Metal backend is only available on Apple platforms."};
}

} // namespace gsr::rhi

#else

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"

#include <TargetConditionals.h>

#if __has_feature(modules)
@import Foundation;
@import Metal;
@import QuartzCore;
#if TARGET_OS_OSX
@import AppKit;
#endif
#else
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#if TARGET_OS_OSX
#import <AppKit/AppKit.h>
#endif
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace gsr::rhi {

namespace {

#if __has_feature(objc_arc)
#define GSR_OBJC_BRIDGE(Type, ptr) ((__bridge Type)(ptr))
#else
#define GSR_OBJC_BRIDGE(Type, ptr) ((Type)(ptr))
#endif

template <typename T>
class ObjCPtr {
public:
    ObjCPtr() noexcept = default;
    ObjCPtr(std::nullptr_t) noexcept : ptr_(nil) {}
    explicit ObjCPtr(T p, bool take_ownership = false) noexcept : ptr_(p) {
#if !__has_feature(objc_arc)
        if (!take_ownership && ptr_ != nil) {
            [ptr_ retain];
        }
#else
        (void)take_ownership;
#endif
    }
    ~ObjCPtr() { reset(); }

    ObjCPtr(const ObjCPtr& other) noexcept : ptr_(other.ptr_) {
#if !__has_feature(objc_arc)
        if (ptr_ != nil) {
            [ptr_ retain];
        }
#endif
    }

    ObjCPtr& operator=(const ObjCPtr& other) noexcept {
        if (this != &other) {
#if !__has_feature(objc_arc)
            T old = ptr_;
            ptr_ = other.ptr_;
            if (ptr_ != nil) {
                [ptr_ retain];
            }
            if (old != nil) {
                [old release];
            }
#else
            ptr_ = other.ptr_;
#endif
        }
        return *this;
    }

    ObjCPtr(ObjCPtr&& other) noexcept : ptr_(other.ptr_) {
        other.ptr_ = nil;
    }

    ObjCPtr& operator=(ObjCPtr&& other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            other.ptr_ = nil;
        }
        return *this;
    }

    void reset(T p = nil, bool take_ownership = false) noexcept {
#if !__has_feature(objc_arc)
        T old = ptr_;
        ptr_ = p;
        if (!take_ownership && ptr_ != nil) {
            [ptr_ retain];
        }
        if (old != nil) {
            [old release];
        }
#else
        (void)take_ownership;
        ptr_ = p;
#endif
    }

    [[nodiscard]] T get() const noexcept { return ptr_; }
    [[nodiscard]] explicit operator bool() const noexcept { return ptr_ != nil; }

private:
    T ptr_ = nil;
};

constexpr u32 kMaxFramesInFlight = 3u;
constexpr u32 kAllFrameSlotsMask = (1u << kMaxFramesInFlight) - 1u;

struct SkyboxVertex {
    f32 pos[3];
    f32 uv[2];
};

struct BspUniforms {
    f32 view_proj[16];
    f32 params[4];
    f32 lightstyles[12];
};
static_assert(sizeof(BspUniforms) == 128, "BspUniforms must match MSL float4x4 + float4 + float4[3]");

struct SkyboxUniforms {
    f32 view_proj_rot[16];
};
static_assert(sizeof(SkyboxUniforms) == 64, "SkyboxUniforms must be 64 bytes");

struct SpriteUniforms {
    f32 view_proj[16];
    f32 cam_right[4];
    f32 cam_up[4];
};
static_assert(sizeof(SpriteUniforms) == 96, "SpriteUniforms must be 96 bytes");

struct HudUniforms {
    f32 ortho[16];
};
static_assert(sizeof(HudUniforms) == 64, "HudUniforms must be 64 bytes");

// Right-handed perspective projection for Metal NDC:
// X in [-1, 1], Y in [-1, 1] (+Y up), Z in [0, 1].
math::Mat4 perspective_metal(f32 fov_y_radians, f32 aspect, f32 z_near, f32 z_far) noexcept {
    const f32 safe_fov = (std::isfinite(fov_y_radians) && fov_y_radians > 1e-3f && fov_y_radians < (math::kPi - 1e-3f))
                             ? fov_y_radians
                             : (math::kPi * 0.5f);
    const f32 safe_aspect = (std::isfinite(aspect) && aspect > 0.01f) ? aspect : 1.0f;
    const f32 safe_near = (std::isfinite(z_near) && z_near > 1e-4f) ? z_near : 0.1f;
    f32 safe_far = std::isfinite(z_far) ? z_far : (safe_near + 1000.0f);
    if (std::abs(safe_near - safe_far) <= 1e-4f) {
        safe_far = safe_near + 1000.0f;
    }

    const f32 f = 1.0f / std::tan(safe_fov * 0.5f);
    math::Mat4 out{};
    out.m.fill(0.0f);
    out.at(0, 0) = f / safe_aspect;
    out.at(1, 1) = f; // Metal clip-space +Y points up
    out.at(2, 2) = safe_far / (safe_near - safe_far);
    out.at(2, 3) = -1.0f;
    out.at(3, 2) = (safe_far * safe_near) / (safe_near - safe_far);
    return out;
}

std::array<SkyboxVertex, 36> build_skybox_vertices() {
    // 6 faces in order: 0:+X(rt), 1:-X(lf), 2:+Y(up), 3:-Y(dn), 4:-Z(ft), 5:+Z(bk)
    // UVs oriented for top-left TGA origin.
    return {{
        // 0: +X (right)
        {{ 1,-1,-1},{0,1}}, {{ 1,-1, 1},{1,1}}, {{ 1, 1, 1},{1,0}},
        {{ 1,-1,-1},{0,1}}, {{ 1, 1, 1},{1,0}}, {{ 1, 1,-1},{0,0}},
        // 1: -X (left)
        {{-1,-1, 1},{0,1}}, {{-1,-1,-1},{1,1}}, {{-1, 1,-1},{1,0}},
        {{-1,-1, 1},{0,1}}, {{-1, 1,-1},{1,0}}, {{-1, 1, 1},{0,0}},
        // 2: +Y (up)
        {{-1, 1,-1},{0,1}}, {{ 1, 1,-1},{1,1}}, {{ 1, 1, 1},{1,0}},
        {{-1, 1,-1},{0,1}}, {{ 1, 1, 1},{1,0}}, {{-1, 1, 1},{0,0}},
        // 3: -Y (down)
        {{-1,-1, 1},{0,1}}, {{ 1,-1, 1},{1,1}}, {{ 1,-1,-1},{1,0}},
        {{-1,-1, 1},{0,1}}, {{ 1,-1,-1},{1,0}}, {{-1,-1,-1},{0,0}},
        // 4: -Z (front)
        {{-1,-1,-1},{0,1}}, {{ 1,-1,-1},{1,1}}, {{ 1, 1,-1},{1,0}},
        {{-1,-1,-1},{0,1}}, {{ 1, 1,-1},{1,0}}, {{-1, 1,-1},{0,0}},
        // 5: +Z (back)
        {{ 1,-1, 1},{0,1}}, {{-1,-1, 1},{1,1}}, {{-1, 1, 1},{1,0}},
        {{ 1,-1, 1},{0,1}}, {{-1, 1, 1},{1,0}}, {{ 1, 1, 1},{0,0}}
    }};
}

// Split embedded MSL source into compact chunks (< 4095 chars each) to stay -Wpedantic clean.
constexpr const char* kMslHeaderAndWorld = R"MSL(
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

constexpr const char* kMslWorldFrag = R"MSL(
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

constexpr const char* kMslWorldAlphaTestFrag = R"MSL(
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

constexpr const char* kMslTranslucentSkyboxSpriteHud = R"MSL(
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

constexpr const char* kMslSkyboxSpriteHud = R"MSL(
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

class MetalCommandList final : public CommandList {
public:
    void begin() override {}
    void begin_rendering(const RenderPassDesc&) override {}
    void draw(u32, u32, u32, u32) override {}
    void draw_indexed(u32, u32, u32, i32, u32) override {}
    void end_rendering() override {}
    void end() override {}
};

class MetalDevice final : public Device {
public:
    MetalDevice() = default;
    ~MetalDevice() override {
        wait_idle();
        if (frame_semaphore_ != nullptr) {
            for (u32 i = 0u; i < kMaxFramesInFlight; ++i) {
                dispatch_semaphore_wait(frame_semaphore_, DISPATCH_TIME_FOREVER);
            }
            for (u32 i = 0u; i < kMaxFramesInFlight; ++i) {
                dispatch_semaphore_signal(frame_semaphore_);
            }
#if !__has_feature(objc_arc)
            dispatch_release(frame_semaphore_);
#endif
            frame_semaphore_ = nullptr;
        }
    }

    Result<bool> initialize(const DeviceCreateDesc& desc) {
        @autoreleasepool {
            vsync_enabled_ = desc.vsync;
            display_extent_ = {
                std::max<u32>(desc.surface.width, 1u),
                std::max<u32>(desc.surface.height, 1u)
            };

            id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
            if (dev == nil) {
                return Error{"No Apple Metal GPU device available on this system."};
            }
            device_.reset(dev, true);

            id<MTLCommandQueue> queue = [device_.get() newCommandQueue];
            if (queue == nil) {
                return Error{"Failed to create Metal command queue."};
            }
            command_queue_.reset(queue, true);

            frame_semaphore_ = dispatch_semaphore_create(kMaxFramesInFlight);

            // Attach surface (CAMetalLayer* or NSView* backed by CAMetalLayer*)
            if (desc.surface.window_handle != nullptr) {
                id obj = GSR_OBJC_BRIDGE(id, desc.surface.window_handle);
                if ([obj isKindOfClass:[CAMetalLayer class]]) {
                    metal_layer_.reset(static_cast<CAMetalLayer*>(obj));
                }
#if TARGET_OS_OSX
                else if ([obj isKindOfClass:[NSView class]]) {
                    NSView* view = static_cast<NSView*>(obj);
                    if ([view.layer isKindOfClass:[CAMetalLayer class]]) {
                        metal_layer_.reset(static_cast<CAMetalLayer*>(view.layer));
                    } else {
                        CAMetalLayer* layer = [CAMetalLayer layer];
                        view.wantsLayer = YES;
                        view.layer = layer;
                        metal_layer_.reset(layer);
                    }
                }
#endif
            }

            if (metal_layer_) {
                CAMetalLayer* layer = metal_layer_.get();
                layer.device = device_.get();
                layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
                layer.framebufferOnly = YES;
                layer.drawableSize = CGSizeMake(
                    static_cast<CGFloat>(display_extent_.width),
                    static_cast<CGFloat>(display_extent_.height)
                );
#if TARGET_OS_OSX
                if ([layer respondsToSelector:@selector(setDisplaySyncEnabled:)]) {
                    layer.displaySyncEnabled = vsync_enabled_ ? YES : NO;
                }
#endif
            }

            info_.backend = BackendType::Metal;
            info_.adapter_name = (device_.get().name != nil)
                ? std::string([device_.get().name UTF8String])
                : std::string("Apple Metal GPU");
            info_.api_major = 3u;
            info_.api_minor = 0u;
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 130000
            if (@available(macOS 13.0, iOS 16.0, *)) {
                info_.api_major = [device_.get() supportsFamily:MTLGPUFamilyMetal3] ? 3u : 2u;
            } else
#endif
            {
                info_.api_major = 2u;
            }
            if (@available(macOS 10.15, iOS 13.0, *)) {
                info_.tile_based_gpu = [device_.get() supportsFamily:MTLGPUFamilyApple1] ? true : false;
            } else {
                info_.tile_based_gpu = false;
            }
            info_.dynamic_rendering_supported = true;
            info_.has_swapchain = static_cast<bool>(metal_layer_);

            if (!create_samplers()) {
                return Error{"Failed to create Metal sampler states."};
            }
            if (!create_pipelines_and_depth_states()) {
                return Error{"Failed to compile embedded MSL shader library or create Metal render pipelines."};
            }
            if (!create_static_resources()) {
                return Error{"Failed to create Metal fallback textures or skybox vertex buffer."};
            }
            if (metal_layer_) {
                ensure_depth_texture(display_extent_.width, display_extent_.height);
            }

            core::log_info(
                "RHI/Metal",
                "Initialized Metal RHI on " + info_.adapter_name +
                (info_.tile_based_gpu ? " (Apple Silicon TBDR)" : " (macOS GPU)") +
                " [" + std::to_string(display_extent_.width) + "x" + std::to_string(display_extent_.height) + "]"
            );
            return true;
        }
    }

    const DeviceInfo& info() const noexcept override { return info_; }
    CommandList* begin_frame() override { return &cmd_list_; }
    void end_frame_and_present() override {}

    void resize(u32 width, u32 height) override {
        const u32 w = std::max<u32>(width, 1u);
        const u32 h = std::max<u32>(height, 1u);
        display_extent_ = {w, h};
        if (metal_layer_) {
            metal_layer_.get().drawableSize = CGSizeMake(static_cast<CGFloat>(w), static_cast<CGFloat>(h));
        }
        depth_dirty_ = true;
    }

    Result<bool> upload_world(const WorldUploadData& world) override {
        if (world.vertices.empty() || world.indices.empty() || world.textures.empty()) {
            return Error{"Empty world geometry or textures passed to Metal RHI."};
        }
        @autoreleasepool {
            wait_idle();

            world_cpu_vertices_.assign(world.vertices.begin(), world.vertices.end());
            world_cpu_indices_.assign(world.indices.begin(), world.indices.end());
            world_batches_.assign(world.batches.begin(), world.batches.end());
            world_vb_dirty_min_.fill(0u);
            world_vb_dirty_max_.fill(world_cpu_vertices_.size());
            world_vb_dirty_mask_ = kAllFrameSlotsMask;
            world_ib_dirty_mask_ = kAllFrameSlotsMask;

            for (u32 slot = 0; slot < kMaxFramesInFlight; ++slot) {
                if (!ensure_buffer_capacity(
                        world_vb_[slot],
                        world_vb_capacity_[slot],
                        world_cpu_vertices_.size() * sizeof(WorldVertexData)
                    ) ||
                    !ensure_buffer_capacity(
                        world_ib_[slot],
                        world_ib_capacity_[slot],
                        world_cpu_indices_.size() * sizeof(u32)
                    )) {
                    return Error{"Failed to allocate Metal world geometry buffers."};
                }
            }

            world_textures_.clear();
            world_textures_.reserve(world.textures.size());
            std::vector<PendingTextureUpload> upload_batch;
            upload_batch.reserve(world.textures.size());

            for (const auto& t : world.textures) {
                ObjCPtr<id<MTLTexture>> mtl_tex = create_rgba8_texture_deferred_mips(t, true, upload_batch);
                if (!mtl_tex) {
                    mtl_tex = fallback_white_tex_;
                }
                world_textures_.push_back(std::move(mtl_tex));
            }
            flush_texture_uploads(upload_batch);

            if (world.lightmap_atlas.width > 0 && world.lightmap_atlas.height > 0 &&
                !world.lightmap_atlas.rgba8.empty()) {
                world_lightmap_tex_ = create_rgba8_texture(world.lightmap_atlas, false);
            }
            if (!world_lightmap_tex_) {
                world_lightmap_tex_ = fallback_white_tex_;
            }

            has_world_ = true;
            return true;
        }
    }

    void update_world_indices(std::span<const u32> indices, std::span<const WorldBatchData> batches) override {
        world_cpu_indices_.assign(indices.begin(), indices.end());
        world_batches_.assign(batches.begin(), batches.end());
        world_ib_dirty_mask_ = kAllFrameSlotsMask;
    }

    void update_world_vertex_slice(u32 first_vertex, std::span<const WorldVertexData> vertices) override {
        if (vertices.empty()) return;
        const std::size_t start = static_cast<std::size_t>(first_vertex);
        if (start >= world_cpu_vertices_.size()) return;
        const std::size_t count = std::min(vertices.size(), world_cpu_vertices_.size() - start);
        if (count == 0u) return;
        std::memcpy(world_cpu_vertices_.data() + start, vertices.data(), count * sizeof(WorldVertexData));
        const std::size_t end = start + count;
        for (u32 i = 0u; i < kMaxFramesInFlight; ++i) {
            world_vb_dirty_min_[i] = std::min(world_vb_dirty_min_[i], start);
            world_vb_dirty_max_[i] = std::max(world_vb_dirty_max_[i], end);
        }
        world_vb_dirty_mask_ = kAllFrameSlotsMask;
    }

    Result<bool> upload_skybox(const std::array<WorldTextureData, 6>& faces) override {
        @autoreleasepool {
            for (std::size_t i = 0; i < 6u; ++i) {
                ObjCPtr<id<MTLTexture>> tex = create_rgba8_texture(faces[i], false);
                if (!tex) {
                    return Error{"Failed to upload Metal skybox face texture."};
                }
                skybox_textures_[i] = std::move(tex);
            }
            has_skybox_ = true;
            return true;
        }
    }

    Result<bool> upload_sprites(const SpriteUploadData& sprites) override {
        @autoreleasepool {
            sprite_batches_.assign(sprites.batches.begin(), sprites.batches.end());
            sprite_textures_.clear();
            sprite_textures_.reserve(sprites.textures.size());

            for (const auto& t : sprites.textures) {
                ObjCPtr<id<MTLTexture>> tex = create_rgba8_texture(t, false);
                if (!tex) {
                    tex = fallback_white_tex_;
                }
                sprite_textures_.push_back(std::move(tex));
            }

            if (sprites.vertices.empty()) {
                sprite_vb_.reset();
                sprite_vertex_count_ = 0u;
                return true;
            }

            const NSUInteger byte_size = static_cast<NSUInteger>(sprites.vertices.size() * sizeof(SpriteVertexData));
            id<MTLBuffer> buf = [device_.get() newBufferWithBytes:sprites.vertices.data()
                                                           length:byte_size
                                                          options:MTLResourceStorageModeShared];
            if (buf == nil) {
                return Error{"Failed to allocate Metal sprite vertex buffer."};
            }
            sprite_vb_.reset(buf, true);
            sprite_vertex_count_ = static_cast<u32>(sprites.vertices.size());
            return true;
        }
    }

    void update_sprite_vertices(std::span<const SpriteVertexData> vertices) override {
        if (!sprite_vb_ || vertices.empty() || vertices.size() > static_cast<std::size_t>(sprite_vertex_count_)) {
            return;
        }
        void* dst = [sprite_vb_.get() contents];
        if (dst != nullptr) {
            std::memcpy(dst, vertices.data(), vertices.size() * sizeof(SpriteVertexData));
        }
    }

    Result<bool> upload_hud_font(const WorldTextureData& atlas) override {
        return upload_ui_texture(UiTextureSlot::Font, atlas);
    }

    Result<bool> upload_ui_texture(UiTextureSlot slot, const WorldTextureData& texture) override {
        const std::size_t idx = static_cast<std::size_t>(slot);
        if (idx >= static_cast<std::size_t>(UiTextureSlot::Count)) {
            return Error{"Invalid UI texture slot."};
        }
        if (texture.width == 0 || texture.height == 0 || texture.rgba8.empty()) {
            return Error{"Empty UI texture data."};
        }
        @autoreleasepool {
            ObjCPtr<id<MTLTexture>> tex = create_rgba8_texture(texture, false);
            if (!tex) {
                return Error{"Failed to upload Metal UI texture."};
            }
            ui_textures_[idx] = std::move(tex);
            return true;
        }
    }

    void update_hud_vertices(std::span<const HudVertexData> vertices) override {
        hud_cpu_vertices_.assign(vertices.begin(), vertices.end());
        hud_vertex_count_ = static_cast<u32>(hud_cpu_vertices_.size());
        hud_vb_dirty_mask_ = (hud_vertex_count_ > 0u) ? kAllFrameSlotsMask : 0u;
    }

    void update_hud_batches(std::span<const HudDrawBatch> batches) override {
        hud_batches_.assign(batches.begin(), batches.end());
    }

    Result<bool> upload_viewmodel(const ViewmodelUploadData& vm) override {
        if (vm.vertices.empty() || vm.indices.empty()) {
            has_viewmodel_ = false;
            vm_batches_.clear();
            vm_index_count_ = 0u;
            return true;
        }
        @autoreleasepool {
            wait_idle();

            vm_cpu_vertices_.assign(vm.vertices.begin(), vm.vertices.end());
            vm_batches_.assign(vm.batches.begin(), vm.batches.end());
            vm_vb_dirty_mask_ = kAllFrameSlotsMask;

            const NSUInteger ib_size = static_cast<NSUInteger>(vm.indices.size() * sizeof(u32));
            id<MTLBuffer> ib = [device_.get() newBufferWithBytes:vm.indices.data()
                                                          length:ib_size
                                                         options:MTLResourceStorageModeShared];
            if (ib == nil) {
                return Error{"Failed to allocate Metal viewmodel index buffer."};
            }
            vm_ib_.reset(ib, true);
            vm_index_count_ = static_cast<u32>(vm.indices.size());

            for (u32 slot = 0; slot < kMaxFramesInFlight; ++slot) {
                if (!ensure_buffer_capacity(
                        vm_vb_[slot],
                        vm_vb_capacity_[slot],
                        vm_cpu_vertices_.size() * sizeof(WorldVertexData)
                    )) {
                    return Error{"Failed to allocate Metal viewmodel vertex buffer."};
                }
            }

            vm_textures_.clear();
            vm_textures_.reserve(vm.textures.size());
            std::vector<PendingTextureUpload> upload_batch;
            upload_batch.reserve(vm.textures.size());
            for (const auto& t : vm.textures) {
                ObjCPtr<id<MTLTexture>> tex = create_rgba8_texture_deferred_mips(t, true, upload_batch);
                if (!tex) {
                    tex = fallback_white_tex_;
                }
                vm_textures_.push_back(std::move(tex));
            }
            flush_texture_uploads(upload_batch);

            has_viewmodel_ = true;
            return true;
        }
    }

    void update_viewmodel_vertices(std::span<const WorldVertexData> vertices) override {
        if (vertices.empty()) return;
        vm_cpu_vertices_.assign(vertices.begin(), vertices.end());
        vm_vb_dirty_mask_ = kAllFrameSlotsMask;
    }

    Result<bool> upload_dynamic_entity_textures(std::span<const WorldTextureData> textures) override {
        @autoreleasepool {
            dyn_ent_model_textures_.clear();
            dyn_ent_model_textures_.reserve(textures.size());
            std::vector<PendingTextureUpload> upload_batch;
            upload_batch.reserve(textures.size());
            for (const auto& t : textures) {
                ObjCPtr<id<MTLTexture>> tex = create_rgba8_texture_deferred_mips(t, true, upload_batch);
                if (!tex) {
                    tex = fallback_white_tex_;
                }
                dyn_ent_model_textures_.push_back(std::move(tex));
            }
            flush_texture_uploads(upload_batch);
            return true;
        }
    }

    void update_dynamic_entities(
        std::span<const WorldVertexData> vertices,
        std::span<const WorldBatchData> batches
    ) override {
        if (vertices.empty()) {
            dyn_ent_cpu_vertices_.clear();
            dyn_ent_batches_.clear();
            dyn_ent_vertex_count_ = 0u;
            dyn_ent_vb_dirty_mask_ = 0u;
            return;
        }
        dyn_ent_cpu_vertices_.assign(vertices.begin(), vertices.end());
        dyn_ent_batches_.assign(batches.begin(), batches.end());
        dyn_ent_vertex_count_ = static_cast<u32>(dyn_ent_cpu_vertices_.size());
        dyn_ent_vb_dirty_mask_ = kAllFrameSlotsMask;
    }

    void update_dynamic_sprites(std::span<const SpriteVertexData> vertices) override {
        if (vertices.empty()) {
            dyn_sprite_cpu_vertices_.clear();
            dyn_sprite_vertex_count_ = 0u;
            dyn_sprite_vb_dirty_mask_ = 0u;
            return;
        }
        dyn_sprite_cpu_vertices_.assign(vertices.begin(), vertices.end());
        dyn_sprite_vertex_count_ = static_cast<u32>(dyn_sprite_cpu_vertices_.size());
        dyn_sprite_vb_dirty_mask_ = kAllFrameSlotsMask;
    }

    void update_decals(std::span<const WorldVertexData> vertices) override {
        if (vertices.empty()) {
            decal_cpu_vertices_.clear();
            decal_vertex_count_ = 0u;
            decal_vb_dirty_mask_ = 0u;
            return;
        }
        decal_cpu_vertices_.assign(vertices.begin(), vertices.end());
        decal_vertex_count_ = static_cast<u32>(decal_cpu_vertices_.size());
        decal_vb_dirty_mask_ = kAllFrameSlotsMask;
    }

    Extent2D display_extent() const noexcept override { return display_extent_; }

    void set_vsync(bool enabled) override {
        vsync_enabled_ = enabled;
#if TARGET_OS_OSX
        if (metal_layer_) {
            CAMetalLayer* layer = metal_layer_.get();
            if ([layer respondsToSelector:@selector(setDisplaySyncEnabled:)]) {
                layer.displaySyncEnabled = vsync_enabled_ ? YES : NO;
            }
        }
#endif
    }

    bool vsync_enabled() const noexcept override { return vsync_enabled_; }

    void set_texture_filter(bool linear, f32 anisotropy) override {
        const f32 clamped_aniso = std::clamp(anisotropy, 1.0f, 16.0f);
        if (linear == texture_filter_linear_ && std::abs(clamped_aniso - texture_anisotropy_) < 0.01f) {
            return;
        }
        texture_filter_linear_ = linear;
        texture_anisotropy_ = clamped_aniso;
        @autoreleasepool {
            (void)rebuild_diffuse_sampler();
        }
    }

    bool texture_filter_linear() const noexcept override { return texture_filter_linear_; }
    f32 texture_anisotropy() const noexcept override { return texture_anisotropy_; }
    FrameStats last_frame_stats() const noexcept override { return last_frame_stats_; }

    void wait_idle() override {
        if (!command_queue_) return;
        @autoreleasepool {
            id<MTLCommandBuffer> cb = [command_queue_.get() commandBuffer];
            if (cb != nil) {
                [cb commit];
                [cb waitUntilCompleted];
            }
        }
    }

    bool render_demo_frame(const FrameInput& input) override {
        if (!metal_layer_) {
            last_frame_stats_ = {};
            return true;
        }

        dispatch_semaphore_wait(frame_semaphore_, DISPATCH_TIME_FOREVER);

        @autoreleasepool {
            CAMetalLayer* layer = metal_layer_.get();
            id<CAMetalDrawable> drawable = [layer nextDrawable];
            if (drawable == nil || drawable.texture == nil) {
                dispatch_semaphore_signal(frame_semaphore_);
                return true;
            }

            const u32 fb_w = static_cast<u32>(std::max<NSUInteger>(drawable.texture.width, 1u));
            const u32 fb_h = static_cast<u32>(std::max<NSUInteger>(drawable.texture.height, 1u));
            if (fb_w != display_extent_.width || fb_h != display_extent_.height) {
                display_extent_ = {fb_w, fb_h};
                depth_dirty_ = true;
            }
            if (depth_dirty_ || !depth_tex_ ||
                depth_tex_.get().width != fb_w || depth_tex_.get().height != fb_h) {
                ensure_depth_texture(fb_w, fb_h);
            }
            if (!depth_tex_) {
                dispatch_semaphore_signal(frame_semaphore_);
                return false;
            }

            const u32 slot = frame_slot_;
            frame_slot_ = (frame_slot_ + 1u) % kMaxFramesInFlight;
            sync_frame_buffers(slot);

            id<MTLCommandBuffer> cmd_buf = [command_queue_.get() commandBuffer];
            if (cmd_buf == nil) {
                dispatch_semaphore_signal(frame_semaphore_);
                return false;
            }

            dispatch_semaphore_t sem = frame_semaphore_;
            [cmd_buf addCompletedHandler:^(id<MTLCommandBuffer> _Nonnull) {
                dispatch_semaphore_signal(sem);
            }];

            FrameStats stats{};

            const f32 disp_w = static_cast<f32>(fb_w);
            const f32 disp_h = static_cast<f32>(fb_h);
            const f32 aspect = disp_w / disp_h;
            const MTLViewport viewport{0.0, 0.0, static_cast<double>(fb_w), static_cast<double>(fb_h), 0.0, 1.0};
            const MTLScissorRect scissor{0u, 0u, static_cast<NSUInteger>(fb_w), static_cast<NSUInteger>(fb_h)};

            const f32 hfov_43_rad = std::clamp(input.fov_degrees, 50.0f, 130.0f) * math::kPi / 180.0f;
            const f32 fov_y_rad = 2.0f * std::atan(std::tan(hfov_43_rad * 0.5f) * 0.75f);

            // =========================================================================
            // Render Pass 1: 3D World, Dynamic Entities, Skybox, Translucent, Decals, Sprites
            // =========================================================================
            MTLRenderPassDescriptor* rp1 = [MTLRenderPassDescriptor renderPassDescriptor];
            rp1.colorAttachments[0].texture = drawable.texture;
            rp1.colorAttachments[0].loadAction = MTLLoadActionClear;
            rp1.colorAttachments[0].storeAction = MTLStoreActionStore;
            rp1.colorAttachments[0].clearColor = has_world_
                ? MTLClearColorMake(0.14, 0.19, 0.27, 1.0)
                : MTLClearColorMake(0.05, 0.06, 0.08, 1.0);
            rp1.depthAttachment.texture = depth_tex_.get();
            rp1.depthAttachment.loadAction = MTLLoadActionClear;
            rp1.depthAttachment.storeAction = MTLStoreActionDontCare;
            rp1.depthAttachment.clearDepth = 1.0;

            id<MTLRenderCommandEncoder> enc = [cmd_buf renderCommandEncoderWithDescriptor:rp1];
            if (enc == nil) {
                dispatch_semaphore_signal(frame_semaphore_);
                return false;
            }
            [enc setViewport:viewport];
            [enc setScissorRect:scissor];
            [enc setFrontFacingWinding:MTLWindingCounterClockwise];

            if (has_world_ && world_opaque_pso_ && world_vb_[slot] && world_ib_[slot]) {
                const math::Mat4 proj = perspective_metal(fov_y_rad, aspect, 4.0f, 16384.0f);
                const f32 pitch = std::clamp(input.camera_pitch, -1.52f, 1.52f);
                const Vec3 forward{
                    std::cos(pitch) * std::sin(input.camera_yaw),
                    std::sin(pitch),
                    -std::cos(pitch) * std::cos(input.camera_yaw)
                };
                const Vec3 eye = input.camera_position;
                const Vec3 target{eye.x + forward.x, eye.y + forward.y, eye.z + forward.z};
                const math::Mat4 view = math::look_at(eye, target, {0.0f, 1.0f, 0.0f});
                const math::Mat4 vp = math::multiply(proj, view);

                const bool draw_skybox = has_skybox_ && input.enable_skybox && static_cast<bool>(skybox_pso_);

                BspUniforms pc{};
                std::memcpy(pc.view_proj, vp.m.data(), sizeof(pc.view_proj));
                pc.params[0] = input.overbright_scale;
                pc.params[1] = input.fullbright_mode ? 1.0f : 0.0f;
                pc.params[2] = input.time_seconds;
                pc.params[3] = input.flashlight_on ? 1.0f : 0.0f;
                std::memcpy(pc.lightstyles, input.lightstyles.data(), sizeof(pc.lightstyles));

                id<MTLTexture> lm_tex = world_lightmap_tex_ ? world_lightmap_tex_.get() : fallback_white_tex_.get();

                [enc setDepthStencilState:ds_less_write_.get()];
                [enc setCullMode:MTLCullModeBack];
                [enc setVertexBuffer:world_vb_[slot].get() offset:0 atIndex:0];
                [enc setVertexBytes:&pc length:sizeof(pc) atIndex:1];
                [enc setFragmentBytes:&pc length:sizeof(pc) atIndex:1];
                [enc setFragmentTexture:lm_tex atIndex:1];
                [enc setFragmentSamplerState:diffuse_sampler_.get() atIndex:0];
                [enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:1];

                const std::size_t max_indices = world_cpu_indices_.size();
                auto draw_mtl_world = [&](bool want_masked, id<MTLRenderPipelineState> pso) {
                    if (pso == nil) return;
                    bool bound = false;
                    for (const auto& batch : world_batches_) {
                        if (batch.blend_mode != 0u || batch.alpha_masked != want_masked) continue;
                        if (draw_skybox && batch.is_sky) continue;
                        if (batch.texture_index >= world_textures_.size()) continue;
                        if (batch.index_count == 0u ||
                            batch.first_index > max_indices ||
                            batch.index_count > max_indices - batch.first_index) {
                            continue;
                        }
                        if (!bound) {
                            [enc setRenderPipelineState:pso];
                            bound = true;
                        }
                        [enc setFragmentTexture:world_textures_[batch.texture_index].get() atIndex:0];
                        [enc drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                        indexCount:batch.index_count
                                         indexType:MTLIndexTypeUInt32
                                       indexBuffer:world_ib_[slot].get()
                                 indexBufferOffset:static_cast<NSUInteger>(batch.first_index) * sizeof(u32)];
                        ++stats.draw_calls;
                        ++stats.world_batches;
                        stats.triangles += batch.index_count / 3u;
                    }
                };
                draw_mtl_world(false, world_opaque_pso_.get());
                draw_mtl_world(true, world_alphatest_pso_ ? world_alphatest_pso_.get() : world_opaque_pso_.get());

                const bool has_dyn_ents = (dyn_ent_vertex_count_ > 0u && static_cast<bool>(dyn_ent_vb_[slot]));
                if (has_dyn_ents) {
                    [enc setCullMode:MTLCullModeNone];
                    [enc setDepthStencilState:ds_less_write_.get()];
                    [enc setVertexBuffer:dyn_ent_vb_[slot].get() offset:0 atIndex:0];
                    [enc setVertexBytes:&pc length:sizeof(pc) atIndex:1];
                    [enc setFragmentBytes:&pc length:sizeof(pc) atIndex:1];
                    [enc setFragmentTexture:fallback_white_tex_.get() atIndex:1];
                    [enc setFragmentSamplerState:diffuse_sampler_.get() atIndex:0];
                    [enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:1];

                    if (!dyn_ent_batches_.empty()) {
                        u8 bound_masked = 255u;
                        for (const auto& db : dyn_ent_batches_) {
                            if (db.blend_mode != 0u) continue;
                            if (db.index_count == 0u ||
                                db.first_index > dyn_ent_vertex_count_ ||
                                db.index_count > dyn_ent_vertex_count_ - db.first_index) {
                                continue;
                            }
                            id<MTLTexture> tex = nil;
                            if (db.texture_index == 0xFFFFFFFFu) {
                                tex = dyn_ent_fallback_tex_.get();
                            } else if (db.texture_index < dyn_ent_model_textures_.size()) {
                                tex = dyn_ent_model_textures_[db.texture_index].get();
                            } else {
                                continue;
                            }
                            const u8 want_m = (db.alpha_masked && world_alphatest_pso_) ? 1u : 0u;
                            if (want_m != bound_masked) {
                                [enc setRenderPipelineState:(want_m ? world_alphatest_pso_.get() : world_opaque_pso_.get())];
                                bound_masked = want_m;
                            }
                            [enc setFragmentTexture:tex atIndex:0];
                            [enc drawPrimitives:MTLPrimitiveTypeTriangle
                                    vertexStart:db.first_index
                                    vertexCount:db.index_count];
                            ++stats.draw_calls;
                            ++stats.dyn_batches;
                            stats.triangles += db.index_count / 3u;
                        }
                    } else {
                        [enc setRenderPipelineState:world_opaque_pso_.get()];
                        [enc setFragmentTexture:dyn_ent_fallback_tex_.get() atIndex:0];
                        [enc drawPrimitives:MTLPrimitiveTypeTriangle
                                vertexStart:0u
                                vertexCount:dyn_ent_vertex_count_];
                        ++stats.draw_calls;
                        ++stats.dyn_batches;
                        stats.triangles += dyn_ent_vertex_count_ / 3u;
                    }
                }

                if (draw_skybox && skybox_vb_) {
                    math::Mat4 view_rot = view;
                    view_rot.at(3, 0) = 0.0f;
                    view_rot.at(3, 1) = 0.0f;
                    view_rot.at(3, 2) = 0.0f;
                    const math::Mat4 sky_vp = math::multiply(proj, view_rot);

                    SkyboxUniforms spc{};
                    std::memcpy(spc.view_proj_rot, sky_vp.m.data(), sizeof(spc.view_proj_rot));

                    [enc setRenderPipelineState:skybox_pso_.get()];
                    [enc setDepthStencilState:ds_lequal_nowrite_.get()];
                    [enc setCullMode:MTLCullModeNone];
                    [enc setVertexBuffer:skybox_vb_.get() offset:0 atIndex:0];
                    [enc setVertexBytes:&spc length:sizeof(spc) atIndex:1];
                    [enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:0];

                    for (u32 face = 0u; face < 6u; ++face) {
                        if (!skybox_textures_[face]) continue;
                        [enc setFragmentTexture:skybox_textures_[face].get() atIndex:0];
                        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:face * 6u vertexCount:6u];
                        ++stats.draw_calls;
                        stats.triangles += 2u;
                    }
                }

                if (world_alpha_pso_ && world_additive_pso_) {
                    const auto trans_order = sort_translucent_back_to_front(eye, world_batches_);
                    if (!trans_order.alpha_indices.empty() || !trans_order.additive_indices.empty()) {
                        BspUniforms trans_pc = pc;
                        trans_pc.params[1] = (input.fullbright_mode ? 1.0f : 0.0f) + (input.flashlight_on ? 2.0f : 0.0f);

                        [enc setDepthStencilState:ds_less_nowrite_.get()];
                        [enc setCullMode:MTLCullModeNone];
                        [enc setVertexBuffer:world_vb_[slot].get() offset:0 atIndex:0];
                        [enc setFragmentTexture:lm_tex atIndex:1];
                        [enc setFragmentSamplerState:diffuse_sampler_.get() atIndex:0];
                        [enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:1];

                        if (!trans_order.alpha_indices.empty()) {
                            [enc setRenderPipelineState:world_alpha_pso_.get()];
                            for (const std::size_t bi : trans_order.alpha_indices) {
                                const auto& batch = world_batches_[bi];
                                if (batch.texture_index >= world_textures_.size()) continue;
                                if (batch.index_count == 0u ||
                                    batch.first_index > max_indices ||
                                    batch.index_count > max_indices - batch.first_index) {
                                    continue;
                                }
                                trans_pc.params[3] = batch.alpha;
                                [enc setVertexBytes:&trans_pc length:sizeof(trans_pc) atIndex:1];
                                [enc setFragmentBytes:&trans_pc length:sizeof(trans_pc) atIndex:1];
                                [enc setFragmentTexture:world_textures_[batch.texture_index].get() atIndex:0];
                                [enc drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                                indexCount:batch.index_count
                                                 indexType:MTLIndexTypeUInt32
                                               indexBuffer:world_ib_[slot].get()
                                         indexBufferOffset:static_cast<NSUInteger>(batch.first_index) * sizeof(u32)];
                                ++stats.draw_calls;
                                ++stats.world_batches;
                                stats.triangles += batch.index_count / 3u;
                            }
                        }

                        if (!trans_order.additive_indices.empty()) {
                            [enc setRenderPipelineState:world_additive_pso_.get()];
                            for (const std::size_t bi : trans_order.additive_indices) {
                                const auto& batch = world_batches_[bi];
                                if (batch.texture_index >= world_textures_.size()) continue;
                                if (batch.index_count == 0u ||
                                    batch.first_index > max_indices ||
                                    batch.index_count > max_indices - batch.first_index) {
                                    continue;
                                }
                                trans_pc.params[3] = batch.alpha;
                                [enc setVertexBytes:&trans_pc length:sizeof(trans_pc) atIndex:1];
                                [enc setFragmentBytes:&trans_pc length:sizeof(trans_pc) atIndex:1];
                                [enc setFragmentTexture:world_textures_[batch.texture_index].get() atIndex:0];
                                [enc drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                                indexCount:batch.index_count
                                                 indexType:MTLIndexTypeUInt32
                                               indexBuffer:world_ib_[slot].get()
                                         indexBufferOffset:static_cast<NSUInteger>(batch.first_index) * sizeof(u32)];
                                ++stats.draw_calls;
                                ++stats.world_batches;
                                stats.triangles += batch.index_count / 3u;
                            }
                        }
                    }

                    if (has_dyn_ents && !dyn_ent_batches_.empty()) {
                        const auto dyn_trans = sort_translucent_back_to_front(eye, dyn_ent_batches_);
                        if (!dyn_trans.alpha_indices.empty() || !dyn_trans.additive_indices.empty()) {
                            BspUniforms dyn_pc = pc;
                            dyn_pc.params[1] = (input.fullbright_mode ? 1.0f : 0.0f) + (input.flashlight_on ? 2.0f : 0.0f);
                            [enc setDepthStencilState:ds_less_nowrite_.get()];
                            [enc setCullMode:MTLCullModeNone];
                            [enc setVertexBuffer:dyn_ent_vb_[slot].get() offset:0 atIndex:0];
                            [enc setFragmentTexture:fallback_white_tex_.get() atIndex:1];
                            [enc setFragmentSamplerState:diffuse_sampler_.get() atIndex:0];
                            [enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:1];

                            auto draw_mtl_dyn_blended = [&](const std::vector<std::size_t>& order, id<MTLRenderPipelineState> pso) {
                                if (order.empty() || pso == nil) return;
                                [enc setRenderPipelineState:pso];
                                for (const std::size_t bi : order) {
                                    const auto& db = dyn_ent_batches_[bi];
                                    if (db.index_count == 0u ||
                                        db.first_index > dyn_ent_vertex_count_ ||
                                        db.index_count > dyn_ent_vertex_count_ - db.first_index) {
                                        continue;
                                    }
                                    id<MTLTexture> tex = nil;
                                    if (db.texture_index == 0xFFFFFFFFu) {
                                        tex = dyn_ent_fallback_tex_.get();
                                    } else if (db.texture_index < dyn_ent_model_textures_.size()) {
                                        tex = dyn_ent_model_textures_[db.texture_index].get();
                                    } else {
                                        continue;
                                    }
                                    dyn_pc.params[3] = db.alpha;
                                    [enc setVertexBytes:&dyn_pc length:sizeof(dyn_pc) atIndex:1];
                                    [enc setFragmentBytes:&dyn_pc length:sizeof(dyn_pc) atIndex:1];
                                    [enc setFragmentTexture:tex atIndex:0];
                                    [enc drawPrimitives:MTLPrimitiveTypeTriangle
                                            vertexStart:db.first_index
                                            vertexCount:db.index_count];
                                    ++stats.draw_calls;
                                    ++stats.dyn_batches;
                                    stats.triangles += db.index_count / 3u;
                                }
                            };
                            draw_mtl_dyn_blended(dyn_trans.alpha_indices, world_alpha_pso_.get());
                            draw_mtl_dyn_blended(dyn_trans.additive_indices, world_additive_pso_.get());
                        }
                    }
                }

                // Pass 2.75: Oriented Bullet Impact Decals
                if (decal_vertex_count_ > 0u && decal_vb_[slot] && world_alpha_pso_) {
                    BspUniforms decal_pc = pc;
                    decal_pc.params[0] = 1.0f;
                    decal_pc.params[1] = (input.fullbright_mode ? 1.0f : 0.0f) + (input.flashlight_on ? 2.0f : 0.0f);
                    decal_pc.params[3] = 1.0f;

                    [enc setRenderPipelineState:world_alpha_pso_.get()];
                    [enc setDepthStencilState:ds_less_nowrite_.get()];
                    [enc setCullMode:MTLCullModeNone];
                    [enc setVertexBuffer:decal_vb_[slot].get() offset:0 atIndex:0];
                    [enc setVertexBytes:&decal_pc length:sizeof(decal_pc) atIndex:1];
                    [enc setFragmentBytes:&decal_pc length:sizeof(decal_pc) atIndex:1];
                    [enc setFragmentTexture:decal_tex_.get() atIndex:0];
                    [enc setFragmentTexture:fallback_white_tex_.get() atIndex:1];
                    [enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:0];
                    [enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:1];
                    [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0u vertexCount:decal_vertex_count_];
                    ++stats.draw_calls;
                    stats.triangles += decal_vertex_count_ / 3u;
                }

                // Pass 3: Camera-Facing Billboard Sprites + Dynamic Impact Sparks
                const bool has_static_sprites = !sprite_batches_.empty() && static_cast<bool>(sprite_vb_);
                const bool has_dyn_sprites = dyn_sprite_vertex_count_ > 0u && static_cast<bool>(dyn_sprite_vb_[slot]);
                if ((has_static_sprites || has_dyn_sprites) && sprite_additive_pso_ && sprite_alpha_pso_) {
                    const Vec3 cam_right = math::normalize(math::cross(forward, {0.0f, 1.0f, 0.0f}));
                    const Vec3 cam_up = math::normalize(math::cross(cam_right, forward));

                    SpriteUniforms spc{};
                    std::memcpy(spc.view_proj, vp.m.data(), sizeof(spc.view_proj));
                    spc.cam_right[0] = cam_right.x; spc.cam_right[1] = cam_right.y; spc.cam_right[2] = cam_right.z;
                    spc.cam_up[0] = cam_up.x;       spc.cam_up[1] = cam_up.y;       spc.cam_up[2] = cam_up.z;

                    [enc setDepthStencilState:ds_less_nowrite_.get()];
                    [enc setCullMode:MTLCullModeNone];
                    [enc setVertexBytes:&spc length:sizeof(spc) atIndex:1];
                    [enc setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:0];

                    if (has_static_sprites) {
                        [enc setVertexBuffer:sprite_vb_.get() offset:0 atIndex:0];
                        for (const auto& sb : sprite_batches_) {
                            if (sb.texture_index >= sprite_textures_.size()) continue;
                            if (sb.vertex_count == 0u || sb.first_vertex + sb.vertex_count > sprite_vertex_count_) {
                                continue;
                            }
                            [enc setRenderPipelineState:(sb.additive ? sprite_additive_pso_.get() : sprite_alpha_pso_.get())];
                            [enc setFragmentTexture:sprite_textures_[sb.texture_index].get() atIndex:0];
                            [enc drawPrimitives:MTLPrimitiveTypeTriangle
                                    vertexStart:sb.first_vertex
                                    vertexCount:sb.vertex_count];
                            ++stats.draw_calls;
                            stats.triangles += sb.vertex_count / 3u;
                        }
                    }

                    if (has_dyn_sprites) {
                        [enc setRenderPipelineState:sprite_additive_pso_.get()];
                        [enc setVertexBuffer:dyn_sprite_vb_[slot].get() offset:0 atIndex:0];
                        [enc setFragmentTexture:dyn_sprite_glow_tex_.get() atIndex:0];
                        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0u vertexCount:dyn_sprite_vertex_count_];
                        ++stats.draw_calls;
                        stats.triangles += dyn_sprite_vertex_count_ / 3u;
                    }
                }
            }

            [enc endEncoding];

            // =========================================================================
            // Render Pass 2: Cleared-Depth 3D Viewmodels + 2D Multi-Texture HUD / VGUI2
            // =========================================================================
            const bool want_viewmodel = has_world_ && input.draw_viewmodel && has_viewmodel_ &&
                                        !vm_batches_.empty() && static_cast<bool>(vm_vb_[slot]) &&
                                        static_cast<bool>(vm_ib_);
            const bool want_hud = hud_vertex_count_ > 0u && static_cast<bool>(hud_vb_[slot]) &&
                                  static_cast<bool>(hud_alpha_pso_);

            if (want_viewmodel || want_hud) {
                MTLRenderPassDescriptor* rp2 = [MTLRenderPassDescriptor renderPassDescriptor];
                rp2.colorAttachments[0].texture = drawable.texture;
                rp2.colorAttachments[0].loadAction = MTLLoadActionLoad;
                rp2.colorAttachments[0].storeAction = MTLStoreActionStore;
                rp2.depthAttachment.texture = depth_tex_.get();
                rp2.depthAttachment.loadAction = MTLLoadActionClear;
                rp2.depthAttachment.storeAction = MTLStoreActionDontCare;
                rp2.depthAttachment.clearDepth = 1.0;

                id<MTLRenderCommandEncoder> enc2 = [cmd_buf renderCommandEncoderWithDescriptor:rp2];
                if (enc2 != nil) {
                [enc2 setViewport:viewport];
                [enc2 setScissorRect:scissor];
                [enc2 setFrontFacingWinding:MTLWindingCounterClockwise];

                // Pass 3.5: First-Person 3D Weapon Viewmodel (Cleared Depth)
                if (want_viewmodel) {
                    const f32 clamped_fov = std::clamp(input.viewmodel_fov_degrees, 30.0f, 120.0f);
                    const f32 vm_fov_y = clamped_fov * math::kPi / 180.0f;
                    const math::Mat4 vm_proj = perspective_metal(vm_fov_y, aspect, 0.5f, 512.0f);
                    const f32 sc = std::clamp(input.viewmodel_scale, 0.05f, 5.0f);
                    math::Mat4 vm_scale_m{};
                    vm_scale_m.at(0, 0) = sc;
                    vm_scale_m.at(1, 1) = sc;
                    vm_scale_m.at(2, 2) = sc;
                    const math::Mat4 vm_rot = math::multiply(
                        math::rotate_z(input.viewmodel_euler_radians.z),
                        math::multiply(
                            math::rotate_y(input.viewmodel_euler_radians.y),
                            math::rotate_x(input.viewmodel_euler_radians.x + input.viewmodel_pitch_kick)
                        )
                    );
                    const math::Mat4 vm_model = math::multiply(
                        math::translate(input.viewmodel_offset),
                        math::multiply(vm_rot, vm_scale_m)
                    );
                    const math::Mat4 vm_mvp = math::multiply(vm_proj, vm_model);

                    BspUniforms vmpc{};
                    std::memcpy(vmpc.view_proj, vm_mvp.m.data(), sizeof(vmpc.view_proj));
                    vmpc.params[0] = 1.0f;
                    vmpc.params[1] = 0.0f;
                    vmpc.params[2] = input.time_seconds;
                    vmpc.params[3] = input.muzzle_flash ? -1.0f : 0.0f;
                    std::memcpy(vmpc.lightstyles, input.lightstyles.data(), sizeof(vmpc.lightstyles));

                    [enc2 setCullMode:MTLCullModeNone];
                    [enc2 setVertexBuffer:vm_vb_[slot].get() offset:0 atIndex:0];
                    [enc2 setFragmentTexture:fallback_white_tex_.get() atIndex:1];
                    [enc2 setFragmentSamplerState:diffuse_sampler_.get() atIndex:0];
                    [enc2 setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:1];

                    u8 bound_vm_mode = 255u;
                    f32 last_vm_w = 0.0f;
                    bool vm_pc_pushed = false;
                    const f32 opaque_vm_w = input.muzzle_flash ? -1.0f : 0.0f;

                    for (const auto& vb : vm_batches_) {
                        if (vb.texture_index >= vm_textures_.size() ||
                            vb.index_count == 0u ||
                            vb.first_index > vm_index_count_ ||
                            vb.index_count > vm_index_count_ - vb.first_index) continue;
                        u8 target_mode = (vb.alpha_masked && world_alphatest_pso_) ? 3u : 0u;
                        f32 target_w = opaque_vm_w;
                        if (vb.blend_mode == 1u && world_alpha_pso_) {
                            target_mode = 1u;
                            target_w = vb.alpha;
                        } else if (vb.blend_mode == 2u && world_additive_pso_) {
                            target_mode = 2u;
                            target_w = vb.alpha;
                        }

                        if (target_mode != bound_vm_mode) {
                            if (target_mode == 1u) {
                                [enc2 setRenderPipelineState:world_alpha_pso_.get()];
                                [enc2 setDepthStencilState:ds_less_nowrite_.get()];
                            } else if (target_mode == 2u) {
                                [enc2 setRenderPipelineState:world_additive_pso_.get()];
                                [enc2 setDepthStencilState:ds_less_nowrite_.get()];
                            } else if (target_mode == 3u) {
                                [enc2 setRenderPipelineState:world_alphatest_pso_.get()];
                                [enc2 setDepthStencilState:ds_less_write_.get()];
                            } else {
                                [enc2 setRenderPipelineState:world_opaque_pso_.get()];
                                [enc2 setDepthStencilState:ds_less_write_.get()];
                            }
                            bound_vm_mode = target_mode;
                        }

                        if (!vm_pc_pushed || target_w != last_vm_w) {
                            vmpc.params[3] = target_w;
                            [enc2 setVertexBytes:&vmpc length:sizeof(vmpc) atIndex:1];
                            [enc2 setFragmentBytes:&vmpc length:sizeof(vmpc) atIndex:1];
                            last_vm_w = target_w;
                            vm_pc_pushed = true;
                        }

                        [enc2 setFragmentTexture:vm_textures_[vb.texture_index].get() atIndex:0];
                        [enc2 drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                         indexCount:vb.index_count
                                          indexType:MTLIndexTypeUInt32
                                        indexBuffer:vm_ib_.get()
                                  indexBufferOffset:static_cast<NSUInteger>(vb.first_index) * sizeof(u32)];
                        ++stats.draw_calls;
                        stats.triangles += vb.index_count / 3u;
                    }
                }

                // Pass 4: 2D Orthographic HUD & Multi-Texture VGUI2 Overlay
                if (want_hud) {
                    math::Mat4 ortho{};
                    ortho.m.fill(0.0f);
                    ortho.at(0, 0) = 2.0f / disp_w;
                    ortho.at(1, 1) = -2.0f / disp_h; // Top-left (0,0) -> Metal NDC (-1,+1)
                    ortho.at(2, 2) = 1.0f;
                    ortho.at(3, 0) = -1.0f;
                    ortho.at(3, 1) = 1.0f;
                    ortho.at(3, 3) = 1.0f;

                    HudUniforms hpc{};
                    std::memcpy(hpc.ortho, ortho.m.data(), sizeof(hpc.ortho));

                    [enc2 setDepthStencilState:ds_always_nowrite_.get()];
                    [enc2 setCullMode:MTLCullModeNone];
                    [enc2 setVertexBuffer:hud_vb_[slot].get() offset:0 atIndex:0];
                    [enc2 setVertexBytes:&hpc length:sizeof(hpc) atIndex:1];
                    [enc2 setFragmentSamplerState:clamp_linear_sampler_.get() atIndex:0];

                    id<MTLTexture> default_ui = ui_textures_[0] ? ui_textures_[0].get() : fallback_white_tex_.get();
                    if (hud_batches_.empty()) {
                        [enc2 setRenderPipelineState:hud_alpha_pso_.get()];
                        [enc2 setFragmentTexture:default_ui atIndex:0];
                        [enc2 drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0u vertexCount:hud_vertex_count_];
                        ++stats.draw_calls;
                        stats.triangles += hud_vertex_count_ / 3u;
                    } else {
                        int bound_additive = -1;
                        id<MTLTexture> bound_tex = nil;
                        for (const auto& batch : hud_batches_) {
                            if (batch.first_vertex >= hud_vertex_count_ || batch.vertex_count == 0u) {
                                continue;
                            }
                            const u32 count = std::min(batch.vertex_count, hud_vertex_count_ - batch.first_vertex);
                            if (count == 0u) continue;

                            const int want_add = (batch.additive && static_cast<bool>(hud_additive_pso_)) ? 1 : 0;
                            if (want_add != bound_additive) {
                                [enc2 setRenderPipelineState:(want_add ? hud_additive_pso_.get() : hud_alpha_pso_.get())];
                                bound_additive = want_add;
                            }

                            const std::size_t slot_idx = static_cast<std::size_t>(batch.texture);
                            id<MTLTexture> tex = (slot_idx < static_cast<std::size_t>(UiTextureSlot::Count) && ui_textures_[slot_idx])
                                ? ui_textures_[slot_idx].get()
                                : default_ui;
                            if (tex != bound_tex) {
                                [enc2 setFragmentTexture:tex atIndex:0];
                                bound_tex = tex;
                            }

                            [enc2 drawPrimitives:MTLPrimitiveTypeTriangle
                                     vertexStart:batch.first_vertex
                                     vertexCount:count];
                            ++stats.draw_calls;
                            stats.triangles += count / 3u;
                        }
                    }
                }

                [enc2 endEncoding];
                }
            }

            [cmd_buf presentDrawable:drawable];
            [cmd_buf commit];

            last_frame_stats_ = stats;
            return true;
        }
    }

private:
    bool create_samplers() {
        if (!rebuild_diffuse_sampler()) {
            return false;
        }

        MTLSamplerDescriptor* sd = [[MTLSamplerDescriptor alloc] init];
        sd.minFilter = MTLSamplerMinMagFilterLinear;
        sd.magFilter = MTLSamplerMinMagFilterLinear;
        sd.mipFilter = MTLSamplerMipFilterNotMipmapped;
        sd.sAddressMode = MTLSamplerAddressModeClampToEdge;
        sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
        sd.maxAnisotropy = 1;
        id<MTLSamplerState> clamp_samp = [device_.get() newSamplerStateWithDescriptor:sd];
#if !__has_feature(objc_arc)
        [sd release];
#endif
        if (clamp_samp == nil) {
            return false;
        }
        clamp_linear_sampler_.reset(clamp_samp, true);
        return true;
    }

    bool rebuild_diffuse_sampler() {
        MTLSamplerDescriptor* sd = [[MTLSamplerDescriptor alloc] init];
        sd.minFilter = texture_filter_linear_ ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
        sd.magFilter = texture_filter_linear_ ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
        sd.mipFilter = texture_filter_linear_ ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest;
        sd.sAddressMode = MTLSamplerAddressModeRepeat;
        sd.tAddressMode = MTLSamplerAddressModeRepeat;
        const int aniso = std::clamp(static_cast<int>(std::lround(texture_anisotropy_)), 1, 16);
        sd.maxAnisotropy = static_cast<NSUInteger>(aniso);
        id<MTLSamplerState> samp = [device_.get() newSamplerStateWithDescriptor:sd];
#if !__has_feature(objc_arc)
        [sd release];
#endif
        if (samp == nil) {
            return false;
        }
        diffuse_sampler_.reset(samp, true);
        return true;
    }

    bool create_pipelines_and_depth_states() {
        NSMutableString* msl = [NSMutableString stringWithUTF8String:kMslHeaderAndWorld];
        [msl appendString:[NSString stringWithUTF8String:kMslWorldFrag]];
        [msl appendString:[NSString stringWithUTF8String:kMslWorldAlphaTestFrag]];
        [msl appendString:[NSString stringWithUTF8String:kMslTranslucentSkyboxSpriteHud]];
        [msl appendString:[NSString stringWithUTF8String:kMslSkyboxSpriteHud]];

        MTLCompileOptions* opts = [[MTLCompileOptions alloc] init];
        NSError* err = nil;
        id<MTLLibrary> lib = [device_.get() newLibraryWithSource:msl options:opts error:&err];
#if !__has_feature(objc_arc)
        [opts release];
#endif
        if (lib == nil) {
            std::string msg = "MSL compilation failed";
            if (err != nil && err.localizedDescription != nil) {
                msg += ": ";
                msg += [err.localizedDescription UTF8String];
            }
            core::log_error("RHI/Metal", msg);
            return false;
        }
        ObjCPtr<id<MTLLibrary>> library(lib, true);

        auto load_fn = [&](NSString* name) -> ObjCPtr<id<MTLFunction>> {
            id<MTLFunction> fn = [library.get() newFunctionWithName:name];
            return ObjCPtr<id<MTLFunction>>(fn, true);
        };

        auto bsp_vs = load_fn(@"bsp_world_vert");
        auto bsp_fs = load_fn(@"bsp_world_frag");
        auto bsp_alphatest_fs = load_fn(@"bsp_world_alphatest_frag");
        auto bsp_trans_fs = load_fn(@"bsp_translucent_frag");
        auto sky_vs = load_fn(@"skybox_vert");
        auto sky_fs = load_fn(@"skybox_frag");
        auto spr_vs = load_fn(@"sprite_vert");
        auto spr_fs = load_fn(@"sprite_frag");
        auto hud_vs = load_fn(@"hud_vert");
        auto hud_fs = load_fn(@"hud_frag");

        if (!bsp_vs || !bsp_fs || !bsp_alphatest_fs || !bsp_trans_fs || !sky_vs || !sky_fs ||
            !spr_vs || !spr_fs || !hud_vs || !hud_fs) {
            core::log_error("RHI/Metal", "Missing one or more required MSL shader entry points.");
            return false;
        }

        // World vertex descriptor (WorldVertexData: 44 bytes)
        MTLVertexDescriptor* world_vd = [MTLVertexDescriptor vertexDescriptor];
        world_vd.attributes[0].format = MTLVertexFormatFloat3;
        world_vd.attributes[0].offset = offsetof(WorldVertexData, pos);
        world_vd.attributes[0].bufferIndex = 0;
        world_vd.attributes[1].format = MTLVertexFormatFloat3;
        world_vd.attributes[1].offset = offsetof(WorldVertexData, normal);
        world_vd.attributes[1].bufferIndex = 0;
        world_vd.attributes[2].format = MTLVertexFormatFloat2;
        world_vd.attributes[2].offset = offsetof(WorldVertexData, uv);
        world_vd.attributes[2].bufferIndex = 0;
        world_vd.attributes[3].format = MTLVertexFormatFloat2;
        world_vd.attributes[3].offset = offsetof(WorldVertexData, lm_uv);
        world_vd.attributes[3].bufferIndex = 0;
        world_vd.attributes[4].format = MTLVertexFormatFloat;
        world_vd.attributes[4].offset = offsetof(WorldVertexData, flags);
        world_vd.attributes[4].bufferIndex = 0;
        world_vd.layouts[0].stride = sizeof(WorldVertexData);

        // Skybox vertex descriptor (SkyboxVertex: 20 bytes)
        MTLVertexDescriptor* sky_vd = [MTLVertexDescriptor vertexDescriptor];
        sky_vd.attributes[0].format = MTLVertexFormatFloat3;
        sky_vd.attributes[0].offset = offsetof(SkyboxVertex, pos);
        sky_vd.attributes[0].bufferIndex = 0;
        sky_vd.attributes[1].format = MTLVertexFormatFloat2;
        sky_vd.attributes[1].offset = offsetof(SkyboxVertex, uv);
        sky_vd.attributes[1].bufferIndex = 0;
        sky_vd.layouts[0].stride = sizeof(SkyboxVertex);

        // Sprite vertex descriptor (SpriteVertexData: 44 bytes)
        MTLVertexDescriptor* spr_vd = [MTLVertexDescriptor vertexDescriptor];
        spr_vd.attributes[0].format = MTLVertexFormatFloat3;
        spr_vd.attributes[0].offset = offsetof(SpriteVertexData, center);
        spr_vd.attributes[0].bufferIndex = 0;
        spr_vd.attributes[1].format = MTLVertexFormatFloat2;
        spr_vd.attributes[1].offset = offsetof(SpriteVertexData, corner);
        spr_vd.attributes[1].bufferIndex = 0;
        spr_vd.attributes[2].format = MTLVertexFormatFloat2;
        spr_vd.attributes[2].offset = offsetof(SpriteVertexData, uv);
        spr_vd.attributes[2].bufferIndex = 0;
        spr_vd.attributes[3].format = MTLVertexFormatFloat4;
        spr_vd.attributes[3].offset = offsetof(SpriteVertexData, color);
        spr_vd.attributes[3].bufferIndex = 0;
        spr_vd.layouts[0].stride = sizeof(SpriteVertexData);

        // HUD vertex descriptor (HudVertexData: 32 bytes)
        MTLVertexDescriptor* hud_vd = [MTLVertexDescriptor vertexDescriptor];
        hud_vd.attributes[0].format = MTLVertexFormatFloat2;
        hud_vd.attributes[0].offset = offsetof(HudVertexData, pos);
        hud_vd.attributes[0].bufferIndex = 0;
        hud_vd.attributes[1].format = MTLVertexFormatFloat2;
        hud_vd.attributes[1].offset = offsetof(HudVertexData, uv);
        hud_vd.attributes[1].bufferIndex = 0;
        hud_vd.attributes[2].format = MTLVertexFormatFloat4;
        hud_vd.attributes[2].offset = offsetof(HudVertexData, color);
        hud_vd.attributes[2].bufferIndex = 0;
        hud_vd.layouts[0].stride = sizeof(HudVertexData);

        auto build_pso = [&](id<MTLFunction> vs,
                             id<MTLFunction> fs,
                             MTLVertexDescriptor* vd,
                             int blend_mode) -> ObjCPtr<id<MTLRenderPipelineState>> {
            MTLRenderPipelineDescriptor* desc = [[MTLRenderPipelineDescriptor alloc] init];
            desc.vertexFunction = vs;
            desc.fragmentFunction = fs;
            desc.vertexDescriptor = vd;
            desc.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
            desc.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
            if (blend_mode == 1) {
                // Standard alpha blend
                desc.colorAttachments[0].blendingEnabled = YES;
                desc.colorAttachments[0].rgbBlendOperation = MTLBlendOperationAdd;
                desc.colorAttachments[0].alphaBlendOperation = MTLBlendOperationAdd;
                desc.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
                desc.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
                desc.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
                desc.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
            } else if (blend_mode == 2) {
                // Additive blend
                desc.colorAttachments[0].blendingEnabled = YES;
                desc.colorAttachments[0].rgbBlendOperation = MTLBlendOperationAdd;
                desc.colorAttachments[0].alphaBlendOperation = MTLBlendOperationAdd;
                desc.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
                desc.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOne;
                desc.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
                desc.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOne;
            }
            NSError* pso_err = nil;
            id<MTLRenderPipelineState> pso = [device_.get() newRenderPipelineStateWithDescriptor:desc error:&pso_err];
#if !__has_feature(objc_arc)
            [desc release];
#endif
            if (pso == nil) {
                std::string msg = "Failed to create Metal render pipeline state";
                if (pso_err != nil && pso_err.localizedDescription != nil) {
                    msg += ": ";
                    msg += [pso_err.localizedDescription UTF8String];
                }
                core::log_error("RHI/Metal", msg);
            }
            return ObjCPtr<id<MTLRenderPipelineState>>(pso, true);
        };

        world_opaque_pso_    = build_pso(bsp_vs.get(), bsp_fs.get(),           world_vd, 0);
        world_alphatest_pso_ = build_pso(bsp_vs.get(), bsp_alphatest_fs.get(), world_vd, 0);
        world_alpha_pso_     = build_pso(bsp_vs.get(), bsp_trans_fs.get(),     world_vd, 1);
        world_additive_pso_ = build_pso(bsp_vs.get(), bsp_trans_fs.get(), world_vd, 2);
        skybox_pso_         = build_pso(sky_vs.get(), sky_fs.get(),       sky_vd,   0);
        sprite_alpha_pso_   = build_pso(spr_vs.get(), spr_fs.get(),       spr_vd,   1);
        sprite_additive_pso_= build_pso(spr_vs.get(), spr_fs.get(),       spr_vd,   2);
        hud_alpha_pso_      = build_pso(hud_vs.get(), hud_fs.get(),       hud_vd,   1);
        hud_additive_pso_   = build_pso(hud_vs.get(), hud_fs.get(),       hud_vd,   2);

        if (!world_opaque_pso_ || !world_alphatest_pso_ || !world_alpha_pso_ || !world_additive_pso_ || !skybox_pso_ ||
            !sprite_alpha_pso_ || !sprite_additive_pso_ || !hud_alpha_pso_ || !hud_additive_pso_) {
            return false;
        }

        auto build_ds = [&](MTLCompareFunction cmp, BOOL write) -> ObjCPtr<id<MTLDepthStencilState>> {
            MTLDepthStencilDescriptor* ds = [[MTLDepthStencilDescriptor alloc] init];
            ds.depthCompareFunction = cmp;
            ds.depthWriteEnabled = write;
            id<MTLDepthStencilState> state = [device_.get() newDepthStencilStateWithDescriptor:ds];
#if !__has_feature(objc_arc)
            [ds release];
#endif
            return ObjCPtr<id<MTLDepthStencilState>>(state, true);
        };

        ds_less_write_     = build_ds(MTLCompareFunctionLess, YES);
        ds_less_nowrite_   = build_ds(MTLCompareFunctionLess, NO);
        ds_lequal_nowrite_ = build_ds(MTLCompareFunctionLessEqual, NO);
        ds_always_nowrite_ = build_ds(MTLCompareFunctionAlways, NO);

        return ds_less_write_ && ds_less_nowrite_ && ds_lequal_nowrite_ && ds_always_nowrite_;
    }

    bool create_static_resources() {
        // 1. 4x4 fallback white texture
        std::array<u8, 64> white{};
        white.fill(255u);
        fallback_white_tex_ = create_rgba8_texture(WorldTextureData{4u, 4u, white}, false);
        if (!fallback_white_tex_) return false;

        // 2. Skybox 36-vertex cube buffer
        const auto sky_verts = build_skybox_vertices();
        id<MTLBuffer> sky_vb = [device_.get() newBufferWithBytes:sky_verts.data()
                                                          length:sky_verts.size() * sizeof(SkyboxVertex)
                                                         options:MTLResourceStorageModeShared];
        if (sky_vb == nil) return false;
        skybox_vb_.reset(sky_vb, true);

        // 3. Fallback HEV dynamic entity skin texture (64x16)
        std::vector<u8> skin(64u * 16u * 4u, 255u);
        for (u32 y = 0; y < 16u; ++y) {
            for (u32 x = 0; x < 64u; ++x) {
                u8 r = 224u, g = 122u, b = 20u;
                if (x >= 16u && x < 32u) { r = 42u; g = 46u; b = 54u; }
                else if (x >= 32u && x < 48u) { r = 64u; g = 210u; b = 235u; }
                else if (x >= 48u) { r = 136u; g = 144u; b = 156u; }
                const std::size_t idx = (static_cast<std::size_t>(y) * 64u + x) * 4u;
                skin[idx + 0] = r; skin[idx + 1] = g; skin[idx + 2] = b; skin[idx + 3] = 255u;
            }
        }
        dyn_ent_fallback_tex_ = create_rgba8_texture(WorldTextureData{64u, 16u, skin}, true);
        if (!dyn_ent_fallback_tex_) return false;

        // 4. Procedural radial glow spark texture (32x32)
        constexpr u32 kSz = 32u;
        std::vector<u8> spark(kSz * kSz * 4u, 0u);
        for (u32 y = 0; y < kSz; ++y) {
            for (u32 x = 0; x < kSz; ++x) {
                const f32 nx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                const f32 ny = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                const f32 r = std::sqrt(nx * nx + ny * ny);
                const f32 falloff = std::pow(std::clamp(1.0f - r, 0.0f, 1.0f), 1.8f);
                const u8 v = static_cast<u8>(std::clamp(falloff * 255.0f, 0.0f, 255.0f));
                const std::size_t o = (static_cast<std::size_t>(y) * kSz + x) * 4u;
                spark[o + 0] = 255u; spark[o + 1] = 255u; spark[o + 2] = 255u; spark[o + 3] = v;
            }
        }
        dyn_sprite_glow_tex_ = create_rgba8_texture(WorldTextureData{kSz, kSz, spark}, false);
        if (!dyn_sprite_glow_tex_) return false;

        // 5. Procedural charred bullet-hole decal texture (32x32)
        std::vector<u8> decal(kSz * kSz * 4u, 0u);
        for (u32 y = 0; y < kSz; ++y) {
            for (u32 x = 0; x < kSz; ++x) {
                const f32 nx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                const f32 ny = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                const f32 r = std::sqrt(nx * nx + ny * ny);
                const std::size_t o = (static_cast<std::size_t>(y) * kSz + x) * 4u;
                if (r < 0.35f) {
                    decal[o + 0] = 14u; decal[o + 1] = 12u; decal[o + 2] = 10u; decal[o + 3] = 240u;
                } else if (r < 0.85f) {
                    const f32 t = (r - 0.35f) / 0.50f;
                    const f32 shade = 24.0f + 40.0f * t;
                    const f32 alpha = (1.0f - t) * (1.0f - t) * 210.0f;
                    decal[o + 0] = static_cast<u8>(shade);
                    decal[o + 1] = static_cast<u8>(shade * 0.92f);
                    decal[o + 2] = static_cast<u8>(shade * 0.85f);
                    decal[o + 3] = static_cast<u8>(std::clamp(alpha, 0.0f, 255.0f));
                }
            }
        }
        decal_tex_ = create_rgba8_texture(WorldTextureData{kSz, kSz, decal}, false);
        return static_cast<bool>(decal_tex_);
    }

    void ensure_depth_texture(u32 width, u32 height) {
        const u32 w = std::max<u32>(width, 1u);
        const u32 h = std::max<u32>(height, 1u);
        MTLTextureDescriptor* td =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
                                                               width:w
                                                              height:h
                                                           mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget;
        td.storageMode = info_.tile_based_gpu ? MTLStorageModeMemoryless : MTLStorageModePrivate;
        id<MTLTexture> tex = [device_.get() newTextureWithDescriptor:td];
        depth_tex_.reset(tex, true);
        depth_dirty_ = false;
    }

    struct PendingTextureUpload {
        ObjCPtr<id<MTLTexture>> tex;
        ObjCPtr<id<MTLBuffer>> staging;
        u32 width = 0u;
        u32 height = 0u;
        bool generate_mips = false;
    };

    ObjCPtr<id<MTLTexture>> create_rgba8_texture_deferred_mips(
        const WorldTextureData& tex,
        bool generate_mips,
        std::vector<PendingTextureUpload>& upload_queue
    ) {
        if (tex.width == 0u || tex.height == 0u || tex.rgba8.data() == nullptr) {
            return {};
        }
        const u64 w64 = static_cast<u64>(tex.width);
        const u64 h64 = static_cast<u64>(tex.height);
        if (w64 > (std::numeric_limits<u64>::max)() / 4u ||
            h64 > ((std::numeric_limits<u64>::max)() / 4u) / w64) {
            return {};
        }
        const u64 needed_bytes = w64 * h64 * 4u;
        if (static_cast<u64>(tex.rgba8.size()) < needed_bytes) {
            return {};
        }

        const u32 max_dim = std::max(tex.width, tex.height);
        const NSUInteger mip_levels = generate_mips
            ? static_cast<NSUInteger>(std::floor(std::log2(static_cast<double>(max_dim)))) + 1u
            : 1u;

        MTLTextureDescriptor* td =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                               width:tex.width
                                                              height:tex.height
                                                           mipmapped:(mip_levels > 1u ? YES : NO)];
        td.mipmapLevelCount = mip_levels;
        td.usage = MTLTextureUsageShaderRead;
        td.storageMode = info_.tile_based_gpu ? MTLStorageModeShared : MTLStorageModePrivate;

        id<MTLTexture> mtl_tex = [device_.get() newTextureWithDescriptor:td];
        if (mtl_tex == nil) {
            return {};
        }

        ObjCPtr<id<MTLTexture>> wrapped(mtl_tex, true);
        if (info_.tile_based_gpu) {
            [mtl_tex replaceRegion:MTLRegionMake2D(0, 0, tex.width, tex.height)
                       mipmapLevel:0
                         withBytes:tex.rgba8.data()
                       bytesPerRow:static_cast<NSUInteger>(tex.width) * 4u];
            if (generate_mips && mip_levels > 1u) {
                PendingTextureUpload pending{};
                pending.tex = wrapped;
                pending.width = tex.width;
                pending.height = tex.height;
                pending.generate_mips = true;
                upload_queue.push_back(std::move(pending));
            }
        } else {
            id<MTLBuffer> staging = [device_.get() newBufferWithBytes:tex.rgba8.data()
                                                               length:static_cast<NSUInteger>(needed_bytes)
                                                              options:MTLResourceStorageModeShared];
            if (staging == nil) {
                return {};
            }
            PendingTextureUpload pending{};
            pending.tex = wrapped;
            pending.staging.reset(staging, true);
            pending.width = tex.width;
            pending.height = tex.height;
            pending.generate_mips = (generate_mips && mip_levels > 1u);
            upload_queue.push_back(std::move(pending));
        }
        return wrapped;
    }

    void flush_texture_uploads(std::vector<PendingTextureUpload>& uploads) {
        if (uploads.empty() || !command_queue_) {
            uploads.clear();
            return;
        }
        id<MTLCommandBuffer> cb = [command_queue_.get() commandBuffer];
        if (cb == nil) {
            uploads.clear();
            return;
        }
        id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
        if (blit == nil) {
            uploads.clear();
            return;
        }
        for (const auto& item : uploads) {
            if (!item.tex) continue;
            if (item.staging) {
                const NSUInteger bpr = static_cast<NSUInteger>(item.width) * 4u;
                const NSUInteger bpi = bpr * static_cast<NSUInteger>(item.height);
                [blit copyFromBuffer:item.staging.get()
                        sourceOffset:0u
                   sourceBytesPerRow:bpr
                 sourceBytesPerImage:bpi
                          sourceSize:MTLSizeMake(item.width, item.height, 1u)
                           toTexture:item.tex.get()
                    destinationSlice:0u
                    destinationLevel:0u
                   destinationOrigin:MTLOriginMake(0u, 0u, 0u)];
            }
            if (item.generate_mips && item.tex.get().mipmapLevelCount > 1u) {
                [blit generateMipmapsForTexture:item.tex.get()];
            }
        }
        [blit endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        uploads.clear();
    }

    ObjCPtr<id<MTLTexture>> create_rgba8_texture(const WorldTextureData& tex, bool generate_mips) {
        std::vector<PendingTextureUpload> batch;
        ObjCPtr<id<MTLTexture>> out = create_rgba8_texture_deferred_mips(tex, generate_mips, batch);
        flush_texture_uploads(batch);
        return out;
    }

    bool ensure_buffer_capacity(ObjCPtr<id<MTLBuffer>>& buf, std::size_t& capacity_bytes, std::size_t required_bytes) {
        if (required_bytes == 0u) return true;
        if (buf && capacity_bytes >= required_bytes) return true;
        const std::size_t alloc_bytes = std::max<std::size_t>(required_bytes, std::max<std::size_t>(capacity_bytes * 2u, 4096u));
        id<MTLBuffer> new_buf = [device_.get() newBufferWithLength:static_cast<NSUInteger>(alloc_bytes)
                                                           options:MTLResourceStorageModeShared];
        if (new_buf == nil) return false;
        buf.reset(new_buf, true);
        capacity_bytes = alloc_bytes;
        return true;
    }

    void sync_frame_buffers(u32 slot) {
        const u32 bit = (1u << slot);

        if ((world_vb_dirty_mask_ & bit) != 0u && !world_cpu_vertices_.empty()) {
            const std::size_t bytes = world_cpu_vertices_.size() * sizeof(WorldVertexData);
            const bool reallocated = (!world_vb_[slot] || world_vb_capacity_[slot] < bytes);
            if (ensure_buffer_capacity(world_vb_[slot], world_vb_capacity_[slot], bytes)) {
                const std::size_t copy_start = reallocated
                    ? 0u
                    : std::min(world_vb_dirty_min_[slot], world_cpu_vertices_.size());
                const std::size_t copy_end = reallocated
                    ? world_cpu_vertices_.size()
                    : std::min(world_vb_dirty_max_[slot], world_cpu_vertices_.size());
                if (copy_start < copy_end) {
                    auto* dst = static_cast<WorldVertexData*>([world_vb_[slot].get() contents]);
                    std::memcpy(
                        dst + copy_start,
                        world_cpu_vertices_.data() + copy_start,
                        (copy_end - copy_start) * sizeof(WorldVertexData)
                    );
                }
                world_vb_dirty_min_[slot] = std::numeric_limits<std::size_t>::max();
                world_vb_dirty_max_[slot] = 0u;
                world_vb_dirty_mask_ &= ~bit;
            }
        }

        if ((world_ib_dirty_mask_ & bit) != 0u && !world_cpu_indices_.empty()) {
            const std::size_t bytes = world_cpu_indices_.size() * sizeof(u32);
            if (ensure_buffer_capacity(world_ib_[slot], world_ib_capacity_[slot], bytes)) {
                std::memcpy([world_ib_[slot].get() contents], world_cpu_indices_.data(), bytes);
                world_ib_dirty_mask_ &= ~bit;
            }
        }

        if ((vm_vb_dirty_mask_ & bit) != 0u && !vm_cpu_vertices_.empty()) {
            const std::size_t bytes = vm_cpu_vertices_.size() * sizeof(WorldVertexData);
            if (ensure_buffer_capacity(vm_vb_[slot], vm_vb_capacity_[slot], bytes)) {
                std::memcpy([vm_vb_[slot].get() contents], vm_cpu_vertices_.data(), bytes);
                vm_vb_dirty_mask_ &= ~bit;
            }
        }

        if ((dyn_ent_vb_dirty_mask_ & bit) != 0u && !dyn_ent_cpu_vertices_.empty()) {
            const std::size_t bytes = dyn_ent_cpu_vertices_.size() * sizeof(WorldVertexData);
            if (ensure_buffer_capacity(dyn_ent_vb_[slot], dyn_ent_vb_capacity_[slot], bytes)) {
                std::memcpy([dyn_ent_vb_[slot].get() contents], dyn_ent_cpu_vertices_.data(), bytes);
                dyn_ent_vb_dirty_mask_ &= ~bit;
            }
        }

        if ((decal_vb_dirty_mask_ & bit) != 0u && !decal_cpu_vertices_.empty()) {
            const std::size_t bytes = decal_cpu_vertices_.size() * sizeof(WorldVertexData);
            if (ensure_buffer_capacity(decal_vb_[slot], decal_vb_capacity_[slot], bytes)) {
                std::memcpy([decal_vb_[slot].get() contents], decal_cpu_vertices_.data(), bytes);
                decal_vb_dirty_mask_ &= ~bit;
            }
        }

        if ((dyn_sprite_vb_dirty_mask_ & bit) != 0u && !dyn_sprite_cpu_vertices_.empty()) {
            const std::size_t bytes = dyn_sprite_cpu_vertices_.size() * sizeof(SpriteVertexData);
            if (ensure_buffer_capacity(dyn_sprite_vb_[slot], dyn_sprite_vb_capacity_[slot], bytes)) {
                std::memcpy([dyn_sprite_vb_[slot].get() contents], dyn_sprite_cpu_vertices_.data(), bytes);
                dyn_sprite_vb_dirty_mask_ &= ~bit;
            }
        }

        if ((hud_vb_dirty_mask_ & bit) != 0u && !hud_cpu_vertices_.empty()) {
            const std::size_t bytes = hud_cpu_vertices_.size() * sizeof(HudVertexData);
            if (ensure_buffer_capacity(hud_vb_[slot], hud_vb_capacity_[slot], bytes)) {
                std::memcpy([hud_vb_[slot].get() contents], hud_cpu_vertices_.data(), bytes);
                hud_vb_dirty_mask_ &= ~bit;
            }
        }
    }

    DeviceInfo info_{};
    MetalCommandList cmd_list_{};
    Extent2D display_extent_{1280u, 720u};
    bool vsync_enabled_ = false;
    bool texture_filter_linear_ = true;
    f32 texture_anisotropy_ = 8.0f;
    FrameStats last_frame_stats_{};

    ObjCPtr<id<MTLDevice>> device_;
    ObjCPtr<id<MTLCommandQueue>> command_queue_;
    ObjCPtr<CAMetalLayer*> metal_layer_;
    dispatch_semaphore_t frame_semaphore_ = nullptr;
    u32 frame_slot_ = 0u;

    ObjCPtr<id<MTLTexture>> depth_tex_;
    bool depth_dirty_ = true;

    ObjCPtr<id<MTLSamplerState>> diffuse_sampler_;
    ObjCPtr<id<MTLSamplerState>> clamp_linear_sampler_;

    ObjCPtr<id<MTLRenderPipelineState>> world_opaque_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> world_alphatest_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> world_alpha_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> world_additive_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> skybox_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> sprite_alpha_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> sprite_additive_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> hud_alpha_pso_;
    ObjCPtr<id<MTLRenderPipelineState>> hud_additive_pso_;

    ObjCPtr<id<MTLDepthStencilState>> ds_less_write_;
    ObjCPtr<id<MTLDepthStencilState>> ds_less_nowrite_;
    ObjCPtr<id<MTLDepthStencilState>> ds_lequal_nowrite_;
    ObjCPtr<id<MTLDepthStencilState>> ds_always_nowrite_;

    ObjCPtr<id<MTLTexture>> fallback_white_tex_;
    ObjCPtr<id<MTLTexture>> dyn_ent_fallback_tex_;
    ObjCPtr<id<MTLTexture>> dyn_sprite_glow_tex_;
    ObjCPtr<id<MTLTexture>> decal_tex_;

    // World
    bool has_world_ = false;
    std::vector<WorldVertexData> world_cpu_vertices_;
    std::vector<u32> world_cpu_indices_;
    std::vector<WorldBatchData> world_batches_;
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> world_vb_{};
    std::array<std::size_t, kMaxFramesInFlight> world_vb_capacity_{};
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> world_ib_{};
    std::array<std::size_t, kMaxFramesInFlight> world_ib_capacity_{};
    u32 world_vb_dirty_mask_ = 0u;
    std::array<std::size_t, kMaxFramesInFlight> world_vb_dirty_min_{};
    std::array<std::size_t, kMaxFramesInFlight> world_vb_dirty_max_{};
    u32 world_ib_dirty_mask_ = 0u;
    std::vector<ObjCPtr<id<MTLTexture>>> world_textures_;
    ObjCPtr<id<MTLTexture>> world_lightmap_tex_;

    // Skybox
    bool has_skybox_ = false;
    ObjCPtr<id<MTLBuffer>> skybox_vb_;
    std::array<ObjCPtr<id<MTLTexture>>, 6u> skybox_textures_{};

    // Static sprites
    ObjCPtr<id<MTLBuffer>> sprite_vb_;
    u32 sprite_vertex_count_ = 0u;
    std::vector<SpriteBatchData> sprite_batches_;
    std::vector<ObjCPtr<id<MTLTexture>>> sprite_textures_;

    // Dynamic sprites
    std::vector<SpriteVertexData> dyn_sprite_cpu_vertices_;
    u32 dyn_sprite_vertex_count_ = 0u;
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> dyn_sprite_vb_{};
    std::array<std::size_t, kMaxFramesInFlight> dyn_sprite_vb_capacity_{};
    u32 dyn_sprite_vb_dirty_mask_ = 0u;

    // Decals
    std::vector<WorldVertexData> decal_cpu_vertices_;
    u32 decal_vertex_count_ = 0u;
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> decal_vb_{};
    std::array<std::size_t, kMaxFramesInFlight> decal_vb_capacity_{};
    u32 decal_vb_dirty_mask_ = 0u;

    // Dynamic entities
    std::vector<WorldVertexData> dyn_ent_cpu_vertices_;
    std::vector<WorldBatchData> dyn_ent_batches_;
    u32 dyn_ent_vertex_count_ = 0u;
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> dyn_ent_vb_{};
    std::array<std::size_t, kMaxFramesInFlight> dyn_ent_vb_capacity_{};
    u32 dyn_ent_vb_dirty_mask_ = 0u;
    std::vector<ObjCPtr<id<MTLTexture>>> dyn_ent_model_textures_;

    // Viewmodel
    bool has_viewmodel_ = false;
    std::vector<WorldVertexData> vm_cpu_vertices_;
    std::vector<WorldBatchData> vm_batches_;
    ObjCPtr<id<MTLBuffer>> vm_ib_;
    u32 vm_index_count_ = 0u;
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> vm_vb_{};
    std::array<std::size_t, kMaxFramesInFlight> vm_vb_capacity_{};
    u32 vm_vb_dirty_mask_ = 0u;
    std::vector<ObjCPtr<id<MTLTexture>>> vm_textures_;

    // HUD / VGUI2
    std::array<ObjCPtr<id<MTLTexture>>, static_cast<std::size_t>(UiTextureSlot::Count)> ui_textures_{};
    std::vector<HudVertexData> hud_cpu_vertices_;
    std::vector<HudDrawBatch> hud_batches_;
    u32 hud_vertex_count_ = 0u;
    std::array<ObjCPtr<id<MTLBuffer>>, kMaxFramesInFlight> hud_vb_{};
    std::array<std::size_t, kMaxFramesInFlight> hud_vb_capacity_{};
    u32 hud_vb_dirty_mask_ = 0u;
};

} // namespace

Result<std::unique_ptr<Device>> create_metal_device(const DeviceCreateDesc& desc) {
    auto dev = std::make_unique<MetalDevice>();
    auto init = dev->initialize(desc);
    if (!init) {
        return init.error();
    }
    return std::unique_ptr<Device>(std::move(dev));
}

} // namespace gsr::rhi

#endif
