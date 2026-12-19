#pragma once

#include "gsr/runtime/engine.hpp"
#include "gsr/core/log.hpp"
#include "gsr/formats/tga.hpp"
#include "gsr/formats/wad3.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::runtime::engine_detail {

inline Result<std::vector<u8>> read_host_file(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return Error{"Could not open file: " + path.string()};
    }
    const auto sz = stream.tellg();
    if (sz < 0) {
        return Error{"Could not determine size of file: " + path.string()};
    }
    std::vector<u8> data(static_cast<std::size_t>(sz));
    stream.seekg(0, std::ios::beg);
    if (!data.empty() && !stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()))) {
        return Error{"Failed reading file: " + path.string()};
    }
    return data;
}

inline std::string normalize_rel_key(std::string_view path) {
    std::string out = formats::to_lower_ascii(path);
    std::replace(out.begin(), out.end(), '\\', '/');
    while (!out.empty() && out.front() == '/') out.erase(out.begin());
    return out;
}

// Case-insensitive relative path resolution inside a host directory (fixes mixed-case assets on Linux/Android).
inline std::filesystem::path resolve_case_insensitive_in_dir(
    const std::filesystem::path& root,
    std::string_view rel_path
) {
    if (root.empty() || rel_path.empty()) {
        return {};
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec) || ec) {
        return {};
    }

    const std::filesystem::path exact = root / std::filesystem::path(rel_path);
    if (std::filesystem::is_regular_file(exact, ec) && !ec) {
        return exact;
    }

    const std::string norm = normalize_rel_key(rel_path);
    if (norm.empty()) {
        return {};
    }
    const std::filesystem::path lower_cand = root / std::filesystem::path(norm);
    if (std::filesystem::is_regular_file(lower_cand, ec) && !ec) {
        return lower_cand;
    }

    std::filesystem::path cur = root;
    std::size_t pos = 0;
    while (pos < norm.size()) {
        const std::size_t slash = norm.find('/', pos);
        const bool is_last = (slash == std::string::npos);
        const std::string seg = is_last ? norm.substr(pos) : norm.substr(pos, slash - pos);
        pos = is_last ? norm.size() : (slash + 1u);
        if (seg.empty() || seg == ".") {
            continue;
        }
        if (seg == "..") {
            return {};
        }

        const auto direct = cur / seg;
        ec.clear();
        if (is_last ? (std::filesystem::is_regular_file(direct, ec) && !ec)
                    : (std::filesystem::is_directory(direct, ec) && !ec)) {
            cur = direct;
            continue;
        }

        ec.clear();
        if (!std::filesystem::is_directory(cur, ec) || ec) {
            return {};
        }
        bool matched = false;
        for (std::filesystem::directory_iterator dit(
                 cur, std::filesystem::directory_options::skip_permission_denied, ec),
             dend;
             !ec && dit != dend; dit.increment(ec)) {
            std::error_code entry_ec;
            const bool type_ok = is_last ? dit->is_regular_file(entry_ec) : dit->is_directory(entry_ec);
            if (entry_ec || !type_ok) {
                continue;
            }
            if (formats::to_lower_ascii(dit->path().filename().string()) == seg) {
                cur = dit->path();
                matched = true;
                break;
            }
        }
        if (!matched) {
            return {};
        }
    }

    ec.clear();
    return (std::filesystem::is_regular_file(cur, ec) && !ec) ? cur : std::filesystem::path{};
}

inline void decode_wad_bytes_into(
    std::span<const u8> wad_bytes,
    std::string_view label,
    std::unordered_map<std::string, formats::DecodedTexture>& out_textures
) {
    auto tex_res = formats::decode_wad3_textures(wad_bytes);
    if (!tex_res) return;

    std::size_t added = 0;
    for (auto& tex : tex_res.value()) {
        const std::string key = formats::to_lower_ascii(tex.name);
        if (!key.empty() && out_textures.find(key) == out_textures.end()) {
            out_textures.emplace(key, std::move(tex));
            ++added;
        }
    }
    if (added > 0u) {
        core::log_info("WAD3", "Loaded " + std::to_string(added) + " textures from " + std::string(label));
    }
}

