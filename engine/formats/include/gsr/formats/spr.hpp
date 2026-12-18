#pragma once

#include "gsr/core/types.hpp"

#include <span>
#include <vector>

namespace gsr::formats {

// Classic GoldSrc Sprite format v2 (magic "IDSP").
inline constexpr u32 kSprMagicIdsp = 0x50534449u; // 'I','D','S','P' little-endian
inline constexpr i32 kSprVersionGoldSrc = 2;

// GoldSrc sprite_type orientation modes (spritegn.h)
enum class SprOrientation : i32 {
    VpParallelUpright  = 0,
    FacingUpright      = 1,
    VpParallel         = 2,
    Oriented           = 3,
    VpParallelOriented = 4
};

enum class SprTexFormat : i32 {
    Normal     = 0,
    Additive   = 1,
    IndexAlpha = 2,
    AlphaTest  = 3
};

enum class SprGroupKind : u8 {
    Single        = 0, // SPR_SINGLE (1 frame)
    AnimatedGroup = 1, // SPR_GROUP (interval-timed animation loop)
    Angled8       = 2  // SPR_ANGLED (8 directional 45-degree frames)
};

struct SprFrame {
    i32 origin_x = 0;
    i32 origin_y = 0;
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba8;
};

struct SprFrameGroup {
    SprGroupKind kind = SprGroupKind::Single;
    u32 first_frame = 0;  // Start index into `SprModel::frames`
    u32 frame_count = 1;  // 1 for Single, N for AnimatedGroup, 8 for Angled8
    // Cumulative end-time intervals in seconds (monotonic > 0) for `AnimatedGroup`.
    std::vector<f32> intervals;
};

struct SprModel {
    i32 sprite_type = 0;
    SprTexFormat tex_format = SprTexFormat::Normal;
    f32 bounding_radius = 0.0f;
    u32 max_width = 0;
    u32 max_height = 0;
    f32 beam_length = 0.0f;
    i32 sync_type = 0;
    std::vector<SprFrame> frames;
    std::vector<SprFrameGroup> groups;
};

// Decodes a GoldSrc SPR v2 file into RGBA8 frames and frame-group metadata.
[[nodiscard]] Result<SprModel> parse_spr2(std::span<const u8> bytes);

// Selects the active frame index into `spr.frames` for logical frame/group `group_index`,
// honoring `SPR_GROUP` cumulative frame intervals at `time_seconds` and `SPR_ANGLED`
// 8-way viewer azimuth (`relative_yaw_deg` in degrees, 0 = front, +45..+315 around Z).
[[nodiscard]] u32 select_spr2_frame(
    const SprModel& spr,
    u32 group_index,
    f32 time_seconds,
    f32 relative_yaw_deg = 0.0f
) noexcept;

// Computes orthonormal 3D quad basis vectors (`out_right_yup`, `out_up_yup`) in Y-up render space
// for all 5 GoldSrc sprite orientation modes (`VP_PARALLEL_UPRIGHT`, `FACING_UPRIGHT`, `VP_PARALLEL`,
// `ORIENTED`, and `VP_PARALLEL_ORIENTED`).
void compute_spr2_orientation_axes_yup(
    SprOrientation orientation,
    Vec3 sprite_pos_yup,
    Vec3 angles_goldsrc_deg,
    Vec3 cam_pos_yup,
    Vec3 cam_right_yup,
    Vec3 cam_up_yup,
    Vec3& out_right_yup,
    Vec3& out_up_yup
) noexcept;

} // namespace gsr::formats
