#include "gsr/formats/mdl10.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gsr::formats {

namespace {

constexpr std::size_t kMdlHeaderMinSize   = 212;
constexpr std::size_t kStudioBoneSize     = 112;
constexpr std::size_t kStudioTextureSize  = 80;
constexpr std::size_t kStudioBodypartSize = 76;
constexpr std::size_t kStudioModelSize    = 112;
constexpr std::size_t kStudioMeshSize     = 20;

template <typename T>
T read_le(const u8* ptr) noexcept {
    T v{};
    std::memcpy(&v, ptr, sizeof(T));
    return v;
}

Vec3 goldsrc_to_yup(Vec3 g) noexcept {
    return {g.x, g.z, -g.y};
}

struct BoneTransform {
    f32 mat[3][4]{};
};

BoneTransform euler_pos_to_mat34(Vec3 pos, Vec3 rot_rad) noexcept {
    const f32 sr = std::sin(rot_rad.x);
    const f32 cr = std::cos(rot_rad.x);
    const f32 sp = std::sin(rot_rad.y);
    const f32 cp = std::cos(rot_rad.y);
    const f32 sy = std::sin(rot_rad.z);
    const f32 cy = std::cos(rot_rad.z);

    BoneTransform out{};
    out.mat[0][0] = cp * cy;
    out.mat[1][0] = cp * sy;
    out.mat[2][0] = -sp;

    out.mat[0][1] = sr * sp * cy - cr * sy;
    out.mat[1][1] = sr * sp * sy + cr * cy;
    out.mat[2][1] = sr * cp;

    out.mat[0][2] = cr * sp * cy + sr * sy;
    out.mat[1][2] = cr * sp * sy - sr * cy;
    out.mat[2][2] = cr * cp;

    out.mat[0][3] = pos.x;
    out.mat[1][3] = pos.y;
    out.mat[2][3] = pos.z;
    return out;
}

BoneTransform concat_mat34(const BoneTransform& a, const BoneTransform& b) noexcept {
    BoneTransform out{};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            out.mat[r][c] = a.mat[r][0] * b.mat[0][c] +
                            a.mat[r][1] * b.mat[1][c] +
                            a.mat[r][2] * b.mat[2][c];
        }
        out.mat[r][3] = a.mat[r][0] * b.mat[0][3] +
                        a.mat[r][1] * b.mat[1][3] +
                        a.mat[r][2] * b.mat[2][3] +
                        a.mat[r][3];
    }
    return out;
}

Vec3 transform_point(const BoneTransform& m, Vec3 v) noexcept {
    return {
        m.mat[0][0] * v.x + m.mat[0][1] * v.y + m.mat[0][2] * v.z + m.mat[0][3],
        m.mat[1][0] * v.x + m.mat[1][1] * v.y + m.mat[1][2] * v.z + m.mat[1][3],
        m.mat[2][0] * v.x + m.mat[2][1] * v.y + m.mat[2][2] * v.z + m.mat[2][3]
    };
}

Vec3 transform_normal(const BoneTransform& m, Vec3 n) noexcept {
    return math::normalize({
        m.mat[0][0] * n.x + m.mat[0][1] * n.y + m.mat[0][2] * n.z,
        m.mat[1][0] * n.x + m.mat[1][1] * n.y + m.mat[1][2] * n.z,
        m.mat[2][0] * n.x + m.mat[2][1] * n.y + m.mat[2][2] * n.z
    });
}

DecodedTexture make_default_skin() {
    DecodedTexture tex{};
    tex.name = "mdl_default";
    tex.width = 4;
    tex.height = 4;
    tex.rgba8.assign(4 * 4 * 4, 210u);
    return tex;
}

} // namespace