inline void scan_wads_in_vfs(
    const core::Vfs& vfs,
    std::unordered_map<std::string, formats::DecodedTexture>& out_textures
) {
    auto wads = vfs.list_files({}, ".wad", false);
    // Load mod-specific WADs before base halflife.wad so mod overrides win.
    std::stable_sort(wads.begin(), wads.end(), [](const std::string& a, const std::string& b) {
        const bool a_hl = (a == "halflife.wad");
        const bool b_hl = (b == "halflife.wad");
        if (a_hl != b_hl) return !a_hl;
        return a < b;
    });
    for (const auto& wad_name : wads) {
        auto bytes_res = vfs.read_file(wad_name);
        if (!bytes_res) continue;
        decode_wad_bytes_into(bytes_res.value(), wad_name, out_textures);
    }
}

inline void scan_wads_in_directory(
    const std::filesystem::path& dir,
    std::unordered_map<std::string, formats::DecodedTexture>& out_textures
) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec) || ec) {
        return;
    }

    std::filesystem::directory_iterator it(
        dir,
        std::filesystem::directory_options::skip_permission_denied,
        ec
    );
    const std::filesystem::directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        const auto& entry = *it;
        std::error_code entry_ec;
        if (!entry.is_regular_file(entry_ec) || entry_ec) continue;
        const std::string ext = formats::to_lower_ascii(entry.path().extension().string());
        if (ext != ".wad") continue;

        auto bytes_res = read_host_file(entry.path());
        if (!bytes_res) continue;

        decode_wad_bytes_into(bytes_res.value(), entry.path().filename().string(), out_textures);
    }
}

inline std::optional<std::vector<u8>> load_asset_bytes(
    const std::string& relative_path,
    const std::vector<std::filesystem::path>& dirs,
    const std::unordered_map<std::string, std::vector<u8>>& mem_assets,
    const core::Vfs* vfs = nullptr
) {
    const std::string key = normalize_rel_key(relative_path);
    if (key.empty()) {
        return std::nullopt;
    }
    if (const auto it = mem_assets.find(key); it != mem_assets.end()) {
        return it->second;
    }
    if (vfs != nullptr) {
        if (auto vfs_res = vfs->read_file(key); vfs_res) {
            return std::move(vfs_res).value();
        }
    }

    for (const auto& dir : dirs) {
        const auto candidate = resolve_case_insensitive_in_dir(dir, key);
        if (!candidate.empty()) {
            auto r = read_host_file(candidate);
            if (r) return std::move(r).value();
        }
    }
    return std::nullopt;
}

