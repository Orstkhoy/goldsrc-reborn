#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/wad3.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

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
    i32 num_seq_groups = 0;
    i32 seq_group_index = 0;
    i32 num_textures = 0;
    i32 texture_index = 0;
    i32 texture_data_index = 0;
    i32 num_skin_ref = 0;
    i32 num_skin_families = 0;
    i32 skin_index = 0;
    i32 num_bodyparts = 0;
    i32 bodypart_index = 0;
};

struct MdlVertex {
    f32 pos[3];
    f32 normal[3];
    f32 uv[2];
};

struct MdlMeshBatch {
    u32 texture_index = 0;
    u32 first_index = 0;
    u32 index_count = 0;
};

struct Mdl10Model {
    std::string name;
    std::vector<MdlVertex> vertices;
    std::vector<u32> indices;
    std::vector<MdlMeshBatch> batches;
    std::vector<DecodedTexture> textures;
};

// Parses a GoldSrc MDL v10 model into posed rest-skeleton triangles + RGBA8 skins.
[[nodiscard]] Result<Mdl10Model> parse_mdl10(std::span<const u8> mdl_bytes);

} // namespace gsr::formats
