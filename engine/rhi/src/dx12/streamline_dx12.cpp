#include "streamline_dx12.hpp"

#include "gsr/core/log.hpp"

#if defined(_WIN32)

#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include "sl_core_api.h"
#include "sl_core_types.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace gsr::rhi {
namespace {

[[nodiscard]] sl::float4x4 to_sl_matrix(const math::Mat4& m) noexcept {
    // math::Mat4 stores columns sequentially (m[col*4 + row] = M_col(row, col)),
    // which is already M_col^T in row-major order — matching Streamline row-vector
    // multiplication (v_row * M_sl == (M_col * v_col)^T).
    sl::float4x4 out{};
    for (u32 r = 0u; r < 4u; ++r) {
        out.row[r] = sl::float4(
            m.m[r * 4u + 0u],
            m.m[r * 4u + 1u],
            m.m[r * 4u + 2u],
            m.m[r * 4u + 3u]
        );
    }
    return out;
}

[[nodiscard]] std::filesystem::path get_executable_dir() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0u || len >= MAX_PATH) {
        return std::filesystem::current_path();
    }
    return std::filesystem::path(buf).parent_path();
}

void sl_log_callback(sl::LogType type, const char* msg) {
    if (msg == nullptr) {
        return;
    }
    std::string text(msg);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
        text.pop_back();
    }
    if (text.empty()) {
        return;
    }
    switch (type) {
        case sl::LogType::eError:
            core::log_warn("RHI/Streamline", text);
            break;
        case sl::LogType::eWarn:
            core::log_warn("RHI/Streamline", text);
            break;
        default:
            core::log_info("RHI/Streamline", text);
            break;
    }
}

} // namespace

StreamlineDx12Bridge::~StreamlineDx12Bridge() {
    shutdown();
}

