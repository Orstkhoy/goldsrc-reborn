#pragma once

#include "gsr/core/types.hpp"

#include <array>
#include <cmath>

namespace gsr::math {

inline constexpr f32 kPi = 3.14159265358979323846f;

struct Mat4 {
    // Column-major 4x4 matrix matching GLSL/Vulkan layout.
    std::array<f32, 16> m = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };

    f32& at(std::size_t col, std::size_t row) noexcept { return m[col * 4 + row]; }
    f32 at(std::size_t col, std::size_t row) const noexcept { return m[col * 4 + row]; }
};

inline Vec3 sub(Vec3 a, Vec3 b) noexcept {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline f32 dot(Vec3 a, Vec3 b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 cross(Vec3 a, Vec3 b) noexcept {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

inline Vec3 normalize(Vec3 v) noexcept {
    const f32 len = std::sqrt(dot(v, v));
    if (len <= 1e-6f) {
        return {0.0f, 1.0f, 0.0f};
    }
    const f32 inv = 1.0f / len;
    return {v.x * inv, v.y * inv, v.z * inv};
}

inline Mat4 multiply(const Mat4& a, const Mat4& b) noexcept {
    Mat4 out{};
    for (std::size_t col = 0; col < 4; ++col) {
        for (std::size_t row = 0; row < 4; ++row) {
            f32 sum = 0.0f;
            for (std::size_t k = 0; k < 4; ++k) {
                sum += a.at(k, row) * b.at(col, k);
            }
            out.at(col, row) = sum;
        }
    }
    return out;
}

inline Mat4 translate(Vec3 t) noexcept {
    Mat4 out{};
    out.at(3, 0) = t.x;
    out.at(3, 1) = t.y;
    out.at(3, 2) = t.z;
    return out;
}

inline Mat4 rotate_y(f32 radians) noexcept {
    const f32 c = std::cos(radians);
    const f32 s = std::sin(radians);
    Mat4 out{};
    out.at(0, 0) = c;
    out.at(2, 0) = s;
    out.at(0, 2) = -s;
    out.at(2, 2) = c;
    return out;
}

inline Mat4 rotate_x(f32 radians) noexcept {
    const f32 c = std::cos(radians);
    const f32 s = std::sin(radians);
    Mat4 out{};
    out.at(1, 1) = c;
    out.at(2, 1) = -s;
    out.at(1, 2) = s;
    out.at(2, 2) = c;
    return out;
}

inline Mat4 rotate_z(f32 radians) noexcept {
    const f32 c = std::cos(radians);
    const f32 s = std::sin(radians);
    Mat4 out{};
    out.at(0, 0) = c;
    out.at(1, 0) = -s;
    out.at(0, 1) = s;
    out.at(1, 1) = c;
    return out;
}

// Right-handed look-at view matrix.
inline Mat4 look_at(Vec3 eye, Vec3 target, Vec3 up) noexcept {
    const Vec3 f = normalize(sub(target, eye));
    Vec3 safe_up = normalize(up);
    if (std::abs(dot(f, safe_up)) > 0.999f) {
        safe_up = (std::abs(f.z) < 0.999f) ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{1.0f, 0.0f, 0.0f};
    }
    const Vec3 s = normalize(cross(f, safe_up));
    const Vec3 u = cross(s, f);

    Mat4 out{};
    out.at(0, 0) = s.x;  out.at(1, 0) = s.y;  out.at(2, 0) = s.z;
    out.at(0, 1) = u.x;  out.at(1, 1) = u.y;  out.at(2, 1) = u.z;
    out.at(0, 2) = -f.x; out.at(1, 2) = -f.y; out.at(2, 2) = -f.z;
    out.at(3, 0) = -dot(s, eye);
    out.at(3, 1) = -dot(u, eye);
    out.at(3, 2) = dot(f, eye);
    return out;
}

// Right-handed perspective projection configured for Vulkan NDC:
// Y inverted (top-left origin), Z in [0, 1].
inline Mat4 perspective_vk(f32 fov_y_radians, f32 aspect, f32 z_near, f32 z_far) noexcept {
    const f32 safe_fov = (std::isfinite(fov_y_radians) && fov_y_radians > 1e-3f && fov_y_radians < (kPi - 1e-3f))
                             ? fov_y_radians
                             : (kPi * 0.5f);
    const f32 safe_aspect = (std::isfinite(aspect) && aspect > 0.01f) ? aspect : 1.0f;
    const f32 safe_near = (std::isfinite(z_near) && z_near > 1e-4f) ? z_near : 0.1f;
    f32 safe_far = std::isfinite(z_far) ? z_far : (safe_near + 1000.0f);
    if (std::abs(safe_near - safe_far) <= 1e-4f) {
        safe_far = safe_near + 1000.0f;
    }

    const f32 f = 1.0f / std::tan(safe_fov * 0.5f);
    Mat4 out{};
    out.m.fill(0.0f);
    out.at(0, 0) = f / safe_aspect;
    out.at(1, 1) = -f; // Vulkan clip-space Y points down
    out.at(2, 2) = safe_far / (safe_near - safe_far);
    out.at(2, 3) = -1.0f;
    out.at(3, 2) = (safe_far * safe_near) / (safe_near - safe_far);
    return out;
}

} // namespace gsr::math
