#include "gsr/ui/rt_options_model.hpp"

#include "gsr/core/cvar.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace gsr::ui {

namespace {

struct RtRowMeta {
    RtOptionRowId id;
    std::string_view cvar_name;
    std::string_view label;
    std::string_view description;
    bool triggers_temporal_reset;
};

constexpr std::array<RtRowMeta, kRtOptionRowCount> kRtRowTable = {{
    {RtOptionRowId::RtMode,          "r_rt_mode",          "RAY TRACING MODE",         "Classic raster, Hybrid RT (dynamic shadows/AO/reflections), or Full RT relighting", true},
    {RtOptionRowId::RtDebugView,     "r_rt_debug",         "RT GUIDE DEBUG VIEW",      "Live visualizer for depth, motion vectors, normals, roughness, albedo, and RT outputs", true},
    {RtOptionRowId::RtShadows,       "r_rt_shadows",       "RT HARDWARE SHADOWS",      "Dynamic-only shadows in Hybrid mode; sun, point, spot, and dynamic shadows in Full mode", false},
    {RtOptionRowId::RtReflections,   "r_rt_reflections",   "RT REFLECTIONS",           "Hardware ray-traced reflections on water, glass, chrome, metal, and glossy surfaces", false},
    {RtOptionRowId::RtAo,            "r_rt_ao",            "RT AMBIENT OCCLUSION",     "Short-range cosine-weighted hardware ray-traced contact grounding", false},
    {RtOptionRowId::RtGi,            "r_rt_gi",            "RT 1-BOUNCE DIFFUSE GI",   "Single-bounce diffuse global illumination (active in Full RT Relighting mode)", false},
    {RtOptionRowId::RtEmissive,      "r_rt_emissive",      "RT EMISSIVE SURFACES",     "Area illumination from lights.rad and self-lit GoldSrc brush textures", false},
    {RtOptionRowId::RtDenoiser,      "r_rt_denoiser",      "RT RAY DENOISER",          "Mutually exclusive denoiser (never stacks built-in SVGF with DLSS-RR or FSR-RR)", true},
    {RtOptionRowId::Upscaler,        "r_upscaler",         "UPSCALER / NEURAL RENDER", "Runtime-loaded super resolution or neural rendering adapter", true},
    {RtOptionRowId::UpscalerQuality, "r_upscaler_quality", "UPSCALER QUALITY PRESET",  "Internal render scale ratio (Native 1.0x down to Ultra Performance 0.333x)", true},
    {RtOptionRowId::FrameGen,        "r_frame_gen",        "FRAME GENERATION",         "Optical-flow / AI frame interpolation using pre-UI HudlessColor", true},
    {RtOptionRowId::Reflex,          "r_reflex",           "NVIDIA REFLEX LATENCY",    "Low-latency render queue pacing (automatically enabled for DLSS Frame Generation)", false}
}};

[[nodiscard]] std::string normalize_token_lower(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1u);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1u);
    }
    if (text.size() >= 2u && text.front() == '"' && text.back() == '"') {
        text.remove_prefix(1u);
        text.remove_suffix(1u);
    }
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

[[nodiscard]] std::string canonical_denoiser_token(std::string_view raw) {
    const std::string t = normalize_token_lower(raw);
    if (t == "0" || t == "off" || t == "none" || t == "disabled") return "off";
    if (t == "svgf" || t == "builtin") return "svgf";
    if (t == "dlss_rr" || t == "dlss-rr" || t == "dlss_d" || t == "rr") return "dlss_rr";
    if (t == "fsr_rr" || t == "fsr-rr" || t == "ray_regen" || t == "fsr_ray_regen") return "fsr_rr";
    return "auto";
}

[[nodiscard]] std::string canonical_upscaler_token(std::string_view raw) {
    const std::string t = normalize_token_lower(raw);
    if (t == "auto") return "auto";
    if (t == "dlss" || t == "dlss_sr" || t == "dlss-sr") return "dlss";
    if (t == "fsr" || t == "fsr4" || t == "fsr3") return "fsr";
    if (t == "dlss5" || t == "dlss_nr" || t == "dlss-nr") return "dlss5";
    return "off";
}

[[nodiscard]] std::string canonical_quality_token(std::string_view raw) {
    const std::string t = normalize_token_lower(raw);
    if (t == "0" || t == "native" || t == "dlaa" || t == "native_aa") return "native";
    if (t == "2" || t == "balanced") return "balanced";
    if (t == "3" || t == "performance" || t == "perf") return "performance";
    if (t == "4" || t == "ultra_performance" || t == "ultra" || t == "ultraperf") return "ultra_performance";
    return "quality";
}

