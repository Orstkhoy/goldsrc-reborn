#version 450

layout(push_constant) uniform BspPushConstants {
    mat4 view_proj;      // 64 bytes
    vec4 params;         // 16 bytes: x = overbright, y = bitmask, z = time, w = flashlight/muzzle/alpha
    vec4 lightstyles[3]; // 48 bytes: GoldSrc dynamic lightstyles 0..11
} pc;                    // Total: 128 bytes (exact mobile Vulkan guarantee)

layout(set = 1, binding = 0) uniform SceneFxUniforms {
    vec4 dlight_pos_radius[6];
    vec4 dlight_color_min[6];
    vec4 fog_color_density;
    vec4 fog_range_gamma;
    vec4 camera_nvg;
    vec4 fx_params;
} fx;

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec2 in_lm_uv;
layout(location = 4) in float in_flags;

layout(location = 0) out vec3 out_normal;
layout(location = 1) out vec2 out_uv;
layout(location = 2) out vec2 out_lm_uv;
layout(location = 3) flat out float out_flags;
layout(location = 4) out vec3 out_world_pos;
layout(location = 5) out vec4 out_clip_pos;

void main() {
    vec4 clip = pc.view_proj * vec4(in_pos, 1.0);
    if (fx.fx_params.z > 0.5 && fx.fx_params.y < 0.5 && clip.w > 0.1) {
        float wt = fx.fx_params.w;
        clip.x += sin(in_pos.y * 0.045 + wt * 2.6) * 0.018 * clip.w;
        clip.y += cos(in_pos.x * 0.045 + in_pos.z * 0.045 + wt * 2.2) * 0.018 * clip.w;
    }
    gl_Position = clip;
    out_normal = in_normal;
    out_uv = in_uv;
    out_lm_uv = in_lm_uv;
    out_flags = in_flags;
    out_world_pos = in_pos;
    out_clip_pos = clip;
}
