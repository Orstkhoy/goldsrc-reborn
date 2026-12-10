#version 450

layout(set = 0, binding = 0) uniform sampler2D g_sprite_tex;

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_color;

layout(location = 0) out vec4 out_frag_color;

void main() {
    vec4 tex = texture(g_sprite_tex, in_uv);
    vec4 out_c = tex * in_color;
    if (out_c.a < 0.02) {
        discard;
    }
    out_frag_color = out_c;
}
