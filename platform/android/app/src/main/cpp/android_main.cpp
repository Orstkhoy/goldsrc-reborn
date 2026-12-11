#include "gsr/core/log.hpp"
#include "gsr/formats/wad3.hpp"
#include "gsr/runtime/engine.hpp"

#include <android/native_window_jni.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

struct AndroidRuntime {
    // Lock hierarchy when both mutexes are held: engine_mutex -> state_mutex.
    // render_thread never locks engine_mutex; stop_render_loop joins render_thread
    // before acquiring engine_mutex to shut down and reset engine.
    std::mutex engine_mutex;
    std::mutex state_mutex;
    std::atomic<bool> running{false};
    std::thread render_thread;

    ANativeWindow* native_window = nullptr;
    std::unique_ptr<gsr::runtime::Engine> engine;
    std::filesystem::path base_path;

    // Persisted across SurfaceView destroy/recreate cycles (guarded by engine_mutex).
    std::unordered_map<std::string, std::vector<gsr::u8>> virtual_files;
    std::vector<std::vector<gsr::u8>> wad_buffers;

    // Pending work drained on render_thread (guarded by state_mutex).
    bool resize_pending = false;
    gsr::u32 pending_w = 0;
    gsr::u32 pending_h = 0;

    bool pending_bsp = false;
    bool pending_testchamber = false;
    bool pending_exec_startup_configs = false;
    std::vector<gsr::u8> pending_bsp_bytes;
    std::string pending_bsp_name;
    std::vector<std::string> pending_commands;

    // Camera and touch controls (guarded by state_mutex).
    gsr::f32 camera_yaw = 0.0f;
    gsr::f32 camera_pitch = 0.0f;
    gsr::f32 move_forward = 0.0f;
    gsr::f32 move_strafe = 0.0f;
    bool jump_pressed = false;
    bool crouch_enabled = false;

    // Thread-safe cached HUD state updated from Engine on render_thread.
    std::string hud_status = "GoldSrc Reborn v0.4.0 | Loading...";
    std::atomic<int> current_fps{0};
    std::atomic<int> current_speed_ups{0};
    std::atomic<bool> cached_noclip{false};
    std::atomic<bool> cached_fullbright{false};
};

AndroidRuntime g_app;

std::string jstring_to_std(JNIEnv* env, jstring jstr) {
    if (jstr == nullptr) {
        return {};
    }
    const char* chars = env->GetStringUTFChars(jstr, nullptr);
    std::string out(chars ? chars : "");
    if (chars != nullptr) {
        env->ReleaseStringUTFChars(jstr, chars);
    }
    return out;
}

// Sanitizes arbitrary text into valid Android JNI Modified UTF-8 (1-3 byte sequences, no embedded NULs)
// so NewStringUTF never aborts under ART CheckJNI on legacy 8-bit GoldSrc .cfg/.wad strings.
std::string sanitize_for_jni_utf8(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    const std::size_t n = input.size();
    std::size_t i = 0;
    while (i < n) {
        const auto b0 = static_cast<unsigned char>(input[i]);
        if (b0 >= 0x01u && b0 <= 0x7Fu) {
            out.push_back(static_cast<char>(b0));
            ++i;
        } else if (b0 >= 0xC2u && b0 <= 0xDFu && i + 1 < n) {
            const auto b1 = static_cast<unsigned char>(input[i + 1]);
            if ((b1 & 0xC0u) == 0x80u) {
                out.push_back(static_cast<char>(b0));
                out.push_back(static_cast<char>(b1));
                i += 2;
            } else {
                out.push_back('?');
                ++i;
            }
        } else if (b0 >= 0xE0u && b0 <= 0xEFu && i + 2 < n) {
            const auto b1 = static_cast<unsigned char>(input[i + 1]);
            const auto b2 = static_cast<unsigned char>(input[i + 2]);
            const bool valid_cont = ((b1 & 0xC0u) == 0x80u) && ((b2 & 0xC0u) == 0x80u);
            const bool overlong = (b0 == 0xE0u && b1 < 0xA0u);
            const bool surrogate = (b0 == 0xEDu && b1 >= 0xA0u);
            if (valid_cont && !overlong && !surrogate) {
                out.push_back(static_cast<char>(b0));
                out.push_back(static_cast<char>(b1));
                out.push_back(static_cast<char>(b2));
                i += 3;
            } else {
                out.push_back('?');
                ++i;
            }
        } else {
            out.push_back('?');
            ++i;
        }
    }
    return out;
}

