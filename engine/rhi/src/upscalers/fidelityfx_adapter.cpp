#include "fidelityfx_adapter.hpp"

#include "gsr/core/log.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dxgi1_4.h>
#endif

namespace gsr::rhi::upscalers {

#if defined(_WIN32)
namespace {

// Clean-room binary-compatible AMD FidelityFX SDK 2.4 C-ABI declarations.
// Strictly private to this translation unit; zero vendor headers required.
namespace ffx_abi {

using Context = void*;
using ReturnCode = uint32_t;
using StructType = uint64_t;

constexpr ReturnCode kReturnOk = 0u;
constexpr StructType kDescTypeBackendDx12 = 0x00000002ULL, kDescTypeBackendVk = 0x00000003ULL;
constexpr StructType kQueryDescTypeGetVersions = 0x00000004ULL, kDescTypeOverrideVersion = 0x00000005ULL;
constexpr StructType kDescTypeCreateUpscale = 0x00010000ULL, kDescTypeDispatchUpscale = 0x00010001ULL;
constexpr StructType kDescTypeCreateFrameGen = 0x00020001ULL, kDescTypeConfigureFrameGen = 0x00020002ULL;
constexpr StructType kDescTypeDispatchFrameGenPrepare = 0x00020005ULL;
constexpr StructType kDescTypeCreateDenoiser = 0x00050000ULL, kDescTypeDispatchDenoiser = 0x00050001ULL;

constexpr uint32_t kResTex2D = 1u, kStateUav = 1u << 0u, kStateComputeRead = 1u << 1u;
constexpr uint32_t kFmtRgba16F = 4u, kFmtR32F = 5u, kFmtRgba8Unorm = 8u, kFmtRg16F = 12u, kFmtR16F = 15u, kFmtR8Unorm = 16u;
constexpr uint32_t kUpscaleFlagHdr = 1u << 0u, kUpscaleFlagAutoExposure = 1u << 4u;
constexpr uint32_t kDenoiserAllSignals = 0x0Fu; // Direct/Indirect Diffuse + Specular

struct ApiHeader { StructType type = 0ULL; ApiHeader* pNext = nullptr; };
struct Dimensions2D { uint32_t width = 0u, height = 0u; };
struct FloatCoords2D { float x = 0.0f, y = 0.0f; };
struct ApiResourceDesc { uint32_t type = kResTex2D, format = 0u, width = 0u, height = 0u, depth = 1u, mipCount = 1u, flags = 0u, usage = 0u; };
struct ApiResource { void* resource = nullptr; ApiResourceDesc description{}; uint32_t state = kStateComputeRead; };
struct AllocationCallbacks { void *pUserData = nullptr, *alloc = nullptr, *dealloc = nullptr; };

struct CreateBackendDx12Desc { ApiHeader header{kDescTypeBackendDx12, nullptr}; void* device = nullptr; };
struct CreateBackendVkDesc { ApiHeader header{kDescTypeBackendVk, nullptr}; void *vkDevice = nullptr, *vkPhysicalDevice = nullptr, *vkDeviceProcAddr = nullptr; };
struct CreateContextDescOverrideVersion { ApiHeader header{kDescTypeOverrideVersion, nullptr}; uint64_t versionId = 0ULL; };

struct QueryDescGetVersions {
    ApiHeader header{kQueryDescTypeGetVersions, nullptr};
    uint64_t createDescType = 0ULL;
    void* device = nullptr;
    uint64_t *outputCount = nullptr, *versionIds = nullptr;
    const char** versionNames = nullptr;
};

using PfnApiMessage = void (*)(uint32_t type, const wchar_t* message);

struct CreateContextDescUpscale {
    ApiHeader header{kDescTypeCreateUpscale, nullptr};
    uint32_t flags = 0u;
    Dimensions2D maxRenderSize{}, maxUpscaleSize{};
    PfnApiMessage fpMessage = nullptr;
};

struct DispatchDescUpscale {
    ApiHeader header{kDescTypeDispatchUpscale, nullptr};
    void* commandList = nullptr;
    ApiResource color{}, depth{}, motionVectors{}, exposure{}, reactive{}, transparencyAndComposition{}, output{};
    FloatCoords2D jitterOffset{}, motionVectorScale{1.0f, 1.0f};
    Dimensions2D renderSize{}, upscaleSize{};
    bool enableSharpening = false;
    float sharpness = 0.0f, frameTimeDelta = 16.666f, preExposure = 1.0f;
    bool reset = false;
    float cameraNear = 4.0f, cameraFar = 16384.0f, cameraFovAngleVertical = 1.2f, viewSpaceToMetersFactor = 0.0254f;
    uint32_t flags = 0u;
};

struct CreateContextDescFrameGen {
    ApiHeader header{kDescTypeCreateFrameGen, nullptr};
    uint32_t flags = 0u;
    Dimensions2D displaySize{}, maxRenderSize{};
    uint32_t backBufferFormat = kFmtRgba8Unorm;
};

struct ConfigureDescFrameGen {
    ApiHeader header{kDescTypeConfigureFrameGen, nullptr};
    void *swapChain = nullptr, *presentCallback = nullptr, *presentCallbackUserContext = nullptr;
    void *frameGenerationCallback = nullptr, *frameGenerationCallbackUserContext = nullptr;
    bool frameGenerationEnabled = false, allowAsyncWorkloads = false;
    ApiResource hudLessColor{};
    uint32_t flags = 0u;
    bool onlyPresentGenerated = false;
    Dimensions2D generationRectOffset{}, generationRectSize{};
    uint64_t frameID = 0ULL;
};

struct DispatchDescFrameGenPrepare {
    ApiHeader header{kDescTypeDispatchFrameGenPrepare, nullptr};
    uint64_t frameID = 0ULL;
    uint32_t flags = 0u;
    void* commandList = nullptr;
    Dimensions2D renderSize{};
    FloatCoords2D jitterOffset{}, motionVectorScale{1.0f, 1.0f};
    float frameTimeDelta = 16.666f;
    bool unusedReset = false;
    float cameraNear = 4.0f, cameraFar = 16384.0f, cameraFovAngleVertical = 1.2f, viewSpaceToMetersFactor = 0.0254f;
    ApiResource depth{}, motionVectors{};
};

struct CreateContextDescDenoiser {
    ApiHeader header{kDescTypeCreateDenoiser, nullptr};
    uint32_t version = 0x00010201u; // FSR Ray Regeneration 1.2.1
    uint32_t flags = 0u, signalFlags = kDenoiserAllSignals;
    Dimensions2D maxRenderSize{}, maxOutputSize{};
    PfnApiMessage fpMessage = nullptr;
};

struct DispatchDescDenoiser {
    ApiHeader header{kDescTypeDispatchDenoiser, nullptr};
    void* commandList = nullptr;
    ApiResource colorInput{}, depth{}, motionVectors{}, normalsAndRoughness{};
    ApiResource diffuseAlbedo{}, specularAlbedo{}, specularHitDistance{}, reactiveMask{}, output{};
    FloatCoords2D jitterOffset{}, motionVectorScale{1.0f, 1.0f};
    Dimensions2D renderSize{}, outputSize{};
    float deltaTimeMs = 16.666f, preExposure = 1.0f, cameraNear = 4.0f, cameraFar = 16384.0f, cameraFovY = 1.2f;
    float cameraPos[3]{}, cameraFwd[3]{0.0f, 0.0f, -1.0f}, cameraRight[3]{1.0f, 0.0f, 0.0f}, cameraUp[3]{0.0f, 1.0f, 0.0f};
    bool reset = false;
    uint32_t flags = 0u;
};

using PfnFfxCreateContext  = ReturnCode (*)(Context*, ApiHeader*, const AllocationCallbacks*);
using PfnFfxDestroyContext = ReturnCode (*)(Context*, const AllocationCallbacks*);
using PfnFfxConfigure      = ReturnCode (*)(Context*, const ApiHeader*);
using PfnFfxQuery          = ReturnCode (*)(Context*, ApiHeader*);
using PfnFfxDispatch       = ReturnCode (*)(Context*, const ApiHeader*);

} // namespace ffx_abi

constexpr u32 kPciVendorAmd = 0x1002u;
constexpr u32 kWindows11MinBuild = 22000u;

[[nodiscard]] std::filesystem::path get_executable_dir() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return (len > 0u && len < MAX_PATH) ? std::filesystem::path(buf).parent_path() : std::filesystem::current_path();
}

[[nodiscard]] std::vector<std::filesystem::path> collect_fidelityfx_search_dirs() {
    std::vector<std::filesystem::path> dirs;
    auto push_unique = [&](const std::filesystem::path& p) {
        if (p.empty()) return;
        std::error_code ec;
        if (!std::filesystem::exists(p, ec)) return;
        for (const auto& existing : dirs) {
            if (existing == p) return;
        }
        dirs.push_back(p);
    };
    auto env_path = [](const wchar_t* name) -> std::filesystem::path {
        wchar_t buf[32768]{};
        const DWORD len = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
        return (len > 0u && len < std::size(buf)) ? std::filesystem::path(std::wstring(buf, len)) : std::filesystem::path{};
    };

    // 1. Explicit env overrides (GoldSrc Reborn + Victory interoperability)
    push_unique(env_path(L"GSR_FSR_PATH"));
    push_unique(env_path(L"VICTORY_FSR_PATH"));

    // 2. Executable-local folders
    const auto exe_dir = get_executable_dir();
    push_unique(exe_dir / L"amd-fidelityfx");
    push_unique(exe_dir / L"fidelityfx");
    push_unique(exe_dir / L"fsr");
    push_unique(exe_dir);

    // 3. Managed per-user runtime cache (%LOCALAPPDATA%\GoldSrcReborn\... and optional %LOCALAPPDATA%\victory\...)
    if (const auto custom_home = env_path(L"GSR_RUNTIME_HOME"); !custom_home.empty()) {
        push_unique(custom_home / L"amd-fidelityfx");
    }
    if (const auto local_app = env_path(L"LOCALAPPDATA"); !local_app.empty()) {
        push_unique(local_app / L"GoldSrcReborn" / L"amd-fidelityfx");
        push_unique(local_app / L"victory" / L"amd-fidelityfx");
    }
    return dirs;
}

[[nodiscard]] std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

[[nodiscard]] std::string wide_to_lower_ascii(const wchar_t* wstr) {
    std::string out;
    if (!wstr) return out;
    for (; *wstr != L'\0'; ++wstr) {
        if (*wstr >= 0 && *wstr < 128) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*wstr))));
    }
    return out;
}

