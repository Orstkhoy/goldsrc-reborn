#include "gsr/runtime/engine_ffi.h"

#include "gsr/formats/mod_manifest.hpp"
#include "gsr/net/protocol.hpp"
#include "gsr/rhi/rhi_types.hpp"
#include "gsr/runtime/engine.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

static_assert(sizeof(GsrAiUtilityBar) == 40, "GsrAiUtilityBar ABI size drift");
static_assert(sizeof(GsrAiWeaponSlot) == 44, "GsrAiWeaponSlot ABI size drift");
static_assert(sizeof(GsrAiRadarEdge) == 20, "GsrAiRadarEdge ABI size drift");
static_assert(sizeof(GsrAiRadarBlip) == 20, "GsrAiRadarBlip ABI size drift");
static_assert(sizeof(GsrAiBotSummary) == 64, "GsrAiBotSummary ABI size drift");
static_assert(sizeof(GsrAiStudioSnapshot) == 4592, "GsrAiStudioSnapshot ABI size drift");
static_assert(sizeof(GsrAiStudioCommand) == 16, "GsrAiStudioCommand ABI size drift");

#if !defined(__APPLE__)
extern "C" int gsr_desktop_entry(int argc, char** argv);
#endif

namespace {

void clear_err(char* err_buf, size_t err_cap) noexcept {
    if (err_buf != nullptr && err_cap > 0u) {
        err_buf[0] = '\0';
    }
}

void write_err(char* err_buf, size_t err_cap, std::string_view msg) noexcept {
    if (err_buf == nullptr || err_cap == 0u) {
        return;
    }
    const size_t n = std::min(msg.size(), err_cap - 1u);
    if (n > 0u) {
        std::memcpy(err_buf, msg.data(), n);
    }
    err_buf[n] = '\0';
}

void copy_cstr(char* dst, size_t cap, std::string_view src) noexcept {
    if (dst == nullptr || cap == 0u) {
        return;
    }
    const size_t n = std::min(src.size(), cap - 1u);
    if (n > 0u) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

bool ascii_iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        const auto ca = static_cast<unsigned char>(a[i]);
        const auto cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb)) {
            return false;
        }
    }
    return true;
}

std::filesystem::path path_from_utf8(const char* utf8) {
    if (utf8 == nullptr || *utf8 == '\0') {
        return {};
    }
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8))
    );
}

uint32_t count_bsp_maps_in_mod(const std::filesystem::path& mod_root) {
    std::error_code ec;
    std::filesystem::path maps_dir = mod_root / "maps";
    if (!std::filesystem::is_directory(maps_dir, ec) || ec) {
        maps_dir.clear();
        std::error_code dir_ec;
        std::filesystem::directory_iterator it(mod_root, dir_ec);
        const std::filesystem::directory_iterator end{};
        while (!dir_ec && it != end) {
            std::error_code entry_ec;
            if (it->is_directory(entry_ec) && !entry_ec &&
                ascii_iequals(it->path().filename().string(), "maps")) {
                maps_dir = it->path();
                break;
            }
            it.increment(dir_ec);
        }
    }
    if (maps_dir.empty()) {
        return 0u;
    }

    uint32_t count = 0u;
    std::error_code map_ec;
    std::filesystem::directory_iterator it(maps_dir, map_ec);
    const std::filesystem::directory_iterator end{};
    while (!map_ec && it != end) {
        std::error_code entry_ec;
        if (it->is_regular_file(entry_ec) && !entry_ec &&
            ascii_iequals(it->path().extension().string(), ".bsp")) {
            ++count;
        }
        it.increment(map_ec);
    }
    return count;
}

} // namespace

