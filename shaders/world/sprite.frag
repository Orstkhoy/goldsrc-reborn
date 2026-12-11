#version 450

layout(set = 0, binding = 0) uniform sampler2D g_sprite_tex;

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main() {
    vec4 col = texture(g_sprite_tex, in_uv) * in_color;
    if (col.a <= 0.004) {
        discard;
    }
    out_color = col;
}
