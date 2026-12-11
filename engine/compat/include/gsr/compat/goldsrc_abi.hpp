#pragma once

#include <stddef.h>
#include <stdint.h>

// =============================================================================
// Strictly isolated C-ABI compatibility boundary for classic GoldSrc game modules
// (hl.dll / client.dll / libhl.so / libserver.so / libclient.so).
//
// Keeping these pure-C structs and function tables quarantined inside
// engine/compat/ prevents legacy global state from leaking into the modern
// C++20 engine core, RHI, audio, and physics modules.
// =============================================================================

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#define GSR_GOLDSRC_EXPORT __declspec(dllexport)
#if defined(_M_IX86) || defined(__i386__)
#define GSR_GOLDSRC_STDCALL __stdcall
#else
#define GSR_GOLDSRC_STDCALL
#endif
#else
#define GSR_GOLDSRC_EXPORT __attribute__((visibility("default")))
#define GSR_GOLDSRC_STDCALL
#endif

static const uint32_t GSR_GOLDSRC_ABI_VERSION = 2u;
static const int GSR_GOLDSRC_INTERFACE_VERSION = 140; // Classic Half-Life 1 DLL_FUNCTIONS version
static const int GSR_GOLDSRC_CLDLL_INTERFACE_VERSION = 7; // Classic Half-Life 1 client.dll version

typedef int32_t gsr_string_t; // Offset into globalvars_t::pStringBase (64-bit safe!)
typedef int32_t gsr_hsprite_t;
typedef int32_t gsr_qboolean_t;

typedef struct gsr_vec3 {
    float x;
    float y;
    float z;
} gsr_vec3_t;

typedef struct gsr_rect {
    int left;
    int right;
    int top;
    int bottom;
} gsr_rect_t;

typedef struct gsr_cvar {
    const char* name;
    const char* string;
    int flags;
    float value;
    struct gsr_cvar* next;
} gsr_cvar_t;

typedef struct gsr_edict gsr_edict_t;

typedef struct gsr_entvars {
    gsr_string_t classname;
    gsr_string_t globalname;

    gsr_vec3_t origin;
    gsr_vec3_t oldorigin;
    gsr_vec3_t velocity;
    gsr_vec3_t basevelocity;
    gsr_vec3_t angles;
    gsr_vec3_t avelocity;

    gsr_string_t model;
    int modelindex;

    gsr_vec3_t mins;
    gsr_vec3_t maxs;
    gsr_vec3_t size;
    gsr_vec3_t absmin;
    gsr_vec3_t absmax;

    float ltime;
    float nextthink;
    int movetype;
    int solid;
    int skin;
    int body;
    int effects;

    float gravity;
    float friction;
    float frame;
    float framerate;
    int sequence;

    float health;
    float max_health;
    float armorvalue;
    float takedamage;
    int deadflag;
    int flags;
    int spawnflags;

    gsr_string_t target;
    gsr_string_t targetname;
    gsr_string_t netname;
    gsr_string_t message;

    float speed;
    float dmg;
    int rendermode;
    float renderamt;
    gsr_vec3_t rendercolor;

    gsr_edict_t* owner;
    gsr_edict_t* groundentity;
    gsr_edict_t* pContainingEntity;
} gsr_entvars_t;

struct gsr_edict {
    gsr_qboolean_t free;
    int serialnumber;
    int edict_index;
    void* pvPrivateData;
    gsr_entvars_t v;
};

typedef struct gsr_keyvalue_data {
    char* szClassName;
    char* szKeyName;
    char* szValue;
    int32_t fHandled;
} gsr_keyvalue_data_t;

typedef struct gsr_trace_result {
    int fAllSolid;
    int fStartSolid;
    int fInOpen;
    int fInWater;
    float flFraction;
    gsr_vec3_t vecEndPos;
    float flPlaneDist;
    gsr_vec3_t vecPlaneNormal;
    gsr_edict_t* pHit;
    int iHitgroup;
} gsr_trace_result_t;

typedef struct gsr_globalvars {
    float time;
    float frametime;
    float force_retouch;
    gsr_string_t mapname;
    gsr_string_t startspot;
    float deathmatch;
    float coop;
    float teamplay;
    float serverflags;
    float found_secrets;
    gsr_vec3_t v_forward;
    gsr_vec3_t v_up;
    gsr_vec3_t v_right;
    float trace_allsolid;
    float trace_startsolid;
    float trace_fraction;
    gsr_vec3_t trace_endpos;
    gsr_vec3_t trace_plane_normal;
    float trace_plane_dist;
    gsr_edict_t* trace_ent;
    int trace_inopen;
    int trace_inwater;
    int maxClients;
    int maxEntities;
    const char* pStringBase;
    void* pSaveData;
} gsr_globalvars_t;