[[nodiscard]] std::string canonical_frame_gen_token(std::string_view raw) {
    const std::string t = normalize_token_lower(raw);
    if (t == "auto") return "auto";
    if (t == "dlss_g" || t == "dlss-g" || t == "dlssg") return "dlss_g";
    if (t == "fsr_fg" || t == "fsr-fg" || t == "fsrfg") return "fsr_fg";
    return "off";
}

[[nodiscard]] std::string canonical_reflex_token(std::string_view raw) {
    const std::string t = normalize_token_lower(raw);
    if (t == "1" || t == "on" || t == "enabled") return "on";
    if (t == "2" || t == "boost" || t == "on_boost" || t == "on+boost") return "boost";
    return "off";
}

[[nodiscard]] i32 wrap_index(i32 cur, i32 delta, i32 count) noexcept {
    if (count <= 0) return 0;
    const i32 rem = (cur + delta) % count;
    return (rem < 0) ? (rem + count) : rem;
}

bool cycle_token_choices(std::string& value, const std::vector<std::string_view>& choices, i32 delta) {
    if (choices.size() <= 1u || delta == 0) {
        return false;
    }
    i32 idx = -1;
    for (std::size_t i = 0u; i < choices.size(); ++i) {
        if (choices[i] == value) {
            idx = static_cast<i32>(i);
            break;
        }
    }
    const i32 count = static_cast<i32>(choices.size());
    const i32 next_idx = (idx < 0)
        ? ((delta > 0) ? 0 : (count - 1))
        : wrap_index(idx, delta, count);
    const std::string next_val(choices[static_cast<std::size_t>(next_idx)]);
    if (next_val == value) {
        return false;
    }
    value = next_val;
    return true;
}

[[nodiscard]] bool any_upscaler_available(const RtUiCapabilities& caps) noexcept {
    return caps.dlss_sr_available || caps.fsr_upscaler_available || caps.dlss_nr_available;
}

[[nodiscard]] bool any_frame_gen_available(const RtUiCapabilities& caps) noexcept {
    return caps.dlss_g_available || caps.fsr_fg_available;
}

[[nodiscard]] std::string_view short_denoiser_badge(std::string_view token) noexcept {
    if (token == "dlss_rr") return "DLSS-RR";
    if (token == "fsr_rr")  return "FSR-RR";
    if (token == "svgf")    return "SVGF";
    if (token == "off")     return "RAW RT";
    return "AUTO";
}

[[nodiscard]] std::string_view short_upscaler_badge(std::string_view token) noexcept {
    if (token == "dlss")  return "DLSS-SR";
    if (token == "fsr")   return "FSR";
    if (token == "dlss5") return "DLSS 5";
    return "NATIVE";
}

[[nodiscard]] std::string_view short_fg_badge(std::string_view token) noexcept {
    if (token == "dlss_g") return "DLSS-G";
    if (token == "fsr_fg") return "FSR-FG";
    return "";
}

[[nodiscard]] const RtRowMeta& row_meta(RtOptionRowId row_id) noexcept {
    const std::size_t idx = static_cast<std::size_t>(row_id);
    if (idx < kRtRowTable.size()) {
        return kRtRowTable[idx];
    }
    return kRtRowTable[0];
}

} // namespace

std::string_view rt_option_cvar_name(RtOptionRowId row_id) noexcept {
    return row_meta(row_id).cvar_name;
}

std::string_view rt_option_label(RtOptionRowId row_id) noexcept {
    return row_meta(row_id).label;
}

std::string_view rt_option_description(RtOptionRowId row_id) noexcept {
    return row_meta(row_id).description;
}

bool rt_option_triggers_temporal_reset(RtOptionRowId row_id) noexcept {
    return row_meta(row_id).triggers_temporal_reset;
}

std::string_view format_rt_mode_label(i32 mode) noexcept {
    switch (mode) {
        case 1:  return "HYBRID ENHANCEMENT";
        case 2:  return "FULL RT RELIGHTING";
        default: return "OFF (CLASSIC RASTER)";
    }
}

std::string_view format_rt_debug_label(i32 debug_view) noexcept {
    switch (debug_view) {
        case 1:  return "1 - LINEAR DEPTH";
        case 2:  return "2 - MOTION VECTORS";
        case 3:  return "3 - WORLD NORMALS";
        case 4:  return "4 - ROUGHNESS";
        case 5:  return "5 - DIFFUSE ALBEDO";
        case 6:  return "6 - SPECULAR ALBEDO (F0)";
        case 7:  return "7 - SPECULAR HIT DIST";
        case 8:  return "8 - REACTIVE MASK";
        case 9:  return "9 - RAW NOISY RT";
        case 10: return "10 - DENOISED RT";
        default: return "OFF (COMPOSITE)";
    }
}