bool StreamlineDx12Bridge::initialize(ID3D12Device* device, IDXGIAdapter1* adapter) {
    shutdown();

    if (device == nullptr || adapter == nullptr) {
        status_label_ = "NO DX12 DEVICE";
        return false;
    }

    const std::filesystem::path exe_dir = get_executable_dir();
    const std::filesystem::path sl_subdir = exe_dir / L"streamline";
    const std::filesystem::path candidates[2] = {
        sl_subdir / L"sl.interposer.dll",
        exe_dir / L"sl.interposer.dll"
    };

    std::filesystem::path plugin_dir;
    for (const auto& candidate : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) {
            sl_module_ = LoadLibraryExW(
                candidate.c_str(),
                nullptr,
                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS
            );
            if (sl_module_ == nullptr) {
                sl_module_ = LoadLibraryW(candidate.c_str());
            }
            if (sl_module_ != nullptr) {
                plugin_dir = candidate.parent_path();
                break;
            }
        }
    }

    if (sl_module_ == nullptr) {
        status_label_ = "ADD STREAMLINE DLLS";
        return false;
    }

    fn_init_                 = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slInit"));
    fn_shutdown_             = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slShutdown"));
    fn_set_d3d_device_       = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slSetD3DDevice"));
    fn_is_feature_supported_ = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slIsFeatureSupported"));
    fn_get_new_frame_token_  = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slGetNewFrameToken"));
    fn_set_constants_        = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slSetConstants"));
    fn_set_tag_for_frame_    = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slSetTagForFrame"));
    fn_evaluate_feature_     = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slEvaluateFeature"));
    fn_free_resources_       = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slFreeResources"));

    if (!fn_init_ || !fn_shutdown_ || !fn_set_d3d_device_ || !fn_is_feature_supported_ ||
        !fn_get_new_frame_token_ || !fn_set_constants_ || !fn_set_tag_for_frame_ || !fn_evaluate_feature_) {
        core::log_warn("RHI/Streamline", "sl.interposer.dll is missing required Streamline 2.x exports.");
        status_label_ = "INCOMPATIBLE STREAMLINE DLL";
        shutdown();
        return false;
    }

    const std::wstring plugin_dir_w = plugin_dir.wstring();
    const wchar_t* plugin_paths[1] = {plugin_dir_w.c_str()};
    const sl::Feature features[1] = {sl::kFeatureDLSS_NR};

    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = sl::LogLevel::eDefault;
    pref.pathsToPlugins = plugin_paths;
    pref.numPathsToPlugins = 1u;
    pref.logMessageCallback = &sl_log_callback;
    pref.flags = sl::PreferenceFlags::eDisableCLStateTracking |
                 sl::PreferenceFlags::eUseManualHooking |
                 sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    pref.featuresToLoad = features;
    pref.numFeaturesToLoad = 1u;
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = "0.9.2";
    pref.projectId = "9f4b8e30-7c2a-4d1f-9a6e-5c8b2e7d1a04";
    pref.renderAPI = sl::RenderAPI::eD3D12;

    auto p_init = reinterpret_cast<PFun_slInit*>(fn_init_);
    const sl::Result init_res = p_init(pref, sl::kSDKVersion);
    if (init_res != sl::Result::eOk) {
        core::log_warn(
            "RHI/Streamline",
            "slInit failed with code " + std::to_string(static_cast<int>(init_res))
        );
        status_label_ = "STREAMLINE INIT FAILED";
        shutdown();
        return false;
    }
    sl_initialized_ = true;

    auto p_set_dev = reinterpret_cast<PFun_slSetD3DDevice*>(fn_set_d3d_device_);
    const sl::Result dev_res = p_set_dev(static_cast<void*>(device));
    if (dev_res != sl::Result::eOk) {
        core::log_warn(
            "RHI/Streamline",
            "slSetD3DDevice failed with code " + std::to_string(static_cast<int>(dev_res))
        );
        status_label_ = "DX12 BIND FAILED";
        return false;
    }

    DXGI_ADAPTER_DESC1 ad{};
    if (FAILED(adapter->GetDesc1(&ad))) {
        status_label_ = "ADAPTER QUERY FAILED";
        return false;
    }

    sl::AdapterInfo sl_adapter{};
    sl_adapter.deviceLUID = reinterpret_cast<uint8_t*>(&ad.AdapterLuid);
    sl_adapter.deviceLUIDSizeInBytes = sizeof(ad.AdapterLuid);

    auto p_supported = reinterpret_cast<PFun_slIsFeatureSupported*>(fn_is_feature_supported_);
    const sl::Result sup_res = p_supported(sl::kFeatureDLSS_NR, sl_adapter);
    if (sup_res == sl::Result::eOk) {
        dlss_nr_supported_ = true;
        status_label_ = "READY";
        core::log_info("RHI/Streamline", "DLSS 5 (kFeatureDLSS_NR) detected and ready on DirectX 12!");
        return true;
    }

    dlss_nr_supported_ = false;
    if (sup_res == sl::Result::eErrorMissingOrInvalidAPI || sup_res == sl::Result::eErrorFeatureMissing) {
        status_label_ = "MISSING SL.DLSS_NR.DLL";
    } else if (sup_res == sl::Result::eErrorAdapterNotSupported || sup_res == sl::Result::eErrorNoSupportedAdapterFound) {
        status_label_ = "REQUIRES RTX 50 SERIES";
    } else if (sup_res == sl::Result::eErrorDriverOutOfDate) {
        status_label_ = "UPDATE NVIDIA DRIVER";
    } else if (sup_res == sl::Result::eErrorFeatureNotSupported) {
        status_label_ = "NOT SUPPORTED ON GPU";
    } else {
        status_label_ = "UNSUPPORTED (" + std::to_string(static_cast<int>(sup_res)) + ")";
    }
    core::log_info(
        "RHI/Streamline",
        "Streamline loaded, but DLSS 5 (kFeatureDLSS_NR) is not supported: " + status_label_
    );
    return false;
}