// Generates a crisp procedural 6-sided Black Mesa canyon/desert skybox when no external TGA exists.
inline std::array<formats::TgaImage, 6> generate_procedural_desert_skybox() {
    constexpr u32 kSize = 128;
    std::array<formats::TgaImage, 6> faces{};

    auto sample_sky = [](Vec3 dir) -> Vec3 {
        const f32 len = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
        const Vec3 d{dir.x / len, dir.y / len, dir.z / len};

        const f32 up = std::clamp(d.y, -1.0f, 1.0f);
        const Vec3 zenith{0.16f, 0.30f, 0.56f};
        const Vec3 horizon{0.84f, 0.62f, 0.42f};
        const Vec3 ground{0.34f, 0.25f, 0.19f};

        Vec3 col{};
        if (up >= 0.0f) {
            const f32 t = std::pow(up, 0.58f);
            col = {
                horizon.x + (zenith.x - horizon.x) * t,
                horizon.y + (zenith.y - horizon.y) * t,
                horizon.z + (zenith.z - horizon.z) * t
            };
            // Subtle high-altitude clouds
            const f32 cloud = std::sin(d.x * 7.5f + d.z * 4.2f) * std::cos(d.z * 6.0f - d.x * 3.1f);
            const f32 cloud_mask = std::clamp((cloud - 0.18f) * 1.4f, 0.0f, 1.0f) * std::clamp(up * 2.5f, 0.0f, 1.0f);
            col.x += (0.95f - col.x) * cloud_mask * 0.28f;
            col.y += (0.88f - col.y) * cloud_mask * 0.28f;
            col.z += (0.80f - col.z) * cloud_mask * 0.28f;

            // Desert sun glow
            const Vec3 sun{0.58f, 0.34f, -0.74f};
            const f32 sdot = std::max(0.0f, d.x * sun.x + d.y * sun.y + d.z * sun.z);
            const f32 glow = std::pow(sdot, 18.0f) * 0.65f + std::pow(sdot, 180.0f) * 1.1f;
            col.x = std::min(1.0f, col.x + glow * 1.0f);
            col.y = std::min(1.0f, col.y + glow * 0.82f);
            col.z = std::min(1.0f, col.z + glow * 0.52f);
        } else {
            const f32 t = std::clamp(-up * 4.0f, 0.0f, 1.0f);
            col = {
                horizon.x + (ground.x - horizon.x) * t,
                horizon.y + (ground.y - horizon.y) * t,
                horizon.z + (ground.z - horizon.z) * t
            };
        }

        // Distant mesa canyon silhouette along horizon
        const f32 angle = std::atan2(d.z, d.x);
        const f32 mesa_h = 0.055f + 0.032f * std::sin(angle * 3.0f) + 0.018f * std::cos(angle * 7.0f + 1.2f);
        if (up < mesa_h && up > -0.15f) {
            col = {0.26f, 0.18f, 0.14f};
        }
        return col;
    };

    // Match build_skybox_vertices face order: 0:+X, 1:-X, 2:+Y, 3:-Y, 4:-Z, 5:+Z
    for (u32 f = 0; f < 6u; ++f) {
        faces[f].width = kSize;
        faces[f].height = kSize;
        faces[f].rgba8.resize(static_cast<std::size_t>(kSize) * kSize * 4u);

        for (u32 y = 0; y < kSize; ++y) {
            const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSize);
            const f32 ny = 1.0f - 2.0f * v; // top=+1, bottom=-1
            for (u32 x = 0; x < kSize; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSize);
                const f32 nx = 2.0f * u - 1.0f; // left=-1, right=+1
                Vec3 dir{};
                switch (f) {
                    case 0: dir = { 1.0f, ny, nx};  break; // +X (rt)
                    case 1: dir = {-1.0f, ny, -nx}; break; // -X (lf)
                    case 2: dir = { nx,  1.0f, ny}; break; // +Y (up)
                    case 3: dir = { nx, -1.0f, -ny}; break; // -Y (dn)
                    case 4: dir = { nx,  ny, -1.0f}; break; // -Z (ft)
                    default: dir = {-nx, ny,  1.0f}; break; // +Z (bk)
                }
                const Vec3 rgb = sample_sky(dir);
                const std::size_t idx = (static_cast<std::size_t>(y) * kSize + x) * 4u;
                faces[f].rgba8[idx + 0] = static_cast<u8>(std::clamp(rgb.x * 255.0f, 0.0f, 255.0f));
                faces[f].rgba8[idx + 1] = static_cast<u8>(std::clamp(rgb.y * 255.0f, 0.0f, 255.0f));
                faces[f].rgba8[idx + 2] = static_cast<u8>(std::clamp(rgb.z * 255.0f, 0.0f, 255.0f));
                faces[f].rgba8[idx + 3] = 255u;
            }
        }
    }
    return faces;
}

inline formats::DecodedTexture generate_glow_sprite_texture() {
    constexpr u32 kS = 64;
    formats::DecodedTexture tex{};
    tex.name = "gsr_glow";
    tex.width = kS;
    tex.height = kS;
    tex.rgba8.resize(static_cast<std::size_t>(kS) * kS * 4u);

    for (u32 y = 0; y < kS; ++y) {
        for (u32 x = 0; x < kS; ++x) {
            const f32 dx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kS) * 2.0f - 1.0f;
            const f32 dy = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kS) * 2.0f - 1.0f;
            const f32 r = std::sqrt(dx * dx + dy * dy);
            const f32 glow = std::pow(std::clamp(1.0f - r, 0.0f, 1.0f), 2.4f);
            const std::size_t idx = (static_cast<std::size_t>(y) * kS + x) * 4u;
            tex.rgba8[idx + 0] = static_cast<u8>(std::clamp(glow * 255.0f, 0.0f, 255.0f));
            tex.rgba8[idx + 1] = static_cast<u8>(std::clamp(glow * 210.0f, 0.0f, 255.0f));
            tex.rgba8[idx + 2] = static_cast<u8>(std::clamp(glow * 140.0f, 0.0f, 255.0f));
            tex.rgba8[idx + 3] = static_cast<u8>(std::clamp(glow * 235.0f, 0.0f, 255.0f));
        }
    }
    return tex;
}

