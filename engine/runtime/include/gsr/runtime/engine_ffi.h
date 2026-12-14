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

GSR_FFI_API const char* gsr_ffi_version(void);
GSR_FFI_API void gsr_ffi_default_launch_options(GsrLaunchOptions* out_opts);
GSR_FFI_API int gsr_ffi_probe_mod(const char* mod_dir_utf8, GsrModInfo* out_info);
GSR_FFI_API int gsr_ffi_run_headless_smoke(const char* rhi_backend_utf8, char* err_buf, size_t err_cap);
GSR_FFI_API int gsr_ffi_launch_desktop(const GsrLaunchOptions* opts, char* err_buf, size_t err_cap);

#ifdef __cplusplus
}
#endif
