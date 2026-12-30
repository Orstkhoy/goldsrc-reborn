#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/spr.hpp"
#include "gsr/formats/tga.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gsr::formats {

struct VguiColor {
    f32 r = 1.0f;
    f32 g = 1.0f;
    f32 b = 1.0f;
    f32 a = 1.0f;
};

struct VguiScheme {
    bool is_cstrike = false;
    VguiColor window_bg{};
    VguiColor title_bg{};
    VguiColor panel_bg{};
    VguiColor border_bright{};
    VguiColor border_dark{};
    VguiColor button_bg{};
    VguiColor button_hover{};
    VguiColor text_normal{};
    VguiColor text_bright{};
    VguiColor text_dim{};
    VguiColor accent{};
    VguiColor hud_primary{};
    VguiColor hud_critical{};
    VguiColor hud_money{};
};

struct GameMenuEntry {
    std::string label;
    std::string command;
    bool only_in_game = false;
    bool not_in_game = false;
    bool only_multi = false;
    bool not_multi = false;
};

struct BackgroundTileRef {
    std::string path;
    bool scaled = false;
    u32 x = 0;
    u32 y = 0;
    u32 target_width = 0;
    u32 target_height = 0;
};

struct StitchedImage {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba8;
};

struct HudSpriteRect {
    std::string name;
    i32 resolution = 640;
    std::string sprite_file;
    i32 x = 0;
    i32 y = 0;
    i32 width = 0;
    i32 height = 0;
};

struct HudSpriteAtlasEntry {
    std::string name;
    f32 u0 = 0.0f;
    f32 v0 = 0.0f;
    f32 u1 = 0.0f;
    f32 v1 = 0.0f;
    i32 width = 0;
    i32 height = 0;
    bool additive = true;
    // Where the lines of a crosshair or scope cross, in pixels of the sprite. The middle of the sprite if it has no lines.
    f32 center_x = 0.0f;
    f32 center_y = 0.0f;
};

struct HudSpriteAtlas {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba8;
    std::vector<HudSpriteAtlasEntry> entries;

    [[nodiscard]] const HudSpriteAtlasEntry* find(std::string_view name) const noexcept {
        for (const auto& entry : entries) {
            if (entry.name == name) {
                return &entry;
            }
        }
        auto lower_eq = [](std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i) {
                unsigned char ca = static_cast<unsigned char>(a[i]);
                unsigned char cb = static_cast<unsigned char>(b[i]);
                if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
                if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
                if (ca != cb) return false;
            }
            return true;
        };
        for (const auto& entry : entries) {
            if (lower_eq(entry.name, name)) {
                return &entry;
            }
        }
        return nullptr;
    }
};

namespace detail {

inline constexpr std::size_t kMaxVguiTextBytes = 512u * 1024u;
inline constexpr u32 kMaxVguiCanvasDim = 2048u;
inline constexpr u32 kMaxVguiAtlasDim = 2048u;
inline constexpr u32 kAtlasPaddingPx = 1u;

[[nodiscard]] inline char vgui_ascii_lower(char c) noexcept {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

[[nodiscard]] inline std::string vgui_to_lower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (const char c : sv) {
        out.push_back(vgui_ascii_lower(c));
    }
    return out;
}

} // namespace detail

[[nodiscard]] VguiScheme default_vgui_scheme(bool is_cstrike) noexcept;
[[nodiscard]] VguiScheme parse_client_scheme_res(std::string_view text, bool is_cstrike = false);
[[nodiscard]] std::string localize_vgui_token(std::string_view token);
[[nodiscard]] std::vector<GameMenuEntry> parse_game_menu_res(std::string_view text);
[[nodiscard]] std::vector<GameMenuEntry> default_game_menu_entries(bool is_cstrike);
// `notsingle` and `notmulti` only hide an entry during such a game. The main menu shows both kinds.
[[nodiscard]] bool is_game_menu_entry_shown(const GameMenuEntry& entry, bool in_game, bool in_multiplayer) noexcept;
[[nodiscard]] std::vector<BackgroundTileRef> parse_background_layout(std::string_view text);
[[nodiscard]] std::vector<HudSpriteRect> parse_hud_sprite_defs(std::string_view hud_txt);

