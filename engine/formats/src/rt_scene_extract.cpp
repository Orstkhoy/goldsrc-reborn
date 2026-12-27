#include "gsr/formats/rt_scene_extract.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace gsr::formats {

namespace {

[[nodiscard]] std::string to_lower_copy(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

[[nodiscard]] Vec3 goldsrc_to_yup_vec(Vec3 g) noexcept {
    return {g.x, g.z, -g.y};
}

[[nodiscard]] f32 srgb_channel_to_linear(f32 c) noexcept {
    const f32 x = std::clamp(c, 0.0f, 1.0f);
    if (x <= 0.04045f) {
        return x / 12.92f;
    }
    return std::pow((x + 0.055f) / 1.055f, 2.4f);
}

[[nodiscard]] Vec3 srgb255_to_linear(f32 r, f32 g, f32 b) noexcept {
    return {
        srgb_channel_to_linear(r / 255.0f),
        srgb_channel_to_linear(g / 255.0f),
        srgb_channel_to_linear(b / 255.0f)
    };
}

[[nodiscard]] bool parse_vec3_str(std::string_view sv, Vec3& out) noexcept {
    std::istringstream iss{std::string(sv)};
    return static_cast<bool>(iss >> out.x >> out.y >> out.z);
}

[[nodiscard]] bool parse_light_kv(
    std::string_view sv,
    Vec3& out_linear_rgb,
    f32& out_brightness
) noexcept {
    std::istringstream iss{std::string(sv)};
    f32 r = 255.0f, g = 255.0f, b = 255.0f, br = -1.0f;
    if (!(iss >> r >> g >> b)) {
        return false;
    }
    if (!(iss >> br)) {
        // 3-component _light in GoldSrc uses max(r,g,b) as brightness when omitted
        br = std::max({r, g, b, 200.0f});
    }
    if (br <= 0.0f) {
        return false;
    }
    out_linear_rgb = srgb255_to_linear(r, g, b);
    out_brightness = std::clamp(br, 1.0f, 65535.0f);
    return true;
}

[[nodiscard]] Vec3 normalize_safe(Vec3 v, Vec3 fallback) noexcept {
    const f32 len_sq = v.x * v.x + v.y * v.y + v.z * v.z;
    if (len_sq <= 1e-10f) {
        return fallback;
    }
    const f32 inv = 1.0f / std::sqrt(len_sq);
    return {v.x * inv, v.y * inv, v.z * inv};
}

[[nodiscard]] Vec3 goldsrc_angles_forward(f32 pitch_deg, f32 yaw_deg) noexcept {
    // GoldSrc entity angles: yaw around +Z, positive pitch tilts DOWN in hlrad/engine angles,
    // EXCEPT light_spot / light_environment `pitch` key where negative pitch points DOWN (-90 = straight down).
    constexpr f32 kDeg2Rad = math::kPi / 180.0f;
    const f32 p = pitch_deg * kDeg2Rad;
    const f32 y = yaw_deg * kDeg2Rad;
    const f32 cp = std::cos(p);
    return normalize_safe({cp * std::cos(y), cp * std::sin(y), std::sin(p)}, {0.0f, 0.0f, -1.0f});
}

[[nodiscard]] bool contains_any(std::string_view hay, std::initializer_list<std::string_view> needles) noexcept {
    for (std::string_view n : needles) {
        if (hay.find(n) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool starts_with_any(std::string_view hay, std::initializer_list<std::string_view> prefixes) noexcept {
    for (std::string_view p : prefixes) {
        if (hay.size() >= p.size() && hay.substr(0u, p.size()) == p) {
            return true;
        }
    }
    return false;
}

} // namespace

std::size_t LightsRadTable::parse(std::string_view rad_text) {
    std::size_t added = 0u;
    std::size_t pos = 0u;
    while (pos < rad_text.size()) {
        std::size_t eol = rad_text.find('\n', pos);
        if (eol == std::string_view::npos) {
            eol = rad_text.size();
        }
        std::string_view line = rad_text.substr(pos, eol - pos);
        pos = (eol < rad_text.size()) ? (eol + 1u) : eol;

        if (const std::size_t cmt = line.find("//"); cmt != std::string_view::npos) {
            line = line.substr(0u, cmt);
        }
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front()))) {
            line.remove_prefix(1u);
        }
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) {
            line.remove_suffix(1u);
        }
        if (line.empty() || line.front() == '#' || line.front() == ';') {
            continue;
        }

        std::istringstream iss{std::string(line)};
        std::string tex;
        f32 r = 0.0f, g = 0.0f, b = 0.0f, br = -1.0f;
        if (!(iss >> tex >> r >> g >> b)) {
            continue;
        }
        if (!(iss >> br)) {
            br = std::max({r, g, b, 150.0f});
        }
        if (br <= 0.0f) {
            continue;
        }
        const Vec3 lin = srgb255_to_linear(r, g, b);
        const f32 strength = std::clamp(br / 100.0f, 0.05f, 32.0f);
        set_entry(tex, lin, strength);
        ++added;
    }
    return added;
}

void LightsRadTable::set_entry(std::string_view tex_name, Vec3 color_linear, f32 strength) {
    if (tex_name.empty() || strength <= 0.0f) {
        return;
    }
    entries_[to_lower_copy(tex_name)] = RadEmissionEntry{color_linear, strength};
}

const RadEmissionEntry* LightsRadTable::find(std::string_view tex_name) const noexcept {
    if (entries_.empty() || tex_name.empty()) {
        return nullptr;
    }
    const std::string key = to_lower_copy(tex_name);
    if (const auto it = entries_.find(key); it != entries_.end()) {
        return &it->second;
    }
    // Strip +0 / +a toggle prefixes when matching base lights.rad names
    if (key.size() > 2u && key[0] == '+') {
        if (const auto it = entries_.find(key.substr(2u)); it != entries_.end()) {
            return &it->second;
        }
    }
    return nullptr;
}

