#version 450

layout(push_constant) uniform SpritePushConstants {
    mat4 view_proj;  // 64 bytes
    vec4 cam_right;  // 16 bytes
    vec4 cam_up;     // 16 bytes
} pc;                // Total: 96 bytes (<= 128 bytes mobile Vulkan guarantee)

layout(location = 0) in vec3 in_center;
layout(location = 1) in vec2 in_corner; // World-unit half-size offsets
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_color;

void main() {
    vec3 world_pos = in_center + pc.cam_right.xyz * in_corner.x + pc.cam_up.xyz * in_corner.y;
    gl_Position = pc.view_proj * vec4(world_pos, 1.0);
    out_uv = in_uv;
    out_color = in_color;
}