template <typename TileLoader>
[[nodiscard]] inline Result<StitchedImage> stitch_background_tiles(
    std::span<const BackgroundTileRef> tiles,
    TileLoader&& load_bytes
) {
    struct DecodedTile {
        u32 x = 0;
        u32 y = 0;
        TgaImage img;
    };

    std::vector<DecodedTile> decoded;
    decoded.reserve(tiles.size());

    u32 canvas_w = 0;
    u32 canvas_h = 0;
    u32 declared_w = 0;
    u32 declared_h = 0;

    for (const auto& ref : tiles) {
        if (declared_w == 0u && declared_h == 0u && ref.target_width > 0u && ref.target_height > 0u) {
            declared_w = std::min(ref.target_width, detail::kMaxVguiCanvasDim);
            declared_h = std::min(ref.target_height, detail::kMaxVguiCanvasDim);
        }
        const std::vector<u8> bytes = load_bytes(ref.path);
        if (bytes.empty()) {
            continue;
        }
        auto tga_res = decode_tga(std::span<const u8>(bytes.data(), bytes.size()));
        if (!tga_res) {
            continue;
        }
        TgaImage img = std::move(tga_res).value();
        if (img.width == 0u || img.height == 0u) {
            continue;
        }

        const u64 right = static_cast<u64>(ref.x) + static_cast<u64>(img.width);
        const u64 bottom = static_cast<u64>(ref.y) + static_cast<u64>(img.height);
        const u32 clamped_right = static_cast<u32>(std::min<u64>(right, detail::kMaxVguiCanvasDim));
        const u32 clamped_bottom = static_cast<u32>(std::min<u64>(bottom, detail::kMaxVguiCanvasDim));
        canvas_w = std::max(canvas_w, clamped_right);
        canvas_h = std::max(canvas_h, clamped_bottom);

        decoded.push_back(DecodedTile{ref.x, ref.y, std::move(img)});
    }

    if (declared_w > 0u && declared_h > 0u) {
        canvas_w = std::min(canvas_w, declared_w);
        canvas_h = std::min(canvas_h, declared_h);
    }

    if (decoded.empty() || canvas_w == 0u || canvas_h == 0u) {
        return Error{"No background TGA tiles could be decoded"};
    }

    StitchedImage out{};
    out.width = canvas_w;
    out.height = canvas_h;
    const std::size_t pixel_count = static_cast<std::size_t>(canvas_w) * static_cast<std::size_t>(canvas_h);
    out.rgba8.assign(pixel_count * 4u, 0u);
    for (std::size_t i = 0; i < pixel_count; ++i) {
        out.rgba8[i * 4u + 3u] = 255u;
    }

    for (const auto& tile : decoded) {
        if (tile.x >= canvas_w || tile.y >= canvas_h) {
            continue;
        }
        const u32 copy_w = std::min(tile.img.width, canvas_w - tile.x);
        const u32 copy_h = std::min(tile.img.height, canvas_h - tile.y);
        for (u32 row = 0; row < copy_h; ++row) {
            const std::size_t src_off = static_cast<std::size_t>(row) * static_cast<std::size_t>(tile.img.width) * 4u;
            const std::size_t dst_off =
                (static_cast<std::size_t>(tile.y + row) * static_cast<std::size_t>(canvas_w) +
                 static_cast<std::size_t>(tile.x)) * 4u;
            const std::size_t row_bytes = static_cast<std::size_t>(copy_w) * 4u;
            std::copy_n(tile.img.rgba8.data() + src_off, row_bytes, out.rgba8.data() + dst_off);
        }
    }

    return out;
}

namespace detail {

// The row (or column) with the most visible pixels, if it is long enough to be a line. Of several, the one nearest to the
// middle. `counts` has the number of visible pixels in every row, and `length` is how many a full row has.
[[nodiscard]] inline f32 find_line_center(const std::vector<u32>& counts, u32 length) {
    const f32 middle = static_cast<f32>(counts.size()) * 0.5f;
    const u32 most = counts.empty() ? 0u : *std::max_element(counts.begin(), counts.end());
    if (most * 2u < length) return middle;
    f32 best = middle;
    f32 best_off = static_cast<f32>(counts.size());
    for (std::size_t i = 0; i < counts.size();) {
        std::size_t end = i;
        while (end < counts.size() && counts[end] == most) ++end;
        if (end > i) {
            const f32 center = static_cast<f32>(i + end) * 0.5f;
            const f32 off = center > middle ? center - middle : middle - center;
            if (off < best_off) {
                best = center;
                best_off = off;
            }
        }
        i = end + 1u;
    }
    return best;
}

} // namespace detail

