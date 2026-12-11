#include "gsr/compat/server_bridge.hpp"

#include "gsr/core/log.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace gsr::compat {

namespace {

void* open_shared_lib(const std::filesystem::path& path, std::string& out_error) {
#if defined(_WIN32)
    HMODULE mod = LoadLibraryW(path.c_str());
    if (!mod) {
        out_error = "LoadLibraryW failed (err=" + std::to_string(GetLastError()) + "): " + path.string();
    }
    return reinterpret_cast<void*>(mod);
#else
    void* mod = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!mod) {
        const char* err = dlerror();
        out_error = std::string("dlopen failed: ") + (err ? err : path.string());
    }
    return mod;
#endif
}

void* lookup_symbol(void* lib, const char* name) {
    if (!lib || !name) return nullptr;
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(lib), name));
#else
    return dlsym(lib, name);
#endif
}

void close_shared_lib(void* lib) {
    if (!lib) return;
#if defined(_WIN32)
    FreeLibrary(reinterpret_cast<HMODULE>(lib));
#else
    dlclose(lib);
#endif
}

} // namespace

ServerBridge* ServerBridge::active_instance_ = nullptr;

ServerBridge::ServerBridge() {
    string_arena_.assign(kStringArenaBytes, '\0');
    edicts_.resize(kMaxEdicts);
    reset_edicts();
    populate_enginefuncs();
}

ServerBridge::~ServerBridge() {
    unload();
}

void ServerBridge::reset_edicts() {
    std::memset(edicts_.data(), 0, edicts_.size() * sizeof(gsr_edict_t));
    for (u32 i = 0; i < kMaxEdicts; ++i) {
        edicts_[i].free = 1;
        edicts_[i].edict_index = static_cast<int>(i);
        edicts_[i].v.pContainingEntity = &edicts_[i];
    }
    // Reserve slot 0 (worldspawn) and slot 1 (local player)
    edicts_[0].free = 0;
    edicts_[0].serialnumber = next_serial_++;
    edicts_[1].free = 0;
    edicts_[1].serialnumber = next_serial_++;
}

gsr_string_t ServerBridge::alloc_string(std::string_view text) {
    if (text.empty()) return 0;
    const std::string key(text);
    if (const auto it = string_cache_.find(key); it != string_cache_.end()) {
        return it->second;
    }
    const std::size_t needed = key.size() + 1u;
    if (string_cursor_ + needed > string_arena_.size()) {
        core::log_warn("Compat/Server", "String arena exhausted; returning empty string handle.");
        return 0;
    }
    const gsr_string_t ofs = static_cast<gsr_string_t>(string_cursor_);
    std::memcpy(string_arena_.data() + string_cursor_, key.data(), key.size());
    string_arena_[string_cursor_ + key.size()] = '\0';
    string_cursor_ += needed;
    string_cache_.emplace(key, ofs);
    return ofs;
}

const char* ServerBridge::string_from_index(gsr_string_t ofs) const noexcept {
    if (ofs < 0 || static_cast<std::size_t>(ofs) >= string_arena_.size()) {
        return "";
    }
    return string_arena_.data() + ofs;
}

gsr_edict_t* ServerBridge::edict_at(u32 index) noexcept {
    if (index >= edicts_.size()) return nullptr;
    return &edicts_[index];
}

u32 ServerBridge::active_edict_count() const noexcept {
    u32 count = 0;
    for (const auto& e : edicts_) {
        if (!e.free) ++count;
    }
    return count;
}

std::vector<UserMessagePacket> ServerBridge::take_user_messages() {
    std::vector<UserMessagePacket> out;
    out.swap(queued_msgs_);
    return out;
}

