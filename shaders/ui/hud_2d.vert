#version 450

layout(push_constant) uniform HudPushConstants {
    mat4 ortho_pre_rot; // 64 bytes: pre_rot * ortho(0..W, 0..H)
} pc;

layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_color;

void main() {
    gl_Position = pc.ortho_pre_rot * vec4(in_pos, 0.0, 1.0);
    out_uv = in_uv;
    out_color = in_color;
}