jstring std_to_jstring(JNIEnv* env, std::string_view text) {
    const std::string safe = sanitize_for_jni_utf8(text);
    return env->NewStringUTF(safe.c_str());
}

std::optional<std::string> normalize_virtual_path_key(std::string_view raw) {
    if (raw.empty() || raw.find('\0') != std::string_view::npos) {
        return std::nullopt;
    }

    std::string cleaned(raw);
    std::replace(cleaned.begin(), cleaned.end(), '\\', '/');
    if (cleaned.front() == '/' || cleaned.back() == '/') {
        return std::nullopt;
    }

    if (cleaned.size() >= 2 && cleaned[1] == ':') {
        const auto c0 = static_cast<unsigned char>(cleaned[0]);
        if ((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z')) {
            return std::nullopt;
        }
    }

    std::vector<std::string> segments;
    std::size_t pos = 0;
    while (pos < cleaned.size()) {
        const std::size_t slash = cleaned.find('/', pos);
        const std::size_t end = (slash == std::string::npos) ? cleaned.size() : slash;
        if (end > pos) {
            std::string seg = cleaned.substr(pos, end - pos);
            if (seg == ".") {
                // Skip no-op current-directory segment.
            } else if (seg == "..") {
                if (segments.empty()) {
                    return std::nullopt;
                }
                segments.pop_back();
            } else {
                segments.push_back(gsr::formats::to_lower_ascii(seg));
            }
        }
        if (slash == std::string::npos) {
            break;
        }
        pos = slash + 1;
    }

    if (segments.empty()) {
        return std::nullopt;
    }

    std::string out;
    for (std::size_t i = 0; i < segments.size(); ++i) {
        if (i > 0) {
            out.push_back('/');
        }
        out += segments[i];
    }
    return out;
}

void enqueue_console_command(std::string command) {
    if (command.empty()) {
        return;
    }
    std::scoped_lock lock(g_app.state_mutex);
    g_app.pending_commands.push_back(std::move(command));
}

std::string build_hud_status(
    const gsr::runtime::Engine& engine,
    int fps,
    int speed_ups,
    gsr::f32 yaw,
    gsr::f32 pitch
) {
    const bool has_world = engine.has_loaded_world();
    const auto& wi = engine.loaded_world_info();
    const std::string map_name = (has_world && !wi.map_name.empty()) ? wi.map_name : "No Map";
    const char* mode = engine.is_noclip() ? "NOCLIP" : "WALK";
    const char* sky_tag = wi.has_tga_skybox ? "Sky:TGA" : "Sky:Proc";

    std::string pvs_tag = "PVS:OFF";
    if (wi.has_pvs) {
        if (engine.is_pvs_culling_active()) {
            pvs_tag = "PVS:" + std::to_string(wi.visible_batch_count) + "/" + std::to_string(wi.batch_count);
        } else {
            pvs_tag = "PVS:ALL";
        }
    }

    std::string out = map_name + " | " + mode + " | " +
                      std::to_string(fps) + " FPS | " +
                      std::to_string(speed_ups) + " ups | " +
                      sky_tag + " | " + pvs_tag;

    if (engine.cvars().get_bool("cl_showpos", false)) {
        out.push_back('\n');
        out += engine.format_showpos(yaw, pitch);
    }
    return out;
}

void stop_render_loop() {
    g_app.running.store(false, std::memory_order_release);
    if (g_app.render_thread.joinable()) {
        g_app.render_thread.join();
    }
    {
        std::scoped_lock lock(g_app.engine_mutex);
        if (g_app.engine) {
            g_app.engine->shutdown();
            g_app.engine.reset();
        }
    }
    if (g_app.native_window != nullptr) {
        ANativeWindow_release(g_app.native_window);
        g_app.native_window = nullptr;
    }
}

} // namespace

