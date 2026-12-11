#include "gsr/formats/mdl10.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gsr::formats {

namespace {

constexpr std::size_t kMdlHeaderMinSize     = 212;
constexpr std::size_t kMdlTexHeaderMinSize  = 204;
constexpr std::size_t kStudioBoneSize       = 112;
constexpr std::size_t kStudioSeqDescSize    = 176;
constexpr std::size_t kStudioAnimSize       = 12;
constexpr std::size_t kStudioTextureSize    = 80;
constexpr std::size_t kStudioBodypartSize   = 76;
constexpr std::size_t kStudioModelSize      = 112;
constexpr std::size_t kStudioMeshSize       = 20;
constexpr std::size_t kMaxSequences         = 512;
constexpr i32         kMaxSequenceFrames    = 16384;

template <typename T>
T read_le(const u8* ptr) noexcept {
    T v{};
    std::memcpy(&v, ptr, sizeof(T));
    return v;
}

std::string read_fixed_name(const u8* ptr, std::size_t max_len) {
    const char* raw = reinterpret_cast<const char*>(ptr);
    std::size_t len = 0;
    while (len < max_len && raw[len] != '\0') {
        ++len;
    }
    return std::string(raw, len);
}

Vec3 goldsrc_to_yup(Vec3 g) noexcept {
    return {g.x, g.z, -g.y};
}

struct Quat {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
    f32 w = 1.0f;
};

Quat normalize_quat(Quat q) noexcept {
    const f32 len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len <= 1e-7f) {
        return {0.0f, 0.0f, 0.0f, 1.0f};
    }
    const f32 inv = 1.0f / len;
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}

// Converts GoldSrc Euler radians (rx=roll, ry=pitch, rz=yaw) to unit quaternion
// matching intrinsic ZYX composition R_z(rz) * R_y(ry) * R_x(rx).
Quat euler_to_quat(Vec3 rot_rad) noexcept {
    const f32 hx = rot_rad.x * 0.5f;
    const f32 hy = rot_rad.y * 0.5f;
    const f32 hz = rot_rad.z * 0.5f;

    const f32 sr = std::sin(hx);
    const f32 cr = std::cos(hx);
    const f32 sp = std::sin(hy);
    const f32 cp = std::cos(hy);
    const f32 sy = std::sin(hz);
    const f32 cy = std::cos(hz);

    return normalize_quat({
        sr * cp * cy - cr * sp * sy,
        cr * sp * cy + sr * cp * sy,
        cr * cp * sy - sr * sp * cy,
        cr * cp * cy + sr * sp * sy
    });
}

Quat slerp_quat(Quat q0, Quat q1, f32 t) noexcept {
    f32 cos_theta = q0.x * q1.x + q0.y * q1.y + q0.z * q1.z + q0.w * q1.w;
    if (cos_theta < 0.0f) {
        cos_theta = -cos_theta;
        q1 = {-q1.x, -q1.y, -q1.z, -q1.w};
    }
    if (cos_theta > 0.9995f) {
        return normalize_quat({
            q0.x + t * (q1.x - q0.x),
            q0.y + t * (q1.y - q0.y),
            q0.z + t * (q1.z - q0.z),
            q0.w + t * (q1.w - q0.w)
        });
    }
    cos_theta = std::clamp(cos_theta, -1.0f, 1.0f);
    const f32 theta = std::acos(cos_theta);
    const f32 sin_theta = std::sin(theta);
    const f32 w0 = std::sin((1.0f - t) * theta) / sin_theta;
    const f32 w1 = std::sin(t * theta) / sin_theta;
    return normalize_quat({
        w0 * q0.x + w1 * q1.x,
        w0 * q0.y + w1 * q1.y,
        w0 * q0.z + w1 * q1.z,
        w0 * q0.w + w1 * q1.w
    });
}

MdlBoneMatrix quat_pos_to_mat34(Quat q, Vec3 pos) noexcept {
    const f32 xx = q.x * q.x;
    const f32 yy = q.y * q.y;
    const f32 zz = q.z * q.z;
    const f32 xy = q.x * q.y;
    const f32 xz = q.x * q.z;
    const f32 yz = q.y * q.z;
    const f32 wx = q.w * q.x;
    const f32 wy = q.w * q.y;
    const f32 wz = q.w * q.z;

    MdlBoneMatrix out{};
    out.m[0][0] = 1.0f - 2.0f * (yy + zz);
    out.m[0][1] = 2.0f * (xy - wz);
    out.m[0][2] = 2.0f * (xz + wy);
    out.m[0][3] = pos.x;

    out.m[1][0] = 2.0f * (xy + wz);
    out.m[1][1] = 1.0f - 2.0f * (xx + zz);
    out.m[1][2] = 2.0f * (yz - wx);
    out.m[1][3] = pos.y;

    out.m[2][0] = 2.0f * (xz - wy);
    out.m[2][1] = 2.0f * (yz + wx);
    out.m[2][2] = 1.0f - 2.0f * (xx + yy);
    out.m[2][3] = pos.z;
    return out;
}