void ServerBridge::populate_enginefuncs() {
    std::memset(&engine_funcs_, 0, sizeof(engine_funcs_));
    engine_funcs_.abi_version = GSR_GOLDSRC_ABI_VERSION;
    engine_funcs_.pfnPrecacheModel      = &api_precache_model;
    engine_funcs_.pfnPrecacheSound      = &api_precache_sound;
    engine_funcs_.pfnSetModel           = &api_set_model;
    engine_funcs_.pfnModelIndex         = &api_model_index;
    engine_funcs_.pfnSetSize            = &api_set_size;
    engine_funcs_.pfnSetOrigin          = &api_set_origin;
    engine_funcs_.pfnEmitSound          = &api_emit_sound;
    engine_funcs_.pfnEmitAmbientSound   = &api_emit_ambient_sound;
    engine_funcs_.pfnTraceLine          = &api_trace_line;
    engine_funcs_.pfnTraceHull          = &api_trace_hull;
    engine_funcs_.pfnPointContents      = &api_point_contents;
    engine_funcs_.pfnCreateEntity       = &api_create_entity;
    engine_funcs_.pfnRemoveEntity       = &api_remove_entity;
    engine_funcs_.pfnCreateNamedEntity  = &api_create_named_entity;
    engine_funcs_.pfnFindEntityInSphere = &api_find_entity_in_sphere;
    engine_funcs_.pfnFindEntityByString = &api_find_entity_by_string;
    engine_funcs_.pfnIndexOfEdict       = &api_index_of_edict;
    engine_funcs_.pfnPEntityOfEntIndex  = &api_pentity_of_ent_index;
    engine_funcs_.pfnAllocString        = &api_alloc_string;
    engine_funcs_.pfnSzFromIndex        = &api_sz_from_index;
    engine_funcs_.pfnCVarRegister       = &api_cvar_register;
    engine_funcs_.pfnCVarGetFloat       = &api_cvar_get_float;
    engine_funcs_.pfnCVarGetString      = &api_cvar_get_string;
    engine_funcs_.pfnCVarSetFloat       = &api_cvar_set_float;
    engine_funcs_.pfnCVarSetString      = &api_cvar_set_string;
    engine_funcs_.pfnAlertMessage       = &api_alert_message;
    engine_funcs_.pfnServerPrint        = &api_server_print;
    engine_funcs_.pfnRegUserMsg         = &api_reg_user_msg;
    engine_funcs_.pfnMessageBegin       = &api_message_begin;
    engine_funcs_.pfnMessageEnd         = &api_message_end;
    engine_funcs_.pfnWriteByte          = &api_write_byte;
    engine_funcs_.pfnWriteShort         = &api_write_short;
    engine_funcs_.pfnWriteLong          = &api_write_long;
    engine_funcs_.pfnWriteString        = &api_write_string;
    engine_funcs_.pfnChangeLevel        = &api_change_level;
    engine_funcs_.pfnTime               = &api_time;
}

Result<bool> ServerBridge::load_library(const std::filesystem::path& library_path, IServerHost* host) {
    unload();

    std::string err;
    void* mod = open_shared_lib(library_path, err);
    if (!mod) {
        return Error{err};
    }

    auto give_fn = reinterpret_cast<gsr_give_fnptrs_to_dll_fn>(lookup_symbol(mod, "GiveFnptrsToDll"));
    auto api2_fn = reinterpret_cast<gsr_get_entity_api2_fn>(lookup_symbol(mod, "GetEntityAPI2"));
    auto api1_fn = reinterpret_cast<gsr_get_entity_api_fn>(lookup_symbol(mod, "GetEntityAPI"));

    if (!give_fn || (!api2_fn && !api1_fn)) {
        close_shared_lib(mod);
        return Error{"Server library missing GiveFnptrsToDll or GetEntityAPI(2): " + library_path.string()};
    }

    std::memset(&globals_, 0, sizeof(globals_));
    globals_.maxClients = 1;
    globals_.maxEntities = static_cast<int>(kMaxEdicts);
    globals_.pStringBase = string_arena_.data();

    host_ = host;
    lib_handle_ = mod;
    loaded_path_ = library_path;
    active_instance_ = this;

    give_fn(&engine_funcs_, &globals_);

    std::memset(&dll_funcs_, 0, sizeof(dll_funcs_));
    int ok = 0;
    if (api2_fn) {
        int ver = GSR_GOLDSRC_INTERFACE_VERSION;
        ok = api2_fn(&dll_funcs_, &ver);
    } else if (api1_fn) {
        ok = api1_fn(&dll_funcs_, GSR_GOLDSRC_INTERFACE_VERSION);
    }

    if (!ok) {
        dll_funcs_.pfnGameShutdown = nullptr;
        unload();
        return Error{"GetEntityAPI failed for: " + library_path.string()};
    }

    if (dll_funcs_.pfnGameInit) {
        dll_funcs_.pfnGameInit();
    }

    core::log_info("Compat/Server", "Loaded GoldSrc server library: " + library_path.string());
    return true;
}

