#pragma once

#include "gsr/core/types.hpp"

#include <array>

namespace gsr::formats {

// GoldSrc Studio Model (MDL v10, magic "IDST").
inline constexpr u32 kMdlMagicIdst = 0x54534449u; // 'I','D','S','T' little-endian
inline constexpr i32 kMdlVersionGoldSrc = 10;

struct Mdl10Header {
    u32 id = 0;
    i32 version = 0;
    std::array<char, 64> name{};
    i32 length = 0;
    Vec3 eye_position{};
    Vec3 min_bounds{};
    Vec3 max_bounds{};
    Vec3 bb_min{};
    Vec3 bb_max{};
    i32 flags = 0;
    i32 num_bones = 0;
    i32 bone_index = 0;
    i32 num_bone_controllers = 0;
    i32 bone_controller_index = 0;
    i32 num_hitboxes = 0;
    i32 hitbox_index = 0;
    i32 num_sequences = 0;
    i32 sequence_index = 0;
};

} // namespace gsr::formats
