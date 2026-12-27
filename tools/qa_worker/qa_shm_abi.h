#ifndef GSR_QA_SHM_ABI_H
#define GSR_QA_SHM_ABI_H

/*
 * GoldSrc Gym <-> GoldSrc Reborn Shared-Memory QA & RL Harness ABI (v2)
 *
 * Single-header C11 / C++20 wire layout for zero-copy vectorized RL training
 * and deterministic automated campaign bug detection.
 *
 * Invariants:
 *   - 64-byte cache-line aligned blocks (total size = 67,136 bytes = 1,049 * 64B).
 *   - Zero implicit compiler padding anywhere in GsrQaShmSlot.
 *   - Strictly isolated from GoldSrc Reborn's engine_ffi.h / launcher ABI.
 *   - Verified automatically against Python ctypes by `python3 tools/check_shm_abi.py`.
 */

#include <stddef.h>
#include <stdint.h>

#define GSR_QA_PACKAGE_VERSION "0.1.1"
#define GSR_QA_SHM_MAGIC       0x4753514153484D31ULL /* "GSQASHM1" */
#define GSR_QA_SHM_ABI_VERSION 2u

#define GSR_QA_RAY_H 36u
#define GSR_QA_RAY_W 64u
#define GSR_QA_RGB_H 120u
#define GSR_QA_RGB_W 160u
#define GSR_QA_RGB_C 3u

/* slot_flags bits */
#define GSR_QA_SLOT_HAS_RAYGRID       (1u << 0)
#define GSR_QA_SLOT_HAS_RGB           (1u << 1)
#define GSR_QA_SLOT_EPISODE_DONE      (1u << 2)
#define GSR_QA_SLOT_MILESTONE_REACHED (1u << 3)
#define GSR_QA_SLOT_WORKER_READY      (1u << 4)
#define GSR_QA_SLOT_CAN_PLACE         (1u << 5) /* this worker knows GSR_QA_REQUEST_PLACE */

/* reset_requested values */
#define GSR_QA_REQUEST_NONE  0u
#define GSR_QA_REQUEST_RESET 1u /* cold start of the map */
#define GSR_QA_REQUEST_PLACE 2u /* put the player at origin_g with velocity_g and view_angles_deg, ducking if
                                   button_mask says so, at full health. The world goes on as it is. Sets
                                   GSR_QA_TAINT_FORCED_NOCLIP_OR_CHEAT until the next reset */

/* button_mask bits (GoldSrc IN_* compatible subset) */
#define GSR_QA_BTN_ATTACK1    (1u << 0)
#define GSR_QA_BTN_JUMP       (1u << 1)
#define GSR_QA_BTN_DUCK       (1u << 2)
#define GSR_QA_BTN_FORWARD    (1u << 3)
#define GSR_QA_BTN_BACK       (1u << 4)
#define GSR_QA_BTN_USE        (1u << 5)
#define GSR_QA_BTN_LEFT       (1u << 6)
#define GSR_QA_BTN_RIGHT      (1u << 7)
#define GSR_QA_BTN_ATTACK2    (1u << 8)
#define GSR_QA_BTN_RELOAD     (1u << 9)
#define GSR_QA_BTN_SPRINT     (1u << 10)
#define GSR_QA_BTN_FLASHLIGHT (1u << 11)

/* locomotion_flags bits */
#define GSR_QA_LOCO_ON_GROUND          (1u << 0)
#define GSR_QA_LOCO_DUCKING            (1u << 1)
#define GSR_QA_LOCO_ON_LADDER          (1u << 2)
#define GSR_QA_LOCO_IN_WATER           (1u << 3)
#define GSR_QA_LOCO_HAS_SUIT           (1u << 4)
#define GSR_QA_LOCO_HAS_LONGJUMP       (1u << 5)
#define GSR_QA_LOCO_IS_SCOPED          (1u << 6)
#define GSR_QA_LOCO_ON_MOVING_PLATFORM (1u << 7)

