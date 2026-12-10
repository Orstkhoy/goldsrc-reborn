#pragma once

#include <stdint.h>

// Strictly isolated C-ABI compatibility boundary for classic GoldSrc game modules
// (hl.dll / client.dll / libserver.so / libclient.so).
// Keeping these C function tables isolated here prevents legacy global state
// from leaking into the modern C++20 engine core.

#ifdef __cplusplus
extern "C" {
#endif

typedef struct gsr_goldsrc_vec3 {
    float x;
    float y;
    float z;
} gsr_goldsrc_vec3_t;

typedef struct gsr_goldsrc_host_api {
    uint32_t abi_version;
    void (*console_print)(const char* text);
    double (*host_time_seconds)(void);
} gsr_goldsrc_host_api_t;

static const uint32_t GSR_GOLDSRC_ABI_VERSION = 1u;

#ifdef __cplusplus
}
#endif
