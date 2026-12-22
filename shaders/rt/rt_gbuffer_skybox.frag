#version 450

// =============================================================================
// GoldSrc Reborn — Vulkan 4-MRT Skybox RT G-Buffer Fragment Shader
// =============================================================================
// Pairs with `skybox.vert` and `skybox_pipeline_layout_`.
// Zero normal in location 1 marks sky pixels cleanly for RT & Composite passes.
// =============================================================================

layout(push_constant) uniform SkyboxPushConstants {
    mat4 view_proj_rot;
    vec4 params;
} pc;

layout(set = 0, binding = 0) uniform sampler2D g_sky_face;

layout(location = 0) in vec2 in_uv;

layout(location = 0) out vec4 out_classic_hdr;
layout(location = 1) out vec4 out_normal_rough;
layout(location = 2) out vec4 out_diffuse_albedo;
layout(location = 3) out vec4 out_specular_albedo;

vec3 srgb_to_linear(vec3 srgb) {
    vec3 c = clamp(srgb, 0.0, 1.0);
    bvec3 cutoff = lessThanEqual(c, vec3(0.04045));
    vec3 low = c / 12.92;
    vec3 high = pow(max((c + 0.055) / 1.055, vec3(1e-6)), vec3(2.4));
    return mix(high, low, cutoff);
}

void main() {
    vec3 sky_srgb = texture(g_sky_face, in_uv).rgb;
    out_classic_hdr = vec4(srgb_to_linear(sky_srgb), 0.0);
    out_normal_rough = vec4(0.0, 0.0, 0.0, 1.0);
    out_diffuse_albedo = vec4(0.0);
    out_specular_albedo = vec4(0.0);
}