/* taint_flags bits (MONOTONIC across trigger_changelevel!) */
#define GSR_QA_TAINT_NONE                      0u
#define GSR_QA_TAINT_NPC_SCRIPT_STUCK_TELEPORT (1u << 0)
#define GSR_QA_TAINT_NPC_SCRIPT_TIMEOUT        (1u << 1)
#define GSR_QA_TAINT_HULL_ALL_SOLID            (1u << 2)
#define GSR_QA_TAINT_NAN_OR_INF_STATE          (1u << 3)
#define GSR_QA_TAINT_OUT_OF_WORLD              (1u << 4)
#define GSR_QA_TAINT_FORCED_NOCLIP_OR_CHEAT    (1u << 5)

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GsrQaShmSlot {
    /* 1. Header & Lockstep Sequence Handshake: offsets [0 .. 47] (48 bytes) */
    uint64_t magic;
    uint32_t abi_version;
    uint32_t slot_flags;
    uint64_t req_seq;
    uint64_t ack_seq;
    uint64_t episode_seed;
    uint64_t total_sim_ticks;

    /* 2. Action Command Input: offsets [48 .. 95] (48 bytes) */
    uint32_t step_ticks;
    float    fixed_dt;
    float    forward_move;
    float    side_move;
    float    up_move;
    float    delta_yaw_deg;
    float    delta_pitch_deg;
    uint32_t button_mask;
    uint8_t  weapon_select;
    uint8_t  reset_requested; /* GSR_QA_REQUEST_* */
    uint8_t  strict_scripts;
    uint8_t  skip_view; /* 1 = do not refresh the sensory tensors, used while replaying */
    uint32_t reserved_act[3];

    /* 3. Fair Policy Proprioception & Audio Tokens: offsets [96 .. 223] (128 bytes) */
    float    origin_g[3];
    float    velocity_g[3];
    float    view_angles_deg[2];
    int32_t  health;
    int32_t  armor;
    int32_t  active_clip;
    int32_t  active_reserve;
    uint32_t active_weapon_id;
    uint32_t owned_weapons_mask;
    uint32_t locomotion_flags;
    float    step_extrinsic_reward;
    float    damage_dir_rad;
    float    damage_amount;
    uint32_t sound_tokens[4];
    char     map_stem[32];
    uint64_t spatial_cell_hash;

    /* 4. Oracle-Only Taint & Watchdog Telemetry: offsets [224 .. 319] (96 bytes) */
    uint32_t taint_flags;
    uint32_t level_transition_count;
    uint32_t npc_script_stuck_tp_count;
    uint32_t npc_script_timeout_count;
    uint32_t all_solid_ticks;
    uint32_t nan_or_inf_events;
    uint32_t use_attempt_no_effect_streak;
    float    platform_drift_speed_ups;
    float    max_non_lamp_emissive_hdr;
    uint32_t hud_scope_quads_drawn;
    uint32_t active_dropped_weapon_models;
    uint32_t unexpected_vanished_weapons;
    uint32_t premature_culled_corpses;
    uint32_t map_crc32;
    uint32_t interaction_count; /* different doors, buttons, breakables and triggers used by the player */
    uint32_t items_taken_count;
    float    platform_jump_loss_ups; /* how fast a jump threw the player back across a moving platform */
    uint32_t stuck_crate_count;       /* different crates on this map that could not be pushed or pulled */
    uint32_t broken_but_there_count;  /* different broken crates and glass that still move or block */
    uint32_t broke_wrongly_count;     /* different brushes that broke although the map forbids it */
    uint32_t did_not_break_count;     /* different breakable brushes that took no damage from five hits */
    uint32_t dead_button_count;       /* different buttons and wheels that worked, but nothing behind them moved */
    uint32_t stopped_mover_count;     /* different doors, lifts and trains that stopped on their way */
    uint32_t left_button_count;       /* different lifts that drove off without their button */

    /* 5. Cache-Aligned Sensory Tensors: offsets [320 .. 67135] (66,816 bytes) */
    uint16_t ray_depth_q16[GSR_QA_RAY_H][GSR_QA_RAY_W];       /* [320 .. 4927]  (4,608 B) */
    uint8_t  ray_mat_entity[GSR_QA_RAY_H][GSR_QA_RAY_W];      /* [4928 .. 7231] (2,304 B) */
    uint8_t  ray_luminance_q8[GSR_QA_RAY_H][GSR_QA_RAY_W];    /* [7232 .. 9535] (2,304 B) */
    uint8_t  rgb_160x120[GSR_QA_RGB_H][GSR_QA_RGB_W][GSR_QA_RGB_C]; /* [9536 .. 67135] (57,600 B) */
} GsrQaShmSlot;

#if defined(__cplusplus)
  #define GSR_QA_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#elif defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L)
  #define GSR_QA_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#else
  #define GSR_QA_STATIC_ASSERT(cond, msg)
#endif

GSR_QA_STATIC_ASSERT(offsetof(GsrQaShmSlot, magic) == 0u, "Header block must start at 0");
GSR_QA_STATIC_ASSERT(offsetof(GsrQaShmSlot, step_ticks) == 48u, "Action block must start at 48");
GSR_QA_STATIC_ASSERT(offsetof(GsrQaShmSlot, origin_g) == 96u, "Proprioception block must start at 96");
GSR_QA_STATIC_ASSERT(offsetof(GsrQaShmSlot, taint_flags) == 224u, "Oracle block must start at 224");
GSR_QA_STATIC_ASSERT(offsetof(GsrQaShmSlot, ray_depth_q16) == 320u, "RayGrid depth must start on 64B cache line 320");
GSR_QA_STATIC_ASSERT(offsetof(GsrQaShmSlot, ray_mat_entity) == 4928u, "RayGrid mat_entity must start on 64B cache line 4928");
GSR_QA_STATIC_ASSERT(offsetof(GsrQaShmSlot, ray_luminance_q8) == 7232u, "RayGrid luminance must start on 64B cache line 7232");
GSR_QA_STATIC_ASSERT(offsetof(GsrQaShmSlot, rgb_160x120) == 9536u, "RGB buffer must start on 64B cache line 9536");
GSR_QA_STATIC_ASSERT(sizeof(GsrQaShmSlot) == 67136u, "GsrQaShmSlot must equal 67,136 bytes (1049 * 64B)");

#ifdef __cplusplus
}
#endif

#endif /* GSR_QA_SHM_ABI_H */
