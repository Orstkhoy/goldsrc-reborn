#pragma once

#include "gsr/core/types.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace gsr::formats {

// -----------------------------------------------------------------------------
// 1. GoldSrc `sound/materials.txt` Surface Material Lookup (`PM_FindTextureType`)
// -----------------------------------------------------------------------------
inline constexpr char kCharTexConcrete = 'C';
inline constexpr char kCharTexMetal    = 'M';
inline constexpr char kCharTexDirt     = 'D';
inline constexpr char kCharTexVent     = 'V';
inline constexpr char kCharTexGrate    = 'G';
inline constexpr char kCharTexTile     = 'T';
inline constexpr char kCharTexSlosh    = 'S';
inline constexpr char kCharTexWood     = 'W';
inline constexpr char kCharTexComputer = 'P';
inline constexpr char kCharTexGlass    = 'Y';
inline constexpr char kCharTexFlesh    = 'F';
inline constexpr char kCharTexSnow     = 'N';

// Strips GoldSrc special texture prefixes ('-', '+', '{', '!', '~', ' ') and returns
// up to 12 lowercase ASCII characters matching `CBTEXTURENAMEMAX - 1` in `pm_shared.c`.
[[nodiscard]] std::string canonicalize_material_texture_key(std::string_view raw_tex_name);

class MaterialSurfaceMap {
public:
    void clear() noexcept { entries_.clear(); }
    std::size_t load_materials_txt(std::string_view text);
    void set_entry(std::string_view tex_name, char material_char);

    // Resolves `CHAR_TEX_*` for `raw_tex_name`: checks explicit `materials.txt` entries first
    // (12-char GoldSrc canonical key), then falls back to clean-room HL1/CS 1.6 keyword heuristics,
    // defaulting to `kCharTexConcrete` ('C').
    [[nodiscard]] char classify(std::string_view raw_tex_name) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

private:
    std::unordered_map<std::string, char> entries_;
};

// -----------------------------------------------------------------------------
// 2. GoldSrc `titles.txt` Chapter & HUD Message Table
// -----------------------------------------------------------------------------
struct TitleMessageDef {
    std::string name;
    std::string text;
    f32 pos_x = -1.0f; // -1.0 = centered
    f32 pos_y = -1.0f;
    i32 effect = 0;    // 0 = Fade In/Out, 1 = Credits, 2 = Scan Out
    std::array<u8, 3> color1 = {255, 255, 255};
    std::array<u8, 3> color2 = {255, 255, 255};
    f32 fade_in = 1.5f;
    f32 fade_out = 0.5f;
    f32 hold_time = 4.0f;
    f32 fx_time = 0.25f;
};

class TitleMessageTable {
public:
    void clear() noexcept { messages_.clear(); }
    std::size_t parse(std::string_view titles_txt);
    [[nodiscard]] const TitleMessageDef* find(std::string_view name) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return messages_.size(); }

private:
    std::unordered_map<std::string, TitleMessageDef> messages_;
};

// -----------------------------------------------------------------------------
// 3. GoldSrc `skill.cfg` Single-Player Difficulty Tuning Table (Skill 1/2/3)
// -----------------------------------------------------------------------------
class SkillTable {
public:
    SkillTable();

    void reset_defaults();
    std::size_t parse(std::string_view skill_cfg_text);
    void set(std::string_view raw_key, f32 value);

    // Looks up `<base_key><skill_level>` (clamped to 1=Easy, 2=Normal, 3=Hard), falling back to
    // unnumbered `<base_key>` or `fallback`. Accepts either `"sk_hgrunt_health"` or `"sk_hgrunt_health2"`.
    [[nodiscard]] f32 get(std::string_view base_key, int skill_level = 2, f32 fallback = 0.0f) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return values_.size(); }

private:
    std::unordered_map<std::string, f32> values_;
};

} // namespace gsr::formats
