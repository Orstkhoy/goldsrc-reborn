#version 450

layout(push_constant) uniform BspPushConstants {
    mat4 view_proj;
    vec4 params; // x = overbright_scale (classic ~1.8-2.0), y = fullbright, z = time, w = 0
} pc;

layout(set = 0, binding = 0) uniform sampler2D g_diffuse;
layout(set = 0, binding = 1) uniform sampler2D g_lightmap;

layout(location = 0) in vec3 in_normal;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_lm_uv;
layout(location = 3) in float in_flags;
layout(location = 4) in vec3 in_world_pos;

layout(location = 0) out vec4 out_frag_color;

void main() {
    // Sky brush surface: clean atmospheric Half-Life / desert horizon gradient
    if (in_flags > 2.5) {
        vec3 dir = normalize(in_world_pos);
        float h = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);
        vec3 horizon = vec3(0.76, 0.62, 0.48);
        vec3 zenith  = vec3(0.22, 0.36, 0.58);
        out_frag_color = vec4(mix(horizon, zenith, pow(h, 0.7)), 1.0);
        return;
    }

    vec4 albedo = texture(g_diffuse, in_uv);

    // Alpha-masked GoldSrc '{' textures (fences, grates, ladders)
    if (in_flags > 1.5 && albedo.a < 0.5) {
        discard;
    }

    vec3 light = vec3(1.0);
    if (pc.params.y < 0.5 && in_flags < 0.5) {
        vec3 lm = texture(g_lightmap, in_lm_uv).rgb;
        light = lm * pc.params.x;
    } else if (pc.params.y >= 0.5) {
        // Subtle directional shading in fullbright inspection mode so geometry stays readable
        float ndl = 0.75 + 0.25 * max(dot(normalize(in_normal), normalize(vec3(0.4, 0.85, 0.35))), 0.0);
        light = vec3(ndl);
    }

    vec3 color = clamp(albedo.rgb * light, 0.0, 1.0);
    out_frag_color = vec4(color, 1.0);
}