std::string_view format_rt_denoiser_label(std::string_view token) noexcept {
    const std::string t = canonical_denoiser_token(token);
    if (t == "off")     return "OFF (RAW NOISY)";
    if (t == "svgf")    return "BUILT-IN SVGF";
    if (t == "dlss_rr") return "NVIDIA DLSS-RR";
    if (t == "fsr_rr")  return "AMD FSR RAY REGEN";
    return "AUTO (BEST AVAILABLE)";
}

std::string_view format_upscaler_label(std::string_view token) noexcept {
    const std::string t = canonical_upscaler_token(token);
    if (t == "auto")  return "AUTO (BEST AVAILABLE)";
    if (t == "dlss")  return "NVIDIA DLSS-SR";
    if (t == "fsr")   return "AMD FSR 4 / 3.1";
    if (t == "dlss5") return "NVIDIA DLSS 5 (NEURAL)";
    return "OFF (NATIVE)";
}

std::string_view format_upscaler_quality_label(std::string_view token) noexcept {
    const std::string t = canonical_quality_token(token);
    if (t == "native")            return "NATIVE AA (1.00X)";
    if (t == "balanced")          return "BALANCED (0.58X)";
    if (t == "performance")       return "PERFORMANCE (0.50X)";
    if (t == "ultra_performance") return "ULTRA PERF (0.33X)";
    return "QUALITY (0.67X)";
}

std::string_view format_frame_gen_label(std::string_view token) noexcept {
    const std::string t = canonical_frame_gen_token(token);
    if (t == "auto")   return "AUTO (BEST AVAILABLE)";
    if (t == "dlss_g") return "NVIDIA DLSS-G";
    if (t == "fsr_fg") return "AMD FSR FRAME GEN";
    return "OFF";
}

std::string_view format_reflex_label(std::string_view token) noexcept {
    const std::string t = canonical_reflex_token(token);
    if (t == "on")    return "ON";
    if (t == "boost") return "ON + BOOST";
    return "OFF";
}

std::string normalize_rt_option_token(RtOptionRowId row_id, std::string_view raw_value) {
    switch (row_id) {
        case RtOptionRowId::RtMode: {
            const std::string t = normalize_token_lower(raw_value);
            if (t == "1" || t == "hybrid") return "1";
            if (t == "2" || t == "full" || t == "relight") return "2";
            return "0";
        }
        case RtOptionRowId::RtDebugView: {
            const std::string t = normalize_token_lower(raw_value);
            char* end_ptr = nullptr;
            const long v = std::strtol(t.c_str(), &end_ptr, 10);
            if (end_ptr == t.c_str()) return "0";
            return std::to_string(std::clamp(static_cast<i32>(v), 0, 10));
        }
        case RtOptionRowId::RtShadows:
        case RtOptionRowId::RtReflections:
        case RtOptionRowId::RtAo:
        case RtOptionRowId::RtGi:
        case RtOptionRowId::RtEmissive: {
            const std::string t = normalize_token_lower(raw_value);
            const bool on = !(t == "0" || t == "off" || t == "false" || t == "no");
            return on ? "1" : "0";
        }
        case RtOptionRowId::RtDenoiser:
            return canonical_denoiser_token(raw_value);
        case RtOptionRowId::Upscaler:
            return canonical_upscaler_token(raw_value);
        case RtOptionRowId::UpscalerQuality:
            return canonical_quality_token(raw_value);
        case RtOptionRowId::FrameGen:
            return canonical_frame_gen_token(raw_value);
        case RtOptionRowId::Reflex:
            return canonical_reflex_token(raw_value);
        case RtOptionRowId::Count:
            break;
    }
    return {};
}

bool rt_caps_can_trace(const RtUiCapabilities& caps) noexcept {
    return caps.hardware_rt_supported && caps.inline_ray_query_supported;
}

std::string_view resolve_effective_denoiser_token(
    const RtOptionsState& state,
    const RtUiCapabilities& caps
) noexcept {
    if (state.rt_mode <= 0 || !rt_caps_can_trace(caps)) {
        return "off";
    }
    const std::string req = canonical_denoiser_token(state.rt_denoiser);
    if (req == "off") return "off";
    if (req == "svgf") return "svgf";
    if (req == "dlss_rr") {
        return caps.dlss_rr_available ? std::string_view("dlss_rr") : std::string_view("svgf");
    }
    if (req == "fsr_rr") {
        return caps.fsr_ray_regen_available ? std::string_view("fsr_rr") : std::string_view("svgf");
    }
    if (caps.dlss_rr_available) return "dlss_rr";
    if (caps.fsr_ray_regen_available) return "fsr_rr";
    return "svgf";
}

