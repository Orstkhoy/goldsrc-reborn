#include "streamline_dx12.hpp"

#include "gsr/core/log.hpp"

#if defined(_WIN32)

#include <winver.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include "sl_core_api.h"
#include "sl_core_types.h"
#include "sl_dlss_nr.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace gsr::rhi {
namespace {

std::atomic<bool> g_sl_diag_dlssnr_sig_failed{false};
std::atomic<bool> g_sl_diag_dlssnr_missing_or_invalid{false};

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
    if (text.find("nvngx_dlssnr.dll") != std::string::npos &&
        (text.find("digital signature") != std::string::npos ||
         text.find("nvLoadSignedLibraryW() failed") != std::string::npos)) {
        g_sl_diag_dlssnr_sig_failed.store(true, std::memory_order_relaxed);
    }
    if (text.find("DLSS-NR feature is not supported") != std::string::npos ||
        text.find("valid nvngx_dlssnr.dll") != std::string::npos) {
        g_sl_diag_dlssnr_missing_or_invalid.store(true, std::memory_order_relaxed);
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

struct DllFileVersion {
    u16 major = 0u;
    u16 minor = 0u;
    u16 patch = 0u;
    u16 build = 0u;
};

[[nodiscard]] std::optional<std::filesystem::path> find_file_in_any(
    const std::vector<std::filesystem::path>& dirs,
    const wchar_t* filename
) {
    for (const auto& dir : dirs) {
        std::error_code ec;
        const auto candidate = dir / filename;
        if (std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<DllFileVersion> read_dll_file_version(const std::filesystem::path& path) {
    DWORD handle = 0u;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (size == 0u) {
        return std::nullopt;
    }
    std::vector<u8> buf(size);
    if (!GetFileVersionInfoW(path.c_str(), 0u, size, buf.data())) {
        return std::nullopt;
    }
    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT len = 0u;
    if (!VerQueryValueW(buf.data(), L"\\", reinterpret_cast<void**>(&fixed), &len) ||
        fixed == nullptr || len < sizeof(VS_FIXEDFILEINFO)) {
        return std::nullopt;
    }
    DllFileVersion v{};
    v.major = static_cast<u16>(HIWORD(fixed->dwFileVersionMS));
    v.minor = static_cast<u16>(LOWORD(fixed->dwFileVersionMS));
    v.patch = static_cast<u16>(HIWORD(fixed->dwFileVersionLS));
    v.build = static_cast<u16>(LOWORD(fixed->dwFileVersionLS));
    return v;
}

[[nodiscard]] std::string format_dll_version(const DllFileVersion& v) {
    return std::to_string(v.major) + "." + std::to_string(v.minor) + "." +
           std::to_string(v.patch) + "." + std::to_string(v.build);
}

// Streamline 2.14.1+ inserted areLatencyIdsEnabled()/areLatencyIdsSupported() at the top
// of sl::chi::ICompute, shifting all subsequent vtable slots by +2 relative to Streamline 2.12/2.13.
[[nodiscard]] constexpr bool uses_sl_214_compute_vtable(const DllFileVersion& v) noexcept {
    return v.major > 2u || (v.major == 2u && v.minor >= 14u);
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

    g_sl_diag_dlssnr_sig_failed.store(false, std::memory_order_relaxed);
    g_sl_diag_dlssnr_missing_or_invalid.store(false, std::memory_order_relaxed);
    eval_fail_log_count_ = 0u;

    const std::filesystem::path exe_dir = get_executable_dir();
    const std::filesystem::path sl_subdir = exe_dir / L"streamline";
    const std::filesystem::path candidates[2] = {
        sl_subdir / L"sl.interposer.dll",
        exe_dir / L"sl.interposer.dll"
    };

    std::filesystem::path primary_plugin_dir;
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
                primary_plugin_dir = candidate.parent_path();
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
    fn_upgrade_interface_    = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slUpgradeInterface"));
    fn_is_feature_supported_ = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slIsFeatureSupported"));
    fn_get_feature_function_ = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slGetFeatureFunction"));
    fn_get_new_frame_token_  = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slGetNewFrameToken"));
    fn_set_constants_        = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slSetConstants"));
    fn_set_tag_for_frame_    = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slSetTagForFrame"));
    fn_evaluate_feature_     = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slEvaluateFeature"));
    fn_free_resources_       = reinterpret_cast<void*>(GetProcAddress(sl_module_, "slFreeResources"));

    if (!fn_init_ || !fn_shutdown_ || !fn_set_d3d_device_ || !fn_is_feature_supported_ ||
        !fn_get_feature_function_ || !fn_get_new_frame_token_ || !fn_set_constants_ ||
        !fn_set_tag_for_frame_ || !fn_evaluate_feature_) {
        core::log_warn("RHI/Streamline", "sl.interposer.dll is missing required Streamline 2.x exports.");
        status_label_ = "INCOMPATIBLE STREAMLINE DLL";
        shutdown();
        return false;
    }

    // Search primary plugin folder first, then also include the sibling folder if present
    // so users who split sl.interposer.dll and feature DLLs between exe_dir and streamline/ still work.
    std::vector<std::filesystem::path> search_dirs;
    search_dirs.push_back(primary_plugin_dir);
    {
        const std::filesystem::path alt_dir = (primary_plugin_dir == sl_subdir) ? exe_dir : sl_subdir;
        std::error_code ec;
        if (alt_dir != primary_plugin_dir && std::filesystem::exists(alt_dir, ec)) {
            search_dirs.push_back(alt_dir);
        }
    }

    std::vector<std::wstring> search_dirs_w;
    std::vector<const wchar_t*> plugin_paths;
    search_dirs_w.reserve(search_dirs.size());
    plugin_paths.reserve(search_dirs.size());
    for (const auto& d : search_dirs) {
        search_dirs_w.push_back(d.wstring());
    }
    for (const auto& w : search_dirs_w) {
        plugin_paths.push_back(w.c_str());
    }

    const auto sl_common_path = find_file_in_any(search_dirs, L"sl.common.dll");
    const auto sl_dlss_nr_path = find_file_in_any(search_dirs, L"sl.dlss_nr.dll");
    const auto nvngx_dlssnr_path = find_file_in_any(search_dirs, L"nvngx_dlssnr.dll");
    const bool has_sl_common = sl_common_path.has_value();
    const bool has_sl_dlss_nr = sl_dlss_nr_path.has_value();
    const bool has_nvngx_dlssnr = nvngx_dlssnr_path.has_value();

    if (sl_common_path && sl_dlss_nr_path) {
        const auto common_ver = read_dll_file_version(*sl_common_path);
        const auto dlss_nr_ver = read_dll_file_version(*sl_dlss_nr_path);
        if (common_ver && dlss_nr_ver &&
            uses_sl_214_compute_vtable(*common_ver) != uses_sl_214_compute_vtable(*dlss_nr_ver)) {
            core::log_warn(
                "RHI/Streamline",
                "Incompatible Streamline plugin ABI detected: sl.common.dll (" +
                format_dll_version(*common_ver) + ") vs sl.dlss_nr.dll (" +
                format_dll_version(*dlss_nr_ver) + "). "
                "Streamline 2.14+ changed the internal sl::chi::ICompute vtable layout; "
                "pair sl.dlss_nr.dll 2.13.x with sl.interposer.dll + sl.common.dll 2.12.x/2.13.x, "
                "or pair matching 2.14.x DLLs."
            );
            status_label_ = "SL DLL VERSION MISMATCH";
            shutdown();
            return false;
        }
    }

    const sl::Feature features[1] = {sl::kFeatureDLSS_NR};

    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = sl::LogLevel::eDefault;
    pref.pathsToPlugins = plugin_paths.data();
    pref.numPathsToPlugins = static_cast<uint32_t>(plugin_paths.size());
    pref.logMessageCallback = &sl_log_callback;
    pref.flags = sl::PreferenceFlags::eDisableCLStateTracking |
                 sl::PreferenceFlags::eUseManualHooking |
                 sl::PreferenceFlags::eUseFrameBasedResourceTagging |
                 sl::PreferenceFlags::eAllowOTA |
                 sl::PreferenceFlags::eLoadDownloadedPlugins;
    pref.featuresToLoad = features;
    pref.numFeaturesToLoad = 1u;
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = GSR_VERSION_STRING;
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
        auto p_get_fn = reinterpret_cast<PFun_slGetFeatureFunction*>(fn_get_feature_function_);
        void* set_opts_fn = nullptr;
        const sl::Result fn_res = p_get_fn(sl::kFeatureDLSS_NR, "slDLSSNRSetOptions", set_opts_fn);
        if (fn_res != sl::Result::eOk || set_opts_fn == nullptr) {
            core::log_warn(
                "RHI/Streamline",
                "DLSS 5 feature reported supported, but slDLSSNRSetOptions export was not found (code " +
                std::to_string(static_cast<int>(fn_res)) + ")."
            );
            dlss_nr_supported_ = false;
            status_label_ = "INCOMPATIBLE SL.DLSS_NR.DLL";
            return false;
        }
        fn_dlss_nr_set_options_ = set_opts_fn;
        dlss_nr_supported_ = true;
        status_label_ = "READY";
        core::log_info("RHI/Streamline", "DLSS 5 (kFeatureDLSS_NR) detected and ready on DirectX 12!");
        return true;
    }

    dlss_nr_supported_ = false;
    const bool sig_failed = g_sl_diag_dlssnr_sig_failed.load(std::memory_order_relaxed);
    const bool ngx_missing_or_invalid = g_sl_diag_dlssnr_missing_or_invalid.load(std::memory_order_relaxed);

    if (!has_sl_common) {
        status_label_ = "MISSING SL.COMMON.DLL";
    } else if (!has_sl_dlss_nr) {
        status_label_ = "MISSING SL.DLSS_NR.DLL";
    } else if (sig_failed) {
        status_label_ = "INVALID NVNGX_DLSSNR.DLL SIG";
        core::log_warn(
            "RHI/Streamline",
            "nvngx_dlssnr.dll failed NVIDIA Authenticode signature verification (HashMismatch). "
            "Replace nvngx_dlssnr.dll with an unmodified, validly signed NVIDIA copy."
        );
    } else if (ad.VendorId != 0x10DEu) {
        status_label_ = "REQUIRES NVIDIA RTX GPU";
    } else if (!has_nvngx_dlssnr && ngx_missing_or_invalid) {
        status_label_ = "MISSING NVNGX_DLSSNR.DLL";
    } else if (sup_res == sl::Result::eErrorMissingOrInvalidAPI || sup_res == sl::Result::eErrorFeatureMissing) {
        status_label_ = "MISSING SL.DLSS_NR.DLL";
    } else if (sup_res == sl::Result::eErrorAdapterNotSupported || sup_res == sl::Result::eErrorNoSupportedAdapterFound) {
        status_label_ = "REQUIRES RTX 50 SERIES";
    } else if (sup_res == sl::Result::eErrorDriverOutOfDate) {
        status_label_ = "UPDATE NVIDIA DRIVER";
    } else if (ngx_missing_or_invalid) {
        status_label_ = "INVALID/UNSUPPORTED NVNGX_DLSSNR";
    } else if (sup_res == sl::Result::eErrorFeatureNotSupported) {
        status_label_ = "NOT SUPPORTED ON GPU";
    } else {
        status_label_ = "UNSUPPORTED (" + std::to_string(static_cast<int>(sup_res)) + ")";
    }
    core::log_info(
        "RHI/Streamline",
        "Streamline loaded, but DLSS 5 (kFeatureDLSS_NR) is unavailable: " + status_label_
    );
    return false;
}

bool StreamlineDx12Bridge::upgrade_swapchain(void** swapchain_iface) {
    if (!sl_initialized_ || !dlss_nr_supported_ || fn_upgrade_interface_ == nullptr ||
        swapchain_iface == nullptr || *swapchain_iface == nullptr) {
        return false;
    }
    auto p_upgrade = reinterpret_cast<PFun_slUpgradeInterface*>(fn_upgrade_interface_);
    const sl::Result res = p_upgrade(swapchain_iface);
    if (res != sl::Result::eOk) {
        core::log_warn(
            "RHI/Streamline",
            "slUpgradeInterface(IDXGISwapChain) failed with code " + std::to_string(static_cast<int>(res))
        );
        return false;
    }
    return true;
}

bool StreamlineDx12Bridge::evaluate_dlss_nr(const DlssNrFrameParams& params) {
    if (!sl_initialized_ || !dlss_nr_supported_ || fn_dlss_nr_set_options_ == nullptr ||
        params.cmd_list == nullptr || params.depth_resource == nullptr ||
        params.mvec_resource == nullptr || params.input_color_resource == nullptr ||
        params.output_color_resource == nullptr) {
        return false;
    }

    auto p_get_token = reinterpret_cast<PFun_slGetNewFrameToken*>(fn_get_new_frame_token_);
    auto p_set_consts = reinterpret_cast<PFun_slSetConstants*>(fn_set_constants_);
    auto p_set_opts = reinterpret_cast<PFun_slDLSSNRSetOptions*>(fn_dlss_nr_set_options_);
    auto p_set_tags = reinterpret_cast<PFun_slSetTagForFrame*>(fn_set_tag_for_frame_);
    auto p_eval = reinterpret_cast<PFun_slEvaluateFeature*>(fn_evaluate_feature_);

    sl::FrameToken* frame_token = nullptr;
    const uint32_t frame_idx = params.frame_index;
    const sl::Result tok_res = p_get_token(frame_token, &frame_idx);
    if (tok_res != sl::Result::eOk || frame_token == nullptr) {
        if (eval_fail_log_count_ < 5u) {
            ++eval_fail_log_count_;
            core::log_warn("RHI/Streamline", "slGetNewFrameToken failed: " + std::to_string(static_cast<int>(tok_res)));
        }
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
    consts.motionVectorsInvalidValue = 0.0f;
    consts.depthInverted = sl::Boolean::eFalse;
    consts.cameraMotionIncluded = sl::Boolean::eTrue;
    consts.motionVectors3D = sl::Boolean::eFalse;
    consts.reset = params.reset_history ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    consts.orthographicProjection = sl::Boolean::eFalse;
    consts.motionVectorsDilated = sl::Boolean::eFalse;
    consts.motionVectorsJittered = sl::Boolean::eFalse;

    const sl::Result const_res = p_set_consts(consts, *frame_token, viewport);
    if (const_res != sl::Result::eOk) {
        if (eval_fail_log_count_ < 5u) {
            ++eval_fail_log_count_;
            core::log_warn("RHI/Streamline", "slSetConstants failed: " + std::to_string(static_cast<int>(const_res)));
        }
        return false;
    }

    sl::DLSSNROptions nr_opts{};
    nr_opts.mode = sl::DLSSNRMode::eOn;
    nr_opts.intensity = std::clamp(params.intensity, 0.0f, 8.0f);
    nr_opts.localToneStrength = std::clamp(params.local_tone_strength, 0.0f, 8.0f);
    nr_opts.localStructureStrength = std::clamp(params.local_structure_strength, 0.0f, 8.0f);
    nr_opts.globalToneStrength = std::clamp(params.global_tone_strength, 0.0f, 8.0f);
    nr_opts.style = static_cast<sl::DLSSNRStyle>(std::min<u32>(params.style, 2u));
    nr_opts.preset = static_cast<sl::DLSSNRPreset>(std::min<u32>(params.preset, 2u));
    nr_opts.useAutoMask = params.use_auto_mask;
    nr_opts.skinStructureStrength = std::clamp(params.skin_structure_strength, 0.0f, 8.0f);
    nr_opts.performanceMode = sl::DLSSNRPerformanceMode::eMaxQuality;

    const sl::Result opt_res = p_set_opts(viewport, nr_opts);
    if (opt_res != sl::Result::eOk) {
        if (eval_fail_log_count_ < 5u) {
            ++eval_fail_log_count_;
            core::log_warn("RHI/Streamline", "slDLSSNRSetOptions failed: " + std::to_string(static_cast<int>(opt_res)));
        }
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
        sl::ResourceTag(&mvec_res,      sl::kBufferTypeMotionVectors,     sl::ResourceLifecycle::eValidUntilEvaluate, &full_extent),
        sl::ResourceTag(&in_color_res,  sl::kBufferTypeUpliftInputColor,  sl::ResourceLifecycle::eValidUntilEvaluate, &full_extent),
        sl::ResourceTag(&out_color_res, sl::kBufferTypeUpliftOutputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &full_extent),
    };

    const sl::Result tag_res = p_set_tags(*frame_token, viewport, tags, 4u, params.cmd_list);
    if (tag_res != sl::Result::eOk) {
        if (eval_fail_log_count_ < 5u) {
            ++eval_fail_log_count_;
            core::log_warn("RHI/Streamline", "slSetTagForFrame failed: " + std::to_string(static_cast<int>(tag_res)));
        }
        return false;
    }

    const sl::BaseStructure* inputs[1] = {&viewport};
    const sl::Result eval_res = p_eval(sl::kFeatureDLSS_NR, *frame_token, inputs, 1u, params.cmd_list);
    if (eval_res != sl::Result::eOk) {
        if (eval_fail_log_count_ < 5u) {
            ++eval_fail_log_count_;
            core::log_warn("RHI/Streamline", "slEvaluateFeature(kFeatureDLSS_NR) failed: " + std::to_string(static_cast<int>(eval_res)));
        }
        return false;
    }
    resources_allocated_ = true;
    return true;
}

void StreamlineDx12Bridge::free_viewport_resources() {
    if (sl_initialized_ && resources_allocated_) {
        const sl::ViewportHandle viewport(0u);
        if (fn_dlss_nr_set_options_ != nullptr) {
            auto p_set_opts = reinterpret_cast<PFun_slDLSSNRSetOptions*>(fn_dlss_nr_set_options_);
            sl::DLSSNROptions off_opts{};
            off_opts.mode = sl::DLSSNRMode::eOff;
            (void)p_set_opts(viewport, off_opts);
        }
        if (fn_free_resources_ != nullptr) {
            auto p_free = reinterpret_cast<PFun_slFreeResources*>(fn_free_resources_);
            (void)p_free(sl::kFeatureDLSS_NR, viewport);
        }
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
    eval_fail_log_count_ = 0u;
    fn_init_ = nullptr;
    fn_shutdown_ = nullptr;
    fn_set_d3d_device_ = nullptr;
    fn_upgrade_interface_ = nullptr;
    fn_is_feature_supported_ = nullptr;
    fn_get_feature_function_ = nullptr;
    fn_get_new_frame_token_ = nullptr;
    fn_set_constants_ = nullptr;
    fn_set_tag_for_frame_ = nullptr;
    fn_evaluate_feature_ = nullptr;
    fn_free_resources_ = nullptr;
    fn_dlss_nr_set_options_ = nullptr;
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