template <typename SpriteLoader>
[[nodiscard]] inline Result<HudSpriteAtlas> build_hud_sprite_atlas(
    std::span<const HudSpriteRect> defs,
    SpriteLoader&& load_spr_bytes
) {
    if (defs.empty()) {
        return Error{"No HUD sprite definitions provided"};
    }

    // Group candidate resolutions per sprite name (prefer 640, fallback to 320 / others if 640 sheet missing).
    auto res_priority = [](i32 res) noexcept -> i32 {
        if (res == 640) return 3;
        if (res > 640)  return 2;
        if (res == 320) return 1;
        return 0;
    };

    struct SpriteGroup {
        std::vector<HudSpriteRect> candidates;
    };
    std::vector<SpriteGroup> groups;
    std::unordered_map<std::string, std::size_t> name_to_group;
    groups.reserve(defs.size());

    for (const auto& def : defs) {
        if (def.name.empty() || def.sprite_file.empty() || def.width <= 0 || def.height <= 0) {
            continue;
        }
        const std::string key_lower = detail::vgui_to_lower(def.name);
        const auto it = name_to_group.find(key_lower);
        if (it == name_to_group.end()) {
            name_to_group.emplace(key_lower, groups.size());
            groups.push_back(SpriteGroup{{def}});
        } else {
            groups[it->second].candidates.push_back(def);
        }
    }

    if (groups.empty()) {
        return Error{"No valid HUD sprite definitions to pack"};
    }

    for (auto& g : groups) {
        std::stable_sort(g.candidates.begin(), g.candidates.end(), [&](const HudSpriteRect& a, const HudSpriteRect& b) {
            return res_priority(a.resolution) > res_priority(b.resolution);
        });
    }

    struct LoadedSheet {
        std::string key_lower;
        SprFrame frame;
        SprTexFormat tex_format = SprTexFormat::Additive;
        bool additive = true;
        u32 atlas_x = 0;
        u32 atlas_y = 0;
        bool placed = false;
    };

    std::vector<LoadedSheet> sheets;
    std::unordered_map<std::string, std::size_t> sheet_lookup;

    auto ensure_sheet_loaded = [&](const std::string& sprite_file) -> std::size_t {
        const std::string key_lower = detail::vgui_to_lower(sprite_file);
        if (const auto it = sheet_lookup.find(key_lower); it != sheet_lookup.end()) {
            return it->second;
        }

        const std::string spr_path = "sprites/" + sprite_file + ".spr";
        const std::vector<u8> bytes = load_spr_bytes(spr_path);
        if (bytes.empty()) {
            sheet_lookup.emplace(key_lower, static_cast<std::size_t>(-1));
            return static_cast<std::size_t>(-1);
        }
        auto spr_res = parse_spr2(std::span<const u8>(bytes.data(), bytes.size()));
        if (!spr_res || spr_res.value().frames.empty()) {
            sheet_lookup.emplace(key_lower, static_cast<std::size_t>(-1));
            return static_cast<std::size_t>(-1);
        }

        SprModel model = std::move(spr_res).value();
        SprFrame frame = std::move(model.frames[0]);
        if (frame.width == 0u || frame.height == 0u ||
            frame.width + detail::kAtlasPaddingPx * 2u > detail::kMaxVguiAtlasDim ||
            frame.height + detail::kAtlasPaddingPx * 2u > detail::kMaxVguiAtlasDim) {
            sheet_lookup.emplace(key_lower, static_cast<std::size_t>(-1));
            return static_cast<std::size_t>(-1);
        }

        const bool is_additive =
            (model.tex_format == SprTexFormat::Additive || model.tex_format == SprTexFormat::IndexAlpha);

        const std::size_t idx = sheets.size();
        sheet_lookup.emplace(key_lower, idx);
        sheets.push_back(LoadedSheet{
            key_lower,
            std::move(frame),
            model.tex_format,
            is_additive,
            0u,
            0u,
            false
        });
        return idx;
    };

    // Pick highest-priority candidate per sprite whose SPR sheet actually decodes (640 -> 320 fallback)
    std::vector<HudSpriteRect> selected;
    selected.reserve(groups.size());
    for (const auto& g : groups) {
        for (const auto& cand : g.candidates) {
            if (ensure_sheet_loaded(cand.sprite_file) != static_cast<std::size_t>(-1)) {
                selected.push_back(cand);
                break;
            }
        }
    }

    if (sheets.empty()) {
        return Error{"No HUD SPR sheets could be decoded"};
    }

    // Sort sheet indices by height descending for efficient shelf packing.
    std::vector<std::size_t> order(sheets.size());
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (sheets[a].frame.height != sheets[b].frame.height) {
            return sheets[a].frame.height > sheets[b].frame.height;
        }
        return sheets[a].frame.width > sheets[b].frame.width;
    });

    // Choose smallest power-of-two atlas width (up to 2048) that fits all sheets within 2048 height.
    u32 atlas_w = detail::kMaxVguiAtlasDim;
    u32 atlas_h = 0u;

    auto try_pack = [&](u32 candidate_w, u32& out_h) -> bool {
        u32 cur_x = detail::kAtlasPaddingPx;
        u32 cur_y = detail::kAtlasPaddingPx;
        u32 shelf_h = 0u;
        bool all_fit = true;

        for (const std::size_t si : order) {
            auto& sh = sheets[si];
            sh.placed = false;
            const u32 w = sh.frame.width;
            const u32 h = sh.frame.height;

            if (cur_x + w + detail::kAtlasPaddingPx > candidate_w) {
                cur_x = detail::kAtlasPaddingPx;
                cur_y += shelf_h + detail::kAtlasPaddingPx;
                shelf_h = 0u;
            }
            if (cur_x + w + detail::kAtlasPaddingPx > candidate_w ||
                cur_y + h + detail::kAtlasPaddingPx > detail::kMaxVguiAtlasDim) {
                all_fit = false;
                continue;
            }
            sh.atlas_x = cur_x;
            sh.atlas_y = cur_y;
            sh.placed = true;
            cur_x += w + detail::kAtlasPaddingPx;
            shelf_h = std::max(shelf_h, h);
        }

        out_h = std::min(detail::kMaxVguiAtlasDim, cur_y + shelf_h + detail::kAtlasPaddingPx);
        return all_fit;
    };

    constexpr u32 kCandidateWidths[] = {256u, 512u, 1024u, 2048u};
    bool packed_all = false;
    for (const u32 cand_w : kCandidateWidths) {
        u32 h = 0u;
        if (try_pack(cand_w, h)) {
            atlas_w = cand_w;
            atlas_h = h;
            packed_all = true;
            break;
        }
    }
    if (!packed_all) {
        atlas_w = detail::kMaxVguiAtlasDim;
        (void)try_pack(atlas_w, atlas_h);
    }

    if (atlas_w == 0u || atlas_h == 0u) {
        return Error{"Failed to pack HUD sprites into atlas"};
    }

    // Round atlas height up to next power-of-two (clamped to 2048) for GPU friendliness.
    u32 pot_h = 64u;
    while (pot_h < atlas_h && pot_h < detail::kMaxVguiAtlasDim) {
        pot_h <<= 1u;
    }
    atlas_h = std::min(pot_h, detail::kMaxVguiAtlasDim);

    HudSpriteAtlas atlas{};
    atlas.width = atlas_w;
    atlas.height = atlas_h;
    atlas.rgba8.assign(static_cast<std::size_t>(atlas_w) * static_cast<std::size_t>(atlas_h) * 4u, 0u);

    for (const auto& sh : sheets) {
        if (!sh.placed) {
            continue;
        }
        const u32 fw = sh.frame.width;
        const u32 fh = sh.frame.height;
        for (u32 row = 0; row < fh; ++row) {
            for (u32 col = 0; col < fw; ++col) {
                const std::size_t src_i = (static_cast<std::size_t>(row) * static_cast<std::size_t>(fw) +
                                           static_cast<std::size_t>(col)) * 4u;
                const std::size_t dst_i =
                    (static_cast<std::size_t>(sh.atlas_y + row) * static_cast<std::size_t>(atlas_w) +
                     static_cast<std::size_t>(sh.atlas_x + col)) * 4u;

                u8 r = sh.frame.rgba8[src_i + 0u];
                u8 g = sh.frame.rgba8[src_i + 1u];
                u8 b = sh.frame.rgba8[src_i + 2u];
                u8 a = sh.frame.rgba8[src_i + 3u];

                if (sh.tex_format == SprTexFormat::IndexAlpha) {
                    if (a == 0u) {
                        r = 0u;
                        g = 0u;
                        b = 0u;
                    } else {
                        const u8 peak = std::max({r, g, b});
                        if (peak > 0u) {
                            r = static_cast<u8>((static_cast<u32>(r) * 255u) / static_cast<u32>(peak));
                            g = static_cast<u8>((static_cast<u32>(g) * 255u) / static_cast<u32>(peak));
                            b = static_cast<u8>((static_cast<u32>(b) * 255u) / static_cast<u32>(peak));
                        } else {
                            r = 255u;
                            g = 255u;
                            b = 255u;
                        }
                    }
                } else if (sh.additive) {
                    const u8 peak = std::max({r, g, b});
                    a = peak;
                    if (peak == 0u) {
                        r = 0u;
                        g = 0u;
                        b = 0u;
                    } else {
                        r = static_cast<u8>((static_cast<u32>(r) * 255u) / static_cast<u32>(peak));
                        g = static_cast<u8>((static_cast<u32>(g) * 255u) / static_cast<u32>(peak));
                        b = static_cast<u8>((static_cast<u32>(b) * 255u) / static_cast<u32>(peak));
                    }
                }

                atlas.rgba8[dst_i + 0u] = r;
                atlas.rgba8[dst_i + 1u] = g;
                atlas.rgba8[dst_i + 2u] = b;
                atlas.rgba8[dst_i + 3u] = a;
            }
        }
    }

    const f32 inv_w = 1.0f / static_cast<f32>(atlas_w);
    const f32 inv_h = 1.0f / static_cast<f32>(atlas_h);

    atlas.entries.reserve(selected.size());
    for (const auto& def : selected) {
        const auto it = sheet_lookup.find(detail::vgui_to_lower(def.sprite_file));
        if (it == sheet_lookup.end() || it->second == static_cast<std::size_t>(-1)) {
            continue;
        }
        const auto& sh = sheets[it->second];
        if (!sh.placed) {
            continue;
        }

        const u32 rx = std::min(static_cast<u32>(def.x), sh.frame.width);
        const u32 ry = std::min(static_cast<u32>(def.y), sh.frame.height);
        const u32 rw = std::min(static_cast<u32>(def.width), sh.frame.width - rx);
        const u32 rh = std::min(static_cast<u32>(def.height), sh.frame.height - ry);
        if (rw == 0u || rh == 0u) {
            continue;
        }

        HudSpriteAtlasEntry entry{};
        entry.name = def.name;
        entry.u0 = static_cast<f32>(sh.atlas_x + rx) * inv_w;
        entry.v0 = static_cast<f32>(sh.atlas_y + ry) * inv_h;
        entry.u1 = static_cast<f32>(sh.atlas_x + rx + rw) * inv_w;
        entry.v1 = static_cast<f32>(sh.atlas_y + ry + rh) * inv_h;
        entry.width = static_cast<i32>(rw);
        entry.height = static_cast<i32>(rh);
        entry.additive = sh.additive;
        std::vector<u32> in_column(rw, 0u);
        std::vector<u32> in_row(rh, 0u);
        for (u32 y = 0; y < rh; ++y) {
            for (u32 x = 0; x < rw; ++x) {
                const std::size_t pixel = static_cast<std::size_t>(sh.atlas_y + ry + y) * atlas_w + sh.atlas_x + rx + x;
                if (atlas.rgba8[pixel * 4u + 3u] == 0u) continue;
                ++in_column[x];
                ++in_row[y];
            }
        }
        entry.center_x = detail::find_line_center(in_column, rh);
        entry.center_y = detail::find_line_center(in_row, rw);
        atlas.entries.push_back(std::move(entry));
    }

    if (atlas.entries.empty()) {
        return Error{"No HUD sprite entries matched decoded sheets"};
    }

    return atlas;
}

} // namespace gsr::formats