PbrMaterialProfile classify_goldsrc_pbr_material(
    const PbrClassifyInput& input,
    const LightsRadTable* rad_table
) noexcept {
    PbrMaterialProfile prof{};
    const std::string low = to_lower_copy(input.texture_name);

    // Strip leading GoldSrc special prefix (+0, ~, !, {) for cleaner keyword heuristics
    std::string_view stem = low;
    if (stem.size() > 2u && stem[0] == '+') {
        stem.remove_prefix(2u);
    }
    if (!stem.empty() && (stem[0] == '~' || stem[0] == '!' || stem[0] == '{')) {
        stem.remove_prefix(1u);
    }

    if (input.alpha_masked || (!low.empty() && low[0] == '{')) {
        prof.surface_flags |= kPbrFlagAlphaTested;
    }
    if (input.is_animated || (low.size() > 2u && low[0] == '+')) {
        prof.surface_flags |= kPbrFlagAnimated;
        prof.reactive_weight = std::max(prof.reactive_weight, 0.82f);
    }
    if (input.is_scrolling || low.rfind("scroll", 0u) == 0u) {
        prof.surface_flags |= kPbrFlagScrolling;
        prof.reactive_weight = std::max(prof.reactive_weight, 0.82f);
    }

    if (input.is_sky || low == "sky") {
        prof.material_class = PbrMaterialClass::Sky;
        prof.roughness = 1.0f;
        prof.metallic = 0.0f;
        prof.surface_flags |= kPbrFlagSky;
        return prof;
    }

    const bool is_translucent_render = (input.blend_mode != 0u || input.render_mode == 2u);
    const bool is_lava = contains_any(low, {"!lava", "lava", "magma", "molten"});
    const bool is_toxic_fluid = contains_any(low, {"slime", "nukage", "toxic", "radio", "acid", "ooze"});
    const bool is_water_tex = input.is_water || (!low.empty() && low[0] == '!') ||
                              is_toxic_fluid || contains_any(low, {"water", "pool", "river", "sewer_w"});
    const bool is_chrome = contains_any(low, {"chrome", "mirror", "reflect", "steel_shiny", "silver", "spec"});
    const bool is_window_kw = contains_any(low, {"window", "wndw", "skylight"});
    const bool is_glass_tex = (input.material_char == kCharTexGlass) ||
                              contains_any(low, {"glass", "glss", "pane"}) ||
                              (is_window_kw && is_translucent_render);
    // "crt" is ambiguous in GoldSrc WADs (#109): real CRT monitors carry the `~` glow prefix (`~lab_crt4`) or
    // start with "crt", while `SandCrtLrgSd`, `MltryCrteSd`, `sge_out_crt` etc. abbreviate "crate".
    const bool has_tilde_prefix = (!low.empty() && low[0] == '~') ||
                                  (low.size() > 2u && low[0] == '+' && low[2] == '~');
    const bool has_crt = contains_any(low, {"crt"});
    const bool is_crt_monitor = has_crt && (has_tilde_prefix || stem.rfind("crt", 0u) == 0u);
    const bool is_crate_abbrev = has_crt && !is_crt_monitor;
    const bool is_computer_kw = (input.material_char == kCharTexComputer) || is_crt_monitor ||
                                contains_any(low, {"comp", "screen", "monitor", "console", "panel", "tv", "display", "oscil", "radar", "term"});

    if (is_lava) {
        prof.material_class = PbrMaterialClass::Emissive;
        prof.roughness = 0.28f;
        prof.metallic = 0.0f;
        prof.f0_rgb = {0.045f, 0.042f, 0.040f};
        prof.emissive_rgb = {1.0f, 0.26f, 0.04f};
        prof.emissive_strength = 6.5f;
        prof.reactive_weight = std::max(prof.reactive_weight, 0.85f);
        prof.surface_flags |= kPbrFlagWater | kPbrFlagEmissive;
    } else if (is_water_tex || input.material_char == kCharTexSlosh) {
        prof.material_class = PbrMaterialClass::Water;
        prof.roughness = 0.04f;
        prof.metallic = 0.0f;
        prof.f0_rgb = {0.03f, 0.035f, 0.04f};
        prof.reactive_weight = std::max(prof.reactive_weight, 0.75f);
        prof.transparency_weight = std::max(prof.transparency_weight, 0.65f);
        prof.surface_flags |= kPbrFlagWater | kPbrFlagTranslucent;
        if (contains_any(low, {"slime", "nukage", "toxic", "radio", "ooze"})) {
            prof.emissive_rgb = contains_any(low, {"radio", "amber", "yel"})
                ? Vec3{0.92f, 0.78f, 0.14f}
                : Vec3{0.24f, 0.96f, 0.18f};
            prof.emissive_strength = 3.6f;
            prof.reactive_weight = std::max(prof.reactive_weight, 0.82f);
            prof.surface_flags |= kPbrFlagEmissive;
        }
    } else if (is_chrome) {
        prof.material_class = PbrMaterialClass::Metal;
        prof.roughness = 0.11f;
        prof.metallic = 0.94f;
        prof.f0_rgb = {0.90f, 0.91f, 0.93f};
        prof.surface_flags |= kPbrFlagChrome | kPbrFlagMetal;
    } else if (is_glass_tex) {
        prof.material_class = PbrMaterialClass::Glass;
        prof.roughness = 0.06f;
        prof.metallic = 0.0f;
        prof.f0_rgb = {0.06f, 0.065f, 0.07f};
        prof.surface_flags |= kPbrFlagGlass;
        if (is_translucent_render || input.material_char == kCharTexGlass) {
            prof.reactive_weight = std::max(prof.reactive_weight, 0.70f);
            prof.transparency_weight = std::max(prof.transparency_weight, 0.75f);
        }
        if (is_translucent_render) {
            prof.surface_flags |= kPbrFlagTranslucent;
        }
    } else if (is_computer_kw) {
        prof.material_class = PbrMaterialClass::Computer;
        prof.roughness = 0.22f;
        prof.metallic = 0.22f;
        prof.f0_rgb = {0.058f, 0.060f, 0.064f};
    } else {
        switch (input.material_char) {
            case kCharTexMetal:
                prof.material_class = PbrMaterialClass::Metal;
                prof.roughness = contains_any(low, {"rust", "old", "worn", "dirty"}) ? 0.44f : 0.24f;
                prof.metallic = contains_any(low, {"rust", "worn"}) ? 0.70f : 0.86f;
                prof.f0_rgb = contains_any(low, {"brass", "copper", "bronze", "gold"})
                    ? Vec3{0.88f, 0.68f, 0.42f}
                    : Vec3{0.76f, 0.78f, 0.82f};
                prof.surface_flags |= kPbrFlagMetal;
                break;
            case kCharTexVent:
                prof.material_class = PbrMaterialClass::Vent;
                prof.roughness = 0.32f;
                prof.metallic = 0.80f;
                prof.f0_rgb = {0.66f, 0.68f, 0.72f};
                prof.surface_flags |= kPbrFlagMetal;
                break;
            case kCharTexGrate:
                prof.material_class = PbrMaterialClass::Grate;
                prof.roughness = 0.36f;
                prof.metallic = 0.78f;
                prof.f0_rgb = {0.62f, 0.64f, 0.68f};
                prof.surface_flags |= kPbrFlagMetal;
                break;
            case kCharTexTile:
                prof.material_class = PbrMaterialClass::Tile;
                prof.roughness = 0.22f;
                prof.metallic = 0.02f;
                prof.f0_rgb = {0.052f, 0.052f, 0.055f};
                break;
            case kCharTexComputer:
                prof.material_class = PbrMaterialClass::Computer;
                prof.roughness = 0.22f;
                prof.metallic = 0.22f;
                prof.f0_rgb = {0.058f, 0.060f, 0.064f};
                break;
            case kCharTexWood:
                prof.material_class = PbrMaterialClass::Wood;
                prof.roughness = contains_any(low, {"polish", "varnish", "desk"}) ? 0.46f : 0.62f;
                prof.metallic = 0.0f;
                prof.f0_rgb = {0.042f, 0.040f, 0.038f};
                break;
            case kCharTexDirt:
                prof.material_class = PbrMaterialClass::Dirt;
                prof.roughness = contains_any(low, {"mud", "wet", "swamp"}) ? 0.44f : 0.86f;
                prof.metallic = 0.0f;
                prof.f0_rgb = {0.036f, 0.036f, 0.036f};
                break;
            case kCharTexSnow:
                prof.material_class = PbrMaterialClass::Snow;
                prof.roughness = contains_any(low, {"ice", "glacier", "slick"}) ? 0.14f : 0.42f;
                prof.metallic = 0.0f;
                prof.f0_rgb = {0.046f, 0.048f, 0.052f};
                break;
            case kCharTexFlesh:
                prof.material_class = PbrMaterialClass::Flesh;
                prof.roughness = 0.56f;
                prof.metallic = 0.0f;
                prof.f0_rgb = {0.046f, 0.038f, 0.038f};
                break;
            case kCharTexConcrete:
            default: {
                // Upgrade untyped GoldSrc textures via Half-Life texture naming conventions
                if (contains_any(low, {"grate", "grid", "chainlink", "fence", "wiremesh"})) {
                    prof.material_class = PbrMaterialClass::Grate;
                    prof.roughness = 0.42f;
                    prof.metallic = 0.76f;
                    prof.f0_rgb = {0.60f, 0.62f, 0.66f};
                    prof.surface_flags |= kPbrFlagMetal;
                } else if (contains_any(low, {"vent", "duct", "louver", "shutter"})) {
                    prof.material_class = PbrMaterialClass::Vent;
                    prof.roughness = 0.38f;
                    prof.metallic = 0.78f;
                    prof.f0_rgb = {0.64f, 0.66f, 0.70f};
                    prof.surface_flags |= kPbrFlagMetal;
                } else if (contains_any(low, {"metal", "steel", "iron", "pipe", "door", "trim", "brass", "copper",
                                              "bronze", "alum", "plate", "girder", "beam", "barrel", "elev",
                                              "hatch", "locker", "bolt", "rivet", "hull", "silo", "track"})) {
                    prof.material_class = PbrMaterialClass::Metal;
                    prof.roughness = contains_any(low, {"rust", "old", "worn", "dirty"}) ? 0.44f : 0.24f;
                    prof.metallic = contains_any(low, {"rust", "worn"}) ? 0.70f : 0.86f;
                    prof.f0_rgb = contains_any(low, {"brass", "copper", "bronze", "gold"})
                        ? Vec3{0.88f, 0.68f, 0.42f}
                        : Vec3{0.76f, 0.78f, 0.82f};
                    prof.surface_flags |= kPbrFlagMetal;
                } else if (contains_any(low, {"tile", "ceramic", "mosaic", "porcelain", "bath", "check",
                                              "marble", "granite", "terrazzo", "labfloor", "lab_flr", "labflr", "linoleum", "lino"})) {
                    prof.material_class = PbrMaterialClass::Tile;
                    prof.roughness = 0.22f;
                    prof.metallic = 0.02f;
                    prof.f0_rgb = {0.052f, 0.052f, 0.055f};
                } else if (is_crate_abbrev || contains_any(low, {"wood", "plank", "crate", "board", "timber", "desk", "bench", "shelf", "cabinet"})) {
                    prof.material_class = PbrMaterialClass::Wood;
                    prof.roughness = 0.62f;
                    prof.metallic = 0.0f;
                    prof.f0_rgb = {0.042f, 0.040f, 0.038f};
                } else if (contains_any(low, {"dirt", "sand", "gravel", "grass", "mud", "soil", "earth", "moss", "turf"})) {
                    prof.material_class = PbrMaterialClass::Dirt;
                    prof.roughness = contains_any(low, {"mud", "wet"}) ? 0.44f : 0.86f;
                    prof.metallic = 0.0f;
                    prof.f0_rgb = {0.036f, 0.036f, 0.036f};
                } else if (contains_any(low, {"snow", "frost", "ice"})) {
                    prof.material_class = PbrMaterialClass::Snow;
                    prof.roughness = contains_any(low, {"ice"}) ? 0.14f : 0.42f;
                    prof.metallic = 0.0f;
                    prof.f0_rgb = {0.046f, 0.048f, 0.052f};
                } else if (contains_any(low, {"flesh", "meat", "gore", "organ", "blood"})) {
                    prof.material_class = PbrMaterialClass::Flesh;
                    prof.roughness = 0.56f;
                    prof.metallic = 0.0f;
                    prof.f0_rgb = {0.046f, 0.038f, 0.038f};
                } else if (is_window_kw) {
                    // Opaque architectural brush windows / skylights get smooth glass specular without false emissive bloom
                    prof.material_class = PbrMaterialClass::Glass;
                    prof.roughness = 0.08f;
                    prof.metallic = 0.0f;
                    prof.f0_rgb = {0.055f, 0.060f, 0.065f};
                    prof.surface_flags |= kPbrFlagGlass;
                } else if (contains_any(low, {"floor", "flr"})) {
                    prof.material_class = PbrMaterialClass::Concrete;
                    prof.metallic = 0.02f;
                    prof.roughness = 0.28f;
                    prof.f0_rgb = {0.048f, 0.048f, 0.050f};
                } else {
                    prof.material_class = PbrMaterialClass::Concrete;
                    prof.metallic = 0.0f;
                    prof.roughness = 0.80f;
                    prof.f0_rgb = {0.040f, 0.040f, 0.040f};
                }
                break;
            }
        }
    }

    // Translucent / additive brush blend classification for reactive & transparency masks
    if (input.blend_mode == 1u) {
        prof.surface_flags |= kPbrFlagTranslucent;
        prof.reactive_weight = std::max(prof.reactive_weight, 0.65f);
        prof.transparency_weight = std::max(prof.transparency_weight, 0.65f);
    } else if (input.blend_mode == 2u) {
        prof.surface_flags |= kPbrFlagTranslucent | kPbrFlagAdditive;
        prof.reactive_weight = std::max(prof.reactive_weight, 0.78f);
        prof.transparency_weight = std::max(prof.transparency_weight, 0.80f);
    }

    // Emissive surface detection: explicit lights.rad first, then strict physical emissive heuristics
    if (rad_table != nullptr) {
        if (const auto* rad = rad_table->find(low)) {
            prof.emissive_rgb = rad->color_linear;
            prof.emissive_strength = std::clamp(rad->strength * 1.65f, 0.35f, 4.8f);
            prof.reactive_weight = std::max(prof.reactive_weight, 0.80f);
            prof.surface_flags |= kPbrFlagEmissive;
        }
    }

    const bool is_see_through_glass =
        (prof.material_class == PbrMaterialClass::Glass) && is_translucent_render;

    if ((prof.surface_flags & kPbrFlagEmissive) == 0u && !is_see_through_glass) {
        auto pick_lamp_tint = [&](Vec3 default_tint) noexcept -> Vec3 {
            if (contains_any(low, {"red", "emer", "alarm", "warn_r", "stop", "danger", "laser"})) {
                return {1.0f, 0.16f, 0.08f};
            }
            if (contains_any(low, {"green", "grn", "bio", "safe", "go"})) {
                return {0.22f, 0.94f, 0.32f};
            }
            if (contains_any(low, {"amber", "orange", "yel", "gold", "warm", "sodium"})) {
                return {1.0f, 0.78f, 0.42f};
            }
            if (contains_any(low, {"fluor", "day", "white", "clean"})) {
                return {0.96f, 0.97f, 0.98f};
            }
            return default_tint;
        };

        if (contains_any(low, {"plasma", "laser"})) {
            prof.emissive_rgb = contains_any(low, {"laser"})
                ? Vec3{1.0f, 0.14f, 0.08f}
                : Vec3{0.42f, 0.82f, 0.98f};
            prof.emissive_strength = 5.4f;
            prof.reactive_weight = std::max(prof.reactive_weight, 0.85f);
            prof.surface_flags |= kPbrFlagEmissive;
        } else if (contains_any(low, {"neon"})) {
            prof.emissive_rgb = pick_lamp_tint({0.92f, 0.94f, 0.98f});
            prof.emissive_strength = 4.6f;
            prof.reactive_weight = std::max(prof.reactive_weight, 0.82f);
            prof.surface_flags |= kPbrFlagEmissive;
        } else if (has_tilde_prefix) {
            prof.emissive_rgb = pick_lamp_tint({1.0f, 0.90f, 0.74f});
            prof.emissive_strength = 4.4f;
            prof.reactive_weight = std::max(prof.reactive_weight, 0.82f);
            prof.surface_flags |= kPbrFlagEmissive;
        } else if (starts_with_any(stem, {"light", "lamp", "fluor", "exit", "alarm", "beacon"}) ||
                   contains_any(low, {"light", "lamp", "fluor", "exit", "alarm", "beacon"})) {
            Vec3 default_lamp{1.0f, 0.90f, 0.74f};
            f32 strength = 4.2f;
            if (contains_any(low, {"alarm", "beacon"})) {
                default_lamp = {1.0f, 0.16f, 0.08f};
                strength = 4.8f;
            } else if (contains_any(low, {"exit"})) {
                default_lamp = contains_any(low, {"grn", "green"}) ? Vec3{0.22f, 0.96f, 0.34f} : Vec3{1.0f, 0.18f, 0.10f};
                strength = 3.6f;
            } else if (contains_any(low, {"fluor"})) {
                default_lamp = {0.95f, 0.97f, 1.0f};
                strength = 4.6f;
            }
            prof.emissive_rgb = pick_lamp_tint(default_lamp);
            prof.emissive_strength = strength;
            prof.reactive_weight = std::max(prof.reactive_weight, 0.80f);
            prof.surface_flags |= kPbrFlagEmissive;
        } else if (is_crt_monitor || contains_any(low, {"monitor", "screen"})) {
            Vec3 crt_glow{0.46f, 0.78f, 0.88f};
            if (contains_any(low, {"amber", "orange", "yel", "warn"})) {
                crt_glow = {0.95f, 0.72f, 0.30f};
            } else if (contains_any(low, {"green", "grn", "oscil", "radar"})) {
                crt_glow = {0.30f, 0.88f, 0.44f};
            }
            prof.emissive_rgb = crt_glow;
            prof.emissive_strength = 1.65f;
            prof.reactive_weight = std::max(prof.reactive_weight, 0.75f);
            prof.surface_flags |= kPbrFlagEmissive;
        }
    }

    prof.roughness = std::clamp(prof.roughness, 0.025f, 1.0f);
    prof.metallic = std::clamp(prof.metallic, 0.0f, 1.0f);
    prof.reactive_weight = std::clamp(prof.reactive_weight, 0.0f, 1.0f);
    prof.transparency_weight = std::clamp(prof.transparency_weight, 0.0f, 1.0f);
    return prof;
}