void ServerBridge::deactivate_map() {
    if (!is_loaded() || !map_active_) return;
    active_instance_ = this;
    if (dll_funcs_.pfnServerDeactivate) {
        dll_funcs_.pfnServerDeactivate();
    }
    for (auto& e : edicts_) {
        if (!e.free) {
            e.free = 1;
            if (e.pvPrivateData && dll_funcs_.pfnOnFreeEntPrivateData) {
                dll_funcs_.pfnOnFreeEntPrivateData(&e);
                e.pvPrivateData = nullptr;
            }
        }
    }
    reset_edicts();
    precached_models_.clear();
    precached_sounds_.clear();
    msg_active_ = false;
    pending_msg_ = {};
    queued_msgs_.clear();
    map_active_ = false;
}

void ServerBridge::unload() {
    if (!lib_handle_) return;
    deactivate_map();
    active_instance_ = this;
    if (dll_funcs_.pfnGameShutdown) {
        dll_funcs_.pfnGameShutdown();
    }
    close_shared_lib(lib_handle_);
    lib_handle_ = nullptr;
    loaded_path_.clear();
    std::memset(&dll_funcs_, 0, sizeof(dll_funcs_));
    precached_models_.clear();
    precached_sounds_.clear();
    user_msg_names_.clear();
    msg_active_ = false;
    pending_msg_ = {};
    queued_msgs_.clear();
    string_cursor_ = 1;
    string_cache_.clear();
    std::fill(string_arena_.begin(), string_arena_.end(), '\0');
    cvar_scratch_.clear();
    if (active_instance_ == this) {
        active_instance_ = nullptr;
    }
    host_ = nullptr;
}

void ServerBridge::activate_map(
    std::string_view map_name,
    const std::vector<std::pair<std::string, std::unordered_map<std::string, std::string>>>& bsp_entities
) {
    if (!is_loaded()) return;
    deactivate_map();
    active_instance_ = this;

    globals_.time = 0.1f;
    globals_.frametime = 1.0f / 60.0f;
    globals_.mapname = alloc_string(map_name);

    // Spawn worldspawn (edict 0) + map entities
    for (const auto& [cls, kv] : bsp_entities) {
        gsr_edict_t* ent = (cls == "worldspawn") ? &edicts_[0] : create_edict_internal();
        if (!ent) break;

        ent->v.classname = alloc_string(cls);

        if (dll_funcs_.pfnKeyValue) {
            for (const auto& [k, v] : kv) {
                std::string cls_buf = cls;
                std::string k_buf = k;
                std::string v_buf = v;
                gsr_keyvalue_data_t kvd{};
                kvd.szClassName = cls_buf.data();
                kvd.szKeyName = k_buf.data();
                kvd.szValue = v_buf.data();
                kvd.fHandled = 0;
                dll_funcs_.pfnKeyValue(ent, &kvd);
            }
        }

        if (dll_funcs_.pfnSpawn) {
            const int res = dll_funcs_.pfnSpawn(ent);
            if (res < 0 && ent != &edicts_[0]) {
                free_edict_internal(ent);
            }
        }
    }

    if (dll_funcs_.pfnServerActivate) {
        dll_funcs_.pfnServerActivate(edicts_.data(), static_cast<int>(kMaxEdicts), globals_.maxClients);
    }
    map_active_ = true;
}

