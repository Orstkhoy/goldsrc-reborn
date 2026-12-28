#pragma once

#include "gsr/core/math.hpp"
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

// GoldSrc Studio Bone Controller Motion Flags (studio.h)
inline constexpr i32 kStudioCtrlX     = 0x0001;
inline constexpr i32 kStudioCtrlY     = 0x0002;
inline constexpr i32 kStudioCtrlZ     = 0x0004;
inline constexpr i32 kStudioCtrlXR    = 0x0008;
inline constexpr i32 kStudioCtrlYR    = 0x0010;
inline constexpr i32 kStudioCtrlZR    = 0x0020;
inline constexpr i32 kStudioCtrlRLoop = 0x8000;

// GoldSrc Studio Hitbox Groups (HITGROUP_* in monsters.h / player.h)
inline constexpr i32 kHitGroupGeneric  = 0;
inline constexpr i32 kHitGroupHead     = 1;
inline constexpr i32 kHitGroupChest    = 2;
inline constexpr i32 kHitGroupStomach  = 3;
inline constexpr i32 kHitGroupLeftArm  = 4;
inline constexpr i32 kHitGroupRightArm = 5;
inline constexpr i32 kHitGroupLeftLeg  = 6;
inline constexpr i32 kHitGroupRightLeg = 7;
inline constexpr i32 kHitGroupShield   = 8;

struct MdlVertex {
    f32 pos[3];
    f32 normal[3];
    f32 uv[2];
};

struct MdlMeshBatch {
    u32 texture_index = 0;
    u32 first_index = 0;
    u32 index_count = 0;
    u16 skin_ref = 0;
};

// Note: Keep `name`, `parent`, `value`, `scale` first to preserve existing aggregate initializers.
struct MdlBone {
    std::string name;
    i32 parent = -1;
    f32 value[6]{}; // Rest-pose tx, ty, tz, rx, ry, rz
    f32 scale[6]{}; // Per-channel RLE delta scales
    i32 flags = 0;
    i32 bone_controller[6]{-1, -1, -1, -1, -1, -1};
};

// mstudiobonecontroller_t (24 bytes)
struct MdlBoneController {
    i32 bone = -1;
    i32 type = 0;
    f32 start = 0.0f; // Degrees for XR/YR/ZR, GoldSrc units for X/Y/Z
    f32 end = 0.0f;
    i32 rest = 0;
    i32 index = 0;    // 0..3 = entity controller[0..3], 4 = mouth [0..64]
};

// Runtime controller state matching entity_state_t::controller[4] + mouth
struct MdlControllerValues {
    std::array<u8, 4> controllers = {127u, 127u, 127u, 127u};
    u8 mouth = 0u; // 0..64

    static constexpr MdlControllerValues neutral() noexcept {
        return MdlControllerValues{};
    }

    // Encodes a desired angle/offset within [bc.start, bc.end] into the u8 wire value (0..255 or 0..64 for mouth).
    static u8 encode_value(const MdlBoneController& bc, f32 desired_deg_or_units) noexcept;
};

// mstudiobbox_t (32 bytes): per-bone OBB hitbox in bone-local GoldSrc space
struct MdlHitbox {
    i32 bone = 0;
    i32 group = kHitGroupGeneric;
    Vec3 bbmin{};
    Vec3 bbmax{};
};

struct MdlHitboxRayHit {
    bool hit = false;
    f32 fraction = 1.0f;
    f32 distance = 0.0f;
    i32 hitbox_index = -1;
    i32 bone = -1;
    i32 hitgroup = kHitGroupGeneric;
    Vec3 hit_point_goldsrc{};
    Vec3 hit_normal_goldsrc{0.0f, 0.0f, 1.0f};
};

// mstudioattachment_t (88 bytes): muzzle flash, brass ejection, laser emitter anchor in bone-local GoldSrc space
struct MdlAttachment {
    std::string name;
    i32 type = 0;
    i32 bone = 0;
    Vec3 org{};
    f32 vectors[3][3]{};
};

struct MdlSubmodelBatchSpan {
    std::string name;
    u32 first_batch = 0; // Index into Mdl10Model::all_submodel_batches
    u32 batch_count = 0;
};

struct MdlBodypart {
    std::string name;
    i32 base = 1;
    std::vector<MdlSubmodelBatchSpan> submodels;
};

struct MdlBoneFramePose {
    Vec3 pos{};
    Vec3 rot_rad{};
};

// GoldSrc model-space (Z-up) 3x4 affine bone transform used for skeletal hierarchy and STUDIO_MERGE attachments.
struct MdlBoneMatrix {
    f32 mat[3][4]{};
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
    // Flattened [(blend * num_frames + frame) * num_bones + bone] pre-decoded RLE channel poses for fast quaternion slerp!
    std::vector<MdlBoneFramePose> frames;
    std::vector<MdlAnimEvent> events;
    u32 num_blends = 1;
    i32 activity = 0;
    i32 act_weight = 0;
    Vec3 linear_movement_goldsrc{};
};

