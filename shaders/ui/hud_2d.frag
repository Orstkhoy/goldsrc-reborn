#version 450

layout(set = 0, binding = 0) uniform sampler2D g_font_atlas;

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_color;

layout(location = 0) out vec4 out_frag_color;

void main() {
    vec4 tex = texture(g_font_atlas, in_uv);
    vec4 col = tex * in_color;
    if (col.a < 0.01) {
        discard;
    }
    out_frag_color = col;
}
