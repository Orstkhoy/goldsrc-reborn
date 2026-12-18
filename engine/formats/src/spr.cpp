#include "gsr/formats/spr.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gsr::formats {

namespace {

constexpr std::size_t kSprHeaderSize = 40;
constexpr std::size_t kMaxSprDecodedBytes = 128ull * 1024ull * 1024ull;

template <typename T>
T read_le(const u8* ptr) noexcept {
    T val{};
    std::memcpy(&val, ptr, sizeof(T));
    return val;
}

f32 sanitize_spr_f32(f32 v, f32 fallback = 0.0f) noexcept {
    return std::isfinite(v) ? v : fallback;
}

} // namespace

Result<SprModel> parse_spr2(std::span<const u8> bytes) {
    if (bytes.size() < kSprHeaderSize + 2) {
        return Error{"SPR buffer too small for header and palette"};
    }

    const u32 magic = read_le<u32>(bytes.data() + 0);
    const i32 version = read_le<i32>(bytes.data() + 4);
    if (magic != kSprMagicIdsp || version != kSprVersionGoldSrc) {
        return Error{"Not a valid GoldSrc SPR v2 (IDSP) file"};
    }

    SprModel out{};
    out.sprite_type = read_le<i32>(bytes.data() + 8);
    const i32 raw_fmt = read_le<i32>(bytes.data() + 12);
    if (raw_fmt < 0 || raw_fmt > 3) {
        return Error{"SPR texture format out of valid range"};
    }
    out.tex_format      = static_cast<SprTexFormat>(raw_fmt);
    out.bounding_radius = sanitize_spr_f32(read_le<f32>(bytes.data() + 16));
    const i32 raw_max_w = read_le<i32>(bytes.data() + 20);
    const i32 raw_max_h = read_le<i32>(bytes.data() + 24);
    out.max_width       = static_cast<u32>(raw_max_w > 0 ? raw_max_w : 0);
    out.max_height      = static_cast<u32>(raw_max_h > 0 ? raw_max_h : 0);
    const i32 num_frames = read_le<i32>(bytes.data() + 28);
    if (num_frames <= 0 || num_frames > 1024) {
        return Error{"SPR frame count out of valid range"};
    }
    out.beam_length = sanitize_spr_f32(read_le<f32>(bytes.data() + 32));
    out.sync_type   = read_le<i32>(bytes.data() + 36);

    std::size_t cursor = kSprHeaderSize;
    const u16 pal_count = read_le<u16>(bytes.data() + cursor);
    cursor += 2;
    if (pal_count == 0 || pal_count > 256u) {
        return Error{"SPR palette size out of valid range"};
    }
    const std::size_t pal_bytes = static_cast<std::size_t>(pal_count) * 3u;
    if (pal_bytes > bytes.size() - cursor) {
        return Error{"SPR palette truncated"};
    }
    const u8* palette = bytes.data() + cursor;
    cursor += pal_bytes;

    std::size_t total_decoded_bytes = 0;

    auto decode_single_frame = [&]() -> Result<SprFrame> {
        if (16u > bytes.size() - cursor) {
            return Error{"SPR frame header truncated"};
        }
        SprFrame f{};
        f.origin_x = read_le<i32>(bytes.data() + cursor + 0);
        f.origin_y = read_le<i32>(bytes.data() + cursor + 4);
        const i32 w = read_le<i32>(bytes.data() + cursor + 8);
        const i32 h = read_le<i32>(bytes.data() + cursor + 12);
        cursor += 16;

        if (w <= 0 || h <= 0 || w > 2048 || h > 2048) {
            return Error{"SPR frame dimensions invalid"};
        }
        const std::size_t px_count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
        if (px_count > bytes.size() - cursor) {
            return Error{"SPR frame pixels truncated"};
        }
        const std::size_t rgba_bytes = px_count * 4u;
        if (rgba_bytes > kMaxSprDecodedBytes - total_decoded_bytes) {
            return Error{"SPR aggregate decoded size exceeds 128 MB limit"};
        }
        total_decoded_bytes += rgba_bytes;

        f.width = static_cast<u32>(w);
        f.height = static_cast<u32>(h);
        f.rgba8.resize(rgba_bytes);

        const u8* src = bytes.data() + cursor;
        cursor += px_count;

        const u8 last_r = (pal_count > 0) ? palette[(pal_count - 1u) * 3u + 0u] : 255u;
        const u8 last_g = (pal_count > 0) ? palette[(pal_count - 1u) * 3u + 1u] : 255u;
        const u8 last_b = (pal_count > 0) ? palette[(pal_count - 1u) * 3u + 2u] : 255u;

        for (std::size_t i = 0; i < px_count; ++i) {
            const u8 idx = src[i];
            const std::size_t p_idx = (idx < pal_count) ? static_cast<std::size_t>(idx) : 0u;
            if (out.tex_format == SprTexFormat::IndexAlpha) {
                f.rgba8[i * 4 + 0] = last_r;
                f.rgba8[i * 4 + 1] = last_g;
                f.rgba8[i * 4 + 2] = last_b;
                f.rgba8[i * 4 + 3] = idx;
            } else if (out.tex_format == SprTexFormat::AlphaTest && idx == 255u) {
                f.rgba8[i * 4 + 0] = 0u;
                f.rgba8[i * 4 + 1] = 0u;
                f.rgba8[i * 4 + 2] = 0u;
                f.rgba8[i * 4 + 3] = 0u;
            } else {
                f.rgba8[i * 4 + 0] = palette[p_idx * 3 + 0];
                f.rgba8[i * 4 + 1] = palette[p_idx * 3 + 1];
                f.rgba8[i * 4 + 2] = palette[p_idx * 3 + 2];
                f.rgba8[i * 4 + 3] = 255u;
            }
        }
        return f;
    };

    out.groups.reserve(static_cast<std::size_t>(num_frames));
    constexpr std::size_t kMaxTotalFrames = 1024u;
    for (i32 fi = 0; fi < num_frames; ++fi) {
        if (out.frames.size() >= kMaxTotalFrames) {
            return Error{"SPR total frame count exceeds limit"};
        }
        if (4u > bytes.size() - cursor) {
            return Error{"SPR frame group header truncated"};
        }
        const i32 group = read_le<i32>(bytes.data() + cursor);
        cursor += 4;
        if (group == 0) {
            const u32 first = static_cast<u32>(out.frames.size());
            auto fr = decode_single_frame();
            if (!fr) return fr.error();
            out.frames.push_back(std::move(fr).value());
            out.groups.push_back(SprFrameGroup{SprGroupKind::Single, first, 1u, {}});
        } else if (group == 2) {
            // SPR_ANGLED: 8 directional frames immediately following the group type.
            constexpr std::size_t kAngledFrameCount = 8u;
            if (kAngledFrameCount > kMaxTotalFrames - out.frames.size()) {
                return Error{"SPR total frame count exceeds limit"};
            }
            const u32 first = static_cast<u32>(out.frames.size());
            for (std::size_t ai = 0; ai < kAngledFrameCount; ++ai) {
                auto fr = decode_single_frame();
                if (!fr) return fr.error();
                out.frames.push_back(std::move(fr).value());
            }
            out.groups.push_back(SprFrameGroup{SprGroupKind::Angled8, first, 8u, {}});
        } else if (group == 1) {
            if (4u > bytes.size() - cursor) {
                return Error{"SPR group sub-frame count truncated"};
            }
            const i32 sub_count = read_le<i32>(bytes.data() + cursor);
            cursor += 4;
            if (sub_count < 1 || sub_count > 1024) {
                return Error{"SPR group sub-frame count out of valid range"};
            }
            const std::size_t usub = static_cast<std::size_t>(sub_count);
            if (usub > (bytes.size() - cursor) / 4u) {
                return Error{"SPR group frame intervals truncated"};
            }
            if (usub > kMaxTotalFrames - out.frames.size()) {
                return Error{"SPR total frame count exceeds limit"};
            }
            std::vector<f32> intervals(usub);
            f32 prev_t = 0.0f;
            for (std::size_t si = 0; si < usub; ++si) {
                const f32 raw_iv = sanitize_spr_f32(read_le<f32>(bytes.data() + cursor + si * 4u));
                // GoldSrc dspriteinterval_t stores cumulative end timestamps; ensure strictly increasing > 0
                const f32 next_t = (raw_iv > prev_t + 1e-4f) ? raw_iv : (prev_t + 0.1f);
                intervals[si] = next_t;
                prev_t = next_t;
            }
            cursor += usub * 4u;

            const u32 first = static_cast<u32>(out.frames.size());
            for (i32 si = 0; si < sub_count; ++si) {
                auto fr = decode_single_frame();
                if (!fr) return fr.error();
                out.frames.push_back(std::move(fr).value());
            }
            out.groups.push_back(SprFrameGroup{
                SprGroupKind::AnimatedGroup,
                first,
                static_cast<u32>(sub_count),
                std::move(intervals)
            });
        } else {
            return Error{"SPR unknown frame group type"};
        }
    }

    if (out.frames.empty()) {
        return Error{"SPR contained no decodable frames"};
    }
    return out;
}