extern "C" {

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeStart(
    JNIEnv* env,
    jobject /*thiz*/,
    jobject surface,
    jstring base_path,
    jstring game_dir,
    jint width,
    jint height
) {
    stop_render_loop();

    g_app.native_window = ANativeWindow_fromSurface(env, surface);
    if (g_app.native_window == nullptr) {
        gsr::core::log_error("Android", "ANativeWindow_fromSurface returned null.");
        return JNI_FALSE;
    }

    g_app.base_path = jstring_to_std(env, base_path);

    gsr::runtime::EngineConfig config{};
    config.app_name = "GoldSrc Reborn (Android)";
    config.base_path = g_app.base_path;
    config.game_dir = jstring_to_std(env, game_dir);
    config.load_default_testchamber = false;
    config.graphics_backend = gsr::rhi::BackendType::Vulkan;
    config.enable_gpu_validation = false;
    config.surface.window_handle = g_app.native_window;
    config.surface.width = static_cast<gsr::u32>(std::max<jint>(1, width));
    config.surface.height = static_cast<gsr::u32>(std::max<jint>(1, height));

    auto new_engine = std::make_unique<gsr::runtime::Engine>();
    auto res = new_engine->initialize(config);
    if (!res) {
        gsr::core::log_error("Android", "Engine initialization failed: " + res.error().message);
        new_engine->shutdown();
        new_engine.reset();
        stop_render_loop();
        return JNI_FALSE;
    }

    {
        std::scoped_lock engine_lock(g_app.engine_mutex);
        g_app.engine = std::move(new_engine);

        // Replay persisted SAF virtual files (fast in-memory map insertion, zero WAD/BSP decode on UI thread).
        for (const auto& [vpath, vbytes] : g_app.virtual_files) {
            g_app.engine->vfs().mount_memory_file(vpath, vbytes);
        }

        {
            std::scoped_lock state_lock(g_app.state_mutex);
            g_app.hud_status = "GoldSrc Reborn v0.4.0 | Starting...";
        }
    }

    g_app.running.store(true, std::memory_order_release);
    g_app.render_thread = std::thread([]() {
        // Perform CPU-heavy WAD replay, config execution, and initial testchamber boot off the Android UI thread.
        if (g_app.engine) {
            std::vector<std::vector<gsr::u8>> persisted_wads;
            {
                std::scoped_lock engine_lock(g_app.engine_mutex);
                persisted_wads = g_app.wad_buffers;
            }
            for (const auto& wad_buf : persisted_wads) {
                (void)g_app.engine->register_wad_bytes(wad_buf);
            }
            g_app.engine->exec_startup_configs();

            if (!g_app.engine->has_loaded_world()) {
                auto tc_res = g_app.engine->load_bundled_testchamber();
                if (!tc_res) {
                    gsr::core::log_warn(
                        "Android",
                        "Could not boot bundled testchamber: " + tc_res.error().message
                    );
                }
            }

            gsr::f32 init_yaw = 0.0f;
            gsr::f32 init_pitch = 0.0f;
            const bool has_spawn = g_app.engine->consume_spawn_reset(init_yaw, init_pitch);
            g_app.cached_noclip.store(g_app.engine->is_noclip(), std::memory_order_relaxed);
            g_app.cached_fullbright.store(
                g_app.engine->cvars().get_bool("r_fullbright", false),
                std::memory_order_relaxed
            );
            {
                std::scoped_lock state_lock(g_app.state_mutex);
                g_app.pending_exec_startup_configs = false;
                if (has_spawn) {
                    g_app.camera_yaw = init_yaw;
                    g_app.camera_pitch = init_pitch;
                } else if (g_app.engine->has_loaded_world()) {
                    g_app.camera_yaw = g_app.engine->loaded_world_info().spawn_yaw_radians;
                    g_app.camera_pitch = 0.0f;
                }
                g_app.hud_status = build_hud_status(
                    *g_app.engine,
                    0,
                    0,
                    g_app.camera_yaw,
                    g_app.camera_pitch
                );
            }
        }

        const auto start_time = std::chrono::steady_clock::now();
        auto last_time = start_time;
        auto fps_window = start_time;
        auto hud_window = start_time;
        int frames_in_window = 0;
        bool first_frame = true;

        while (g_app.running.load(std::memory_order_acquire)) {
            const auto now = std::chrono::steady_clock::now();
            const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
            last_time = now;

            bool do_resize = false;
            bool do_testchamber = false;
            bool do_exec_configs = false;
            gsr::u32 rw = 0;
            gsr::u32 rh = 0;
            std::vector<gsr::u8> bsp_to_load;
            std::string bsp_label;
            std::vector<std::string> cmds_to_run;

            {
                std::scoped_lock lock(g_app.state_mutex);
                if (g_app.pending_exec_startup_configs) {
                    do_exec_configs = true;
                    g_app.pending_exec_startup_configs = false;
                }
                if (g_app.pending_bsp) {
                    bsp_to_load = std::move(g_app.pending_bsp_bytes);
                    bsp_label = std::move(g_app.pending_bsp_name);
                    g_app.pending_bsp = false;
                }
                if (g_app.pending_testchamber) {
                    do_testchamber = true;
                    g_app.pending_testchamber = false;
                }
                if (g_app.resize_pending) {
                    do_resize = true;
                    rw = g_app.pending_w;
                    rh = g_app.pending_h;
                    g_app.resize_pending = false;
                }
                if (!g_app.pending_commands.empty()) {
                    cmds_to_run.swap(g_app.pending_commands);
                }
            }

            if (do_exec_configs && g_app.engine) {
                g_app.engine->exec_startup_configs();
            }

            if (do_testchamber && g_app.engine) {
                auto tc_res = g_app.engine->load_bundled_testchamber();
                if (!tc_res) {
                    gsr::core::log_error("Android", "Failed to load testchamber: " + tc_res.error().message);
                }
            } else if (!bsp_to_load.empty() && g_app.engine) {
                const std::vector<std::filesystem::path> wad_dirs = {
                    g_app.base_path / "valve",
                    g_app.base_path / "cstrike",
                    g_app.base_path
                };
                auto load_res = g_app.engine->load_bsp_memory(bsp_to_load, wad_dirs, bsp_label);
                if (!load_res) {
                    gsr::core::log_error("Android", "Failed to load BSP: " + load_res.error().message);
                }
            }

            if (do_resize && g_app.engine) {
                g_app.engine->resize(rw, rh);
            }

            // Drain queued console commands BEFORE step_player and render_frame.
            if (g_app.engine) {
                for (auto& queued_cmd : cmds_to_run) {
                    g_app.engine->enqueue_command(std::move(queued_cmd));
                }
                (void)g_app.engine->drain_commands();

                // Reset camera orientation whenever a map loads via Maps dialog, Open .bsp, console, or cfg.
                gsr::f32 spawn_yaw = 0.0f;
                gsr::f32 spawn_pitch = 0.0f;
                if (g_app.engine->consume_spawn_reset(spawn_yaw, spawn_pitch)) {
                    std::scoped_lock lock(g_app.state_mutex);
                    g_app.camera_yaw = spawn_yaw;
                    g_app.camera_pitch = spawn_pitch;
                }
            }

            gsr::physics::MoveCommand cmd{};
            gsr::rhi::FrameInput frame{};
            {
                std::scoped_lock lock(g_app.state_mutex);
                cmd.forward = g_app.move_forward;
                cmd.right = g_app.move_strafe;
                cmd.up = g_app.jump_pressed ? 1.0f : (g_app.crouch_enabled ? -1.0f : 0.0f);
                cmd.yaw = g_app.camera_yaw;
                cmd.pitch = g_app.camera_pitch;
                cmd.jump = g_app.jump_pressed;
                cmd.crouch = g_app.crouch_enabled;

                frame.camera_yaw = g_app.camera_yaw;
                frame.camera_pitch = g_app.camera_pitch;
            }

            if (g_app.engine) {
                g_app.engine->step_player(cmd, dt);
                frame.use_free_camera = g_app.engine->has_loaded_world();
                frame.camera_position = g_app.engine->player().eye_position_yup();
                frame.fullbright_mode = g_app.engine->cvars().get_bool("r_fullbright", false);
                g_app.current_speed_ups.store(
                    static_cast<int>(std::round(g_app.engine->player().horizontal_speed_ups())),
                    std::memory_order_relaxed
                );
            }

            frame.time_seconds = std::chrono::duration<float>(now - start_time).count();

            if (!g_app.engine || !g_app.engine->render_frame(frame)) {
                gsr::core::log_error("Android", "Vulkan render_frame returned false; stopping loop.");
                g_app.running.store(false, std::memory_order_release);
                break;
            }

            ++frames_in_window;
            const float win_s = std::chrono::duration<float>(now - fps_window).count();
            if (win_s >= 0.4f) {
                g_app.current_fps.store(
                    static_cast<int>(std::round(static_cast<float>(frames_in_window) / win_s)),
                    std::memory_order_relaxed
                );
                frames_in_window = 0;
                fps_window = now;
            }

            if (g_app.engine) {
                g_app.cached_noclip.store(g_app.engine->is_noclip(), std::memory_order_relaxed);
                g_app.cached_fullbright.store(
                    g_app.engine->cvars().get_bool("r_fullbright", false),
                    std::memory_order_relaxed
                );

                const float hud_win_s = std::chrono::duration<float>(now - hud_window).count();
                if (hud_win_s >= 0.12f || first_frame || !cmds_to_run.empty() ||
                    do_testchamber || !bsp_to_load.empty() || do_exec_configs) {
                    const int fps_now = g_app.current_fps.load(std::memory_order_relaxed);
                    const int speed_now = g_app.current_speed_ups.load(std::memory_order_relaxed);
                    std::string new_hud = build_hud_status(
                        *g_app.engine,
                        fps_now,
                        speed_now,
                        frame.camera_yaw,
                        frame.camera_pitch
                    );
                    {
                        std::scoped_lock lock(g_app.state_mutex);
                        g_app.hud_status = std::move(new_hud);
                    }
                    hud_window = now;
                    first_frame = false;
                }
            }
        }
    });

    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeResize(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jint width,
    jint height
) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.pending_w = static_cast<gsr::u32>(std::max<jint>(0, width));
    g_app.pending_h = static_cast<gsr::u32>(std::max<jint>(0, height));
    g_app.resize_pending = true;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeOnTouchDrag(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jfloat dx,
    jfloat dy
) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.camera_yaw += dx * 0.005f;
    g_app.camera_pitch = std::clamp(g_app.camera_pitch - dy * 0.005f, -1.50f, 1.50f);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetMoveInput(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jfloat forward,
    jfloat strafe
) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.move_forward = std::clamp(forward, -1.0f, 1.0f);
    g_app.move_strafe = std::clamp(strafe, -1.0f, 1.0f);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetJump(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jboolean pressed
) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.jump_pressed = (pressed == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetCrouch(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jboolean enabled
) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.crouch_enabled = (enabled == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetNoclip(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jboolean enabled
) {
    enqueue_console_command(enabled == JNI_TRUE ? "noclip 1" : "noclip 0");
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetFullbright(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jboolean enabled
) {
    enqueue_console_command(enabled == JNI_TRUE ? "r_fullbright 1" : "r_fullbright 0");
}

JNIEXPORT jint JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeRegisterWadBytes(
    JNIEnv* env,
    jobject /*thiz*/,
    jbyteArray bytes
) {
    if (bytes == nullptr) {
        return 0;
    }
    const jsize len = env->GetArrayLength(bytes);
    if (len <= 12) {
        return 0;
    }

    std::vector<gsr::u8> copy(static_cast<std::size_t>(len));
    env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(copy.data()));

    auto dir_res = gsr::formats::parse_wad3_directory(copy);
    if (!dir_res) {
        return 0;
    }

    gsr::u32 count = 0;
    for (const auto& entry : dir_res.value().entries) {
        if (entry.type == gsr::formats::kWad3TypeMiptex && !entry.name.empty()) {
            ++count;
        }
    }
    if (count == 0) {
        return 0;
    }

    {
        std::scoped_lock lock(g_app.engine_mutex);
        if (g_app.engine) {
            count = g_app.engine->register_wad_bytes(copy);
        }
        if (count > 0) {
            g_app.wad_buffers.push_back(std::move(copy));
        }
    }
    return static_cast<jint>(count);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeClearRegisteredWads(JNIEnv* /*env*/, jobject /*thiz*/) {
    std::scoped_lock lock(g_app.engine_mutex);
    g_app.wad_buffers.clear();
    if (g_app.engine) {
        g_app.engine->clear_registered_wads();
    }
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeMountVirtualFile(
    JNIEnv* env,
    jobject /*thiz*/,
    jstring virtual_path,
    jbyteArray bytes
) {
    if (virtual_path == nullptr || bytes == nullptr) {
        return JNI_FALSE;
    }

    const std::string raw_path = jstring_to_std(env, virtual_path);
    auto norm_path = normalize_virtual_path_key(raw_path);
    if (!norm_path) {
        return JNI_FALSE;
    }

    const jsize len = env->GetArrayLength(bytes);
    if (len < 0) {
        return JNI_FALSE;
    }

    std::vector<gsr::u8> copy(static_cast<std::size_t>(len));
    if (len > 0) {
        env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(copy.data()));
    }

    {
        std::scoped_lock lock(g_app.engine_mutex);
        if (g_app.engine) {
            g_app.engine->vfs().mount_memory_file(*norm_path, copy);
        }
        g_app.virtual_files[*norm_path] = std::move(copy);
    }
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeClearVirtualFiles(JNIEnv* /*env*/, jobject /*thiz*/) {
    std::scoped_lock lock(g_app.engine_mutex);
    g_app.virtual_files.clear();
    if (g_app.engine) {
        g_app.engine->vfs().clear_memory_files();
    }
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeExecStartupConfigs(JNIEnv* /*env*/, jobject /*thiz*/) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.pending_exec_startup_configs = true;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeExecuteCommand(
    JNIEnv* env,
    jobject /*thiz*/,
    jstring command
) {
    enqueue_console_command(jstring_to_std(env, command));
}

JNIEXPORT jstring JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeGetConsoleLog(JNIEnv* env, jobject /*thiz*/) {
    std::string log_text;
    {
        std::scoped_lock lock(g_app.engine_mutex);
        if (g_app.engine) {
            log_text = g_app.engine->console().joined_lines(128);
        }
    }
    return std_to_jstring(env, log_text);
}

JNIEXPORT jstring JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeGetHudStatus(JNIEnv* env, jobject /*thiz*/) {
    std::string status;
    {
        std::scoped_lock lock(g_app.state_mutex);
        status = g_app.hud_status;
    }
    return std_to_jstring(env, status);
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeIsNoclip(JNIEnv* /*env*/, jobject /*thiz*/) {
    return static_cast<jboolean>(
        g_app.cached_noclip.load(std::memory_order_relaxed) ? JNI_TRUE : JNI_FALSE
    );
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeIsFullbright(JNIEnv* /*env*/, jobject /*thiz*/) {
    return static_cast<jboolean>(
        g_app.cached_fullbright.load(std::memory_order_relaxed) ? JNI_TRUE : JNI_FALSE
    );
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeLoadTestchamber(JNIEnv* /*env*/, jobject /*thiz*/) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.pending_testchamber = true;
    g_app.pending_bsp = false;
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeLoadBspBytes(
    JNIEnv* env,
    jobject /*thiz*/,
    jbyteArray bytes,
    jstring name
) {
    if (bytes == nullptr) {
        return JNI_FALSE;
    }
    const jsize len = env->GetArrayLength(bytes);
    if (len < 124) {
        return JNI_FALSE;
    }

    std::vector<gsr::u8> copy(static_cast<std::size_t>(len));
    env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(copy.data()));

    gsr::i32 version = 0;
    std::memcpy(&version, copy.data(), sizeof(gsr::i32));
    if (version != 30) {
        return JNI_FALSE;
    }

    {
        std::scoped_lock lock(g_app.state_mutex);
        g_app.pending_bsp_bytes = std::move(copy);
        g_app.pending_bsp_name = jstring_to_std(env, name);
        g_app.pending_bsp = true;
        g_app.pending_testchamber = false;
    }
    return JNI_TRUE;
}

JNIEXPORT jint JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeGetFps(JNIEnv* /*env*/, jobject /*thiz*/) {
    return g_app.current_fps.load(std::memory_order_relaxed);
}

JNIEXPORT jint JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeGetSpeedUps(JNIEnv* /*env*/, jobject /*thiz*/) {
    return g_app.current_speed_ups.load(std::memory_order_relaxed);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeStop(JNIEnv* /*env*/, jobject /*thiz*/) {
    stop_render_loop();
}

} // extern "C"