// Queries true Windows build number via ntdll!RtlGetVersion (immune to manifest shims).
[[nodiscard]] u32 query_windows_build_number(bool& out_is_win11) noexcept {
    out_is_win11 = false;
    using PfnRtlGetVersion = LONG(WINAPI*)(OSVERSIONINFOW*);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return 0u;
    auto p_rtl = reinterpret_cast<PfnRtlGetVersion>(GetProcAddress(ntdll, "RtlGetVersion"));
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    if (!p_rtl || p_rtl(&info) != 0) return 0u;
    out_is_win11 = (info.dwMajorVersion > 10u) ||
                   (info.dwMajorVersion == 10u && info.dwBuildNumber >= kWindows11MinBuild);
    return static_cast<u32>(info.dwBuildNumber);
}

// Detects AMD RDNA 4 / Radeon RX 9000+ GPUs (PCI 0x1002 + Navi 4x IDs or naming).
[[nodiscard]] bool detect_amd_rdna4(u32 vendor_id, u32 device_id, std::string_view name_lower) noexcept {
    if (vendor_id != kPciVendorAmd) return false;
    if (device_id >= 0x7550u && device_id <= 0x759Fu) return true;
    return name_lower.find("rx 90") != std::string_view::npos ||
           name_lower.find("rdna 4") != std::string_view::npos ||
           name_lower.find("rdna4") != std::string_view::npos ||
           name_lower.find("gfx12") != std::string_view::npos;
}

