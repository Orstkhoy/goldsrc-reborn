#version 450

layout(push_constant) uniform BspPushConstants {
    mat4 view_proj;
    vec4 params; // x = overbright_scale, y = fullbright, z = time, w = 0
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
    // Flag 3: Sky surface (atmospheric Half-Life desert horizon gradient)
    if (in_flags > 2.5 && in_flags < 3.5) {
        vec3 dir = normalize(in_world_pos);
        float h = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);
        vec3 horizon = vec3(0.78, 0.62, 0.45);
        vec3 zenith  = vec3(0.20, 0.34, 0.58);
        out_frag_color = vec4(mix(horizon, zenith, pow(h, 0.68)), 1.0);
        return;
    }

    // Flag 4: Animated GoldSrc !water / !slime sinusoidal UV warp
    if (in_flags > 3.5 && in_flags < 4.5) {
        float t = pc.params.z * 1.8;
        vec2 warped_uv = in_uv + vec2(
            sin(in_uv.y * 6.2831 + t) * 0.045,
            cos(in_uv.x * 6.2831 + t * 1.15) * 0.045
        );
        vec3 water_rgb = texture(g_diffuse, warped_uv).rgb;
        float shimmer = 0.92 + 0.08 * sin(in_world_pos.x * 0.05 + in_world_pos.z * 0.05 + t * 1.6);
        out_frag_color = vec4(clamp(water_rgb * shimmer, 0.0, 1.0), 1.0);
        return;
    }

    // Flag 5: GoldSrc MDL v10 Studio Model (directional + warm ambient studio lighting)
    if (in_flags > 4.5) {
        vec4 skin = texture(g_diffuse, in_uv);
        if (skin.a < 0.5) {
            discard;
        }
        if (pc.params.y >= 0.5) {
            out_frag_color = vec4(skin.rgb, 1.0);
            return;
        }
        vec3 n = (dot(in_normal, in_normal) > 1e-6) ? normalize(in_normal) : vec3(0.0, 1.0, 0.0);
        float ndl = max(dot(n, normalize(vec3(0.45, 0.85, 0.35))), 0.0);
        vec3 studio_light = vec3(0.38, 0.40, 0.44) + vec3(0.85, 0.80, 0.72) * ndl;
        out_frag_color = vec4(clamp(skin.rgb * studio_light, 0.0, 1.0), 1.0);
        return;
    }

    vec4 albedo = texture(g_diffuse, in_uv);

    // Flag 2: Alpha-masked GoldSrc '{' textures (fences, grates, ladders)
    bool is_cutout = (in_flags > 1.5 && in_flags < 2.5);
    if (is_cutout && albedo.a < 0.5) {
        discard;
    }

    vec3 light = vec3(1.0);
    if (pc.params.y < 0.5 && (in_flags < 0.5 || is_cutout)) {
        vec3 lm = texture(g_lightmap, in_lm_uv).rgb;
        light = lm * pc.params.x;
    } else if (pc.params.y >= 0.5) {
        float ndl = 0.75 + 0.25 * max(dot(normalize(in_normal), normalize(vec3(0.4, 0.85, 0.35))), 0.0);
        light = vec3(ndl);
    }

    vec3 color = clamp(albedo.rgb * light, 0.0, 1.0);
    out_frag_color = vec4(color, 1.0);
}