void ServerBridge::tick(f32 dt, Vec3 player_origin_g, Vec3 player_angles_deg) {
    if (!is_loaded() || !map_active_) return;
    active_instance_ = this;

    dt = std::clamp(dt, 0.0f, 0.1f);
    globals_.frametime = dt;
    globals_.time += dt;

    edicts_[1].v.origin = {player_origin_g.x, player_origin_g.y, player_origin_g.z};
    edicts_[1].v.angles = {player_angles_deg.x, player_angles_deg.y, player_angles_deg.z};

    if (dll_funcs_.pfnStartFrame) {
        dll_funcs_.pfnStartFrame();
    }

    if (dll_funcs_.pfnThink) {
        for (u32 i = 0; i < kMaxEdicts; ++i) {
            gsr_edict_t& e = edicts_[i];
            if (!e.free && e.v.nextthink > 0.0f && e.v.nextthink <= globals_.time) {
                e.v.nextthink = 0.0f;
                dll_funcs_.pfnThink(&e);
            }
        }
    }
}

gsr_edict_t* ServerBridge::create_edict_internal() {
    for (u32 i = 2; i < kMaxEdicts; ++i) {
        if (edicts_[i].free) {
            std::memset(&edicts_[i], 0, sizeof(gsr_edict_t));
            edicts_[i].free = 0;
            edicts_[i].edict_index = static_cast<int>(i);
            edicts_[i].serialnumber = next_serial_++;
            edicts_[i].v.pContainingEntity = &edicts_[i];
            return &edicts_[i];
        }
    }
    return nullptr;
}

void ServerBridge::free_edict_internal(gsr_edict_t* e) {
    if (!e) return;
    const int idx = e->edict_index;
    if (idx <= 1 || idx >= static_cast<int>(kMaxEdicts)) return;
    if (e != &edicts_[static_cast<std::size_t>(idx)]) return;
    if (e->free) return;
    e->free = 1;
    if (e->pvPrivateData && dll_funcs_.pfnOnFreeEntPrivateData) {
        dll_funcs_.pfnOnFreeEntPrivateData(e);
        e->pvPrivateData = nullptr;
    }
}

// =============================================================================
// C-ABI Trampolines
// =============================================================================

int ServerBridge::api_precache_model(const char* s) {
    auto* self = active_instance_;
    if (!self || !s || !*s) return 0;
    for (std::size_t i = 0; i < self->precached_models_.size(); ++i) {
        if (self->precached_models_[i] == s) return static_cast<int>(i + 1u);
    }
    self->precached_models_.emplace_back(s);
    return static_cast<int>(self->precached_models_.size());
}

int ServerBridge::api_precache_sound(const char* s) {
    auto* self = active_instance_;
    if (!self || !s || !*s) return 0;
    for (std::size_t i = 0; i < self->precached_sounds_.size(); ++i) {
        if (self->precached_sounds_[i] == s) return static_cast<int>(i + 1u);
    }
    self->precached_sounds_.emplace_back(s);
    return static_cast<int>(self->precached_sounds_.size());
}

void ServerBridge::api_set_model(gsr_edict_t* e, const char* m) {
    auto* self = active_instance_;
    if (!self || !e || !m) return;
    e->v.model = self->alloc_string(m);
    e->v.modelindex = api_precache_model(m);
}

int ServerBridge::api_model_index(const char* m) {
    auto* self = active_instance_;
    if (!self || !m) return 0;
    for (std::size_t i = 0; i < self->precached_models_.size(); ++i) {
        if (self->precached_models_[i] == m) return static_cast<int>(i + 1u);
    }
    return 0;
}

