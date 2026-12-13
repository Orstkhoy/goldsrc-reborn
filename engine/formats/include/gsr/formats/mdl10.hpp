#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/wad3.hpp"

#include <array>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::formats {

// GoldSrc Studio Model (MDL v10, magic "IDST").
inline constexpr u32 kMdlMagicIdst = 0x54534449u; // 'I','D','S','T' little-endian
inline constexpr i32 kMdlVersionGoldSrc = 10;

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

struct MdlBone {
    std::string name;
    i32 parent = -1;
    f32 value[6]{}; // Rest-pose tx, ty, tz, rx, ry, rz
    f32 scale[6]{}; // Per-channel RLE delta scales
};

struct MdlBoneFramePose {
    Vec3 pos{};
    Vec3 rot_rad{};
};

struct MdlAnimEvent {
    i32 frame = 0;
    i32 event = 0;
    std::string options;
};

struct MdlSequence {
    std::string name;
    f32 fps = 30.0f;
    u32 num_frames = 1;
    bool looping = true;
    bool has_anim_data = false;
    // Flattened [frame * num_bones + bone] pre-decoded RLE channel poses for fast quaternion slerp!
    std::vector<MdlBoneFramePose> frames;
    std::vector<MdlAnimEvent> events;
};

struct MdlSkinnedVertexRef {
    Vec3 local_pos{};
    Vec3 local_normal{};
    Vec2 uv{};
    u8 pos_bone = 0;
    u8 norm_bone = 0;
    bool chrome = false;
};

// Complete animated GoldSrc MDL v10 rig (supports RLE mstudioanimvalue_t + quaternion slerp + *T.mdl skins).
struct Mdl10Model {
    std::string name;
    std::vector<MdlVertex> vertices;      // Rest-pose / current evaluated vertices
    std::vector<u32> indices;
    std::vector<MdlMeshBatch> batches;
    std::vector<DecodedTexture> textures;
    std::vector<u32> texture_flags; // Raw GoldSrc STUDIO_NF_* flags per texture (0x0002 = STUDIO_NF_CHROME)

    std::vector<MdlBone> bones;
    std::vector<MdlSequence> sequences;
    std::vector<MdlSkinnedVertexRef> skinned_verts;
};

// Parses a GoldSrc MDL v10 file (and optional sibling *T.mdl texture model).
[[nodiscard]] Result<Mdl10Model> parse_mdl10(
    std::span<const u8> mdl_bytes,
    std::span<const u8> ext_texture_mdl_bytes = {},
    std::span<const std::span<const u8>> ext_seqgroup_mdls = {},
    i32 body_index = 0
);

// Evaluates smooth quaternion-slerp interpolated bone transforms for a sequence at `time_seconds`
// and writes posed Vulkan Y-up vertices into `out_vertices`.
void evaluate_mdl10_pose(
    const Mdl10Model& model,
    u32 sequence_index,
    f32 time_seconds,
    std::vector<MdlVertex>& out_vertices
);

// Searches `model.sequences` case-insensitively: first exact match against any hint,
// then substring match against any hint. Returns the sequence index or -1 if not found.
[[nodiscard]] i32 find_mdl_sequence(
    const Mdl10Model& model,
    std::initializer_list<std::string_view> hints
) noexcept;

} // namespace gsr::formats