std::string_view resolve_effective_upscaler_token(
    const RtOptionsState& state,
    const RtUiCapabilities& caps
) noexcept {
    const std::string req = canonical_upscaler_token(state.upscaler);
    if (req == "off") return "off";
    if (req == "dlss") return caps.dlss_sr_available ? std::string_view("dlss") : std::string_view("off");
    if (req == "fsr") return caps.fsr_upscaler_available ? std::string_view("fsr") : std::string_view("off");
    if (req == "dlss5") return caps.dlss_nr_available ? std::string_view("dlss5") : std::string_view("off");
    if (caps.dlss_sr_available) return "dlss";
    if (caps.fsr_upscaler_available) return "fsr";
    return "off";
}

std::string_view resolve_effective_frame_gen_token(
    const RtOptionsState& state,
    const RtUiCapabilities& caps
) noexcept {
    const std::string req = canonical_frame_gen_token(state.frame_gen);
    if (req == "off") return "off";
    if (req == "dlss_g") return caps.dlss_g_available ? std::string_view("dlss_g") : std::string_view("off");
    if (req == "fsr_fg") return caps.fsr_fg_available ? std::string_view("fsr_fg") : std::string_view("off");
    if (caps.dlss_g_available) return "dlss_g";
    if (caps.fsr_fg_available) return "fsr_fg";
    return "off";
}

bool is_rt_option_row_interactive(
    RtOptionRowId row_id,
    const RtOptionsState& state,
    const RtUiCapabilities& caps
) noexcept {
    const bool hw_rt = rt_caps_can_trace(caps);
    const bool rt_on = hw_rt && (state.rt_mode > 0);
    switch (row_id) {
        case RtOptionRowId::RtMode:
            return hw_rt;
        case RtOptionRowId::RtDebugView:
        case RtOptionRowId::RtShadows:
        case RtOptionRowId::RtReflections:
        case RtOptionRowId::RtAo:
        case RtOptionRowId::RtEmissive:
        case RtOptionRowId::RtDenoiser:
            return rt_on;
        case RtOptionRowId::RtGi:
            return hw_rt && (state.rt_mode >= 2);
        case RtOptionRowId::Upscaler:
            return any_upscaler_available(caps);
        case RtOptionRowId::UpscalerQuality:
            return any_upscaler_available(caps) && (resolve_effective_upscaler_token(state, caps) != "off");
        case RtOptionRowId::FrameGen:
            return any_frame_gen_available(caps);
        case RtOptionRowId::Reflex:
            return caps.reflex_available || caps.dlss_g_available;
        case RtOptionRowId::Count:
            return false;
    }
    return false;
}

bool cycle_rt_option_row(
    RtOptionsState& state,
    RtOptionRowId row_id,
    i32 delta,
    const RtUiCapabilities& caps
) {
    if (delta == 0 || !is_rt_option_row_interactive(row_id, state, caps)) {
        return false;
    }

    switch (row_id) {
        case RtOptionRowId::RtMode: {
            const i32 cur = std::clamp(state.rt_mode, 0, 2);
            const i32 next = wrap_index(cur, delta, 3);
            if (next == state.rt_mode) return false;
            state.rt_mode = next;
            if (state.rt_mode == 0) {
                state.rt_debug = 0;
            }
            return true;
        }
        case RtOptionRowId::RtDebugView: {
            const i32 cur = std::clamp(state.rt_debug, 0, 10);
            const i32 next = wrap_index(cur, delta, 11);
            if (next == state.rt_debug) return false;
            state.rt_debug = next;
            return true;
        }
        case RtOptionRowId::RtShadows:
            state.rt_shadows = !state.rt_shadows;
            return true;
        case RtOptionRowId::RtReflections:
            state.rt_reflections = !state.rt_reflections;
            return true;
        case RtOptionRowId::RtAo:
            state.rt_ao = !state.rt_ao;
            return true;
        case RtOptionRowId::RtGi:
            state.rt_gi = !state.rt_gi;
            return true;
        case RtOptionRowId::RtEmissive:
            state.rt_emissive = !state.rt_emissive;
            return true;
        case RtOptionRowId::RtDenoiser: {
            state.rt_denoiser = canonical_denoiser_token(state.rt_denoiser);
            std::vector<std::string_view> choices;
            choices.reserve(5u);
            choices.push_back("auto");
            choices.push_back("svgf");
            if (caps.dlss_rr_available) choices.push_back("dlss_rr");
            if (caps.fsr_ray_regen_available) choices.push_back("fsr_rr");
            choices.push_back("off");
            return cycle_token_choices(state.rt_denoiser, choices, delta);
        }
        case RtOptionRowId::Upscaler: {
            state.upscaler = canonical_upscaler_token(state.upscaler);
            std::vector<std::string_view> choices;
            choices.reserve(5u);
            choices.push_back("off");
            if (any_upscaler_available(caps)) choices.push_back("auto");
            if (caps.dlss_sr_available) choices.push_back("dlss");
            if (caps.fsr_upscaler_available) choices.push_back("fsr");
            if (caps.dlss_nr_available) choices.push_back("dlss5");
            return cycle_token_choices(state.upscaler, choices, delta);
        }
        case RtOptionRowId::UpscalerQuality: {
            state.upscaler_quality = canonical_quality_token(state.upscaler_quality);
            const std::vector<std::string_view> choices = {
                "native", "quality", "balanced", "performance", "ultra_performance"
            };
            return cycle_token_choices(state.upscaler_quality, choices, delta);
        }
        case RtOptionRowId::FrameGen: {
            state.frame_gen = canonical_frame_gen_token(state.frame_gen);
            std::vector<std::string_view> choices;
            choices.reserve(4u);
            choices.push_back("off");
            if (any_frame_gen_available(caps)) choices.push_back("auto");
            if (caps.dlss_g_available) choices.push_back("dlss_g");
            if (caps.fsr_fg_available) choices.push_back("fsr_fg");
            const bool changed = cycle_token_choices(state.frame_gen, choices, delta);
            // DLSS-G requires NVIDIA Reflex (RAY_TRACING.md Section 8).
            if (changed && resolve_effective_frame_gen_token(state, caps) == "dlss_g" &&
                canonical_reflex_token(state.reflex) == "off") {
                state.reflex = "on";
            }
            return changed;
        }
        case RtOptionRowId::Reflex: {
            state.reflex = canonical_reflex_token(state.reflex);
            const bool dlss_g_active = (resolve_effective_frame_gen_token(state, caps) == "dlss_g");
            std::vector<std::string_view> choices;
            if (!dlss_g_active) {
                choices.push_back("off");
            }
            choices.push_back("on");
            choices.push_back("boost");
            return cycle_token_choices(state.reflex, choices, delta);
        }
        case RtOptionRowId::Count:
            return false;
    }
    return false;
}