Result<Mdl10Model> parse_mdl10(std::span<const u8> bytes) {
    if (bytes.size() < kMdlHeaderMinSize) {
        return Error{"MDL buffer too small for studiohdr_t"};
    }

    const u32 magic = read_le<u32>(bytes.data() + 0);
    const i32 version = read_le<i32>(bytes.data() + 4);
    if (magic != kMdlMagicIdst || version != kMdlVersionGoldSrc) {
        return Error{"Not a valid GoldSrc MDL v10 (IDST) file"};
    }

    Mdl10Model out{};
    const char* raw_name = reinterpret_cast<const char*>(bytes.data() + 8);
    std::size_t nlen = 0;
    while (nlen < 64 && raw_name[nlen] != '\0') ++nlen;
    out.name.assign(raw_name, nlen);

    const i32 num_bones       = read_le<i32>(bytes.data() + 140);
    const i32 bone_index      = read_le<i32>(bytes.data() + 144);
    const i32 num_textures    = read_le<i32>(bytes.data() + 180);
    const i32 texture_index   = read_le<i32>(bytes.data() + 184);
    const i32 num_skin_ref    = read_le<i32>(bytes.data() + 192);
    const i32 skin_index      = read_le<i32>(bytes.data() + 200);
    const i32 num_bodyparts   = read_le<i32>(bytes.data() + 204);
    const i32 bodypart_index  = read_le<i32>(bytes.data() + 208);

    // 1. Build Rest-Pose Bone Hierarchy
    std::vector<BoneTransform> bone_world;
    if (num_bones > 0 && bone_index >= 0 &&
        static_cast<std::size_t>(bone_index) + static_cast<std::size_t>(num_bones) * kStudioBoneSize <= bytes.size()) {
        bone_world.resize(static_cast<std::size_t>(num_bones));
        for (i32 i = 0; i < num_bones; ++i) {
            const u8* b = bytes.data() + bone_index + static_cast<std::size_t>(i) * kStudioBoneSize;
            const i32 parent = read_le<i32>(b + 32);
            const Vec3 pos{read_le<f32>(b + 64), read_le<f32>(b + 68), read_le<f32>(b + 72)};
            const Vec3 rot{read_le<f32>(b + 76), read_le<f32>(b + 80), read_le<f32>(b + 84)};
            const BoneTransform local = euler_pos_to_mat34(pos, rot);
            if (parent >= 0 && parent < i) {
                bone_world[static_cast<std::size_t>(i)] = concat_mat34(bone_world[static_cast<std::size_t>(parent)], local);
            } else {
                bone_world[static_cast<std::size_t>(i)] = local;
            }
        }
    }

    // 2. Decode Embedded MDL Paletted Skins
    if (num_textures > 0 && texture_index >= 0 &&
        static_cast<std::size_t>(texture_index) + static_cast<std::size_t>(num_textures) * kStudioTextureSize <= bytes.size()) {
        out.textures.reserve(static_cast<std::size_t>(num_textures));
        for (i32 i = 0; i < num_textures; ++i) {
            const u8* t = bytes.data() + texture_index + static_cast<std::size_t>(i) * kStudioTextureSize;
            const i32 flags = read_le<i32>(t + 64);
            const i32 w = read_le<i32>(t + 68);
            const i32 h = read_le<i32>(t + 72);
            const i32 idx_ofs = read_le<i32>(t + 76);

            if (w <= 0 || h <= 0 || w > 2048 || h > 2048 || idx_ofs < 0) {
                out.textures.push_back(make_default_skin());
                continue;
            }
            const std::size_t px_count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
            const std::size_t pal_ofs = static_cast<std::size_t>(idx_ofs) + px_count;
            if (pal_ofs + 256u * 3u > bytes.size()) {
                out.textures.push_back(make_default_skin());
                continue;
            }

            DecodedTexture tex{};
            tex.width = static_cast<u32>(w);
            tex.height = static_cast<u32>(h);
            tex.alpha_masked = (flags & 0x0040) != 0; // STUDIO_NF_MASKED
            tex.rgba8.resize(px_count * 4u);

            const u8* indices = bytes.data() + idx_ofs;
            const u8* palette = bytes.data() + pal_ofs;
            for (std::size_t p = 0; p < px_count; ++p) {
                const u8 ci = indices[p];
                tex.rgba8[p * 4 + 0] = palette[ci * 3 + 0];
                tex.rgba8[p * 4 + 1] = palette[ci * 3 + 1];
                tex.rgba8[p * 4 + 2] = palette[ci * 3 + 2];
                tex.rgba8[p * 4 + 3] = (tex.alpha_masked && ci == 255) ? 0u : 255u;
            }
            out.textures.push_back(std::move(tex));
        }
    }
    if (out.textures.empty()) {
        out.textures.push_back(make_default_skin());
    }

    // Skin reference table (maps mesh.skinref -> texture index)
    std::vector<u16> skin_table;
    if (num_skin_ref > 0 && skin_index >= 0 &&
        static_cast<std::size_t>(skin_index) + static_cast<std::size_t>(num_skin_ref) * sizeof(u16) <= bytes.size()) {
        skin_table.resize(static_cast<std::size_t>(num_skin_ref));
        for (i32 i = 0; i < num_skin_ref; ++i) {
            skin_table[static_cast<std::size_t>(i)] = read_le<u16>(bytes.data() + skin_index + i * 2);
        }
    }

    // 3. Parse Bodyparts -> Default Submodel 0 -> Meshes -> TriCmd Strips/Fans
    if (num_bodyparts > 0 && bodypart_index >= 0 &&
        static_cast<std::size_t>(bodypart_index) + static_cast<std::size_t>(num_bodyparts) * kStudioBodypartSize <= bytes.size()) {
        for (i32 bp = 0; bp < num_bodyparts; ++bp) {
            const u8* bp_ptr = bytes.data() + bodypart_index + static_cast<std::size_t>(bp) * kStudioBodypartSize;
            const i32 num_models = read_le<i32>(bp_ptr + 64);
            const i32 model_index = read_le<i32>(bp_ptr + 72);
            if (num_models <= 0 || model_index < 0 ||
                static_cast<std::size_t>(model_index) + kStudioModelSize > bytes.size()) {
                continue;
            }

            // Use default submodel 0 for each bodypart
            const u8* m = bytes.data() + model_index;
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
            if (static_cast<std::size_t>(vert_index) + static_cast<std::size_t>(num_verts) * 12u > bytes.size() ||
                static_cast<std::size_t>(norm_index) + static_cast<std::size_t>(std::max(0, num_norms)) * 12u > bytes.size()) {
                continue;
            }

            auto read_skinned_vert = [&](u16 vi) -> Vec3 {
                if (vi >= static_cast<u32>(num_verts)) return {};
                const u8* vp = bytes.data() + vert_index + static_cast<std::size_t>(vi) * 12u;
                Vec3 p{read_le<f32>(vp + 0), read_le<f32>(vp + 4), read_le<f32>(vp + 8)};
                if (vert_info_ix >= 0 && static_cast<std::size_t>(vert_info_ix + vi) < bytes.size()) {
                    const u8 bone_id = bytes[static_cast<std::size_t>(vert_info_ix + vi)];
                    if (bone_id < bone_world.size()) {
                        p = transform_point(bone_world[bone_id], p);
                    }
                }
                return goldsrc_to_yup(p);
            };

            auto read_skinned_norm = [&](u16 ni) -> Vec3 {
                if (ni >= static_cast<u32>(std::max(0, num_norms))) return {0.0f, 1.0f, 0.0f};
                const u8* np = bytes.data() + norm_index + static_cast<std::size_t>(ni) * 12u;
                Vec3 n{read_le<f32>(np + 0), read_le<f32>(np + 4), read_le<f32>(np + 8)};
                if (norm_info_ix >= 0 && static_cast<std::size_t>(norm_info_ix + ni) < bytes.size()) {
                    const u8 bone_id = bytes[static_cast<std::size_t>(norm_info_ix + ni)];
                    if (bone_id < bone_world.size()) {
                        n = transform_normal(bone_world[bone_id], n);
                    }
                }
                return math::normalize(goldsrc_to_yup(n));
            };

            for (i32 mi = 0; mi < num_mesh; ++mi) {
                const std::size_t m_ofs = static_cast<std::size_t>(mesh_index) + static_cast<std::size_t>(mi) * kStudioMeshSize;
                if (m_ofs + kStudioMeshSize > bytes.size()) break;
                const u8* mp = bytes.data() + m_ofs;
                const i32 tri_index = read_le<i32>(mp + 4);
                const i32 skin_ref  = read_le<i32>(mp + 8);
                if (tri_index < 0 || static_cast<std::size_t>(tri_index) >= bytes.size()) continue;

                u32 tex_idx = 0;
                if (skin_ref >= 0 && static_cast<std::size_t>(skin_ref) < skin_table.size()) {
                    tex_idx = skin_table[static_cast<std::size_t>(skin_ref)];
                } else if (skin_ref >= 0) {
                    tex_idx = static_cast<u32>(skin_ref);
                }
                if (tex_idx >= out.textures.size()) tex_idx = 0;

                const f32 inv_w = 1.0f / static_cast<f32>(std::max<u32>(out.textures[tex_idx].width, 1u));
                const f32 inv_h = 1.0f / static_cast<f32>(std::max<u32>(out.textures[tex_idx].height, 1u));

                const u32 batch_first = static_cast<u32>(out.indices.size());
                std::size_t cursor = static_cast<std::size_t>(tri_index);

                while (cursor + 2 <= bytes.size()) {
                    const i16 count = read_le<i16>(bytes.data() + cursor);
                    cursor += 2;
                    if (count == 0) break;

                    const bool is_fan = (count < 0);
                    const std::size_t nverts = static_cast<std::size_t>(is_fan ? -count : count);
                    if (nverts * 8u > bytes.size() - cursor) break;

                    const u32 base_v = static_cast<u32>(out.vertices.size());
                    for (std::size_t k = 0; k < nverts; ++k) {
                        const u8* tc = bytes.data() + cursor + k * 8u;
                        const u16 vi = read_le<u16>(tc + 0);
                        const u16 ni = read_le<u16>(tc + 2);
                        const i16 s  = read_le<i16>(tc + 4);
                        const i16 t  = read_le<i16>(tc + 6);
                        const Vec3 p = read_skinned_vert(vi);
                        const Vec3 n = read_skinned_norm(ni);
                        out.vertices.push_back(MdlVertex{
                            {p.x, p.y, p.z},
                            {n.x, n.y, n.z},
                            {static_cast<f32>(s) * inv_w, static_cast<f32>(t) * inv_h}
                        });
                    }
                    cursor += nverts * 8u;

                    if (nverts >= 3) {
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

    return out;
}

} // namespace gsr::formats
