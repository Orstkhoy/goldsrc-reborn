#pragma once

#include "gsr/core/types.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::core {
class Console;
} // namespace gsr::core

namespace gsr::ui {

// =============================================================================
// Ray Tracing & Upscaling Options UI Model (Platform-Neutral C++20)
//
// Shared by:
//   - VGUI2 Options dialog (vgui_options_menus.cpp)
//   - Windows Rust Launcher (via FFI bridge)
//   - Android Compose Settings UI (via JNI bridge)
//
// DAG Invariant (AGENTS.md Section 2):
//   Depends ONLY on gsr_core (never gsr_rhi). All GPU/adapter capabilities are
//   passed via plain POD fields in RtUiCapabilities.
// =============================================================================

enum class RtOptionRowId : u8 {
    RtMode = 0,          // r_rt_mode
    RtDebugView = 1,     // r_rt_debug
    RtShadows = 2,       // r_rt_shadows
    RtReflections = 3,   // r_rt_reflections
    RtAo = 4,            // r_rt_ao
    RtGi = 5,            // r_rt_gi
    RtEmissive = 6,      // r_rt_emissive
    RtDenoiser = 7,      // r_rt_denoiser
    Upscaler = 8,        // r_upscaler
    UpscalerQuality = 9, // r_upscaler_quality
    FrameGen = 10,       // r_frame_gen
    Reflex = 11,         // r_reflex
    Count = 12
};

inline constexpr std::size_t kRtOptionRowCount = static_cast<std::size_t>(RtOptionRowId::Count);

// Plain POD hardware/runtime capability snapshot bridged from RHI / launcher.
struct RtUiCapabilities {
    bool hardware_rt_supported = false;
    bool inline_ray_query_supported = false;
    bool rt_pipeline_ready = false;
    u32 dxr_tier = 0u; // 0 = unsupported, 10 = DXR 1.0, 11 = DXR 1.1
    bool dlss_rr_available = false;
    bool dlss_sr_available = false;
    bool dlss_g_available = false;
    bool dlss_nr_available = false;
    bool reflex_available = false;
    bool fsr_upscaler_available = false;
    bool fsr_fg_available = false;
    bool fsr_ray_regen_available = false;
    bool apple_metal_rt_available = false;
    u32 render_width = 0u;
    u32 render_height = 0u;
    u32 display_width = 0u;
    u32 display_height = 0u;
    std::string backend_name;      // e.g. "DIRECTX 12", "VULKAN", "METAL", "NULL"
    std::string adapter_name;      // e.g. "NVIDIA GeForce RTX 5070 Ti", "Apple M3 Max"
    std::string active_status_note; // Optional backend status override
};

// All 12 Ray Tracing / Denoiser / Upscaler / Frame Gen / Reflex CVar values.
struct RtOptionsState {
    i32 rt_mode = 0;                          // r_rt_mode: 0=Off, 1=Hybrid, 2=Full Relight
    i32 rt_debug = 0;                         // r_rt_debug: 0..10
    bool rt_shadows = true;                   // r_rt_shadows: 0/1
    bool rt_reflections = true;               // r_rt_reflections: 0/1
    bool rt_ao = true;                        // r_rt_ao: 0/1
    bool rt_gi = true;                        // r_rt_gi: 0/1
    bool rt_emissive = true;                  // r_rt_emissive: 0/1
    std::string rt_denoiser = "auto";         // r_rt_denoiser: auto|off|svgf|dlss_rr|fsr_rr
    std::string upscaler = "off";             // r_upscaler: off|auto|dlss|fsr|dlss5
    std::string upscaler_quality = "quality"; // r_upscaler_quality: native|quality|balanced|performance|ultra_performance
    std::string frame_gen = "off";            // r_frame_gen: off|auto|dlss_g|fsr_fg
    std::string reflex = "off";               // r_reflex: off|on|boost
};

enum class RtBadgeSeverity : u8 {
    Neutral = 0,     // Classic raster baseline (r_rt_mode 0)
    Active = 1,      // Hardware RT and/or AI upscaler active
    Warning = 2,     // Requested feature falling back (e.g. DLSS-RR unavailable -> SVGF)
    Unavailable = 3  // GPU/backend does not support inline ray tracing
};

struct RtStatusBadge {
    RtBadgeSeverity severity = RtBadgeSeverity::Neutral;
    std::string headline;
    std::string detail;
    bool rt_active = false;
    bool svgf_bypassed_for_ai_denoiser = false;
};

struct RtOptionRowView {
    RtOptionRowId id = RtOptionRowId::RtMode;
    std::string_view cvar_name;
    std::string_view label;
    std::string_view description;
    std::string value_token;       // Canonical CVar token (e.g. "1", "dlss_rr", "quality")
    std::string value_label;       // Human-readable UI text (e.g. "HYBRID", "DLSS-RR")
    std::string availability_hint; // Empty when active; gate/fallback notice otherwise
    bool interactive = true;       // False when gated by hardware caps or parent option
    bool requires_temporal_reset = false;
};

// -----------------------------------------------------------------------------
// Static Metadata & Human-Readable Labels
// -----------------------------------------------------------------------------

[[nodiscard]] std::string_view rt_option_cvar_name(RtOptionRowId row_id) noexcept;
[[nodiscard]] std::string_view rt_option_label(RtOptionRowId row_id) noexcept;
[[nodiscard]] std::string_view rt_option_description(RtOptionRowId row_id) noexcept;
[[nodiscard]] bool rt_option_triggers_temporal_reset(RtOptionRowId row_id) noexcept;

[[nodiscard]] std::string_view format_rt_mode_label(i32 mode) noexcept;
[[nodiscard]] std::string_view format_rt_debug_label(i32 debug_view) noexcept;
[[nodiscard]] std::string_view format_rt_denoiser_label(std::string_view token) noexcept;
[[nodiscard]] std::string_view format_upscaler_label(std::string_view token) noexcept;
[[nodiscard]] std::string_view format_upscaler_quality_label(std::string_view token) noexcept;
[[nodiscard]] std::string_view format_frame_gen_label(std::string_view token) noexcept;
[[nodiscard]] std::string_view format_reflex_label(std::string_view token) noexcept;

[[nodiscard]] std::string normalize_rt_option_token(RtOptionRowId row_id, std::string_view raw_value);

// -----------------------------------------------------------------------------
// Capability Gating, Effective Resolution & Mutual-Exclusion Helpers
// -----------------------------------------------------------------------------

[[nodiscard]] bool rt_caps_can_trace(const RtUiCapabilities& caps) noexcept;
[[nodiscard]] bool is_rt_option_row_interactive(
    RtOptionRowId row_id,
    const RtOptionsState& state,
    const RtUiCapabilities& caps
) noexcept;

// Mirrors RAY_TRACING.md Section 5 denoiser mutual exclusion (never stacks SVGF with AI denoisers).
[[nodiscard]] std::string_view resolve_effective_denoiser_token(
    const RtOptionsState& state,
    const RtUiCapabilities& caps
) noexcept;
[[nodiscard]] std::string_view resolve_effective_upscaler_token(
    const RtOptionsState& state,
    const RtUiCapabilities& caps
) noexcept;
[[nodiscard]] std::string_view resolve_effective_frame_gen_token(
    const RtOptionsState& state,
    const RtUiCapabilities& caps
) noexcept;

// -----------------------------------------------------------------------------
// Free-Function State Operations (Cycling, Badges, Row Views, CVar Serialization)
// -----------------------------------------------------------------------------

bool cycle_rt_option_row(
    RtOptionsState& state,
    RtOptionRowId row_id,
    i32 delta,
    const RtUiCapabilities& caps
);

[[nodiscard]] RtStatusBadge format_rt_status_badge(
    const RtOptionsState& state,
    const RtUiCapabilities& caps
);

[[nodiscard]] RtOptionRowView build_rt_option_row_view(
    RtOptionRowId row_id,
    const RtOptionsState& state,
    const RtUiCapabilities& caps
);

[[nodiscard]] std::array<RtOptionRowView, kRtOptionRowCount> build_rt_option_rows(
    const RtOptionsState& state,
    const RtUiCapabilities& caps
);

[[nodiscard]] std::string serialize_rt_option_cvar_command(
    RtOptionRowId row_id,
    const RtOptionsState& state
);

// Returns 12 individual console command lines (e.g. `r_rt_mode "1"`).
[[nodiscard]] std::vector<std::string> serialize_rt_cvar_commands(const RtOptionsState& state);

// Returns a semicolon/newline-ready CVar config block suitable for Cbuf or config.cfg.
[[nodiscard]] std::string serialize_rt_cvar_script(const RtOptionsState& state);

void load_rt_options_from_console(const core::Console& console, RtOptionsState& out_state);
u32 apply_rt_options_to_console(const RtOptionsState& state, core::Console& console);

// -----------------------------------------------------------------------------
// Stateful Convenience Model (for VGUI2 Tab, Rust Launcher FFI, Android Compose)
// -----------------------------------------------------------------------------

class RtOptionsModel {
public:
    RtOptionsModel() = default;
    explicit RtOptionsModel(RtOptionsState initial_state) : state_(std::move(initial_state)) {}

