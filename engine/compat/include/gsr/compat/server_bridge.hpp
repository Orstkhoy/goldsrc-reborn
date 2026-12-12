#pragma once

#include "gsr/compat/goldsrc_abi.hpp"
#include "gsr/core/types.hpp"

#include <array>
#include <deque>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::compat {

struct ServerTraceHit {
    bool all_solid = false;
    bool start_solid = false;
    bool in_open = true;
    bool in_water = false;
    f32 fraction = 1.0f;
    Vec3 end_pos{};
    Vec3 plane_normal{};
    f32 plane_dist = 0.0f;
};

struct UserMessagePacket {
    std::string name;
    std::vector<u8> payload;
};

// Host interface implemented by Engine (keeps gsr_compat decoupled from physics/audio/rhi).
class IServerHost {
public:
    virtual ~IServerHost() = default;

    virtual ServerTraceHit trace_hull(Vec3 start_g, Vec3 end_g, u32 hull_index) = 0;
    virtual i32 point_contents(Vec3 point_g) = 0;
    virtual void emit_sound(const std::string& sample, Vec3 origin_g, f32 volume, f32 pitch, bool spatial) = 0;
    virtual void register_cvar(const std::string& name, const std::string& value) = 0;
    virtual f32 get_cvar_float(const std::string& name) = 0;
    virtual std::string get_cvar_string(const std::string& name) = 0;
    virtual void set_cvar_string(const std::string& name, const std::string& value) = 0;
    virtual void console_print(const std::string& text) = 0;
    virtual void request_changelevel(const std::string& map_name) = 0;
};

// Loads a GoldSrc-compatible server game shared library (hl.dll / libhl.so / libserver.so)
// through the isolated C-ABI boundary, manages the 1024-slot edict pool + string arena,
// spawns map entities, and runs server ticks.
class ServerBridge {
public:
    static constexpr u32 kMaxEdicts = 1024;
    static constexpr std::size_t kStringArenaBytes = 256u * 1024u;

    ServerBridge();
    ~ServerBridge();

    ServerBridge(const ServerBridge&) = delete;
    ServerBridge& operator=(const ServerBridge&) = delete;

    [[nodiscard]] Result<bool> load_library(const std::filesystem::path& library_path, IServerHost* host);
    void unload();

    [[nodiscard]] bool is_loaded() const noexcept { return lib_handle_ != nullptr; }
    [[nodiscard]] const std::filesystem::path& loaded_path() const noexcept { return loaded_path_; }

    // Activates a map inside the loaded server DLL and spawns BSP entities via pfnKeyValue + pfnSpawn.
    void activate_map(
        std::string_view map_name,
        const std::vector<std::pair<std::string, std::unordered_map<std::string, std::string>>>& bsp_entities
    );
    void deactivate_map();

    // Advances one server tick (updates globalvars_t::time, calls pfnStartFrame + due pfnThink callbacks).
    void tick(f32 dt, Vec3 player_origin_g, Vec3 player_angles_deg);

    // Allocates an immutable string inside the contiguous string arena and returns its GoldSrc integer offset.
    [[nodiscard]] gsr_string_t alloc_string(std::string_view text);
    [[nodiscard]] const char* string_from_index(gsr_string_t ofs) const noexcept;

    [[nodiscard]] u32 active_edict_count() const noexcept;
    [[nodiscard]] u32 precached_model_count() const noexcept { return static_cast<u32>(precached_models_.size()); }
    [[nodiscard]] u32 precached_sound_count() const noexcept { return static_cast<u32>(precached_sounds_.size()); }
    [[nodiscard]] std::vector<UserMessagePacket> take_user_messages();

    [[nodiscard]] const gsr_globalvars_t& globals() const noexcept { return globals_; }
    [[nodiscard]] gsr_edict_t* edict_at(u32 index) noexcept;

private:
    struct ActiveGuard {
        ServerBridge* prev = nullptr;
        explicit ActiveGuard(ServerBridge* cur) noexcept;
        ~ActiveGuard() noexcept;
        ActiveGuard(const ActiveGuard&) = delete;
        ActiveGuard& operator=(const ActiveGuard&) = delete;
    };

    struct RegisteredCvar {
        gsr_cvar_t* ptr = nullptr;
        std::string name;
        std::string cached_string;
    };

