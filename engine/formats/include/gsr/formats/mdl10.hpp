#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/wad3.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::formats {

// GoldSrc Studio Model (MDL v10, magic "IDST").
inline constexpr u32 kMdlMagicIdst = 0x54534449u; // 'I','D','S','T' little-endian
inline constexpr i32 kMdlVersionGoldSrc = 10;

// GoldSrc studio texture flags (mstudiotexture_t::flags)
inline constexpr u32 kStudioNfFlatshade  = 0x0001u;
inline constexpr u32 kStudioNfChrome     = 0x0002u;
inline constexpr u32 kStudioNfFullbright = 0x0004u;
inline constexpr u32 kStudioNfAdditive   = 0x0020u;
inline constexpr u32 kStudioNfMasked     = 0x0040u;

// GoldSrc studio sequence flags (mstudioseqdesc_t::flags)
inline constexpr i32 kStudioLooping      = 0x0001;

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

struct MdlBone {
    std::string name;
    i32 parent = -1;
    i32 flags = 0;
    std::array<i32, 6> bone_controller{};
    std::array<f32, 6> value{};
    std::array<f32, 6> scale{};
};

struct MdlBoneAnim {
    std::array<std::vector<i16>, 6> channels;
};

struct MdlSequence {
    std::string label;
    f32 fps = 30.0f;
    i32 flags = 0;
    i32 num_frames = 1;
    i32 num_blends = 1;
    i32 seq_group = 0;
    std::vector<MdlBoneAnim> bone_anims;
};

struct MdlRawVertex {
    Vec3 pos_local{};
    Vec3 norm_local{};
    Vec2 uv{};
    u8 pos_bone = 0;
    u8 norm_bone = 0;
};

struct MdlBoneMatrix {
    f32 m[3][4]{};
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
    std::vector<MdlBone> bones;
    std::vector<MdlSequence> sequences;
    std::vector<MdlRawVertex> raw_vertices;
    bool uses_external_textures = false;
};

// Derives the GoldSrc external texture model path (e.g. "models/barney.mdl" -> "models/barneyT.mdl").
[[nodiscard]] std::string make_external_texture_mdl_path(std::string_view mdl_path);

// Parses a GoldSrc MDL v10 model (with optional external *T.mdl textures) into skeleton,
// RLE animation sequences, raw local vertices, posed rest-skeleton triangles, and RGBA8 skins.
[[nodiscard]] Result<Mdl10Model> parse_mdl10(
    std::span<const u8> mdl_bytes,
    std::span<const u8> external_tex_bytes = {}
);

// Evaluates smoothly interpolated world-space bone matrices (GoldSrc Z-up) at time_seconds.
void evaluate_mdl10_pose(
    const Mdl10Model& model,
    u32 sequence_index,
    f32 time_seconds,
    std::vector<MdlBoneMatrix>& out_world_bones,
    bool force_loop = true
);

// Skins raw MDL vertices by world_bones, converts GoldSrc Z-up -> Vulkan Y-up, rotates by yaw_radians
// around +Y, and translates by world_origin_yup.
void skin_mdl10_vertices(
    const Mdl10Model& model,
    std::span<const MdlBoneMatrix> world_bones,
    std::vector<MdlVertex>& out_vertices,
    Vec3 world_origin_yup = {},
    f32 yaw_radians = 0.0f
);

} // namespace gsr::formats