struct MdlSkinnedVertexRef {
    Vec3 local_pos{};
    Vec3 local_normal{};
    Vec2 uv{};
    u8 pos_bone = 0;
    u8 norm_bone = 0;
    bool chrome = false;
};

// Complete animated GoldSrc MDL v10 rig (supports multi-blend RLE mstudioanimvalue_t, two-layer gait/upper skeleton,
// STUDIO_MERGE p_*.mdl attachments, quaternion slerp, per-bone OBB hitboxes, attachments, bone controllers 0..4,
// multi-submodel bodygroups, skin families, and *T.mdl / IDSQ *01.mdl companions).
struct Mdl10Model;

// The vertices of all parts that `body_value` does not show, like the pistol in the holster of a guard who holds it.
[[nodiscard]] std::vector<u32> hidden_mdl10_body_vertices(const Mdl10Model& model, i32 body_value);

struct Mdl10Model {
    std::string name;
    Vec3 eye_position_goldsrc{};
    Vec3 hull_min_goldsrc{};
    Vec3 hull_max_goldsrc{};
    Vec3 bbmin_goldsrc{};
    Vec3 bbmax_goldsrc{};
    i32 header_flags = 0;

    std::vector<MdlVertex> vertices;      // Rest-pose / current evaluated vertices
    std::vector<u32> indices;
    std::vector<MdlMeshBatch> batches;    // Active batches for initial `body_index` & skin family 0
    std::vector<DecodedTexture> textures;
    std::vector<u32> texture_flags;       // Raw GoldSrc STUDIO_NF_* flags per texture (0x0002 = STUDIO_NF_CHROME)

    u32 num_skin_ref = 0;
    u32 num_skin_families = 0;
    std::vector<u16> skin_families;       // Flattened [skin_family * num_skin_ref + skin_ref] -> texture_index

    std::vector<MdlBodypart> bodyparts;
    std::vector<MdlMeshBatch> all_submodel_batches;

    std::vector<MdlBone> bones;
    std::vector<MdlBoneController> bone_controllers;
    std::vector<MdlHitbox> hitboxes;
    std::vector<MdlAttachment> attachments;
    std::vector<MdlSequence> sequences;
    std::vector<MdlSkinnedVertexRef> skinned_verts;
};

// Parses a GoldSrc MDL v10 file (and optional sibling *T.mdl texture model + IDSQ *01..*08 sequence groups).
[[nodiscard]] Result<Mdl10Model> parse_mdl10(
    std::span<const u8> mdl_bytes,
    std::span<const u8> ext_texture_mdl_bytes = {},
    std::span<const std::span<const u8>> ext_seqgroup_mdls = {},
    i32 body_index = 0
);

// Resolves a mesh `skin_ref` through `model.skin_families` for `skin_family` (`pev->skin`), clamping out-of-range families to 0.
[[nodiscard]] u32 resolve_mdl10_skin_texture(
    const Mdl10Model& model,
    u16 skin_ref,
    i32 skin_family = 0
) noexcept;

// Computes updated `pev->body` integer when setting `bodypart_index` to `submodel_index` (`SetBodygroup` in animation.cpp).
[[nodiscard]] i32 calc_mdl10_body_value(
    const Mdl10Model& model,
    i32 current_body,
    u32 bodypart_index,
    i32 submodel_index
) noexcept;

// Selects active draw batches for any runtime `body_value` (`pev->body`) and `skin_family` (`pev->skin`) without re-parsing.
void select_mdl10_body_batches(
    const Mdl10Model& model,
    i32 body_value,
    i32 skin_family,
    std::vector<MdlMeshBatch>& out_batches
);

// Evaluates smooth quaternion-slerp interpolated bone transforms for a single sequence at `time_seconds`
// (with optional `pitch_blend_01` in [0..1] and optional `controllers`) and writes posed Vulkan Y-up vertices into `out_vertices`.
void evaluate_mdl10_pose(
    const Mdl10Model& model,
    u32 sequence_index,
    f32 time_seconds,
    std::vector<MdlVertex>& out_vertices,
    f32 pitch_blend_01 = 0.5f,
    const MdlControllerValues* controllers = nullptr,
    std::vector<MdlBoneMatrix>* out_bone_matrices = nullptr
);

// Evaluates GoldSrc two-layer skeletal animation (`gaitsequence` driving pelvis/legs while `upper_sequence_index`
// drives spine/clavicles/arms/head with multi-blend pitch [0..1] and optional `controllers` 0..3 + mouth 4)
// and optionally outputs evaluated GoldSrc model-space bone matrices for `STUDIO_MERGE`, attachments, and OBB hitboxes.
void evaluate_mdl10_layered_pose(
    const Mdl10Model& model,
    u32 gait_sequence_index,
    f32 gait_time_seconds,
    u32 upper_sequence_index,
    f32 upper_time_seconds,
    f32 pitch_blend_01,
    bool prefer_upper_when_unsplit,
    std::vector<MdlVertex>& out_vertices,
    std::vector<MdlBoneMatrix>* out_bone_matrices = nullptr,
    const MdlControllerValues* controllers = nullptr
);