struct ProbedVersion { u64 id = 0u; u32 major = 0u, minor = 0u, patch = 0u; std::string name; };

void parse_semver(std::string_view s, u32& maj, u32& min, u32& pat) noexcept {
    maj = min = pat = 0u;
    std::size_t p = 0u;
    while (p < s.size() && !std::isdigit(static_cast<unsigned char>(s[p]))) ++p;
    auto num = [&](u32& dst) -> bool {
        if (p >= s.size() || !std::isdigit(static_cast<unsigned char>(s[p]))) return false;
        u32 v = 0u;
        while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p]))) v = v * 10u + static_cast<u32>(s[p++] - '0');
        dst = v;
        return true;
    };
    if (!num(maj)) return;
    if (p < s.size() && s[p] == '.') { ++p; (void)num(min); }
    if (p < s.size() && s[p] == '.') { ++p; (void)num(pat); }
}

[[nodiscard]] bool ver_gt(const ProbedVersion& a, const ProbedVersion& b) noexcept {
    return (a.major != b.major) ? (a.major > b.major) : (a.minor != b.minor) ? (a.minor > b.minor) : (a.patch > b.patch);
}

[[nodiscard]] std::vector<ProbedVersion> query_effect_versions(
    ffx_abi::PfnFfxQuery p_query, uint64_t desc_type, void* device_ptr
) {
    std::vector<ProbedVersion> out;
    if (!p_query || !device_ptr) return out;
    uint64_t count = 0ULL;
    ffx_abi::QueryDescGetVersions q{};
    q.createDescType = desc_type; q.device = device_ptr; q.outputCount = &count;
    if (p_query(nullptr, &q.header) != ffx_abi::kReturnOk || count == 0ULL || count > 64ULL) return out;
    std::vector<uint64_t> ids(static_cast<std::size_t>(count), 0ULL);
    std::vector<const char*> names(static_cast<std::size_t>(count), nullptr);
    q.versionIds = ids.data(); q.versionNames = names.data();
    if (p_query(nullptr, &q.header) != ffx_abi::kReturnOk) return out;
    out.reserve(static_cast<std::size_t>(count));
    for (std::size_t i = 0u; i < static_cast<std::size_t>(count); ++i) {
        ProbedVersion pv{};
        pv.id = ids[i];
        pv.name = names[i] ? std::string(names[i]) : std::to_string(pv.id);
        parse_semver(pv.name, pv.major, pv.minor, pv.patch);
        out.push_back(std::move(pv));
    }
    return out;
}

