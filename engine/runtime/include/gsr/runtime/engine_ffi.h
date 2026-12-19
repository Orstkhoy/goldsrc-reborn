#pragma once

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
  #if defined(GSR_FFI_EXPORTS)
    #define GSR_FFI_API __declspec(dllexport)
  #elif defined(GSR_FFI_STATIC)
    #define GSR_FFI_API
  #else
    #define GSR_FFI_API __declspec(dllimport)
  #endif
#elif defined(__GNUC__) || defined(__clang__)
  #define GSR_FFI_API __attribute__((visibility("default")))
#else
  #define GSR_FFI_API
#endif

#define GSR_AI_STUDIO_SNAP_MAGIC   0x47534153u
#define GSR_AI_STUDIO_CMD_MAGIC    0x47534143u
#define GSR_AI_STUDIO_ABI_VERSION  1u
#define GSR_AI_STUDIO_DEFAULT_PORT 27099u

// GsrAiStudioCommand::kind opcodes
#define GSR_AI_CMD_POLL               0u
#define GSR_AI_CMD_SET_STUDIO_ENABLED 1u
#define GSR_AI_CMD_SELECT_BOT_SLOT    2u
#define GSR_AI_CMD_CYCLE_BOT          3u
#define GSR_AI_CMD_SET_CAM_MODE       4u
#define GSR_AI_CMD_SET_SIM_PAUSED     5u
#define GSR_AI_CMD_STEP_SINGLE_TICK   6u
#define GSR_AI_CMD_SET_TIME_SCALE     7u
#define GSR_AI_CMD_SET_BOTS_FROZEN    8u
#define GSR_AI_CMD_SET_COALITION      9u
#define GSR_AI_CMD_PING_SOUND         10u
#define GSR_AI_CMD_SET_CONF_OVERRIDE  11u
#define GSR_AI_CMD_SET_OVERLAY_FLAGS  12u
#define GSR_AI_CMD_SET_RADAR_RANGE    13u
#define GSR_AI_CMD_SET_PIP_MODE       14u
#define GSR_AI_CMD_SET_POSE_FROZEN    15u
#define GSR_AI_CMD_SET_HITBOX_OVERLAY 16u
#define GSR_AI_CMD_TELEPORT_BOT       17u
#define GSR_AI_CMD_PUPPETEER_ACTION   18u

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GsrLaunchOptions {
    const char* base_path;
    const char* game_dir;
    const char* map_path;
    const char* rhi_backend;
    const char* connect_addr;
    const char* player_name;
    const char* exec_cfg;
    const char* startup_cmd;
    uint16_t port;
    uint8_t host_listen;
    uint8_t dedicated;
    uint8_t headless;
    uint8_t enable_validation;
    uint8_t reserved[2];
} GsrLaunchOptions;

typedef struct GsrModInfo {
    uint8_t valid;
    uint32_t map_count;
    char dir_name[64];
    char display_name[128];
    char start_map[64];
    char train_map[64];
} GsrModInfo;

typedef struct GsrAiUtilityBar {
    float score;
    uint8_t active;
    uint8_t reserved[3];
    char label[32];
} GsrAiUtilityBar;

typedef struct GsrAiWeaponSlot {
    int32_t clip;
    int32_t reserve;
    uint8_t active;
    uint8_t reserved[3];
    char name[32];
} GsrAiWeaponSlot;

typedef struct GsrAiRadarEdge {
    float ax;
    float ay;
    float bx;
    float by;
    uint8_t kind;
    uint8_t reserved[3];
} GsrAiRadarEdge;

typedef struct GsrAiRadarBlip {
    int32_t bot_slot;
    float x;
    float y;
    float yaw_rad;
    uint8_t kind;
    uint8_t reserved[3];
} GsrAiRadarBlip;

typedef struct GsrAiBotSummary {
    int32_t bot_id;
    int32_t health;
    int32_t armor;
    float confidence;
    uint8_t team;
    uint8_t alive;
    uint8_t reserved[2];
    char name[28];
    char intent[16];
} GsrAiBotSummary;

typedef struct GsrAiStudioSnapshot {
    uint32_t magic;
    uint32_t abi_version;
    uint64_t frame_index;
    uint8_t engine_active;
    uint8_t has_world;
    uint8_t studio_enabled;
    uint8_t game_mode;
    uint8_t sim_paused;
    uint8_t bots_frozen;
    uint8_t coalition_active;
    uint8_t cam_mode;
    uint8_t show_3d_paths;
    uint8_t show_3d_nav;
    uint8_t show_3d_pickups;
    uint8_t conf_override_active;
    uint8_t enemy_visible;
    uint8_t near_cover;
    uint8_t crouch_ceiling;
    uint8_t bot_alive;
    float time_scale;
    float radar_range_u;
    int32_t bounty_target_id;
    int32_t bot_count;
    int32_t selected_slot;
    int32_t bot_id;
    int32_t health;
    int32_t armor;
    float speed_ups;
    float yaw_deg;
    float pitch_deg;
    float pos_x;
    float pos_y;
    float pos_z;
    int32_t clip;
    int32_t reserve;
    float conf_total;
    float conf_vitals;
    float conf_weapon;
    float conf_allies;
    float conf_terrain;
    float conf_momentum;
    float awareness_pct;
    int32_t nav_node_id;
    float local_exposure;
    float local_danger;
    int32_t path_wp_idx;
    int32_t path_wp_count;
    uint32_t roster_count;
    uint32_t inventory_count;
    uint32_t utility_count;
    uint32_t radar_edge_count;
    uint32_t radar_blip_count;
    uint8_t pip_mode;
    uint8_t pose_frozen;
    uint8_t show_hitboxes;
    uint8_t reserved_b1;
    char map_name[64];
    char game_dir[32];
    char bot_name[32];
    char team_label[16];
    char intent_label[24];
    char stance_label[24];
    char active_weapon[32];
    char threat_summary[64];
    char hearing_summary[64];
    char coalition_summary[64];
    char pickup_goal_summary[64];
    GsrAiBotSummary roster[16];
    GsrAiWeaponSlot inventory[10];
    GsrAiUtilityBar utility_bars[6];
    GsrAiRadarEdge radar_edges[64];
    GsrAiRadarBlip radar_blips[48];
} GsrAiStudioSnapshot;

typedef struct GsrAiStudioCommand {
    uint32_t magic;
    uint8_t kind;
    uint8_t flag_val;
    uint16_t reserved;
    int32_t int_arg;
    float float_arg;
} GsrAiStudioCommand;

GSR_FFI_API const char* gsr_ffi_version(void);
GSR_FFI_API void gsr_ffi_default_launch_options(GsrLaunchOptions* out_opts);
GSR_FFI_API int gsr_ffi_probe_mod(const char* mod_dir_utf8, GsrModInfo* out_info);
GSR_FFI_API int gsr_ffi_run_headless_smoke(const char* rhi_backend_utf8, char* err_buf, size_t err_cap);
GSR_FFI_API int gsr_ffi_launch_desktop(const GsrLaunchOptions* opts, char* err_buf, size_t err_cap);
GSR_FFI_API int gsr_ffi_get_ai_studio_snapshot(GsrAiStudioSnapshot* out_snapshot);
GSR_FFI_API int gsr_ffi_send_ai_studio_command(const GsrAiStudioCommand* cmd);

#ifdef __cplusplus
}
#endif
