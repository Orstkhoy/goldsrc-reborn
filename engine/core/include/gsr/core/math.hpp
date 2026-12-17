#pragma once

#include "gsr/core/types.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::math {

inline constexpr f32 kPi = 3.14159265358979323846f;
inline constexpr f32 kDegToRad = kPi / 180.0f;
inline constexpr f32 kRadToDeg = 180.0f / kPi;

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

// Row-major 3x4 affine transform matrix matching GoldSrc mathlib.c / StudioModel bone matrices.
struct Mat3x4 {
    std::array<std::array<f32, 4>, 3> m = {{
        {{1.0f, 0.0f, 0.0f, 0.0f}},
        {{0.0f, 1.0f, 0.0f, 0.0f}},
        {{0.0f, 0.0f, 1.0f, 0.0f}}
    }};

    f32* operator[](std::size_t row) noexcept { return m[row].data(); }
    const f32* operator[](std::size_t row) const noexcept { return m[row].data(); }
};

struct Quaternion {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
    f32 w = 1.0f;
};

inline Vec3 add(Vec3 a, Vec3 b) noexcept {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

inline Vec3 sub(Vec3 a, Vec3 b) noexcept {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline Vec3 scale(Vec3 v, f32 s) noexcept {
    return {v.x * s, v.y * s, v.z * s};
}

inline f32 dot(Vec3 a, Vec3 b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline f32 length_sq(Vec3 v) noexcept {
    return dot(v, v);
}

inline f32 length(Vec3 v) noexcept {
    return std::sqrt(dot(v, v));
}

inline f32 distance(Vec3 a, Vec3 b) noexcept {
    return length(sub(a, b));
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
    if (!(len > 1e-6f)) {
        return {0.0f, 1.0f, 0.0f};
    }
    const f32 inv = 1.0f / len;
    return {v.x * inv, v.y * inv, v.z * inv};
}

// GoldSrc Z-up AngleVectors (angles_deg = {pitch, yaw, roll} in degrees; +pitch looks down).
inline void angle_vectors_goldsrc(
    Vec3 angles_deg,
    Vec3* out_forward,
    Vec3* out_right = nullptr,
    Vec3* out_up = nullptr
) noexcept {
    const f32 pitch = angles_deg.x * kDegToRad;
    const f32 yaw   = angles_deg.y * kDegToRad;
    const f32 roll  = angles_deg.z * kDegToRad;

    const f32 sp = std::sin(pitch);
    const f32 cp = std::cos(pitch);
    const f32 sy = std::sin(yaw);
    const f32 cy = std::cos(yaw);
    const f32 sr = std::sin(roll);
    const f32 cr = std::cos(roll);

    if (out_forward) {
        *out_forward = {cp * cy, cp * sy, -sp};
    }
    if (out_right) {
        *out_right = {
            -1.0f * sr * sp * cy + -1.0f * cr * -sy,
            -1.0f * sr * sp * sy + -1.0f * cr * cy,
            -1.0f * sr * cp
        };
    }
    if (out_up) {
        *out_up = {
            cr * sp * cy + -sr * -sy,
            cr * sp * sy + -sr * cy,
            cr * cp
        };
    }
}

// GoldSrc Z-up VectorAngles: converts a forward vector into {pitch_deg, yaw_deg, 0}
// matching AngleVectors convention (+pitch looks down, yaw in [0, 360)).
inline Vec3 vector_angles_goldsrc(Vec3 forward) noexcept {
    if (std::abs(forward.x) <= 1e-6f && std::abs(forward.y) <= 1e-6f) {
        const f32 pitch = (forward.z > 0.0f) ? -90.0f : ((forward.z < 0.0f) ? 90.0f : 0.0f);
        return {pitch, 0.0f, 0.0f};
    }
    f32 yaw = std::atan2(forward.y, forward.x) * kRadToDeg;
    if (yaw < 0.0f) {
        yaw += 360.0f;
    }
    const f32 horiz = std::sqrt(forward.x * forward.x + forward.y * forward.y);
    const f32 pitch = std::atan2(-forward.z, horiz) * kRadToDeg;
    return {pitch, yaw, 0.0f};
}

inline Quaternion quat_normalize(Quaternion q) noexcept {
    const f32 n2 = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (!(n2 > 1e-12f)) {
        return {0.0f, 0.0f, 0.0f, 1.0f};
    }
    const f32 inv = 1.0f / std::sqrt(n2);
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}

// GoldSrc StudioModel AngleQuaternion (Euler radians X=roll, Y=pitch, Z=yaw).
inline Quaternion quat_from_euler_rad(f32 rx, f32 ry, f32 rz) noexcept {
    const f32 hx = rx * 0.5f;
    const f32 hy = ry * 0.5f;
    const f32 hz = rz * 0.5f;
    const f32 sx = std::sin(hx), cx = std::cos(hx);
    const f32 sy = std::sin(hy), cy = std::cos(hy);
    const f32 sz = std::sin(hz), cz = std::cos(hz);
    return {
        sx * cy * cz - cx * sy * sz,
        cx * sy * cz + sx * cy * sz,
        cx * cy * sz - sx * sy * cz,
        cx * cy * cz + sx * sy * sz
    };
}

// Shortest-arc QuaternionSlerp matching GoldSrc mathlib.c.
inline Quaternion quat_slerp(Quaternion p, Quaternion q, f32 t) noexcept {
    const f32 clamped_t = std::clamp(t, 0.0f, 1.0f);
    f32 cosom = p.x * q.x + p.y * q.y + p.z * q.z + p.w * q.w;
    if (cosom < 0.0f) {
        cosom = -cosom;
        q = {-q.x, -q.y, -q.z, -q.w};
    }

    f32 sclp = 1.0f - clamped_t;
    f32 sclq = clamped_t;
    if ((1.0f - cosom) > 1e-5f) {
        const f32 omega = std::acos(std::clamp(cosom, -1.0f, 1.0f));
        const f32 sinom = std::sin(omega);
        if (std::abs(sinom) > 1e-6f) {
            sclp = std::sin((1.0f - clamped_t) * omega) / sinom;
            sclq = std::sin(clamped_t * omega) / sinom;
        }
    }
    return quat_normalize({
        sclp * p.x + sclq * q.x,
        sclp * p.y + sclq * q.y,
        sclp * p.z + sclq * q.z,
        sclp * p.w + sclq * q.w
    });
}

inline Mat3x4 mat3x4_identity() noexcept {
    return Mat3x4{};
}

inline Mat3x4 mat3x4_from_quat_pos(Quaternion q, Vec3 pos) noexcept {
    q = quat_normalize(q);
    Mat3x4 out{};
    out[0][0] = 1.0f - 2.0f * q.y * q.y - 2.0f * q.z * q.z;
    out[1][0] = 2.0f * q.x * q.y + 2.0f * q.w * q.z;
    out[2][0] = 2.0f * q.x * q.z - 2.0f * q.w * q.y;

    out[0][1] = 2.0f * q.x * q.y - 2.0f * q.w * q.z;
    out[1][1] = 1.0f - 2.0f * q.x * q.x - 2.0f * q.z * q.z;
    out[2][1] = 2.0f * q.y * q.z + 2.0f * q.w * q.x;

    out[0][2] = 2.0f * q.x * q.z + 2.0f * q.w * q.y;
    out[1][2] = 2.0f * q.y * q.z - 2.0f * q.w * q.x;
    out[2][2] = 1.0f - 2.0f * q.x * q.x - 2.0f * q.y * q.y;

    out[0][3] = pos.x;
    out[1][3] = pos.y;
    out[2][3] = pos.z;
    return out;
}

inline Mat3x4 mat3x4_from_angles_pos_goldsrc(Vec3 angles_deg, Vec3 pos) noexcept {
    // GoldSrc AngleMatrix: angles_deg = {pitch(Y), yaw(Z), roll(X)}
    const Quaternion q = quat_from_euler_rad(
        angles_deg.z * kDegToRad,
        angles_deg.x * kDegToRad,
        angles_deg.y * kDegToRad
    );
    return mat3x4_from_quat_pos(q, pos);
}

inline Mat3x4 mat3x4_concat(const Mat3x4& a, const Mat3x4& b) noexcept {
    Mat3x4 out{};
    for (std::size_t r = 0; r < 3; ++r) {
        out[r][0] = a[r][0] * b[0][0] + a[r][1] * b[1][0] + a[r][2] * b[2][0];
        out[r][1] = a[r][0] * b[0][1] + a[r][1] * b[1][1] + a[r][2] * b[2][1];
        out[r][2] = a[r][0] * b[0][2] + a[r][1] * b[1][2] + a[r][2] * b[2][2];
        out[r][3] = a[r][0] * b[0][3] + a[r][1] * b[1][3] + a[r][2] * b[2][3] + a[r][3];
    }
    return out;
}

inline Vec3 mat3x4_transform_point(const Mat3x4& mat, Vec3 p) noexcept {
    return {
        p.x * mat[0][0] + p.y * mat[0][1] + p.z * mat[0][2] + mat[0][3],
        p.x * mat[1][0] + p.y * mat[1][1] + p.z * mat[1][2] + mat[1][3],
        p.x * mat[2][0] + p.y * mat[2][1] + p.z * mat[2][2] + mat[2][3]
    };
}

inline Vec3 mat3x4_transform_vector(const Mat3x4& mat, Vec3 v) noexcept {
    return {
        v.x * mat[0][0] + v.y * mat[0][1] + v.z * mat[0][2],
        v.x * mat[1][0] + v.y * mat[1][1] + v.z * mat[1][2],
        v.x * mat[2][0] + v.y * mat[2][1] + v.z * mat[2][2]
    };
}

// GoldSrc VectorITransform (assumes orthonormal 3x3 rotation part).
inline Vec3 mat3x4_inverse_transform_point(const Mat3x4& mat, Vec3 p) noexcept {
    const f32 dx = p.x - mat[0][3];
    const f32 dy = p.y - mat[1][3];
    const f32 dz = p.z - mat[2][3];
    return {
        dx * mat[0][0] + dy * mat[1][0] + dz * mat[2][0],
        dx * mat[0][1] + dy * mat[1][1] + dz * mat[2][1],
        dx * mat[0][2] + dy * mat[1][2] + dz * mat[2][2]
    };
}

// GoldSrc VectorIRotate (assumes orthonormal 3x3 rotation part).
inline Vec3 mat3x4_inverse_rotate_vector(const Mat3x4& mat, Vec3 v) noexcept {
    return {
        v.x * mat[0][0] + v.y * mat[1][0] + v.z * mat[2][0],
        v.x * mat[0][1] + v.y * mat[1][1] + v.z * mat[2][1],
        v.x * mat[0][2] + v.y * mat[1][2] + v.z * mat[2][2]
    };
}

// Classic Quake / GoldSrc BoxOnPlaneSide (plane equation: dot(normal, x) - dist = 0).
// Returns: 1 = strictly in front, 2 = strictly behind, 3 = straddles plane.
inline int box_on_plane_side(Vec3 emins, Vec3 emaxs, Vec3 plane_normal, f32 plane_dist) noexcept {
    Vec3 corner_max{};
    Vec3 corner_min{};
    corner_max.x = (plane_normal.x < 0.0f) ? emins.x : emaxs.x;
    corner_min.x = (plane_normal.x < 0.0f) ? emaxs.x : emins.x;
    corner_max.y = (plane_normal.y < 0.0f) ? emins.y : emaxs.y;
    corner_min.y = (plane_normal.y < 0.0f) ? emaxs.y : emins.y;
    corner_max.z = (plane_normal.z < 0.0f) ? emins.z : emaxs.z;
    corner_min.z = (plane_normal.z < 0.0f) ? emaxs.z : emins.z;

    const f32 dist1 = dot(plane_normal, corner_max);
    const f32 dist2 = dot(plane_normal, corner_min);

    int sides = 0;
    if (dist1 >= plane_dist) {
        sides |= 1;
    }
    if (dist2 < plane_dist) {
        sides |= 2;
    }
    return sides;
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
    const f32 safe_far = (std::isfinite(z_far) && z_far > safe_near + 1e-4f)
                             ? z_far
                             : (safe_near + 1000.0f);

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