[[nodiscard]] const ProbedVersion* pick_best(const std::vector<ProbedVersion>& list, u32 filter_major = 0u) noexcept {
    const ProbedVersion* best = nullptr;
    for (const auto& pv : list) {
        if (filter_major != 0u && pv.major != filter_major) continue;
        if (!best || ver_gt(pv, *best)) best = &pv;
    }
    return best;
}

[[nodiscard]] ffx_abi::ApiResource make_tex(void* h, u32 w, u32 hh, uint32_t fmt, uint32_t st) noexcept {
    ffx_abi::ApiResource r{};
    r.resource = h;
    r.description = {ffx_abi::kResTex2D, fmt, w, hh, 1u, 1u, 0u, 0u};
    r.state = st;
    return r;
}

void ffx_message_callback(uint32_t type, const wchar_t* msg) {
    if (!msg) return;
    std::string ascii;
    for (; *msg != L'\0'; ++msg) if (*msg >= 32 && *msg < 127) ascii.push_back(static_cast<char>(*msg));
    if (ascii.empty()) return;
    if (type == 0u) core::log_warn("RHI/FidelityFX", ascii);
    else core::log_info("RHI/FidelityFX", ascii);
}

[[nodiscard]] bool create_ffx_ctx(
    void* fn_create, void* fn_destroy, BackendType backend, void* native_dev,
    const FidelityFxVulkanBindings& vk, u64 version_id, void*& ctx, ffx_abi::ApiHeader& head
) {
    if (ctx) {
        (void)reinterpret_cast<ffx_abi::PfnFfxDestroyContext>(fn_destroy)(&ctx, nullptr);
        ctx = nullptr;
    }
    ffx_abi::CreateBackendDx12Desc dx{};
    ffx_abi::CreateBackendVkDesc vkd{};
    ffx_abi::CreateContextDescOverrideVersion ov{};
    ffx_abi::ApiHeader* tail = &head;
    if (backend == BackendType::DirectX12) {
        dx.device = native_dev; tail->pNext = &dx.header; tail = &dx.header;
    } else {
        vkd.vkDevice = vk.device; vkd.vkPhysicalDevice = vk.physical_device; vkd.vkDeviceProcAddr = vk.get_device_proc_addr;
        tail->pNext = &vkd.header; tail = &vkd.header;
    }
    if (version_id != 0u) { ov.versionId = version_id; tail->pNext = &ov.header; }
    if (reinterpret_cast<ffx_abi::PfnFfxCreateContext>(fn_create)(&ctx, &head, nullptr) != ffx_abi::kReturnOk || !ctx) {
        ctx = nullptr;
        return false;
    }
    return true;
}

} // namespace

FidelityFxAdapter::~FidelityFxAdapter() { shutdown(); }

void FidelityFxAdapter::reset_function_pointers() noexcept {
    fn_create_context_ = fn_destroy_context_ = fn_configure_ = fn_query_ = fn_dispatch_ = nullptr;
}

