#version 450

layout(push_constant) uniform SpritePushConstants {
    mat4 view_proj;  // 64 bytes
    vec4 cam_right;  // 16 bytes (w = swapchain_is_srgb)
    vec4 cam_up;     // 16 bytes
} pc;                // Total: 96 bytes (<= 128 bytes mobile Vulkan guarantee)

layout(set = 0, binding = 0) uniform sampler2D g_sprite_tex;

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_color;

layout(location = 0) out vec4 out_frag_color;

vec3 srgb_to_linear(vec3 srgb) {
    vec3 c = clamp(srgb, 0.0, 1.0);
    bvec3 cutoff = lessThanEqual(c, vec3(0.04045));
    vec3 low = c / 12.92;
    vec3 high = pow((c + 0.055) / 1.055, vec3(2.4));
    return mix(high, low, cutoff);
}

void main() {
    vec4 tex = texture(g_sprite_tex, in_uv);
    vec4 out_c = tex * in_color;
    if (out_c.a < 0.02) {
        discard;
    }
    if (pc.cam_right.w >= 0.5) {
        out_c.rgb = srgb_to_linear(out_c.rgb);
    }
    out_frag_color = out_c;
}
