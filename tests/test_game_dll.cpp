#include "gsr/compat/goldsrc_abi.hpp"

#include <cstring>

namespace {

gsr_enginefuncs_t g_eng{};
gsr_globalvars_t* g_globals = nullptr;
gsr_cl_enginefuncs_t g_cl{};

gsr_cvar_t g_cvar_ticks = {"test_game_ticks", "0", 0, 0.0f, nullptr};
gsr_cvar_t g_cvar_trace = {"test_game_trace_hit", "0", 0, 0.0f, nullptr};
gsr_cvar_t g_cvar_client_hp = {"test_client_hp", "0", 0, 0.0f, nullptr};

int g_msg_health = 0;
int g_msg_battery = 0;
int g_frame_count = 0;
int g_spawn_count = 0;
int g_client_hp = 100;

void srv_game_init() {
    g_frame_count = 0;
    g_spawn_count = 0;
    if (g_eng.pfnCVarRegister) {
        g_eng.pfnCVarRegister(&g_cvar_ticks);
        g_eng.pfnCVarRegister(&g_cvar_trace);
        g_eng.pfnCVarRegister(&g_cvar_client_hp);
    }
    if (g_eng.pfnRegUserMsg) {
        g_msg_health = g_eng.pfnRegUserMsg("Health", 1);
        g_msg_battery = g_eng.pfnRegUserMsg("Battery", 1);
    }
}

void srv_key_value(gsr_edict_t* pent, gsr_keyvalue_data_t* pkvd) {
    if (!pent || !pkvd || !pkvd->szKeyName || !pkvd->szValue) return;
    if (std::strcmp(pkvd->szKeyName, "targetname") == 0 && g_eng.pfnAllocString) {
        pent->v.targetname = g_eng.pfnAllocString(pkvd->szValue);
        pkvd->fHandled = 1;
    } else if (std::strcmp(pkvd->szKeyName, "target") == 0 && g_eng.pfnAllocString) {
        pent->v.target = g_eng.pfnAllocString(pkvd->szValue);
        pkvd->fHandled = 1;
    }
}

int srv_spawn(gsr_edict_t* pent) {
    if (!pent) return -1;
    ++g_spawn_count;
    if (pent->edict_index == 0) {
        if (g_eng.pfnPrecacheModel) g_eng.pfnPrecacheModel("models/test_prop.mdl");
        if (g_eng.pfnPrecacheSound) g_eng.pfnPrecacheSound("buttons/blip1.wav");
        pent->v.nextthink = (g_globals ? g_globals->time : 0.0f) + 0.02f;
    }
    return 0;
}

void srv_think(gsr_edict_t* pent) {
    if (!pent) return;
    // Exercise BSP TraceLine from above the floor down to z=-32
    if (g_eng.pfnTraceLine) {
        const float v1[3] = {0.0f, -280.0f, 80.0f};
        const float v2[3] = {0.0f, -280.0f, -32.0f};
        gsr_trace_result_t tr{};
        g_eng.pfnTraceLine(v1, v2, 1, pent, &tr);
        if (tr.flFraction < 1.0f && g_eng.pfnCVarSetFloat) {
            g_eng.pfnCVarSetFloat("test_game_trace_hit", 1.0f);
        }
    }
    // Exercise server audio callback
    if (g_eng.pfnEmitSound) {
        g_eng.pfnEmitSound(pent, 0, "buttons/blip1.wav", 0.8f, 1.0f, 0, 100);
    }
}

void srv_server_activate(gsr_edict_t* /*list*/, int /*count*/, int /*max_clients*/) {
    // Emit initial Health (85) and Battery (42) user messages to the client bridge!
    if (g_eng.pfnMessageBegin && g_eng.pfnWriteByte && g_eng.pfnMessageEnd) {
        g_eng.pfnMessageBegin(1, g_msg_health, nullptr, nullptr);
        g_eng.pfnWriteByte(85);
        g_eng.pfnMessageEnd();

        g_eng.pfnMessageBegin(1, g_msg_battery, nullptr, nullptr);
        g_eng.pfnWriteByte(42);
        g_eng.pfnMessageEnd();
    }
}

void srv_start_frame() {
    ++g_frame_count;
    if (g_eng.pfnCVarSetFloat) {
        g_eng.pfnCVarSetFloat("test_game_ticks", static_cast<float>(g_frame_count));
    }
}

void srv_game_shutdown() {
    g_frame_count = 0;
    g_spawn_count = 0;
    g_client_hp = 0;
    g_msg_health = 0;
    g_msg_battery = 0;
    g_eng = {};
    g_globals = nullptr;
    g_cl = {};
}

int cl_msg_health(const char* /*name*/, int size, void* buf) {
    if (size >= 1 && buf) {
        g_client_hp = static_cast<int>(*static_cast<const unsigned char*>(buf));
        if (g_cl.pfnCvarSetValue) {
            g_cl.pfnCvarSetValue("test_client_hp", static_cast<float>(g_client_hp));
        }
    }
    return 1;
}

} // namespace

