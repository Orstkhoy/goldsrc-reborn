#include "gsr/formats/mdl10.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace gsr::formats {

namespace {

constexpr u32 kMdlSeqMagicIdsq              = 0x51534449u; // 'I','D','S','Q' little-endian
constexpr std::size_t kMdlHeaderMinSize     = 212;
constexpr std::size_t kStudioBoneSize       = 112;
constexpr std::size_t kStudioBoneCtrlSize   = 24;
constexpr std::size_t kStudioHitboxSize     = 32;
constexpr std::size_t kStudioSeqDescSize    = 176;
constexpr std::size_t kStudioEventSize      = 76;
constexpr std::size_t kStudioTextureSize    = 80;
constexpr std::size_t kStudioBodypartSize   = 76;
constexpr std::size_t kStudioAttachmentSize = 88;
constexpr std::size_t kStudioModelSize      = 112;
constexpr std::size_t kStudioMeshSize       = 20;
constexpr i32 kMaxMdlBones                  = 256;
constexpr i32 kMaxMdlBoneControllers        = 32;
constexpr i32 kMaxMdlHitboxes               = 256;
constexpr i32 kMaxMdlAttachments            = 64;
constexpr i32 kMaxMdlSeqs                   = 512;
constexpr i32 kMaxMdlSeqEvents              = 64;
constexpr i32 kMaxMdlTextures               = 256;
constexpr i32 kMaxMdlSkinRefs               = 4096;
constexpr i32 kMaxMdlSkinFamilies           = 256;
constexpr i32 kMaxMdlBodyparts              = 64;
constexpr i32 kMaxMdlSubmodelsPerPart       = 64;
constexpr i32 kMaxMdlMeshes                 = 128;
constexpr std::size_t kMaxMdlTotalPoses     = 2500000u;
constexpr std::size_t kMaxMdlVertices       = 500000u;
constexpr std::size_t kMaxMdlIndices        = 1500000u;
constexpr std::size_t kMaxMdlTextureBytes   = 64u * 1024u * 1024u;

bool table_in_bounds(std::size_t buf_size, i32 offset, i32 count, std::size_t elem_size) noexcept {
    if (offset < 0 || count < 0 || elem_size == 0) {
        return false;
    }
    const std::size_t uofs = static_cast<std::size_t>(offset);
    const std::size_t ucnt = static_cast<std::size_t>(count);
    return uofs <= buf_size && ucnt <= (buf_size - uofs) / elem_size;
}

template <typename T>
T read_le(const u8* ptr) noexcept {
    T v{};
    std::memcpy(&v, ptr, sizeof(T));
    return v;
}

f32 sanitize_f32(f32 v, f32 fallback = 0.0f) noexcept {
    return std::isfinite(v) ? v : fallback;
}

Vec3 sanitize_vec3(Vec3 v, Vec3 fallback = {}) noexcept {
    return (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)) ? v : fallback;
}

Vec3 lerp_vec3(Vec3 a, Vec3 b, f32 t) noexcept {
    return sanitize_vec3({
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t
    });
}

Vec3 goldsrc_to_yup(Vec3 g) noexcept {
    return {g.x, g.z, -g.y};
}

std::string read_fixed_cstr(const u8* raw, std::size_t max_len) {
    const char* p = reinterpret_cast<const char*>(raw);
    std::size_t len = 0;
    while (len < max_len && p[len] != '\0') {
        ++len;
    }
    return std::string(p, len);
}

struct Quat {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
    f32 w = 1.0f;
};

Quat euler_to_quat(Vec3 rot_rad) noexcept {
    const Vec3 r = sanitize_vec3(rot_rad);
    const f32 sr = std::sin(r.x * 0.5f);
    const f32 cr = std::cos(r.x * 0.5f);
    const f32 sp = std::sin(r.y * 0.5f);
    const f32 cp = std::cos(r.y * 0.5f);
    const f32 sy = std::sin(r.z * 0.5f);
    const f32 cy = std::cos(r.z * 0.5f);

    return Quat{
        sr * cp * cy - cr * sp * sy,
        cr * sp * cy + sr * cp * sy,
        cr * cp * sy - sr * sp * cy,
        cr * cp * cy + sr * sp * sy
    };
}

Quat quat_slerp(Quat a, Quat b, f32 t) noexcept {
    f32 cosom = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (!std::isfinite(cosom)) {
        return Quat{};
    }
    if (cosom < 0.0f) {
        cosom = -cosom;
        b = {-b.x, -b.y, -b.z, -b.w};
    }

    f32 sclp = 1.0f - t;
    f32 sclq = t;
    if ((1.0f - cosom) > 1e-4f) {
        const f32 omega = std::acos(std::clamp(cosom, -1.0f, 1.0f));
        const f32 sin_omega = std::sin(omega);
        if (sin_omega > 1e-6f) {
            const f32 inv_sin = 1.0f / sin_omega;
            sclp = std::sin((1.0f - t) * omega) * inv_sin;
            sclq = std::sin(t * omega) * inv_sin;
        }
    }

    Quat out{
        sclp * a.x + sclq * b.x,
        sclp * a.y + sclq * b.y,
        sclp * a.z + sclq * b.z,
        sclp * a.w + sclq * b.w
    };
    const f32 len = std::sqrt(out.x * out.x + out.y * out.y + out.z * out.z + out.w * out.w);
    if (std::isfinite(len) && len > 1e-6f) {
        const f32 inv = 1.0f / len;
        out.x *= inv; out.y *= inv; out.z *= inv; out.w *= inv;
    } else {
        return Quat{};
    }
    return out;
}

MdlBoneMatrix quat_pos_to_mat34(Vec3 pos, Quat q) noexcept {
    MdlBoneMatrix m{};
    m.mat[0][0] = 1.0f - 2.0f * (q.y * q.y + q.z * q.z);
    m.mat[1][0] = 2.0f * (q.x * q.y + q.w * q.z);
    m.mat[2][0] = 2.0f * (q.x * q.z - q.w * q.y);

    m.mat[0][1] = 2.0f * (q.x * q.y - q.w * q.z);
    m.mat[1][1] = 1.0f - 2.0f * (q.x * q.x + q.z * q.z);
    m.mat[2][1] = 2.0f * (q.y * q.z + q.w * q.x);

    m.mat[0][2] = 2.0f * (q.x * q.z + q.w * q.y);
    m.mat[1][2] = 2.0f * (q.y * q.z - q.w * q.x);
    m.mat[2][2] = 1.0f - 2.0f * (q.x * q.x + q.y * q.y);

    m.mat[0][3] = pos.x;
    m.mat[1][3] = pos.y;
    m.mat[2][3] = pos.z;
    return m;
}