extern "C" {

GSR_FFI_API const char* gsr_ffi_version(void) {
#ifdef GSR_VERSION_STRING
    return GSR_VERSION_STRING;
#else
    return "0.11.4.1";
#endif
}

GSR_FFI_API void gsr_ffi_default_launch_options(GsrLaunchOptions* out_opts) {
    if (out_opts == nullptr) {
        return;
    }
    std::memset(out_opts, 0, sizeof(*out_opts));
    out_opts->base_path = ".";
    out_opts->game_dir = "valve";
    out_opts->map_path = nullptr;
    out_opts->rhi_backend = "auto";
    out_opts->connect_addr = nullptr;
    out_opts->player_name = nullptr;
    out_opts->exec_cfg = nullptr;
    out_opts->startup_cmd = nullptr;
    out_opts->port = gsr::net::kDefaultPort;
    out_opts->host_listen = 0u;
    out_opts->dedicated = 0u;
    out_opts->headless = 0u;
    out_opts->enable_validation = 1u;
}

GSR_FFI_API int gsr_ffi_probe_mod(const char* mod_dir_utf8, GsrModInfo* out_info) {
    if (out_info != nullptr) {
        std::memset(out_info, 0, sizeof(*out_info));
    }
    if (mod_dir_utf8 == nullptr || *mod_dir_utf8 == '\0' || out_info == nullptr) {
        return -1;
    }

    try {
        const std::filesystem::path mod_path = path_from_utf8(mod_dir_utf8).lexically_normal();
        std::error_code ec;
        if (!std::filesystem::is_directory(mod_path, ec) || ec) {
            return 1;
        }

        const gsr::formats::ModManifest manifest = gsr::formats::detect_mod_manifest(mod_path);
        const uint32_t map_count = count_bsp_maps_in_mod(mod_path);

        out_info->valid = (manifest.has_liblist || map_count > 0u) ? 1u : 0u;
        out_info->map_count = map_count;
        copy_cstr(out_info->dir_name, sizeof(out_info->dir_name), manifest.mod_dir_name);
        copy_cstr(out_info->display_name, sizeof(out_info->display_name), manifest.game_title);
        copy_cstr(out_info->start_map, sizeof(out_info->start_map), manifest.start_map);
        copy_cstr(out_info->train_map, sizeof(out_info->train_map), manifest.train_map);
        return 0;
    } catch (...) {
        std::memset(out_info, 0, sizeof(*out_info));
        return -2;
    }
}

GSR_FFI_API int gsr_ffi_run_headless_smoke(const char* rhi_backend_utf8, char* err_buf, size_t err_cap) {
    clear_err(err_buf, err_cap);
    try {
        gsr::rhi::BackendType backend = gsr::rhi::BackendType::Null;
        if (rhi_backend_utf8 != nullptr && *rhi_backend_utf8 != '\0') {
            auto parsed = gsr::rhi::parse_backend_type(rhi_backend_utf8);
            if (!parsed.has_value()) {
                write_err(err_buf, err_cap, "Unknown RHI backend");
                return 1;
            }
            backend = *parsed;
        }

        gsr::runtime::EngineConfig config{};
        config.graphics_backend = backend;
        config.load_default_testchamber = true;
        config.enable_audio = false;
        config.enable_gpu_validation = false;

        gsr::runtime::Engine engine;
        auto init_res = engine.initialize(config);
        if (!init_res) {
            write_err(err_buf, err_cap, init_res.error().message);
            return 1;
        }

        engine.tick_once();
        engine.shutdown();
        return 0;
    } catch (const std::exception& ex) {
        write_err(err_buf, err_cap, ex.what());
        return -2;
    } catch (...) {
        write_err(err_buf, err_cap, "Unhandled exception in gsr_ffi_run_headless_smoke");
        return -2;
    }
}

GSR_FFI_API int gsr_ffi_launch_desktop(const GsrLaunchOptions* opts, char* err_buf, size_t err_cap) {
    clear_err(err_buf, err_cap);
#if defined(__APPLE__)
    (void)opts;
    write_err(err_buf, err_cap, "Desktop launch via FFI is not supported on macOS");
    return -1;
#else
    try {
        GsrLaunchOptions local_opts{};
        if (opts != nullptr) {
            local_opts = *opts;
        } else {
            gsr_ffi_default_launch_options(&local_opts);
        }

        std::vector<std::string> args;
        args.reserve(16);
        args.emplace_back("goldsrc_reborn");

        auto add_kv = [&](std::string_view flag, const char* val) {
            if (val != nullptr && *val != '\0') {
                std::string s(flag);
                s.append(val);
                args.push_back(std::move(s));
            }
        };

        add_kv("--base=", local_opts.base_path);
        add_kv("--game=", local_opts.game_dir);
        add_kv("--map=", local_opts.map_path);
        add_kv("--rhi=", local_opts.rhi_backend);
        add_kv("--connect=", local_opts.connect_addr);
        add_kv("--name=", local_opts.player_name);
        add_kv("--exec=", local_opts.exec_cfg);
        add_kv("--cmd=", local_opts.startup_cmd);

        if (local_opts.port != 0u) {
            args.push_back("--port=" + std::to_string(local_opts.port));
        }
        if (local_opts.host_listen != 0u) {
            args.emplace_back("--host");
        }
        if (local_opts.dedicated != 0u) {
            args.emplace_back("--dedicated");
        }
        if (local_opts.headless != 0u) {
            args.emplace_back("--headless");
        }
        if (local_opts.enable_validation == 0u) {
            args.emplace_back("--no-validation");
        }

        std::vector<char*> argv_ptrs;
        argv_ptrs.reserve(args.size() + 1u);
        for (std::string& s : args) {
            argv_ptrs.push_back(s.data());
        }
        argv_ptrs.push_back(nullptr);

        const int rc = gsr_desktop_entry(static_cast<int>(args.size()), argv_ptrs.data());
        if (rc != 0 && err_buf != nullptr && err_cap > 0u && err_buf[0] == '\0') {
            write_err(err_buf, err_cap, "Desktop engine exited with code " + std::to_string(rc));
        }
        return rc;
    } catch (const std::exception& ex) {
        write_err(err_buf, err_cap, ex.what());
        return -2;
    } catch (...) {
        write_err(err_buf, err_cap, "Unhandled exception in gsr_ffi_launch_desktop");
        return -2;
    }
#endif
}

GSR_FFI_API int gsr_ffi_get_ai_studio_snapshot(GsrAiStudioSnapshot* out_snapshot) {
    if (out_snapshot == nullptr) {
        return -1;
    }
    return gsr::runtime::Engine::read_active_ai_studio_snapshot(*out_snapshot);
}

GSR_FFI_API int gsr_ffi_send_ai_studio_command(const GsrAiStudioCommand* cmd) {
    if (cmd == nullptr) {
        return -1;
    }
    return gsr::runtime::Engine::dispatch_active_ai_studio_command(*cmd);
}

} // extern "C"
