#version 450

layout(push_constant) uniform SkyboxPushConstants {
    mat4 view_proj_rot; // 64 bytes (translation-stripped view * proj)
    vec4 params;        // 16 bytes: x = swapchain_is_srgb (80 bytes total <= 128 bytes)
} pc;

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec2 in_uv;

layout(location = 0) out vec2 out_uv;

void main() {
    vec4 clip = pc.view_proj_rot * vec4(in_pos, 1.0);
    // Force depth = 1.0 (infinite far plane) so sky renders cleanly behind world geometry
    gl_Position = vec4(clip.xy, clip.w, clip.w);
    out_uv = in_uv;
}
