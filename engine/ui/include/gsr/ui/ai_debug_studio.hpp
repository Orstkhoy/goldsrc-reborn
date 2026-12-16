#pragma once

#include "gsr/core/types.hpp"
#include "gsr/ui/hud_renderer.hpp"

#include <string>
#include <vector>

namespace gsr::ui {

enum class AiStudioCamMode : u8 {
    Player = 0,
    BotFirstPerson = 1,
    BotChase = 2,
    FreeCam = 3
};

enum class AiStudioHitKind : u8 {
    Nothing = 0,
    Close,
    PrevBot,
    NextBot,
    CamPlayer,
    CamFirstPerson,
    CamChase,
    CamFree,
    SimPause,
    SimSlow,
    SimNormal,
    ToggleFreeze,
    ToggleCoalition,
    PingSound,
    Toggle3DPaths,
    Toggle3DNav,
    Toggle3DPickups,
    ToggleRadar,
    ConfAuto,
    ConfSet0,
    ConfSet25,
    ConfSet50,
    ConfSet75,
    ConfSet100
};

struct AiStudioHit {
    AiStudioHitKind kind = AiStudioHitKind::Nothing;
    f32 value = 0.0f;
};

struct AiStudioUtilityBar {
    std::string name;
    f32 score = 0.0f;
    bool active = false;
};

struct AiStudioWeaponItem {
    std::string label;
    i32 clip = 0;
    i32 reserve = 0;
    bool active = false;
};

struct AiStudioRadarEdge {
    f32 x0 = 0.0f; // Normalized -1..+1 relative to radar center
    f32 y0 = 0.0f;
    f32 x1 = 0.0f;
    f32 y1 = 0.0f;
    u8 kind = 0u; // 0=walk, 1=crouch vent, 2=danger, 3=active bot path
};

struct AiStudioRadarBlip {
    f32 rel_x = 0.0f; // Normalized -1..+1 relative to radar center
    f32 rel_y = 0.0f;
    f32 yaw_rad = 0.0f;
    u8 kind = 0u; // 0=selected bot, 1=ally/other bot, 2=enemy, 3=weapon pickup, 4=hp/hev pickup, 5=lkp/sound, 6=player
};

struct AiDebugStudioState {
    bool visible = false;
    bool sim_paused = false;
    f32 time_scale = 1.0f;
    bool bots_frozen = false;
    bool coalition_active = false;
    i32 bounty_target_id = -1;
    std::string bounty_target_name;

    bool show_3d_paths = true;
    bool show_3d_nav = true;
    bool show_3d_pickups = true;
    bool show_radar = true;
    AiStudioCamMode cam_mode = AiStudioCamMode::BotFirstPerson;

    i32 bot_count = 0;
    i32 selected_slot = 0;
    i32 bot_id = -1;
    std::string bot_name;
    std::string team_label;
    std::string intent_label;
    std::string stance_label;
    f32 health = 0.0f;
    f32 armor = 0.0f;
    f32 speed_ups = 0.0f;
    f32 yaw_deg = 0.0f;
    std::string active_weapon;
    i32 clip = 0;
    i32 reserve = 0;
    std::vector<AiStudioWeaponItem> inventory;

    // Dynamic Confidence (0..1) + 5-factor breakdown
    f32 conf_total = 0.50f;
    f32 conf_vitals = 0.50f;
    f32 conf_weapon = 0.50f;
    f32 conf_allies = 0.50f;
    f32 conf_terrain = 0.50f;
    f32 conf_momentum = 0.50f;
    bool conf_override_active = false;

    std::vector<AiStudioUtilityBar> utility_bars;

    bool enemy_visible = false;
    f32 awareness_pct = 0.0f;
    std::string threat_summary;
    std::string hearing_summary;
    std::string coalition_summary;

    i32 nav_node_id = -1;
    f32 local_exposure = 0.0f;
    f32 local_danger = 0.0f;
    bool near_cover = false;
    bool crouch_ceiling = false;
    i32 path_wp_idx = 0;
    i32 path_wp_count = 0;
    std::string pickup_goal_summary;

    f32 radar_range_u = 900.0f;
    std::vector<AiStudioRadarEdge> radar_edges;
    std::vector<AiStudioRadarBlip> radar_blips;

    f32 mouse_x = -1.0f;
    f32 mouse_y = -1.0f;
};

void draw_ai_debug_studio(HudRenderer& hud, const AiDebugStudioState& state);
[[nodiscard]] AiStudioHit hit_test_ai_debug_studio(
    const AiDebugStudioState& state,
    f32 screen_w,
    f32 screen_h,
    f32 mouse_x,
    f32 mouse_y
) noexcept;

} // namespace gsr::ui
