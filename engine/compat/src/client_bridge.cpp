#include "gsr/compat/client_bridge.hpp"

#include "gsr/core/log.hpp"

#include <algorithm>
#include <cstdlib>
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

void* open_cl_lib(const std::filesystem::path& path, std::string& out_err) {
#if defined(_WIN32)
    HMODULE mod = LoadLibraryW(path.c_str());
    if (!mod) out_err = "LoadLibraryW failed: " + path.string();
    return reinterpret_cast<void*>(mod);
#else
    void* mod = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!mod) {
        const char* e = dlerror();
        out_err = std::string("dlopen failed: ") + (e ? e : path.string());
    }
    return mod;
#endif
}

void* sym_cl(void* lib, const char* name) {
    if (!lib || !name) return nullptr;
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(lib), name));
#else
    return dlsym(lib, name);
#endif
}

void close_cl_lib(void* lib) {
    if (!lib) return;
#if defined(_WIN32)
    FreeLibrary(reinterpret_cast<HMODULE>(lib));
#else
    dlclose(lib);
#endif
}

} // namespace

ClientBridge* ClientBridge::active_instance_ = nullptr;

ClientBridge::ActiveGuard::ActiveGuard(ClientBridge* cur) noexcept
    : prev(ClientBridge::active_instance_) {
    ClientBridge::active_instance_ = cur;
}

ClientBridge::ActiveGuard::~ActiveGuard() noexcept {
    ClientBridge::active_instance_ = prev;
}

ClientBridge::ClientBridge() {
    populate_cl_enginefuncs();
}

ClientBridge::~ClientBridge() {
    unload();
}

void ClientBridge::populate_cl_enginefuncs() {
    std::memset(&studio_api_, 0, sizeof(studio_api_));
    studio_api_.version = 1;
    studio_api_.Mem_Calloc = &api_studio_calloc;
    studio_api_.IsHardware = &api_studio_is_hardware;
    studio_api_.StudioSetupSkin = &api_studio_setup_skin;

    std::memset(&efx_api_, 0, sizeof(efx_api_));
    efx_api_.R_SparkEffect = &api_efx_spark;
    efx_api_.R_MuzzleFlash = &api_efx_muzzle;
    efx_api_.R_DecalShoot  = &api_efx_decal;

    std::memset(&event_api_, 0, sizeof(event_api_));
    event_api_.version = 1;
    event_api_.EV_PlaySound = &api_event_play_sound;
    event_api_.EV_StopSound = &api_event_stop_sound;
    event_api_.EV_FindModelIndex = &api_event_find_model;

    cl_funcs_padded_ = {};
    auto& cf = cl_funcs_padded_.funcs;
    cf.abi_version          = GSR_GOLDSRC_ABI_VERSION;
    cf.pfnSPR_Load          = &api_spr_load;
    cf.pfnSPR_Frames        = &api_spr_frames;
    cf.pfnSPR_Height        = &api_spr_height;
    cf.pfnSPR_Width         = &api_spr_width;
    cf.pfnSPR_Set           = &api_spr_set;
    cf.pfnSPR_Draw          = &api_spr_draw;
    cf.pfnSPR_DrawHoles     = &api_spr_draw_holes;
    cf.pfnSPR_DrawAdditive  = &api_spr_draw_additive;
    cf.pfnFillRGBA          = &api_fill_rgba;
    cf.pfnGetScreenInfo     = &api_get_screen_info;
    cf.pfnDrawConsoleString = &api_draw_console_string;
    cf.pfnDrawSetTextColor  = &api_draw_set_text_color;
    cf.pfnHookUserMsg       = &api_hook_user_msg;
    cf.pfnClientCmd         = &api_client_cmd;
    cf.pfnConsolePrint      = &api_console_print;
    cf.pfnGetCvarFloat      = &api_get_cvar_float;
    cf.pfnGetCvarString     = &api_get_cvar_string;
    cf.pfnCvarSetValue      = &api_cvar_set_value;
    cf.pfnPlaySoundByName   = &api_play_sound;
    cf.pfnGetClientTime     = &api_get_client_time;
    cf.pEfxAPI              = &efx_api_;
    cf.pEventAPI            = &event_api_;
    cf.pStudioAPI           = &studio_api_;
}

