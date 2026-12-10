#include "gsr/core/log.hpp"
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
    std::vector<gsr::u8> pending_bsp_bytes;

    gsr::Vec3 cam_pos{0.0f, 64.0f, 0.0f};
    gsr::f32 camera_yaw = 0.65f;
    gsr::f32 camera_pitch = 0.36f;
    gsr::f32 camera_distance = 4.4f;
    gsr::f32 move_forward = 0.0f;
    gsr::f32 move_strafe = 0.0f;
    bool fullbright = false;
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

    g_app.running.store(true, std::memory_order_release);
    g_app.render_thread = std::thread([]() {
        const auto start_time = std::chrono::steady_clock::now();
        auto last_time = start_time;

        while (g_app.running.load(std::memory_order_acquire)) {
            const auto now = std::chrono::steady_clock::now();
            const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
            last_time = now;

            gsr::rhi::FrameInput frame{};
            bool do_resize = false;
            gsr::u32 rw = 0;
            gsr::u32 rh = 0;
            std::vector<gsr::u8> bsp_to_load;

            {
                std::scoped_lock lock(g_app.state_mutex);
                if (g_app.pending_bsp) {
                    bsp_to_load = std::move(g_app.pending_bsp_bytes);
                    g_app.pending_bsp = false;
                }
                if (g_app.resize_pending) {
                    do_resize = true;
                    rw = g_app.pending_w;
                    rh = g_app.pending_h;
                    g_app.resize_pending = false;
                }
            }

            if (!bsp_to_load.empty() && g_app.engine) {
                const std::vector<std::filesystem::path> wad_dirs = {
                    g_app.base_path / "valve",
                    g_app.base_path / "cstrike",
                    g_app.base_path
                };
                auto load_res = g_app.engine->load_bsp_memory(bsp_to_load, wad_dirs);
                if (load_res) {
                    std::scoped_lock lock(g_app.state_mutex);
                    g_app.cam_pos = load_res.value().spawn_position;
                    g_app.camera_yaw = load_res.value().spawn_yaw_radians;
                    g_app.camera_pitch = 0.0f;
                } else {
                    gsr::core::log_error("Android", "Failed to load BSP: " + load_res.error().message);
                }
            }

            if (do_resize && g_app.engine) {
                g_app.engine->resize(rw, rh);
            }

            const bool has_world = g_app.engine && g_app.engine->has_loaded_world();
            {
                std::scoped_lock lock(g_app.state_mutex);
                if (has_world) {
                    constexpr float kSpeed = 300.0f;
                    const float cp = std::cos(g_app.camera_pitch);
                    const gsr::Vec3 fwd{
                        cp * std::sin(g_app.camera_yaw),
                        std::sin(g_app.camera_pitch),
                        -cp * std::cos(g_app.camera_yaw)
                    };
                    const gsr::Vec3 right{std::cos(g_app.camera_yaw), 0.0f, std::sin(g_app.camera_yaw)};
                    g_app.cam_pos.x += (fwd.x * g_app.move_forward + right.x * g_app.move_strafe) * kSpeed * dt;
                    g_app.cam_pos.y += (fwd.y * g_app.move_forward) * kSpeed * dt;
                    g_app.cam_pos.z += (fwd.z * g_app.move_forward + right.z * g_app.move_strafe) * kSpeed * dt;
                }

                frame.camera_yaw = g_app.camera_yaw;
                frame.camera_pitch = g_app.camera_pitch;
                frame.camera_distance = g_app.camera_distance;
                frame.use_free_camera = has_world;
                frame.camera_position = g_app.cam_pos;
                frame.fullbright_mode = g_app.fullbright;
            }

            frame.time_seconds = std::chrono::duration<float>(now - start_time).count();

            if (!g_app.engine || !g_app.engine->render_frame(frame)) {
                gsr::core::log_error("Android", "Vulkan render_frame returned false; stopping loop.");
                g_app.running.store(false, std::memory_order_release);
                break;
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
    const bool has_world = g_app.engine && g_app.engine->has_loaded_world();
    if (has_world) {
        g_app.camera_yaw += dx * 0.005f;
        g_app.camera_pitch = std::clamp(g_app.camera_pitch - dy * 0.005f, -1.50f, 1.50f);
    } else {
        g_app.camera_yaw -= dx * 0.006f;
        g_app.camera_pitch = std::clamp(g_app.camera_pitch + dy * 0.006f, -0.35f, 1.20f);
    }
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
Java_com_goldsrcreborn_app_MainActivity_nativeSetFullbright(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jboolean enabled
) {
    std::scoped_lock lock(g_app.state_mutex);
    g_app.fullbright = (enabled == JNI_TRUE);
}

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeLoadBspBytes(
    JNIEnv* env,
    jobject /*thiz*/,
    jbyteArray bytes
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

    // Validate BSP v30 version word before queuing on render thread
    gsr::i32 version = 0;
    std::memcpy(&version, copy.data(), sizeof(gsr::i32));
    if (version != 30) {
        return JNI_FALSE;
    }

    {
        std::scoped_lock lock(g_app.state_mutex);
        g_app.pending_bsp_bytes = std::move(copy);
        g_app.pending_bsp = true;
    }
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeStop(JNIEnv* /*env*/, jobject /*thiz*/) {
    stop_render_loop();
}

} // extern "C"