ExtractedBspLighting extract_bsp_rt_lighting(
    const BspWorldMesh& mesh,
    std::span<const PbrMaterialProfile> materials,
    u32 max_lights
) {
    ExtractedBspLighting out{};
    if (max_lights == 0u) {
        return out;
    }

    // Build targetname -> GoldSrc origin table so light_spot `target` resolves accurately
    std::unordered_map<std::string, Vec3> target_origins;
    target_origins.reserve(mesh.entities.size() / 4u + 1u);
    for (const auto& ent : mesh.entities) {
        const auto tn_it = ent.kv.find("targetname");
        const auto org_it = ent.kv.find("origin");
        if (tn_it == ent.kv.end() || org_it == ent.kv.end()) {
            continue;
        }
        Vec3 g_org{};
        if (parse_vec3_str(org_it->second, g_org)) {
            target_origins[to_lower_copy(tn_it->second)] = g_org;
        }
    }

    std::vector<ExtractedBspLight> explicit_lights;
    explicit_lights.reserve(128u);

    for (const auto& ent : mesh.entities) {
        if (ent.classname == "light_environment") {
            Vec3 sun_lin{1.0f, 0.92f, 0.78f};
            f32 sun_br = 220.0f;
            if (const auto it = ent.kv.find("_light"); it != ent.kv.end()) {
                if (parse_light_kv(it->second, sun_lin, sun_br)) {
                    // Gently warm neutral white mapper defaults into natural golden daylight while keeping custom hues intact
                    if (std::abs(sun_lin.x - sun_lin.y) < 0.02f && std::abs(sun_lin.y - sun_lin.z) < 0.02f) {
                        sun_lin.y *= 0.94f;
                        sun_lin.z *= 0.84f;
                    }
                }
            }
            f32 yaw_deg = 0.0f;
            f32 pitch_deg = -60.0f;
            if (const auto it = ent.kv.find("angle"); it != ent.kv.end()) {
                yaw_deg = static_cast<f32>(std::atof(it->second.c_str()));
            }
            if (const auto it = ent.kv.find("angles"); it != ent.kv.end()) {
                Vec3 pyr{};
                if (parse_vec3_str(it->second, pyr)) {
                    pitch_deg = pyr.x;
                    yaw_deg = pyr.y;
                }
            }
            if (const auto it = ent.kv.find("pitch"); it != ent.kv.end()) {
                pitch_deg = static_cast<f32>(std::atof(it->second.c_str()));
            }
            // GoldSrc qrad: emit_dir points along (pitch, yaw) into the world; toward-sun is -emit_dir.
            const Vec3 emit_g = goldsrc_angles_forward(pitch_deg, yaw_deg);
            Vec3 to_sun_y = normalize_safe(goldsrc_to_yup_vec({-emit_g.x, -emit_g.y, -emit_g.z}), {0.35f, 0.85f, 0.38f});
            if (to_sun_y.y < 0.05f) {
                to_sun_y.y = std::abs(to_sun_y.y) + 0.15f;
                to_sun_y = normalize_safe(to_sun_y, {0.35f, 0.85f, 0.38f});
            }

            // Warm vivid outdoor sun HDR irradiance (~6.5..10.5 linear HDR for typical br=180..275)
            const f32 sun_intensity = std::clamp(sun_br * 0.038f, 4.5f, 13.5f);
            out.has_sun_light = true;
            out.sun_direction_yup = to_sun_y;
            out.sun_color_linear = {
                sun_lin.x * sun_intensity,
                sun_lin.y * sun_intensity,
                sun_lin.z * sun_intensity
            };

            const f32 sky_k = std::clamp(sun_intensity / 8.5f, 0.75f, 1.25f);
            const Vec3 cool_sky_default{
                std::clamp((0.15f + 0.06f * sun_lin.x) * sky_k, 0.14f, 0.28f),
                std::clamp((0.23f + 0.07f * sun_lin.y) * sky_k, 0.20f, 0.38f),
                std::clamp((0.36f + 0.08f * sun_lin.z) * sky_k, 0.30f, 0.54f)
            };

            if (const auto amb_it = ent.kv.find("_ambient"); amb_it != ent.kv.end()) {
                Vec3 amb_lin{};
                f32 amb_br = 60.0f;
                if (parse_light_kv(amb_it->second, amb_lin, amb_br)) {
                    const f32 amb_scale = std::clamp(amb_br / 140.0f, 0.16f, 1.00f);
                    out.sky_ambient_linear = {
                        std::clamp(0.45f * (amb_lin.x * amb_scale) + 0.55f * cool_sky_default.x, 0.14f, 0.28f),
                        std::clamp(0.45f * (amb_lin.y * amb_scale) + 0.55f * cool_sky_default.y, 0.20f, 0.38f),
                        std::clamp(0.45f * (amb_lin.z * amb_scale) + 0.55f * cool_sky_default.z, 0.30f, 0.54f)
                    };
                } else {
                    out.sky_ambient_linear = cool_sky_default;
                }
            } else {
                out.sky_ambient_linear = cool_sky_default;
            }

            ExtractedBspLight sun{};
            sun.kind = ExtractedLightKind::DirectionalSun;
            sun.direction_yup = to_sun_y;
            sun.color_linear = sun_lin;
            sun.intensity = sun_intensity;
            sun.radius = 0.026f; // Soft physical sun disk angular radius
            sun.range = 0.0f;    // Infinite directional
            sun.lightstyle_index = 0u;
            explicit_lights.push_back(sun);
            continue;
        }

        const bool is_point = (ent.classname == "light");
        const bool is_spot = (ent.classname == "light_spot");
        if (!is_point && !is_spot) {
            continue;
        }
        const auto org_it = ent.kv.find("origin");
        if (org_it == ent.kv.end()) {
            continue;
        }
        Vec3 g_org{};
        if (!parse_vec3_str(org_it->second, g_org)) {
            continue;
        }

        Vec3 lin_rgb{1.0f, 0.93f, 0.84f};
        f32 brightness = 200.0f;
        if (const auto lit = ent.kv.find("_light"); lit != ent.kv.end()) {
            if (!parse_light_kv(lit->second, lin_rgb, brightness)) {
                continue;
            }
        } else if (const auto l2 = ent.kv.find("light"); l2 != ent.kv.end()) {
            const f32 parsed = static_cast<f32>(std::atof(l2->second.c_str()));
            if (parsed > 0.0f) {
                brightness = std::clamp(parsed, 1.0f, 65535.0f);
            }
        }

        u32 style = 0u;
        if (const auto st_it = ent.kv.find("style"); st_it != ent.kv.end()) {
            const int s = std::atoi(st_it->second.c_str());
            if (s >= 0 && s < static_cast<int>(kMaxGoldSrcLightstyles)) {
                style = static_cast<u32>(s);
            }
        }

        ExtractedBspLight lt{};
        lt.position_yup = goldsrc_to_yup_vec(g_org);
        lt.color_linear = lin_rgb;
        // Physically calibrated indoor intensity & falloff: rich sculptural light pools with dramatic shadow depth
        lt.intensity = std::clamp((brightness / 100.0f) * (is_spot ? 1.15f : 0.92f), 0.20f, 16.0f);
        lt.range = is_spot
            ? std::clamp(200.0f + std::sqrt(brightness) * 28.0f, 320.0f, 820.0f)
            : std::clamp(150.0f + std::sqrt(brightness) * 24.0f, 260.0f, 680.0f);
        lt.radius = std::clamp(
            (is_spot ? 6.0f : 7.5f) + std::sqrt(brightness) * 0.22f,
            6.0f,
            14.0f
        );
        lt.lightstyle_index = style;

        if (is_spot) {
            lt.kind = ExtractedLightKind::Spot;
            Vec3 dir_g{0.0f, 0.0f, -1.0f};
            bool resolved_target = false;
            if (const auto tgt_it = ent.kv.find("target"); tgt_it != ent.kv.end()) {
                if (const auto pos_it = target_origins.find(to_lower_copy(tgt_it->second));
                    pos_it != target_origins.end()) {
                    dir_g = normalize_safe(
                        {pos_it->second.x - g_org.x, pos_it->second.y - g_org.y, pos_it->second.z - g_org.z},
                        {0.0f, 0.0f, -1.0f}
                    );
                    resolved_target = true;
                }
            }
            if (!resolved_target) {
                f32 yaw_deg = 0.0f;
                f32 pitch_deg = -90.0f;
                if (const auto it = ent.kv.find("angle"); it != ent.kv.end()) {
                    yaw_deg = static_cast<f32>(std::atof(it->second.c_str()));
                }
                if (const auto it = ent.kv.find("angles"); it != ent.kv.end()) {
                    Vec3 pyr{};
                    if (parse_vec3_str(it->second, pyr)) {
                        pitch_deg = pyr.x;
                        yaw_deg = pyr.y;
                    }
                }
                if (const auto it = ent.kv.find("pitch"); it != ent.kv.end()) {
                    pitch_deg = static_cast<f32>(std::atof(it->second.c_str()));
                }
                dir_g = goldsrc_angles_forward(pitch_deg, yaw_deg);
            }
            lt.direction_yup = normalize_safe(goldsrc_to_yup_vec(dir_g), {0.0f, -1.0f, 0.0f});

            f32 inner_deg = 30.0f;
            f32 outer_deg = 45.0f;
            if (const auto c1 = ent.kv.find("_cone"); c1 != ent.kv.end()) {
                inner_deg = std::clamp(static_cast<f32>(std::atof(c1->second.c_str())), 1.0f, 89.0f);
            }
            if (const auto c2 = ent.kv.find("_cone2"); c2 != ent.kv.end()) {
                outer_deg = std::clamp(static_cast<f32>(std::atof(c2->second.c_str())), inner_deg + 1.0f, 89.5f);
            } else {
                outer_deg = std::clamp(inner_deg + 12.0f, inner_deg + 1.0f, 89.5f);
            }
            constexpr f32 kDeg2Rad = math::kPi / 180.0f;
            lt.cos_inner_cone = std::cos(inner_deg * kDeg2Rad);
            lt.cos_outer_cone = std::cos(outer_deg * kDeg2Rad);
        } else {
            lt.kind = ExtractedLightKind::Point;
        }
        explicit_lights.push_back(lt);
    }

    // Sky fallback sun vs neutral indoor ambient when map has no explicit light_environment
    if (!out.has_sun_light) {
        bool has_sky_batches = false;
        for (const auto& b : mesh.batches) {
            if (b.is_sky && b.index_count > 0u) {
                has_sky_batches = true;
                break;
            }
        }
        if (has_sky_batches) {
            const Vec3 fallback_dir = normalize_safe({0.42f, 0.78f, 0.46f}, {0.42f, 0.78f, 0.46f});
            out.has_sun_light = true;
            out.sun_direction_yup = fallback_dir;
            out.sun_color_linear = {8.8f, 7.0f, 4.6f};
            out.sky_ambient_linear = {0.18f, 0.28f, 0.44f};

            ExtractedBspLight sun{};
            sun.kind = ExtractedLightKind::DirectionalSun;
            sun.direction_yup = fallback_dir;
            sun.color_linear = {1.0f, 7.0f / 8.8f, 4.6f / 8.8f};
            sun.intensity = 8.8f;
            sun.radius = 0.028f;
            sun.range = 0.0f;
            sun.lightstyle_index = 0u;
            explicit_lights.push_back(sun);
        } else {
            // Purely indoor facility: deep neutral slate floor so shadows stay rich and readable
            out.sky_ambient_linear = {0.032f, 0.036f, 0.042f};
        }
    }

    // Extract clustered emissive brush surface area lights from static world triangles
    struct EmissiveCluster {
        Vec3 weighted_pos{0.0f, 0.0f, 0.0f};
        Vec3 weighted_normal{0.0f, 0.0f, 0.0f};
        Vec3 color_linear{0.0f, 0.0f, 0.0f};
        f32 total_area = 0.0f;
        f32 max_strength = 0.0f;
    };
    struct CellKey {
        i32 cx = 0, cy = 0, cz = 0;
        u32 tex_idx = 0u;
        i8 nx = 0, ny = 0, nz = 0;
        bool operator==(const CellKey& o) const noexcept {
            return cx == o.cx && cy == o.cy && cz == o.cz && tex_idx == o.tex_idx &&
                   nx == o.nx && ny == o.ny && nz == o.nz;
        }
    };
    struct CellHash {
        std::size_t operator()(const CellKey& k) const noexcept {
            std::size_t h = static_cast<std::size_t>(k.tex_idx) * 2654435761ull;
            h ^= static_cast<std::size_t>(k.cx) * 73856093ull;
            h ^= static_cast<std::size_t>(k.cy) * 19349663ull;
            h ^= static_cast<std::size_t>(k.cz) * 83492791ull;
            h ^= static_cast<std::size_t>((k.nx + 2) * 25 + (k.ny + 2) * 5 + (k.nz + 2));
            return h;
        }
    };

    // Collect static architectural brush submodels (func_wall, func_illusionary, func_detail)
    // so hanging ceiling fluorescent tubes & wall light fixtures cast direct RT light, while
    // movable/breakable brush entities (func_door, func_breakable, func_train) remain excluded.
    std::unordered_set<u32> static_fixture_submodels;
    for (const auto& ent : mesh.entities) {
        if (ent.classname != "func_wall" && ent.classname != "func_illusionary" &&
            ent.classname != "func_detail") {
            continue;
        }
        const auto m_it = ent.kv.find("model");
        if (m_it != ent.kv.end() && m_it->second.size() > 1u && m_it->second[0] == '*') {
            const int idx = std::atoi(m_it->second.c_str() + 1);
            if (idx > 0) {
                static_fixture_submodels.insert(static_cast<u32>(idx));
            }
        }
    }

    std::unordered_map<CellKey, EmissiveCluster, CellHash> clusters;
    for (const auto& batch : mesh.batches) {
        if (batch.is_sky ||
            (batch.submodel_index != 0u && static_fixture_submodels.count(batch.submodel_index) == 0u)) {
            continue;
        }
        if (batch.texture_index >= materials.size()) {
            continue;
        }
        const auto& mat = materials[batch.texture_index];
        if ((mat.surface_flags & kPbrFlagEmissive) == 0u || mat.emissive_strength <= 0.05f) {
            continue;
        }
        const std::size_t end_idx = std::min<std::size_t>(
            static_cast<std::size_t>(batch.first_index) + batch.index_count,
            mesh.indices.size()
        );
        for (std::size_t i = batch.first_index; i + 2u < end_idx; i += 3u) {
            const u32 i0 = mesh.indices[i];
            const u32 i1 = mesh.indices[i + 1u];
            const u32 i2 = mesh.indices[i + 2u];
            if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() || i2 >= mesh.vertices.size()) {
                continue;
            }
            const auto& v0 = mesh.vertices[i0];
            const auto& v1 = mesh.vertices[i1];
            const auto& v2 = mesh.vertices[i2];
            const Vec3 p0{v0.pos[0], v0.pos[1], v0.pos[2]};
            const Vec3 p1{v1.pos[0], v1.pos[1], v1.pos[2]};
            const Vec3 p2{v2.pos[0], v2.pos[1], v2.pos[2]};
            const Vec3 e1{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
            const Vec3 e2{p2.x - p0.x, p2.y - p0.y, p2.z - p0.z};
            const Vec3 cr{
                e1.y * e2.z - e1.z * e2.y,
                e1.z * e2.x - e1.x * e2.z,
                e1.x * e2.y - e1.y * e2.x
            };
            const f32 area = 0.5f * std::sqrt(cr.x * cr.x + cr.y * cr.y + cr.z * cr.z);
            if (area <= 1.0f) {
                continue;
            }
            const Vec3 n = normalize_safe(
                {v0.normal[0] + v1.normal[0] + v2.normal[0],
                 v0.normal[1] + v1.normal[1] + v2.normal[1],
                 v0.normal[2] + v1.normal[2] + v2.normal[2]},
                normalize_safe(cr, {0.0f, -1.0f, 0.0f})
            );
            const Vec3 c{(p0.x + p1.x + p2.x) / 3.0f, (p0.y + p1.y + p2.y) / 3.0f, (p0.z + p1.z + p2.z) / 3.0f};
            const CellKey key{
                static_cast<i32>(std::floor(c.x / 112.0f)),
                static_cast<i32>(std::floor(c.y / 112.0f)),
                static_cast<i32>(std::floor(c.z / 112.0f)),
                batch.texture_index,
                static_cast<i8>(std::lround(n.x)),
                static_cast<i8>(std::lround(n.y)),
                static_cast<i8>(std::lround(n.z))
            };
            auto& cl = clusters[key];
            cl.weighted_pos.x += c.x * area;
            cl.weighted_pos.y += c.y * area;
            cl.weighted_pos.z += c.z * area;
            cl.weighted_normal.x += n.x * area;
            cl.weighted_normal.y += n.y * area;
            cl.weighted_normal.z += n.z * area;
            cl.total_area += area;
            cl.color_linear = mat.emissive_rgb;
            cl.max_strength = std::max(cl.max_strength, mat.emissive_strength);
        }
    }

    struct RankedArea {
        ExtractedBspLight light;
        f32 flux = 0.0f;
    };
    std::vector<RankedArea> area_lights;
    area_lights.reserve(clusters.size());
    for (const auto& [_, cl] : clusters) {
        if (cl.total_area <= 4.0f) {
            continue;
        }
        const Vec3 n = normalize_safe(cl.weighted_normal, {0.0f, -1.0f, 0.0f});
        // Offset 10.0 GoldSrc units along emitter normal so shadow rays cleanly clear recessed ceiling coffers & wall sconces
        const Vec3 center{
            cl.weighted_pos.x / cl.total_area + n.x * 10.0f,
            cl.weighted_pos.y / cl.total_area + n.y * 10.0f,
            cl.weighted_pos.z / cl.total_area + n.z * 10.0f
        };
        // Attenuate area lights that sit directly on top of an explicit BSP light/light_spot entity to avoid 2x overlighting
        f32 dedup_scale = 1.0f;
        for (const auto& ex : explicit_lights) {
            if (ex.kind == ExtractedLightKind::DirectionalSun) {
                continue;
            }
            const f32 dx = ex.position_yup.x - center.x;
            const f32 dy = ex.position_yup.y - center.y;
            const f32 dz = ex.position_yup.z - center.z;
            if (dx * dx + dy * dy + dz * dz < 56.0f * 56.0f) {
                dedup_scale = 0.45f;
                break;
            }
        }
        const f32 equiv_r = std::clamp(std::sqrt(cl.total_area / math::kPi), 4.0f, 15.0f);
        const f32 lum = 0.2126f * cl.color_linear.x + 0.7152f * cl.color_linear.y + 0.0722f * cl.color_linear.z;
        ExtractedBspLight lt{};
        lt.kind = ExtractedLightKind::AreaEmissive;
        lt.position_yup = center;
        lt.direction_yup = n;
        lt.radius = equiv_r;
        lt.color_linear = cl.color_linear;
        lt.intensity = std::clamp(cl.max_strength * std::sqrt(cl.total_area) * 0.054f * dedup_scale, 0.30f, 9.5f);
        lt.range = std::clamp(equiv_r * 13.0f + cl.max_strength * 28.0f, 240.0f, 640.0f);
        lt.cos_inner_cone = 0.10f; // Hemispherical emitter
        lt.cos_outer_cone = 0.0f;
        lt.lightstyle_index = 0u;
        area_lights.push_back(RankedArea{lt, cl.total_area * cl.max_strength * dedup_scale * std::max(lum, 0.1f)});
    }
    std::sort(area_lights.begin(), area_lights.end(), [](const RankedArea& a, const RankedArea& b) {
        return a.flux > b.flux;
    });

    // Prioritize DirectionalSun first, then explicit BSP lights, then highest-flux emissive area lights
    out.lights.reserve(std::min<std::size_t>(explicit_lights.size() + area_lights.size(), max_lights));
    for (const auto& lt : explicit_lights) {
        if (lt.kind == ExtractedLightKind::DirectionalSun && out.lights.size() < max_lights) {
            out.lights.push_back(lt);
        }
    }
    for (const auto& lt : explicit_lights) {
        if (lt.kind != ExtractedLightKind::DirectionalSun && out.lights.size() < max_lights) {
            out.lights.push_back(lt);
        }
    }
    for (const auto& al : area_lights) {
        if (out.lights.size() >= max_lights) {
            break;
        }
        out.lights.push_back(al.light);
    }

    return out;
}