bool StreamlineDx12Bridge::evaluate_dlss_nr(const DlssNrFrameParams& params) {
    if (!sl_initialized_ || !dlss_nr_supported_ || params.cmd_list == nullptr ||
        params.depth_resource == nullptr || params.mvec_resource == nullptr ||
        params.input_color_resource == nullptr || params.output_color_resource == nullptr) {
        return false;
    }

    auto p_get_token = reinterpret_cast<PFun_slGetNewFrameToken*>(fn_get_new_frame_token_);
    auto p_set_consts = reinterpret_cast<PFun_slSetConstants*>(fn_set_constants_);
    auto p_set_tags = reinterpret_cast<PFun_slSetTagForFrame*>(fn_set_tag_for_frame_);
    auto p_eval = reinterpret_cast<PFun_slEvaluateFeature*>(fn_evaluate_feature_);

    sl::FrameToken* frame_token = nullptr;
    const uint32_t frame_idx = params.frame_index;
    if (p_get_token(frame_token, &frame_idx) != sl::Result::eOk || frame_token == nullptr) {
        return false;
    }

    const sl::ViewportHandle viewport(0u);
    const sl::Extent full_extent{0u, 0u, params.width, params.height};

    sl::Constants consts{};
    consts.cameraViewToClip = to_sl_matrix(params.proj);
    consts.clipToCameraView = to_sl_matrix(params.inv_proj);
    consts.clipToPrevClip = to_sl_matrix(params.clip_to_prev_clip);
    consts.prevClipToClip = to_sl_matrix(params.prev_clip_to_clip);
    consts.jitterOffset = sl::float2(0.0f, 0.0f);
    consts.mvecScale = sl::float2(1.0f, 1.0f);
    consts.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
    consts.cameraPos = sl::float3(params.camera_pos.x, params.camera_pos.y, params.camera_pos.z);
    consts.cameraUp = sl::float3(params.camera_up.x, params.camera_up.y, params.camera_up.z);
    consts.cameraRight = sl::float3(params.camera_right.x, params.camera_right.y, params.camera_right.z);
    consts.cameraFwd = sl::float3(params.camera_fwd.x, params.camera_fwd.y, params.camera_fwd.z);
    consts.cameraNear = params.camera_near;
    consts.cameraFar = params.camera_far;
    consts.cameraFOV = params.camera_fov_y;
    consts.cameraAspectRatio = params.camera_aspect;
    consts.depthInverted = sl::Boolean::eFalse;
    consts.cameraMotionIncluded = sl::Boolean::eTrue;
    consts.motionVectors3D = sl::Boolean::eFalse;
    consts.reset = params.reset_history ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    consts.orthographicProjection = sl::Boolean::eFalse;
    consts.motionVectorsDilated = sl::Boolean::eFalse;
    consts.motionVectorsJittered = sl::Boolean::eFalse;

    if (p_set_consts(consts, *frame_token, viewport) != sl::Result::eOk) {
        return false;
    }

    sl::Resource depth_res(
        sl::ResourceType::eTex2d, params.depth_resource, static_cast<uint32_t>(params.depth_state)
    );
    sl::Resource mvec_res(
        sl::ResourceType::eTex2d, params.mvec_resource, static_cast<uint32_t>(params.mvec_state)
    );
    sl::Resource in_color_res(
        sl::ResourceType::eTex2d, params.input_color_resource, static_cast<uint32_t>(params.input_color_state)
    );
    sl::Resource out_color_res(
        sl::ResourceType::eTex2d, params.output_color_resource, static_cast<uint32_t>(params.output_color_state)
    );

    const sl::ResourceTag tags[4] = {
        sl::ResourceTag(&depth_res,     sl::kBufferTypeDepth,             sl::ResourceLifecycle::eValidUntilEvaluate, &full_extent),
        sl::ResourceTag(&mvec_res,      sl::kBufferTypeMotionVectors,              sl::ResourceLifecycle::eValidUntilEvaluate, &full_extent),
        sl::ResourceTag(&in_color_res,  sl::kBufferTypeUpliftInputColor,  sl::ResourceLifecycle::eValidUntilEvaluate, &full_extent),
        sl::ResourceTag(&out_color_res, sl::kBufferTypeUpliftOutputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &full_extent),
    };

    if (p_set_tags(*frame_token, viewport, tags, 4u, params.cmd_list) != sl::Result::eOk) {
        return false;
    }

    const sl::BaseStructure* inputs[1] = {&viewport};
    const sl::Result eval_res = p_eval(sl::kFeatureDLSS_NR, *frame_token, inputs, 1u, params.cmd_list);
    if (eval_res != sl::Result::eOk) {
        return false;
    }
    resources_allocated_ = true;
    return true;
}

void StreamlineDx12Bridge::free_viewport_resources() {
    if (sl_initialized_ && resources_allocated_ && fn_free_resources_ != nullptr) {
        auto p_free = reinterpret_cast<PFun_slFreeResources*>(fn_free_resources_);
        (void)p_free(sl::kFeatureDLSS_NR, sl::ViewportHandle(0u));
        resources_allocated_ = false;
    }
}

void StreamlineDx12Bridge::shutdown() {
    free_viewport_resources();
    if (sl_initialized_ && fn_shutdown_ != nullptr) {
        auto p_shutdown = reinterpret_cast<PFun_slShutdown*>(fn_shutdown_);
        (void)p_shutdown();
    }
    sl_initialized_ = false;
    dlss_nr_supported_ = false;
    resources_allocated_ = false;
    fn_init_ = nullptr;
    fn_shutdown_ = nullptr;
    fn_set_d3d_device_ = nullptr;
    fn_is_feature_supported_ = nullptr;
    fn_get_new_frame_token_ = nullptr;
    fn_set_constants_ = nullptr;
    fn_set_tag_for_frame_ = nullptr;
    fn_evaluate_feature_ = nullptr;
    fn_free_resources_ = nullptr;
    if (sl_module_ != nullptr) {
        FreeLibrary(sl_module_);
        sl_module_ = nullptr;
    }
}

} // namespace gsr::rhi

#else

namespace gsr::rhi {

StreamlineDx12Bridge::~StreamlineDx12Bridge() {
    shutdown();
}

void StreamlineDx12Bridge::shutdown() {
    sl_initialized_ = false;
    dlss_nr_supported_ = false;
    status_label_ = "WINDOWS DX12 ONLY";
}

} // namespace gsr::rhi

#endif
