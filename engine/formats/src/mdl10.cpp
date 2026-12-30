#include "gsr/formats/mdl10.hpp"
#include "mdl10_internal.hpp"
namespace gsr::formats {
using namespace mdl_detail;
namespace {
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

} // namespace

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

std::vector<u32> hidden_mdl10_body_vertices(const Mdl10Model& model, i32 body_value) {
    std::vector<u32> out;
    const auto& batches = model.all_submodel_batches;
    for (const MdlBodypart& bp : model.bodyparts) {
        const i32 num_sub = static_cast<i32>(bp.submodels.size());
        for (i32 sub = 0; sub < num_sub; ++sub) {
            if (sub == (std::max<i32>(0, body_value) / std::max<i32>(1, bp.base)) % num_sub) continue;
            const MdlSubmodelBatchSpan& span = bp.submodels[static_cast<std::size_t>(sub)];
            for (std::size_t bi = span.first_batch; bi < std::size_t{span.first_batch} + span.batch_count && bi < batches.size(); ++bi) {
                const std::size_t end = std::min<std::size_t>(model.indices.size(), std::size_t{batches[bi].first_index} + batches[bi].index_count);
                for (std::size_t i = batches[bi].first_index; i < end; ++i) out.push_back(model.indices[i]);
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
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
