#include "gsr/core/log.hpp"
#include "gsr/formats/wad3.hpp"
#include "gsr/runtime/engine.hpp"

#include <android/native_window_jni.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

struct AndroidRuntime {
    std::mutex state_mutex;
    std::atomic<bool> running{false};
    std::thread render_thread;

    ANativeWindow* native_window = nullptr;
    std::unique_ptr<gsr::runtime::Engine> engine;
    std::filesystem::path base_path;

    bool resize_pending = false;
    gsr::u32 pending_w = 0;
    gsr::u32 pending_h = 0;

    bool pending_bsp = false;
    bool pending_testchamber = false;
    std::vector<gsr::u8> pending_bsp_bytes;
    std::string pending_bsp_name;
    std::vector<std::string> pending_commands;

    gsr::f32 camera_yaw = 0.0f;
    gsr::f32 camera_pitch = 0.0f;
    gsr::f32 move_forward = 0.0f;
    gsr::f32 move_strafe = 0.0f;
    bool jump_pressed = false;
    bool use_pressed = false;
    bool fire_pressed = false;
    bool reload_pending = false;
    int weapon_cycle_delta = 0;
    bool crouch_enabled = false;
    bool noclip_enabled = false;
    bool noclip_dirty = false;
    bool fullbright = false;
    bool fullbright_dirty = false;

    std::atomic<int> current_fps{0};
    std::atomic<int> current_speed_ups{0};
    std::atomic<bool> has_nearby_usable{false};

    // Survives surfaceDestroyed/surfaceCreated (e.g. while Android SAF Game Folder picker is open!)
    std::mutex asset_cache_mutex;
    std::vector<std::vector<gsr::u8>> cached_wads;
    std::unordered_map<std::string, std::vector<gsr::u8>> cached_assets;
};

AndroidRuntime g_app;

std::string jstring_to_std(JNIEnv* env, jstring jstr) {
    if (jstr == nullptr) return {};
    const char* chars = env->GetStringUTFChars(jstr, nullptr);
    std::string out(chars ? chars : "");
    if (chars != nullptr) env->ReleaseStringUTFChars(jstr, chars);
    return out;
}

