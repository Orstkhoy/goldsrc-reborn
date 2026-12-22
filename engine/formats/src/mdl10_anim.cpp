#include "gsr/formats/mdl10.hpp"
#include "mdl10_internal.hpp"
#include <limits>
namespace gsr::formats {
using namespace mdl_detail;
namespace {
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
    f32 extra_inflate_units,
    bool allow_shield_hitbox
) noexcept {
    MdlHitboxRayHit best{};
    MdlHitboxRayHit best_core{};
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
        if (!allow_shield_hitbox && hb.group == kHitGroupShield) {
            continue;
        }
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
        auto populate_hit = [&](MdlHitboxRayHit& dst) {
            dst.hit = true;
            dst.fraction = t_hit;
            dst.distance = t_hit * total_len;
            dst.hitbox_index = static_cast<i32>(hi);
            dst.bone = hb.bone;
            dst.hitgroup = hb.group;
            dst.hit_point_goldsrc = lerp_vec3(ray_start_goldsrc, ray_end_goldsrc, t_hit);
            if (started_outside) {
                const Vec3 model_n = math::mat3x4_transform_vector(bone_mat, enter_normal_local);
                const Vec3 world_n = math::mat3x4_transform_vector(entity_world_from_model_goldsrc, model_n);
                dst.hit_normal_goldsrc = sanitize_vec3(math::normalize(world_n), {0.0f, 0.0f, 1.0f});
            } else if (total_len > 1e-5f) {
                dst.hit_normal_goldsrc = sanitize_vec3(math::scale(seg_world, -1.0f / total_len), {0.0f, 0.0f, 1.0f});
            }
        };

        if (is_closer || is_tie_better) {
            populate_hit(best);
        }
        const bool is_core_group =
            (hb.group == kHitGroupHead || hb.group == kHitGroupChest || hb.group == kHitGroupStomach);
        if (is_core_group) {
            const bool core_closer = !best_core.hit || (t_hit + 1e-4f < best_core.fraction);
            const bool core_tie = best_core.hit &&
                                  (std::abs(t_hit - best_core.fraction) <= 1e-4f) &&
                                  (hitgroup_priority(hb.group) > hitgroup_priority(best_core.hitgroup));
            if (core_closer || core_tie) {
                populate_hit(best_core);
            }
        }
    }

    // CS 1.6 single-actor forearm penetration: if a rifle-holding arm is in front of the chest/stomach/head
    // along the exact same ray (within 22 GoldSrc units), promote the hitgroup to the core torso/head hit.
    if (best.hit && best_core.hit &&
        (best.hitgroup == kHitGroupLeftArm || best.hitgroup == kHitGroupRightArm) &&
        (best_core.distance - best.distance) <= 22.0f) {
        best.hitbox_index = best_core.hitbox_index;
        best.bone = best_core.bone;
        best.hitgroup = best_core.hitgroup;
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
    f32 extra_inflate_units,
    bool allow_shield_hitbox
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
        extra_inflate_units,
        allow_shield_hitbox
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

void apply_mdl10_viewer_chrome_uvs(
    const Mdl10Model& model,
    Vec3 viewer_right_model_yup,
    Vec3 viewer_up_model_yup,
    std::span<MdlVertex> inout_vertices
) noexcept {
    if (inout_vertices.empty() || model.skinned_verts.size() != inout_vertices.size()) {
        return;
    }
    const Vec3 r = sanitize_vec3(math::normalize(viewer_right_model_yup), {1.0f, 0.0f, 0.0f});
    const Vec3 u = sanitize_vec3(math::normalize(viewer_up_model_yup), {0.0f, 1.0f, 0.0f});
    for (std::size_t i = 0; i < inout_vertices.size(); ++i) {
        if (!model.skinned_verts[i].chrome) {
            continue;
        }
        auto& v = inout_vertices[i];
        const Vec3 n = sanitize_vec3(math::normalize({v.normal[0], v.normal[1], v.normal[2]}), {0.0f, 1.0f, 0.0f});
        v.uv[0] = std::clamp(0.5f * (1.0f + math::dot(n, r)), 0.0f, 1.0f);
        v.uv[1] = std::clamp(0.5f * (1.0f - math::dot(n, u)), 0.0f, 1.0f);
    }
}

} // namespace gsr::formats
