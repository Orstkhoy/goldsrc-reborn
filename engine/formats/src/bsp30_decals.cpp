// Places the decals of a map (infodecal): signs, blood and scorch marks, cut out of the wall faces around them.

#include "gsr/formats/bsp30.hpp"

#include "bsp30_internal.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gsr::formats {
namespace {

// A decal sticks to every face whose plane is nearer than this to its origin.
constexpr f32 kReach = 4.0f;
// It floats this far in front of the wall, so that the two do not flicker.
constexpr f32 kLift = 0.12f;

struct DecalCorner {
    Vec3 pos;      // GoldSrc axes
    f32 across;    // From the middle of the decal to the right, in units
    f32 up;        // From the middle of the decal upwards
    f32 light[2];
};

Vec3 to_goldsrc(const f32 (&p)[3]) noexcept { return {p[0], -p[2], p[1]}; }

// Keeps the part of the polygon where side * value <= limit.
void cut(std::vector<DecalCorner>& poly, f32 DecalCorner::* value, f32 side, f32 limit) {
    std::vector<DecalCorner> kept;
    kept.reserve(poly.size() + 1u);
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const DecalCorner& a = poly[i];
        const DecalCorner& b = poly[(i + 1u) % poly.size()];
        const f32 da = limit - side * (a.*value);
        const f32 db = limit - side * (b.*value);
        if (da >= 0.0f) kept.push_back(a);
        if ((da >= 0.0f) != (db >= 0.0f)) {
            const f32 t = da / (da - db);
            const auto mix = [t](f32 x, f32 y) { return x + (y - x) * t; };
            kept.push_back({{mix(a.pos.x, b.pos.x), mix(a.pos.y, b.pos.y), mix(a.pos.z, b.pos.z)},
                            mix(a.across, b.across), mix(a.up, b.up),
                            {mix(a.light[0], b.light[0]), mix(a.light[1], b.light[1])}});
        }
    }
    poly = std::move(kept);
}

// The faces that can carry a decal: those of the world and of brushes that never move or break.
std::vector<u32> decal_triangles(const BspWorldMesh& mesh) {
    std::unordered_set<std::string> still_models;
    for (const auto& ent : mesh.entities) {
        if (ent.classname != "func_wall" && ent.classname != "func_illusionary") continue;
        if (const auto it = ent.kv.find("model"); it != ent.kv.end()) still_models.insert(it->second);
    }
    std::vector<bool> carries(mesh.vertices.size(), true);
    for (const auto& span : mesh.submodels) {
        if (!span.start_invisible && still_models.contains("*" + std::to_string(span.model_index))) continue;
        const std::size_t end = std::min<std::size_t>(carries.size(), static_cast<std::size_t>(span.first_vertex) + span.vertex_count);
        for (std::size_t v = span.first_vertex; v < end; ++v) carries[v] = false;
    }
    std::vector<u32> out;
    for (const auto& batch : mesh.batches) {
        if (batch.is_sky) continue;
        for (u32 i = 0; i + 2u < batch.index_count; i += 3u) {
            const std::size_t at = static_cast<std::size_t>(batch.first_index) + i;
            if (at + 2u >= mesh.indices.size() || mesh.indices[at] >= carries.size() || !carries[mesh.indices[at]]) continue;
            const f32 kind = mesh.vertices[mesh.indices[at]].flags;
            if (kind > 2.5f && kind < 10.5f) continue; // Sky, water and models
            out.push_back(static_cast<u32>(at));
        }
    }
    return out;
}

} // namespace

