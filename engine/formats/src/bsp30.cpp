#include "gsr/formats/bsp30.hpp"
#include "bsp30_internal.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace gsr::formats {

using namespace bsp_detail;

Result<BspWorldMesh> build_bsp30_world(
    std::span<const u8> bsp_bytes,
    const std::unordered_map<std::string, DecodedTexture>& external_textures
) {
    auto header_res = parse_bsp30_header(bsp_bytes);
    if (!header_res) {
        return header_res.error();
    }
    const BspHeader& header = header_res.value();

    auto lump_span = [&](BspLumpType type) -> std::span<const u8> {
        const auto& l = header.lumps[static_cast<std::size_t>(type)];
        return bsp_bytes.subspan(static_cast<std::size_t>(l.offset), static_cast<std::size_t>(l.length));
    };

    // 1. Parse Entities (spawn point, WAD hints, submodel origins)
    const auto ent_bytes = lump_span(BspLumpType::Entities);
    const std::string_view ent_text(reinterpret_cast<const char*>(ent_bytes.data()), ent_bytes.size());
    const auto entities = parse_entity_lump(ent_text);

    BspWorldMesh world{};
    bool found_spawn = false;
    struct SubmodelRenderInfo {
        u8 blend_mode = 0; // 0 = opaque, 1 = alpha, 2 = additive
        f32 alpha = 1.0f;
        bool alpha_cutout = false; // rendermode 4 (Solid)
        bool start_invisible = false; // Named brush starting at renderamt == 0 (revealed later by env_render)
        u8 render_mode = 0u;
        u8 render_fx = 0u;
        Vec3 render_color{1.0f, 1.0f, 1.0f};
    };
    std::unordered_map<u32, Vec3> submodel_origins;
    std::unordered_map<u32, bool> submodel_hidden;
    std::unordered_map<u32, SubmodelRenderInfo> submodel_render;

    for (const auto& ent : entities) {
        const auto cls_it = ent.kv.find("classname");
        if (cls_it == ent.kv.end()) continue;
        const std::string cls = to_lower_ascii(cls_it->second);
        world.entities.push_back(BspEntityData{cls, ent.kv});

        if (cls == "worldspawn") {
            if (const auto sky_it = ent.kv.find("skyname"); sky_it != ent.kv.end()) {
                world.skyname = sky_it->second;
            }
            if (const auto wad_it = ent.kv.find("wad"); wad_it != ent.kv.end()) {
                std::string cur;
                for (char c : wad_it->second) {
                    if (c == ';') {
                        if (!cur.empty()) {
                            world.referenced_wads.push_back(cur);
                            cur.clear();
                        }
                    } else {
                        cur.push_back(c);
                    }
                }
                if (!cur.empty()) {
                    world.referenced_wads.push_back(cur);
                }
            }
        }

        if (!found_spawn && (cls == "info_player_start" ||
                             cls == "info_player_deathmatch" ||
                             cls == "info_player_counterterrorist" ||
                             cls == "info_player_terrorist")) {
            if (const auto org_it = ent.kv.find("origin"); org_it != ent.kv.end()) {
                Vec3 g_org{};
                if (parse_vec3_string(org_it->second, g_org)) {
                    // GoldSrc info_player_* origin is already hull center (36u above floor); eye is +28u
                    world.spawn_position = goldsrc_to_yup({g_org.x, g_org.y, g_org.z + 28.0f});
                    found_spawn = true;
                    if (const auto ang_it = ent.kv.find("angle"); ang_it != ent.kv.end()) {
                        f32 deg = 0.0f;
                        if (parse_c_f32(ang_it->second, deg)) {
                            world.spawn_yaw_radians = (90.0f - deg) * math::kPi / 180.0f;
                        }
                    } else if (const auto angs_it = ent.kv.find("angles"); angs_it != ent.kv.end()) {
                        Vec3 pyr{};
                        if (parse_vec3_string(angs_it->second, pyr)) {
                            world.spawn_yaw_radians = (90.0f - pyr.y) * math::kPi / 180.0f;
                        }
                    }
                }
            }
        }

        if (const auto mod_it = ent.kv.find("model"); mod_it != ent.kv.end() && !mod_it->second.empty()) {
            if (mod_it->second[0] == '*') {
                u32 mod_idx = 0;
                if (parse_strict_u32(std::string_view(mod_it->second).substr(1), mod_idx)) {
                    if (cls.rfind("trigger_", 0) == 0 ||
                        cls == "func_clip" ||
                        cls == "func_monsterclip" ||
                        cls == "env_bubbles" ||
                        cls == "func_ladder" ||
                        cls == "func_buyzone" ||
                        cls == "func_bomb_target" ||
                        cls == "func_hostage_rescue" ||
                        cls == "func_escapezone" ||
                        cls == "func_vip_safetyzone" ||
                        cls == "func_traincontrols" ||
                        cls == "func_tankcontrols" ||
                        cls == "func_friction") {
                        submodel_hidden[mod_idx] = true;
                    }
                    if (const auto org_it = ent.kv.find("origin"); org_it != ent.kv.end()) {
                        Vec3 g_org{};
                        if (parse_vec3_string(org_it->second, g_org)) {
                            submodel_origins[mod_idx] = g_org;
                        }
                    }
                    if (cls == "func_wall" || cls == "func_illusionary" ||
                        cls == "func_door" || cls == "func_breakable" ||
                        ent.kv.find("rendermode") != ent.kv.end() ||
                        ent.kv.find("renderfx") != ent.kv.end() ||
                        ent.kv.find("rendercolor") != ent.kv.end()) {
                        i32 rm = 0;
                        if (const auto rm_it = ent.kv.find("rendermode"); rm_it != ent.kv.end()) {
                            if (!parse_c_i32(rm_it->second, rm)) rm = 0;
                        }
                        i32 rfx = 0;
                        if (const auto fx_it = ent.kv.find("renderfx"); fx_it != ent.kv.end()) {
                            if (!parse_c_i32(fx_it->second, rfx)) rfx = 0;
                        }
                        f32 ramt = 255.0f;
                        bool has_ramt = false;
                        if (const auto ra_it = ent.kv.find("renderamt"); ra_it != ent.kv.end()) {
                            f32 parsed = 0.0f;
                            if (parse_c_f32(ra_it->second, parsed)) {
                                ramt = parsed;
                                has_ramt = true;
                            }
                        }
                        const auto tn_it = ent.kv.find("targetname");
                        const bool has_tn = (tn_it != ent.kv.end() && !tn_it->second.empty());
                        SubmodelRenderInfo sri{};
                        sri.render_mode = static_cast<u8>(std::clamp(rm, 0, 5));
                        sri.render_fx = static_cast<u8>(std::clamp(rfx, 0, 19));
                        if (const auto col_it = ent.kv.find("rendercolor"); col_it != ent.kv.end()) {
                            Vec3 rgb{};
                            if (parse_vec3_string(col_it->second, rgb)) {
                                if (rm == 1 || rgb.x > 0.0f || rgb.y > 0.0f || rgb.z > 0.0f) {
                                    sri.render_color = {
                                        std::clamp(rgb.x / 255.0f, 0.0f, 1.0f),
                                        std::clamp(rgb.y / 255.0f, 0.0f, 1.0f),
                                        std::clamp(rgb.z / 255.0f, 0.0f, 1.0f)
                                    };
                                }
                            }
                        }
                        if (rm == 1 || rm == 2) {
                            sri.blend_mode = 1u;
                            sri.alpha = std::clamp((has_ramt ? ramt : 128.0f) / 255.0f, 0.0f, 1.0f);
                            if (has_tn && has_ramt && ramt <= 0.0f) {
                                sri.start_invisible = true;
                                sri.alpha = 1.0f;
                            }
                        } else if (rm == 3 || rm == 5) {
                            sri.blend_mode = 2u;
                            sri.alpha = std::clamp((has_ramt ? ramt : 255.0f) / 255.0f, 0.0f, 1.0f);
                            if (has_tn && has_ramt && ramt <= 0.0f) {
                                sri.start_invisible = true;
                                sri.alpha = 1.0f;
                            }
                        } else if (rm == 4) {
                            sri.blend_mode = 0u;
                            sri.alpha = (has_ramt && ramt <= 0.0f) ? 0.0f : 1.0f;
                            sri.alpha_cutout = true;
                            if (has_tn && has_ramt && ramt <= 0.0f) {
                                sri.start_invisible = true;
                                sri.alpha = 1.0f;
                            }
                        } else if (sri.render_fx != 0u && sri.render_fx != 14u) {
                            sri.blend_mode = 1u;
                            sri.alpha = std::clamp((has_ramt ? ramt : 255.0f) / 255.0f, 0.0f, 1.0f);
                        }
                        if (sri.blend_mode != 0u || sri.alpha_cutout || sri.start_invisible ||
                            sri.render_mode != 0u || sri.render_fx != 0u) {
                            submodel_render[mod_idx] = sri;
                        }
                    }
                }
            } else {
                const std::string lower_mod = to_lower_ascii(mod_it->second);
                // Characters, lone models and hostages are drawn by whoever moves them. As a prop, each would stand there twice
                const bool draws_itself = cls.starts_with("monster_") || cls.starts_with("xen_") || cls == "cycler" || cls == "hostage_entity";
                if (!draws_itself && lower_mod.size() > 4 && lower_mod.substr(lower_mod.size() - 4) == ".mdl") {
                    if (const auto org_it = ent.kv.find("origin"); org_it != ent.kv.end()) {
                        Vec3 g_org{};
                        if (parse_vec3_string(org_it->second, g_org)) {
                            BspStudioProp prop{};
                            prop.model_path = mod_it->second;
                            prop.origin_yup = goldsrc_to_yup(g_org);
                            if (const auto ang_it = ent.kv.find("angle"); ang_it != ent.kv.end()) {
                                f32 deg = 0.0f;
                                if (parse_c_f32(ang_it->second, deg)) {
                                    prop.yaw_radians = deg * math::kPi / 180.0f;
                                }
                            } else if (const auto angs_it = ent.kv.find("angles"); angs_it != ent.kv.end()) {
                                Vec3 pyr{};
                                if (parse_vec3_string(angs_it->second, pyr)) {
                                    prop.yaw_radians = pyr.y * math::kPi / 180.0f;
                                }
                            }
                            world.studio_props.push_back(std::move(prop));
                        }
                    }
                } else if (lower_mod.size() > 4 && lower_mod.substr(lower_mod.size() - 4) == ".spr") {
                    if (const auto org_it = ent.kv.find("origin"); org_it != ent.kv.end()) {
                        Vec3 g_org{};
                        if (parse_vec3_string(org_it->second, g_org)) {
                            i32 rendermode = (cls == "env_glow") ? 3 : 0;
                            if (const auto rm_it = ent.kv.find("rendermode"); rm_it != ent.kv.end()) {
                                i32 parsed_rm = rendermode;
                                if (parse_c_i32(rm_it->second, parsed_rm)) {
                                    rendermode = parsed_rm;
                                }
                            }

                            BspSpritePlacement sp{};
                            sp.sprite_path = mod_it->second;
                            if (const auto tn_it = ent.kv.find("targetname"); tn_it != ent.kv.end()) {
                                sp.targetname = to_lower_ascii(tn_it->second);
                            }
                            i32 sp_flags = 0;
                            if (const auto sf_it = ent.kv.find("spawnflags"); sf_it != ent.kv.end()) {
                                (void)parse_c_i32(sf_it->second, sp_flags);
                            }
                            sp.origin_yup = goldsrc_to_yup(g_org);
                            sp.render_mode = static_cast<u8>(std::clamp(rendermode, 0, 5));
                            if (const auto rfx_it = ent.kv.find("renderfx"); rfx_it != ent.kv.end()) {
                                i32 rfx_val = 0;
                                if (parse_c_i32(rfx_it->second, rfx_val)) {
                                    sp.render_fx = static_cast<u8>(std::clamp(rfx_val, 0, 19));
                                }
                            }
                            if (const auto fr_it = ent.kv.find("framerate"); fr_it != ent.kv.end()) {
                                f32 fr_val = 10.0f;
                                if (parse_c_f32(fr_it->second, fr_val) && fr_val > 0.0f) {
                                    sp.framerate = std::clamp(fr_val, 0.1f, 120.0f);
                                }
                            }
                            if (const auto angs_it = ent.kv.find("angles"); angs_it != ent.kv.end()) {
                                Vec3 pyr{};
                                if (parse_vec3_string(angs_it->second, pyr)) {
                                    sp.angles_goldsrc = pyr;
                                }
                            } else if (const auto ang_it = ent.kv.find("angle"); ang_it != ent.kv.end()) {
                                f32 yaw_deg = 0.0f;
                                if (parse_c_f32(ang_it->second, yaw_deg)) {
                                    sp.angles_goldsrc = {0.0f, yaw_deg, 0.0f};
                                }
                            }
                            sp.additive = (rendermode == 3 || rendermode == 5);
                            // GoldSrc env_sprite: named sprites start OFF unless SF_SPRITE_STARTON (1) is set (#45, #48)
                            sp.start_on = (cls == "env_sprite" && !sp.targetname.empty())
                                ? ((sp_flags & 1) != 0)
                                : true;
                            sp.alpha = 1.0f;

                            bool skip_sprite = false;
                            if (rendermode != 0) {
                                if (const auto amt_it = ent.kv.find("renderamt"); amt_it != ent.kv.end()) {
                                    f32 amt = 0.0f;
                                    if (parse_c_f32(amt_it->second, amt)) {
                                        if (amt <= 0.0f) {
                                            if (!sp.targetname.empty()) {
                                                sp.start_on = false;
                                                sp.alpha = 1.0f;
                                            } else {
                                                skip_sprite = true;
                                            }
                                        } else {
                                            sp.alpha = std::clamp(amt / 255.0f, 0.0f, 1.0f);
                                        }
                                    }
                                }
                            }
                            if (skip_sprite) {
                                continue;
                            }

                            if (const auto sc_it = ent.kv.find("scale"); sc_it != ent.kv.end()) {
                                f32 s = 0.0f;
                                if (parse_c_f32(sc_it->second, s) && s > 0.0f) {
                                    sp.scale = std::clamp(s, 0.1f, 8.0f);
                                }
                            }
                            if (const auto col_it = ent.kv.find("rendercolor"); col_it != ent.kv.end()) {
                                Vec3 rgb{};
                                if (parse_vec3_string(col_it->second, rgb) &&
                                    (rgb.x > 0.0f || rgb.y > 0.0f || rgb.z > 0.0f)) {
                                    sp.color_rgb = {
                                        std::clamp(rgb.x / 255.0f, 0.0f, 1.0f),
                                        std::clamp(rgb.y / 255.0f, 0.0f, 1.0f),
                                        std::clamp(rgb.z / 255.0f, 0.0f, 1.0f)
                                    };
                                }
                            }
                            world.sprites.push_back(std::move(sp));
                        }
                    }
                }
            }
        }
    }

    // 2. Parse Planes, Vertices, Edges, SurfEdges, TexInfos, Faces, Models
    const auto planes_raw = lump_span(BspLumpType::Planes);
    const std::size_t plane_count = planes_raw.size() / kBspPlaneDiskSize;
    std::vector<BspPlane> planes(plane_count);
    for (std::size_t i = 0; i < plane_count; ++i) {
        const u8* p = planes_raw.data() + i * kBspPlaneDiskSize;
        planes[i].normal = sanitize_vec3({read_le<f32>(p + 0), read_le<f32>(p + 4), read_le<f32>(p + 8)}, {0.0f, 0.0f, 1.0f});
        planes[i].dist = sanitize_f32(read_le<f32>(p + 12));
        planes[i].type = read_le<i32>(p + 16);
    }

    const auto verts_raw = lump_span(BspLumpType::Vertices);
    const std::size_t vert_count = verts_raw.size() / sizeof(BspVertex);
    std::vector<Vec3> bsp_verts(vert_count);
    for (std::size_t i = 0; i < vert_count; ++i) {
        const u8* p = verts_raw.data() + i * sizeof(BspVertex);
        bsp_verts[i] = sanitize_vec3({read_le<f32>(p + 0), read_le<f32>(p + 4), read_le<f32>(p + 8)});
    }

    const auto edges_raw = lump_span(BspLumpType::Edges);
    const std::size_t edge_count = edges_raw.size() / kBspEdgeDiskSize;
    std::vector<BspEdge> edges(edge_count);
    for (std::size_t i = 0; i < edge_count; ++i) {
        const u8* p = edges_raw.data() + i * kBspEdgeDiskSize;
        edges[i] = {read_le<u16>(p + 0), read_le<u16>(p + 2)};
    }

    const auto surfedges_raw = lump_span(BspLumpType::SurfEdges);
    const std::size_t surfedge_count = surfedges_raw.size() / sizeof(i32);
    std::vector<i32> surfedges(surfedge_count);
    for (std::size_t i = 0; i < surfedge_count; ++i) {
        surfedges[i] = read_le<i32>(surfedges_raw.data() + i * sizeof(i32));
    }

    const auto texinfo_raw = lump_span(BspLumpType::TexInfo);
    const std::size_t texinfo_count = texinfo_raw.size() / kBspTexInfoDiskSize;
    std::vector<BspTexInfo> texinfos(texinfo_count);
    for (std::size_t i = 0; i < texinfo_count; ++i) {
        const u8* p = texinfo_raw.data() + i * kBspTexInfoDiskSize;
        for (int k = 0; k < 4; ++k) {
            texinfos[i].s_vec[k] = sanitize_f32(read_le<f32>(p + k * 4));
            texinfos[i].t_vec[k] = sanitize_f32(read_le<f32>(p + 16 + k * 4));
        }
        texinfos[i].miptex = read_le<i32>(p + 32);
        texinfos[i].flags = read_le<i32>(p + 36);
    }

    const auto faces_raw = lump_span(BspLumpType::Faces);
    const std::size_t face_count = faces_raw.size() / kBspFaceDiskSize;
    std::vector<BspFace> faces(face_count);
    for (std::size_t i = 0; i < face_count; ++i) {
        const u8* p = faces_raw.data() + i * kBspFaceDiskSize;
        faces[i].planenum = read_le<u16>(p + 0);
        faces[i].side = read_le<i16>(p + 2);
        faces[i].firstedge = read_le<i32>(p + 4);
        faces[i].numedges = read_le<i16>(p + 8);
        faces[i].texinfo = read_le<i16>(p + 10);
        std::memcpy(faces[i].styles, p + 12, 4);
        faces[i].lightofs = read_le<i32>(p + 16);
    }

    const auto models_raw = lump_span(BspLumpType::Models);
    const std::size_t model_count = models_raw.size() / kBspModelDiskSize;
    std::vector<BspModel> models(model_count);
    for (std::size_t i = 0; i < model_count; ++i) {
        const u8* p = models_raw.data() + i * kBspModelDiskSize;
        models[i].mins = sanitize_vec3({read_le<f32>(p + 0), read_le<f32>(p + 4), read_le<f32>(p + 8)});
        models[i].maxs = sanitize_vec3({read_le<f32>(p + 12), read_le<f32>(p + 16), read_le<f32>(p + 20)});
        models[i].origin = sanitize_vec3({read_le<f32>(p + 24), read_le<f32>(p + 28), read_le<f32>(p + 32)});
        models[i].headnode0 = read_le<i32>(p + 36);
        models[i].visleafs = read_le<i32>(p + 52);
        models[i].firstface = read_le<i32>(p + 56);
        models[i].numfaces = read_le<i32>(p + 60);
    }

    // 2b. Parse PVS Visibility Lumps (Nodes, Leaves + bounds + ambient_level[4], MarkSurfaces, Visibility)
    const auto nodes_raw = lump_span(BspLumpType::Nodes);
    const auto leaves_raw = lump_span(BspLumpType::Leaves);
    const auto mark_raw = lump_span(BspLumpType::MarkSurfaces);
    const auto vis_raw = lump_span(BspLumpType::Visibility);

    world.pvs.planes.reserve(plane_count);
    for (const auto& pl : planes) {
        world.pvs.planes.push_back(BspPvsPlane{pl.normal, pl.dist});
    }
    const std::size_t node_count = nodes_raw.size() / kBspNodeDiskSize;
    world.pvs.nodes.resize(node_count);
    for (std::size_t i = 0; i < node_count; ++i) {
        const u8* p = nodes_raw.data() + i * kBspNodeDiskSize;
        world.pvs.nodes[i].plane_num = read_le<i32>(p + 0);
        world.pvs.nodes[i].children[0] = read_le<i16>(p + 4);
        world.pvs.nodes[i].children[1] = read_le<i16>(p + 6);
    }
    const std::size_t leaf_count = leaves_raw.size() / kBspLeafDiskSize;
    world.pvs.leaves.resize(leaf_count);
    for (std::size_t i = 0; i < leaf_count; ++i) {
        const u8* p = leaves_raw.data() + i * kBspLeafDiskSize;
        auto& leaf = world.pvs.leaves[i];
        leaf.contents = read_le<i32>(p + 0);
        leaf.vis_ofs = read_le<i32>(p + 4);
        leaf.mins_goldsrc[0] = read_le<i16>(p + 8);
        leaf.mins_goldsrc[1] = read_le<i16>(p + 10);
        leaf.mins_goldsrc[2] = read_le<i16>(p + 12);
        leaf.maxs_goldsrc[0] = read_le<i16>(p + 14);
        leaf.maxs_goldsrc[1] = read_le<i16>(p + 16);
        leaf.maxs_goldsrc[2] = read_le<i16>(p + 18);
        leaf.first_marksurface = read_le<u16>(p + 20);
        leaf.num_marksurfaces = read_le<u16>(p + 22);
        std::memcpy(leaf.ambient_level, p + 24, 4);
    }
    const std::size_t mark_count = mark_raw.size() / sizeof(u16);
    world.pvs.marksurfaces.resize(mark_count);
    for (std::size_t i = 0; i < mark_count; ++i) {
        world.pvs.marksurfaces[i] = read_le<u16>(mark_raw.data() + i * sizeof(u16));
    }
    world.pvs.visibility.assign(vis_raw.begin(), vis_raw.end());
    world.pvs.head_node = models.empty() ? 0 : models[0].headnode0;
    constexpr std::size_t kMaxPvsVisLeafs = 65536u;
    const std::size_t max_actual_visleafs = (world.pvs.leaves.size() > 1)
                                                ? std::min<std::size_t>(world.pvs.leaves.size() - 1u, kMaxPvsVisLeafs)
                                                : 0u;
    if (!models.empty() && models[0].visleafs > 0) {
        world.pvs.visleaf_count = static_cast<u32>(std::min<std::size_t>(
            static_cast<std::size_t>(models[0].visleafs),
            max_actual_visleafs
        ));
    } else {
        world.pvs.visleaf_count = static_cast<u32>(max_actual_visleafs);
    }
    world.pvs.face_spans.resize(face_count);

    // 3. Parse Textures Lump (embedded miptex -> external WAD -> procedural fallback)
#if defined(__ANDROID__)
    constexpr std::size_t kMaxBspDecodedTextureBytes = 256ull * 1024ull * 1024ull;
#else
    constexpr std::size_t kMaxBspDecodedTextureBytes = 1024ull * 1024ull * 1024ull;
#endif
    const auto tex_lump = lump_span(BspLumpType::Textures);
    std::vector<bool> texture_skip;
    std::vector<bool> texture_sky;
    std::vector<bool> texture_liquid;
    std::vector<u32> texture_uv_width;
    std::vector<u32> texture_uv_height;
    std::vector<u32> miptex_to_tex;
    std::size_t total_decoded_tex_bytes = 0;

    if (tex_lump.size() >= sizeof(i32)) {
        const i32 num_miptex = read_le<i32>(tex_lump.data());
        if (num_miptex > 0 && static_cast<std::size_t>(num_miptex) <= (tex_lump.size() - 4) / 4) {
            const auto count = static_cast<std::size_t>(num_miptex);
            world.textures.reserve(count);
            miptex_to_tex.assign(count, 0u);
            std::unordered_map<i32, u32> ofs_to_tex_idx;

            for (std::size_t i = 0; i < count; ++i) {
                const i32 ofs = read_le<i32>(tex_lump.data() + 4 + i * 4);
                if (ofs >= 0) {
                    if (const auto seen_it = ofs_to_tex_idx.find(ofs); seen_it != ofs_to_tex_idx.end()) {
                        miptex_to_tex[i] = seen_it->second;
                        continue;
                    }
                }

                DecodedTexture tex{};
                bool skip = false;
                bool sky = false;
                bool liquid = false;
                u32 orig_tw = 0u;
                u32 orig_th = 0u;

                if (ofs < 0 || static_cast<std::size_t>(ofs) > tex_lump.size() ||
                    (tex_lump.size() - static_cast<std::size_t>(ofs)) < 40u) {
                    tex = make_fallback_texture("tex_" + std::to_string(i), 64, 64);
                } else {
                    const auto sub = tex_lump.subspan(static_cast<std::size_t>(ofs));
                    const char* raw_name = reinterpret_cast<const char*>(sub.data());
                    std::size_t nlen = 0;
                    while (nlen < 16 && raw_name[nlen] != '\0') ++nlen;
                    const std::string name(raw_name, nlen);
                    const std::string lower = to_lower_ascii(name);
                    const u32 tw = read_le<u32>(sub.data() + 16);
                    const u32 th = read_le<u32>(sub.data() + 20);
                    orig_tw = tw;
                    orig_th = th;

                    skip = is_invisible_tool_texture(lower);
                    sky = is_sky_texture(lower);
                    liquid = is_liquid_texture(lower);

                    auto embedded = decode_goldsrc_miptex(sub);
                    if (embedded) {
                        tex = std::move(embedded).value();
                    } else if (const auto ext_it = external_textures.find(lower); ext_it != external_textures.end()) {
                        tex = ext_it->second;
                    } else {
                        tex = make_fallback_texture(name, tw, th);
                    }
                }

                if (tex.rgba8.size() > kMaxBspDecodedTextureBytes - total_decoded_tex_bytes) {
                    return Error{"BSP decoded texture memory exceeds budget limit"};
                }
                total_decoded_tex_bytes += tex.rgba8.size();

                const u32 uv_w = (orig_tw > 0u && orig_tw <= 4096u) ? orig_tw : std::max<u32>(tex.width, 1u);
                const u32 uv_h = (orig_th > 0u && orig_th <= 4096u) ? orig_th : std::max<u32>(tex.height, 1u);

                const u32 tex_idx = static_cast<u32>(world.textures.size());
                world.textures.push_back(std::move(tex));
                texture_skip.push_back(skip);
                texture_sky.push_back(sky);
                texture_liquid.push_back(liquid);
                texture_uv_width.push_back(uv_w);
                texture_uv_height.push_back(uv_h);
                miptex_to_tex[i] = tex_idx;
                if (ofs >= 0) {
                    ofs_to_tex_idx.emplace(ofs, tex_idx);
                }
            }
        }
    }

    if (world.textures.empty()) {
        world.textures.push_back(make_fallback_texture("default", 64, 64));
        texture_skip.push_back(false);
        texture_sky.push_back(false);
        texture_liquid.push_back(false);
        texture_uv_width.push_back(64u);
        texture_uv_height.push_back(64u);
    }

    // Build GoldSrc texture animation sequences (`+0..+9`, `+a..+j`, `-0..-9`, `scroll*`) and canonical toggle maps.
    world.frame0_texture_indices.assign(world.textures.size(), -1);
    world.alt_texture_indices.assign(world.textures.size(), -1);
    world.texture_anims.resize(world.textures.size());
    {
        std::unordered_map<std::string, u32> tex_by_lower;
        tex_by_lower.reserve(world.textures.size());
        for (u32 ti = 0; ti < static_cast<u32>(world.textures.size()); ++ti) {
            tex_by_lower.emplace(to_lower_ascii(world.textures[ti].name), ti);
        }
        for (u32 ti = 0; ti < static_cast<u32>(world.textures.size()); ++ti) {
            const std::string low = to_lower_ascii(world.textures[ti].name);
            BspTextureAnimGroup& anim = world.texture_anims[ti];
            anim.is_scrolling = (low.rfind("scroll", 0) == 0);

            if (low.size() >= 3 && low[0] == '+') {
                const char ch = low[1];
                const std::string suffix = low.substr(2);
                if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'j')) {
                    for (char d = '0'; d <= '9'; ++d) {
                        std::string cand = "+";
                        cand.push_back(d);
                        cand += suffix;
                        if (const auto pit = tex_by_lower.find(cand); pit != tex_by_lower.end()) {
                            anim.primary_frames.push_back(pit->second);
                        }
                    }
                    for (char a = 'a'; a <= 'j'; ++a) {
                        std::string cand = "+";
                        cand.push_back(a);
                        cand += suffix;
                        if (const auto ait = tex_by_lower.find(cand); ait != tex_by_lower.end()) {
                            anim.alt_frames.push_back(ait->second);
                        }
                    }
                    if (!anim.primary_frames.empty() && !anim.alt_frames.empty()) {
                        world.frame0_texture_indices[ti] = static_cast<i32>(anim.primary_frames[0]);
                        world.alt_texture_indices[ti] = static_cast<i32>(anim.alt_frames[0]);
                    }
                }
            } else if (low.size() >= 3 && low[0] == '-' && (low[1] >= '0' && low[1] <= '9')) {
                anim.is_random_tiled = true;
                const std::string suffix = low.substr(2);
                for (char d = '0'; d <= '9'; ++d) {
                    std::string cand = "-";
                    cand.push_back(d);
                    cand += suffix;
                    if (const auto rit = tex_by_lower.find(cand); rit != tex_by_lower.end()) {
                        anim.primary_frames.push_back(rit->second);
                    }
                }
            }
        }
    }
    world.pvs.frame0_texture_indices = world.frame0_texture_indices;
    world.pvs.alt_texture_indices = world.alt_texture_indices;
    world.pvs.texture_anims = world.texture_anims;

    // 4. Pack Lightmaps & Triangulate Visible Surfaces Grouped by Texture
    const auto light_lump = lump_span(BspLumpType::Lighting);
    const bool map_has_lightdata = !light_lump.empty();
    world.has_lighting_data = map_has_lightdata;
    world.raw_lighting_lump.assign(light_lump.begin(), light_lump.end());
    world.face_light_records.reserve(faces.size());
    LightmapAtlasPacker lm_packer(2048u, 512u);
    std::vector<u8> combined_lm_scratch;

    struct TranslucentBucket {
        u32 texture_index = 0;
        u8 blend_mode = 1;
        f32 alpha = 1.0f;
        Vec3 center_yup{};
        u32 submodel_index = 0;
        u8 render_mode = 0u;
        u8 render_fx = 0u;
        Vec3 render_color{1.0f, 1.0f, 1.0f};
        std::vector<u32> indices;
    };
    struct ToggleableSubmodelBucket {
        u32 submodel_index = 0;
        u32 texture_index = 0;
        bool alpha_masked = false;
        std::vector<u32> indices;
    };
    std::vector<std::vector<u32>> indices_by_texture(world.textures.size());
    std::vector<std::vector<u32>> alpha_cutout_indices_by_texture(world.textures.size());
    std::vector<ToggleableSubmodelBucket> toggleable_submodel_buckets;
    std::vector<TranslucentBucket> translucent_buckets;
    std::vector<bool> face_processed(faces.size(), false);

    auto process_face_range = [&](i32 first_face, i32 num_faces, Vec3 offset_goldsrc, bool is_submodel,
                                  u8 blend_mode = 0u, f32 blend_alpha = 1.0f, bool force_alpha_cutout = false,
                                  Vec3 entity_center_yup = {}, u32 submodel_index = 0u,
                                  u8 render_mode = 0u, u8 render_fx = 0u, Vec3 render_color = {1.0f, 1.0f, 1.0f}) {
        if (first_face < 0 || num_faces <= 0) return;
        const std::size_t start_face = static_cast<std::size_t>(first_face);
        if (start_face >= faces.size()) return;
        const std::size_t end_face = start_face + std::min<std::size_t>(
            faces.size() - start_face,
            static_cast<std::size_t>(num_faces)
        );

        for (std::size_t fi = start_face; fi < end_face; ++fi) {
            if (face_processed[fi]) continue;
            face_processed[fi] = true;
            const BspFace& face = faces[fi];
            if (face.numedges < 3 || face.firstedge < 0) continue;
            if (face.texinfo < 0 || static_cast<std::size_t>(face.texinfo) >= texinfos.size()) continue;
            if (face.planenum >= planes.size()) continue;

            const BspTexInfo& ti = texinfos[static_cast<std::size_t>(face.texinfo)];
            const u32 tex_idx = (ti.miptex >= 0 && static_cast<std::size_t>(ti.miptex) < miptex_to_tex.size())
                                    ? miptex_to_tex[static_cast<std::size_t>(ti.miptex)]
                                    : 0u;
            if (texture_skip[tex_idx]) continue;

            // Gather polygon vertices in both local BSP coords (exact for texinfo/lightmap extents)
            // and world GoldSrc coords (with submodel origin applied).
            std::vector<Vec3> local_poly;
            std::vector<Vec3> poly;
            local_poly.reserve(static_cast<std::size_t>(face.numedges));
            poly.reserve(static_cast<std::size_t>(face.numedges));
            Vec3 face_mins{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
            Vec3 face_maxs{std::numeric_limits<f32>::lowest(), std::numeric_limits<f32>::lowest(), std::numeric_limits<f32>::lowest()};
            Vec3 face_center_g{};
            bool face_ok = true;
            for (i32 ei = 0; ei < face.numedges; ++ei) {
                const std::size_t se_idx = static_cast<std::size_t>(face.firstedge) + static_cast<std::size_t>(ei);
                if (se_idx >= surfedges.size()) {
                    face_ok = false;
                    break;
                }
                const i32 se = surfedges[se_idx];
                const i64 edge_abs = (se >= 0) ? static_cast<i64>(se) : -static_cast<i64>(se);
                const std::size_t edge_idx = static_cast<std::size_t>(edge_abs);
                if (edge_idx >= edges.size()) {
                    face_ok = false;
                    break;
                }
                const u16 v_idx = (se >= 0) ? edges[edge_idx].v0 : edges[edge_idx].v1;
                if (v_idx >= bsp_verts.size()) {
                    face_ok = false;
                    break;
                }
                const Vec3& v = bsp_verts[v_idx];
                const Vec3 p_world{v.x + offset_goldsrc.x, v.y + offset_goldsrc.y, v.z + offset_goldsrc.z};
                if (!std::isfinite(p_world.x) || !std::isfinite(p_world.y) || !std::isfinite(p_world.z)) {
                    face_ok = false;
                    break;
                }
                local_poly.push_back(v);
                poly.push_back(p_world);
                face_mins.x = std::min(face_mins.x, p_world.x);
                face_mins.y = std::min(face_mins.y, p_world.y);
                face_mins.z = std::min(face_mins.z, p_world.z);
                face_maxs.x = std::max(face_maxs.x, p_world.x);
                face_maxs.y = std::max(face_maxs.y, p_world.y);
                face_maxs.z = std::max(face_maxs.z, p_world.z);
                face_center_g.x += p_world.x;
                face_center_g.y += p_world.y;
                face_center_g.z += p_world.z;
            }
            if (!face_ok || poly.size() < 3) continue;
            const f32 inv_poly_n = 1.0f / static_cast<f32>(poly.size());
            face_center_g.x *= inv_poly_n;
            face_center_g.y *= inv_poly_n;
            face_center_g.z *= inv_poly_n;

            const DecodedTexture& tex = world.textures[tex_idx];
            // Normalize UVs against original BSP miptex header dimensions so 4x/8x HD overrides never stretch.
            const u32 uv_w = (tex_idx < texture_uv_width.size()) ? texture_uv_width[tex_idx] : tex.width;
            const u32 uv_h = (tex_idx < texture_uv_height.size()) ? texture_uv_height[tex_idx] : tex.height;
            const f32 inv_tw = 1.0f / static_cast<f32>(std::max<u32>(uv_w, 1u));
            const f32 inv_th = 1.0f / static_cast<f32>(std::max<u32>(uv_h, 1u));

            // Compute raw s,t texture coords and face extents in f64 on exact local BSP vertices
            std::vector<f64> raw_s(poly.size());
            std::vector<f64> raw_t(poly.size());
            f64 min_s = std::numeric_limits<f64>::max();
            f64 max_s = std::numeric_limits<f64>::lowest();
            f64 min_t = std::numeric_limits<f64>::max();
            f64 max_t = std::numeric_limits<f64>::lowest();

            for (std::size_t k = 0; k < poly.size(); ++k) {
                const f64 lx = static_cast<f64>(local_poly[k].x);
                const f64 ly = static_cast<f64>(local_poly[k].y);
                const f64 lz = static_cast<f64>(local_poly[k].z);
                const f64 raw_s_val = lx * static_cast<f64>(ti.s_vec[0]) +
                                      ly * static_cast<f64>(ti.s_vec[1]) +
                                      lz * static_cast<f64>(ti.s_vec[2]) +
                                      static_cast<f64>(ti.s_vec[3]);
                const f64 raw_t_val = lx * static_cast<f64>(ti.t_vec[0]) +
                                      ly * static_cast<f64>(ti.t_vec[1]) +
                                      lz * static_cast<f64>(ti.t_vec[2]) +
                                      static_cast<f64>(ti.t_vec[3]);
                const f64 s = std::isfinite(raw_s_val) ? raw_s_val : 0.0;
                const f64 t = std::isfinite(raw_t_val) ? raw_t_val : 0.0;
                raw_s[k] = s;
                raw_t[k] = t;
                min_s = std::min(min_s, s);
                max_s = std::max(max_s, s);
                min_t = std::min(min_t, t);
                max_t = std::max(max_t, t);
            }

            // Pack lightmap if present and not TEX_SPECIAL (with multi-lightstyle compositing, #33)
            const bool is_special = (ti.flags & 1) != 0 || texture_sky[tex_idx] || blend_mode == 2u;
            const bool finite_extents = std::isfinite(min_s) && std::isfinite(max_s) &&
                                        std::isfinite(min_t) && std::isfinite(max_t) &&
                                        std::abs(min_s) < 1e7 && std::abs(max_s) < 1e7 &&
                                        std::abs(min_t) < 1e7 && std::abs(max_t) < 1e7;
            i64 bmin_s = 0;
            i64 bmax_s = 0;
            i64 bmin_t = 0;
            i64 bmax_t = 0;
            i64 lm_w = 0;
            i64 lm_h = 0;
            if (finite_extents) {
                bmin_s = static_cast<i64>(std::floor(min_s / 16.0));
                bmax_s = static_cast<i64>(std::ceil(max_s / 16.0));
                bmin_t = static_cast<i64>(std::floor(min_t / 16.0));
                bmax_t = static_cast<i64>(std::ceil(max_t / 16.0));
                lm_w = std::max<i64>(1, (bmax_s - bmin_s) + 1);
                lm_h = std::max<i64>(1, (bmax_t - bmin_t) + 1);
            }

            bool has_lightmap = false;
            u32 active_style_layers = 0u;
            u32 atlas_x = 1u;
            u32 atlas_y = 1u;
            if (finite_extents && !is_special && face.lightofs >= 0 && face.styles[0] != 255u &&
                lm_w >= 1 && lm_w <= 512 && lm_h >= 1 && lm_h <= 512) {
                const std::size_t lm_bytes = static_cast<std::size_t>(lm_w) * static_cast<std::size_t>(lm_h) * 3u;
                const std::size_t lofs = static_cast<std::size_t>(face.lightofs);
                for (u32 s = 0u; s < 4u; ++s) {
                    if (face.styles[s] == 255u) break;
                    const std::size_t layer_ofs = lofs + static_cast<std::size_t>(s) * lm_bytes;
                    if (layer_ofs > light_lump.size() || lm_bytes > (light_lump.size() - layer_ofs)) {
                        break;
                    }
                    ++active_style_layers;
                }
                if (active_style_layers == 1u) {
                    has_lightmap = lm_packer.allocate_and_write(
                        static_cast<u32>(lm_w),
                        static_cast<u32>(lm_h),
                        light_lump.data() + lofs,
                        atlas_x,
                        atlas_y
                    );
                } else if (active_style_layers > 1u) {
                    combined_lm_scratch.assign(lm_bytes, 0u);
                    for (u32 s = 0u; s < active_style_layers; ++s) {
                        const u8* layer_src = light_lump.data() + lofs + static_cast<std::size_t>(s) * lm_bytes;
                        for (std::size_t b = 0u; b < lm_bytes; ++b) {
                            const u32 sum = static_cast<u32>(combined_lm_scratch[b]) + static_cast<u32>(layer_src[b]);
                            combined_lm_scratch[b] = static_cast<u8>(std::min<u32>(sum, 255u));
                        }
                    }
                    has_lightmap = lm_packer.allocate_and_write(
                        static_cast<u32>(lm_w),
                        static_cast<u32>(lm_h),
                        combined_lm_scratch.data(),
                        atlas_x,
                        atlas_y
                    );
                }
            }

            // Face plane normal & signed distance in GoldSrc world space, plus normal converted to Y-up
            Vec3 gn = planes[face.planenum].normal;
            f32 gdist = planes[face.planenum].dist;
            if (face.side != 0) {
                gn = {-gn.x, -gn.y, -gn.z};
                gdist = -gdist;
            }
            if (is_submodel) {
                gdist += math::dot(gn, offset_goldsrc);
            }
            const Vec3 yn = sanitize_vec3(math::normalize(goldsrc_to_yup(gn)), {0.0f, 1.0f, 0.0f});

            f32 surface_flag = texture_sky[tex_idx] ? 3.0f
                             : (texture_liquid[tex_idx] ? 4.0f
                             : ((tex.alpha_masked || force_alpha_cutout) ? 2.0f : (is_special ? 1.0f : 0.0f)));
            // Encode GoldSrc dynamic lightstyles (1..11) on single-style lit world surfaces as flags 11.0..21.0
            if (surface_flag == 0.0f && has_lightmap && active_style_layers == 1u &&
                face.styles[0] >= 1u && face.styles[0] <= 11u) {
                surface_flag = 10.0f + static_cast<f32>(face.styles[0]);
            }

            const bool shadowed_unlit_face = map_has_lightdata && !is_special && (blend_mode == 0u) &&
                                             (face.lightofs < 0 || face.styles[0] == 255u);
            const f32 fallback_px_u = shadowed_unlit_face ? 8.5f : 2.5f;
            const f32 fallback_px_v = 2.5f;

            const u32 base_vert = static_cast<u32>(world.vertices.size());
            for (std::size_t k = 0; k < poly.size(); ++k) {
                const Vec3 yp = goldsrc_to_yup(poly[k]);
                f32 lm_px_u = fallback_px_u;
                f32 lm_px_v = fallback_px_v;
                if (has_lightmap) {
                    const f32 ls = std::clamp(
                        static_cast<f32>((raw_s[k] - static_cast<f64>(bmin_s) * 16.0) / 16.0 + 0.5),
                        0.5f,
                        static_cast<f32>(lm_w) - 0.5f
                    );
                    const f32 lt = std::clamp(
                        static_cast<f32>((raw_t[k] - static_cast<f64>(bmin_t) * 16.0) / 16.0 + 0.5),
                        0.5f,
                        static_cast<f32>(lm_h) - 0.5f
                    );
                    lm_px_u = static_cast<f32>(atlas_x) + ls;
                    lm_px_v = static_cast<f32>(atlas_y) + lt;
                }

                world.vertices.push_back(BspRenderVertex{
                    {yp.x, yp.y, yp.z},
                    {yn.x, yn.y, yn.z},
                    {static_cast<f32>(raw_s[k]) * inv_tw, static_cast<f32>(raw_t[k]) * inv_th},
                    {lm_px_u, lm_px_v},
                    surface_flag
                });
            }

            // Record separated 4-layer dynamic lightstyle & R_LightPoint floor metadata
            {
                BspFaceLightRecord rec{};
                rec.face_index = static_cast<u32>(fi);
                rec.submodel_index = submodel_index;
                rec.first_vertex = base_vert;
                rec.vertex_count = static_cast<u16>(std::min<std::size_t>(poly.size(), 65535u));
                rec.is_special = is_special;
                rec.plane_normal_goldsrc = gn;
                rec.plane_dist_goldsrc = gdist;
                rec.mins_goldsrc = face_mins;
                rec.maxs_goldsrc = face_maxs;
                std::memcpy(rec.s_vec, ti.s_vec, sizeof(rec.s_vec));
                std::memcpy(rec.t_vec, ti.t_vec, sizeof(rec.t_vec));
                if (has_lightmap && active_style_layers > 0u) {
                    rec.atlas_x = static_cast<u16>(atlas_x);
                    rec.atlas_y = static_cast<u16>(atlas_y);
                    rec.lm_w = static_cast<u16>(lm_w);
                    rec.lm_h = static_cast<u16>(lm_h);
                    rec.active_layers = static_cast<u8>(active_style_layers);
                    rec.raw_light_ofs = static_cast<u32>(face.lightofs);
                    rec.bmin_s = static_cast<i32>(bmin_s);
                    rec.bmin_t = static_cast<i32>(bmin_t);
                    std::memcpy(rec.styles, face.styles, 4);
                    for (u32 s = 0u; s < active_style_layers; ++s) {
                        if (face.styles[s] >= 1u && face.styles[s] < kMaxGoldSrcLightstyles) {
                            rec.has_dynamic_style = true;
                        }
                    }
                }
                world.face_light_records.push_back(rec);
            }

            // Determine triangle fan winding via full-polygon Newell normal
            const Vec3 origin_y = goldsrc_to_yup(poly[0]);
            Vec3 poly_n{0.0f, 0.0f, 0.0f};
            for (std::size_t k = 0; k < poly.size(); ++k) {
                const Vec3 c = goldsrc_to_yup(poly[k]);
                const Vec3 n = goldsrc_to_yup(poly[(k + 1) % poly.size()]);
                const Vec3 curr{c.x - origin_y.x, c.y - origin_y.y, c.z - origin_y.z};
                const Vec3 next{n.x - origin_y.x, n.y - origin_y.y, n.z - origin_y.z};
                poly_n.x += (curr.y - next.y) * (curr.z + next.z);
                poly_n.y += (curr.z - next.z) * (curr.x + next.x);
                poly_n.z += (curr.x - next.x) * (curr.y + next.y);
            }
            const bool flip_winding = math::dot(poly_n, yn) < 0.0f;

            const bool is_toggleable_sub = (submodel_index > 0u &&
                                            tex_idx < world.alt_texture_indices.size() &&
                                            world.alt_texture_indices[tex_idx] >= 0);
            u32 eff_tex_idx = (is_toggleable_sub && tex_idx < world.frame0_texture_indices.size() &&
                               world.frame0_texture_indices[tex_idx] >= 0)
                ? static_cast<u32>(world.frame0_texture_indices[tex_idx])
                : tex_idx;
            if (!is_toggleable_sub && tex_idx < world.texture_anims.size() &&
                world.texture_anims[tex_idx].is_random_tiled &&
                !world.texture_anims[tex_idx].primary_frames.empty()) {
                const u32 seed = hash_face_tile_seed(face_center_g, fi);
                eff_tex_idx = resolve_bsp30_animated_texture(world.texture_anims, tex_idx, 0.0f, 0u, seed);
            }

            std::vector<u32>* bucket_ptr = (blend_mode == 0u && force_alpha_cutout && !tex.alpha_masked)
                                               ? &alpha_cutout_indices_by_texture[eff_tex_idx]
                                               : &indices_by_texture[eff_tex_idx];
            if (blend_mode != 0u) {
                TranslucentBucket* found = nullptr;
                const u32 match_sub = is_toggleable_sub ? submodel_index : 0u;
                for (auto& tb : translucent_buckets) {
                    if (tb.texture_index == eff_tex_idx &&
                        tb.blend_mode == blend_mode &&
                        tb.submodel_index == match_sub &&
                        tb.render_mode == render_mode &&
                        tb.render_fx == render_fx &&
                        std::abs(tb.alpha - blend_alpha) < 1e-3f &&
                        std::abs(tb.render_color.x - render_color.x) < 1e-3f &&
                        std::abs(tb.render_color.y - render_color.y) < 1e-3f &&
                        std::abs(tb.render_color.z - render_color.z) < 1e-3f &&
                        std::abs(tb.center_yup.x - entity_center_yup.x) < 1e-2f &&
                        std::abs(tb.center_yup.y - entity_center_yup.y) < 1e-2f &&
                        std::abs(tb.center_yup.z - entity_center_yup.z) < 1e-2f) {
                        found = &tb;
                        break;
                    }
                }
                if (!found) {
                    translucent_buckets.push_back(TranslucentBucket{
                        eff_tex_idx, blend_mode, blend_alpha, entity_center_yup, match_sub,
                        render_mode, render_fx, render_color, {}
                    });
                    found = &translucent_buckets.back();
                }
                bucket_ptr = &found->indices;
            } else if (is_toggleable_sub) {
                const bool am = tex.alpha_masked || force_alpha_cutout;
                ToggleableSubmodelBucket* found = nullptr;
                for (auto& sb : toggleable_submodel_buckets) {
                    if (sb.submodel_index == submodel_index && sb.texture_index == eff_tex_idx && sb.alpha_masked == am) {
                        found = &sb;
                        break;
                    }
                }
                if (!found) {
                    toggleable_submodel_buckets.push_back(ToggleableSubmodelBucket{submodel_index, eff_tex_idx, am, {}});
                    found = &toggleable_submodel_buckets.back();
                }
                bucket_ptr = &found->indices;
            }
            auto& bucket = *bucket_ptr;
            const u32 pvs_first = static_cast<u32>(world.pvs.face_indices.size());
            for (std::size_t k = 1; k + 1 < poly.size(); ++k) {
                const u32 i0 = base_vert;
                const u32 i1 = base_vert + static_cast<u32>(k);
                const u32 i2 = base_vert + static_cast<u32>(k + 1);
                if (flip_winding) {
                    bucket.push_back(i0);
                    bucket.push_back(i2);
                    bucket.push_back(i1);
                    world.pvs.face_indices.push_back(i0);
                    world.pvs.face_indices.push_back(i2);
                    world.pvs.face_indices.push_back(i1);
                } else {
                    bucket.push_back(i0);
                    bucket.push_back(i1);
                    bucket.push_back(i2);
                    world.pvs.face_indices.push_back(i0);
                    world.pvs.face_indices.push_back(i1);
                    world.pvs.face_indices.push_back(i2);
                }
            }
            if (fi < world.pvs.face_spans.size()) {
                world.pvs.face_spans[fi] = BspFaceDrawSpan{
                    is_toggleable_sub ? tex_idx : eff_tex_idx,
                    pvs_first,
                    static_cast<u32>(world.pvs.face_indices.size()) - pvs_first,
                    texture_sky[eff_tex_idx],
                    is_submodel || (blend_mode != 0u),
                    tex.alpha_masked || force_alpha_cutout,
                    blend_mode,
                    blend_alpha,
                    entity_center_yup,
                    submodel_index,
                    render_mode,
                    render_fx,
                    render_color
                };
            }
        }
    };

    if (!models.empty()) {
        // Model 0 is the main static worldspawn geometry
        process_face_range(models[0].firstface, models[0].numfaces, {0.0f, 0.0f, 0.0f}, false);

        // Brush submodels (*1..*N): record vertex spans & bounds for WorldSimulation
        for (std::size_t m = 1; m < models.size(); ++m) {
            const u32 mid = static_cast<u32>(m);
            Vec3 org = models[m].origin;
            if (const auto it = submodel_origins.find(mid); it != submodel_origins.end()) {
                org.x += it->second.x;
                org.y += it->second.y;
                org.z += it->second.z;
            }
            SubmodelRenderInfo sri{};
            if (const auto rit = submodel_render.find(mid); rit != submodel_render.end()) {
                sri = rit->second;
            }
            const Vec3 center_g{
                (models[m].mins.x + models[m].maxs.x) * 0.5f + org.x,
                (models[m].mins.y + models[m].maxs.y) * 0.5f + org.y,
                (models[m].mins.z + models[m].maxs.z) * 0.5f + org.z
            };
            const Vec3 center_y = goldsrc_to_yup(center_g);
            const u32 first_v = static_cast<u32>(world.vertices.size());
            if (!submodel_hidden[mid] && (sri.alpha > 0.001f || sri.start_invisible)) {
                process_face_range(
                    models[m].firstface,
                    models[m].numfaces,
                    org,
                    true,
                    sri.blend_mode,
                    sri.alpha,
                    sri.alpha_cutout,
                    center_y,
                    mid,
                    sri.render_mode,
                    sri.render_fx,
                    sri.render_color
                );
            }
            const u32 v_count = static_cast<u32>(world.vertices.size()) - first_v;
            world.submodels.push_back(BspSubmodelSpan{
                mid,
                first_v,
                v_count,
                org,
                models[m].mins,
                models[m].maxs,
                sri.blend_mode,
                sri.alpha,
                sri.start_invisible,
                sri.render_mode,
                sri.render_fx,
                sri.render_color
            });
        }

        if (!found_spawn) {
            const Vec3 center_g{
                (models[0].mins.x + models[0].maxs.x) * 0.5f,
                (models[0].mins.y + models[0].maxs.y) * 0.5f,
                (models[0].mins.z + models[0].maxs.z) * 0.5f
            };
            world.spawn_position = goldsrc_to_yup(center_g);
        }
    } else {
        // Fallback for synthetic/minimal BSPs with no models lump
        process_face_range(0, static_cast<i32>(faces.size()), {0.0f, 0.0f, 0.0f}, false);
    }

    // 5. Flatten per-texture opaque buckets + cutout buckets + translucent buckets into contiguous draw batches
    for (u32 ti = 0; ti < static_cast<u32>(indices_by_texture.size()); ++ti) {
        const auto& bucket = indices_by_texture[ti];
        if (!bucket.empty()) {
            BspDrawBatch batch{};
            batch.texture_index = ti;
            batch.first_index = static_cast<u32>(world.indices.size());
            batch.index_count = static_cast<u32>(bucket.size());
            batch.alpha_masked = world.textures[ti].alpha_masked;
            batch.is_sky = texture_sky[ti];
            batch.blend_mode = 0u;
            batch.alpha = 1.0f;
            world.indices.insert(world.indices.end(), bucket.begin(), bucket.end());
            world.batches.push_back(batch);
        }
        const auto& cutout_bucket = alpha_cutout_indices_by_texture[ti];
        if (!cutout_bucket.empty()) {
            BspDrawBatch batch{};
            batch.texture_index = ti;
            batch.first_index = static_cast<u32>(world.indices.size());
            batch.index_count = static_cast<u32>(cutout_bucket.size());
            batch.alpha_masked = true;
            batch.is_sky = texture_sky[ti];
            batch.blend_mode = 0u;
            batch.alpha = 1.0f;
            world.indices.insert(world.indices.end(), cutout_bucket.begin(), cutout_bucket.end());
            world.batches.push_back(batch);
        }
    }
    for (const auto& sb : toggleable_submodel_buckets) {
        if (sb.indices.empty()) continue;
        BspDrawBatch batch{};
        batch.texture_index = sb.texture_index;
        batch.first_index = static_cast<u32>(world.indices.size());
        batch.index_count = static_cast<u32>(sb.indices.size());
        batch.alpha_masked = sb.alpha_masked;
        batch.is_sky = false;
        batch.blend_mode = 0u;
        batch.alpha = 1.0f;
        batch.submodel_index = sb.submodel_index;
        world.indices.insert(world.indices.end(), sb.indices.begin(), sb.indices.end());
        world.batches.push_back(batch);
    }
    for (const auto& tb : translucent_buckets) {
        if (tb.indices.empty()) continue;
        BspDrawBatch batch{};
        batch.texture_index = tb.texture_index;
        batch.first_index = static_cast<u32>(world.indices.size());
        batch.index_count = static_cast<u32>(tb.indices.size());
        batch.alpha_masked = false;
        batch.is_sky = false;
        batch.blend_mode = tb.blend_mode;
        batch.alpha = tb.alpha;
        batch.center_yup = tb.center_yup;
        batch.submodel_index = tb.submodel_index;
        batch.render_mode = tb.render_mode;
        batch.render_fx = tb.render_fx;
        batch.render_color = tb.render_color;
        world.indices.insert(world.indices.end(), tb.indices.begin(), tb.indices.end());
        world.batches.push_back(batch);
    }

    world.pvs.texture_count = static_cast<u32>(world.textures.size());
    world.lightmap_width = lm_packer.width();
    world.lightmap_height = lm_packer.height();
    world.lightmap_rgba8 = lm_packer.take_rgba8();

    // Normalize packed lightmap atlas texel coordinates against final dynamic atlas dimensions
    const f32 final_inv_lm_w = 1.0f / static_cast<f32>(std::max<u32>(world.lightmap_width, 1u));
    const f32 final_inv_lm_h = 1.0f / static_cast<f32>(std::max<u32>(world.lightmap_height, 1u));
    for (auto& v : world.vertices) {
        v.lm_uv[0] *= final_inv_lm_w;
        v.lm_uv[1] *= final_inv_lm_h;
    }

    return world;
}

} // namespace gsr::formats