u32 select_spr2_frame(
    const SprModel& spr,
    u32 group_index,
    f32 time_seconds,
    f32 relative_yaw_deg
) noexcept {
    if (spr.frames.empty()) {
        return 0u;
    }
    if (spr.groups.empty()) {
        return group_index % static_cast<u32>(spr.frames.size());
    }
    const SprFrameGroup& grp = spr.groups[group_index % static_cast<u32>(spr.groups.size())];
    if (grp.frame_count <= 1u) {
        return std::min<u32>(grp.first_frame, static_cast<u32>(spr.frames.size() - 1u));
    }
    if (grp.kind == SprGroupKind::Angled8) {
        f32 deg = std::isfinite(relative_yaw_deg) ? std::fmod(relative_yaw_deg, 360.0f) : 0.0f;
        if (deg < 0.0f) deg += 360.0f;
        const u32 sector = static_cast<u32>(std::floor((deg + 22.5f) / 45.0f)) & 7u;
        return std::min<u32>(grp.first_frame + sector, static_cast<u32>(spr.frames.size() - 1u));
    }
    if (grp.kind == SprGroupKind::AnimatedGroup && !grp.intervals.empty()) {
        const f32 full_cycle = grp.intervals.back();
        if (full_cycle > 1e-5f && std::isfinite(time_seconds)) {
            f32 t = std::fmod(std::max(0.0f, time_seconds), full_cycle);
            for (std::size_t i = 0; i < grp.intervals.size(); ++i) {
                if (t < grp.intervals[i]) {
                    return std::min<u32>(grp.first_frame + static_cast<u32>(i),
                                         static_cast<u32>(spr.frames.size() - 1u));
                }
            }
        }
        return std::min<u32>(grp.first_frame + grp.frame_count - 1u,
                             static_cast<u32>(spr.frames.size() - 1u));
    }
    return std::min<u32>(grp.first_frame, static_cast<u32>(spr.frames.size() - 1u));
}