BspRtGeometryPartition partition_bsp_rt_geometry(const BspWorldMesh& mesh) {
    BspRtGeometryPartition part{};

    // Build quick lookup from submodel_index -> BspSubmodelSpan vertex range
    std::unordered_map<u32, const BspSubmodelSpan*> submodel_by_id;
    submodel_by_id.reserve(mesh.submodels.size());
    for (const auto& sm : mesh.submodels) {
        if (sm.model_index > 0u) {
            submodel_by_id[sm.model_index] = &sm;
        }
    }

    // Group dynamic submodel batches by submodel_index so each moving brush has a contiguous index range
    struct DynAccum {
        u32 model_index = 0u;
        u32 first_vertex = 0u;
        u32 vertex_count = 0u;
        u32 texture_index = 0u;
        bool alpha_masked = false;
        u8 blend_mode = 0u;
        std::vector<u32> indices;
    };
    std::unordered_map<u32, std::size_t> dyn_slot_by_model;
    std::vector<DynAccum> dyn_accums;

    part.static_world_indices.reserve(mesh.indices.size());
    part.static_world_batches.reserve(mesh.batches.size());

    // Emit static worldspawn batches in two contiguous blocks:
    //   Pass 0: Opaque (blend_mode == 0)     -> Geometry 0 (OPAQUE, 1:1 prim_id == g_tri_surfaces[prim_id])
    //   Pass 1: Translucent (blend_mode > 0) -> Geometry 1 (NON_OPAQUE, skipped by shadow rays, hit by glass tracer)
    for (u32 pass = 0u; pass < 2u; ++pass) {
        const bool want_translucent = (pass == 1u);
        for (const auto& b : mesh.batches) {
            if (b.index_count == 0u || b.is_sky || b.is_decal) {
                continue;
            }
            const std::size_t end_i = std::min<std::size_t>(
                static_cast<std::size_t>(b.first_index) + b.index_count,
                mesh.indices.size()
            );
            if (end_i <= b.first_index) {
                continue;
            }
            const u32 valid_cnt = static_cast<u32>(end_i - b.first_index);

            if (b.submodel_index == 0u) {
                if ((b.blend_mode != 0u) != want_translucent) {
                    continue;
                }
                BspDrawBatch sb = b;
                sb.first_index = static_cast<u32>(part.static_world_indices.size());
                sb.index_count = valid_cnt;
                part.static_world_indices.insert(
                    part.static_world_indices.end(),
                    mesh.indices.begin() + b.first_index,
                    mesh.indices.begin() + static_cast<std::ptrdiff_t>(end_i)
                );
                part.static_world_batches.push_back(sb);
            } else if (!want_translucent) {
                auto [it, inserted] = dyn_slot_by_model.emplace(b.submodel_index, dyn_accums.size());
                if (inserted) {
                    DynAccum da{};
                    da.model_index = b.submodel_index;
                    da.texture_index = b.texture_index;
                    da.alpha_masked = b.alpha_masked;
                    da.blend_mode = b.blend_mode;
                    if (const auto sm_it = submodel_by_id.find(b.submodel_index); sm_it != submodel_by_id.end()) {
                        da.first_vertex = sm_it->second->first_vertex;
                        da.vertex_count = sm_it->second->vertex_count;
                    }
                    dyn_accums.push_back(std::move(da));
                }
                auto& da = dyn_accums[it->second];
                da.alpha_masked = da.alpha_masked || b.alpha_masked;
                da.blend_mode = std::max(da.blend_mode, b.blend_mode);
                da.indices.insert(
                    da.indices.end(),
                    mesh.indices.begin() + b.first_index,
                    mesh.indices.begin() + static_cast<std::ptrdiff_t>(end_i)
                );
            }
        }
    }

    // Sort dynamic submodels deterministically by model_index
    std::sort(dyn_accums.begin(), dyn_accums.end(), [](const DynAccum& a, const DynAccum& b) {
        return a.model_index < b.model_index;
    });
    part.dynamic_submodels.reserve(dyn_accums.size());
    for (const auto& da : dyn_accums) {
        if (da.indices.empty()) {
            continue;
        }
        BspDynamicSubmodelGeometry g{};
        g.model_index = da.model_index;
        g.first_vertex = da.first_vertex;
        g.vertex_count = da.vertex_count;
        g.first_index = static_cast<u32>(part.dynamic_submodel_indices.size());
        g.index_count = static_cast<u32>(da.indices.size());
        g.texture_index = da.texture_index;
        g.alpha_masked = da.alpha_masked;
        g.blend_mode = da.blend_mode;
        part.dynamic_submodel_indices.insert(
            part.dynamic_submodel_indices.end(),
            da.indices.begin(),
            da.indices.end()
        );
        part.dynamic_submodels.push_back(g);
    }

    return part;
}

} // namespace gsr::formats