bool FidelityFxAdapter::initialize(BackendType backend, void* native_device, void* native_adapter) {
    shutdown();
    if ((backend != BackendType::DirectX12 && backend != BackendType::Vulkan) || !native_device) {
        caps_.status_label = native_device ? "DX12/VULKAN ONLY" : "NO GRAPHICS DEVICE";
        return false;
    }

    windows_build_number_ = query_windows_build_number(is_windows_11_);
    std::string adapter_name_lower;
    if (backend == BackendType::DirectX12) {
        native_device_ = native_device;
        if (native_adapter) {
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(static_cast<IDXGIAdapter1*>(native_adapter)->GetDesc1(&desc))) {
                adapter_vendor_id_ = desc.VendorId;
                adapter_device_id_ = desc.DeviceId;
                adapter_name_lower = wide_to_lower_ascii(desc.Description);
            }
        }
    } else {
        vk_bindings_ = *static_cast<const FidelityFxVulkanBindings*>(native_device);
        native_device_ = vk_bindings_.device;
        adapter_vendor_id_ = vk_bindings_.pci_vendor_id;
        adapter_device_id_ = vk_bindings_.pci_device_id;
        adapter_name_lower = to_lower_ascii(vk_bindings_.adapter_name);
    }
    is_amd_rdna4_ = detect_amd_rdna4(adapter_vendor_id_, adapter_device_id_, adapter_name_lower);

    const auto dirs = collect_fidelityfx_search_dirs();
    const std::array<const wchar_t*, 2> dlls = (backend == BackendType::DirectX12)
        ? std::array<const wchar_t*, 2>{L"amd_fidelityfx_loader_dx12.dll", L"amd_fidelityfx_dx12.dll"}
        : std::array<const wchar_t*, 2>{L"amd_fidelityfx_loader_vk.dll", L"amd_fidelityfx_vk.dll"};

    HMODULE mod = nullptr;
    for (const wchar_t* dll : dlls) {
        for (const auto& dir : dirs) {
            std::error_code ec;
            const auto p = dir / dll;
            if (!std::filesystem::exists(p, ec)) continue;
            mod = LoadLibraryExW(p.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
            if (!mod) mod = LoadLibraryW(p.c_str());
            if (mod) break;
        }
        if (mod) break;
    }
    if (!mod) { caps_.status_label = "ADD FIDELITYFX DLLS"; return false; }
    ffx_module_ = static_cast<void*>(mod);

    fn_create_context_  = reinterpret_cast<void*>(GetProcAddress(mod, "ffxCreateContext"));
    fn_destroy_context_ = reinterpret_cast<void*>(GetProcAddress(mod, "ffxDestroyContext"));
    fn_configure_       = reinterpret_cast<void*>(GetProcAddress(mod, "ffxConfigure"));
    fn_query_           = reinterpret_cast<void*>(GetProcAddress(mod, "ffxQuery"));
    fn_dispatch_        = reinterpret_cast<void*>(GetProcAddress(mod, "ffxDispatch"));
    if (!fn_create_context_ || !fn_destroy_context_ || !fn_configure_ || !fn_query_ || !fn_dispatch_) {
        core::log_warn("RHI/FidelityFX", "FidelityFX DLL is missing required ffx_api 2.x exports.");
        caps_.status_label = "INCOMPATIBLE FIDELITYFX DLL";
        shutdown();
        return false;
    }

    active_backend_ = backend;
    caps_.loaded = true;
    caps_.supports_dx12 = (backend == BackendType::DirectX12);
    caps_.supports_vulkan = (backend == BackendType::Vulkan);

    auto p_query = reinterpret_cast<ffx_abi::PfnFfxQuery>(fn_query_);
    ffx_abi::CreateBackendVkDesc vk_q{};
    vk_q.vkDevice = vk_bindings_.device; vk_q.vkPhysicalDevice = vk_bindings_.physical_device;
    vk_q.vkDeviceProcAddr = vk_bindings_.get_device_proc_addr;
    void* query_dev = (backend == BackendType::Vulkan) ? static_cast<void*>(&vk_q.vkDevice) : native_device_;

    // 1. FSR Upscaling: prefer 4.1.2 (4.x) on RDNA 4, auto-fallback to 3.1.6 (3.x) on non-RDNA4 GPUs.
    const auto up_vers = query_effect_versions(p_query, ffx_abi::kDescTypeCreateUpscale, query_dev);
    const ProbedVersion* v4 = pick_best(up_vers, 4u);
    const ProbedVersion* v3 = pick_best(up_vers, 3u);
    const ProbedVersion* chosen = (v4 && is_amd_rdna4_) ? v4 : (v3 ? v3 : pick_best(up_vers, 0u));
    if (chosen) {
        upscale_version_id_ = chosen->id;
        upscale_version_name_ = chosen->name;
        using_fsr4_upscaler_ = (chosen->major >= 4u);
        caps_.super_resolution = true;
    }

    // 2. FSR Frame Generation (4.0.2 / highest available version).
    const auto fg_vers = query_effect_versions(p_query, ffx_abi::kDescTypeCreateFrameGen, query_dev);
    if (const ProbedVersion* fg = pick_best(fg_vers)) {
        fg_version_id_ = fg->id;
        fg_version_name_ = fg->name;
        caps_.frame_generation = true;
    }

    // 3. FSR Ray Regeneration 1.2.1 — STRICTLY gated to DX12 + Win11 (build >= 22000) + AMD RDNA 4 + SDK query.
    if (backend == BackendType::DirectX12 && is_windows_11_ && is_amd_rdna4_) {
        const auto rr_vers = query_effect_versions(p_query, ffx_abi::kDescTypeCreateDenoiser, query_dev);
        if (const ProbedVersion* rr = pick_best(rr_vers)) {
            ray_regen_version_id_ = rr->id;
            ray_regen_version_name_ = rr->name;
            caps_.ray_reconstruction = true;
        }
    } else if (backend == BackendType::DirectX12 && adapter_vendor_id_ == kPciVendorAmd) {
        core::log_info("RHI/FidelityFX",
            "FSR Ray Regeneration 1.2.1 gated off (requires DX12 + Win11 build >= 22000 + AMD RDNA 4; build=" +
            std::to_string(windows_build_number_) + ", RDNA4=" + (is_amd_rdna4_ ? "yes" : "no") + ").");
    }

    std::string summary;
    auto add = [&](const std::string& t) { if (!summary.empty()) summary += "+"; summary += t; };
    if (caps_.super_resolution)   add("FSR " + (upscale_version_name_.empty() ? "3.1.6" : upscale_version_name_));
    if (caps_.frame_generation)   add("FG " + (fg_version_name_.empty() ? "4.0.2" : fg_version_name_));
    if (caps_.ray_reconstruction) add("RayRegen " + (ray_regen_version_name_.empty() ? "1.2.1" : ray_regen_version_name_));

    caps_.version_label = caps_.super_resolution
        ? ("FidelityFX 2.4 (" + upscale_version_name_ + (using_fsr4_upscaler_ ? "" : " fallback") + ")")
        : "FidelityFX 2.4";
    caps_.status_label = summary.empty() ? "LOADED (NO PROVIDERS FOUND)" : ("READY (" + summary + ")");
    if (!summary.empty()) core::log_info("RHI/FidelityFX", caps_.version_label + " ready: " + summary);
    return caps_.super_resolution || caps_.frame_generation || caps_.ray_reconstruction;
}