MdlBoneMatrix euler_pos_to_mat34(Vec3 pos, Vec3 rot_rad) noexcept {
    const f32 sr = std::sin(rot_rad.x);
    const f32 cr = std::cos(rot_rad.x);
    const f32 sp = std::sin(rot_rad.y);
    const f32 cp = std::cos(rot_rad.y);
    const f32 sy = std::sin(rot_rad.z);
    const f32 cy = std::cos(rot_rad.z);

    MdlBoneMatrix out{};
    out.m[0][0] = cp * cy;
    out.m[1][0] = cp * sy;
    out.m[2][0] = -sp;

    out.m[0][1] = sr * sp * cy - cr * sy;
    out.m[1][1] = sr * sp * sy + cr * cy;
    out.m[2][1] = sr * cp;

    out.m[0][2] = cr * sp * cy + sr * sy;
    out.m[1][2] = cr * sp * sy - sr * cy;
    out.m[2][2] = cr * cp;

    out.m[0][3] = pos.x;
    out.m[1][3] = pos.y;
    out.m[2][3] = pos.z;
    return out;
}

MdlBoneMatrix concat_mat34(const MdlBoneMatrix& a, const MdlBoneMatrix& b) noexcept {
    MdlBoneMatrix out{};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            out.m[r][c] = a.m[r][0] * b.m[0][c] +
                          a.m[r][1] * b.m[1][c] +
                          a.m[r][2] * b.m[2][c];
        }
        out.m[r][3] = a.m[r][0] * b.m[0][3] +
                      a.m[r][1] * b.m[1][3] +
                      a.m[r][2] * b.m[2][3] +
                      a.m[r][3];
    }
    return out;
}

Vec3 transform_point(const MdlBoneMatrix& bm, Vec3 v) noexcept {
    return {
        bm.m[0][0] * v.x + bm.m[0][1] * v.y + bm.m[0][2] * v.z + bm.m[0][3],
        bm.m[1][0] * v.x + bm.m[1][1] * v.y + bm.m[1][2] * v.z + bm.m[1][3],
        bm.m[2][0] * v.x + bm.m[2][1] * v.y + bm.m[2][2] * v.z + bm.m[2][3]
    };
}

Vec3 transform_normal(const MdlBoneMatrix& bm, Vec3 n) noexcept {
    return math::normalize({
        bm.m[0][0] * n.x + bm.m[0][1] * n.y + bm.m[0][2] * n.z,
        bm.m[1][0] * n.x + bm.m[1][1] * n.y + bm.m[1][2] * n.z,
        bm.m[2][0] * n.x + bm.m[2][1] * n.y + bm.m[2][2] * n.z
    });
}

void build_rest_pose_bones(const std::vector<MdlBone>& bones, std::vector<MdlBoneMatrix>& out_world) {
    out_world.resize(bones.size());
    for (std::size_t i = 0; i < bones.size(); ++i) {
        const MdlBone& b = bones[i];
        const Vec3 pos{b.value[0], b.value[1], b.value[2]};
        const Vec3 rot{b.value[3], b.value[4], b.value[5]};
        const MdlBoneMatrix local = euler_pos_to_mat34(pos, rot);
        if (b.parent >= 0 && static_cast<std::size_t>(b.parent) < i) {
            out_world[i] = concat_mat34(out_world[static_cast<std::size_t>(b.parent)], local);
        } else {
            out_world[i] = local;
        }
    }
}

DecodedTexture make_default_skin() {
    DecodedTexture tex{};
    tex.name = "mdl_default";
    tex.width = 4;
    tex.height = 4;
    tex.rgba8.assign(4 * 4 * 4, 210u);
    return tex;
}

f32 sample_bone_channel(const MdlBone& bone, const MdlBoneAnim* anim, std::size_t ch, std::size_t frame) noexcept {
    i16 raw = 0;
    if (anim != nullptr && frame < anim->channels[ch].size()) {
        raw = anim->channels[ch][frame];
    }
    return bone.value[ch] + static_cast<f32>(raw) * bone.scale[ch];
}

} // namespace