void stop_render_loop() {
    g_app.running.store(false, std::memory_order_release);
    if (g_app.render_thread.joinable()) {
        g_app.render_thread.join();
    }
    if (g_app.engine) {
        g_app.engine->shutdown();
        g_app.engine.reset();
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
    config.load_default_testchamber = true;
    config.graphics_backend = gsr::rhi::BackendType::Vulkan;
    config.enable_gpu_validation = false;
    config.surface.window_handle = g_app.native_window;
    config.surface.width = static_cast<gsr::u32>(std::max<jint>(1, width));
    config.surface.height = static_cast<gsr::u32>(std::max<jint>(1, height));

    g_app.engine = std::make_unique<gsr::runtime::Engine>();
    auto res = g_app.engine->initialize(config);
    if (!res) {
        gsr::core::log_error("Android", "Engine initialization failed: " + res.error().message);
        stop_render_loop();
        return JNI_FALSE;
    }

    // Replay any WADs / assets registered before surfaceCreated (e.g. from Game Folder SAF picker)
    {
        std::scoped_lock lock(g_app.asset_cache_mutex);
        for (const auto& wad : g_app.cached_wads) {
            (void)g_app.engine->register_wad_bytes(wad);
        }
        for (const auto& [rel, data] : g_app.cached_assets) {
            g_app.engine->register_external_asset(rel, data);
        }
    }

    {
        std::scoped_lock lock(g_app.state_mutex);
        if (g_app.engine->has_loaded_world()) {
            g_app.camera_yaw = g_app.engine->loaded_world_info().spawn_yaw_radians;
            g_app.camera_pitch = 0.0f;
        }
    }

    g_app.running.store(true, std::memory_order_release);
    g_app.render_thread = std::thread([]() {
        const auto start_time = std::chrono::steady_clock::now();
        auto last_time = start_time;
        auto fps_window = start_time;
        int frames_in_window = 0;

        while (g_app.running.load(std::memory_order_acquire)) {
            const auto now = std::chrono::steady_clock::now();
            const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
            last_time = now;

            bool do_resize = false;
            bool do_testchamber = false;
            gsr::u32 rw = 0, rh = 0;
            std::vector<gsr::u8> bsp_to_load;
            std::string bsp_label;
            std::vector<std::string> cmds_to_run;

            {
                std::scoped_lock lock(g_app.state_mutex);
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
                    cmds_to_run = std::move(g_app.pending_commands);
                    g_app.pending_commands.clear();
                }
            }

            if (g_app.engine) {
                for (const auto& c : cmds_to_run) {
                    g_app.engine->execute_command(c);
                }
            }

            if (do_testchamber && g_app.engine) {
                auto tc_res = g_app.engine->load_bundled_testchamber();
                if (tc_res) {
                    std::scoped_lock lock(g_app.state_mutex);
                    g_app.camera_yaw = tc_res.value().spawn_yaw_radians;
                    g_app.camera_pitch = 0.0f;
                }
            } else if (!bsp_to_load.empty() && g_app.engine) {
                const std::vector<std::filesystem::path> wad_dirs = {
                    g_app.base_path / "valve",
                    g_app.base_path / "cstrike",
                    g_app.base_path
                };
                auto load_res = g_app.engine->load_bsp_memory(bsp_to_load, wad_dirs, bsp_label);
                if (load_res) {
                    std::scoped_lock lock(g_app.state_mutex);
                    g_app.camera_yaw = load_res.value().spawn_yaw_radians;
                    g_app.camera_pitch = 0.0f;
                } else {
                    gsr::core::log_error("Android", "Failed to load BSP: " + load_res.error().message);
                }
            }

            if (do_resize && g_app.engine) {
                g_app.engine->resize(rw, rh);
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
                cmd.use = g_app.use_pressed;
                cmd.fire = g_app.fire_pressed;
                cmd.reload = g_app.reload_pending;
                g_app.reload_pending = false;

                if (g_app.engine && g_app.weapon_cycle_delta != 0) {
                    g_app.engine->cycle_weapon(g_app.weapon_cycle_delta);
                    g_app.weapon_cycle_delta = 0;
                }
                if (g_app.engine && g_app.noclip_dirty) {
                    g_app.engine->set_noclip(g_app.noclip_enabled);
                    g_app.noclip_dirty = false;
                }
                if (g_app.engine && g_app.fullbright_dirty) {
                    g_app.engine->console().set_cvar("r_fullbright", g_app.fullbright ? "1" : "0");
                    g_app.fullbright_dirty = false;
                }

                frame.camera_yaw = g_app.camera_yaw;
                frame.camera_pitch = g_app.camera_pitch;
            }

            if (g_app.engine) {
                g_app.engine->step_player(cmd, dt);
                frame.use_free_camera = g_app.engine->has_loaded_world();
                frame.camera_position = g_app.engine->player().eye_position_yup();
                g_app.current_speed_ups.store(
                    static_cast<int>(std::round(g_app.engine->player().horizontal_speed_ups())),
                    std::memory_order_relaxed
                );
                g_app.has_nearby_usable.store(
                    g_app.engine->world_sim().has_nearby_usable(),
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
        }
    });

    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeResize(JNIEnv*, jobject, jint width, jint height) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.pending_w = static_cast<gsr::u32>(std::max<jint>(0, width));
    g_app.pending_h = static_cast<gsr::u32>(std::max<jint>(0, height));
    g_app.resize_pending = true;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeOnTouchDrag(JNIEnv*, jobject, jfloat dx, jfloat dy) {
    std::scoped_lock lock(g_app.state_mutex);
    const gsr::f32 sens = g_app.engine ? g_app.engine->console().get_float("sensitivity", 1.0f) : 1.0f;
    const gsr::f32 inv_y = (g_app.engine && g_app.engine->console().get_bool("m_invert_y", false)) ? -1.0f : 1.0f;
    g_app.camera_yaw += dx * 0.005f * sens;
    g_app.camera_pitch = std::clamp(g_app.camera_pitch - dy * 0.005f * sens * inv_y, -1.50f, 1.50f);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetMoveInput(JNIEnv*, jobject, jfloat forward, jfloat strafe) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.move_forward = std::clamp(forward, -1.0f, 1.0f);
    g_app.move_strafe = std::clamp(strafe, -1.0f, 1.0f);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetJump(JNIEnv*, jobject, jboolean pressed) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.jump_pressed = (pressed == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetUse(JNIEnv*, jobject, jboolean pressed) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.use_pressed = (pressed == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetFire(JNIEnv*, jobject, jboolean pressed) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.fire_pressed = (pressed == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeTriggerReload(JNIEnv*, jobject) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.reload_pending = true;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeCycleWeapon(JNIEnv*, jobject) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.weapon_cycle_delta += 1;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetCrouch(JNIEnv*, jobject, jboolean enabled) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.crouch_enabled = (enabled == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetNoclip(JNIEnv*, jobject, jboolean enabled) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.noclip_enabled = (enabled == JNI_TRUE);
    g_app.noclip_dirty = true;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeSetFullbright(JNIEnv*, jobject, jboolean enabled) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.fullbright = (enabled == JNI_TRUE);
    g_app.fullbright_dirty = true;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeExecuteCommand(JNIEnv* env, jobject, jstring command) {
    std::string cmd = jstring_to_std(env, command);
    if (cmd.empty()) return;
    std::scoped_lock lock(g_app.state_mutex);
    g_app.pending_commands.push_back(std::move(cmd));
}

JNIEXPORT jint JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeRegisterWadBytes(JNIEnv* env, jobject, jbyteArray bytes) {
    if (bytes == nullptr) return 0;
    const jsize len = env->GetArrayLength(bytes);
    if (len <= 12) return 0;
    std::vector<gsr::u8> copy(static_cast<std::size_t>(len));
    env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(copy.data()));

    gsr::u32 added = 0;
    if (auto dir_res = gsr::formats::parse_wad3_directory(copy); dir_res) {
        for (const auto& e : dir_res.value().entries) {
            if (e.type == gsr::formats::kWad3TypeMiptex && e.compression == 0) {
                ++added;
            }
        }
    }
    if (added == 0) return 0;

    {
        std::scoped_lock lock(g_app.asset_cache_mutex);
        g_app.cached_wads.push_back(copy);
        if (g_app.engine) {
            added = g_app.engine->register_wad_bytes(copy);
        }
    }
    return static_cast<jint>(added);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeRegisterExternalAsset(JNIEnv* env, jobject, jstring rel_path, jbyteArray bytes) {
    if (bytes == nullptr) return;
    const jsize len = env->GetArrayLength(bytes);
    if (len <= 0) return;
    std::vector<gsr::u8> copy(static_cast<std::size_t>(len));
    env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(copy.data()));
    std::string rel = jstring_to_std(env, rel_path);

    std::scoped_lock lock(g_app.asset_cache_mutex);
    g_app.cached_assets[rel] = copy;
    if (g_app.engine) {
        g_app.engine->register_external_asset(std::move(rel), std::move(copy));
    }
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeClearRegisteredAssets(JNIEnv*, jobject) {
    std::scoped_lock lock(g_app.asset_cache_mutex);
    g_app.cached_wads.clear();
    g_app.cached_assets.clear();
    if (g_app.engine) {
        g_app.engine->clear_registered_assets();
    }
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeLoadTestchamber(JNIEnv*, jobject) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.pending_testchamber = true;
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeLoadBspBytes(JNIEnv* env, jobject, jbyteArray bytes, jstring name) {
    if (bytes == nullptr) return JNI_FALSE;
    const jsize len = env->GetArrayLength(bytes);
    if (len < 124) return JNI_FALSE;

    std::vector<gsr::u8> copy(static_cast<std::size_t>(len));
    env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(copy.data()));

    gsr::i32 version = 0;
    std::memcpy(&version, copy.data(), sizeof(gsr::i32));
    if (version != 30) return JNI_FALSE;

    {
        std::scoped_lock lock(g_app.state_mutex);
        g_app.pending_bsp_bytes = std::move(copy);
        g_app.pending_bsp_name = jstring_to_std(env, name);
        g_app.pending_bsp = true;
    }
    return JNI_TRUE;
}

JNIEXPORT jint JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeGetFps(JNIEnv*, jobject) {
    return g_app.current_fps.load(std::memory_order_relaxed);
}

JNIEXPORT jint JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeGetSpeedUps(JNIEnv*, jobject) {
    return g_app.current_speed_ups.load(std::memory_order_relaxed);
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeHasNearbyUsable(JNIEnv*, jobject) {
    return g_app.has_nearby_usable.load(std::memory_order_relaxed) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeStop(JNIEnv*, jobject) {
    stop_render_loop();
}

} // extern "C"
