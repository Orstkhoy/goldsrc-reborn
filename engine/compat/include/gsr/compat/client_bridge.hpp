#pragma once

#include "gsr/compat/goldsrc_abi.hpp"
#include "gsr/core/types.hpp"

#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::compat {

// Host interface implemented by Engine to feed ClientBridge 2D draw calls, audio, and CVars.
class IClientHost {
public:
    virtual ~IClientHost() = default;

    virtual u32 screen_width() const noexcept = 0;
    virtual u32 screen_height() const noexcept = 0;
    virtual f32 client_time() const noexcept = 0;

    virtual void draw_fill_rgba(f32 x, f32 y, f32 w, f32 h, u8 r, u8 g, u8 b, u8 a) = 0;
    virtual void draw_text(f32 x, f32 y, std::string_view text, f32 r, f32 g, f32 b, f32 a) = 0;
    virtual void draw_sprite_rect(i32 sprite_handle, i32 frame, f32 x, f32 y, f32 w, f32 h, f32 r, f32 g, f32 b, bool additive) = 0;
    virtual void draw_sprite_rect_cropped(
        i32 sprite_handle, i32 frame,
        f32 x, f32 y, f32 w, f32 h,
        f32 src_x, f32 src_y, f32 u0, f32 v0, f32 u1, f32 v1,
        f32 r, f32 g, f32 b, bool additive) {
        (void)src_x; (void)src_y; (void)u0; (void)v0; (void)u1; (void)v1;
        draw_sprite_rect(sprite_handle, frame, x, y, w, h, r, g, b, additive);
    }
    virtual i32 load_hud_sprite(const std::string& path, i32& out_w, i32& out_h, i32& out_frames) = 0;

    virtual void play_sound_by_name(const std::string& name, f32 volume) = 0;
    virtual void execute_client_cmd(const std::string& cmd) = 0;
    virtual void console_print(const std::string& text) = 0;
    virtual f32 get_cvar_float(const std::string& name) = 0;
    virtual std::string get_cvar_string(const std::string& name) = 0;
    virtual void set_cvar_float(const std::string& name, f32 value) = 0;
};

// Loads a GoldSrc-compatible client game shared library (client.dll / libclient.so)
// through the isolated C-ABI boundary, dispatches UserMessages, and runs HUD_Redraw.
class ClientBridge {
public:
    ClientBridge();
    ~ClientBridge();

    ClientBridge(const ClientBridge&) = delete;
    ClientBridge& operator=(const ClientBridge&) = delete;

    [[nodiscard]] Result<bool> load_library(const std::filesystem::path& library_path, IClientHost* host);
    void unload();

    [[nodiscard]] bool is_loaded() const noexcept { return lib_handle_ != nullptr; }
    [[nodiscard]] const std::filesystem::path& loaded_path() const noexcept { return loaded_path_; }

    void dispatch_user_message(std::string_view name, std::span<const u8> payload);
    void frame(f64 dt, Vec3 origin_g, Vec3 view_angles_deg, f32 fov);
    void redraw(f32 time_seconds);

    [[nodiscard]] u32 registered_user_msg_hooks() const noexcept { return static_cast<u32>(msg_hooks_.size()); }

private:
    struct ActiveGuard {
        ClientBridge* prev = nullptr;
        explicit ActiveGuard(ClientBridge* cur) noexcept;
        ~ActiveGuard() noexcept;
        ActiveGuard(const ActiveGuard&) = delete;
        ActiveGuard& operator=(const ActiveGuard&) = delete;
    };

    // Zero-padded wrapper around gsr_cl_enginefuncs_t so a raw HL1 client DLL reading a
    // larger cl_enginefunc_t table during Initialize() reads safe zeroes instead of OOB memory.
    struct PaddedClEngineFuncs {
        gsr_cl_enginefuncs_t funcs{};
        std::array<void*, 256> abi_guard_pad{};
    };

    struct SpriteRec {
        i32 host_handle = 0;
        i32 width = 16;
        i32 height = 16;
        i32 frames = 1;
    };

    static ClientBridge* active_instance_;

    void populate_cl_enginefuncs();

    static gsr_hsprite_t api_spr_load(const char* path);
    static int api_spr_frames(gsr_hsprite_t h);
    static int api_spr_height(gsr_hsprite_t h, int frame);
    static int api_spr_width(gsr_hsprite_t h, int frame);
    static void api_spr_set(gsr_hsprite_t h, int r, int g, int b);
    static void api_spr_draw(int frame, int x, int y, const gsr_rect_t* rc);
    static void api_spr_draw_holes(int frame, int x, int y, const gsr_rect_t* rc);
    static void api_spr_draw_additive(int frame, int x, int y, const gsr_rect_t* rc);
    static void api_fill_rgba(int x, int y, int w, int h, int r, int g, int b, int a);
    static int api_get_screen_info(gsr_screen_info_t* info);
    static int api_draw_console_string(int x, int y, const char* str);
    static void api_draw_set_text_color(float r, float g, float b);
    static int api_hook_user_msg(const char* name, gsr_pfn_user_msg_hook_t fn);
    static int api_client_cmd(const char* cmd);
    static void api_console_print(const char* str);
    static float api_get_cvar_float(const char* name);
    static const char* api_get_cvar_string(const char* name);
    static void api_cvar_set_value(const char* name, float val);
    static void api_play_sound(const char* name, float vol);
    static float api_get_client_time();

    static void* api_studio_calloc(int num, size_t sz);
    static int api_studio_is_hardware();
    static void api_studio_setup_skin(void*, int);
    static void api_efx_spark(const float*, int, int, int);
    static void api_efx_muzzle(const float*, int);
    static void api_efx_decal(int, int, int, const float*, int);
    static void api_event_play_sound(int, const float*, int, const char* sample, float vol, float, int, int);
    static void api_event_stop_sound(int, int, const char*);
    static int api_event_find_model(const char*);

    void* lib_handle_ = nullptr;
    std::filesystem::path loaded_path_;
    IClientHost* host_ = nullptr;

    PaddedClEngineFuncs cl_funcs_padded_{};
    gsr_cl_export_funcs_t exports_{};
    gsr_studio_api_t studio_api_{};
    gsr_efx_api_t efx_api_{};
    gsr_event_api_t event_api_{};

    std::unordered_map<std::string, gsr_pfn_user_msg_hook_t> msg_hooks_;
    std::vector<SpriteRec> sprites_;
    std::unordered_map<std::string, gsr_hsprite_t> sprite_path_cache_;
    gsr_hsprite_t active_sprite_ = 0;
    f32 sprite_rgb_[3] = {1.0f, 1.0f, 1.0f};
    f32 text_rgb_[3] = {1.0f, 0.72f, 0.20f};
    std::array<std::string, 16> cvar_ring_{};
    std::size_t cvar_ring_cursor_ = 0;
    std::vector<void*> studio_allocs_;
};

} // namespace gsr::compat