RtStatusBadge format_rt_status_badge(
    const RtOptionsState& state,
    const RtUiCapabilities& caps
) {
    RtStatusBadge badge{};
    const bool hw_rt = rt_caps_can_trace(caps);
    const bool rt_requested = (state.rt_mode > 0);
    const std::string_view eff_denoiser = resolve_effective_denoiser_token(state, caps);
    const std::string_view eff_upscaler = resolve_effective_upscaler_token(state, caps);
    const std::string_view eff_fg = resolve_effective_frame_gen_token(state, caps);

    badge.rt_active = rt_requested && hw_rt && caps.rt_pipeline_ready;
    badge.svgf_bypassed_for_ai_denoiser =
        badge.rt_active && (eff_denoiser == "dlss_rr" || eff_denoiser == "fsr_rr");

    const std::string req_denoiser = canonical_denoiser_token(state.rt_denoiser);
    const std::string req_upscaler = canonical_upscaler_token(state.upscaler);
    const std::string req_fg = canonical_frame_gen_token(state.frame_gen);

    const bool denoiser_fallback = rt_requested && hw_rt && (
        (req_denoiser == "dlss_rr" && !caps.dlss_rr_available) ||
        (req_denoiser == "fsr_rr" && !caps.fsr_ray_regen_available)
    );
    const bool upscaler_fallback =
        (req_upscaler == "dlss" && !caps.dlss_sr_available) ||
        (req_upscaler == "fsr" && !caps.fsr_upscaler_available) ||
        (req_upscaler == "dlss5" && !caps.dlss_nr_available);
    const bool fg_fallback =
        (req_fg == "dlss_g" && !caps.dlss_g_available) ||
        (req_fg == "fsr_fg" && !caps.fsr_fg_available);

    if (!rt_requested) {
        badge.severity = (upscaler_fallback || fg_fallback)
            ? RtBadgeSeverity::Warning
            : ((eff_upscaler != "off" || eff_fg != "off") ? RtBadgeSeverity::Active : RtBadgeSeverity::Neutral);
        badge.headline = "CLASSIC RASTER (RT OFF)";
        if (eff_upscaler != "off") {
            badge.headline += " + ";
            badge.headline += short_upscaler_badge(eff_upscaler);
        }
        if (eff_fg != "off") {
            badge.headline += " + ";
            badge.headline += short_fg_badge(eff_fg);
        }
    } else if (!hw_rt) {
        badge.severity = RtBadgeSeverity::Unavailable;
        badge.headline = "HARDWARE RT UNAVAILABLE (CLASSIC RASTER FALLBACK)";
    } else if (!caps.rt_pipeline_ready) {
        badge.severity = RtBadgeSeverity::Warning;
        badge.headline = "INLINE RT HARDWARE READY (PIPELINE INACTIVE)";
    } else {
        badge.severity = (denoiser_fallback || upscaler_fallback || fg_fallback)
            ? RtBadgeSeverity::Warning
            : RtBadgeSeverity::Active;
        badge.headline = (state.rt_mode >= 2) ? "FULL RT" : "HYBRID RT";
        badge.headline += " + ";
        badge.headline += short_denoiser_badge(eff_denoiser);
        if (badge.svgf_bypassed_for_ai_denoiser) {
            badge.headline += " (SVGF BYPASSED)";
        }
        if (eff_upscaler != "off") {
            badge.headline += " + ";
            badge.headline += short_upscaler_badge(eff_upscaler);
        }
        if (eff_fg != "off") {
            badge.headline += " + ";
            badge.headline += short_fg_badge(eff_fg);
        }
    }

    std::string detail;
    if (!caps.backend_name.empty()) {
        detail += caps.backend_name;
    }
    if (!caps.adapter_name.empty()) {
        if (!detail.empty()) detail += " | ";
        detail += caps.adapter_name;
    }
    if (caps.dxr_tier >= 11u) {
        if (!detail.empty()) detail += " | ";
        detail += "DXR 1.1";
    } else if (caps.apple_metal_rt_available) {
        if (!detail.empty()) detail += " | ";
        detail += "APPLE METAL RT";
    } else if (hw_rt) {
        if (!detail.empty()) detail += " | ";
        detail += "INLINE RAYQUERY";
    } else {
        if (!detail.empty()) detail += " | ";
        detail += "NO INLINE RAYQUERY";
    }

    if (caps.render_width > 0u && caps.render_height > 0u &&
        caps.display_width > 0u && caps.display_height > 0u) {
        detail += " | ";
        detail += std::to_string(caps.render_width) + "x" + std::to_string(caps.render_height);
        if (caps.render_width != caps.display_width || caps.render_height != caps.display_height) {
            detail += " -> " + std::to_string(caps.display_width) + "x" + std::to_string(caps.display_height);
        }
    }

    if (denoiser_fallback) {
        detail += " | AI DENOISER FALLBACK TO SVGF";
    } else if (!caps.active_status_note.empty()) {
        detail += " | " + caps.active_status_note;
    }
    badge.detail = std::move(detail);
    return badge;
}

