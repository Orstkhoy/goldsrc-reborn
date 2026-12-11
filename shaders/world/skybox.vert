#version 450

layout(push_constant) uniform SkyboxPush {
    mat4 view_proj_rot; // 64 bytes (<= 128 bytes mobile Vulkan guarantee)
} pc;

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec2 in_uv;

layout(location = 0) out vec2 out_uv;

void main() {
    vec4 clip = pc.view_proj_rot * vec4(in_pos, 1.0);
    gl_Position = clip.xyww;
    out_uv = in_uv;
}