void ServerBridge::api_set_size(gsr_edict_t* e, const float* mn, const float* mx) {
    if (!e || !mn || !mx) return;
    e->v.mins = {mn[0], mn[1], mn[2]};
    e->v.maxs = {mx[0], mx[1], mx[2]};
    e->v.size = {mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2]};
    e->v.absmin = {e->v.origin.x + mn[0] - 1.0f, e->v.origin.y + mn[1] - 1.0f, e->v.origin.z + mn[2] - 1.0f};
    e->v.absmax = {e->v.origin.x + mx[0] + 1.0f, e->v.origin.y + mx[1] + 1.0f, e->v.origin.z + mx[2] + 1.0f};
}

void ServerBridge::api_set_origin(gsr_edict_t* e, const float* org) {
    if (!e || !org) return;
    e->v.origin = {org[0], org[1], org[2]};
    e->v.absmin = {org[0] + e->v.mins.x - 1.0f, org[1] + e->v.mins.y - 1.0f, org[2] + e->v.mins.z - 1.0f};
    e->v.absmax = {org[0] + e->v.maxs.x + 1.0f, org[1] + e->v.maxs.y + 1.0f, org[2] + e->v.maxs.z + 1.0f};
}

void ServerBridge::api_emit_sound(gsr_edict_t* entity, int /*channel*/, const char* sample, float volume, float attenuation, int /*fFlags*/, int pitch) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !sample) return;
    Vec3 org{};
    if (entity) org = {entity->v.origin.x, entity->v.origin.y, entity->v.origin.z};
    const f32 pitch_scale = (pitch > 0) ? (static_cast<f32>(pitch) / 100.0f) : 1.0f;
    self->host_->emit_sound(sample, org, volume, pitch_scale, attenuation > 0.0f);
}

void ServerBridge::api_emit_ambient_sound(gsr_edict_t* /*entity*/, const float* pos, const char* samp, float vol, float attenuation, int /*fFlags*/, int pitch) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !samp) return;
    Vec3 org{};
    if (pos) org = {pos[0], pos[1], pos[2]};
    const f32 pitch_scale = (pitch > 0) ? (static_cast<f32>(pitch) / 100.0f) : 1.0f;
    self->host_->emit_sound(samp, org, vol, pitch_scale, attenuation > 0.0f);
}

void ServerBridge::api_trace_line(const float* v1, const float* v2, int fNoMonsters, gsr_edict_t* skip, gsr_trace_result_t* ptr) {
    api_trace_hull(v1, v2, fNoMonsters, 0, skip, ptr);
}

void ServerBridge::api_trace_hull(const float* v1, const float* v2, int /*fNoMonsters*/, int hullNumber, gsr_edict_t* /*skip*/, gsr_trace_result_t* ptr) {
    auto* self = active_instance_;
    if (!ptr) return;
    std::memset(ptr, 0, sizeof(gsr_trace_result_t));
    ptr->flFraction = 1.0f;
    ptr->fInOpen = 1;
    if (!self || !self->host_ || !v1 || !v2) return;

    const u32 hull = (hullNumber == 3) ? 3u : ((hullNumber == 1) ? 1u : 0u);
    const ServerTraceHit hit = self->host_->trace_hull({v1[0], v1[1], v1[2]}, {v2[0], v2[1], v2[2]}, hull);
    ptr->fAllSolid = hit.all_solid ? 1 : 0;
    ptr->fStartSolid = hit.start_solid ? 1 : 0;
    ptr->fInOpen = hit.in_open ? 1 : 0;
    ptr->fInWater = hit.in_water ? 1 : 0;
    ptr->flFraction = hit.fraction;
    ptr->vecEndPos = {hit.end_pos.x, hit.end_pos.y, hit.end_pos.z};
    ptr->vecPlaneNormal = {hit.plane_normal.x, hit.plane_normal.y, hit.plane_normal.z};
    ptr->flPlaneDist = hit.plane_dist;
    ptr->pHit = (hit.fraction < 1.0f) ? &self->edicts_[0] : nullptr;

    self->globals_.trace_allsolid = static_cast<float>(ptr->fAllSolid);
    self->globals_.trace_startsolid = static_cast<float>(ptr->fStartSolid);
    self->globals_.trace_fraction = ptr->flFraction;
    self->globals_.trace_endpos = ptr->vecEndPos;
    self->globals_.trace_plane_normal = ptr->vecPlaneNormal;
    self->globals_.trace_plane_dist = ptr->flPlaneDist;
    self->globals_.trace_ent = ptr->pHit;
    self->globals_.trace_inopen = ptr->fInOpen;
    self->globals_.trace_inwater = ptr->fInWater;
}