RtOptionRowView build_rt_option_row_view(
    RtOptionRowId row_id,
    const RtOptionsState& state,
    const RtUiCapabilities& caps
) {
    RtOptionRowView view{};
    const RtRowMeta& meta = row_meta(row_id);
    view.id = row_id;
    view.cvar_name = meta.cvar_name;
    view.label = meta.label;
    view.description = meta.description;
    view.interactive = is_rt_option_row_interactive(row_id, state, caps);
    view.requires_temporal_reset = meta.triggers_temporal_reset;

    const bool hw_rt = rt_caps_can_trace(caps);

    switch (row_id) {
        case RtOptionRowId::RtMode: {
            const i32 mode = std::clamp(state.rt_mode, 0, 2);
            view.value_token = std::to_string(mode);
            view.value_label = std::string(format_rt_mode_label(mode));
            if (!hw_rt) {
                view.availability_hint = "REQUIRES INLINE RAY-TRACING GPU";
            } else if (mode > 0 && !caps.rt_pipeline_ready) {
                view.availability_hint = "RT PIPELINE NOT ACTIVE ON CURRENT BACKEND";
            }
            break;
        }
        case RtOptionRowId::RtDebugView: {
            const i32 dbg = std::clamp(state.rt_debug, 0, 10);
            view.value_token = std::to_string(dbg);
            view.value_label = std::string(format_rt_debug_label(dbg));
            if (!hw_rt) view.availability_hint = "REQUIRES INLINE RAY-TRACING GPU";
            else if (state.rt_mode <= 0) view.availability_hint = "REQUIRES RT MODE > 0";
            break;
        }
        case RtOptionRowId::RtShadows:
            view.value_token = state.rt_shadows ? "1" : "0";
            view.value_label = state.rt_shadows ? "ON" : "OFF";
            if (!hw_rt) view.availability_hint = "REQUIRES INLINE RAY-TRACING GPU";
            else if (state.rt_mode <= 0) view.availability_hint = "REQUIRES RT MODE > 0";
            else if (state.rt_mode == 1) view.availability_hint = "DYNAMIC LIGHTS ONLY (HYBRID)";
            break;
        case RtOptionRowId::RtReflections:
            view.value_token = state.rt_reflections ? "1" : "0";
            view.value_label = state.rt_reflections ? "ON" : "OFF";
            if (!hw_rt) view.availability_hint = "REQUIRES INLINE RAY-TRACING GPU";
            else if (state.rt_mode <= 0) view.availability_hint = "REQUIRES RT MODE > 0";
            break;
        case RtOptionRowId::RtAo:
            view.value_token = state.rt_ao ? "1" : "0";
            view.value_label = state.rt_ao ? "ON" : "OFF";
            if (!hw_rt) view.availability_hint = "REQUIRES INLINE RAY-TRACING GPU";
            else if (state.rt_mode <= 0) view.availability_hint = "REQUIRES RT MODE > 0";
            break;
        case RtOptionRowId::RtGi:
            view.value_token = state.rt_gi ? "1" : "0";
            view.value_label = state.rt_gi ? "ON" : "OFF";
            if (!hw_rt) view.availability_hint = "REQUIRES INLINE RAY-TRACING GPU";
            else if (state.rt_mode < 2) view.availability_hint = "REQUIRES FULL RT RELIGHTING (MODE 2)";
            break;
        case RtOptionRowId::RtEmissive:
            view.value_token = state.rt_emissive ? "1" : "0";
            view.value_label = state.rt_emissive ? "ON" : "OFF";
            if (!hw_rt) view.availability_hint = "REQUIRES INLINE RAY-TRACING GPU";
            else if (state.rt_mode <= 0) view.availability_hint = "REQUIRES RT MODE > 0";
            break;
        case RtOptionRowId::RtDenoiser: {
            view.value_token = canonical_denoiser_token(state.rt_denoiser);
            view.value_label = std::string(format_rt_denoiser_label(view.value_token));
            if (!hw_rt) {
                view.availability_hint = "REQUIRES INLINE RAY-TRACING GPU";
            } else if (state.rt_mode <= 0) {
                view.availability_hint = "REQUIRES RT MODE > 0";
            } else {
                const std::string_view eff = resolve_effective_denoiser_token(state, caps);
                if (view.value_token == "auto") {
                    view.availability_hint = std::string("ACTIVE: ") + std::string(short_denoiser_badge(eff));
                } else if (eff != view.value_token) {
                    view.availability_hint = "FALLBACK ACTIVE: SVGF";
                } else if (eff == "dlss_rr" || eff == "fsr_rr") {
                    view.availability_hint = "BUILT-IN SVGF BYPASSED";
                }
            }
            break;
        }
        case RtOptionRowId::Upscaler: {
            view.value_token = canonical_upscaler_token(state.upscaler);
            view.value_label = std::string(format_upscaler_label(view.value_token));
            if (!any_upscaler_available(caps)) {
                view.availability_hint = "NO UPSCALER RUNTIME LOADED";
            } else {
                const std::string_view eff = resolve_effective_upscaler_token(state, caps);
                if (view.value_token == "auto" && eff != "off") {
                    view.availability_hint = std::string("ACTIVE: ") + std::string(short_upscaler_badge(eff));
                } else if (view.value_token != "off" && eff == "off") {
                    view.availability_hint = "SELECTED RUNTIME UNAVAILABLE (NATIVE)";
                }
            }
            break;
        }
        case RtOptionRowId::UpscalerQuality: {
            view.value_token = canonical_quality_token(state.upscaler_quality);
            view.value_label = std::string(format_upscaler_quality_label(view.value_token));
            if (!view.interactive) {
                view.availability_hint = "REQUIRES ACTIVE UPSCALER";
            }
            break;
        }
        case RtOptionRowId::FrameGen: {
            view.value_token = canonical_frame_gen_token(state.frame_gen);
            view.value_label = std::string(format_frame_gen_label(view.value_token));
            if (!any_frame_gen_available(caps)) {
                view.availability_hint = "NO FRAME GEN RUNTIME LOADED";
            } else {
                const std::string_view eff = resolve_effective_frame_gen_token(state, caps);
                if (view.value_token == "auto" && eff != "off") {
                    view.availability_hint = std::string("ACTIVE: ") + std::string(short_fg_badge(eff));
                } else if (view.value_token != "off" && eff == "off") {
                    view.availability_hint = "SELECTED RUNTIME UNAVAILABLE";
                }
            }
            break;
        }
        case RtOptionRowId::Reflex: {
            view.value_token = canonical_reflex_token(state.reflex);
            view.value_label = std::string(format_reflex_label(view.value_token));
            if (!view.interactive) {
                view.availability_hint = "REQUIRES NVIDIA REFLEX RUNTIME";
            } else if (resolve_effective_frame_gen_token(state, caps) == "dlss_g") {
                view.availability_hint = "REQUIRED BY DLSS FRAME GENERATION";
            }
            break;
        }
        case RtOptionRowId::Count:
            break;
    }

    return view;
}

