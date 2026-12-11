#version 450

layout(push_constant) uniform BspPushConstants {
    mat4 view_proj;
    vec4 params; // x = overbright_scale, y = fullbright, z = time, w = muzzle_flash
    vec4 lightstyles[3]; // GoldSrc dynamic lightstyles 0..11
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
    if (in_flags > 4.5 && in_flags < 6.0) {
        vec4 skin = texture(g_diffuse, in_uv);
        if (skin.a < 0.5) {
            discard;
        }
        float ndl = max(dot(normalize(in_normal), normalize(vec3(0.45, 0.85, 0.35))), 0.0);
        vec3 studio_light = vec3(0.38, 0.40, 0.44) + vec3(0.85, 0.80, 0.72) * ndl + vec3(1.10, 0.78, 0.35) * pc.params.w;
        out_frag_color = vec4(clamp(skin.rgb * studio_light, 0.0, 1.0), 1.0);
        return;
    }

    // Flag 30..31: Translucent BSP brush (GoldSrc rendermode 2: glass/viewports)
    if (in_flags >= 29.5 && in_flags < 35.0) {
        float brush_alpha = clamp(in_flags - 30.0, 0.0, 1.0);
        vec4 albedo_t = texture(g_diffuse, in_uv);
        vec3 light_t = vec3(1.0);
        if (pc.params.y < 0.5) {
            light_t = texture(g_lightmap, in_lm_uv).rgb * pc.params.x;
        }
        vec3 color_t = clamp(albedo_t.rgb * light_t, 0.0, 1.0);
        out_frag_color = vec4(color_t, clamp(albedo_t.a * brush_alpha, 0.0, 1.0));
        return;
    }

    // Flag 40..41: Additive BSP brush (GoldSrc rendermode 5: light cones/glows)
    if (in_flags >= 39.5 && in_flags < 45.0) {
        float brush_alpha = clamp(in_flags - 40.0, 0.0, 1.0);
        vec4 albedo_a = texture(g_diffuse, in_uv);
        out_frag_color = vec4(clamp(albedo_a.rgb * brush_alpha, 0.0, 1.0), brush_alpha);
        return;
    }

    vec4 albedo = texture(g_diffuse, in_uv);

    // Flag 2: Alpha-masked GoldSrc '{' textures (fences, grates, ladders)
    if (in_flags > 1.5 && in_flags < 2.5 && albedo.a < 0.5) {
        discard;
    }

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
        float ndl = 0.75 + 0.25 * max(dot(normalize(in_normal), normalize(vec3(0.4, 0.85, 0.35))), 0.0);
        light = vec3(ndl);
    }

    vec3 color = clamp(albedo.rgb * light, 0.0, 1.0);
    out_frag_color = vec4(color, 1.0);
}
