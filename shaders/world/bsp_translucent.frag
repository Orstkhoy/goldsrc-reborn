#version 450

layout(push_constant) uniform BspPushConstants {
    mat4 view_proj;
    vec4 params; // x = overbright_scale, y = fullbright, z = time, w = per-draw alpha
    vec4 lightstyles[3]; // GoldSrc dynamic lightstyles 0..11
} pc;

layout(set = 0, binding = 0) uniform sampler2D g_diffuse;
layout(set = 0, binding = 1) uniform sampler2D g_lightmap;

layout(location = 0) in vec3 in_normal;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_lm_uv;
layout(location = 3) in float in_flags;
layout(location = 4) in vec3 in_world_pos;
layout(location = 5) in vec4 in_clip_pos;

layout(location = 0) out vec4 out_frag_color;

void main() {
    vec4 albedo = texture(g_diffuse, in_uv);

    vec3 light = vec3(1.0);
    bool is_lit_world = (in_flags < 0.5) || (in_flags >= 10.5);
    if (pc.params.y < 0.5 && is_lit_world) {
        vec3 lm = texture(g_lightmap, in_lm_uv).rgb;
        float ls = 1.0;
        if (in_flags >= 10.5) {
            int style_idx = clamp(int(floor(in_flags - 9.5)), 0, 11);
            ls = pc.lightstyles[style_idx / 4][style_idx % 4];
        }
        light = lm * pc.params.x * ls;
    } else if (pc.params.y >= 0.5) {
        vec3 n = length(in_normal) > 1e-5 ? normalize(in_normal) : vec3(0.0, 1.0, 0.0);
        float ndl = 0.75 + 0.25 * max(dot(n, normalize(vec3(0.4, 0.85, 0.35))), 0.0);
        light = vec3(ndl);
    }

    vec3 color = clamp(albedo.rgb * light, 0.0, 1.0);
    out_frag_color = vec4(color, albedo.a * pc.params.w);
}