std::array<RtOptionRowView, kRtOptionRowCount> build_rt_option_rows(
    const RtOptionsState& state,
    const RtUiCapabilities& caps
) {
    std::array<RtOptionRowView, kRtOptionRowCount> rows{};
    for (std::size_t i = 0u; i < kRtOptionRowCount; ++i) {
        rows[i] = build_rt_option_row_view(static_cast<RtOptionRowId>(i), state, caps);
    }
    return rows;
}

std::string serialize_rt_option_cvar_command(
    RtOptionRowId row_id,
    const RtOptionsState& state
) {
    const std::string_view cvar = rt_option_cvar_name(row_id);
    std::string val;
    switch (row_id) {
        case RtOptionRowId::RtMode:          val = std::to_string(std::clamp(state.rt_mode, 0, 2)); break;
        case RtOptionRowId::RtDebugView:     val = std::to_string(std::clamp(state.rt_debug, 0, 10)); break;
        case RtOptionRowId::RtShadows:       val = state.rt_shadows ? "1" : "0"; break;
        case RtOptionRowId::RtReflections:   val = state.rt_reflections ? "1" : "0"; break;
        case RtOptionRowId::RtAo:            val = state.rt_ao ? "1" : "0"; break;
        case RtOptionRowId::RtGi:            val = state.rt_gi ? "1" : "0"; break;
        case RtOptionRowId::RtEmissive:      val = state.rt_emissive ? "1" : "0"; break;
        case RtOptionRowId::RtDenoiser:      val = canonical_denoiser_token(state.rt_denoiser); break;
        case RtOptionRowId::Upscaler:        val = canonical_upscaler_token(state.upscaler); break;
        case RtOptionRowId::UpscalerQuality: val = canonical_quality_token(state.upscaler_quality); break;
        case RtOptionRowId::FrameGen:        val = canonical_frame_gen_token(state.frame_gen); break;
        case RtOptionRowId::Reflex:          val = canonical_reflex_token(state.reflex); break;
        case RtOptionRowId::Count:           return {};
    }
    return std::string(cvar) + " \"" + val + "\"";
}