Result<bool> ClientBridge::load_library(const std::filesystem::path& library_path, IClientHost* host) {
    unload();

    std::string err;
    void* mod = open_cl_lib(library_path, err);
    if (!mod) {
        return Error{err};
    }

    gsr_cl_export_funcs_t resolved{};
    resolved.Initialize           = reinterpret_cast<decltype(resolved.Initialize)>(sym_cl(mod, "Initialize"));
    resolved.HUD_Init             = reinterpret_cast<decltype(resolved.HUD_Init)>(sym_cl(mod, "HUD_Init"));
    resolved.HUD_VidInit          = reinterpret_cast<decltype(resolved.HUD_VidInit)>(sym_cl(mod, "HUD_VidInit"));
    resolved.HUD_Redraw           = reinterpret_cast<decltype(resolved.HUD_Redraw)>(sym_cl(mod, "HUD_Redraw"));
    resolved.HUD_UpdateClientData = reinterpret_cast<decltype(resolved.HUD_UpdateClientData)>(sym_cl(mod, "HUD_UpdateClientData"));
    resolved.HUD_Frame            = reinterpret_cast<decltype(resolved.HUD_Frame)>(sym_cl(mod, "HUD_Frame"));
    resolved.HUD_Shutdown         = reinterpret_cast<decltype(resolved.HUD_Shutdown)>(sym_cl(mod, "HUD_Shutdown"));

    if (!resolved.Initialize) {
        close_cl_lib(mod);
        return Error{"Client library missing Initialize symbol: " + library_path.string()};
    }

    exports_ = resolved;
    host_ = host;
    lib_handle_ = mod;
    loaded_path_ = library_path;
    ActiveGuard guard(this);

    if (!exports_.Initialize(&cl_funcs_padded_.funcs, GSR_GOLDSRC_CLDLL_INTERFACE_VERSION)) {
        exports_.HUD_Shutdown = nullptr;
        unload();
        return Error{"Client Initialize() returned 0 for: " + library_path.string()};
    }

    if (exports_.HUD_Init) exports_.HUD_Init();
    if (exports_.HUD_VidInit) exports_.HUD_VidInit();

    core::log_info("Compat/Client", "Loaded GoldSrc client library: " + library_path.string());
    return true;
}

void ClientBridge::unload() {
    if (!lib_handle_) return;
    {
        ActiveGuard guard(this);
        if (exports_.HUD_Shutdown) {
            exports_.HUD_Shutdown();
        }
    }
    close_cl_lib(lib_handle_);
    lib_handle_ = nullptr;
    loaded_path_.clear();
    msg_hooks_.clear();
    sprites_.clear();
    sprite_path_cache_.clear();
    active_sprite_ = 0;
    sprite_rgb_[0] = 1.0f;
    sprite_rgb_[1] = 1.0f;
    sprite_rgb_[2] = 1.0f;
    text_rgb_[0] = 1.0f;
    text_rgb_[1] = 0.72f;
    text_rgb_[2] = 0.20f;
    for (auto& slot : cvar_ring_) {
        slot.clear();
    }
    cvar_ring_cursor_ = 0;
    for (void* ptr : studio_allocs_) {
        std::free(ptr);
    }
    studio_allocs_.clear();
    std::memset(&exports_, 0, sizeof(exports_));
    host_ = nullptr;
}

void ClientBridge::dispatch_user_message(std::string_view name, std::span<const u8> payload) {
    if (!is_loaded()) return;
    ActiveGuard guard(this);
    const auto it = msg_hooks_.find(std::string(name));
    if (it != msg_hooks_.end() && it->second) {
        std::string msg_name = it->first;
        auto hook = it->second;
        std::vector<u8> copy(payload.begin(), payload.end());
        hook(
            msg_name.c_str(),
            static_cast<int>(copy.size()),
            copy.empty() ? nullptr : copy.data()
        );
    }
}