bool FidelityFxAdapter::ensure_upscale_context(Extent2D r, Extent2D d, bool hdr) {
    if (upscale_ctx_ && ctx_render_extent_.width == r.width && ctx_render_extent_.height == r.height &&
        ctx_display_extent_.width == d.width && ctx_display_extent_.height == d.height && ctx_hdr_ == hdr) {
        return true;
    }
    ffx_abi::CreateContextDescUpscale desc{};
    desc.flags = (hdr ? ffx_abi::kUpscaleFlagHdr : 0u) | ffx_abi::kUpscaleFlagAutoExposure;
    desc.maxRenderSize = {std::max<u32>(r.width, 1u), std::max<u32>(r.height, 1u)};
    desc.maxUpscaleSize = {std::max<u32>(d.width, 1u), std::max<u32>(d.height, 1u)};
    desc.fpMessage = &ffx_message_callback;
    if (!create_ffx_ctx(fn_create_context_, fn_destroy_context_, active_backend_, native_device_,
                        vk_bindings_, upscale_version_id_, upscale_ctx_, desc.header)) {
        return false;
    }
    ctx_render_extent_ = r; ctx_display_extent_ = d; ctx_hdr_ = hdr;
    return true;
}

bool FidelityFxAdapter::ensure_denoiser_context(Extent2D r, Extent2D d) {
    if (!caps_.ray_reconstruction || active_backend_ != BackendType::DirectX12 || !is_windows_11_ || !is_amd_rdna4_) {
        return false;
    }
    if (denoiser_ctx_ && ctx_render_extent_.width == r.width && ctx_render_extent_.height == r.height &&
        ctx_display_extent_.width == d.width && ctx_display_extent_.height == d.height) {
        return true;
    }
    ffx_abi::CreateContextDescDenoiser desc{};
    desc.maxRenderSize = {std::max<u32>(r.width, 1u), std::max<u32>(r.height, 1u)};
    desc.maxOutputSize = {std::max<u32>(d.width, 1u), std::max<u32>(d.height, 1u)};
    desc.fpMessage = &ffx_message_callback;
    if (!create_ffx_ctx(fn_create_context_, fn_destroy_context_, BackendType::DirectX12, native_device_,
                        vk_bindings_, ray_regen_version_id_, denoiser_ctx_, desc.header)) {
        return false;
    }
    ctx_render_extent_ = r; ctx_display_extent_ = d;
    return true;
}

bool FidelityFxAdapter::ensure_frame_gen_context(Extent2D d) {
    if (!caps_.frame_generation) return false;
    if (fg_ctx_ && ctx_display_extent_.width == d.width && ctx_display_extent_.height == d.height) return true;
    ffx_abi::CreateContextDescFrameGen desc{};
    desc.displaySize = {std::max<u32>(d.width, 1u), std::max<u32>(d.height, 1u)};
    desc.maxRenderSize = desc.displaySize;
    return create_ffx_ctx(fn_create_context_, fn_destroy_context_, active_backend_, native_device_,
                          vk_bindings_, fg_version_id_, fg_ctx_, desc.header);
}