std::vector<std::string> serialize_rt_cvar_commands(const RtOptionsState& state) {
    std::vector<std::string> cmds;
    cmds.reserve(kRtOptionRowCount);
    for (std::size_t i = 0u; i < kRtOptionRowCount; ++i) {
        cmds.push_back(serialize_rt_option_cvar_command(static_cast<RtOptionRowId>(i), state));
    }
    return cmds;
}

std::string serialize_rt_cvar_script(const RtOptionsState& state) {
    std::ostringstream oss;
    for (std::size_t i = 0u; i < kRtOptionRowCount; ++i) {
        oss << serialize_rt_option_cvar_command(static_cast<RtOptionRowId>(i), state) << '\n';
    }
    return oss.str();
}

void load_rt_options_from_console(const core::Console& console, RtOptionsState& out_state) {
    out_state.rt_mode          = std::clamp(console.get_int("r_rt_mode", 0), 0, 2);
    out_state.rt_debug         = std::clamp(console.get_int("r_rt_debug", 0), 0, 10);
    out_state.rt_shadows       = console.get_bool("r_rt_shadows", true);
    out_state.rt_reflections   = console.get_bool("r_rt_reflections", true);
    out_state.rt_ao            = console.get_bool("r_rt_ao", true);
    out_state.rt_gi            = console.get_bool("r_rt_gi", true);
    out_state.rt_emissive      = console.get_bool("r_rt_emissive", true);
    out_state.rt_denoiser      = canonical_denoiser_token(console.get_string("r_rt_denoiser", "auto"));
    out_state.upscaler         = canonical_upscaler_token(console.get_string("r_upscaler", "off"));
    out_state.upscaler_quality = canonical_quality_token(console.get_string("r_upscaler_quality", "quality"));
    out_state.frame_gen        = canonical_frame_gen_token(console.get_string("r_frame_gen", "off"));
    out_state.reflex           = canonical_reflex_token(console.get_string("r_reflex", "off"));
}

u32 apply_rt_options_to_console(const RtOptionsState& state, core::Console& console) {
    u32 applied = 0u;
    auto set_one = [&](std::string_view name, std::string_view value) {
        if (console.set_cvar(name, value, false)) {
            ++applied;
        }
    };
    set_one("r_rt_mode",          std::to_string(std::clamp(state.rt_mode, 0, 2)));
    set_one("r_rt_debug",         std::to_string(std::clamp(state.rt_debug, 0, 10)));
    set_one("r_rt_shadows",       state.rt_shadows ? "1" : "0");
    set_one("r_rt_reflections",   state.rt_reflections ? "1" : "0");
    set_one("r_rt_ao",            state.rt_ao ? "1" : "0");
    set_one("r_rt_gi",            state.rt_gi ? "1" : "0");
    set_one("r_rt_emissive",      state.rt_emissive ? "1" : "0");
    set_one("r_rt_denoiser",      canonical_denoiser_token(state.rt_denoiser));
    set_one("r_upscaler",         canonical_upscaler_token(state.upscaler));
    set_one("r_upscaler_quality", canonical_quality_token(state.upscaler_quality));
    set_one("r_frame_gen",        canonical_frame_gen_token(state.frame_gen));
    set_one("r_reflex",           canonical_reflex_token(state.reflex));
    return applied;
}

} // namespace gsr::ui