std::string make_external_texture_mdl_path(std::string_view mdl_path) {
    if (mdl_path.empty()) {
        return {};
    }

    const std::size_t last_slash = mdl_path.find_last_of("/\\");
    const std::size_t dot = mdl_path.find_last_of('.');
    if (dot != std::string_view::npos && (last_slash == std::string_view::npos || dot > last_slash)) {
        std::string out;
        out.reserve(mdl_path.size() + 1u);
        out.append(mdl_path.substr(0, dot));
        out.push_back('T');
        out.append(mdl_path.substr(dot));
        return out;
    }

    std::string out(mdl_path);
    out.append("T.mdl");
    return out;
}

Result<Mdl10Model> parse_mdl10(
    std::span<const u8> mdl_bytes,
    std::span<const u8> external_tex_bytes
) {
    if (mdl_bytes.size() < kMdlHeaderMinSize) {
        return Error{"MDL buffer too small for studiohdr_t"};
    }

    const u32 magic = read_le<u32>(mdl_bytes.data() + 0);
    const i32 version = read_le<i32>(mdl_bytes.data() + 4);
    if (magic != kMdlMagicIdst || version != kMdlVersionGoldSrc) {
        return Error{"Not a valid GoldSrc MDL v10 (IDST) file"};
    }

    Mdl10Model out{};
    out.name = read_fixed_name(mdl_bytes.data() + 8, 64);

    const i32 num_bones      = read_le<i32>(mdl_bytes.data() + 140);
    const i32 bone_index     = read_le<i32>(mdl_bytes.data() + 144);
    const i32 num_sequences  = read_le<i32>(mdl_bytes.data() + 164);
    const i32 sequence_index = read_le<i32>(mdl_bytes.data() + 168);
    const i32 num_textures   = read_le<i32>(mdl_bytes.data() + 180);
    const i32 texture_index  = read_le<i32>(mdl_bytes.data() + 184);
    const i32 num_skin_ref   = read_le<i32>(mdl_bytes.data() + 192);
    const i32 skin_index     = read_le<i32>(mdl_bytes.data() + 200);
    const i32 num_bodyparts  = read_le<i32>(mdl_bytes.data() + 204);
    const i32 bodypart_index = read_le<i32>(mdl_bytes.data() + 208);

    // 1. Parse Bones (including scale[6] @88..111) & Build Rest-Pose Hierarchy
    if (num_bones > 0 && bone_index >= 0) {
        const auto ubone_ofs = static_cast<std::size_t>(bone_index);
        const auto ubone_cnt = static_cast<std::size_t>(num_bones);
        if (ubone_ofs <= mdl_bytes.size() && ubone_cnt <= (mdl_bytes.size() - ubone_ofs) / kStudioBoneSize) {
            out.bones.resize(ubone_cnt);
            for (std::size_t i = 0; i < ubone_cnt; ++i) {
                const u8* b = mdl_bytes.data() + ubone_ofs + i * kStudioBoneSize;
                MdlBone& bone = out.bones[i];
                bone.name = read_fixed_name(b + 0, 32);
                bone.parent = read_le<i32>(b + 32);
                bone.flags = read_le<i32>(b + 36);
                for (std::size_t k = 0; k < 6; ++k) {
                    bone.bone_controller[k] = read_le<i32>(b + 40 + k * sizeof(i32));
                    bone.value[k] = read_le<f32>(b + 64 + k * sizeof(f32));
                    bone.scale[k] = read_le<f32>(b + 88 + k * sizeof(f32));
                }
            }
        }
    }

    std::vector<MdlBoneMatrix> bone_world;
    build_rest_pose_bones(out.bones, bone_world);

    // 2. Parse Animation Sequences (mstudioseqdesc_t @sequence_index, RLE mstudioanimvalue_t)
    if (num_sequences > 0 && sequence_index >= 0) {
        const auto useq_ofs = static_cast<std::size_t>(sequence_index);
        const std::size_t seq_count = std::min<std::size_t>(static_cast<std::size_t>(num_sequences), kMaxSequences);
        if (useq_ofs <= mdl_bytes.size() && seq_count <= (mdl_bytes.size() - useq_ofs) / kStudioSeqDescSize) {
            out.sequences.reserve(seq_count);
            for (std::size_t si = 0; si < seq_count; ++si) {
                const u8* s = mdl_bytes.data() + useq_ofs + si * kStudioSeqDescSize;
                MdlSequence seq{};
                seq.label = read_fixed_name(s + 0, 32);
                const f32 raw_fps = read_le<f32>(s + 32);
                seq.fps = (std::isfinite(raw_fps) && raw_fps > 0.0f) ? raw_fps : 30.0f;
                seq.flags = read_le<i32>(s + 36);
                const i32 raw_num_frames = read_le<i32>(s + 56);
                seq.num_frames = std::clamp<i32>(raw_num_frames, 1, kMaxSequenceFrames);
                const i32 raw_num_blends = read_le<i32>(s + 120);
                seq.num_blends = std::max<i32>(raw_num_blends, 1);
                const i32 anim_index = read_le<i32>(s + 124);
                seq.seq_group = read_le<i32>(s + 156);

                if (seq.seq_group == 0 && anim_index > 0 && raw_num_frames > 0 && !out.bones.empty()) {
                    const auto uanim_ofs = static_cast<std::size_t>(anim_index);
                    const std::size_t nbones = out.bones.size();
                    if (uanim_ofs <= mdl_bytes.size() && nbones <= (mdl_bytes.size() - uanim_ofs) / kStudioAnimSize) {
                        seq.bone_anims.resize(nbones);
                        for (std::size_t bi = 0; bi < nbones; ++bi) {
                            const std::size_t bone_anim_ofs = uanim_ofs + bi * kStudioAnimSize;
                            MdlBoneAnim& bone_anim = seq.bone_anims[bi];

                            for (std::size_t ch = 0; ch < 6; ++ch) {
                                const u16 ch_rel_ofs = read_le<u16>(mdl_bytes.data() + bone_anim_ofs + ch * sizeof(u16));
                                if (ch_rel_ofs == 0u) {
                                    continue;
                                }
                                const auto urel = static_cast<std::size_t>(ch_rel_ofs);
                                if (urel >= mdl_bytes.size() - bone_anim_ofs) {
                                    continue;
                                }

                                auto& dst = bone_anim.channels[ch];
                                dst.assign(static_cast<std::size_t>(seq.num_frames), 0);

                                std::size_t cursor = bone_anim_ofs + urel;
                                i32 frame = 0;
                                while (frame < seq.num_frames) {
                                    if (cursor > mdl_bytes.size() || 2u > mdl_bytes.size() - cursor) {
                                        break;
                                    }
                                    const u8 valid = mdl_bytes[cursor + 0];
                                    const u8 total = mdl_bytes[cursor + 1];
                                    cursor += 2u;

                                    if (total == 0u) {
                                        break;
                                    }

                                    const std::size_t val_bytes = static_cast<std::size_t>(valid) * sizeof(i16);
                                    if (val_bytes > mdl_bytes.size() - cursor) {
                                        break;
                                    }

                                    const u8* val_ptr = mdl_bytes.data() + cursor;
                                    cursor += val_bytes;

                                    const i16 hold_val =
                                        (valid > 0u)
                                            ? read_le<i16>(val_ptr + static_cast<std::size_t>(valid - 1u) * sizeof(i16))
                                            : static_cast<i16>(0);

                                    for (u32 k = 0; k < static_cast<u32>(total) && frame < seq.num_frames; ++k, ++frame) {
                                        if (k < static_cast<u32>(valid)) {
                                            dst[static_cast<std::size_t>(frame)] =
                                                read_le<i16>(val_ptr + static_cast<std::size_t>(k) * sizeof(i16));
                                        } else {
                                            dst[static_cast<std::size_t>(frame)] = hold_val;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                out.sequences.push_back(std::move(seq));
            }
        }
    }

    // 3. Resolve Embedded or External (*T.mdl) Textures + Skin Table BEFORE Parsing Meshes
    std::span<const u8> tex_src = mdl_bytes;
    i32 active_num_textures = num_textures;
    i32 active_texture_index = texture_index;
    std::span<const u8> skin_src = mdl_bytes;
    i32 active_num_skin_ref = num_skin_ref;
    i32 active_skin_index = skin_index;

    if (num_textures <= 0 && !external_tex_bytes.empty() && external_tex_bytes.size() >= kMdlTexHeaderMinSize) {
        const u32 ext_magic = read_le<u32>(external_tex_bytes.data() + 0);
        const i32 ext_version = read_le<i32>(external_tex_bytes.data() + 4);
        if (ext_magic == kMdlMagicIdst && ext_version == kMdlVersionGoldSrc) {
            const i32 ext_num_textures = read_le<i32>(external_tex_bytes.data() + 180);
            const i32 ext_texture_index = read_le<i32>(external_tex_bytes.data() + 184);
            const i32 ext_num_skin_ref = read_le<i32>(external_tex_bytes.data() + 192);
            const i32 ext_skin_index = read_le<i32>(external_tex_bytes.data() + 200);
            if (ext_num_textures > 0 && ext_texture_index >= 0) {
                tex_src = external_tex_bytes;
                active_num_textures = ext_num_textures;
                active_texture_index = ext_texture_index;
                if (ext_num_skin_ref > 0 && ext_skin_index >= 0) {
                    skin_src = external_tex_bytes;
                    active_num_skin_ref = ext_num_skin_ref;
                    active_skin_index = ext_skin_index;
                }
                out.uses_external_textures = true;
            }
        }
    }

    if (active_num_textures > 0 && active_texture_index >= 0) {
        const auto utex_ofs = static_cast<std::size_t>(active_texture_index);
        const auto utex_cnt = static_cast<std::size_t>(active_num_textures);
        if (utex_ofs <= tex_src.size() && utex_cnt <= (tex_src.size() - utex_ofs) / kStudioTextureSize) {
            out.textures.reserve(utex_cnt);
            for (std::size_t i = 0; i < utex_cnt; ++i) {
                const u8* t = tex_src.data() + utex_ofs + i * kStudioTextureSize;
                const std::string tex_name = read_fixed_name(t + 0, 64);
                const i32 flags = read_le<i32>(t + 64);
                const i32 w = read_le<i32>(t + 68);
                const i32 h = read_le<i32>(t + 72);
                const i32 idx_ofs = read_le<i32>(t + 76);

                if (w <= 0 || h <= 0 || w > 2048 || h > 2048 || idx_ofs < 0) {
                    out.textures.push_back(make_default_skin());
                    continue;
                }

                const auto uidx_ofs = static_cast<std::size_t>(idx_ofs);
                const std::size_t px_count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
                if (uidx_ofs > tex_src.size() ||
                    px_count > tex_src.size() - uidx_ofs ||
                    (256u * 3u) > tex_src.size() - uidx_ofs - px_count) {
                    out.textures.push_back(make_default_skin());
                    continue;
                }

                DecodedTexture tex{};
                tex.name = tex_name;
                tex.width = static_cast<u32>(w);
                tex.height = static_cast<u32>(h);
                tex.alpha_masked = (static_cast<u32>(flags) & kStudioNfMasked) != 0u;
                tex.rgba8.resize(px_count * 4u);

                const u8* indices = tex_src.data() + uidx_ofs;
                const u8* palette = tex_src.data() + uidx_ofs + px_count;
                for (std::size_t p = 0; p < px_count; ++p) {
                    const u8 ci = indices[p];
                    tex.rgba8[p * 4 + 0] = palette[ci * 3 + 0];
                    tex.rgba8[p * 4 + 1] = palette[ci * 3 + 1];
                    tex.rgba8[p * 4 + 2] = palette[ci * 3 + 2];
                    tex.rgba8[p * 4 + 3] = (tex.alpha_masked && ci == 255u) ? 0u : 255u;
                }
                out.textures.push_back(std::move(tex));
            }
        }
    }
    if (out.textures.empty()) {
        out.uses_external_textures = false;
        out.textures.push_back(make_default_skin());
    }

    // Skin reference table (maps mesh.skinref -> texture index)
    std::vector<u16> skin_table;
    if (active_num_skin_ref > 0 && active_skin_index >= 0) {
        const auto uskin_ofs = static_cast<std::size_t>(active_skin_index);
        const auto uskin_cnt = static_cast<std::size_t>(active_num_skin_ref);
        if (uskin_ofs <= skin_src.size() && uskin_cnt <= (skin_src.size() - uskin_ofs) / sizeof(u16)) {
            skin_table.resize(uskin_cnt);
            for (std::size_t i = 0; i < uskin_cnt; ++i) {
                skin_table[i] = read_le<u16>(skin_src.data() + uskin_ofs + i * sizeof(u16));
            }
        }
    }

    // 4. Parse Bodyparts -> Default Submodel 0 -> Meshes -> TriCmd Strips/Fans
    if (num_bodyparts > 0 && bodypart_index >= 0) {
        const auto ubp_ofs = static_cast<std::size_t>(bodypart_index);
        const auto ubp_cnt = static_cast<std::size_t>(num_bodyparts);
        if (ubp_ofs <= mdl_bytes.size() && ubp_cnt <= (mdl_bytes.size() - ubp_ofs) / kStudioBodypartSize) {
            for (std::size_t bp = 0; bp < ubp_cnt; ++bp) {
                const u8* bp_ptr = mdl_bytes.data() + ubp_ofs + bp * kStudioBodypartSize;
                const i32 num_models = read_le<i32>(bp_ptr + 64);
                const i32 model_index = read_le<i32>(bp_ptr + 72);
                if (num_models <= 0 || model_index < 0) {
                    continue;
                }
                const auto umod_ofs = static_cast<std::size_t>(model_index);
                if (umod_ofs > mdl_bytes.size() || kStudioModelSize > mdl_bytes.size() - umod_ofs) {
                    continue;
                }

                // Use default submodel 0 for each bodypart
                const u8* m = mdl_bytes.data() + umod_ofs;
                const i32 num_mesh     = read_le<i32>(m + 72);
                const i32 mesh_index   = read_le<i32>(m + 76);
                const i32 num_verts    = read_le<i32>(m + 80);
                const i32 vert_info_ix = read_le<i32>(m + 84);
                const i32 vert_index   = read_le<i32>(m + 88);
                const i32 num_norms    = read_le<i32>(m + 92);
                const i32 norm_info_ix = read_le<i32>(m + 96);
                const i32 norm_index   = read_le<i32>(m + 100);

                if (num_mesh <= 0 || num_verts <= 0 || mesh_index < 0 || vert_index < 0 || norm_index < 0) {
                    continue;
                }

                const auto uvert_ofs = static_cast<std::size_t>(vert_index);
                const auto uvert_cnt = static_cast<std::size_t>(num_verts);
                const auto unorm_ofs = static_cast<std::size_t>(norm_index);
                const auto unorm_cnt = static_cast<std::size_t>(std::max<i32>(0, num_norms));
                if (uvert_ofs > mdl_bytes.size() || uvert_cnt > (mdl_bytes.size() - uvert_ofs) / 12u ||
                    unorm_ofs > mdl_bytes.size() || unorm_cnt > (mdl_bytes.size() - unorm_ofs) / 12u) {
                    continue;
                }

                const auto umesh_ofs = static_cast<std::size_t>(mesh_index);
                const auto umesh_cnt = static_cast<std::size_t>(num_mesh);
                if (umesh_ofs > mdl_bytes.size() || umesh_cnt > (mdl_bytes.size() - umesh_ofs) / kStudioMeshSize) {
                    continue;
                }

                auto read_raw_vert = [&](u16 vi, u8& out_bone) -> Vec3 {
                    out_bone = 0;
                    if (static_cast<std::size_t>(vi) >= uvert_cnt) {
                        return {};
                    }
                    const u8* vp = mdl_bytes.data() + uvert_ofs + static_cast<std::size_t>(vi) * 12u;
                    const Vec3 p{read_le<f32>(vp + 0), read_le<f32>(vp + 4), read_le<f32>(vp + 8)};
                    if (vert_info_ix >= 0) {
                        const auto uvinfo = static_cast<std::size_t>(vert_info_ix);
                        if (uvinfo <= mdl_bytes.size() && static_cast<std::size_t>(vi) < mdl_bytes.size() - uvinfo) {
                            out_bone = mdl_bytes[uvinfo + static_cast<std::size_t>(vi)];
                        }
                    }
                    return p;
                };

                auto read_raw_norm = [&](u16 ni, u8& out_bone) -> Vec3 {
                    out_bone = 0;
                    if (static_cast<std::size_t>(ni) >= unorm_cnt) {
                        return {0.0f, 0.0f, 1.0f};
                    }
                    const u8* np = mdl_bytes.data() + unorm_ofs + static_cast<std::size_t>(ni) * 12u;
                    const Vec3 n{read_le<f32>(np + 0), read_le<f32>(np + 4), read_le<f32>(np + 8)};
                    if (norm_info_ix >= 0) {
                        const auto uninfo = static_cast<std::size_t>(norm_info_ix);
                        if (uninfo <= mdl_bytes.size() && static_cast<std::size_t>(ni) < mdl_bytes.size() - uninfo) {
                            out_bone = mdl_bytes[uninfo + static_cast<std::size_t>(ni)];
                        }
                    }
                    return n;
                };

                for (std::size_t mi = 0; mi < umesh_cnt; ++mi) {
                    const u8* mp = mdl_bytes.data() + umesh_ofs + mi * kStudioMeshSize;
                    const i32 tri_index = read_le<i32>(mp + 4);
                    const i32 skin_ref = read_le<i32>(mp + 8);
                    if (tri_index < 0 || static_cast<std::size_t>(tri_index) >= mdl_bytes.size()) {
                        continue;
                    }

                    u32 tex_idx = 0;
                    if (skin_ref >= 0 && static_cast<std::size_t>(skin_ref) < skin_table.size()) {
                        tex_idx = skin_table[static_cast<std::size_t>(skin_ref)];
                    } else if (skin_ref >= 0) {
                        tex_idx = static_cast<u32>(skin_ref);
                    }
                    if (tex_idx >= out.textures.size()) {
                        tex_idx = 0;
                    }

                    const f32 inv_w = 1.0f / static_cast<f32>(std::max<u32>(out.textures[tex_idx].width, 1u));
                    const f32 inv_h = 1.0f / static_cast<f32>(std::max<u32>(out.textures[tex_idx].height, 1u));

                    const u32 batch_first = static_cast<u32>(out.indices.size());
                    std::size_t cursor = static_cast<std::size_t>(tri_index);

                    while (cursor <= mdl_bytes.size() && 2u <= mdl_bytes.size() - cursor) {
                        const i16 count = read_le<i16>(mdl_bytes.data() + cursor);
                        cursor += 2u;
                        if (count == 0) {
                            break;
                        }

                        const bool is_fan = (count < 0);
                        const std::size_t nverts = static_cast<std::size_t>(is_fan ? -static_cast<i32>(count) : static_cast<i32>(count));
                        if (nverts > (mdl_bytes.size() - cursor) / 8u) {
                            break;
                        }

                        const u32 base_v = static_cast<u32>(out.raw_vertices.size());
                        for (std::size_t k = 0; k < nverts; ++k) {
                            const u8* tc = mdl_bytes.data() + cursor + k * 8u;
                            const u16 vi = read_le<u16>(tc + 0);
                            const u16 ni = read_le<u16>(tc + 2);
                            const i16 s = read_le<i16>(tc + 4);
                            const i16 t = read_le<i16>(tc + 6);

                            u8 pos_bone = 0;
                            u8 norm_bone = 0;
                            const Vec3 local_p = read_raw_vert(vi, pos_bone);
                            const Vec3 local_n = read_raw_norm(ni, norm_bone);
                            const Vec2 uv{static_cast<f32>(s) * inv_w, static_cast<f32>(t) * inv_h};

                            out.raw_vertices.push_back(MdlRawVertex{
                                local_p,
                                local_n,
                                uv,
                                pos_bone,
                                norm_bone
                            });
                        }
                        cursor += nverts * 8u;

                        if (nverts >= 3u) {
                            if (is_fan) {
                                for (std::size_t k = 1; k + 1 < nverts; ++k) {
                                    out.indices.push_back(base_v);
                                    out.indices.push_back(base_v + static_cast<u32>(k + 1));
                                    out.indices.push_back(base_v + static_cast<u32>(k));
                                }
                            } else {
                                for (std::size_t k = 0; k + 2 < nverts; ++k) {
                                    if ((k & 1u) == 0u) {
                                        out.indices.push_back(base_v + static_cast<u32>(k));
                                        out.indices.push_back(base_v + static_cast<u32>(k + 2));
                                        out.indices.push_back(base_v + static_cast<u32>(k + 1));
                                    } else {
                                        out.indices.push_back(base_v + static_cast<u32>(k));
                                        out.indices.push_back(base_v + static_cast<u32>(k + 1));
                                        out.indices.push_back(base_v + static_cast<u32>(k + 2));
                                    }
                                }
                            }
                        }
                    }

                    const u32 batch_count = static_cast<u32>(out.indices.size()) - batch_first;
                    if (batch_count > 0) {
                        out.batches.push_back(MdlMeshBatch{tex_idx, batch_first, batch_count});
                    }
                }
            }
        }
    }

    // 5. Compute Rest-Pose Skinned Vertices for Backwards Compatibility
    skin_mdl10_vertices(out, bone_world, out.vertices);

    return out;
}

void evaluate_mdl10_pose(
    const Mdl10Model& model,
    u32 sequence_index,
    f32 time_seconds,
    std::vector<MdlBoneMatrix>& out_world_bones,
    bool force_loop
) {
    const std::size_t nbones = model.bones.size();
    out_world_bones.resize(nbones);
    if (nbones == 0u) {
        return;
    }

    if (model.sequences.empty() || sequence_index >= model.sequences.size()) {
        build_rest_pose_bones(model.bones, out_world_bones);
        return;
    }

    const MdlSequence& seq = model.sequences[sequence_index];
    const i32 nframes = std::max<i32>(1, seq.num_frames);
    const f32 fps = (std::isfinite(seq.fps) && seq.fps > 0.0f) ? seq.fps : 30.0f;
    const f32 safe_time = std::isfinite(time_seconds) ? time_seconds : 0.0f;
    const bool looping = force_loop || ((seq.flags & kStudioLooping) != 0);

    std::size_t frame0 = 0;
    std::size_t frame1 = 0;
    f32 frac = 0.0f;

    if (nframes > 1) {
        const f32 cf_f32 = safe_time * fps;
        const f64 cf_raw = std::isfinite(cf_f32) ? static_cast<f64>(cf_f32) : 0.0;
        if (looping) {
            const f64 nf = static_cast<f64>(nframes);
            f64 wrapped = std::fmod(cf_raw, nf);
            if (wrapped < 0.0) {
                wrapped += nf;
            }
            const f64 fl = std::floor(wrapped);
            frame0 = static_cast<std::size_t>(fl) % static_cast<std::size_t>(nframes);
            frame1 = (frame0 + 1u) % static_cast<std::size_t>(nframes);
            frac = static_cast<f32>(wrapped - fl);
        } else {
            const f64 clamped = std::clamp(cf_raw, 0.0, static_cast<f64>(nframes - 1));
            const f64 fl = std::floor(clamped);
            frame0 = static_cast<std::size_t>(fl);
            frame1 = std::min<std::size_t>(frame0 + 1u, static_cast<std::size_t>(nframes - 1));
            frac = static_cast<f32>(clamped - fl);
        }
    }

    for (std::size_t bi = 0; bi < nbones; ++bi) {
        const MdlBone& bone = model.bones[bi];
        const MdlBoneAnim* anim = (bi < seq.bone_anims.size()) ? &seq.bone_anims[bi] : nullptr;

        const Vec3 pos0{
            sample_bone_channel(bone, anim, 0, frame0),
            sample_bone_channel(bone, anim, 1, frame0),
            sample_bone_channel(bone, anim, 2, frame0)
        };
        const Vec3 rot0{
            sample_bone_channel(bone, anim, 3, frame0),
            sample_bone_channel(bone, anim, 4, frame0),
            sample_bone_channel(bone, anim, 5, frame0)
        };

        MdlBoneMatrix local{};
        if (frame0 == frame1 || frac <= 1e-6f) {
            local = quat_pos_to_mat34(euler_to_quat(rot0), pos0);
        } else {
            const Vec3 pos1{
                sample_bone_channel(bone, anim, 0, frame1),
                sample_bone_channel(bone, anim, 1, frame1),
                sample_bone_channel(bone, anim, 2, frame1)
            };
            const Vec3 rot1{
                sample_bone_channel(bone, anim, 3, frame1),
                sample_bone_channel(bone, anim, 4, frame1),
                sample_bone_channel(bone, anim, 5, frame1)
            };

            const Vec3 pos{
                pos0.x + frac * (pos1.x - pos0.x),
                pos0.y + frac * (pos1.y - pos0.y),
                pos0.z + frac * (pos1.z - pos0.z)
            };
            const Quat q = slerp_quat(euler_to_quat(rot0), euler_to_quat(rot1), frac);
            local = quat_pos_to_mat34(q, pos);
        }

        if (bone.parent >= 0 && static_cast<std::size_t>(bone.parent) < bi) {
            out_world_bones[bi] = concat_mat34(out_world_bones[static_cast<std::size_t>(bone.parent)], local);
        } else {
            out_world_bones[bi] = local;
        }
    }
}

void skin_mdl10_vertices(
    const Mdl10Model& model,
    std::span<const MdlBoneMatrix> world_bones,
    std::vector<MdlVertex>& out_vertices,
    Vec3 world_origin_yup,
    f32 yaw_radians
) {
    const std::size_t count = model.raw_vertices.size();
    out_vertices.resize(count);

    const f32 cy = std::cos(yaw_radians);
    const f32 sy = std::sin(yaw_radians);

    for (std::size_t i = 0; i < count; ++i) {
        const MdlRawVertex& rv = model.raw_vertices[i];

        Vec3 p_goldsrc = rv.pos_local;
        if (rv.pos_bone < world_bones.size()) {
            p_goldsrc = transform_point(world_bones[rv.pos_bone], p_goldsrc);
        }

        Vec3 n_goldsrc = rv.norm_local;
        if (rv.norm_bone < world_bones.size()) {
            n_goldsrc = transform_normal(world_bones[rv.norm_bone], n_goldsrc);
        } else {
            n_goldsrc = math::normalize(n_goldsrc);
        }

        const Vec3 p_yup = goldsrc_to_yup(p_goldsrc);
        const Vec3 n_yup = math::normalize(goldsrc_to_yup(n_goldsrc));

        const f32 rx = p_yup.x * cy + p_yup.z * sy + world_origin_yup.x;
        const f32 ry = p_yup.y + world_origin_yup.y;
        const f32 rz = -p_yup.x * sy + p_yup.z * cy + world_origin_yup.z;

        const f32 nx = n_yup.x * cy + n_yup.z * sy;
        const f32 ny = n_yup.y;
        const f32 nz = -n_yup.x * sy + n_yup.z * cy;

        out_vertices[i] = MdlVertex{
            {rx, ry, rz},
            {nx, ny, nz},
            {rv.uv.x, rv.uv.y}
        };
    }
}

} // namespace gsr::formats
