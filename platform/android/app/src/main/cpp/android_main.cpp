#include "gsr/core/log.hpp"
#include "gsr/runtime/engine.hpp"

#include <android/native_window_jni.h>
#include <jni.h>

#include <memory>
#include <string>

namespace {

std::unique_ptr<gsr::runtime::Engine> g_engine;
ANativeWindow* g_native_window = nullptr;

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

} // namespace

extern "C" {

JNIEXPORT jboolean JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeInit(
    JNIEnv* env,
    jobject /*thiz*/,
    jobject surface,
    jstring base_path,
    jstring game_dir
) {
    if (g_native_window != nullptr) {
        ANativeWindow_release(g_native_window);
        g_native_window = nullptr;
    }

    g_native_window = ANativeWindow_fromSurface(env, surface);

    gsr::runtime::EngineConfig config{};
    config.app_name = "GoldSrc Reborn (Android)";
    config.base_path = jstring_to_std(env, base_path);
    config.game_dir = jstring_to_std(env, game_dir);
    config.graphics_backend = gsr::rhi::BackendType::Vulkan;
    config.enable_gpu_validation = false;
    config.native_window_handle = g_native_window;

    g_engine = std::make_unique<gsr::runtime::Engine>();
    auto res = g_engine->initialize(config);
    if (!res) {
        gsr::core::log_error("Android", "Engine initialization failed: " + res.error().message);
        g_engine.reset();
        return JNI_FALSE;
    }

    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeTickOnce(JNIEnv* /*env*/, jobject /*thiz*/) {
    if (g_engine && g_engine->is_running()) {
        g_engine->tick_once();
    }
}

JNIEXPORT void JNICALL
Java_com_goldsrcreborn_app_MainActivity_nativeShutdown(JNIEnv* /*env*/, jobject /*thiz*/) {
    if (g_engine) {
        g_engine->shutdown();
        g_engine.reset();
    }
    if (g_native_window != nullptr) {
        ANativeWindow_release(g_native_window);
        g_native_window = nullptr;
    }
}

} // extern "C"