    [[nodiscard]] const RtOptionsState& state() const noexcept { return state_; }
    [[nodiscard]] RtOptionsState& mutable_state() noexcept { return state_; }
    void reset_defaults() { state_ = RtOptionsState{}; }

    bool cycle_rt_option_row(RtOptionRowId row_id, i32 delta, const RtUiCapabilities& caps) {
        return gsr::ui::cycle_rt_option_row(state_, row_id, delta, caps);
    }

    [[nodiscard]] RtStatusBadge format_rt_status_badge(const RtUiCapabilities& caps) const {
        return gsr::ui::format_rt_status_badge(state_, caps);
    }

    [[nodiscard]] RtOptionRowView row_view(RtOptionRowId row_id, const RtUiCapabilities& caps) const {
        return gsr::ui::build_rt_option_row_view(row_id, state_, caps);
    }

    [[nodiscard]] std::array<RtOptionRowView, kRtOptionRowCount> build_rows(const RtUiCapabilities& caps) const {
        return gsr::ui::build_rt_option_rows(state_, caps);
    }

    [[nodiscard]] std::vector<std::string> serialize_cvar_commands() const {
        return gsr::ui::serialize_rt_cvar_commands(state_);
    }

    [[nodiscard]] std::string serialize_cvar_script() const {
        return gsr::ui::serialize_rt_cvar_script(state_);
    }

    void load_from_console(const core::Console& console) {
        gsr::ui::load_rt_options_from_console(console, state_);
    }

    u32 apply_to_console(core::Console& console) const {
        return gsr::ui::apply_rt_options_to_console(state_, console);
    }

private:
    RtOptionsState state_{};
};

} // namespace gsr::ui