bool FidelityFxAdapter::evaluate(const RayTracingConfig& cfg, const AdapterFrameInputs& in) {
    if (!ffx_module_ || !fn_dispatch_ || !in.native_cmd_list || !in.color_input ||
        !in.color_output || !in.depth_hw || !in.motion_vectors) {
        return false;
    }
    const bool want_rr = (cfg.mode != RayTracingMode::Off && cfg.denoiser == RtDenoiserBackend::FsrRayRegeneration && caps_.ray_reconstruction);
    const bool want_sr = (cfg.upscaler == UpscalerBackend::Fsr && caps_.super_resolution);
    const bool want_fg = (cfg.frame_gen == FrameGenMode::FsrFg && caps_.frame_generation && in.hudless_color);
    if (!want_rr && !want_sr && !want_fg) return false;

    const u32 rw = std::max<u32>(in.render_extent.width, 1u), rh = std::max<u32>(in.render_extent.height, 1u);
    const u32 dw = std::max<u32>(in.display_extent.width, 1u), dh = std::max<u32>(in.display_extent.height, 1u);
    const f32 dt_ms = std::clamp(in.delta_time_seconds * 1000.0f, 0.1f, 250.0f);
    const f32 pre_exp = std::clamp(in.pre_exposure, 1e-4f, 65536.0f);
    auto p_dispatch = reinterpret_cast<ffx_abi::PfnFfxDispatch>(fn_dispatch_);
    auto p_config = reinterpret_cast<ffx_abi::PfnFfxConfigure>(fn_configure_);
    bool any_ok = false;

    if (want_rr && ensure_denoiser_context({rw, rh}, {dw, dh})) {
        ffx_abi::DispatchDescDenoiser d{};
        d.commandList = in.native_cmd_list;
        d.colorInput = make_tex(in.color_input, rw, rh, ffx_abi::kFmtRgba16F, ffx_abi::kStateComputeRead);
        d.depth = make_tex(in.depth_hw, rw, rh, ffx_abi::kFmtR32F, ffx_abi::kStateComputeRead);
        d.motionVectors = make_tex(in.motion_vectors, rw, rh, ffx_abi::kFmtRg16F, ffx_abi::kStateComputeRead);
        d.normalsAndRoughness = make_tex(in.world_normal_roughness, rw, rh, ffx_abi::kFmtRgba16F, ffx_abi::kStateComputeRead);
        d.diffuseAlbedo = make_tex(in.diffuse_albedo, rw, rh, ffx_abi::kFmtRgba16F, ffx_abi::kStateComputeRead);
        d.specularAlbedo = make_tex(in.specular_albedo, rw, rh, ffx_abi::kFmtRgba16F, ffx_abi::kStateComputeRead);
        d.specularHitDistance = make_tex(in.specular_hit_distance, rw, rh, ffx_abi::kFmtR16F, ffx_abi::kStateComputeRead);
        d.reactiveMask = make_tex(in.reactive_mask, rw, rh, ffx_abi::kFmtR8Unorm, ffx_abi::kStateComputeRead);
        d.output = make_tex(in.color_output, dw, dh, ffx_abi::kFmtRgba16F, ffx_abi::kStateUav);
        d.jitterOffset = {in.jitter_pixels.x, in.jitter_pixels.y};
        d.motionVectorScale = {in.mvec_scale.x, in.mvec_scale.y};
        d.renderSize = {rw, rh}; d.outputSize = {dw, dh}; d.deltaTimeMs = dt_ms; d.preExposure = pre_exp;
        d.cameraNear = in.camera_near; d.cameraFar = in.camera_far; d.cameraFovY = in.camera_fov_y_radians;
        d.cameraPos[0] = in.camera_pos.x; d.cameraPos[1] = in.camera_pos.y; d.cameraPos[2] = in.camera_pos.z;
        d.cameraFwd[0] = in.camera_fwd.x; d.cameraFwd[1] = in.camera_fwd.y; d.cameraFwd[2] = in.camera_fwd.z;
        d.cameraRight[0] = in.camera_right.x; d.cameraRight[1] = in.camera_right.y; d.cameraRight[2] = in.camera_right.z;
        d.cameraUp[0] = in.camera_up.x; d.cameraUp[1] = in.camera_up.y; d.cameraUp[2] = in.camera_up.z;
        d.reset = in.reset_history;
        if (p_dispatch(&denoiser_ctx_, &d.header) == ffx_abi::kReturnOk) any_ok = true;
    }

    if (want_sr && ensure_upscale_context({rw, rh}, {dw, dh}, in.is_hdr_input)) {
        ffx_abi::DispatchDescUpscale u{};
        u.commandList = in.native_cmd_list;
        u.color = make_tex(in.color_input, rw, rh, ffx_abi::kFmtRgba16F, ffx_abi::kStateComputeRead);
        u.depth = make_tex(in.depth_hw, rw, rh, ffx_abi::kFmtR32F, ffx_abi::kStateComputeRead);
        u.motionVectors = make_tex(in.motion_vectors, rw, rh, ffx_abi::kFmtRg16F, ffx_abi::kStateComputeRead);
        u.reactive = make_tex(in.reactive_mask, rw, rh, ffx_abi::kFmtR8Unorm, ffx_abi::kStateComputeRead);
        u.transparencyAndComposition = make_tex(in.transparency_mask, rw, rh, ffx_abi::kFmtR8Unorm, ffx_abi::kStateComputeRead);
        u.output = make_tex(in.color_output, dw, dh, ffx_abi::kFmtRgba16F, ffx_abi::kStateUav);
        u.jitterOffset = {in.jitter_pixels.x, in.jitter_pixels.y};
        u.motionVectorScale = {in.mvec_scale.x, in.mvec_scale.y}; // Render-pixel units
        u.renderSize = {rw, rh}; u.upscaleSize = {dw, dh}; u.frameTimeDelta = dt_ms; u.preExposure = pre_exp;
        u.reset = in.reset_history; u.cameraNear = in.camera_near; u.cameraFar = in.camera_far;
        u.cameraFovAngleVertical = in.camera_fov_y_radians;
        if (p_dispatch(&upscale_ctx_, &u.header) == ffx_abi::kReturnOk) any_ok = true;
    }

    if (want_fg && ensure_frame_gen_context({dw, dh})) {
        ffx_abi::ConfigureDescFrameGen cfg_fg{};
        cfg_fg.frameGenerationEnabled = true;
        cfg_fg.hudLessColor = make_tex(in.hudless_color, dw, dh, ffx_abi::kFmtRgba8Unorm, ffx_abi::kStateComputeRead);
        cfg_fg.generationRectSize = {dw, dh};
        cfg_fg.frameID = static_cast<uint64_t>(in.frame_index);

        ffx_abi::DispatchDescFrameGenPrepare prep{};
        prep.frameID = static_cast<uint64_t>(in.frame_index);
        prep.commandList = in.native_cmd_list; prep.renderSize = {rw, rh};
        prep.jitterOffset = {in.jitter_pixels.x, in.jitter_pixels.y};
        prep.motionVectorScale = {in.mvec_scale.x, in.mvec_scale.y};
        prep.frameTimeDelta = dt_ms; prep.cameraNear = in.camera_near; prep.cameraFar = in.camera_far;
        prep.cameraFovAngleVertical = in.camera_fov_y_radians;
        prep.depth = make_tex(in.depth_hw, rw, rh, ffx_abi::kFmtR32F, ffx_abi::kStateComputeRead);
        prep.motionVectors = make_tex(in.motion_vectors, rw, rh, ffx_abi::kFmtRg16F, ffx_abi::kStateComputeRead);
        if (p_config(&fg_ctx_, &cfg_fg.header) == ffx_abi::kReturnOk &&
            p_dispatch(&fg_ctx_, &prep.header) == ffx_abi::kReturnOk) {
            any_ok = true;
        }
    }

    if (!any_ok && eval_fail_log_count_ < 5u) {
        ++eval_fail_log_count_;
        core::log_warn("RHI/FidelityFX", "FidelityFX dispatch returned non-OK status.");
    }
    return any_ok;
}