void compute_spr2_orientation_axes_yup(
    SprOrientation orientation,
    Vec3 sprite_pos_yup,
    Vec3 angles_goldsrc_deg,
    Vec3 cam_pos_yup,
    Vec3 cam_right_yup,
    Vec3 cam_up_yup,
    Vec3& out_right_yup,
    Vec3& out_up_yup
) noexcept {
    auto safe_norm = [](Vec3 v, Vec3 fallback) noexcept -> Vec3 {
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
            return fallback;
        }
        const f32 lsq = v.x * v.x + v.y * v.y + v.z * v.z;
        if (lsq < 1e-8f) {
            return fallback;
        }
        const f32 inv = 1.0f / std::sqrt(lsq);
        return {v.x * inv, v.y * inv, v.z * inv};
    };

    const Vec3 r_cam = safe_norm(cam_right_yup, {1.0f, 0.0f, 0.0f});
    const Vec3 u_cam = safe_norm(cam_up_yup, {0.0f, 1.0f, 0.0f});

    switch (orientation) {
        case SprOrientation::VpParallelUpright: {
            out_up_yup = {0.0f, 1.0f, 0.0f};
            out_right_yup = safe_norm({r_cam.x, 0.0f, r_cam.z}, {1.0f, 0.0f, 0.0f});
            return;
        }
        case SprOrientation::FacingUpright: {
            out_up_yup = {0.0f, 1.0f, 0.0f};
            const Vec3 to_spr_xz{
                sprite_pos_yup.x - cam_pos_yup.x,
                0.0f,
                sprite_pos_yup.z - cam_pos_yup.z
            };
            const Vec3 fwd_xz = safe_norm(to_spr_xz, {0.0f, 0.0f, -1.0f});
            out_right_yup = safe_norm(math::cross(fwd_xz, out_up_yup), {1.0f, 0.0f, 0.0f});
            return;
        }
        case SprOrientation::Oriented: {
            const f32 p = (std::isfinite(angles_goldsrc_deg.x) ? angles_goldsrc_deg.x : 0.0f) * math::kDegToRad;
            const f32 y = (std::isfinite(angles_goldsrc_deg.y) ? angles_goldsrc_deg.y : 0.0f) * math::kDegToRad;
            const f32 r = (std::isfinite(angles_goldsrc_deg.z) ? angles_goldsrc_deg.z : 0.0f) * math::kDegToRad;
            const f32 cp = std::cos(p), sp = std::sin(p);
            const f32 cy = std::cos(y), sy = std::sin(y);
            const f32 cr = std::cos(r), sr = std::sin(r);
            // GoldSrc AngleVectors right & up in Z-up, mapped to Y-up ({gx, gz, -gy})
            const Vec3 right_g{
                -sr * sp * cy + cr * sy,
                -sr * sp * sy - cr * cy,
                -sr * cp
            };
            const Vec3 up_g{
                 cr * sp * cy + sr * sy,
                 cr * sp * sy - sr * cy,
                 cr * cp
            };
            out_right_yup = safe_norm({right_g.x, right_g.z, -right_g.y}, {1.0f, 0.0f, 0.0f});
            out_up_yup    = safe_norm({up_g.x,    up_g.z,    -up_g.y},    {0.0f, 1.0f, 0.0f});
            return;
        }
        case SprOrientation::VpParallelOriented: {
            const f32 roll_rad = (std::isfinite(angles_goldsrc_deg.z) ? angles_goldsrc_deg.z : 0.0f) * math::kDegToRad;
            const f32 cr = std::cos(roll_rad);
            const f32 sr = std::sin(roll_rad);
            out_right_yup = safe_norm({
                r_cam.x * cr + u_cam.x * sr,
                r_cam.y * cr + u_cam.y * sr,
                r_cam.z * cr + u_cam.z * sr
            }, r_cam);
            out_up_yup = safe_norm({
                u_cam.x * cr - r_cam.x * sr,
                u_cam.y * cr - r_cam.y * sr,
                u_cam.z * cr - r_cam.z * sr
            }, u_cam);
            return;
        }
        case SprOrientation::VpParallel:
        default: {
            out_right_yup = r_cam;
            out_up_yup = u_cam;
            return;
        }
    }
}

} // namespace gsr::formats