MdlBoneMatrix concat_mat34(const MdlBoneMatrix& a, const MdlBoneMatrix& b) noexcept {
    MdlBoneMatrix out{};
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

math::Mat3x4 to_math_mat3x4(const MdlBoneMatrix& bm) noexcept {
    math::Mat3x4 out{};
    for (std::size_t r = 0; r < 3u; ++r) for (std::size_t c = 0; c < 4u; ++c) out[r][c] = bm.mat[r][c];
    return out;
}

Vec3 transform_point(const MdlBoneMatrix& m, Vec3 v) noexcept {
    return {
        m.mat[0][0] * v.x + m.mat[0][1] * v.y + m.mat[0][2] * v.z + m.mat[0][3],
        m.mat[1][0] * v.x + m.mat[1][1] * v.y + m.mat[1][2] * v.z + m.mat[1][3],
        m.mat[2][0] * v.x + m.mat[2][1] * v.y + m.mat[2][2] * v.z + m.mat[2][3]
    };
}

Vec3 transform_normal(const MdlBoneMatrix& m, Vec3 n) noexcept {
    return math::normalize({
        m.mat[0][0] * n.x + m.mat[0][1] * n.y + m.mat[0][2] * n.z,
        m.mat[1][0] * n.x + m.mat[1][1] * n.y + m.mat[1][2] * n.z,
        m.mat[2][0] * n.x + m.mat[2][1] * n.y + m.mat[2][2] * n.z
    });
}

// Authentic GoldSrc StudioCalcBoneAdj() controller adjustment evaluation.
void calc_controller_adjustments(
    const Mdl10Model& model,
    const MdlControllerValues* ctrl,
    f32* out_adj,
    std::size_t max_adj
) noexcept {
    const std::size_t n = std::min(model.bone_controllers.size(), max_adj);
    for (std::size_t j = 0; j < n; ++j) {
        out_adj[j] = 0.0f;
        if (ctrl == nullptr) {
            continue;
        }
        const MdlBoneController& bc = model.bone_controllers[j];
        f32 value = 0.0f;
        if (bc.index == 4) {
            const f32 frac = std::clamp(static_cast<f32>(ctrl->mouth) / 64.0f, 0.0f, 1.0f);
            value = bc.start + frac * (bc.end - bc.start);
        } else if (bc.index >= 0 && bc.index < 4) {
            const f32 raw = static_cast<f32>(ctrl->controllers[static_cast<std::size_t>(bc.index)]);
            if ((bc.type & kStudioCtrlRLoop) != 0) {
                value = raw * (360.0f / 256.0f) + bc.start;
            } else {
                const f32 frac = std::clamp(raw / 255.0f, 0.0f, 1.0f);
                value = bc.start + frac * (bc.end - bc.start);
            }
        }
        if (!std::isfinite(value)) {
            value = 0.0f;
        }
        if ((bc.type & (kStudioCtrlXR | kStudioCtrlYR | kStudioCtrlZR)) != 0) {
            out_adj[j] = value * math::kDegToRad;
        } else if ((bc.type & (kStudioCtrlX | kStudioCtrlY | kStudioCtrlZ)) != 0) {
            out_adj[j] = value;
        }
    }
}

void apply_bone_controller_deltas(
    const Mdl10Model& model,
    std::size_t bi,
    const f32* adj,
    std::size_t adj_count,
    Vec3& inout_pos,
    Vec3& inout_rot_rad
) noexcept {
    if (adj_count == 0 || bi >= model.bones.size()) {
        return;
    }
    const MdlBone& bone = model.bones[bi];
    f32 ch[6] = {
        inout_pos.x, inout_pos.y, inout_pos.z,
        inout_rot_rad.x, inout_rot_rad.y, inout_rot_rad.z
    };
    bool had_explicit_ref = false;
    for (int c = 0; c < 6; ++c) {
        const i32 bc_idx = bone.bone_controller[c];
        if (bc_idx >= 0 && static_cast<std::size_t>(bc_idx) < adj_count) {
            ch[c] += adj[static_cast<std::size_t>(bc_idx)];
            had_explicit_ref = true;
        }
    }
    if (!had_explicit_ref) {
        for (std::size_t j = 0; j < adj_count; ++j) {
            const MdlBoneController& bc = model.bone_controllers[j];
            if (bc.bone != static_cast<i32>(bi)) {
                continue;
            }
            for (int c = 0; c < 6; ++c) {
                if ((bc.type & (1 << c)) != 0) {
                    ch[c] += adj[j];
                }
            }
        }
    }
    inout_pos = sanitize_vec3({ch[0], ch[1], ch[2]}, inout_pos);
    inout_rot_rad = sanitize_vec3({ch[3], ch[4], ch[5]}, inout_rot_rad);
}

// Authentic GoldSrc RLE mstudioanimvalue_t decoder in a single O(F) forward pass:
// Each 2-byte header has u8 valid, u8 total, followed by `valid` i16 sample deltas.
void decode_rle_anim_channel(
    std::span<const u8> bytes,
    std::size_t stream_ofs,
    u32 num_frames,
    f32 base_value,
    f32 scale,
    std::vector<MdlBoneFramePose>& frames,
    std::size_t blend_pose_base,
    std::size_t num_bones,
    std::size_t bone_idx,
    int channel
) noexcept {
    std::size_t ofs = stream_ofs;
    u32 frame = 0;
    int guard = 0;

    while (frame < num_frames && ofs <= bytes.size() && (bytes.size() - ofs) >= 2u && ++guard < 4096) {
        const u8 valid = bytes[ofs + 0];
        const u8 total = bytes[ofs + 1];
        if (total == 0) {
            break;
        }

        const u32 count = std::min<u32>(total, num_frames - frame);
        if (valid > 0) {
            for (u32 k = 0; k < count; ++k) {
                const u32 sample_idx = (k < valid) ? k : static_cast<u32>(valid - 1u);
                const std::size_t rel_val_ofs = 2u + static_cast<std::size_t>(sample_idx) * 2u;
                i16 delta = 0;
                if (rel_val_ofs <= (bytes.size() - ofs) && (bytes.size() - ofs - rel_val_ofs) >= 2u) {
                    delta = read_le<i16>(bytes.data() + ofs + rel_val_ofs);
                }
                const f32 updated = base_value + static_cast<f32>(delta) * scale;
                if (std::isfinite(updated)) {
                    MdlBoneFramePose& pose = frames[blend_pose_base + static_cast<std::size_t>(frame + k) * num_bones + bone_idx];
                    switch (channel) {
                        case 0: pose.pos.x = updated; break;
                        case 1: pose.pos.y = updated; break;
                        case 2: pose.pos.z = updated; break;
                        case 3: pose.rot_rad.x = updated; break;
                        case 4: pose.rot_rad.y = updated; break;
                        case 5: pose.rot_rad.z = updated; break;
                        default: break;
                    }
                }
            }
        }

        frame += count;
        const std::size_t advance = (1u + static_cast<std::size_t>(valid)) * 2u;
        if (advance > (bytes.size() - ofs)) {
            break;
        }
        ofs += advance;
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

void decode_mdl_textures_from_buffer(
    std::span<const u8> src_bytes,
    std::vector<DecodedTexture>& out_textures,
    u32& out_num_skin_ref,
    u32& out_num_skin_families,
    std::vector<u16>& out_skin_families,
    std::vector<u32>& out_texture_flags
) {
    if (src_bytes.size() < kMdlHeaderMinSize) return;
    const u32 magic = read_le<u32>(src_bytes.data() + 0);
    const i32 version = read_le<i32>(src_bytes.data() + 4);
    if (magic != kMdlMagicIdst || version != kMdlVersionGoldSrc) return;

    const i32 num_textures      = read_le<i32>(src_bytes.data() + 180);
    const i32 texture_index     = read_le<i32>(src_bytes.data() + 184);
    const i32 num_skin_ref      = read_le<i32>(src_bytes.data() + 192);
    const i32 num_skin_families = std::max<i32>(1, read_le<i32>(src_bytes.data() + 196));
    const i32 skin_index        = read_le<i32>(src_bytes.data() + 200);

    std::size_t total_tex_bytes = 0;
    if (num_textures > 0 && num_textures <= kMaxMdlTextures &&
        table_in_bounds(src_bytes.size(), texture_index, num_textures, kStudioTextureSize)) {
        out_textures.reserve(static_cast<std::size_t>(num_textures));
        for (i32 i = 0; i < num_textures; ++i) {
            const u8* t = src_bytes.data() + static_cast<std::size_t>(texture_index) + static_cast<std::size_t>(i) * kStudioTextureSize;
            const std::string tex_name = read_fixed_cstr(t, 64u);

            const i32 flags = read_le<i32>(t + 64);
            const i32 w = read_le<i32>(t + 68);
            const i32 h = read_le<i32>(t + 72);
            const i32 idx_ofs = read_le<i32>(t + 76);

            if (w <= 0 || h <= 0 || w > 2048 || h > 2048 || idx_ofs < 0) {
                DecodedTexture fallback = make_default_skin();
                if (!tex_name.empty()) fallback.name = tex_name;
                out_textures.push_back(std::move(fallback));
                out_texture_flags.push_back(static_cast<u32>(flags));
                continue;
            }
            const std::size_t px_count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
            const std::size_t rgba_bytes = px_count * 4u;
            const std::size_t u_idx_ofs = static_cast<std::size_t>(idx_ofs);
            if (rgba_bytes > kMaxMdlTextureBytes - total_tex_bytes ||
                u_idx_ofs > src_bytes.size() ||
                px_count > (src_bytes.size() - u_idx_ofs) ||
                (src_bytes.size() - u_idx_ofs - px_count) < 256u * 3u) {
                DecodedTexture fallback = make_default_skin();
                if (!tex_name.empty()) fallback.name = tex_name;
                out_textures.push_back(std::move(fallback));
                out_texture_flags.push_back(static_cast<u32>(flags));
                continue;
            }
            total_tex_bytes += rgba_bytes;
            const std::size_t pal_ofs = u_idx_ofs + px_count;

            DecodedTexture tex{};
            tex.name = tex_name;
            tex.width = static_cast<u32>(w);
            tex.height = static_cast<u32>(h);
            tex.alpha_masked = (flags & 0x0040) != 0;
            tex.rgba8.resize(rgba_bytes);

            const u8* indices = src_bytes.data() + u_idx_ofs;
            const u8* palette = src_bytes.data() + pal_ofs;
            for (std::size_t p = 0; p < px_count; ++p) {
                const u8 ci = indices[p];
                if (tex.alpha_masked && ci == 255u) {
                    tex.rgba8[p * 4 + 0] = 0u;
                    tex.rgba8[p * 4 + 1] = 0u;
                    tex.rgba8[p * 4 + 2] = 0u;
                    tex.rgba8[p * 4 + 3] = 0u;
                } else {
                    tex.rgba8[p * 4 + 0] = palette[ci * 3 + 0];
                    tex.rgba8[p * 4 + 1] = palette[ci * 3 + 1];
                    tex.rgba8[p * 4 + 2] = palette[ci * 3 + 2];
                    tex.rgba8[p * 4 + 3] = 255u;
                }
            }
            out_textures.push_back(std::move(tex));
            out_texture_flags.push_back(static_cast<u32>(flags));
        }
    }

    if (num_skin_ref > 0 && num_skin_ref <= kMaxMdlSkinRefs) {
        const i32 clamped_fams = std::min(num_skin_families, kMaxMdlSkinFamilies);
        i32 valid_fams = clamped_fams;
        while (valid_fams > 0 &&
               !table_in_bounds(src_bytes.size(), skin_index, valid_fams * num_skin_ref, sizeof(u16))) {
            --valid_fams;
        }
        if (valid_fams > 0) {
            const std::size_t total_entries =
                static_cast<std::size_t>(valid_fams) * static_cast<std::size_t>(num_skin_ref);
            out_num_skin_ref = static_cast<u32>(num_skin_ref);
            out_num_skin_families = static_cast<u32>(valid_fams);
            out_skin_families.resize(total_entries);
            for (std::size_t i = 0; i < total_entries; ++i) {
                const std::size_t s_ofs = static_cast<std::size_t>(skin_index) + i * sizeof(u16);
                out_skin_families[i] = read_le<u16>(src_bytes.data() + s_ofs);
            }
        }
    }
}

char ascii_lower(char c) noexcept {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

std::string_view trim_bone_name(std::string_view s) noexcept {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\0')) {
        s.remove_suffix(1);
    }
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    return s;
}

bool iequals_ascii(std::string_view a, std::string_view b) noexcept {
    a = trim_bone_name(a);
    b = trim_bone_name(b);
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (ascii_lower(a[i]) != ascii_lower(b[i])) {
            return false;
        }
    }
    return true;
}

bool icontains_ascii(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty() || needle.size() > haystack.size()) {
        return false;
    }
    const std::size_t limit = haystack.size() - needle.size();
    for (std::size_t i = 0; i <= limit; ++i) {
        bool match = true;
        for (std::size_t j = 0; j < needle.size(); ++j) {
            if (ascii_lower(haystack[i + j]) != ascii_lower(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

void sample_blend_bone_pose(
    const Mdl10Model& model,
    const MdlSequence& seq,
    std::size_t num_bones,
    u32 blend_idx,
    u32 f0,
    u32 f1,
    f32 frac,
    std::size_t bi,
    const f32* adj,
    std::size_t adj_count,
    Vec3& out_pos,
    Quat& out_quat
) noexcept {
    const std::size_t blend_base =
        static_cast<std::size_t>(blend_idx) * static_cast<std::size_t>(std::max<u32>(1u, seq.num_frames)) * num_bones;
    MdlBoneFramePose p0 = seq.frames[blend_base + static_cast<std::size_t>(f0) * num_bones + bi];
    MdlBoneFramePose p1 = seq.frames[blend_base + static_cast<std::size_t>(f1) * num_bones + bi];
    if (adj_count > 0) {
        apply_bone_controller_deltas(model, bi, adj, adj_count, p0.pos, p0.rot_rad);
        apply_bone_controller_deltas(model, bi, adj, adj_count, p1.pos, p1.rot_rad);
    }
    out_pos = lerp_vec3(p0.pos, p1.pos, frac);
    out_quat = quat_slerp(euler_to_quat(p0.rot_rad), euler_to_quat(p1.rot_rad), frac);
}

void evaluate_sequence_locals(
    const Mdl10Model& model,
    u32 sequence_index,
    f32 time_seconds,
    f32 pitch_blend_01,
    const MdlControllerValues* controllers,
    MdlBoneMatrix* out_locals
) noexcept {
    const std::size_t num_bones = model.bones.size();
    if (num_bones == 0) {
        return;
    }

    std::array<f32, kMaxMdlBoneControllers> adj{};
    const std::size_t adj_count = (controllers != nullptr)
        ? std::min<std::size_t>(model.bone_controllers.size(), adj.size())
        : 0u;
    if (adj_count > 0) {
        calc_controller_adjustments(model, controllers, adj.data(), adj_count);
    }

    bool has_seq = false;
    u32 avail_blends = 1u;
    if (!model.sequences.empty() && sequence_index < model.sequences.size()) {
        const MdlSequence& seq = model.sequences[sequence_index];
        const u32 nframes = std::max<u32>(1u, seq.num_frames);
        const std::size_t poses_per_blend = static_cast<std::size_t>(nframes) * num_bones;
        if (poses_per_blend > 0 && seq.frames.size() >= poses_per_blend) {
            has_seq = true;
            avail_blends = std::max<u32>(
                1u,
                std::min<u32>(seq.num_blends, static_cast<u32>(seq.frames.size() / poses_per_blend))
            );
        }
    }

    if (!has_seq) {
        for (std::size_t bi = 0; bi < num_bones; ++bi) {
            const MdlBone& b = model.bones[bi];
            Vec3 pos = sanitize_vec3({b.value[0], b.value[1], b.value[2]});
            Vec3 rot = sanitize_vec3({b.value[3], b.value[4], b.value[5]});
            if (adj_count > 0) {
                apply_bone_controller_deltas(model, bi, adj.data(), adj_count, pos, rot);
            }
            const Quat q = euler_to_quat(rot);
            out_locals[bi] = quat_pos_to_mat34(pos, q);
        }
        return;
    }

    const MdlSequence& seq = model.sequences[sequence_index];
    const u32 nframes = std::max<u32>(1u, seq.num_frames);
    const f32 safe_time = std::isfinite(time_seconds) ? time_seconds : 0.0f;
    const f32 safe_fps = (std::isfinite(seq.fps) && seq.fps > 0.0f) ? seq.fps : 1.0f;
    f32 f_frame = safe_time * safe_fps;
    if (!std::isfinite(f_frame) || f_frame < 0.0f) {
        f_frame = 0.0f;
    }
    if (seq.looping && nframes > 1u) {
        f_frame = std::fmod(f_frame, static_cast<f32>(nframes));
        if (!std::isfinite(f_frame) || f_frame < 0.0f) {
            f_frame = 0.0f;
        }
    } else {
        f_frame = std::min(f_frame, static_cast<f32>(nframes - 1u));
    }

    const f32 floor_f = std::floor(f_frame);
    const u32 f0 = static_cast<u32>(std::clamp(floor_f, 0.0f, static_cast<f32>(nframes - 1u))) % nframes;
    const u32 f1 = seq.looping ? ((f0 + 1u) % nframes) : std::min(f0 + 1u, nframes - 1u);
    const f32 frac = std::clamp(f_frame - floor_f, 0.0f, 1.0f);

    const f32 pitch_t = std::isfinite(pitch_blend_01) ? std::clamp(pitch_blend_01, 0.0f, 1.0f) : 0.5f;
    u32 b0 = 0u;
    u32 b1 = 0u;
    f32 b_frac = 0.0f;
    if (avail_blends == 2u) {
        b0 = 0u;
        b1 = 1u;
        b_frac = pitch_t;
    } else if (avail_blends == 9u) {
        // GoldSrc 3x3 yaw/pitch blend grid: blends 1 (down, center yaw), 4 (neutral 0,0), 7 (up, center yaw).
        if (pitch_t <= 0.5f) {
            b0 = 1u;
            b1 = 4u;
            b_frac = pitch_t * 2.0f;
        } else {
            b0 = 4u;
            b1 = 7u;
            b_frac = (pitch_t - 0.5f) * 2.0f;
        }
    } else if (avail_blends > 2u) {
        const f32 bf = pitch_t * static_cast<f32>(avail_blends - 1u);
        const f32 bfloor = std::floor(bf);
        b0 = static_cast<u32>(std::clamp(bfloor, 0.0f, static_cast<f32>(avail_blends - 1u)));
        b1 = std::min(b0 + 1u, avail_blends - 1u);
        b_frac = std::clamp(bf - bfloor, 0.0f, 1.0f);
    }

    for (std::size_t bi = 0; bi < num_bones; ++bi) {
        Vec3 pos0{};
        Quat q0{};
        sample_blend_bone_pose(model, seq, num_bones, b0, f0, f1, frac, bi, adj.data(), adj_count, pos0, q0);
        if (b0 != b1 && b_frac > 1e-4f) {
            Vec3 pos1{};
            Quat q1{};
            sample_blend_bone_pose(model, seq, num_bones, b1, f0, f1, frac, bi, adj.data(), adj_count, pos1, q1);
            pos0 = lerp_vec3(pos0, pos1, b_frac);
            q0 = quat_slerp(q0, q1, b_frac);
        }
        out_locals[bi] = quat_pos_to_mat34(pos0, q0);
    }
}

bool is_upper_body_root_name(std::string_view name) noexcept {
    if (icontains_ascii(name, "pelvis") || icontains_ascii(name, "hip") ||
        icontains_ascii(name, "thigh") || icontains_ascii(name, "calf") ||
        icontains_ascii(name, "leg") || icontains_ascii(name, "foot") ||
        icontains_ascii(name, "toe")) {
        return false;
    }
    return icontains_ascii(name, "spine") ||
           icontains_ascii(name, "torso") ||
           icontains_ascii(name, "chest") ||
           icontains_ascii(name, "upper") ||
           icontains_ascii(name, "clavicle") ||
           icontains_ascii(name, "shoulder") ||
           icontains_ascii(name, "neck") ||
           icontains_ascii(name, "head") ||
           icontains_ascii(name, "arm") ||
           icontains_ascii(name, "hand") ||
           icontains_ascii(name, "finger") ||
           icontains_ascii(name, "weapon") ||
           icontains_ascii(name, "gun");
}

// Classifies GoldSrc humanoid rig bones into lower-body gait (root/pelvis/legs -> 0)
// and upper-body action (Spine and all descendants -> 1), matching Valve's StudioSetupBones().
bool compute_upper_body_bone_mask(const Mdl10Model& model, u8* out_upper_mask) noexcept {
    const std::size_t num_bones = model.bones.size();
    if (num_bones < 2u) {
        for (std::size_t i = 0; i < num_bones; ++i) {
            out_upper_mask[i] = 0u;
        }
        return false;
    }

    std::array<u8, 256> visited{};
    auto classify = [&](auto& self, std::size_t bi, int depth) -> u8 {
        if (bi >= num_bones || depth > 256) {
            return 0u;
        }
        if (visited[bi] == 2u) {
            return out_upper_mask[bi];
        }
        if (visited[bi] == 1u) {
            return 0u;
        }
        visited[bi] = 1u;
        u8 upper = is_upper_body_root_name(model.bones[bi].name) ? 1u : 0u;
        if (upper == 0u) {
            const i32 p = model.bones[bi].parent;
            if (p >= 0 && static_cast<std::size_t>(p) < num_bones && static_cast<std::size_t>(p) != bi) {
                upper = self(self, static_cast<std::size_t>(p), depth + 1);
            }
        }
        out_upper_mask[bi] = upper;
        visited[bi] = 2u;
        return upper;
    };

    std::size_t upper_count = 0;
    for (std::size_t bi = 0; bi < num_bones; ++bi) {
        if (classify(classify, bi, 0) != 0u) {
            ++upper_count;
        }
    }
    return upper_count > 0u && upper_count < num_bones;
}

void skin_vertices_yup(
    const Mdl10Model& model,
    const MdlBoneMatrix* bone_ptr,
    std::size_t num_bones,
    std::vector<MdlVertex>& out_vertices
) {
    out_vertices.resize(model.skinned_verts.size());
    for (std::size_t i = 0; i < model.skinned_verts.size(); ++i) {
        const auto& sv = model.skinned_verts[i];
        Vec3 p = sanitize_vec3(sv.local_pos);
        Vec3 n = sanitize_vec3(sv.local_normal, {0.0f, 0.0f, 1.0f});
        if (sv.pos_bone < num_bones) {
            p = transform_point(bone_ptr[sv.pos_bone], p);
        }
        if (sv.norm_bone < num_bones) {
            n = transform_normal(bone_ptr[sv.norm_bone], n);
        }
        const Vec3 py = sanitize_vec3(goldsrc_to_yup(p));
        const Vec3 ny = sanitize_vec3(math::normalize(goldsrc_to_yup(n)), {0.0f, 1.0f, 0.0f});
        const f32 uv_u = sv.chrome
            ? std::clamp(0.5f + ny.x * 0.45f, 0.05f, 0.95f)
            : sanitize_f32(sv.uv.x);
        const f32 uv_v = sv.chrome
            ? std::clamp(0.5f - ny.y * 0.45f, 0.05f, 0.95f)
            : sanitize_f32(sv.uv.y);
        out_vertices[i] = MdlVertex{
            {py.x, py.y, py.z},
            {ny.x, ny.y, ny.z},
            {uv_u, uv_v}
        };
    }
}

int hitgroup_priority(i32 hitgroup) noexcept {
    switch (hitgroup) {
        case kHitGroupShield:   return 5;
        case kHitGroupHead:     return 4;
        case kHitGroupChest:    return 3;
        case kHitGroupStomach:  return 2;
        case kHitGroupLeftArm:
        case kHitGroupRightArm:
        case kHitGroupLeftLeg:
        case kHitGroupRightLeg: return 1;
        default:                return 0;
    }
}

} // namespace

u8 MdlControllerValues::encode_value(const MdlBoneController& bc, f32 desired_deg_or_units) noexcept {
    if (!std::isfinite(desired_deg_or_units)) {
        return (bc.index == 4) ? 0u : 128u;
    }
    if (bc.index == 4) {
        const f32 span = bc.end - bc.start;
        if (std::abs(span) < 1e-6f) return 0u;
        const f32 frac = std::clamp((desired_deg_or_units - bc.start) / span, 0.0f, 1.0f);
        return static_cast<u8>(std::clamp(std::lround(frac * 64.0f), 0l, 64l));
    }
    if ((bc.type & kStudioCtrlRLoop) != 0) {
        f32 rel = std::fmod(desired_deg_or_units - bc.start, 360.0f);
        if (rel < 0.0f) rel += 360.0f;
        const long q = std::lround(rel * (256.0f / 360.0f));
        return static_cast<u8>(static_cast<unsigned long>(q) & 0xFFul);
    }
    const f32 span = bc.end - bc.start;
    if (std::abs(span) < 1e-6f) {
        return 128u;
    }
    const f32 frac = std::clamp((desired_deg_or_units - bc.start) / span, 0.0f, 1.0f);
    return static_cast<u8>(std::clamp(std::lround(frac * 255.0f), 0l, 255l));
}

u32 resolve_mdl10_skin_texture(
    const Mdl10Model& model,
    u16 skin_ref,
    i32 skin_family
) noexcept {
    if (model.textures.empty()) {
        return 0u;
    }
    u32 tex_idx = static_cast<u32>(skin_ref);
    if (model.num_skin_ref > 0u &&
        model.num_skin_families > 0u &&
        skin_ref < model.num_skin_ref &&
        model.skin_families.size() >= static_cast<std::size_t>(model.num_skin_ref) * model.num_skin_families) {
        const u32 fam = (skin_family > 0 && static_cast<u32>(skin_family) < model.num_skin_families)
            ? static_cast<u32>(skin_family)
            : 0u;
        const std::size_t idx = static_cast<std::size_t>(fam) * model.num_skin_ref + skin_ref;
        tex_idx = model.skin_families[idx];
    }
    return (tex_idx < model.textures.size()) ? tex_idx : 0u;
}

i32 calc_mdl10_body_value(
    const Mdl10Model& model,
    i32 current_body,
    u32 bodypart_index,
    i32 submodel_index
) noexcept {
    if (bodypart_index >= model.bodyparts.size()) {
        return std::max<i32>(0, current_body);
    }
    const MdlBodypart& bp = model.bodyparts[bodypart_index];
    const i32 num_sub = static_cast<i32>(bp.submodels.size());
    if (num_sub <= 1) {
        return std::max<i32>(0, current_body);
    }
    const i32 base = std::max<i32>(1, bp.base);
    const i32 safe_body = std::max<i32>(0, current_body);
    const i32 current_sub = (safe_body / base) % num_sub;
    const i32 target_sub = std::clamp(submodel_index, 0, num_sub - 1);
    return safe_body - (current_sub * base) + (target_sub * base);
}

void select_mdl10_body_batches(
    const Mdl10Model& model,
    i32 body_value,
    i32 skin_family,
    std::vector<MdlMeshBatch>& out_batches
) {
    out_batches.clear();
    if (model.bodyparts.empty()) {
        out_batches = model.batches;
        for (auto& b : out_batches) {
            b.texture_index = resolve_mdl10_skin_texture(model, b.skin_ref, skin_family);
        }
        return;
    }

    const i32 safe_body = std::max<i32>(0, body_value);
    for (const MdlBodypart& bp : model.bodyparts) {
        if (bp.submodels.empty()) {
            continue;
        }
        const i32 num_sub = static_cast<i32>(bp.submodels.size());
        const i32 base = std::max<i32>(1, bp.base);
        const i32 sub_idx = (num_sub > 1) ? ((safe_body / base) % num_sub) : 0;
        const MdlSubmodelBatchSpan& span = bp.submodels[static_cast<std::size_t>(sub_idx)];
        const std::size_t end_b = std::min<std::size_t>(
            model.all_submodel_batches.size(),
            static_cast<std::size_t>(span.first_batch) + span.batch_count
        );
        for (std::size_t bi = span.first_batch; bi < end_b; ++bi) {
            MdlMeshBatch batch = model.all_submodel_batches[bi];
            batch.texture_index = resolve_mdl10_skin_texture(model, batch.skin_ref, skin_family);
            out_batches.push_back(batch);
        }
    }
}

i32 find_mdl_sequence(
    const Mdl10Model& model,
    std::initializer_list<std::string_view> hints
) noexcept {
    for (const std::string_view hint : hints) {
        if (hint.empty()) {
            continue;
        }
        for (std::size_t i = 0; i < model.sequences.size(); ++i) {
            if (iequals_ascii(model.sequences[i].name, hint)) {
                return static_cast<i32>(i);
            }
        }
    }
    for (const std::string_view hint : hints) {
        if (hint.empty()) {
            continue;
        }
        for (std::size_t i = 0; i < model.sequences.size(); ++i) {
            if (icontains_ascii(model.sequences[i].name, hint)) {
                return static_cast<i32>(i);
            }
        }
    }
    return -1;
}

void evaluate_mdl10_layered_pose(
    const Mdl10Model& model,
    u32 gait_sequence_index,
    f32 gait_time_seconds,
    u32 upper_sequence_index,
    f32 upper_time_seconds,
    f32 pitch_blend_01,
    bool prefer_upper_when_unsplit,
    std::vector<MdlVertex>& out_vertices,
    std::vector<MdlBoneMatrix>* out_bone_matrices,
    const MdlControllerValues* controllers
) {
    const std::size_t num_bones = model.bones.size();
    std::array<MdlBoneMatrix, 128> stack_bones;
    std::array<MdlBoneMatrix, 128> stack_locals;
    std::array<MdlBoneMatrix, 128> stack_upper_locals;
    std::array<u8, 128> stack_states{};
    std::array<u8, 128> stack_upper_mask{};

    MdlBoneMatrix* bone_ptr = nullptr;
    MdlBoneMatrix* local_ptr = nullptr;
    MdlBoneMatrix* upper_local_ptr = nullptr;
    u8* state_ptr = nullptr;
    u8* upper_mask_ptr = nullptr;

    if (num_bones <= stack_bones.size()) {
        bone_ptr = stack_bones.data();
        local_ptr = stack_locals.data();
        upper_local_ptr = stack_upper_locals.data();
        state_ptr = stack_states.data();
        upper_mask_ptr = stack_upper_mask.data();
    } else {
        thread_local std::vector<MdlBoneMatrix> heap_bones;
        thread_local std::vector<MdlBoneMatrix> heap_locals;
        thread_local std::vector<MdlBoneMatrix> heap_upper_locals;
        thread_local std::vector<u8> heap_states;
        thread_local std::vector<u8> heap_upper_mask;
        heap_bones.resize(num_bones);
        heap_locals.resize(num_bones);
        heap_upper_locals.resize(num_bones);
        heap_states.assign(num_bones, 0u);
        heap_upper_mask.assign(num_bones, 0u);
        bone_ptr = heap_bones.data();
        local_ptr = heap_locals.data();
        upper_local_ptr = heap_upper_locals.data();
        state_ptr = heap_states.data();
        upper_mask_ptr = heap_upper_mask.data();
    }

    const bool distinct_layers =
        (gait_sequence_index != upper_sequence_index) ||
        (std::abs(gait_time_seconds - upper_time_seconds) > 1e-4f);
    const bool has_split = distinct_layers && compute_upper_body_bone_mask(model, upper_mask_ptr);

    if (has_split) {
        evaluate_sequence_locals(model, gait_sequence_index, gait_time_seconds, 0.5f, controllers, local_ptr);
        evaluate_sequence_locals(model, upper_sequence_index, upper_time_seconds, pitch_blend_01, controllers, upper_local_ptr);
        for (std::size_t bi = 0; bi < num_bones; ++bi) {
            if (upper_mask_ptr[bi] != 0u) {
                local_ptr[bi] = upper_local_ptr[bi];
            }
        }
    } else {
        const u32 chosen_seq = prefer_upper_when_unsplit ? upper_sequence_index : gait_sequence_index;
        const f32 chosen_time = prefer_upper_when_unsplit ? upper_time_seconds : gait_time_seconds;
        evaluate_sequence_locals(model, chosen_seq, chosen_time, pitch_blend_01, controllers, local_ptr);
    }

    auto resolve_bone = [&](auto& self, std::size_t bi) -> void {
        if (state_ptr[bi] == 2u) {
            return;
        }
        if (state_ptr[bi] == 1u) {
            bone_ptr[bi] = local_ptr[bi];
            state_ptr[bi] = 2u;
            return;
        }
        state_ptr[bi] = 1u;
        const i32 parent = model.bones[bi].parent;
        if (parent >= 0 && static_cast<std::size_t>(parent) < num_bones && static_cast<std::size_t>(parent) != bi) {
            const std::size_t p_idx = static_cast<std::size_t>(parent);
            self(self, p_idx);
            bone_ptr[bi] = concat_mat34(bone_ptr[p_idx], local_ptr[bi]);
        } else {
            bone_ptr[bi] = local_ptr[bi];
        }
        state_ptr[bi] = 2u;
    };
    for (std::size_t bi = 0; bi < num_bones; ++bi) {
        resolve_bone(resolve_bone, bi);
    }

    if (out_bone_matrices != nullptr) {
        out_bone_matrices->assign(bone_ptr, bone_ptr + num_bones);
    }

    skin_vertices_yup(model, bone_ptr, num_bones, out_vertices);
}

void evaluate_mdl10_pose(
    const Mdl10Model& model,
    u32 sequence_index,
    f32 time_seconds,
    std::vector<MdlVertex>& out_vertices,
    f32 pitch_blend_01,
    const MdlControllerValues* controllers,
    std::vector<MdlBoneMatrix>* out_bone_matrices
) {
    evaluate_mdl10_layered_pose(
        model,
        sequence_index,
        time_seconds,
        sequence_index,
        time_seconds,
        pitch_blend_01,
        false,
        out_vertices,
        out_bone_matrices,
        controllers
    );
}

bool evaluate_mdl10_merged_pose(
    const Mdl10Model& attachment_model,
    const Mdl10Model& parent_model,
    std::span<const MdlBoneMatrix> parent_bone_matrices,
    std::vector<MdlVertex>& out_vertices
) {
    const std::size_t num_bones = attachment_model.bones.size();
    const std::size_t parent_count = std::min(parent_model.bones.size(), parent_bone_matrices.size());
    if (num_bones == 0 || parent_count == 0 || attachment_model.skinned_verts.empty()) {
        return false;
    }

    std::array<MdlBoneMatrix, 128> stack_bones;
    std::array<MdlBoneMatrix, 128> stack_locals;
    std::array<i32, 128> stack_parent_match;
    std::array<u8, 128> stack_states{};

    MdlBoneMatrix* bone_ptr = nullptr;
    MdlBoneMatrix* local_ptr = nullptr;
    i32* match_ptr = nullptr;
    u8* state_ptr = nullptr;

    if (num_bones <= stack_bones.size()) {
        bone_ptr = stack_bones.data();
        local_ptr = stack_locals.data();
        match_ptr = stack_parent_match.data();
        state_ptr = stack_states.data();
    } else {
        thread_local std::vector<MdlBoneMatrix> heap_bones;
        thread_local std::vector<MdlBoneMatrix> heap_locals;
        thread_local std::vector<i32> heap_match;
        thread_local std::vector<u8> heap_states;
        heap_bones.resize(num_bones);
        heap_locals.resize(num_bones);
        heap_match.resize(num_bones);
        heap_states.assign(num_bones, 0u);
        bone_ptr = heap_bones.data();
        local_ptr = heap_locals.data();
        match_ptr = heap_match.data();
        state_ptr = heap_states.data();
    }

    std::size_t matched_bones = 0;
    for (std::size_t bi = 0; bi < num_bones; ++bi) {
        match_ptr[bi] = -1;
        const std::string_view wname = attachment_model.bones[bi].name;
        if (!trim_bone_name(wname).empty()) {
            for (std::size_t pi = 0; pi < parent_count; ++pi) {
                if (iequals_ascii(wname, parent_model.bones[pi].name)) {
                    match_ptr[bi] = static_cast<i32>(pi);
                    ++matched_bones;
                    break;
                }
            }
        }
    }
    if (matched_bones == 0) {
        return false;
    }

    evaluate_sequence_locals(attachment_model, 0u, 0.0f, 0.5f, nullptr, local_ptr);

    auto resolve_merged = [&](auto& self, std::size_t bi) -> void {
        if (state_ptr[bi] == 2u) {
            return;
        }
        if (state_ptr[bi] == 1u) {
            bone_ptr[bi] = local_ptr[bi];
            state_ptr[bi] = 2u;
            return;
        }
        state_ptr[bi] = 1u;
        if (match_ptr[bi] >= 0) {
            bone_ptr[bi] = parent_bone_matrices[static_cast<std::size_t>(match_ptr[bi])];
        } else {
            const i32 parent = attachment_model.bones[bi].parent;
            if (parent >= 0 && static_cast<std::size_t>(parent) < num_bones && static_cast<std::size_t>(parent) != bi) {
                const std::size_t p_idx = static_cast<std::size_t>(parent);
                self(self, p_idx);
                bone_ptr[bi] = concat_mat34(bone_ptr[p_idx], local_ptr[bi]);
            } else {
                bone_ptr[bi] = local_ptr[bi];
            }
        }
        state_ptr[bi] = 2u;
    };
    for (std::size_t bi = 0; bi < num_bones; ++bi) {
        resolve_merged(resolve_merged, bi);
    }

    skin_vertices_yup(attachment_model, bone_ptr, num_bones, out_vertices);
    return !out_vertices.empty();
}

bool evaluate_mdl10_attachment_goldsrc(
    const Mdl10Model& model,
    std::span<const MdlBoneMatrix> bone_matrices,
    u32 attachment_index,
    Vec3& out_pos_goldsrc,
    Vec3* out_forward_goldsrc
) noexcept {
    if (attachment_index >= model.attachments.size()) {
        return false;
    }
    const MdlAttachment& att = model.attachments[attachment_index];
    if (att.bone < 0 || static_cast<std::size_t>(att.bone) >= bone_matrices.size()) {
        return false;
    }
    const MdlBoneMatrix& bm = bone_matrices[static_cast<std::size_t>(att.bone)];
    out_pos_goldsrc = sanitize_vec3(transform_point(bm, att.org));
    if (out_forward_goldsrc != nullptr) {
        Vec3 local_fwd{att.vectors[0][0], att.vectors[0][1], att.vectors[0][2]};
        if (math::length_sq(local_fwd) < 1e-6f) {
            local_fwd = {1.0f, 0.0f, 0.0f};
        }
        *out_forward_goldsrc = sanitize_vec3(transform_normal(bm, local_fwd), {1.0f, 0.0f, 0.0f});
    }
    return true;
}

bool evaluate_mdl10_attachment_yup(
    const Mdl10Model& model,
    std::span<const MdlBoneMatrix> bone_matrices,
    u32 attachment_index,
    Vec3& out_pos_yup
) noexcept {
    Vec3 pos_g{};
    if (!evaluate_mdl10_attachment_goldsrc(model, bone_matrices, attachment_index, pos_g, nullptr)) {
        return false;
    }
    out_pos_yup = sanitize_vec3(goldsrc_to_yup(pos_g));
    return true;
}

bool find_mdl10_hand_anchor_yup(
    const Mdl10Model& parent_model,
    std::span<const MdlBoneMatrix> parent_bone_matrices,
    Vec3& out_pos_yup
) noexcept {
    const std::size_t count = std::min(parent_model.bones.size(), parent_bone_matrices.size());
    if (count == 0) {
        return false;
    }

    static constexpr std::array<std::string_view, 6> kExactHandNames = {
        "Bip01 R Hand",
        "Bip01_R_Hand",
        "R Hand",
        "RightHand",
        "hand_r",
        "ValveBiped.Bip01_R_Hand"
    };
    for (const std::string_view target : kExactHandNames) {
        for (std::size_t i = 0; i < count; ++i) {
            if (iequals_ascii(parent_model.bones[i].name, target)) {
                const auto& m = parent_bone_matrices[i];
                out_pos_yup = sanitize_vec3(goldsrc_to_yup({m.mat[0][3], m.mat[1][3], m.mat[2][3]}));
                return true;
            }
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        const std::string_view bn = parent_model.bones[i].name;
        if (icontains_ascii(bn, "r hand") || icontains_ascii(bn, "r_hand") || icontains_ascii(bn, "righthand")) {
            const auto& m = parent_bone_matrices[i];
            out_pos_yup = sanitize_vec3(goldsrc_to_yup({m.mat[0][3], m.mat[1][3], m.mat[2][3]}));
            return true;
        }
    }
    return false;
}

MdlHitboxRayHit raycast_mdl10_hitboxes_goldsrc(
    const Mdl10Model& model,
    std::span<const MdlBoneMatrix> bone_matrices,
    const math::Mat3x4& entity_world_from_model_goldsrc,
    Vec3 ray_start_goldsrc,
    Vec3 ray_end_goldsrc,
    f32 extra_inflate_units
) noexcept {
    MdlHitboxRayHit best{};
    if (model.hitboxes.empty() || bone_matrices.empty()) {
        return best;
    }

    const Vec3 seg_world = math::sub(ray_end_goldsrc, ray_start_goldsrc);
    const f32 total_len = math::length(seg_world);
    if (!std::isfinite(total_len)) {
        return best;
    }

    const Vec3 model_start = math::mat3x4_inverse_transform_point(entity_world_from_model_goldsrc, ray_start_goldsrc);
    const Vec3 model_end   = math::mat3x4_inverse_transform_point(entity_world_from_model_goldsrc, ray_end_goldsrc);
    const f32 inflate = std::isfinite(extra_inflate_units) ? std::max(0.0f, extra_inflate_units) : 0.0f;

    for (std::size_t hi = 0; hi < model.hitboxes.size(); ++hi) {
        const MdlHitbox& hb = model.hitboxes[hi];
        if (hb.bone < 0 || static_cast<std::size_t>(hb.bone) >= bone_matrices.size()) {
            continue;
        }

        const math::Mat3x4 bone_mat = to_math_mat3x4(bone_matrices[static_cast<std::size_t>(hb.bone)]);
        const Vec3 p0 = math::mat3x4_inverse_transform_point(bone_mat, model_start);
        const Vec3 p1 = math::mat3x4_inverse_transform_point(bone_mat, model_end);
        const Vec3 dir = math::sub(p1, p0);

        const f32 bmin[3] = {
            std::min(hb.bbmin.x, hb.bbmax.x) - inflate,
            std::min(hb.bbmin.y, hb.bbmax.y) - inflate,
            std::min(hb.bbmin.z, hb.bbmax.z) - inflate
        };
        const f32 bmax[3] = {
            std::max(hb.bbmin.x, hb.bbmax.x) + inflate,
            std::max(hb.bbmin.y, hb.bbmax.y) + inflate,
            std::max(hb.bbmin.z, hb.bbmax.z) + inflate
        };
        const f32 orig[3] = {p0.x, p0.y, p0.z};
        const f32 d[3]    = {dir.x, dir.y, dir.z};

        f32 t_min = 0.0f;
        f32 t_max = 1.0f;
        Vec3 enter_normal_local{0.0f, 0.0f, 1.0f};
        bool started_outside = false;
        bool slab_miss = false;

        for (int axis = 0; axis < 3; ++axis) {
            if (std::abs(d[axis]) < 1e-6f) {
                if (orig[axis] < bmin[axis] || orig[axis] > bmax[axis]) {
                    slab_miss = true;
                    break;
                }
            } else {
                const f32 inv_d = 1.0f / d[axis];
                f32 t1 = (bmin[axis] - orig[axis]) * inv_d;
                f32 t2 = (bmax[axis] - orig[axis]) * inv_d;
                f32 sign = -1.0f;
                if (t1 > t2) {
                    std::swap(t1, t2);
                    sign = 1.0f;
                }
                if (t1 > t_min) {
                    t_min = t1;
                    started_outside = true;
                    enter_normal_local = {
                        axis == 0 ? sign : 0.0f,
                        axis == 1 ? sign : 0.0f,
                        axis == 2 ? sign : 0.0f
                    };
                }
                t_max = std::min(t_max, t2);
                if (t_min > t_max) {
                    slab_miss = true;
                    break;
                }
            }
        }
        if (slab_miss || t_max < 0.0f || t_min > 1.0f) {
            continue;
        }

        const f32 t_hit = std::clamp(t_min, 0.0f, 1.0f);
        const bool is_closer = !best.hit || (t_hit + 1e-4f < best.fraction);
        const bool is_tie_better = best.hit &&
                                   (std::abs(t_hit - best.fraction) <= 1e-4f) &&
                                   (hitgroup_priority(hb.group) > hitgroup_priority(best.hitgroup));
        if (is_closer || is_tie_better) {
            best.hit = true;
            best.fraction = t_hit;
            best.distance = t_hit * total_len;
            best.hitbox_index = static_cast<i32>(hi);
            best.bone = hb.bone;
            best.hitgroup = hb.group;
            best.hit_point_goldsrc = lerp_vec3(ray_start_goldsrc, ray_end_goldsrc, t_hit);
            if (started_outside) {
                const Vec3 model_n = math::mat3x4_transform_vector(bone_mat, enter_normal_local);
                const Vec3 world_n = math::mat3x4_transform_vector(entity_world_from_model_goldsrc, model_n);
                best.hit_normal_goldsrc = sanitize_vec3(math::normalize(world_n), {0.0f, 0.0f, 1.0f});
            } else if (total_len > 1e-5f) {
                best.hit_normal_goldsrc = sanitize_vec3(math::scale(seg_world, -1.0f / total_len), {0.0f, 0.0f, 1.0f});
            }
        }
    }
    return best;
}

MdlHitboxRayHit raycast_mdl10_hitboxes_goldsrc(
    const Mdl10Model& model,
    std::span<const MdlBoneMatrix> bone_matrices,
    Vec3 entity_origin_goldsrc,
    f32 entity_yaw_radians,
    Vec3 ray_start_goldsrc,
    Vec3 ray_end_goldsrc,
    f32 extra_inflate_units
) noexcept {
    const f32 yaw = std::isfinite(entity_yaw_radians) ? entity_yaw_radians : 0.0f;
    const math::Quaternion q = math::quat_from_euler_rad(0.0f, 0.0f, yaw);
    const math::Mat3x4 world_from_model = math::mat3x4_from_quat_pos(q, sanitize_vec3(entity_origin_goldsrc));
    return raycast_mdl10_hitboxes_goldsrc(
        model,
        bone_matrices,
        world_from_model,
        ray_start_goldsrc,
        ray_end_goldsrc,
        extra_inflate_units
    );
}

f32 hitgroup_damage_multiplier_goldsrc(i32 hitgroup) noexcept {
    switch (hitgroup) {
        case kHitGroupHead:     return 4.0f;
        case kHitGroupChest:    return 1.0f;
        case kHitGroupStomach:  return 1.25f;
        case kHitGroupLeftArm:
        case kHitGroupRightArm:
        case kHitGroupLeftLeg:
        case kHitGroupRightLeg: return 0.75f;
        case kHitGroupShield:   return 0.0f;
        case kHitGroupGeneric:
        default:                return 1.0f;
    }
}

Result<Mdl10Model> parse_mdl10(
    std::span<const u8> bytes,
    std::span<const u8> ext_texture_mdl_bytes,
    std::span<const std::span<const u8>> ext_seqgroup_mdls,
    i32 body_index
) {
    if (bytes.size() < kMdlHeaderMinSize) {
        return Error{"MDL buffer too small for studiohdr_t"};
    }

    const u32 magic = read_le<u32>(bytes.data() + 0);
    const i32 version = read_le<i32>(bytes.data() + 4);
    if (magic != kMdlMagicIdst || version != kMdlVersionGoldSrc) {
        return Error{"Not a valid GoldSrc MDL v10 (IDST) file"};
    }

    Mdl10Model out{};
    out.name = read_fixed_cstr(bytes.data() + 8, 64u);
    out.eye_position_goldsrc = sanitize_vec3({
        read_le<f32>(bytes.data() + 76),
        read_le<f32>(bytes.data() + 80),
        read_le<f32>(bytes.data() + 84)
    });
    out.hull_min_goldsrc = sanitize_vec3({
        read_le<f32>(bytes.data() + 88),
        read_le<f32>(bytes.data() + 92),
        read_le<f32>(bytes.data() + 96)
    });
    out.hull_max_goldsrc = sanitize_vec3({
        read_le<f32>(bytes.data() + 100),
        read_le<f32>(bytes.data() + 104),
        read_le<f32>(bytes.data() + 108)
    });
    out.bbmin_goldsrc = sanitize_vec3({
        read_le<f32>(bytes.data() + 112),
        read_le<f32>(bytes.data() + 116),
        read_le<f32>(bytes.data() + 120)
    });
    out.bbmax_goldsrc = sanitize_vec3({
        read_le<f32>(bytes.data() + 124),
        read_le<f32>(bytes.data() + 128),
        read_le<f32>(bytes.data() + 132)
    });
    out.header_flags = read_le<i32>(bytes.data() + 136);

    const i32 num_bones           = read_le<i32>(bytes.data() + 140);
    const i32 bone_index          = read_le<i32>(bytes.data() + 144);
    const i32 num_bonecontrollers = read_le<i32>(bytes.data() + 148);
    const i32 bonecontroller_idx  = read_le<i32>(bytes.data() + 152);
    const i32 num_hitboxes        = read_le<i32>(bytes.data() + 156);
    const i32 hitbox_index        = read_le<i32>(bytes.data() + 160);
    const i32 num_seqs            = read_le<i32>(bytes.data() + 164);
    const i32 seq_index           = read_le<i32>(bytes.data() + 168);
    const i32 num_seqgroups       = read_le<i32>(bytes.data() + 172);
    const i32 seqgroup_index      = read_le<i32>(bytes.data() + 176);
    const i32 num_bodyparts       = read_le<i32>(bytes.data() + 204);
    const i32 bodypart_index      = read_le<i32>(bytes.data() + 208);
    const i32 num_attachments     = (bytes.size() >= 220u) ? read_le<i32>(bytes.data() + 212) : 0;
    const i32 attachment_index    = (bytes.size() >= 220u) ? read_le<i32>(bytes.data() + 216) : 0;

    // 1. Parse Bones (rest value[6] + RLE scale[6] + flags + bonecontroller[6])
    if (num_bones > 0 && num_bones <= kMaxMdlBones &&
        table_in_bounds(bytes.size(), bone_index, num_bones, kStudioBoneSize)) {
        out.bones.resize(static_cast<std::size_t>(num_bones));
        for (i32 i = 0; i < num_bones; ++i) {
            const u8* b = bytes.data() + static_cast<std::size_t>(bone_index) + static_cast<std::size_t>(i) * kStudioBoneSize;
            MdlBone& bone = out.bones[static_cast<std::size_t>(i)];
            bone.name = read_fixed_cstr(b, 32u);
            bone.parent = read_le<i32>(b + 32);
            bone.flags = read_le<i32>(b + 36);
            for (int c = 0; c < 6; ++c) {
                bone.bone_controller[c] = read_le<i32>(b + 40 + c * 4);
                const f32 v = read_le<f32>(b + 64 + c * 4);
                const f32 sc = read_le<f32>(b + 88 + c * 4);
                bone.value[c] = std::isfinite(v) ? v : 0.0f;
                bone.scale[c] = std::isfinite(sc) ? sc : 0.0f;
            }
        }
    }

    // 1b. Parse Bone Controllers (mstudiobonecontroller_t, 24 bytes)
    if (num_bonecontrollers > 0 && num_bonecontrollers <= kMaxMdlBoneControllers &&
        table_in_bounds(bytes.size(), bonecontroller_idx, num_bonecontrollers, kStudioBoneCtrlSize)) {
        out.bone_controllers.reserve(static_cast<std::size_t>(num_bonecontrollers));
        for (i32 i = 0; i < num_bonecontrollers; ++i) {
            const u8* bc_ptr = bytes.data() + static_cast<std::size_t>(bonecontroller_idx)
                               + static_cast<std::size_t>(i) * kStudioBoneCtrlSize;
            MdlBoneController bc{};
            bc.bone  = read_le<i32>(bc_ptr + 0);
            bc.type  = read_le<i32>(bc_ptr + 4);
            bc.start = sanitize_f32(read_le<f32>(bc_ptr + 8));
            bc.end   = sanitize_f32(read_le<f32>(bc_ptr + 12));
            bc.rest  = read_le<i32>(bc_ptr + 16);
            bc.index = read_le<i32>(bc_ptr + 20);
            out.bone_controllers.push_back(bc);
        }
    }

    // 1c. Parse Per-Bone Hitboxes (mstudiobbox_t, 32 bytes)
    if (num_hitboxes > 0 && num_hitboxes <= kMaxMdlHitboxes &&
        table_in_bounds(bytes.size(), hitbox_index, num_hitboxes, kStudioHitboxSize)) {
        out.hitboxes.reserve(static_cast<std::size_t>(num_hitboxes));
        for (i32 i = 0; i < num_hitboxes; ++i) {
            const u8* hb_ptr = bytes.data() + static_cast<std::size_t>(hitbox_index)
                               + static_cast<std::size_t>(i) * kStudioHitboxSize;
            MdlHitbox hb{};
            hb.bone  = read_le<i32>(hb_ptr + 0);
            hb.group = read_le<i32>(hb_ptr + 4);
            hb.bbmin = sanitize_vec3({
                read_le<f32>(hb_ptr + 8),
                read_le<f32>(hb_ptr + 12),
                read_le<f32>(hb_ptr + 16)
            });
            hb.bbmax = sanitize_vec3({
                read_le<f32>(hb_ptr + 20),
                read_le<f32>(hb_ptr + 24),
                read_le<f32>(hb_ptr + 28)
            });
            out.hitboxes.push_back(hb);
        }
    }

    // 1d. Parse Attachments (mstudioattachment_t, 88 bytes)
    if (num_attachments > 0 && num_attachments <= kMaxMdlAttachments &&
        table_in_bounds(bytes.size(), attachment_index, num_attachments, kStudioAttachmentSize)) {
        out.attachments.reserve(static_cast<std::size_t>(num_attachments));
        for (i32 i = 0; i < num_attachments; ++i) {
            const u8* att_ptr = bytes.data() + static_cast<std::size_t>(attachment_index)
                                + static_cast<std::size_t>(i) * kStudioAttachmentSize;
            MdlAttachment att{};
            att.name = read_fixed_cstr(att_ptr, 32u);
            att.type = read_le<i32>(att_ptr + 32);
            att.bone = read_le<i32>(att_ptr + 36);
            att.org  = sanitize_vec3({
                read_le<f32>(att_ptr + 40),
                read_le<f32>(att_ptr + 44),
                read_le<f32>(att_ptr + 48)
            });
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                    att.vectors[r][c] = sanitize_f32(read_le<f32>(att_ptr + 52 + (r * 3 + c) * 4));
                }
            }
            out.attachments.push_back(std::move(att));
        }
    }

    // 2. Parse Sequences & Decode Multi-Blend RLE mstudioanimvalue_t Keyframes (seqgroup == 0 and external IDSQ groups)
    if (!out.bones.empty() && num_seqs > 0 && num_seqs <= kMaxMdlSeqs &&
        table_in_bounds(bytes.size(), seq_index, num_seqs, kStudioSeqDescSize)) {
        out.sequences.reserve(static_cast<std::size_t>(num_seqs));
        std::size_t total_poses = 0;
        for (i32 si = 0; si < num_seqs; ++si) {
            const u8* s = bytes.data() + static_cast<std::size_t>(seq_index) + static_cast<std::size_t>(si) * kStudioSeqDescSize;
            MdlSequence seq{};
            seq.name = read_fixed_cstr(s, 32u);
            const f32 raw_fps = read_le<f32>(s + 32);
            seq.fps = std::isfinite(raw_fps) ? std::max(1.0f, raw_fps) : 1.0f;
            // Authentic GoldSrc mstudioseqdesc_t (176 bytes):
            //   32: fps, 36: flags (STUDIO_LOOPING=1), 40: activity, 44: actweight,
            //   48: numevents, 52: eventindex, 56: numframes, 76: linearmovement,
            //   120: numblends, 124: animindex, 156: seqgroup
            const i32 flags = read_le<i32>(s + 36);
            seq.looping = (flags & 1) != 0;
            seq.activity = read_le<i32>(s + 40);
            seq.act_weight = read_le<i32>(s + 44);
            const i32 num_events  = read_le<i32>(s + 48);
            const i32 event_index = read_le<i32>(s + 52);
            const i32 nframes = std::clamp(read_le<i32>(s + 56), 1, 2048);
            seq.num_frames = static_cast<u32>(nframes);
            seq.linear_movement_goldsrc = sanitize_vec3({
                read_le<f32>(s + 76),
                read_le<f32>(s + 80),
                read_le<f32>(s + 84)
            });
            const i32 raw_blends = std::clamp(read_le<i32>(s + 120), 1, 9);
            seq.num_blends = static_cast<u32>(raw_blends);
            const i32 anim_index = read_le<i32>(s + 124);
            const i32 seq_group  = read_le<i32>(s + 156);

            if (num_events > 0) {
                const i32 clamped_events = std::min(num_events, kMaxMdlSeqEvents);
                if (table_in_bounds(bytes.size(), event_index, clamped_events, kStudioEventSize)) {
                    seq.events.reserve(static_cast<std::size_t>(clamped_events));
                    for (i32 ei = 0; ei < clamped_events; ++ei) {
                        const u8* ev_ptr = bytes.data() + static_cast<std::size_t>(event_index)
                                           + static_cast<std::size_t>(ei) * kStudioEventSize;
                        const i32 ev_frame = read_le<i32>(ev_ptr + 0);
                        const i32 ev_code  = read_le<i32>(ev_ptr + 4);
                        const char* raw_opts = reinterpret_cast<const char*>(ev_ptr + 12);
                        std::size_t olen = 0;
                        while (olen < 64u && raw_opts[olen] != '\0') {
                            ++olen;
                        }
                        std::string sanitized_opts;
                        sanitized_opts.reserve(olen);
                        for (std::size_t k = 0; k < olen; ++k) {
                            const unsigned char ch = static_cast<unsigned char>(raw_opts[k]);
                            if (ch >= 0x20u && ch <= 0x7Eu) {
                                sanitized_opts.push_back(static_cast<char>(ch));
                            }
                        }
                        seq.events.push_back(MdlAnimEvent{ev_frame, ev_code, std::move(sanitized_opts)});
                    }
                }
            }

            std::span<const u8> anim_src{};
            std::size_t eff_anim_ofs = 0;
            bool eff_anim_ok = false;
            if (seq_group == 0) {
                anim_src = bytes;
                if (anim_index > 0) {
                    eff_anim_ofs = static_cast<std::size_t>(anim_index);
                    eff_anim_ok = (eff_anim_ofs <= bytes.size());
                    // Add mstudioseqgroup_t::data (offset 100 in 104-byte struct) if present
                    if (eff_anim_ok && num_seqgroups > 0 && table_in_bounds(bytes.size(), seqgroup_index, 1, 104u)) {
                        const i32 sg_data = read_le<i32>(bytes.data() + static_cast<std::size_t>(seqgroup_index) + 100u);
                        if (sg_data > 0) {
                            const std::size_t usg = static_cast<std::size_t>(sg_data);
                            if (usg <= bytes.size() - eff_anim_ofs) {
                                eff_anim_ofs += usg;
                            } else {
                                eff_anim_ok = false;
                            }
                        } else if (sg_data < 0) {
                            eff_anim_ok = false;
                        }
                    }
                }
            } else if (seq_group > 0 && static_cast<std::size_t>(seq_group - 1) < ext_seqgroup_mdls.size()) {
                const auto candidate = ext_seqgroup_mdls[static_cast<std::size_t>(seq_group - 1)];
                if (candidate.size() >= 8u &&
                    read_le<u32>(candidate.data() + 0) == kMdlSeqMagicIdsq &&
                    read_le<i32>(candidate.data() + 4) == kMdlVersionGoldSrc &&
                    anim_index > 0) {
                    anim_src = candidate;
                    eff_anim_ofs = static_cast<std::size_t>(anim_index);
                    eff_anim_ok = (eff_anim_ofs <= anim_src.size());
                }
            }

            bool valid_anim = false;
            if (eff_anim_ok && !anim_src.empty() && eff_anim_ofs <= anim_src.size()) {
                const std::size_t max_entries = (anim_src.size() - eff_anim_ofs) / 12u;
                if (out.bones.size() <= max_entries) {
                    valid_anim = true;
                    const u32 fit_blends = static_cast<u32>(std::max<std::size_t>(1u, max_entries / out.bones.size()));
                    seq.num_blends = std::min(seq.num_blends, fit_blends);
                } else {
                    seq.num_blends = 1u;
                }
            } else {
                seq.num_blends = 1u;
            }
            seq.has_anim_data = valid_anim;

            const std::size_t poses_per_blend = static_cast<std::size_t>(seq.num_frames) * out.bones.size();
            const std::size_t seq_poses = static_cast<std::size_t>(seq.num_blends) * poses_per_blend;
            if (seq_poses > kMaxMdlTotalPoses - total_poses) {
                break;
            }
            total_poses += seq_poses;
            seq.frames.resize(seq_poses);

            for (u32 b = 0; b < seq.num_blends; ++b) {
                const std::size_t blend_base = static_cast<std::size_t>(b) * poses_per_blend;
                for (u32 f = 0; f < seq.num_frames; ++f) {
                    for (std::size_t bi = 0; bi < out.bones.size(); ++bi) {
                        const MdlBone& bone = out.bones[bi];
                        seq.frames[blend_base + static_cast<std::size_t>(f) * out.bones.size() + bi] = MdlBoneFramePose{
                            {bone.value[0], bone.value[1], bone.value[2]},
                            {bone.value[3], bone.value[4], bone.value[5]}
                        };
                    }
                }
            }
            if (valid_anim) {
                for (u32 b = 0; b < seq.num_blends; ++b) {
                    const std::size_t blend_base = static_cast<std::size_t>(b) * poses_per_blend;
                    for (std::size_t bi = 0; bi < out.bones.size(); ++bi) {
                        const MdlBone& bone = out.bones[bi];
                        const std::size_t anim_entry_ofs =
                            eff_anim_ofs + (static_cast<std::size_t>(b) * out.bones.size() + bi) * 12u;
                        for (int c = 0; c < 6; ++c) {
                            const u16 rel_ofs = read_le<u16>(anim_src.data() + anim_entry_ofs + c * 2u);
                            if (rel_ofs != 0 && static_cast<std::size_t>(rel_ofs) <= (anim_src.size() - anim_entry_ofs)) {
                                decode_rle_anim_channel(
                                    anim_src,
                                    anim_entry_ofs + static_cast<std::size_t>(rel_ofs),
                                    seq.num_frames,
                                    bone.value[c],
                                    bone.scale[c],
                                    seq.frames,
                                    blend_base,
                                    out.bones.size(),
                                    bi,
                                    c
                                );
                            }
                        }
                    }
                }
            }
            out.sequences.push_back(std::move(seq));
        }
    }

    // 3. Decode Skins & Skin Families (main .mdl first, then sibling *T.mdl fallback!)
    decode_mdl_textures_from_buffer(
        bytes,
        out.textures,
        out.num_skin_ref,
        out.num_skin_families,
        out.skin_families,
        out.texture_flags
    );
    if (out.textures.empty() && !ext_texture_mdl_bytes.empty()) {
        decode_mdl_textures_from_buffer(
            ext_texture_mdl_bytes,
            out.textures,
            out.num_skin_ref,
            out.num_skin_families,
            out.skin_families,
            out.texture_flags
        );
    }
    if (out.textures.empty()) {
        out.textures.push_back(make_default_skin());
        out.texture_flags.push_back(0u);
    }

    // 4. Parse All Bodyparts & All Submodels -> Meshes -> TriCmd Strips/Fans so `pev->body` can switch at runtime!
    if (num_bodyparts > 0 && num_bodyparts <= kMaxMdlBodyparts &&
        table_in_bounds(bytes.size(), bodypart_index, num_bodyparts, kStudioBodypartSize)) {
        out.bodyparts.reserve(static_cast<std::size_t>(num_bodyparts));
        for (i32 bp = 0; bp < num_bodyparts; ++bp) {
            const u8* bp_ptr = bytes.data() + static_cast<std::size_t>(bodypart_index) + static_cast<std::size_t>(bp) * kStudioBodypartSize;
            const std::string bp_name = read_fixed_cstr(bp_ptr, 64u);
            const i32 raw_num_models = read_le<i32>(bp_ptr + 64);
            const i32 bp_base = std::max<i32>(1, read_le<i32>(bp_ptr + 68));
            const i32 model_index = read_le<i32>(bp_ptr + 72);
            if (raw_num_models <= 0 || !table_in_bounds(bytes.size(), model_index, 1, kStudioModelSize)) {
                continue;
            }
            const i32 clamped_models = std::min(raw_num_models, kMaxMdlSubmodelsPerPart);
            i32 num_models = clamped_models;
            while (num_models > 1 && !table_in_bounds(bytes.size(), model_index, num_models, kStudioModelSize)) {
                --num_models;
            }

            MdlBodypart bodypart{};
            bodypart.name = bp_name;
            bodypart.base = bp_base;
            bodypart.submodels.reserve(static_cast<std::size_t>(num_models));

            for (i32 sub_idx = 0; sub_idx < num_models; ++sub_idx) {
                const u8* m = bytes.data() + static_cast<std::size_t>(model_index) +
                              static_cast<std::size_t>(sub_idx) * kStudioModelSize;
                MdlSubmodelBatchSpan sub_span{};
                sub_span.name = read_fixed_cstr(m, 64u);
                sub_span.first_batch = static_cast<u32>(out.all_submodel_batches.size());

                const i32 num_mesh     = read_le<i32>(m + 72);
                const i32 mesh_index   = read_le<i32>(m + 76);
                const i32 num_verts    = read_le<i32>(m + 80);
                const i32 vert_info_ix = read_le<i32>(m + 84);
                const i32 vert_index   = read_le<i32>(m + 88);
                const i32 num_norms    = read_le<i32>(m + 92);
                const i32 norm_info_ix = read_le<i32>(m + 96);
                const i32 norm_index   = read_le<i32>(m + 100);

                // Blank submodels (e.g. `num_mesh == 0`, holstered weapon / empty backpack) record 0 batches cleanly!
                if (num_mesh > 0 && num_mesh <= kMaxMdlMeshes && num_verts > 0 &&
                    mesh_index >= 0 && vert_index >= 0 && norm_index >= 0 &&
                    table_in_bounds(bytes.size(), mesh_index, num_mesh, kStudioMeshSize) &&
                    table_in_bounds(bytes.size(), vert_index, num_verts, 12u) &&
                    (num_norms <= 0 || table_in_bounds(bytes.size(), norm_index, num_norms, 12u))) {

                    for (i32 mi = 0; mi < num_mesh; ++mi) {
                        const std::size_t m_ofs = static_cast<std::size_t>(mesh_index) + static_cast<std::size_t>(mi) * kStudioMeshSize;
                        const u8* mp = bytes.data() + m_ofs;
                        const i32 tri_index = read_le<i32>(mp + 4);
                        const i32 raw_skin_ref = read_le<i32>(mp + 8);
                        if (tri_index < 0 || static_cast<std::size_t>(tri_index) >= bytes.size()) continue;

                        const u16 skin_ref = (raw_skin_ref >= 0 && raw_skin_ref <= 65535)
                            ? static_cast<u16>(raw_skin_ref)
                            : 0u;
                        const u32 tex_idx = resolve_mdl10_skin_texture(out, skin_ref, 0);

                        const f32 inv_w = 1.0f / static_cast<f32>(std::max<u32>(out.textures[tex_idx].width, 1u));
                        const f32 inv_h = 1.0f / static_cast<f32>(std::max<u32>(out.textures[tex_idx].height, 1u));
                        const bool is_chrome = (tex_idx < out.texture_flags.size()) && ((out.texture_flags[tex_idx] & 0x0002u) != 0u);

                        const u32 batch_first = static_cast<u32>(out.indices.size());
                        std::size_t cursor = static_cast<std::size_t>(tri_index);

                        while (cursor <= bytes.size() && (bytes.size() - cursor) >= 2u) {
                            const i16 count = read_le<i16>(bytes.data() + cursor);
                            cursor += 2;
                            if (count == 0) break;

                            const bool is_fan = (count < 0);
                            const std::size_t nverts = static_cast<std::size_t>(
                                is_fan ? -static_cast<i32>(count) : static_cast<i32>(count)
                            );
                            if (nverts > (bytes.size() - cursor) / 8u) break;
                            if (nverts > kMaxMdlVertices - out.skinned_verts.size()) break;
                            const std::size_t new_indices = (nverts >= 3u) ? (nverts - 2u) * 3u : 0u;
                            if (new_indices > kMaxMdlIndices - out.indices.size()) break;

                            const u32 base_v = static_cast<u32>(out.skinned_verts.size());
                            for (std::size_t k = 0; k < nverts; ++k) {
                                const u8* tc = bytes.data() + cursor + k * 8u;
                                const u16 vi = read_le<u16>(tc + 0);
                                const u16 ni = read_le<u16>(tc + 2);
                                const i16 s  = read_le<i16>(tc + 4);
                                const i16 t  = read_le<i16>(tc + 6);

                                Vec3 lp{};
                                if (vi < static_cast<u32>(num_verts)) {
                                    const u8* vp = bytes.data() + static_cast<std::size_t>(vert_index) + static_cast<std::size_t>(vi) * 12u;
                                    lp = sanitize_vec3({read_le<f32>(vp + 0), read_le<f32>(vp + 4), read_le<f32>(vp + 8)});
                                }
                                Vec3 ln{0.0f, 0.0f, 1.0f};
                                if (num_norms > 0 && ni < static_cast<u32>(num_norms)) {
                                    const u8* np = bytes.data() + static_cast<std::size_t>(norm_index) + static_cast<std::size_t>(ni) * 12u;
                                    ln = sanitize_vec3({read_le<f32>(np + 0), read_le<f32>(np + 4), read_le<f32>(np + 8)}, {0.0f, 0.0f, 1.0f});
                                }
                                u8 pb = 0;
                                if (vert_info_ix >= 0 && vi < static_cast<u32>(num_verts)) {
                                    const std::size_t vinfo_base = static_cast<std::size_t>(vert_info_ix);
                                    if (vinfo_base < bytes.size() && static_cast<std::size_t>(vi) < (bytes.size() - vinfo_base)) {
                                        pb = bytes[vinfo_base + static_cast<std::size_t>(vi)];
                                    }
                                }
                                u8 nb = pb;
                                if (norm_info_ix >= 0 && num_norms > 0 && ni < static_cast<u32>(num_norms)) {
                                    const std::size_t ninfo_base = static_cast<std::size_t>(norm_info_ix);
                                    if (ninfo_base < bytes.size() && static_cast<std::size_t>(ni) < (bytes.size() - ninfo_base)) {
                                        nb = bytes[ninfo_base + static_cast<std::size_t>(ni)];
                                    }
                                }

                                out.skinned_verts.push_back(MdlSkinnedVertexRef{
                                    lp, ln,
                                    {static_cast<f32>(s) * inv_w, static_cast<f32>(t) * inv_h},
                                    pb, nb, is_chrome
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
                            out.all_submodel_batches.push_back(MdlMeshBatch{tex_idx, batch_first, batch_count, skin_ref});
                        }
                    }
                }

                sub_span.batch_count = static_cast<u32>(out.all_submodel_batches.size()) - sub_span.first_batch;
                bodypart.submodels.push_back(std::move(sub_span));
            }
            out.bodyparts.push_back(std::move(bodypart));
        }
    }

    select_mdl10_body_batches(out, body_index, 0, out.batches);
    evaluate_mdl10_pose(out, 0, 0.0f, out.vertices);
    return out;
}

} // namespace gsr::formats
