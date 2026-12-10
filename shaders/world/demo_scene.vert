#version 450

layout(push_constant) uniform PushConstants {
    mat4 mvp;            // 64 bytes
    vec4 light_dir_obj;  // 16 bytes (xyz = object-space light dir, w = unused)
    vec4 params;         // 16 bytes (x = time, y = overbright_scale, z = 0, w = 0)
} pc;                    // Total: 96 bytes (guaranteed <= 128 bytes on all Vulkan 1.1+ mobile GPUs)

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec3 in_color;

layout(location = 0) out vec3 out_normal;
layout(location = 1) out vec2 out_uv;
layout(location = 2) out vec3 out_color;
layout(location = 3) out float out_depth;

void main() {
    vec4 clip = pc.mvp * vec4(in_pos, 1.0);
    gl_Position = clip;
    out_normal = normalize(in_normal);
    out_uv = in_uv;
    out_color = in_color;
    out_depth = clip.w;
}