void ClientBridge::frame(f64 dt, Vec3 origin_g, Vec3 view_angles_deg, f32 fov) {
    if (!is_loaded()) return;
    ActiveGuard guard(this);
    if (exports_.HUD_UpdateClientData) {
        gsr_client_data_t cd{};
        cd.origin = {origin_g.x, origin_g.y, origin_g.z};
        cd.viewangles = {view_angles_deg.x, view_angles_deg.y, view_angles_deg.z};
        cd.fov = fov;
        exports_.HUD_UpdateClientData(&cd, host_ ? host_->client_time() : 0.0f);
    }
    if (exports_.HUD_Frame) {
        exports_.HUD_Frame(dt);
    }
}

void ClientBridge::redraw(f32 time_seconds) {
    if (!is_loaded() || !exports_.HUD_Redraw) return;
    ActiveGuard guard(this);
    exports_.HUD_Redraw(time_seconds, 0);
}

// =============================================================================
// Client C-ABI Trampolines
// =============================================================================

gsr_hsprite_t ClientBridge::api_spr_load(const char* path) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !path || !*path) return 0;

    const std::string key(path);
    if (const auto it = self->sprite_path_cache_.find(key); it != self->sprite_path_cache_.end()) {
        return it->second;
    }

    SpriteRec rec{};
    rec.host_handle = self->host_->load_hud_sprite(key, rec.width, rec.height, rec.frames);
    if (rec.host_handle <= 0) {
        return 0;
    }
    self->sprites_.push_back(rec);
    const gsr_hsprite_t handle = static_cast<gsr_hsprite_t>(self->sprites_.size());
    self->sprite_path_cache_.emplace(key, handle);
    return handle;
}

int ClientBridge::api_spr_frames(gsr_hsprite_t h) {
    auto* self = active_instance_;
    if (!self || h <= 0 || static_cast<std::size_t>(h) > self->sprites_.size()) return 0;
    return self->sprites_[static_cast<std::size_t>(h - 1)].frames;
}

int ClientBridge::api_spr_height(gsr_hsprite_t h, int /*frame*/) {
    auto* self = active_instance_;
    if (!self || h <= 0 || static_cast<std::size_t>(h) > self->sprites_.size()) return 0;
    return self->sprites_[static_cast<std::size_t>(h - 1)].height;
}

int ClientBridge::api_spr_width(gsr_hsprite_t h, int /*frame*/) {
    auto* self = active_instance_;
    if (!self || h <= 0 || static_cast<std::size_t>(h) > self->sprites_.size()) return 0;
    return self->sprites_[static_cast<std::size_t>(h - 1)].width;
}

void ClientBridge::api_spr_set(gsr_hsprite_t h, int r, int g, int b) {
    auto* self = active_instance_;
    if (!self) return;
    self->active_sprite_ = h;
    self->sprite_rgb_[0] = std::clamp(static_cast<f32>(r) / 255.0f, 0.0f, 1.0f);
    self->sprite_rgb_[1] = std::clamp(static_cast<f32>(g) / 255.0f, 0.0f, 1.0f);
    self->sprite_rgb_[2] = std::clamp(static_cast<f32>(b) / 255.0f, 0.0f, 1.0f);
}