    // Zero-padded wrapper around gsr_enginefuncs_t so a raw HL1 DLL reading a larger
    // enginefuncs_t table during GiveFnptrsToDll reads safe zeroes instead of OOB memory.
    struct PaddedEngineFuncs {
        gsr_enginefuncs_t funcs{};
        std::array<void*, 256> abi_guard_pad{};
    };

    static ServerBridge* active_instance_;

    void reset_edicts();
    void populate_enginefuncs();
    void sync_registered_cvars();
    void sync_registered_cvar(std::string_view name);
    gsr_edict_t* create_edict_internal();
    void free_edict_internal(gsr_edict_t* e);

    // Static C-ABI trampolines wired into enginefuncs_t
    static int api_precache_model(const char* s);
    static int api_precache_sound(const char* s);
    static void api_set_model(gsr_edict_t* e, const char* m);
    static int api_model_index(const char* m);
    static void api_set_size(gsr_edict_t* e, const float* mn, const float* mx);
    static void api_set_origin(gsr_edict_t* e, const float* org);
    static void api_emit_sound(gsr_edict_t* entity, int channel, const char* sample, float volume, float attenuation, int fFlags, int pitch);
    static void api_emit_ambient_sound(gsr_edict_t* entity, const float* pos, const char* samp, float vol, float attenuation, int fFlags, int pitch);
    static void api_trace_line(const float* v1, const float* v2, int fNoMonsters, gsr_edict_t* skip, gsr_trace_result_t* ptr);
    static void api_trace_hull(const float* v1, const float* v2, int fNoMonsters, int hullNumber, gsr_edict_t* skip, gsr_trace_result_t* ptr);
    static int api_point_contents(const float* vec);
    static gsr_edict_t* api_create_entity();
    static void api_remove_entity(gsr_edict_t* e);
    static gsr_edict_t* api_create_named_entity(gsr_string_t className);
    static gsr_edict_t* api_find_entity_in_sphere(gsr_edict_t* start, const float* org, float rad);
    static gsr_edict_t* api_find_entity_by_string(gsr_edict_t* start, const char* field, const char* value);
    static int api_index_of_edict(const gsr_edict_t* e);
    static gsr_edict_t* api_pentity_of_ent_index(int idx);
    static gsr_string_t api_alloc_string(const char* sz);
    static const char* api_sz_from_index(gsr_string_t idx);
    static void api_cvar_register(gsr_cvar_t* pCvar);
    static float api_cvar_get_float(const char* name);
    static const char* api_cvar_get_string(const char* name);
    static void api_cvar_set_float(const char* name, float val);
    static void api_cvar_set_string(const char* name, const char* val);
    static void api_alert_message(int atype, const char* fmt, ...);
    static void api_server_print(const char* msg);
    static int api_reg_user_msg(const char* name, int size);
    static void api_message_begin(int dest, int type, const float* origin, gsr_edict_t* ed);
    static void api_message_end();
    static void api_write_byte(int val);
    static void api_write_short(int val);
    static void api_write_long(int val);
    static void api_write_string(const char* sz);
    static void api_change_level(const char* s1, const char* s2);
    static float api_time();

    void* lib_handle_ = nullptr;
    std::filesystem::path loaded_path_;
    IServerHost* host_ = nullptr;
    bool map_active_ = false;

    PaddedEngineFuncs engine_funcs_padded_{};
    gsr_dll_functions_t dll_funcs_{};
    gsr_globalvars_t globals_{};

    std::vector<char> string_arena_;
    std::size_t string_cursor_ = 1; // Offset 0 is always ""
    std::unordered_map<std::string, gsr_string_t> string_cache_;
    std::array<std::string, 16> cvar_ring_{};
    std::size_t cvar_ring_cursor_ = 0;
    std::deque<RegisteredCvar> registered_cvars_;

    std::vector<gsr_edict_t> edicts_;
    int next_serial_ = 1;

    std::vector<std::string> precached_models_;
    std::vector<std::string> precached_sounds_;

    std::vector<std::string> user_msg_names_;
    bool msg_active_ = false;
    UserMessagePacket pending_msg_{};
    std::vector<UserMessagePacket> queued_msgs_;
};

} // namespace gsr::compat
