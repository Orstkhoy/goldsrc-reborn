#include "gsr/core/log.hpp"
#include "gsr/runtime/engine.hpp"

#include <android/native_window_jni.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace {

struct AndroidRuntime {
    std::mutex state_mutex;
    std::atomic<bool> running{false};
    std::thread render_thread;

    ANativeWindow* native_window = nullptr;
    std::unique_ptr<gsr::runtime::Engine> engine;

    bool resize_pending = false;
    gsr::u32 pending_w = 0;
    gsr::u32 pending_h = 0;

    gsr::f32 camera_yaw = 0.65f;
    gsr::f32 camera_pitch = 0.36f;
    gsr::f32 camera_distance = 4.4f;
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

    gsr::runtime::EngineConfig config{};
    config.app_name = "GoldSrc Reborn (Android)";
    config.base_path = jstring_to_std(env, base_path);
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
        while (g_app.running.load(std::memory_order_acquire)) {
            gsr::rhi::FrameInput frame{};
            bool do_resize = false;
            gsr::u32 rw = 0;
            gsr::u32 rh = 0;

            {
                std::scoped_lock lock(g_app.state_mutex);
                frame.camera_yaw = g_app.camera_yaw;
                frame.camera_pitch = g_app.camera_pitch;
                frame.camera_distance = g_app.camera_distance;
                if (g_app.resize_pending) {
                    do_resize = true;
                    rw = g_app.pending_w;
                    rh = g_app.pending_h;
                    g_app.resize_pending = false;
                }
            }

            if (do_resize && g_app.engine) {
                g_app.engine->resize(rw, rh);
            }

            const auto now = std::chrono::steady_clock::now();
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
    g_app.camera_yaw -= dx * 0.006f;
    g_app.camera_pitch = std::clamp(g_app.camera_pitch + dy * 0.006f, -0.35f, 1.20f);
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeStop(JNIEnv* /*env*/, jobject /*thiz*/) {
    stop_render_loop();
}

} // extern "C"
