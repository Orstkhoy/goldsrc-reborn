#version 450

layout(push_constant) uniform SkyboxPushConstants {
    mat4 view_proj_rot;
    vec4 params; // x = swapchain_is_srgb
} pc;

layout(set = 0, binding = 0) uniform sampler2D g_sky_face;

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_frag_color;

vec3 srgb_to_linear(vec3 srgb) {
    vec3 c = clamp(srgb, 0.0, 1.0);
    bvec3 cutoff = lessThanEqual(c, vec3(0.04045));
    vec3 low = c / 12.92;
    vec3 high = pow((c + 0.055) / 1.055, vec3(2.4));
    return mix(high, low, cutoff);
}

void main() {
    vec3 sky = texture(g_sky_face, in_uv).rgb;
    if (pc.params.x >= 0.5) {
        sky = srgb_to_linear(sky);
    }
    out_frag_color = vec4(sky, 1.0);
}