inline std::string normalize_sound_clip_path(std::string_view clip_path) {
    std::string norm;
    norm.reserve(clip_path.size());
    for (char c : clip_path) {
        if (c == '\\') norm.push_back('/');
        else norm.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    while (!norm.empty() && (norm.front() == '/' || norm.front() == '*' || norm.front() == '!' || norm.front() == '#')) {
        norm.erase(norm.begin());
    }
    if (norm.rfind("sound/", 0u) == 0u) {
        norm.erase(0u, 6u);
    }
    return norm;
}

inline int cs_weapon_buy_category(const world::DynamicWeaponDef& d) noexcept {
    if (d.hud_slot == 2) return 1; // Pistols
    if (d.classname == "weapon_m3" || d.classname == "weapon_xm1014") return 2; // Shotguns
    if (d.classname == "weapon_mp5navy" || d.classname == "weapon_tmp" ||
        d.classname == "weapon_mac10" || d.classname == "weapon_p90" ||
        d.classname == "weapon_ump45") return 3; // SMG
    if (d.classname == "weapon_m249") return 5; // Machine Guns
    if (d.classname == "weapon_shield") return 8; // CT Tactical Shield (Equipment)
    if (d.hud_slot == 1) return 4; // Rifles
    return 8; // Equipment / Grenades
}

inline std::string sanitize_hd_texture_stem(std::string_view name) {
    while (!name.empty() && std::isspace(static_cast<unsigned char>(name.front()))) name.remove_prefix(1);
    while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.remove_suffix(1);
    std::string out;
    out.reserve(name.size());
    for (char ch : name) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        if (uc < 32u) continue;
        if (ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?' ||
            ch == '"' || ch == '<' || ch == '>' || ch == '|') {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(std::tolower(uc)));
        }
    }
    while (!out.empty() && out.front() == '.') out.erase(out.begin());
    while (!out.empty() && out.back() == '.') out.pop_back();
    return out;
}

inline u32 apply_hd_world_texture_overrides(
    const core::Vfs& vfs,
    std::vector<formats::DecodedTexture>& textures
) {
    u32 upgraded = 0u;
    for (auto& tex : textures) {
        const std::string stem = sanitize_hd_texture_stem(tex.name);
        if (stem.empty()) continue;
        const std::string vpath = "textures/" + stem + ".tga";
        if (!vfs.exists(vpath)) continue;
        auto raw = vfs.read_file(vpath);
        if (!raw || raw.value().empty()) continue;
        auto decoded = formats::decode_tga(raw.value());
        if (!decoded || decoded.value().rgba8.empty()) continue;
        auto& img = decoded.value();
        tex.width = img.width;
        tex.height = img.height;
        tex.rgba8 = std::move(img.rgba8);
        ++upgraded;
    }
    if (upgraded > 0u) {
        core::log_info(
            "HDPack",
            "Upgraded " + std::to_string(upgraded) + " / " + std::to_string(textures.size()) +
            " world textures from TrueColor HD pack"
        );
    }
    return upgraded;
}

inline u32 apply_hd_mdl_texture_overrides(
    const core::Vfs& vfs,
    std::string_view model_rel_path,
    formats::Mdl10Model& mdl
) {
    std::string mdl_stem = normalize_rel_key(model_rel_path);
    if (mdl_stem.size() > 4u && mdl_stem.ends_with(".mdl")) {
        mdl_stem.resize(mdl_stem.size() - 4u);
    }
    if (mdl_stem.empty()) return 0u;
    u32 upgraded = 0u;
    for (std::size_t i = 0u; i < mdl.textures.size(); ++i) {
        auto& tex = mdl.textures[i];
        std::string skin_name = tex.name;
        if (const std::size_t slash = skin_name.find_last_of("/\\"); slash != std::string::npos) {
            skin_name = skin_name.substr(slash + 1u);
        }
        if (const std::size_t dot = skin_name.find_last_of('.'); dot != std::string::npos) {
            skin_name.resize(dot);
        }
        const std::string skin_stem = skin_name.empty()
            ? ("skin_" + std::to_string(i))
            : sanitize_hd_texture_stem(skin_name);
        if (skin_stem.empty()) continue;
        const std::string vpath = mdl_stem + "/" + skin_stem + ".tga";
        if (!vfs.exists(vpath)) continue;
        auto raw = vfs.read_file(vpath);
        if (!raw || raw.value().empty()) continue;
        auto decoded = formats::decode_tga(raw.value());
        if (!decoded || decoded.value().rgba8.empty()) continue;
        auto& img = decoded.value();
        tex.width = img.width;
        tex.height = img.height;
        tex.rgba8 = std::move(img.rgba8);
        ++upgraded;
    }
    return upgraded;
}

} // namespace gsr::runtime::engine_detail