extern "C" {

GSR_GOLDSRC_EXPORT void GSR_GOLDSRC_STDCALL GiveFnptrsToDll(
    gsr_enginefuncs_t* pengfuncsFromEngine,
    gsr_globalvars_t* pGlobals
) {
    if (pengfuncsFromEngine) {
        g_eng = *pengfuncsFromEngine;
    }
    g_globals = pGlobals;
}

GSR_GOLDSRC_EXPORT int GetEntityAPI(gsr_dll_functions_t* pFunctionTable, int interfaceVersion) {
    if (!pFunctionTable || interfaceVersion != GSR_GOLDSRC_INTERFACE_VERSION) {
        return 0;
    }
    std::memset(pFunctionTable, 0, sizeof(gsr_dll_functions_t));
    pFunctionTable->pfnGameInit = &srv_game_init;
    pFunctionTable->pfnKeyValue = &srv_key_value;
    pFunctionTable->pfnSpawn = &srv_spawn;
    pFunctionTable->pfnThink = &srv_think;
    pFunctionTable->pfnServerActivate = &srv_server_activate;
    pFunctionTable->pfnStartFrame = &srv_start_frame;
    pFunctionTable->pfnGameShutdown = &srv_game_shutdown;
    return 1;
}

GSR_GOLDSRC_EXPORT int GetEntityAPI2(gsr_dll_functions_t* pFunctionTable, int* interfaceVersion) {
    if (!pFunctionTable || !interfaceVersion || *interfaceVersion != GSR_GOLDSRC_INTERFACE_VERSION) {
        return 0;
    }
    return GetEntityAPI(pFunctionTable, *interfaceVersion);
}

GSR_GOLDSRC_EXPORT int Initialize(gsr_cl_enginefuncs_t* pEnginefuncs, int iVersion) {
    if (!pEnginefuncs || iVersion != GSR_GOLDSRC_CLDLL_INTERFACE_VERSION) {
        return 0;
    }
    g_cl = *pEnginefuncs;
    return 1;
}

GSR_GOLDSRC_EXPORT void HUD_Init() {
    if (g_cl.pfnHookUserMsg) {
        g_cl.pfnHookUserMsg("Health", &cl_msg_health);
    }
}

GSR_GOLDSRC_EXPORT int HUD_VidInit() {
    return 1;
}

GSR_GOLDSRC_EXPORT int HUD_Redraw(float /*time*/, int /*intermission*/) {
    if (g_cl.pfnFillRGBA) {
        g_cl.pfnFillRGBA(16, 16, 120, 24, 255, 160, 24, 180);
    }
    if (g_cl.pfnDrawConsoleString) {
        g_cl.pfnDrawConsoleString(22, 20, "DLL HUD OK");
    }
    return 1;
}

GSR_GOLDSRC_EXPORT int HUD_UpdateClientData(gsr_client_data_t* /*pcldata*/, float /*flTime*/) {
    return 1;
}

GSR_GOLDSRC_EXPORT void HUD_Frame(double /*time*/) {}

GSR_GOLDSRC_EXPORT void HUD_Shutdown() {}

} // extern "C"
