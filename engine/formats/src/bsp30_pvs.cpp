#include "gsr/formats/bsp30.hpp"
#include "bsp30_internal.hpp"
#include <algorithm>
#include <cmath>
namespace gsr::formats {
using namespace bsp_detail;
i32 BspPvsData::find_leaf_yup(Vec3 pos_yup) const noexcept {
    if (nodes.empty() || leaves.empty()) {
        return 0;
    }
    if (!std::isfinite(pos_yup.x) || !std::isfinite(pos_yup.y) || !std::isfinite(pos_yup.z)) {
        return 0;
    }
    const Vec3 p = yup_to_goldsrc(pos_yup);
    i32 node_num = head_node;
    int guard = 0;
    while (node_num >= 0 && ++guard < 4096) {
        if (static_cast<std::size_t>(node_num) >= nodes.size()) {
            return 0;
        }
        const auto& n = nodes[static_cast<std::size_t>(node_num)];
        if (n.plane_num < 0 || static_cast<std::size_t>(n.plane_num) >= planes.size()) {
            return 0;
        }
        const auto& pl = planes[static_cast<std::size_t>(n.plane_num)];
        const f32 d = math::dot(pl.normal, p) - pl.dist;
        if (!std::isfinite(d)) {
            return 0;
        }
        node_num = (d >= 0.0f) ? n.children[0] : n.children[1];
    }
    if (node_num >= 0) {
        return 0;
    }
    const i32 leaf_idx = -(node_num + 1);
    if (leaf_idx < 0 || static_cast<std::size_t>(leaf_idx) >= leaves.size()) {
        return 0;
    }
    return leaf_idx;
}

std::vector<u8> BspPvsData::decompress_pvs(i32 leaf_index) const {
    constexpr std::size_t kMaxVisLeafs = 65536u;
    const std::size_t max_leaves = (leaves.size() > 1)
                                       ? std::min<std::size_t>(leaves.size() - 1u, kMaxVisLeafs)
                                       : 0u;
    const std::size_t num_vis_leaves = (visleaf_count > 0)
                                           ? std::min<std::size_t>(static_cast<std::size_t>(visleaf_count), max_leaves)
                                           : max_leaves;
    const std::size_t row_bytes = (num_vis_leaves + 7u) / 8u;
    if (row_bytes == 0) return {};

    if (leaf_index <= 0 || static_cast<std::size_t>(leaf_index) >= leaves.size()) {
        return std::vector<u8>(row_bytes, 0xFFu);
    }
    const i32 vis_ofs = leaves[static_cast<std::size_t>(leaf_index)].vis_ofs;
    if (vis_ofs < 0 || static_cast<std::size_t>(vis_ofs) >= visibility.size()) {
        return std::vector<u8>(row_bytes, 0xFFu);
    }

    std::vector<u8> out(row_bytes, 0u);
    std::size_t in_pos = static_cast<std::size_t>(vis_ofs);
    std::size_t out_pos = 0;

    while (out_pos < row_bytes && in_pos < visibility.size()) {
        const u8 b = visibility[in_pos++];
        if (b != 0u) {
            out[out_pos++] = b;
        } else {
            if (in_pos >= visibility.size()) break;
            u8 count = visibility[in_pos++];
            while (count > 0 && out_pos < row_bytes) {
                out[out_pos++] = 0u;
                --count;
            }
        }
    }
    return out;
}

bool BspPvsData::build_visible_geometry(
    i32 leaf_index,
    std::vector<u32>& out_indices,
    std::vector<BspDrawBatch>& out_batches,
    f32 anim_time_seconds
) const {
    if (!valid() || leaf_index <= 0 || static_cast<std::size_t>(leaf_index) >= leaves.size()) {
        return false;
    }
    if (leaves[static_cast<std::size_t>(leaf_index)].vis_ofs < 0) {
        return false;
    }

    const std::vector<u8> pvs_bits = decompress_pvs(leaf_index);
    std::vector<u8> face_visible(face_spans.size(), 0u);

    // Mark faces from all visible leaves (always include current leaf itself)
    for (std::size_t li = 1; li < leaves.size(); ++li) {
        const std::size_t bit_idx = li - 1u;
        const bool visible = (static_cast<i32>(li) == leaf_index) ||
                             ((bit_idx >> 3) < pvs_bits.size() &&
                              (pvs_bits[bit_idx >> 3] & (1u << (bit_idx & 7u))) != 0u);
        if (!visible) continue;

        const auto& leaf = leaves[li];
        const std::size_t end_ms = std::min<std::size_t>(
            marksurfaces.size(),
            static_cast<std::size_t>(leaf.first_marksurface) + static_cast<std::size_t>(leaf.num_marksurfaces)
        );
        for (std::size_t mi = leaf.first_marksurface; mi < end_ms; ++mi) {
            const u16 fi = marksurfaces[mi];
            if (fi < face_visible.size()) {
                face_visible[fi] = 1u;
            }
        }
    }

    // Always include brush submodel faces (doors/crates)
    for (std::size_t fi = 0; fi < face_spans.size(); ++fi) {
        if (face_spans[fi].always_visible && face_spans[fi].index_count > 0) {
            face_visible[fi] = 1u;
        }
    }

    struct PvsTransBucket {
        u32 texture_index = 0;
        u8 blend_mode = 1;
        f32 alpha = 1.0f;
        Vec3 center_yup{};
        u8 render_mode = 0u;
        u8 render_fx = 0u;
        Vec3 render_color{1.0f, 1.0f, 1.0f};
        std::vector<u32> indices;
    };
    std::vector<std::vector<u32>> opaque_buckets(texture_count);
    std::vector<std::vector<u32>> cutout_buckets(texture_count);
    std::vector<bool> bucket_sky(texture_count, false);
    std::vector<PvsTransBucket> trans_buckets;

    for (std::size_t fi = 0; fi < face_spans.size(); ++fi) {
        if (!face_visible[fi]) continue;
        const auto& span = face_spans[fi];
        if (span.index_count == 0 || span.texture_index >= texture_count) continue;
        u32 resolved_tex = span.texture_index;
        u8 frame_toggle = 0u;
        if (span.submodel_index > 0u) {
            const auto fit = submodel_tex_frames.find(span.submodel_index);
            frame_toggle = (fit != submodel_tex_frames.end()) ? fit->second : 0u;
        }
        if (!texture_anims.empty() && resolved_tex < texture_anims.size() && !texture_anims[resolved_tex].is_random_tiled) {
            const u32 anim_tex = resolve_bsp30_animated_texture(texture_anims, resolved_tex, anim_time_seconds, frame_toggle, 0u);
            if (anim_tex < texture_count) {
                resolved_tex = anim_tex;
            }
        } else if (span.submodel_index > 0u) {
            if ((frame_toggle & 1u) != 0u) {
                if (resolved_tex < alt_texture_indices.size() &&
                    alt_texture_indices[resolved_tex] >= 0 &&
                    static_cast<u32>(alt_texture_indices[resolved_tex]) < texture_count) {
                    resolved_tex = static_cast<u32>(alt_texture_indices[resolved_tex]);
                }
            } else if (resolved_tex < frame0_texture_indices.size() &&
                       frame0_texture_indices[resolved_tex] >= 0 &&
                       static_cast<u32>(frame0_texture_indices[resolved_tex]) < texture_count) {
                resolved_tex = static_cast<u32>(frame0_texture_indices[resolved_tex]);
            }
        }
        const std::size_t first_idx = static_cast<std::size_t>(span.first_index);
        const std::size_t idx_count = static_cast<std::size_t>(span.index_count);
        if (first_idx > face_indices.size() || idx_count > face_indices.size() - first_idx) {
            continue;
        }
        if (span.blend_mode != 0u) {
            PvsTransBucket* found = nullptr;
            for (auto& tb : trans_buckets) {
                if (tb.texture_index == resolved_tex &&
                    tb.blend_mode == span.blend_mode &&
                    tb.render_mode == span.render_mode &&
                    tb.render_fx == span.render_fx &&
                    std::abs(tb.alpha - span.alpha) < 1e-3f &&
                    std::abs(tb.render_color.x - span.render_color.x) < 1e-3f &&
                    std::abs(tb.render_color.y - span.render_color.y) < 1e-3f &&
                    std::abs(tb.render_color.z - span.render_color.z) < 1e-3f &&
                    std::abs(tb.center_yup.x - span.center_yup.x) < 1e-2f &&
                    std::abs(tb.center_yup.y - span.center_yup.y) < 1e-2f &&
                    std::abs(tb.center_yup.z - span.center_yup.z) < 1e-2f) {
                    found = &tb;
                    break;
                }
            }
            if (!found) {
                trans_buckets.push_back(PvsTransBucket{
                    resolved_tex,
                    span.blend_mode,
                    span.alpha,
                    span.center_yup,
                    span.render_mode,
                    span.render_fx,
                    span.render_color,
                    {}
                });
                found = &trans_buckets.back();
            }
            found->indices.insert(
                found->indices.end(),
                face_indices.begin() + static_cast<std::ptrdiff_t>(first_idx),
                face_indices.begin() + static_cast<std::ptrdiff_t>(first_idx + idx_count)
            );
            continue;
        }
        auto& dst = span.alpha_masked
            ? cutout_buckets[resolved_tex]
            : opaque_buckets[resolved_tex];
        dst.insert(
            dst.end(),
            face_indices.begin() + static_cast<std::ptrdiff_t>(first_idx),
            face_indices.begin() + static_cast<std::ptrdiff_t>(first_idx + idx_count)
        );
        if (span.is_sky) bucket_sky[resolved_tex] = true;
    }

    out_indices.clear();
    out_batches.clear();
    for (u32 ti = 0; ti < texture_count; ++ti) {
        if (!opaque_buckets[ti].empty()) {
            BspDrawBatch batch{};
            batch.texture_index = ti;
            batch.first_index = static_cast<u32>(out_indices.size());
            batch.index_count = static_cast<u32>(opaque_buckets[ti].size());
            batch.alpha_masked = false;
            batch.is_sky = bucket_sky[ti];
            batch.blend_mode = 0u;
            batch.alpha = 1.0f;
            out_indices.insert(out_indices.end(), opaque_buckets[ti].begin(), opaque_buckets[ti].end());
            out_batches.push_back(batch);
        }
        if (!cutout_buckets[ti].empty()) {
            BspDrawBatch batch{};
            batch.texture_index = ti;
            batch.first_index = static_cast<u32>(out_indices.size());
            batch.index_count = static_cast<u32>(cutout_buckets[ti].size());
            batch.alpha_masked = true;
            batch.is_sky = bucket_sky[ti];
            batch.blend_mode = 0u;
            batch.alpha = 1.0f;
            out_indices.insert(out_indices.end(), cutout_buckets[ti].begin(), cutout_buckets[ti].end());
            out_batches.push_back(batch);
        }
    }
    for (const auto& tb : trans_buckets) {
        if (tb.indices.empty()) continue;
        BspDrawBatch batch{};
        batch.texture_index = tb.texture_index;
        batch.first_index = static_cast<u32>(out_indices.size());
        batch.index_count = static_cast<u32>(tb.indices.size());
        batch.alpha_masked = false;
        batch.is_sky = false;
        batch.blend_mode = tb.blend_mode;
        batch.alpha = tb.alpha;
        batch.center_yup = tb.center_yup;
        batch.render_mode = tb.render_mode;
        batch.render_fx = tb.render_fx;
        batch.render_color = tb.render_color;
        out_indices.insert(out_indices.end(), tb.indices.begin(), tb.indices.end());
        out_batches.push_back(batch);
    }

    return !out_batches.empty();
}

} // namespace gsr::formats