int ServerBridge::api_point_contents(const float* vec) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !vec) return -1;
    return self->host_->point_contents({vec[0], vec[1], vec[2]});
}

gsr_edict_t* ServerBridge::api_create_entity() {
    auto* self = active_instance_;
    return self ? self->create_edict_internal() : nullptr;
}

void ServerBridge::api_remove_entity(gsr_edict_t* e) {
    auto* self = active_instance_;
    if (self) self->free_edict_internal(e);
}

gsr_edict_t* ServerBridge::api_create_named_entity(gsr_string_t className) {
    auto* self = active_instance_;
    if (!self) return nullptr;
    gsr_edict_t* e = self->create_edict_internal();
    if (e) e->v.classname = className;
    return e;
}

gsr_edict_t* ServerBridge::api_find_entity_in_sphere(gsr_edict_t* start, const float* org, float rad) {
    auto* self = active_instance_;
    if (!self || !org) return nullptr;
    const u32 begin_idx = start ? static_cast<u32>(start->edict_index + 1) : 0u;
    const float rad2 = rad * rad;
    for (u32 i = begin_idx; i < kMaxEdicts; ++i) {
        gsr_edict_t& e = self->edicts_[i];
        if (e.free) continue;
        const float dx = e.v.origin.x - org[0];
        const float dy = e.v.origin.y - org[1];
        const float dz = e.v.origin.z - org[2];
        if (dx * dx + dy * dy + dz * dz <= rad2) {
            return &e;
        }
    }
    return nullptr;
}

gsr_edict_t* ServerBridge::api_find_entity_by_string(gsr_edict_t* start, const char* field, const char* value) {
    auto* self = active_instance_;
    if (!self || !field || !value) return nullptr;
    const u32 begin_idx = start ? static_cast<u32>(start->edict_index + 1) : 0u;
    for (u32 i = begin_idx; i < kMaxEdicts; ++i) {
        gsr_edict_t& e = self->edicts_[i];
        if (e.free) continue;
        const char* candidate = "";
        if (std::strcmp(field, "classname") == 0) candidate = self->string_from_index(e.v.classname);
        else if (std::strcmp(field, "targetname") == 0) candidate = self->string_from_index(e.v.targetname);
        else if (std::strcmp(field, "target") == 0) candidate = self->string_from_index(e.v.target);
        if (std::strcmp(candidate, value) == 0) {
            return &e;
        }
    }
    return nullptr;
}

int ServerBridge::api_index_of_edict(const gsr_edict_t* e) {
    return e ? e->edict_index : 0;
}

gsr_edict_t* ServerBridge::api_pentity_of_ent_index(int idx) {
    auto* self = active_instance_;
    if (!self || idx < 0 || idx >= static_cast<int>(kMaxEdicts)) return nullptr;
    return &self->edicts_[static_cast<std::size_t>(idx)];
}

gsr_string_t ServerBridge::api_alloc_string(const char* sz) {
    auto* self = active_instance_;
    return (self && sz) ? self->alloc_string(sz) : 0;
}

const char* ServerBridge::api_sz_from_index(gsr_string_t idx) {
    auto* self = active_instance_;
    return self ? self->string_from_index(idx) : "";
}

void ServerBridge::api_cvar_register(gsr_cvar_t* pCvar) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !pCvar || !pCvar->name) return;
    self->host_->register_cvar(pCvar->name, pCvar->string ? pCvar->string : "0");
    pCvar->value = self->host_->get_cvar_float(pCvar->name);
}