void FidelityFxAdapter::free_viewport_resources() {
    auto destroy_one = [&](void*& ctx) {
        if (ctx && fn_destroy_context_) (void)reinterpret_cast<ffx_abi::PfnFfxDestroyContext>(fn_destroy_context_)(&ctx, nullptr);
        ctx = nullptr;
    };
    destroy_one(upscale_ctx_);
    destroy_one(denoiser_ctx_);
    destroy_one(fg_ctx_);
    ctx_render_extent_ = {}; ctx_display_extent_ = {};
}

void FidelityFxAdapter::shutdown() {
    free_viewport_resources();
    reset_function_pointers();
    native_device_ = nullptr; vk_bindings_ = {}; active_backend_ = BackendType::Null;
    adapter_vendor_id_ = adapter_device_id_ = windows_build_number_ = eval_fail_log_count_ = 0u;
    is_windows_11_ = is_amd_rdna4_ = using_fsr4_upscaler_ = false;
    upscale_version_id_ = fg_version_id_ = ray_regen_version_id_ = 0u;
    upscale_version_name_.clear(); fg_version_name_.clear(); ray_regen_version_name_.clear();
    if (ffx_module_) { FreeLibrary(static_cast<HMODULE>(ffx_module_)); ffx_module_ = nullptr; }
    caps_.loaded = caps_.super_resolution = caps_.ray_reconstruction = caps_.frame_generation = false;
    caps_.low_latency = caps_.neural_rendering = caps_.supports_dx12 = caps_.supports_vulkan = false;
}

#else

FidelityFxAdapter::~FidelityFxAdapter() { shutdown(); }
void FidelityFxAdapter::reset_function_pointers() noexcept {}
bool FidelityFxAdapter::ensure_upscale_context(Extent2D, Extent2D, bool) { return false; }
bool FidelityFxAdapter::ensure_denoiser_context(Extent2D, Extent2D) { return false; }
bool FidelityFxAdapter::ensure_frame_gen_context(Extent2D) { return false; }
bool FidelityFxAdapter::initialize(BackendType, void*, void*) { caps_.status_label = "WINDOWS ONLY"; return false; }
bool FidelityFxAdapter::evaluate(const RayTracingConfig&, const AdapterFrameInputs&) { return false; }
void FidelityFxAdapter::free_viewport_resources() {}
void FidelityFxAdapter::shutdown() { caps_ = {}; caps_.status_label = "WINDOWS ONLY"; }

#endif

} // namespace gsr::rhi::upscalers