// =============================================================================
// Server Engine -> Game DLL Function Table (enginefuncs_t)
// =============================================================================
typedef struct gsr_enginefuncs {
    uint32_t abi_version;

    int (*pfnPrecacheModel)(const char* s);
    int (*pfnPrecacheSound)(const char* s);
    void (*pfnSetModel)(gsr_edict_t* e, const char* m);
    int (*pfnModelIndex)(const char* m);

    void (*pfnSetSize)(gsr_edict_t* e, const float* rgflMin, const float* rgflMax);
    void (*pfnSetOrigin)(gsr_edict_t* e, const float* rgflOrigin);

    void (*pfnEmitSound)(gsr_edict_t* entity, int channel, const char* sample, float volume, float attenuation, int fFlags, int pitch);
    void (*pfnEmitAmbientSound)(gsr_edict_t* entity, const float* pos, const char* samp, float vol, float attenuation, int fFlags, int pitch);

    void (*pfnTraceLine)(const float* v1, const float* v2, int fNoMonsters, gsr_edict_t* pentToSkip, gsr_trace_result_t* ptr);
    void (*pfnTraceHull)(const float* v1, const float* v2, int fNoMonsters, int hullNumber, gsr_edict_t* pentToSkip, gsr_trace_result_t* ptr);
    int (*pfnPointContents)(const float* rgflVector);

    gsr_edict_t* (*pfnCreateEntity)(void);
    void (*pfnRemoveEntity)(gsr_edict_t* e);
    gsr_edict_t* (*pfnCreateNamedEntity)(gsr_string_t className);
    gsr_edict_t* (*pfnFindEntityInSphere)(gsr_edict_t* pEdictStartSearchAfter, const float* org, float rad);
    gsr_edict_t* (*pfnFindEntityByString)(gsr_edict_t* pEdictStartSearchAfter, const char* pszField, const char* pszValue);
    int (*pfnIndexOfEdict)(const gsr_edict_t* pEdict);
    gsr_edict_t* (*pfnPEntityOfEntIndex)(int iEntIndex);

    gsr_string_t (*pfnAllocString)(const char* szValue);
    const char* (*pfnSzFromIndex)(gsr_string_t iString);

    void (*pfnCVarRegister)(gsr_cvar_t* pCvar);
    float (*pfnCVarGetFloat)(const char* szVarName);
    const char* (*pfnCVarGetString)(const char* szVarName);
    void (*pfnCVarSetFloat)(const char* szVarName, float flValue);
    void (*pfnCVarSetString)(const char* szVarName, const char* szValue);

    void (*pfnAlertMessage)(int atype, const char* szFmt, ...);
    void (*pfnServerPrint)(const char* szMsg);

    int (*pfnRegUserMsg)(const char* pszName, int iSize);
    void (*pfnMessageBegin)(int msg_dest, int msg_type, const float* pOrigin, gsr_edict_t* ed);
    void (*pfnMessageEnd)(void);
    void (*pfnWriteByte)(int iValue);
    void (*pfnWriteShort)(int iValue);
    void (*pfnWriteLong)(int iValue);
    void (*pfnWriteString)(const char* sz);

    void (*pfnChangeLevel)(const char* s1, const char* s2);
    float (*pfnTime)(void);
} gsr_enginefuncs_t;

// =============================================================================
// Game DLL -> Engine Entry Table (DLL_FUNCTIONS)
// =============================================================================
typedef struct gsr_dll_functions {
    void (*pfnGameInit)(void);
    int (*pfnSpawn)(gsr_edict_t* pent);
    void (*pfnThink)(gsr_edict_t* pent);
    void (*pfnUse)(gsr_edict_t* pentUsed, gsr_edict_t* pentOther);
    void (*pfnTouch)(gsr_edict_t* pentTouched, gsr_edict_t* pentOther);
    void (*pfnKeyValue)(gsr_edict_t* pentKeyvalue, gsr_keyvalue_data_t* pkvd);
    void (*pfnServerActivate)(gsr_edict_t* pEdictList, int edictCount, int clientMax);
    void (*pfnServerDeactivate)(void);
    void (*pfnStartFrame)(void);
    void (*pfnOnFreeEntPrivateData)(gsr_edict_t* pEnt);
    void (*pfnGameShutdown)(void);
} gsr_dll_functions_t;