float ServerBridge::api_cvar_get_float(const char* name) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !name) return 0.0f;
    return self->host_->get_cvar_float(name);
}

const char* ServerBridge::api_cvar_get_string(const char* name) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !name) return "";
    self->cvar_scratch_ = self->host_->get_cvar_string(name);
    return self->cvar_scratch_.c_str();
}

void ServerBridge::api_cvar_set_float(const char* name, float val) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !name) return;
    self->host_->set_cvar_string(name, std::to_string(val));
}

void ServerBridge::api_cvar_set_string(const char* name, const char* val) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !name) return;
    self->host_->set_cvar_string(name, val ? val : "");
}

void ServerBridge::api_alert_message(int /*atype*/, const char* fmt, ...) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !fmt) return;
    char buf[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    self->host_->console_print(buf);
}

void ServerBridge::api_server_print(const char* msg) {
    auto* self = active_instance_;
    if (self && self->host_ && msg) {
        self->host_->console_print(msg);
    }
}

int ServerBridge::api_reg_user_msg(const char* name, int /*size*/) {
    auto* self = active_instance_;
    if (!self || !name || !*name) return 0;
    for (std::size_t i = 0; i < self->user_msg_names_.size(); ++i) {
        if (self->user_msg_names_[i] == name) return static_cast<int>(i + 64u);
    }
    self->user_msg_names_.emplace_back(name);
    return static_cast<int>(self->user_msg_names_.size() - 1u + 64u);
}

void ServerBridge::api_message_begin(int /*dest*/, int type, const float* /*origin*/, gsr_edict_t* /*ed*/) {
    auto* self = active_instance_;
    if (!self || type < 64) return;
    const std::size_t idx = static_cast<std::size_t>(type - 64);
    if (idx >= self->user_msg_names_.size()) return;
    self->msg_active_ = true;
    self->pending_msg_.name = self->user_msg_names_[idx];
    self->pending_msg_.payload.clear();
}

void ServerBridge::api_message_end() {
    auto* self = active_instance_;
    if (!self || !self->msg_active_) return;
    self->queued_msgs_.push_back(std::move(self->pending_msg_));
    self->pending_msg_ = {};
    self->msg_active_ = false;
}

void ServerBridge::api_write_byte(int val) {
    auto* self = active_instance_;
    if (!self || !self->msg_active_) return;
    self->pending_msg_.payload.push_back(static_cast<u8>(val & 0xFF));
}

void ServerBridge::api_write_short(int val) {
    auto* self = active_instance_;
    if (!self || !self->msg_active_) return;
    const i16 s = static_cast<i16>(val);
    const u8* p = reinterpret_cast<const u8*>(&s);
    self->pending_msg_.payload.push_back(p[0]);
    self->pending_msg_.payload.push_back(p[1]);
}

void ServerBridge::api_write_long(int val) {
    auto* self = active_instance_;
    if (!self || !self->msg_active_) return;
    const i32 l = static_cast<i32>(val);
    const u8* p = reinterpret_cast<const u8*>(&l);
    for (int i = 0; i < 4; ++i) self->pending_msg_.payload.push_back(p[i]);
}

void ServerBridge::api_write_string(const char* sz) {
    auto* self = active_instance_;
    if (!self || !self->msg_active_) return;
    if (sz) {
        while (*sz) self->pending_msg_.payload.push_back(static_cast<u8>(*sz++));
    }
    self->pending_msg_.payload.push_back(0u);
}

void ServerBridge::api_change_level(const char* s1, const char* /*s2*/) {
    auto* self = active_instance_;
    if (self && self->host_ && s1 && *s1) {
        self->host_->request_changelevel(s1);
    }
}

float ServerBridge::api_time() {
    auto* self = active_instance_;
    return self ? self->globals_.time : 0.0f;
}

} // namespace gsr::compat