std::vector<BspMapDecal> place_bsp30_decals(BspWorldMesh& mesh, std::span<const DecodedTexture> pictures) {
    std::vector<BspMapDecal> placed;
    std::unordered_map<std::string, const DecodedTexture*> by_name;
    for (const auto& p : pictures) by_name.emplace(to_lower_ascii(p.name), &p);
    std::unordered_map<std::string, u32> uploaded;
    std::vector<u32> triangles;

    for (const auto& ent : mesh.entities) {
        if (ent.classname != "infodecal") continue;
        const auto name = ent.kv.find("texture");
        const auto origin = ent.kv.find("origin");
        Vec3 at{};
        if (name == ent.kv.end() || origin == ent.kv.end() ||
            !bsp_detail::parse_vec3_string(origin->second, at)) {
            continue;
        }
        const std::string key = to_lower_ascii(name->second);
        const auto picture = by_name.find(key);
        if (picture == by_name.end()) continue;
        if (triangles.empty()) triangles = decal_triangles(mesh);
        const f32 half_width = static_cast<f32>(picture->second->width) * 0.5f;
        const f32 half_height = static_cast<f32>(picture->second->height) * 0.5f;

        const u32 first_index = static_cast<u32>(mesh.indices.size());
        const auto put_on = [&](bool from_behind) {
            for (const u32 tri : triangles) {
                const BspRenderVertex corners[3] = {
                    mesh.vertices[mesh.indices[tri]], mesh.vertices[mesh.indices[tri + 1u]], mesh.vertices[mesh.indices[tri + 2u]]};
                const Vec3 n = to_goldsrc(corners[0].normal);
                const f32 away = math::dot(n, math::sub(at, to_goldsrc(corners[0].pos)));
                if (std::abs(away) >= kReach || (away < -0.5f) != from_behind) continue;
                // Upright on walls. On floors and ceilings its top points along +Y.
                const Vec3 top = std::abs(n.z) > 0.7f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.0f, 0.0f, 1.0f};
                const Vec3 right = math::normalize(math::cross(top, n));
                const Vec3 up = math::cross(n, right);
                std::vector<DecalCorner> poly;
                for (const auto& c : corners) {
                    const Vec3 pos = to_goldsrc(c.pos);
                    const Vec3 rel = math::sub(pos, at);
                    poly.push_back({pos, math::dot(rel, right), math::dot(rel, up), {c.lm_uv[0], c.lm_uv[1]}});
                }
                cut(poly, &DecalCorner::across, 1.0f, half_width);
                cut(poly, &DecalCorner::across, -1.0f, half_width);
                cut(poly, &DecalCorner::up, 1.0f, half_height);
                cut(poly, &DecalCorner::up, -1.0f, half_height);
                if (poly.size() < 3u) continue;

                const u32 base = static_cast<u32>(mesh.vertices.size());
                for (const auto& c : poly) {
                    const Vec3 p{c.pos.x + n.x * kLift, c.pos.y + n.y * kLift, c.pos.z + n.z * kLift};
                    BspRenderVertex v = corners[0];
                    v.pos[0] = p.x; v.pos[1] = p.z; v.pos[2] = -p.y;
                    v.uv[0] = 0.5f + 0.5f * c.across / half_width;
                    v.uv[1] = 0.5f - 0.5f * c.up / half_height;
                    v.lm_uv[0] = c.light[0]; v.lm_uv[1] = c.light[1];
                    if (v.flags > 1.5f && v.flags < 2.5f) v.flags = 0.0f; // A wall with holes gives its light, not its holes
                    mesh.vertices.push_back(v);
                }
                for (u32 k = 1; k + 1u < poly.size(); ++k) {
                    mesh.indices.insert(mesh.indices.end(), {base, base + k, base + k + 1u});
                }
            }
        };
        put_on(false);
        if (mesh.indices.size() == first_index) put_on(true); // Its origin lies inside the wall
        const u32 count = static_cast<u32>(mesh.indices.size()) - first_index;
        if (count == 0u) continue;

        auto tex = uploaded.find(key);
        if (tex == uploaded.end()) {
            tex = uploaded.emplace(key, static_cast<u32>(mesh.textures.size())).first;
            mesh.textures.push_back(*picture->second);
        }
        BspMapDecal decal{};
        decal.batch_index = static_cast<u32>(mesh.batches.size());
        if (const auto it = ent.kv.find("targetname"); it != ent.kv.end()) decal.targetname = to_lower_ascii(it->second);
        BspDrawBatch batch{};
        batch.texture_index = tex->second;
        batch.first_index = first_index;
        batch.index_count = count;
        batch.blend_mode = 1u;
        batch.is_decal = true;
        batch.center_yup = {at.x, at.z, -at.y};
        mesh.batches.push_back(batch);
        placed.push_back(std::move(decal));
    }
    return placed;
}

} // namespace gsr::formats