typedef void (GSR_GOLDSRC_STDCALL* gsr_give_fnptrs_to_dll_fn)(gsr_enginefuncs_t* pengfuncsFromEngine, gsr_globalvars_t* pGlobals);
typedef int (*gsr_get_entity_api_fn)(gsr_dll_functions_t* pFunctionTable, int interfaceVersion);
typedef int (*gsr_get_entity_api2_fn)(gsr_dll_functions_t* pFunctionTable, int* interfaceVersion);

// =============================================================================
// Client DLL C-ABI Boundary (cl_enginefunc_t, studio_api_t, efx_api_t, event_api_t)
// =============================================================================
typedef int (*gsr_pfn_user_msg_hook_t)(const char* pszName, int iSize, void* pbuf);

typedef struct gsr_screen_info {
    int iSize;
    int iWidth;
    int iHeight;
    int iFlags;
    int iCharHeight;
    short charWidths[256];
} gsr_screen_info_t;

typedef struct gsr_client_data {
    gsr_vec3_t origin;
    gsr_vec3_t viewangles;
    int iWeaponBits;
    float fov;
} gsr_client_data_t;

typedef struct gsr_studio_api {
    int version;
    void* (*Mem_Calloc)(int number, size_t size);
    int (*IsHardware)(void);
    void (*StudioSetupSkin)(void* ptexturehdr, int index);
} gsr_studio_api_t;

typedef struct gsr_efx_api {
    void (*R_SparkEffect)(const float* pos, int count, int velocityMin, int velocityMax);
    void (*R_MuzzleFlash)(const float* pos1, int type);
    void (*R_DecalShoot)(int textureIndex, int entity, int modelIndex, const float* position, int flags);
} gsr_efx_api_t;

typedef struct gsr_event_api {
    int version;
    void (*EV_PlaySound)(int ent, const float* origin, int channel, const char* sample, float volume, float attenuation, int fFlags, int pitch);
    void (*EV_StopSound)(int ent, int channel, const char* sample);
    int (*EV_FindModelIndex)(const char* pmodel);
} gsr_event_api_t;

typedef struct gsr_cl_enginefuncs {
    uint32_t abi_version;

    gsr_hsprite_t (*pfnSPR_Load)(const char* szPicName);
    int (*pfnSPR_Frames)(gsr_hsprite_t hPic);
    int (*pfnSPR_Height)(gsr_hsprite_t hPic, int frame);
    int (*pfnSPR_Width)(gsr_hsprite_t hPic, int frame);
    void (*pfnSPR_Set)(gsr_hsprite_t hPic, int r, int g, int b);
    void (*pfnSPR_Draw)(int frame, int x, int y, const gsr_rect_t* prc);
    void (*pfnSPR_DrawHoles)(int frame, int x, int y, const gsr_rect_t* prc);
    void (*pfnSPR_DrawAdditive)(int frame, int x, int y, const gsr_rect_t* prc);

    void (*pfnFillRGBA)(int x, int y, int width, int height, int r, int g, int b, int a);
    int (*pfnGetScreenInfo)(gsr_screen_info_t* pscrinfo);
    int (*pfnDrawConsoleString)(int x, int y, const char* string);
    void (*pfnDrawSetTextColor)(float r, float g, float b);

    int (*pfnHookUserMsg)(const char* szMsgName, gsr_pfn_user_msg_hook_t pfn);
    int (*pfnClientCmd)(const char* szCmdString);
    void (*pfnConsolePrint)(const char* str);

    float (*pfnGetCvarFloat)(const char* szName);
    const char* (*pfnGetCvarString)(const char* szName);
    void (*pfnCvarSetValue)(const char* szName, float value);

    void (*pfnPlaySoundByName)(const char* szSound, float volume);
    float (*pfnGetClientTime)(void);

    gsr_efx_api_t* pEfxAPI;
    gsr_event_api_t* pEventAPI;
    gsr_studio_api_t* pStudioAPI;
} gsr_cl_enginefuncs_t;

typedef struct gsr_cl_export_funcs {
    int (*Initialize)(gsr_cl_enginefuncs_t* pEnginefuncs, int iVersion);
    void (*HUD_Init)(void);
    int (*HUD_VidInit)(void);
    int (*HUD_Redraw)(float time, int intermission);
    int (*HUD_UpdateClientData)(gsr_client_data_t* pcldata, float flTime);
    void (*HUD_Frame)(double time);
    void (*HUD_Shutdown)(void);
} gsr_cl_export_funcs_t;

typedef int (*gsr_cl_initialize_fn)(gsr_cl_enginefuncs_t* pEnginefuncs, int iVersion);

#ifdef __cplusplus
}
#endif
