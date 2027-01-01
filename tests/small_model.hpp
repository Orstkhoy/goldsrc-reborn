#pragma once
// The smallest model that moves: one bone, one triangle and one animation.

#include "test_harness.hpp"

#include <cstring>
#include <vector>

inline std::vector<gsr::u8> small_animated_model() {
    // Synthetic MDL v10 with 1 bone, 1 sequence (2 frames, 10 fps) with RLE X-translation delta +10 on frame 1!
    std::vector<gsr::u8> mdl(244, 0);
    write_le<gsr::u32>(mdl, 0, gsr::formats::kMdlMagicIdst);
    write_le<gsr::i32>(mdl, 4, gsr::formats::kMdlVersionGoldSrc);
    std::memcpy(mdl.data() + 8, "models/anim_prop.mdl", 20);

    // Bone (112 bytes): parent=-1, scale[0]=1.0
    const gsr::i32 bone_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 112, 0);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bone_ofs) + 32, -1);
    write_le<gsr::f32>(mdl, static_cast<std::size_t>(bone_ofs) + 88, 1.0f); // scale[0] = 1.0

    // RLE Animation entry (mstudioanim_t = 12 bytes) + X-pos RLE stream right after it (offset = 12)
    const gsr::i32 anim_ofs = static_cast<gsr::i32>(mdl.size());
    append_le<gsr::u16>(mdl, 12u); // channel 0 (tx) relative offset = 12
    for (int c = 1; c < 6; ++c) append_le<gsr::u16>(mdl, 0u);
    // RLE header: valid=2, total=2, values = [0, 20]
    mdl.push_back(2u);
    mdl.push_back(2u);
    append_le<gsr::i16>(mdl, 0);
    append_le<gsr::i16>(mdl, 20);

    // Sequence descriptor (176 bytes): fps=10, numframes=2, animindex=anim_ofs, seqgroup=0
    const gsr::i32 seq_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 176, 0);
    std::memcpy(mdl.data() + seq_ofs, "idle", 4);
    write_le<gsr::f32>(mdl, static_cast<std::size_t>(seq_ofs) + 32, 10.0f);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 36, 1); // looping
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 56, 2); // numframes at offset 56
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 124, anim_ofs); // animindex at offset 124
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(seq_ofs) + 156, 0); // seqgroup at offset 156

    // Geometry: 3 verts, 3 norms, 1 tri strip
    const gsr::i32 vert_ofs = static_cast<gsr::i32>(mdl.size());
    const gsr::f32 vs[3][3] = {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}};
    for (const auto& v : vs) {
        append_le<gsr::f32>(mdl, v[0]); append_le<gsr::f32>(mdl, v[1]); append_le<gsr::f32>(mdl, v[2]);
    }
    const gsr::i32 norm_ofs = static_cast<gsr::i32>(mdl.size());
    for (int i = 0; i < 3; ++i) {
        append_le<gsr::f32>(mdl, 0.0f); append_le<gsr::f32>(mdl, 0.0f); append_le<gsr::f32>(mdl, 1.0f);
    }
    const gsr::i32 vinfo_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.insert(mdl.end(), {0, 0, 0});

    const gsr::i32 tri_ofs = static_cast<gsr::i32>(mdl.size());
    append_le<gsr::i16>(mdl, 3);
    for (gsr::u16 i = 0; i < 3; ++i) {
        append_le<gsr::u16>(mdl, i); append_le<gsr::u16>(mdl, i);
        append_le<gsr::i16>(mdl, 0); append_le<gsr::i16>(mdl, 0);
    }
    append_le<gsr::i16>(mdl, 0);

    const gsr::i32 mesh_ofs = static_cast<gsr::i32>(mdl.size());
    append_le<gsr::i32>(mdl, 1); append_le<gsr::i32>(mdl, tri_ofs);
    append_le<gsr::i32>(mdl, 0); append_le<gsr::i32>(mdl, 3); append_le<gsr::i32>(mdl, 0);

    const gsr::i32 model_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 112, 0);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 72, 1);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 76, mesh_ofs);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 80, 3);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 84, vinfo_ofs);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 88, vert_ofs);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 92, 3);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 96, vinfo_ofs);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(model_ofs) + 100, norm_ofs);

    const gsr::i32 bp_ofs = static_cast<gsr::i32>(mdl.size());
    mdl.resize(mdl.size() + 76, 0);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bp_ofs) + 64, 1);
    write_le<gsr::i32>(mdl, static_cast<std::size_t>(bp_ofs) + 72, model_ofs);

    write_le<gsr::i32>(mdl, 140, 1); write_le<gsr::i32>(mdl, 144, bone_ofs);
    write_le<gsr::i32>(mdl, 164, 1); write_le<gsr::i32>(mdl, 168, seq_ofs);
    write_le<gsr::i32>(mdl, 204, 1); write_le<gsr::i32>(mdl, 208, bp_ofs);
    return mdl;
}
