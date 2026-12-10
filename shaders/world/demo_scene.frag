#version 450

layout(push_constant) uniform PushConstants {
    mat4 mvp;
    vec4 light_dir_obj;
    vec4 params; // x = time, y = overbright_scale
} pc;

layout(location = 0) in vec3 in_normal;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec3 in_color;
layout(location = 3) in float in_depth;

layout(location = 0) out vec4 out_frag_color;

void main() {
    vec3 N = normalize(in_normal);
    vec3 L = normalize(pc.light_dir_obj.xyz);
    float ndotl = max(dot(N, L), 0.0);

    vec2 cell = floor(in_uv * 16.0);
    float border = (in_uv.x < 0.06 || in_uv.x > 0.94 || in_uv.y < 0.06 || in_uv.y > 0.94) ? 1.0 : 0.0;
    float checker = mod(cell.x + cell.y, 2.0);

    vec3 base = in_color;

    // Iconic Black Mesa hazard-amber crate styling
    if (in_color.r > 0.7 && in_color.g > 0.35 && in_color.b < 0.25) {
        if (in_uv.y < 0.18 || in_uv.y > 0.82) {
            float stripe = step(0.5, fract((in_uv.x + in_uv.y) * 5.0));
            base = mix(vec3(0.08, 0.08, 0.09), vec3(0.96, 0.62, 0.05), stripe);
        } else {
            float pulse = 0.88 + 0.12 * sin(pc.params.x * 2.8);
            vec2 centered = abs(in_uv - vec2(0.5, 0.5));
            float frame = step(0.34, max(centered.x, centered.y));
            float d = length(in_uv - vec2(0.5, 0.5));
            float ring = smoothstep(0.24, 0.21, d) * smoothstep(0.14, 0.17, d);
            base = mix(vec3(0.15, 0.17, 0.20), vec3(0.23, 0.25, 0.29), checker * 0.25);
            base = mix(base, vec3(0.98, 0.54, 0.05) * pulse, ring);
            base = mix(base, vec3(0.32, 0.35, 0.40), frame * 0.45);
        }
    } else {
        // Test chamber concrete/tile floor with subtle industrial orange grid
        vec2 grid = abs(fract(in_uv * 8.0 - 0.5) - 0.5) / 0.06;
        float line = 1.0 - min(min(grid.x, grid.y), 1.0);
        base = mix(base * (0.90 + 0.10 * checker), vec3(0.90, 0.48, 0.08), line * 0.38);
    }

    base = mix(base, base * 0.50, border * 0.55);

    // Classic GoldSrc warm directional + cool ambient + distance fog
    vec3 light = vec3(0.24, 0.26, 0.32) + vec3(0.96, 0.89, 0.78) * ndotl * pc.params.y;
    vec3 lit = base * light;

    float fog = clamp((in_depth - 6.0) / 14.0, 0.0, 1.0);
    vec3 fog_color = vec3(0.05, 0.06, 0.08);
    vec3 final_rgb = mix(lit, fog_color, fog);

    out_frag_color = vec4(final_rgb, 1.0);
}
