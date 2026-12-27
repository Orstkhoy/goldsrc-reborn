#include "test_harness.hpp"

#include "gsr/formats/bsp30.hpp"
#include "gsr/world/world_simulation.hpp"

#include <algorithm>
#include <cmath>

using namespace gsr;

namespace {

// Two walls that face +X, 100 units apart, each 128 wide and 128 high. The second one belongs to brush *1.
formats::BspWorldMesh two_walls(const char* second_wall) {
    formats::BspWorldMesh mesh;
    mesh.textures.push_back({"wall", 16, 16, false, std::vector<u8>(16u * 16u * 4u, 200)});
    for (const f32 x : {0.0f, 100.0f}) {
        const u32 base = static_cast<u32>(mesh.vertices.size());
        for (const auto& [y, z] : {std::pair{-64.0f, 0.0f}, {64.0f, 0.0f}, {64.0f, 128.0f}, {-64.0f, 128.0f}}) {
            // The light runs from 0 at the bottom to 1 at the top
            mesh.vertices.push_back({{x, z, -y}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}, {(y + 64.0f) / 128.0f, z / 128.0f}, 0.0f});
        }
        formats::BspDrawBatch batch{};
        batch.first_index = static_cast<u32>(mesh.indices.size());
        batch.index_count = 6;
        mesh.indices.insert(mesh.indices.end(), {base, base + 1u, base + 2u, base, base + 2u, base + 3u});
        mesh.batches.push_back(batch);
    }
    formats::BspSubmodelSpan span{};
    span.model_index = 1;
    span.first_vertex = 4;
    span.vertex_count = 4;
    mesh.submodels.push_back(span);
    mesh.entities.push_back({second_wall, {{"classname", second_wall}, {"model", "*1"}}});
    return mesh;
}

void add_decal(formats::BspWorldMesh& mesh, const char* origin, const char* name = "") {
    mesh.entities.push_back({"infodecal", {{"classname", "infodecal"}, {"texture", "{SIGN"}, {"origin", origin}, {"targetname", name}}});
}

struct Shape {
    f32 area = 0.0f;
    f32 min_y = 1e9f, max_y = -1e9f, min_z = 1e9f, max_z = -1e9f, x = 0.0f;
    f32 u_at_min_y = 0.0f, v_at_max_z = 0.0f, light_at_max_z = 0.0f;
};

Shape shape_of(const formats::BspWorldMesh& mesh, u32 batch_index) {
    Shape s;
    const auto& b = mesh.batches[batch_index];
    for (u32 i = 0; i < b.index_count; i += 3u) {
        const auto& p = mesh.vertices[mesh.indices[b.first_index + i]];
        const auto& q = mesh.vertices[mesh.indices[b.first_index + i + 1u]];
        const auto& r = mesh.vertices[mesh.indices[b.first_index + i + 2u]];
        s.area += 0.5f * std::abs((q.pos[1] - p.pos[1]) * (r.pos[2] - p.pos[2]) - (q.pos[2] - p.pos[2]) * (r.pos[1] - p.pos[1]));
        for (const auto* v : {&p, &q, &r}) {
            const f32 y = -v->pos[2];
            const f32 z = v->pos[1];
            s.x = v->pos[0];
            if (y < s.min_y) { s.min_y = y; s.u_at_min_y = v->uv[0]; }
            if (z > s.max_z) { s.max_z = z; s.v_at_max_z = v->uv[1]; s.light_at_max_z = v->lm_uv[1]; }
            s.max_y = std::max(s.max_y, y);
            s.min_z = std::min(s.min_z, z);
        }
    }
    return s;
}

} // namespace

void run_map_decal_tests() {
    const std::vector<formats::DecodedTexture> pictures = {{"{sign", 32, 16, false, std::vector<u8>(32u * 16u * 4u, 255)}};

    auto mesh = two_walls("func_wall");
    add_decal(mesh, "1 0 64");
    add_decal(mesh, "1 60 64");
    add_decal(mesh, "50 0 64");
    add_decal(mesh, "101 0 64", "Later");
    add_decal(mesh, "-2 0 100");
    const auto placed = formats::place_bsp30_decals(mesh, pictures);
    expect(placed.size() == 4u && mesh.batches.size() == 6u, "decals: a decal in the air is left out");
    if (placed.size() != 4u) return;

    const Shape sign = shape_of(mesh, placed[0].batch_index);
    expect(std::abs(sign.area - 512.0f) < 1.0f && std::abs(sign.min_y + 16.0f) < 0.01f && std::abs(sign.max_z - 72.0f) < 0.01f,
           "decals: one unit for each pixel, around the origin");
    expect(sign.x > 0.05f && sign.x < 0.5f, "decals: a decal lies just in front of its wall");
    // Whoever looks at a wall that faces +X looks along -X and has +Y on the right hand
    expect(sign.u_at_min_y < 0.01f && sign.v_at_max_z < 0.01f, "decals: a sign can be read, it is neither mirrored nor upside down");
    expect(std::abs(sign.light_at_max_z - 72.0f / 128.0f) < 0.001f, "decals: it has the light of its wall");
    const auto& batch = mesh.batches[placed[0].batch_index];
    expect(batch.blend_mode == 1u && batch.is_decal && mesh.textures[batch.texture_index].name == "{sign" && mesh.textures.size() == 2u,
           "decals: the picture is uploaded once and drawn see-through");

    const Shape cut = shape_of(mesh, placed[1].batch_index);
    expect(std::abs(cut.max_y - 64.0f) < 0.01f && std::abs(cut.area - 320.0f) < 1.0f, "decals: a decal ends where its wall ends");
    expect(placed[2].targetname == "later" && placed[0].targetname.empty(), "decals: a decal with a name waits for it");
    expect(shape_of(mesh, placed[3].batch_index).area > 511.0f, "decals: an origin inside the wall counts as well");

    auto moving = two_walls("func_door");
    add_decal(moving, "101 0 64");
    expect(formats::place_bsp30_decals(moving, pictures).empty(), "decals: a brush that moves away takes no decal");

    world::WorldSimulation sim;
    formats::BspWorldMesh map;
    add_decal(map, "0 0 0", "Blood");
    add_decal(map, "0 0 0");
    sim.load_from_world(map);
    sim.fire_target("blood");
    sim.fire_target("blood");
    const auto events = sim.take_story_events();
    expect(events.size() == 1u && events[0].kind == world::StoryEventKind::Decal && events[0].title == "blood",
           "decals: a named decal appears once, when it is triggered");
}