// Evaluates a GoldSrc `STUDIO_MERGE` (`MOVETYPE_FOLLOW`) third-person weapon/attachment model (`models/p_*.mdl`)
// by binding bones matching `parent_model` bone names (e.g. "Bip01 R Hand") directly to `parent_bone_matrices`.
// Writes posed Y-up vertices in `parent_model`'s model space and returns true when >= 1 bone matched.
[[nodiscard]] bool evaluate_mdl10_merged_pose(
    const Mdl10Model& attachment_model,
    const Mdl10Model& parent_model,
    std::span<const MdlBoneMatrix> parent_bone_matrices,
    std::vector<MdlVertex>& out_vertices
);

// Evaluates a Studio attachment (`mstudioattachment_t`, e.g., 0 = muzzle flash, 1 = brass ejection) in model-local GoldSrc space.
[[nodiscard]] bool evaluate_mdl10_attachment_goldsrc(
    const Mdl10Model& model,
    std::span<const MdlBoneMatrix> bone_matrices,
    u32 attachment_index,
    Vec3& out_pos_goldsrc,
    Vec3* out_forward_goldsrc = nullptr
) noexcept;

// Evaluates a Studio attachment directly in model-local Y-up render space.
[[nodiscard]] bool evaluate_mdl10_attachment_yup(
    const Mdl10Model& model,
    std::span<const MdlBoneMatrix> bone_matrices,
    u32 attachment_index,
    Vec3& out_pos_yup
) noexcept;

// Extracts the evaluated right-hand bone position in `parent_model`'s Y-up model space for fallback attachments.
[[nodiscard]] bool find_mdl10_hand_anchor_yup(
    const Mdl10Model& parent_model,
    std::span<const MdlBoneMatrix> parent_bone_matrices,
    Vec3& out_pos_yup
) noexcept;

// Raycasts a segment `ray_start_goldsrc -> ray_end_goldsrc` against all posed per-bone `mstudiobbox_t` OBB hitboxes
// given an arbitrary GoldSrc `entity_world_from_model` transform.
[[nodiscard]] MdlHitboxRayHit raycast_mdl10_hitboxes_goldsrc(
    const Mdl10Model& model,
    std::span<const MdlBoneMatrix> bone_matrices,
    const math::Mat3x4& entity_world_from_model_goldsrc,
    Vec3 ray_start_goldsrc,
    Vec3 ray_end_goldsrc,
    f32 extra_inflate_units = 0.0f,
    bool allow_shield_hitbox = false
) noexcept;

// Convenience overload for yaw-oriented players, NPCs, and bots positioned at `entity_origin_goldsrc`
// with GoldSrc Z-axis rotation `entity_yaw_radians` (0 = +X east, pi/2 = +Y north).
[[nodiscard]] MdlHitboxRayHit raycast_mdl10_hitboxes_goldsrc(
    const Mdl10Model& model,
    std::span<const MdlBoneMatrix> bone_matrices,
    Vec3 entity_origin_goldsrc,
    f32 entity_yaw_radians,
    Vec3 ray_start_goldsrc,
    Vec3 ray_end_goldsrc,
    f32 extra_inflate_units = 0.0f,
    bool allow_shield_hitbox = false
) noexcept;

// Authentic GoldSrc / CS 1.6 hitgroup damage multiplier (HEAD=4.0x, CHEST=1.0x, STOMACH=1.25x, limbs=0.75x, SHIELD=0.0x).
[[nodiscard]] f32 hitgroup_damage_multiplier_goldsrc(i32 hitgroup) noexcept;

// Recomputes dynamic viewer-relative spherical environment reflection UVs (`STUDIO_NF_CHROME`, GoldSrc `StudioSetupChrome`)
// for all vertices flagged `skinned_verts[i].chrome == true`, given `viewer_right_model_yup` and `viewer_up_model_yup`
// expressed in the model's local Y-up coordinate space.
void apply_mdl10_viewer_chrome_uvs(
    const Mdl10Model& model,
    Vec3 viewer_right_model_yup,
    Vec3 viewer_up_model_yup,
    std::span<MdlVertex> inout_vertices
) noexcept;

// Searches `model.sequences` case-insensitively: first exact match against any hint,
// then substring match against any hint. Returns the sequence index or -1 if not found.
[[nodiscard]] i32 find_mdl_sequence(
    const Mdl10Model& model,
    std::initializer_list<std::string_view> hints
) noexcept;

} // namespace gsr::formats