void ClientBridge::api_spr_draw(int frame, int x, int y, const gsr_rect_t* rc) {
    auto* self = active_instance_;
    if (!self || !self->host_ || self->active_sprite_ <= 0) return;
    if (static_cast<std::size_t>(self->active_sprite_) > self->sprites_.size()) return;
    const auto& rec = self->sprites_[static_cast<std::size_t>(self->active_sprite_ - 1)];
    f32 w = static_cast<f32>(rec.width);
    f32 h = static_cast<f32>(rec.height);
    f32 src_x = 0.0f;
    f32 src_y = 0.0f;
    f32 u0 = 0.0f;
    f32 v0 = 0.0f;
    f32 u1 = 1.0f;
    f32 v1 = 1.0f;
    if (rc) {
        const int rw = rc->right - rc->left;
        const int rh = rc->bottom - rc->top;
        if (rw <= 0 || rh <= 0) return;
        src_x = static_cast<f32>(rc->left);
        src_y = static_cast<f32>(rc->top);
        w = static_cast<f32>(rw);
        h = static_cast<f32>(rh);
        if (rec.width > 0) {
            u0 = std::clamp(src_x / static_cast<f32>(rec.width), 0.0f, 1.0f);
            u1 = std::clamp(static_cast<f32>(rc->right) / static_cast<f32>(rec.width), 0.0f, 1.0f);
        }
        if (rec.height > 0) {
            v0 = std::clamp(src_y / static_cast<f32>(rec.height), 0.0f, 1.0f);
            v1 = std::clamp(static_cast<f32>(rc->bottom) / static_cast<f32>(rec.height), 0.0f, 1.0f);
        }
    }
    self->host_->draw_sprite_rect_cropped(
        rec.host_handle, frame,
        static_cast<f32>(x), static_cast<f32>(y), w, h,
        src_x, src_y, u0, v0, u1, v1,
        self->sprite_rgb_[0], self->sprite_rgb_[1], self->sprite_rgb_[2], false
    );
}

void ClientBridge::api_spr_draw_holes(int frame, int x, int y, const gsr_rect_t* rc) {
    api_spr_draw(frame, x, y, rc);
}

void ClientBridge::api_spr_draw_additive(int frame, int x, int y, const gsr_rect_t* rc) {
    auto* self = active_instance_;
    if (!self || !self->host_ || self->active_sprite_ <= 0) return;
    if (static_cast<std::size_t>(self->active_sprite_) > self->sprites_.size()) return;
    const auto& rec = self->sprites_[static_cast<std::size_t>(self->active_sprite_ - 1)];
    f32 w = static_cast<f32>(rec.width);
    f32 h = static_cast<f32>(rec.height);
    f32 src_x = 0.0f;
    f32 src_y = 0.0f;
    f32 u0 = 0.0f;
    f32 v0 = 0.0f;
    f32 u1 = 1.0f;
    f32 v1 = 1.0f;
    if (rc) {
        const int rw = rc->right - rc->left;
        const int rh = rc->bottom - rc->top;
        if (rw <= 0 || rh <= 0) return;
        src_x = static_cast<f32>(rc->left);
        src_y = static_cast<f32>(rc->top);
        w = static_cast<f32>(rw);
        h = static_cast<f32>(rh);
        if (rec.width > 0) {
            u0 = std::clamp(src_x / static_cast<f32>(rec.width), 0.0f, 1.0f);
            u1 = std::clamp(static_cast<f32>(rc->right) / static_cast<f32>(rec.width), 0.0f, 1.0f);
        }
        if (rec.height > 0) {
            v0 = std::clamp(src_y / static_cast<f32>(rec.height), 0.0f, 1.0f);
            v1 = std::clamp(static_cast<f32>(rc->bottom) / static_cast<f32>(rec.height), 0.0f, 1.0f);
        }
    }
    self->host_->draw_sprite_rect_cropped(
        rec.host_handle, frame,
        static_cast<f32>(x), static_cast<f32>(y), w, h,
        src_x, src_y, u0, v0, u1, v1,
        self->sprite_rgb_[0], self->sprite_rgb_[1], self->sprite_rgb_[2], true
    );
}

void ClientBridge::api_fill_rgba(int x, int y, int w, int h, int r, int g, int b, int a) {
    auto* self = active_instance_;
    if (!self || !self->host_) return;
    self->host_->draw_fill_rgba(
        static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(w), static_cast<f32>(h),
        static_cast<u8>(std::clamp(r, 0, 255)),
        static_cast<u8>(std::clamp(g, 0, 255)),
        static_cast<u8>(std::clamp(b, 0, 255)),
        static_cast<u8>(std::clamp(a, 0, 255))
    );
}

int ClientBridge::api_get_screen_info(gsr_screen_info_t* info) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !info) return 0;
    if (info->iSize < static_cast<int>(sizeof(gsr_screen_info_t))) return 0;
    info->iWidth = static_cast<int>(self->host_->screen_width());
    info->iHeight = static_cast<int>(self->host_->screen_height());
    info->iFlags = 1;
    info->iCharHeight = 16;
    for (int i = 0; i < 256; ++i) info->charWidths[i] = 10;
    return 1;
}

int ClientBridge::api_draw_console_string(int x, int y, const char* str) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !str) return x;
    self->host_->draw_text(
        static_cast<f32>(x), static_cast<f32>(y), str,
        self->text_rgb_[0], self->text_rgb_[1], self->text_rgb_[2], 1.0f
    );
    return x + static_cast<int>(std::strlen(str)) * 10;
}

void ClientBridge::api_draw_set_text_color(float r, float g, float b) {
    auto* self = active_instance_;
    if (!self) return;
    self->text_rgb_[0] = std::clamp(r, 0.0f, 1.0f);
    self->text_rgb_[1] = std::clamp(g, 0.0f, 1.0f);
    self->text_rgb_[2] = std::clamp(b, 0.0f, 1.0f);
}

int ClientBridge::api_hook_user_msg(const char* name, gsr_pfn_user_msg_hook_t fn) {
    auto* self = active_instance_;
    if (!self || !name || !*name || !fn) return 0;
    self->msg_hooks_[name] = fn;
    return 1;
}

int ClientBridge::api_client_cmd(const char* cmd) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !cmd) return 0;
    self->host_->execute_client_cmd(cmd);
    return 1;
}

void ClientBridge::api_console_print(const char* str) {
    auto* self = active_instance_;
    if (self && self->host_ && str) self->host_->console_print(str);
}

float ClientBridge::api_get_cvar_float(const char* name) {
    auto* self = active_instance_;
    return (self && self->host_ && name) ? self->host_->get_cvar_float(name) : 0.0f;
}

const char* ClientBridge::api_get_cvar_string(const char* name) {
    auto* self = active_instance_;
    if (!self || !self->host_ || !name) return "";
    auto& slot = self->cvar_ring_[self->cvar_ring_cursor_];
    self->cvar_ring_cursor_ = (self->cvar_ring_cursor_ + 1u) % self->cvar_ring_.size();
    slot = self->host_->get_cvar_string(name);
    return slot.c_str();
}

void ClientBridge::api_cvar_set_value(const char* name, float val) {
    auto* self = active_instance_;
    if (self && self->host_ && name) self->host_->set_cvar_float(name, val);
}

void ClientBridge::api_play_sound(const char* name, float vol) {
    auto* self = active_instance_;
    if (self && self->host_ && name) self->host_->play_sound_by_name(name, vol);
}

float ClientBridge::api_get_client_time() {
    auto* self = active_instance_;
    return (self && self->host_) ? self->host_->client_time() : 0.0f;
}

void* ClientBridge::api_studio_calloc(int num, size_t sz) {
    if (num <= 0 || sz == 0u) return nullptr;
    void* ptr = std::calloc(static_cast<std::size_t>(num), sz);
    if (ptr && active_instance_) {
        active_instance_->studio_allocs_.push_back(ptr);
    }
    return ptr;
}

int ClientBridge::api_studio_is_hardware() { return 1; }
void ClientBridge::api_studio_setup_skin(void*, int) {}
void ClientBridge::api_efx_spark(const float*, int, int, int) {}
void ClientBridge::api_efx_muzzle(const float*, int) {}
void ClientBridge::api_efx_decal(int, int, int, const float*, int) {}

void ClientBridge::api_event_play_sound(int, const float*, int, const char* sample, float vol, float, int, int) {
    api_play_sound(sample, vol);
}

void ClientBridge::api_event_stop_sound(int, int, const char*) {}
int ClientBridge::api_event_find_model(const char*) { return 0; }

} // namespace gsr::compat
