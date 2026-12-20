#include "streamline_adapter.hpp"

#include "gsr/core/log.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#ifndef GSR_VERSION_STRING
#define GSR_VERSION_STRING "0.10.4"
#endif

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dxgi1_4.h>
#include <winver.h>
#endif

namespace gsr::rhi::upscalers {

#if defined(_WIN32)
namespace {

// Clean-room binary-compatible NVIDIA Streamline 2.14+ C-ABI declarations.
// Strictly private to this translation unit; zero vendor headers required.
namespace sl_abi {

using Feature = uint32_t;
using BufferType = uint32_t;

constexpr uint64_t kSDKVersion = (2ULL << 48u) | (14ULL << 32u) | (16ULL << 16u) | 0xfedcULL;
constexpr size_t kStructVersion1 = 1u, kStructVersion2 = 2u, kStructVersion3 = 3u, kStructVersion5 = 5u;
constexpr uint32_t kInvalidUint = 0xFFFFFFFFu;

constexpr Feature kFeatureDLSS = 0u, kFeatureReflex = 3u, kFeaturePCL = 4u;
constexpr Feature kFeatureDLSS_G = 1000u, kFeatureDLSS_RR = 1001u, kFeatureDLSS_NR = 1004u;

constexpr BufferType kBufferTypeDepth = 0u, kBufferTypeMotionVectors = 1u, kBufferTypeHUDLessColor = 2u;
constexpr BufferType kBufferTypeScalingInputColor = 3u, kBufferTypeScalingOutputColor = 4u;
constexpr BufferType kBufferTypeNormals = 5u, kBufferTypeRoughness = 6u;
constexpr BufferType kBufferTypeAlbedo = 7u, kBufferTypeSpecularAlbedo = 8u;
constexpr BufferType kBufferTypeNormalRoughness = 14u;
constexpr BufferType kBufferTypeTransparencyHint = 27u, kBufferTypeBiasCurrentColorHint = 29u;
constexpr BufferType kBufferTypeReactiveMaskHint = 36u, kBufferTypeTransparencyAndCompositionMaskHint = 37u;
constexpr BufferType kBufferTypeSpecularHitDistance = 42u, kBufferTypeLinearDepth = 49u;
constexpr BufferType kBufferTypeUpliftInputColor = 70u, kBufferTypeUpliftOutputColor = 71u;

constexpr uint32_t kDx12StateUav = 0x00000008u, kDx12StateNonPixelSrv = 0x00000040u;

enum class Result : int32_t { eOk = 0 };
enum class Boolean : uint8_t { eFalse = 0u, eTrue = 1u, eInvalid = 2u };
enum class LogType : uint32_t { eInfo = 0u, eWarn = 1u, eError = 2u };
enum class LogLevel : uint32_t { eOff = 0u, eDefault = 1u, eVerbose = 2u };
enum class RenderAPI : uint32_t { eD3D11 = 0u, eD3D12 = 1u, eVulkan = 2u };
enum class EngineType : uint32_t { eCustom = 0u };
enum class ResourceType : uint8_t { eTex2d = 0u, eBuffer = 1u };
enum class ResourceLifecycle : uint32_t { eOnlyValidNow = 0u, eValidUntilPresent = 1u, eValidUntilEvaluate = 2u };
enum class DLSSMode : uint32_t { eOff = 0u, eMaxPerformance = 1u, eBalanced = 2u, eMaxQuality = 3u, eUltraPerformance = 4u, eUltraQuality = 5u, eDLAA = 6u };
enum class DLSSGMode : uint32_t { eOff = 0u, eOn = 1u, eAuto = 2u };
enum class ReflexMode : uint32_t { eOff = 0u, eLowLatency = 1u, eLowLatencyWithBoost = 2u };
enum class DLSSNRMode : uint32_t { eOff = 0u, eOn = 1u };

namespace PrefFlags {
constexpr uint64_t eDisableCLStateTracking       = 1ULL << 0u;
constexpr uint64_t eUseManualHooking             = 1ULL << 2u;
constexpr uint64_t eAllowOTA                     = 1ULL << 3u;
constexpr uint64_t eLoadDownloadedPlugins        = 1ULL << 5u;
constexpr uint64_t eUseFrameBasedResourceTagging = 1ULL << 7u;
constexpr uint64_t eDisableDebugText             = 1ULL << 8u;
} // namespace PrefFlags

struct StructType { uint32_t data1 = 0u; uint16_t data2 = 0u, data3 = 0u; uint8_t data4[8]{}; };
struct BaseStructure {
    BaseStructure* next = nullptr;
    StructType structType{};
    size_t structVersion = kStructVersion1;
    BaseStructure() = default;
    BaseStructure(StructType t, size_t v) : structType(t), structVersion(v) {}
};

struct Float2 { float x = 0.0f, y = 0.0f; };
struct Float3 { float x = 0.0f, y = 0.0f, z = 0.0f; };
struct Float4 { float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f; };
struct Float4x4 { Float4 row[4]{}; };
struct Extent { uint32_t top = 0u, left = 0u, width = 0u, height = 0u; };
struct Version { uint32_t major = 0u, minor = 0u, build = 0u; };

using PfnLogMessageCallback = void (*)(LogType type, const char* msg);

struct Preferences : BaseStructure {
    static constexpr StructType kType{0x1ca10965u, 0xbf8eu, 0x432bu, {0x8du, 0xa1u, 0x67u, 0x16u, 0xd8u, 0x79u, 0xfbu, 0x14u}};
    Preferences() : BaseStructure(kType, kStructVersion1) {}
    bool showConsole = false;
    LogLevel logLevel = LogLevel::eDefault;
    const wchar_t* const* pathsToPlugins = nullptr;
    uint32_t numPathsToPlugins = 0u;
    const wchar_t* pathToLogsAndData = nullptr;
    void* allocateCallback = nullptr;
    void* releaseCallback = nullptr;
    PfnLogMessageCallback logMessageCallback = nullptr;
    uint64_t flags = 0ULL;
    const Feature* featuresToLoad = nullptr;
    uint32_t numFeaturesToLoad = 0u;
    uint32_t applicationId = 0u;
    EngineType engine = EngineType::eCustom;
    const char* engineVersion = nullptr;
    const char* projectId = nullptr;
    RenderAPI renderAPI = RenderAPI::eD3D12;
};

struct AdapterInfo : BaseStructure {
    static constexpr StructType kType{0x0677315fu, 0xa746u, 0x4492u, {0x9fu, 0x42u, 0xcbu, 0x61u, 0x42u, 0xc9u, 0xc3u, 0xd4u}};
    AdapterInfo() : BaseStructure(kType, kStructVersion1) {}
    uint8_t* deviceLUID = nullptr;
    uint32_t deviceLUIDSizeInBytes = 0u;
    void* vkPhysicalDevice = nullptr;
};

struct VulkanInfo : BaseStructure {
    static constexpr StructType kType{0x0351d501u, 0x2a88u, 0x4935u, {0x9au, 0x89u, 0xe8u, 0xb7u, 0x5cu, 0xdau, 0x85u, 0x0eu}};
    VulkanInfo() : BaseStructure(kType, kStructVersion2) {}
    void *device = nullptr, *instance = nullptr, *physicalDevice = nullptr;
    uint32_t computeQueueIndex = 0u, computeQueueFamily = 0u;
    uint32_t graphicsQueueIndex = 0u, graphicsQueueFamily = 0u;
    uint32_t opticalFlowQueueIndex = 0u, opticalFlowQueueFamily = 0u;
    bool useNativeOpticalFlowMode = false;
};

struct FeatureRequirements : BaseStructure {
    static constexpr StructType kType{0x66714097u, 0xac6du, 0x4bc6u, {0x89u, 0x15u, 0x1eu, 0x0fu, 0x55u, 0xa6u, 0xb6u, 0x1fu}};
    FeatureRequirements() : BaseStructure(kType, kStructVersion2) {}
    uint32_t flags = 0u, maxNumCPUThreads = 0u, maxNumViewports = 0u;
    Version osVersionDetected{}, osVersionRequired{}, driverVersionDetected{}, driverVersionRequired{};
    uint32_t vkNumComputeQueuesRequired = 0u, vkNumGraphicsQueuesRequired = 0u;
    uint32_t vkNumDeviceExtensions = 0u;
    const char** vkDeviceExtensions = nullptr;
    uint32_t vkNumInstanceExtensions = 0u;
    const char** vkInstanceExtensions = nullptr;
    uint32_t vkNumFeatures12 = 0u;
    const char** vkFeatures12 = nullptr;
    uint32_t vkNumFeatures13 = 0u;
    const char** vkFeatures13 = nullptr;
    uint32_t vkNumOpticalFlowQueuesRequired = 0u;
};

struct FrameToken : BaseStructure {};

struct ViewportHandle : BaseStructure {
    static constexpr StructType kType{0x171b6435u, 0x9b3cu, 0x4fc8u, {0x99u, 0x94u, 0xfbu, 0xe5u, 0x25u, 0x69u, 0xaau, 0xa4u}};
    explicit ViewportHandle(uint32_t v = 0u) : BaseStructure(kType, kStructVersion1), value(v) {}
    uint32_t value = 0u;
};

struct Resource : BaseStructure {
    static constexpr StructType kType{0x3a9d70cfu, 0x2418u, 0x4b72u, {0x83u, 0x91u, 0x13u, 0xf8u, 0x72u, 0x1cu, 0x72u, 0x61u}};
    Resource(ResourceType t = ResourceType::eTex2d, void* ptr = nullptr, uint32_t st = 0u)
        : BaseStructure(kType, kStructVersion1), type(t), native(ptr), state(st) {}
    ResourceType type = ResourceType::eTex2d;
    void *native = nullptr, *memory = nullptr, *view = nullptr;
    uint32_t state = 0u, width = 0u, height = 0u, nativeFormat = 0u, mipLevels = 1u, arrayLayers = 1u;
    uint64_t gpuVirtualAddress = 0ULL;
    uint32_t flags = 0u, usage = 0u, reserved = 0u;
};

struct ResourceTag : BaseStructure {
    static constexpr StructType kType{0x4c6a5aadu, 0xb445u, 0x496cu, {0x87u, 0xffu, 0x1au, 0xf3u, 0x84u, 0x5bu, 0xe6u, 0x53u}};
    ResourceTag(Resource* r, BufferType t, ResourceLifecycle lc, const Extent* ext)
        : BaseStructure(kType, kStructVersion1), resource(r), type(t), lifecycle(lc), extent(ext ? *ext : Extent{}) {}
    Resource* resource = nullptr;
    BufferType type = 0u;
    ResourceLifecycle lifecycle = ResourceLifecycle::eValidUntilEvaluate;
    Extent extent{};
};

struct Constants : BaseStructure {
    static constexpr StructType kType{0xdcd35ad7u, 0x4e4au, 0x4badu, {0xa9u, 0x0cu, 0xe0u, 0xc4u, 0x9eu, 0xb2u, 0x3au, 0xfeu}};
    Constants() : BaseStructure(kType, kStructVersion2) {}
    Float4x4 cameraViewToClip{}, clipToCameraView{}, clipToLensClip{}, clipToPrevClip{}, prevClipToClip{};
    Float2 jitterOffset{}, mvecScale{1.0f, 1.0f}, cameraPinholeOffset{};
    Float3 cameraPos{}, cameraUp{0.0f, 1.0f, 0.0f}, cameraRight{1.0f, 0.0f, 0.0f}, cameraFwd{0.0f, 0.0f, -1.0f};
    float cameraNear = 4.0f, cameraFar = 16384.0f, cameraFOV = 1.2f, cameraAspectRatio = 16.0f / 9.0f, motionVectorsInvalidValue = 0.0f;
    Boolean depthInverted = Boolean::eFalse, cameraMotionIncluded = Boolean::eTrue, motionVectors3D = Boolean::eFalse;
    Boolean reset = Boolean::eFalse, orthographicProjection = Boolean::eFalse;
    Boolean motionVectorsDilated = Boolean::eFalse, motionVectorsJittered = Boolean::eFalse;
    float minRelativeLinearDepthObjectSeparation = 40.0f;
};

struct DLSSOptions : BaseStructure {
    static constexpr StructType kType{0x6ac826e4u, 0x4c61u, 0x4101u, {0xa9u, 0x2du, 0x63u, 0x8du, 0x42u, 0x10u, 0x57u, 0xb8u}};
    DLSSOptions() : BaseStructure(kType, kStructVersion3) {}
    DLSSMode mode = DLSSMode::eOff;
    uint32_t outputWidth = kInvalidUint, outputHeight = kInvalidUint;
    float sharpness = 0.0f, preExposure = 1.0f, exposureScale = 1.0f;
    Boolean colorBuffersHDR = Boolean::eTrue, indicatorInvertAxisX = Boolean::eFalse, indicatorInvertAxisY = Boolean::eFalse;
    uint32_t dlaaPreset = 0u, qualityPreset = 0u, balancedPreset = 0u, performancePreset = 0u, ultraPerformancePreset = 0u, ultraQualityPreset = 0u;
    Boolean useAutoExposure = Boolean::eFalse, alphaUpscalingEnabled = Boolean::eFalse;
};

struct DLSSDOptions : BaseStructure {
    // Official NVIDIA Streamline sl_dlss_d.h GUID: {0AD87504-774E-4BF3-9633-A44D1F7F9CB8}, kStructVersion3
    static constexpr StructType kType{0x0ad87504u, 0x774eu, 0x4bf3u, {0x96u, 0x33u, 0xa4u, 0x4du, 0x1fu, 0x7fu, 0x9cu, 0xb8u}};
    DLSSDOptions() : BaseStructure(kType, kStructVersion3) {}
    DLSSMode mode = DLSSMode::eOff;
    uint32_t outputWidth = kInvalidUint, outputHeight = kInvalidUint;
    float sharpness = 0.0f, preExposure = 1.0f, exposureScale = 1.0f;
    Boolean colorBuffersHDR = Boolean::eTrue, indicatorInvertAxisX = Boolean::eFalse, indicatorInvertAxisY = Boolean::eFalse;
    uint32_t normalRoughnessMode = 1u;
    Float4x4 worldToCameraView{}, cameraViewToWorld{};
    Boolean alphaUpscalingEnabled = Boolean::eFalse;
    uint32_t dlaaPreset = 0u, qualityPreset = 0u, balancedPreset = 0u, performancePreset = 0u, ultraPerformancePreset = 0u, ultraQualityPreset = 0u;
};

struct DLSSGOptions : BaseStructure {
    static constexpr StructType kType{0xfac5f1cbu, 0x2dfdu, 0x4f36u, {0xa1u, 0xe6u, 0x3au, 0x9eu, 0x86u, 0x52u, 0x56u, 0xc5u}};
    DLSSGOptions() : BaseStructure(kType, kStructVersion5) {}
    DLSSGMode mode = DLSSGMode::eOff;
    uint32_t numFramesToGenerate = 1u, flags = 0u, dynamicResWidth = 0u, dynamicResHeight = 0u, numBackBuffers = 0u;
    uint32_t mvecDepthWidth = 0u, mvecDepthHeight = 0u, colorWidth = 0u, colorHeight = 0u;
    uint32_t colorBufferFormat = 0u, mvecBufferFormat = 0u, depthBufferFormat = 0u, hudLessBufferFormat = 0u, uiBufferFormat = 0u;
    const void* onErrorCallback = nullptr;
    uint8_t reserved15 = 2u; // sl::Boolean::eInvalid
    uint32_t queueParallelismMode = 0u;
    uint8_t enableUserInterfaceRecomposition = 0u;
    float dynamicTargetFrameRate = 0.0f;
};

struct ReflexOptions : BaseStructure {
    static constexpr StructType kType{0xf03af81au, 0x6d0bu, 0x4902u, {0xa6u, 0x51u, 0xc4u, 0x96u, 0x5eu, 0x21u, 0x54u, 0x34u}};
    ReflexOptions() : BaseStructure(kType, kStructVersion1) {}
    ReflexMode mode = ReflexMode::eOff;
    uint32_t frameLimitUs = 0u;
    bool useMarkersToOptimize = false;
    uint16_t virtualKey = 0u;
    uint32_t idThread = 0u;
};

static_assert(sizeof(BaseStructure) == 32u, "sl::BaseStructure must be 32 bytes");
static_assert(sizeof(Preferences) == 144u, "sl::Preferences must match Streamline 2.14.16 (144 bytes)");
static_assert(sizeof(ViewportHandle) == 40u, "sl::ViewportHandle must be 40 bytes");
static_assert(sizeof(AdapterInfo) == 56u, "sl::AdapterInfo must be 56 bytes");
static_assert(sizeof(Resource) == 112u, "sl::Resource must be 112 bytes");
static_assert(sizeof(ResourceTag) == 64u, "sl::ResourceTag must be 64 bytes");
static_assert(sizeof(Constants) == 456u, "sl::Constants must be 456 bytes");
static_assert(sizeof(DLSSGOptions) == 120u, "sl::DLSSGOptions v5 must be 120 bytes");
static_assert(sizeof(ReflexOptions) == 48u, "sl::ReflexOptions must be 48 bytes");
static_assert(DLSSDOptions::kType.data1 == 0x0ad87504u && sizeof(DLSSDOptions) == 224u,
              "sl::DLSSDOptions v3 must match official sl_dlss_d.h GUID and 224-byte layout");

struct DLSSNROptions : BaseStructure {
    static constexpr StructType kType{0x29dfdfe0u, 0x273au, 0x4e72u, {0xb4u, 0x92u, 0x2du, 0xc8u, 0x23u, 0xd5u, 0xb1u, 0xadu}};
    DLSSNROptions() : BaseStructure(kType, kStructVersion3) {}
    DLSSNRMode mode = DLSSNRMode::eOff;
    float intensity = 1.0f, localToneStrength = 1.0f, localStructureStrength = 1.0f, globalToneStrength = 1.0f;
    uint32_t style = 0u, preset = 0u;
    bool useAutoMask = false;
    float skinStructureStrength = 1.0f;
    uint32_t performanceMode = 3u;
};
static_assert(sizeof(DLSSNROptions) == 0x48u, "sl::DLSSNROptions v3 must be 72 bytes (0x48)");
static_assert(offsetof(DLSSNROptions, performanceMode) == 0x44u, "DLSSNROptions::performanceMode offset mismatch");

using PfnSlInit                   = Result (*)(const Preferences&, uint64_t);
using PfnSlShutdown               = Result (*)();
using PfnSlIsFeatureSupported     = Result (*)(Feature, const AdapterInfo&);
using PfnSlGetNewFrameToken       = Result (*)(FrameToken*&, const uint32_t*);
using PfnSlSetTag                 = Result (*)(const ViewportHandle&, const ResourceTag*, uint32_t, void*);
using PfnSlSetTagForFrame         = Result (*)(const FrameToken&, const ViewportHandle&, const ResourceTag*, uint32_t, void*);
using PfnSlSetConstants           = Result (*)(const Constants&, const FrameToken&, const ViewportHandle&);
using PfnSlEvaluateFeature        = Result (*)(Feature, const FrameToken&, const BaseStructure* const*, uint32_t, void*);
using PfnSlSetD3DDevice           = Result (*)(void*);
using PfnSlSetVulkanInfo          = Result (*)(const VulkanInfo&);
using PfnSlGetFeatureRequirements = Result (*)(Feature, FeatureRequirements&);
using PfnSlGetFeatureFunction     = Result (*)(Feature, const char*, void*&);
using PfnSlUpgradeInterface       = Result (*)(void**);
using PfnSlFreeResources          = Result (*)(Feature, const ViewportHandle&);

using PfnSlDLSSSetOptions   = Result (*)(const ViewportHandle&, const DLSSOptions&);
using PfnSlDLSSDSetOptions  = Result (*)(const ViewportHandle&, const DLSSDOptions&);
using PfnSlDLSSGSetOptions  = Result (*)(const ViewportHandle&, const DLSSGOptions&);
using PfnSlReflexSetOptions = Result (*)(const ReflexOptions&);
using PfnSlReflexSleep      = Result (*)(const FrameToken&);
using PfnSlPCLSetMarker     = Result (*)(uint32_t, const FrameToken&);
using PfnSlDLSSNRSetOptions = Result (*)(const ViewportHandle&, const DLSSNROptions&);

} // namespace sl_abi

std::atomic<bool> g_sl_dlssnr_sig_failed{false};

struct DllFileVersion { u16 major = 0u, minor = 0u, patch = 0u, build = 0u; };

// math::Mat4 stores columns sequentially (m[col*4 + row]), which is already M_col^T
// in row-major order — matching Streamline row-vector multiplication (v_row * M_sl).
[[nodiscard]] sl_abi::Float4x4 to_sl_matrix(const math::Mat4& m) noexcept {
    sl_abi::Float4x4 out{};
    for (u32 r = 0u; r < 4u; ++r) {
        out.row[r] = {m.m[r * 4u + 0u], m.m[r * 4u + 1u], m.m[r * 4u + 2u], m.m[r * 4u + 3u]};
    }
    return out;
}

[[nodiscard]] sl_abi::DLSSMode to_sl_dlss_mode(UpscalerQuality q) noexcept {
    switch (q) {
        case UpscalerQuality::NativeAA:         return sl_abi::DLSSMode::eDLAA;
        case UpscalerQuality::Quality:          return sl_abi::DLSSMode::eMaxQuality;
        case UpscalerQuality::Balanced:         return sl_abi::DLSSMode::eBalanced;
        case UpscalerQuality::Performance:      return sl_abi::DLSSMode::eMaxPerformance;
        case UpscalerQuality::UltraPerformance: return sl_abi::DLSSMode::eUltraPerformance;
    }
    return sl_abi::DLSSMode::eMaxQuality;
}

[[nodiscard]] std::filesystem::path get_executable_dir() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return (len > 0u && len < MAX_PATH) ? std::filesystem::path(buf).parent_path() : std::filesystem::current_path();
}

[[nodiscard]] std::optional<std::filesystem::path> get_env_path_w(const wchar_t* name) {
    wchar_t buf[32768]{};
    const DWORD len = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0u || len >= std::size(buf)) return std::nullopt;
    return std::filesystem::path(std::wstring(buf, len));
}

[[nodiscard]] std::vector<std::filesystem::path> collect_streamline_search_dirs() {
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

    // 1. Explicit env overrides (GoldSrc Reborn + Victory interoperability)
    for (const wchar_t* var : {L"GSR_STREAMLINE_DIR", L"GSR_DLSS_PATH", L"VICTORY_STREAMLINE_DIR", L"VICTORY_DLSS_PATH"}) {
        if (auto p = get_env_path_w(var)) push_unique(*p);
    }

    // 2. Executable-local folders
    const auto exe_dir = get_executable_dir();
    push_unique(exe_dir / L"streamline");
    push_unique(exe_dir / L"nvidia-sdk" / L"Streamline" / L"bin" / L"x64");
    push_unique(exe_dir / L"dlss");
    push_unique(exe_dir);

    // 3. Managed per-user runtime cache (%LOCALAPPDATA%\GoldSrcReborn\... and optional %LOCALAPPDATA%\victory\...)
    if (auto custom_home = get_env_path_w(L"GSR_RUNTIME_HOME")) {
        push_unique(*custom_home / L"nvidia-sdk" / L"Streamline" / L"bin" / L"x64");
        push_unique(*custom_home / L"nvidia-sdk");
    }
    if (auto local_app = get_env_path_w(L"LOCALAPPDATA")) {
        push_unique(*local_app / L"GoldSrcReborn" / L"nvidia-sdk" / L"Streamline" / L"bin" / L"x64");
        push_unique(*local_app / L"GoldSrcReborn" / L"nvidia-sdk");
        push_unique(*local_app / L"victory" / L"nvidia-sdk" / L"Streamline" / L"bin" / L"x64");
        push_unique(*local_app / L"victory" / L"nvidia-sdk");
    }
    return dirs;
}

[[nodiscard]] std::optional<std::filesystem::path> find_file_in_dirs(
    const std::vector<std::filesystem::path>& dirs, const wchar_t* filename
) {
    for (const auto& dir : dirs) {
        std::error_code ec;
        if (const auto p = dir / filename; std::filesystem::exists(p, ec)) return p;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<DllFileVersion> read_dll_file_version(const std::filesystem::path& path) {
    DWORD handle = 0u;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (size == 0u) return std::nullopt;
    std::vector<u8> buf(size);
    if (!GetFileVersionInfoW(path.c_str(), 0u, size, buf.data())) return std::nullopt;
    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT len = 0u;
    if (!VerQueryValueW(buf.data(), L"\\", reinterpret_cast<void**>(&fixed), &len) ||
        fixed == nullptr || len < sizeof(VS_FIXEDFILEINFO)) {
        return std::nullopt;
    }
    return DllFileVersion{
        static_cast<u16>(HIWORD(fixed->dwFileVersionMS)), static_cast<u16>(LOWORD(fixed->dwFileVersionMS)),
        static_cast<u16>(HIWORD(fixed->dwFileVersionLS)), static_cast<u16>(LOWORD(fixed->dwFileVersionLS))
    };
}

[[nodiscard]] std::string format_dll_version(const DllFileVersion& v) {
    return std::to_string(v.major) + "." + std::to_string(v.minor) + "." +
           std::to_string(v.patch) + "." + std::to_string(v.build);
}

// Streamline 2.14+ inserted latency-ID slots in sl::chi::ICompute (+2 vtable shift).
[[nodiscard]] constexpr bool is_sl_214_or_newer(const DllFileVersion& v) noexcept {
    return v.major > 2u || (v.major == 2u && v.minor >= 14u);
}

void sl_log_callback(sl_abi::LogType type, const char* msg) {
    if (msg == nullptr) return;
    std::string text(msg);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    if (text.empty()) return;
    if (text.find("nvngx_dlssnr.dll") != std::string::npos &&
        (text.find("digital signature") != std::string::npos ||
         text.find("nvLoadSignedLibraryW() failed") != std::string::npos)) {
        g_sl_dlssnr_sig_failed.store(true, std::memory_order_relaxed);
    }
    if (type == sl_abi::LogType::eError || type == sl_abi::LogType::eWarn) {
        core::log_warn("RHI/Streamline", text);
    }
}

void append_unique_str(std::vector<std::string>& dst, const char* value) {
    if (value == nullptr || value[0] == '\0') return;
    const std::string s(value);
    if (std::find(dst.begin(), dst.end(), s) == dst.end()) dst.push_back(s);
}

} // namespace

StreamlineAdapter::~StreamlineAdapter() { shutdown(); }

void StreamlineAdapter::reset_function_pointers() noexcept {
    fn_init_ = fn_shutdown_ = fn_set_d3d_device_ = fn_set_vulkan_info_ = nullptr;
    fn_upgrade_interface_ = fn_is_feature_supported_ = fn_get_feature_requirements_ = nullptr;
    fn_get_feature_function_ = fn_get_new_frame_token_ = fn_set_constants_ = nullptr;
    fn_set_tag_ = fn_set_tag_for_frame_ = fn_evaluate_feature_ = fn_free_resources_ = nullptr;
    fn_dlss_set_options_ = fn_dlssd_set_options_ = fn_dlssg_set_options_ = nullptr;
    fn_reflex_set_options_ = fn_reflex_sleep_ = fn_pcl_set_marker_ = fn_dlss_nr_set_options_ = nullptr;
}

bool StreamlineAdapter::load_and_init_core(BackendType backend) {
    if (sl_initialized_ && active_backend_ == backend) return true;
    shutdown();
    if (backend != BackendType::DirectX12 && backend != BackendType::Vulkan) {
        caps_.status_label = "DX12/VULKAN ONLY";
        return false;
    }

    g_sl_dlssnr_sig_failed.store(false, std::memory_order_relaxed);
    eval_fail_log_count_ = 0u;

    const auto candidate_dirs = collect_streamline_search_dirs();

    HMODULE mod = nullptr;
    std::filesystem::path primary_dir;
    for (const auto& dir : candidate_dirs) {
        const auto candidate = dir / L"sl.interposer.dll";
        std::error_code ec;
        if (!std::filesystem::exists(candidate, ec)) continue;
        mod = LoadLibraryExW(candidate.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (mod == nullptr) mod = LoadLibraryW(candidate.c_str());
        if (mod != nullptr) { primary_dir = dir; break; }
    }
    if (mod == nullptr) {
        caps_.status_label = "ADD STREAMLINE DLLS";
        return false;
    }
    sl_module_ = static_cast<void*>(mod);

    auto sym = [mod](const char* name) -> void* { return reinterpret_cast<void*>(GetProcAddress(mod, name)); };
    fn_init_                     = sym("slInit");
    fn_shutdown_                 = sym("slShutdown");
    fn_set_d3d_device_           = sym("slSetD3DDevice");
    fn_set_vulkan_info_          = sym("slSetVulkanInfo");
    fn_upgrade_interface_        = sym("slUpgradeInterface");
    fn_is_feature_supported_     = sym("slIsFeatureSupported");
    fn_get_feature_requirements_ = sym("slGetFeatureRequirements");
    fn_get_feature_function_     = sym("slGetFeatureFunction");
    fn_get_new_frame_token_      = sym("slGetNewFrameToken");
    fn_set_constants_            = sym("slSetConstants");
    fn_set_tag_                  = sym("slSetTag");
    fn_set_tag_for_frame_        = sym("slSetTagForFrame");
    fn_evaluate_feature_         = sym("slEvaluateFeature");
    fn_free_resources_           = sym("slFreeResources");

    const bool has_tag = (fn_set_tag_for_frame_ != nullptr || fn_set_tag_ != nullptr);
    const bool has_api = (backend == BackendType::DirectX12) ? (fn_set_d3d_device_ != nullptr)
                                                             : (fn_set_vulkan_info_ != nullptr);
    if (!fn_init_ || !fn_shutdown_ || !fn_is_feature_supported_ || !fn_get_feature_function_ ||
        !fn_get_new_frame_token_ || !fn_set_constants_ || !has_tag || !fn_evaluate_feature_ || !has_api) {
        core::log_warn("RHI/Streamline", "sl.interposer.dll is missing required Streamline 2.x exports.");
        caps_.status_label = "INCOMPATIBLE STREAMLINE DLL";
        shutdown();
        return false;
    }

    std::vector<std::filesystem::path> search_dirs = {primary_dir};
    for (const auto& dir : candidate_dirs) {
        if (dir != primary_dir) search_dirs.push_back(dir);
    }

    const auto sl_common_path = find_file_in_dirs(search_dirs, L"sl.common.dll");
    const auto sl_dlss_nr_path = find_file_in_dirs(search_dirs, L"sl.dlss_nr.dll");
    sl_common_v214_ok_ = true;
    if (sl_common_path) {
        if (const auto ver = read_dll_file_version(*sl_common_path)) {
            caps_.version_label = "Streamline " + format_dll_version(*ver);
            if (!is_sl_214_or_newer(*ver)) {
                sl_common_v214_ok_ = false;
                core::log_warn("RHI/Streamline",
                    "sl.common.dll " + format_dll_version(*ver) + " < required 2.14+ ABI.");
                caps_.status_label = "SL.COMMON.DLL < 2.14";
                shutdown();
                return false;
            }
            if (sl_dlss_nr_path) {
                const auto nr_ver = read_dll_file_version(*sl_dlss_nr_path);
                has_dlss_nr_plugin_ = (!nr_ver || is_sl_214_or_newer(*nr_ver));
                if (!has_dlss_nr_plugin_) {
                    core::log_warn("RHI/Streamline",
                        "Skipping sl.dlss_nr.dll (" + format_dll_version(*nr_ver) +
                        "): incompatible with sl.common.dll 2.14+ ICompute vtable.");
                }
            }
        }
    } else if (sl_dlss_nr_path) {
        has_dlss_nr_plugin_ = true;
    }

    std::vector<std::wstring> dirs_w;
    std::vector<const wchar_t*> plugin_paths;
    for (const auto& d : search_dirs) dirs_w.push_back(d.wstring());
    for (const auto& w : dirs_w) plugin_paths.push_back(w.c_str());

    std::vector<sl_abi::Feature> features = {
        sl_abi::kFeatureDLSS_RR, sl_abi::kFeatureDLSS, sl_abi::kFeatureDLSS_G, sl_abi::kFeatureReflex, sl_abi::kFeaturePCL
    };
    if (backend == BackendType::DirectX12 && has_dlss_nr_plugin_) {
        features.push_back(sl_abi::kFeatureDLSS_NR);
    }

    use_frame_based_tagging_ = (fn_set_tag_for_frame_ != nullptr);
    sl_abi::Preferences pref{};
    pref.pathsToPlugins = plugin_paths.data();
    pref.numPathsToPlugins = static_cast<uint32_t>(plugin_paths.size());
    pref.logMessageCallback = &sl_log_callback;
    pref.flags = sl_abi::PrefFlags::eDisableCLStateTracking | sl_abi::PrefFlags::eUseManualHooking |
                 sl_abi::PrefFlags::eDisableDebugText |
                 (use_frame_based_tagging_ ? sl_abi::PrefFlags::eUseFrameBasedResourceTagging : 0ULL);
    pref.featuresToLoad = features.data();
    pref.numFeaturesToLoad = static_cast<uint32_t>(features.size());
    pref.engineVersion = GSR_VERSION_STRING;
    pref.projectId = "9f4b8e30-7c2a-4d1f-9a6e-5c8b2e7d1a04";
    pref.renderAPI = (backend == BackendType::Vulkan) ? sl_abi::RenderAPI::eVulkan : sl_abi::RenderAPI::eD3D12;

    if (const auto res = reinterpret_cast<sl_abi::PfnSlInit>(fn_init_)(pref, sl_abi::kSDKVersion);
        res != sl_abi::Result::eOk) {
        core::log_warn("RHI/Streamline", "slInit failed: " + std::to_string(static_cast<int>(res)));
        caps_.status_label = "STREAMLINE INIT FAILED";
        shutdown();
        return false;
    }

    sl_initialized_ = true;
    active_backend_ = backend;
    caps_.loaded = true;
    caps_.supports_dx12 = (backend == BackendType::DirectX12);
    caps_.supports_vulkan = (backend == BackendType::Vulkan);
    if (caps_.version_label.empty()) caps_.version_label = "Streamline 2.14+";
    return true;
}

void StreamlineAdapter::probe_supported_features(
    const void* adapter_luid_8bytes,
    u32 vendor_id,
    void* vk_physical_device
) {
    caps_.ray_reconstruction = caps_.super_resolution = caps_.frame_generation = false;
    caps_.low_latency = caps_.neural_rendering = false;

    sl_abi::AdapterInfo sl_adapter{};
    uint8_t luid_copy[8]{};
    if (adapter_luid_8bytes != nullptr) {
        std::memcpy(luid_copy, adapter_luid_8bytes, sizeof(luid_copy));
        sl_adapter.deviceLUID = luid_copy;
        sl_adapter.deviceLUIDSizeInBytes = static_cast<uint32_t>(sizeof(luid_copy));
    }
    sl_adapter.vkPhysicalDevice = vk_physical_device;

    auto p_sup = reinterpret_cast<sl_abi::PfnSlIsFeatureSupported>(fn_is_feature_supported_);
    auto p_fn = reinterpret_cast<sl_abi::PfnSlGetFeatureFunction>(fn_get_feature_function_);
    auto probe = [&](sl_abi::Feature f, const char* fn_name, void*& out_fn) -> bool {
        if (p_sup(f, sl_adapter) != sl_abi::Result::eOk) return false;
        void* ptr = nullptr;
        if (p_fn(f, fn_name, ptr) != sl_abi::Result::eOk || ptr == nullptr) return false;
        out_fn = ptr;
        return true;
    };

    caps_.ray_reconstruction = probe(sl_abi::kFeatureDLSS_RR, "slDLSSDSetOptions", fn_dlssd_set_options_);
    caps_.super_resolution   = probe(sl_abi::kFeatureDLSS,    "slDLSSSetOptions",  fn_dlss_set_options_);
    caps_.frame_generation   = probe(sl_abi::kFeatureDLSS_G,  "slDLSSGSetOptions", fn_dlssg_set_options_);
    if (probe(sl_abi::kFeatureReflex, "slReflexSetOptions", fn_reflex_set_options_)) {
        (void)p_fn(sl_abi::kFeatureReflex, "slReflexSleep", fn_reflex_sleep_);
        caps_.low_latency = true;
    }
    (void)p_fn(sl_abi::kFeaturePCL, "slPCLSetMarker", fn_pcl_set_marker_);
    if (active_backend_ == BackendType::DirectX12 && has_dlss_nr_plugin_ &&
        !g_sl_dlssnr_sig_failed.load(std::memory_order_relaxed)) {
        caps_.neural_rendering = probe(sl_abi::kFeatureDLSS_NR, "slDLSSNRSetOptions", fn_dlss_nr_set_options_);
    }

    std::string active;
    auto add = [&](const char* n) { if (!active.empty()) active += "+"; active += n; };
    if (caps_.ray_reconstruction) add("DLSS-RR");
    if (caps_.super_resolution)   add("DLSS-SR");
    if (caps_.frame_generation)   add("DLSS-G");
    if (caps_.low_latency)        add("Reflex");
    if (caps_.neural_rendering)   add("DLSS5");

    if (!active.empty()) {
        caps_.status_label = "READY (" + active + ")";
        core::log_info("RHI/Streamline", caps_.version_label + " ready: " + active);
    } else {
        caps_.status_label = (vendor_id != 0u && vendor_id != 0x10DEu)
            ? "REQUIRES NVIDIA RTX GPU" : "LOADED (NO FEATURES SUPPORTED)";
    }
}

bool StreamlineAdapter::preload_for_vulkan(StreamlineVulkanRequirements& out_reqs) {
    out_reqs = {};
    if (!load_and_init_core(BackendType::Vulkan) || fn_get_feature_requirements_ == nullptr) return false;
    auto p_reqs = reinterpret_cast<sl_abi::PfnSlGetFeatureRequirements>(fn_get_feature_requirements_);
    for (sl_abi::Feature f : {sl_abi::kFeatureDLSS_RR, sl_abi::kFeatureDLSS, sl_abi::kFeatureDLSS_G, sl_abi::kFeatureReflex}) {
        sl_abi::FeatureRequirements req{};
        if (p_reqs(f, req) != sl_abi::Result::eOk) continue;
        out_reqs.features_supported_on_os = true;
        out_reqs.extra_graphics_queues = std::max(out_reqs.extra_graphics_queues, req.vkNumGraphicsQueuesRequired);
        out_reqs.extra_compute_queues = std::max(out_reqs.extra_compute_queues, req.vkNumComputeQueuesRequired);
        out_reqs.extra_optical_flow_queues = std::max(out_reqs.extra_optical_flow_queues, req.vkNumOpticalFlowQueuesRequired);
        for (uint32_t i = 0u; i < req.vkNumInstanceExtensions && req.vkInstanceExtensions; ++i)
            append_unique_str(out_reqs.instance_extensions, req.vkInstanceExtensions[i]);
        for (uint32_t i = 0u; i < req.vkNumDeviceExtensions && req.vkDeviceExtensions; ++i)
            append_unique_str(out_reqs.device_extensions, req.vkDeviceExtensions[i]);
    }
    return true;
}

bool StreamlineAdapter::attach_vulkan_device(const StreamlineVulkanBindings& b, const void* adapter_luid) {
    if (!sl_initialized_ || active_backend_ != BackendType::Vulkan || !fn_set_vulkan_info_) return false;
    if (!b.instance || !b.physical_device || !b.device) {
        caps_.status_label = "INVALID VULKAN HANDLES";
        return false;
    }
    sl_abi::VulkanInfo info{};
    info.instance = b.instance;
    info.physicalDevice = b.physical_device;
    info.device = b.device;
    info.computeQueueFamily = b.compute_queue_family;
    info.computeQueueIndex = b.compute_queue_index;
    info.graphicsQueueFamily = b.graphics_queue_family;
    info.graphicsQueueIndex = b.graphics_queue_index;
    info.opticalFlowQueueFamily = b.optical_flow_queue_family;
    info.opticalFlowQueueIndex = b.optical_flow_queue_index;
    info.useNativeOpticalFlowMode = b.use_native_optical_flow;

    if (const auto res = reinterpret_cast<sl_abi::PfnSlSetVulkanInfo>(fn_set_vulkan_info_)(info);
        res != sl_abi::Result::eOk) {
        core::log_warn("RHI/Streamline", "slSetVulkanInfo failed: " + std::to_string(static_cast<int>(res)));
        caps_.status_label = "VULKAN BIND FAILED";
        return false;
    }
    probe_supported_features(adapter_luid, 0u, b.physical_device);
    return caps_.ray_reconstruction || caps_.super_resolution || caps_.frame_generation || caps_.low_latency;
}

bool StreamlineAdapter::initialize(BackendType backend, void* native_device, void* native_adapter) {
    if (backend == BackendType::Vulkan) {
        if (!native_device) { caps_.status_label = "NO VULKAN BINDINGS"; return false; }
        StreamlineVulkanRequirements reqs{};
        if (!sl_initialized_ && !preload_for_vulkan(reqs)) return false;
        return attach_vulkan_device(*static_cast<const StreamlineVulkanBindings*>(native_device), native_adapter);
    }
    if (backend != BackendType::DirectX12 || !native_device || !native_adapter) {
        caps_.status_label = (backend == BackendType::DirectX12) ? "NO DX12 DEVICE" : "DX12/VULKAN ONLY";
        return false;
    }
    if (!load_and_init_core(BackendType::DirectX12)) return false;
    if (reinterpret_cast<sl_abi::PfnSlSetD3DDevice>(fn_set_d3d_device_)(native_device) != sl_abi::Result::eOk) {
        caps_.status_label = "DX12 BIND FAILED";
        return false;
    }
    DXGI_ADAPTER_DESC1 desc{};
    if (FAILED(static_cast<IDXGIAdapter1*>(native_adapter)->GetDesc1(&desc))) {
        caps_.status_label = "ADAPTER QUERY FAILED";
        return false;
    }
    probe_supported_features(&desc.AdapterLuid, desc.VendorId);
    return caps_.ray_reconstruction || caps_.super_resolution || caps_.frame_generation ||
           caps_.low_latency || caps_.neural_rendering;
}

bool StreamlineAdapter::upgrade_swapchain(void** swapchain_iface) {
    if (!sl_initialized_ || !fn_upgrade_interface_ || !swapchain_iface || !*swapchain_iface) return false;
    const bool ok = (reinterpret_cast<sl_abi::PfnSlUpgradeInterface>(fn_upgrade_interface_)(swapchain_iface) == sl_abi::Result::eOk);
    if (ok) swapchain_upgraded_ = true;
    return ok;
}

bool StreamlineAdapter::apply_low_latency(LowLatencyMode mode, u32 frame_index) {
    if (!sl_initialized_ || !caps_.low_latency || !fn_reflex_set_options_) return false;
    if (mode != last_reflex_mode_) {
        sl_abi::ReflexOptions opts{};
        opts.mode = (mode == LowLatencyMode::OnBoost) ? sl_abi::ReflexMode::eLowLatencyWithBoost
                  : (mode == LowLatencyMode::On)      ? sl_abi::ReflexMode::eLowLatency
                                                      : sl_abi::ReflexMode::eOff;
        opts.useMarkersToOptimize = (mode != LowLatencyMode::Off);
        if (reinterpret_cast<sl_abi::PfnSlReflexSetOptions>(fn_reflex_set_options_)(opts) != sl_abi::Result::eOk) {
            return false;
        }
        last_reflex_mode_ = mode;
    }
    if (mode != LowLatencyMode::Off && fn_reflex_sleep_ && fn_get_new_frame_token_) {
        sl_abi::FrameToken* tok = nullptr;
        const uint32_t idx = frame_index;
        if (reinterpret_cast<sl_abi::PfnSlGetNewFrameToken>(fn_get_new_frame_token_)(tok, &idx) == sl_abi::Result::eOk && tok) {
            (void)reinterpret_cast<sl_abi::PfnSlReflexSleep>(fn_reflex_sleep_)(*tok);
        }
    }
    return true;
}

void StreamlineAdapter::set_pcl_marker(u32 marker, u32 frame_index) {
    if (!sl_initialized_ || !fn_pcl_set_marker_ || !fn_get_new_frame_token_) return;
    sl_abi::FrameToken* tok = nullptr;
    const uint32_t idx = frame_index;
    if (reinterpret_cast<sl_abi::PfnSlGetNewFrameToken>(fn_get_new_frame_token_)(tok, &idx) == sl_abi::Result::eOk && tok) {
        (void)reinterpret_cast<sl_abi::PfnSlPCLSetMarker>(fn_pcl_set_marker_)(marker, *tok);
    }
}

bool StreamlineAdapter::evaluate(const RayTracingConfig& cfg, const AdapterFrameInputs& in) {
    last_dlss_rr_executed_ = false;
    last_dlss_sr_executed_ = false;
    last_dlss_nr_executed_ = false;
    last_dlss_g_executed_ = false;
    if (!sl_initialized_ || !in.native_cmd_list || !in.color_input || !in.color_output ||
        !in.depth_hw || !in.motion_vectors) {
        return false;
    }
    const bool want_rr = (cfg.mode != RayTracingMode::Off && cfg.denoiser == RtDenoiserBackend::DlssRayReconstruction &&
                          caps_.ray_reconstruction && fn_dlssd_set_options_);
    const bool want_sr = (!want_rr && cfg.upscaler == UpscalerBackend::DlssSr && caps_.super_resolution && fn_dlss_set_options_);
    const bool want_nr = ((cfg.upscaler == UpscalerBackend::DlssNeuralRender || nr_config_.enabled) &&
                          caps_.neural_rendering && fn_dlss_nr_set_options_);
    // DLSS-G requires a Streamline-upgraded DXGI swapchain; never invoke slDLSSGSetOptions on an un-upgraded swapchain!
    const bool want_fg = (swapchain_upgraded_ && cfg.frame_gen == FrameGenMode::DlssG && caps_.frame_generation &&
                          fn_dlssg_set_options_ && in.hudless_color);
    if (!want_rr && !want_sr && !want_nr && !want_fg) return false;

    sl_abi::FrameToken* tok = nullptr;
    const uint32_t frame_idx = in.frame_index;
    if (reinterpret_cast<sl_abi::PfnSlGetNewFrameToken>(fn_get_new_frame_token_)(tok, &frame_idx) != sl_abi::Result::eOk || !tok) {
        return false;
    }

    const u32 rw = std::max<u32>(in.render_extent.width, 1u), rh = std::max<u32>(in.render_extent.height, 1u);
    const u32 dw = std::max<u32>(in.display_extent.width, 1u), dh = std::max<u32>(in.display_extent.height, 1u);
    const sl_abi::ViewportHandle vp(0u);
    const sl_abi::Extent r_ext{0u, 0u, rw, rh}, d_ext{0u, 0u, dw, dh};

    sl_abi::Constants c{};
    c.cameraViewToClip = to_sl_matrix(in.proj);
    c.clipToCameraView = to_sl_matrix(in.inv_proj);
    // clipToLensClip must be Identity when no lens distortion is applied (never zero matrix!)
    c.clipToLensClip.row[0] = {1.0f, 0.0f, 0.0f, 0.0f};
    c.clipToLensClip.row[1] = {0.0f, 1.0f, 0.0f, 0.0f};
    c.clipToLensClip.row[2] = {0.0f, 0.0f, 1.0f, 0.0f};
    c.clipToLensClip.row[3] = {0.0f, 0.0f, 0.0f, 1.0f};
    c.clipToPrevClip = to_sl_matrix(in.clip_to_prev_clip);
    c.prevClipToClip = to_sl_matrix(in.prev_clip_to_clip);
    c.jitterOffset = {in.jitter_pixels.x, in.jitter_pixels.y};
    c.mvecScale = {in.mvec_scale.x / static_cast<f32>(rw), in.mvec_scale.y / static_cast<f32>(rh)};
    c.cameraPos = {in.camera_pos.x, in.camera_pos.y, in.camera_pos.z};
    c.cameraUp = {in.camera_up.x, in.camera_up.y, in.camera_up.z};
    c.cameraRight = {in.camera_right.x, in.camera_right.y, in.camera_right.z};
    c.cameraFwd = {in.camera_fwd.x, in.camera_fwd.y, in.camera_fwd.z};
    c.cameraNear = in.camera_near;
    c.cameraFar = in.camera_far;
    c.cameraFOV = in.camera_fov_y_radians;
    c.cameraAspectRatio = in.camera_aspect;
    c.reset = in.reset_history ? sl_abi::Boolean::eTrue : sl_abi::Boolean::eFalse;
    if (reinterpret_cast<sl_abi::PfnSlSetConstants>(fn_set_constants_)(c, *tok, vp) != sl_abi::Result::eOk) return false;

    const uint32_t srv_st = (active_backend_ == BackendType::DirectX12) ? sl_abi::kDx12StateNonPixelSrv : 0u;
    const uint32_t uav_st = (active_backend_ == BackendType::DirectX12) ? sl_abi::kDx12StateUav : 0u;
    std::array<sl_abi::Resource, 12> res = {
        sl_abi::Resource(sl_abi::ResourceType::eTex2d, in.depth_hw, srv_st),
        sl_abi::Resource(sl_abi::ResourceType::eTex2d, in.motion_vectors, srv_st),
        sl_abi::Resource(sl_abi::ResourceType::eTex2d, in.color_input, srv_st),
        sl_abi::Resource(sl_abi::ResourceType::eTex2d, in.color_output, uav_st),
        sl_abi::Resource(sl_abi::ResourceType::eTex2d, in.world_normal_roughness, srv_st),
        sl_abi::Resource(sl_abi::ResourceType::eTex2d, in.diffuse_albedo, srv_st),
        sl_abi::Resource(sl_abi::ResourceType::eTex2d, in.specular_albedo, srv_st),
        sl_abi::Resource(sl_abi::ResourceType::eTex2d, in.specular_hit_distance, srv_st),
        sl_abi::Resource(sl_abi::ResourceType::eTex2d, in.reactive_mask, srv_st),
        sl_abi::Resource(sl_abi::ResourceType::eTex2d, in.transparency_mask, srv_st),
        sl_abi::Resource(sl_abi::ResourceType::eTex2d, in.hudless_color, srv_st),
        sl_abi::Resource(sl_abi::ResourceType::eTex2d, in.linear_depth, srv_st)
    };
    std::vector<sl_abi::ResourceTag> tags;
    tags.reserve(12u);
    auto add_tag = [&](size_t i, sl_abi::BufferType t, const sl_abi::Extent& ext,
                       sl_abi::ResourceLifecycle lc = sl_abi::ResourceLifecycle::eValidUntilEvaluate) {
        if (res[i].native) tags.emplace_back(&res[i], t, lc, &ext);
    };
    const bool run_scaling_first = (want_rr || want_sr);
    // When DLSS-G is active, depth & motion vectors must stay valid until Present().
    const auto geom_lc = want_fg
        ? sl_abi::ResourceLifecycle::eValidUntilPresent
        : sl_abi::ResourceLifecycle::eValidUntilEvaluate;
    add_tag(0, sl_abi::kBufferTypeDepth, r_ext, geom_lc);
    add_tag(1, sl_abi::kBufferTypeMotionVectors, r_ext, geom_lc);
    add_tag(2, run_scaling_first ? sl_abi::kBufferTypeScalingInputColor : sl_abi::kBufferTypeUpliftInputColor, r_ext);
    add_tag(3, run_scaling_first ? sl_abi::kBufferTypeScalingOutputColor : sl_abi::kBufferTypeUpliftOutputColor, d_ext);
    if (want_rr) {
        add_tag(4, sl_abi::kBufferTypeNormalRoughness, r_ext);
        add_tag(5, sl_abi::kBufferTypeAlbedo, r_ext);
        add_tag(6, sl_abi::kBufferTypeSpecularAlbedo, r_ext);
        add_tag(7, sl_abi::kBufferTypeSpecularHitDistance, r_ext);
        // NOTE: Do NOT double-tag kBufferTypeLinearDepth alongside kBufferTypeDepth:
        // sl.dlss_d discards HW depth when LinearDepth is tagged, and our HW depth [0,1]
        // matches cameraViewToClip/clipToPrevClip with depthInverted=eFalse.
    }
    add_tag(8, sl_abi::kBufferTypeBiasCurrentColorHint, r_ext);
    add_tag(9, sl_abi::kBufferTypeTransparencyHint, r_ext);
    // NOTE: kBufferTypeHUDLessColor is tagged AFTER post-upscaler tonemap via tag_hudless_for_present()
    // so DLSS-G always receives the finalized current-frame display-resolution image.

    const auto tag_res = (use_frame_based_tagging_ && fn_set_tag_for_frame_)
        ? reinterpret_cast<sl_abi::PfnSlSetTagForFrame>(fn_set_tag_for_frame_)(*tok, vp, tags.data(), static_cast<uint32_t>(tags.size()), in.native_cmd_list)
        : reinterpret_cast<sl_abi::PfnSlSetTag>(fn_set_tag_)(vp, tags.data(), static_cast<uint32_t>(tags.size()), in.native_cmd_list);
    if (tag_res != sl_abi::Result::eOk) return false;

    auto p_eval = reinterpret_cast<sl_abi::PfnSlEvaluateFeature>(fn_evaluate_feature_);
    const sl_abi::BaseStructure* eval_in[1] = {&vp};
    const f32 pre_exp = std::clamp(in.pre_exposure, 1e-4f, 65536.0f);
    const auto hdr_b = in.is_hdr_input ? sl_abi::Boolean::eTrue : sl_abi::Boolean::eFalse;
    const sl_abi::DLSSMode dlss_mode =
        (rw == dw && rh == dh) ? sl_abi::DLSSMode::eDLAA : to_sl_dlss_mode(cfg.upscaler_quality);
    bool executed = false;

    if (want_rr) {
        sl_abi::DLSSDOptions o{};
        o.mode = dlss_mode; o.outputWidth = dw; o.outputHeight = dh;
        o.preExposure = pre_exp; o.colorBuffersHDR = hdr_b;
        // Latest NVIDIA Transformer Ray Reconstruction model (DLSSDPreset::ePresetF = 6)
        o.dlaaPreset = 6u; o.qualityPreset = 6u; o.balancedPreset = 6u;
        o.performancePreset = 6u; o.ultraPerformancePreset = 6u; o.ultraQualityPreset = 6u;
        o.worldToCameraView = to_sl_matrix(in.view);
        // Populate exact rigid cameraViewToWorld so DLSS-RR normal reprojection & temporal stability work!
        math::Mat4 cam_to_world{};
        cam_to_world.at(0, 0) = in.camera_right.x; cam_to_world.at(0, 1) = in.camera_right.y; cam_to_world.at(0, 2) = in.camera_right.z;
        cam_to_world.at(1, 0) = in.camera_up.x;    cam_to_world.at(1, 1) = in.camera_up.y;    cam_to_world.at(1, 2) = in.camera_up.z;
        cam_to_world.at(2, 0) = -in.camera_fwd.x;  cam_to_world.at(2, 1) = -in.camera_fwd.y;  cam_to_world.at(2, 2) = -in.camera_fwd.z;
        cam_to_world.at(3, 0) = in.camera_pos.x;   cam_to_world.at(3, 1) = in.camera_pos.y;   cam_to_world.at(3, 2) = in.camera_pos.z;
        cam_to_world.at(3, 3) = 1.0f;
        o.cameraViewToWorld = to_sl_matrix(cam_to_world);
        if (reinterpret_cast<sl_abi::PfnSlDLSSDSetOptions>(fn_dlssd_set_options_)(vp, o) == sl_abi::Result::eOk &&
            p_eval(sl_abi::kFeatureDLSS_RR, *tok, eval_in, 1u, in.native_cmd_list) == sl_abi::Result::eOk) {
            last_dlss_rr_executed_ = true;
            executed = true;
        }
    } else if (want_sr) {
        sl_abi::DLSSOptions o{};
        o.mode = dlss_mode; o.outputWidth = dw; o.outputHeight = dh;
        o.preExposure = pre_exp; o.colorBuffersHDR = hdr_b;
        if (reinterpret_cast<sl_abi::PfnSlDLSSSetOptions>(fn_dlss_set_options_)(vp, o) == sl_abi::Result::eOk &&
            p_eval(sl_abi::kFeatureDLSS, *tok, eval_in, 1u, in.native_cmd_list) == sl_abi::Result::eOk) {
            last_dlss_sr_executed_ = true;
            executed = true;
        }
    }

    if (want_nr && (!run_scaling_first || last_dlss_rr_executed_ || last_dlss_sr_executed_)) {
        sl_abi::DLSSNROptions o{};
        o.mode = sl_abi::DLSSNRMode::eOn;
        o.intensity = std::clamp(nr_config_.intensity, 0.0f, 8.0f);
        o.localToneStrength = std::clamp(nr_config_.local_tone_strength, 0.0f, 8.0f);
        o.localStructureStrength = std::clamp(nr_config_.local_structure_strength, 0.0f, 8.0f);
        o.globalToneStrength = std::clamp(nr_config_.global_tone_strength, 0.0f, 8.0f);
        o.style = std::min<u32>(nr_config_.style, 2u);
        o.preset = std::min<u32>(nr_config_.preset, 2u);
        o.useAutoMask = nr_config_.use_auto_mask;
        o.skinStructureStrength = std::clamp(nr_config_.skin_structure_strength, 0.0f, 8.0f);

        bool nr_tags_ok = true;
        if (run_scaling_first) {
            const sl_abi::ResourceTag nr_tags[2] = {
                sl_abi::ResourceTag(&res[3], sl_abi::kBufferTypeUpliftInputColor, sl_abi::ResourceLifecycle::eValidUntilEvaluate, &d_ext),
                sl_abi::ResourceTag(&res[3], sl_abi::kBufferTypeUpliftOutputColor, sl_abi::ResourceLifecycle::eValidUntilEvaluate, &d_ext)
            };
            const auto nr_tag_res = (use_frame_based_tagging_ && fn_set_tag_for_frame_)
                ? reinterpret_cast<sl_abi::PfnSlSetTagForFrame>(fn_set_tag_for_frame_)(*tok, vp, nr_tags, 2u, in.native_cmd_list)
                : reinterpret_cast<sl_abi::PfnSlSetTag>(fn_set_tag_)(vp, nr_tags, 2u, in.native_cmd_list);
            nr_tags_ok = (nr_tag_res == sl_abi::Result::eOk);
            o.performanceMode = 6u; // eDLAA
        } else {
            o.performanceMode = static_cast<uint32_t>(dlss_mode);
        }

        if (nr_tags_ok &&
            reinterpret_cast<sl_abi::PfnSlDLSSNRSetOptions>(fn_dlss_nr_set_options_)(vp, o) == sl_abi::Result::eOk &&
            p_eval(sl_abi::kFeatureDLSS_NR, *tok, eval_in, 1u, in.native_cmd_list) == sl_abi::Result::eOk) {
            last_dlss_nr_executed_ = true;
            executed = true;
        }
    }

    if (want_fg) {
        const u64 fg_key = (static_cast<u64>(dw) << 48u) ^ (static_cast<u64>(dh) << 32u) ^
                           (static_cast<u64>(rw) << 16u) ^ static_cast<u64>(rh) ^ 0x47u;
        if (last_fg_options_key_ == fg_key) {
            last_dlss_g_executed_ = true;
            executed = true;
        } else {
            sl_abi::DLSSGOptions fg{};
            fg.mode = sl_abi::DLSSGMode::eOn; fg.numFramesToGenerate = 1u; fg.numBackBuffers = 3u;
            fg.colorWidth = dw; fg.colorHeight = dh; fg.mvecDepthWidth = rw; fg.mvecDepthHeight = rh;
            fg.colorBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
            fg.mvecBufferFormat = DXGI_FORMAT_R16G16_FLOAT;
            fg.depthBufferFormat = DXGI_FORMAT_R32_TYPELESS;
            fg.hudLessBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
            if (reinterpret_cast<sl_abi::PfnSlDLSSGSetOptions>(fn_dlssg_set_options_)(vp, fg) == sl_abi::Result::eOk) {
                last_fg_options_key_ = fg_key;
                last_dlss_g_executed_ = true;
                executed = true;
            }
        }
    } else if (last_fg_options_key_ != 0u && fn_dlssg_set_options_ && swapchain_upgraded_) {
        (void)reinterpret_cast<sl_abi::PfnSlDLSSGSetOptions>(fn_dlssg_set_options_)(vp, sl_abi::DLSSGOptions{});
        last_fg_options_key_ = 0u;
    }

    if (executed) {
        resources_allocated_ = true;
    } else if (eval_fail_log_count_ < 5u) {
        ++eval_fail_log_count_;
        core::log_warn("RHI/Streamline", "Streamline feature evaluation returned non-OK status.");
    }
    return executed;
}

void StreamlineAdapter::tag_hudless_for_present(
    void* native_cmd_list,
    void* hudless_color,
    Extent2D display_extent,
    u32 frame_index
) {
    if (!sl_initialized_ || !last_dlss_g_executed_ || !native_cmd_list || !hudless_color || !fn_get_new_frame_token_) {
        return;
    }
    sl_abi::FrameToken* tok = nullptr;
    const uint32_t frame_idx = frame_index;
    if (reinterpret_cast<sl_abi::PfnSlGetNewFrameToken>(fn_get_new_frame_token_)(tok, &frame_idx) != sl_abi::Result::eOk || !tok) {
        return;
    }
    const uint32_t srv_st = (active_backend_ == BackendType::DirectX12) ? sl_abi::kDx12StateNonPixelSrv : 0u;
    sl_abi::Resource hudless_res(sl_abi::ResourceType::eTex2d, hudless_color, srv_st);
    const sl_abi::Extent d_ext{0u, 0u, std::max<u32>(display_extent.width, 1u), std::max<u32>(display_extent.height, 1u)};
    const sl_abi::ResourceTag hudless_tag(
        &hudless_res, sl_abi::kBufferTypeHUDLessColor, sl_abi::ResourceLifecycle::eValidUntilPresent, &d_ext
    );
    const sl_abi::ViewportHandle vp(0u);
    if (use_frame_based_tagging_ && fn_set_tag_for_frame_) {
        (void)reinterpret_cast<sl_abi::PfnSlSetTagForFrame>(fn_set_tag_for_frame_)(*tok, vp, &hudless_tag, 1u, native_cmd_list);
    } else if (fn_set_tag_) {
        (void)reinterpret_cast<sl_abi::PfnSlSetTag>(fn_set_tag_)(vp, &hudless_tag, 1u, native_cmd_list);
    }
}

void StreamlineAdapter::free_viewport_resources() {
    if (!sl_initialized_ || !resources_allocated_) return;
    const sl_abi::ViewportHandle vp(0u);
    if (fn_dlssd_set_options_) (void)reinterpret_cast<sl_abi::PfnSlDLSSDSetOptions>(fn_dlssd_set_options_)(vp, sl_abi::DLSSDOptions{});
    if (fn_dlss_set_options_)  (void)reinterpret_cast<sl_abi::PfnSlDLSSSetOptions>(fn_dlss_set_options_)(vp, sl_abi::DLSSOptions{});
    if (fn_dlssg_set_options_ && swapchain_upgraded_) (void)reinterpret_cast<sl_abi::PfnSlDLSSGSetOptions>(fn_dlssg_set_options_)(vp, sl_abi::DLSSGOptions{});
    if (fn_dlss_nr_set_options_) (void)reinterpret_cast<sl_abi::PfnSlDLSSNRSetOptions>(fn_dlss_nr_set_options_)(vp, sl_abi::DLSSNROptions{});
    if (fn_free_resources_) {
        auto p_free = reinterpret_cast<sl_abi::PfnSlFreeResources>(fn_free_resources_);
        (void)p_free(sl_abi::kFeatureDLSS_RR, vp);
        (void)p_free(sl_abi::kFeatureDLSS, vp);
        (void)p_free(sl_abi::kFeatureDLSS_G, vp);
        if (has_dlss_nr_plugin_) (void)p_free(sl_abi::kFeatureDLSS_NR, vp);
    }
    resources_allocated_ = false;
    last_fg_options_key_ = 0u;
}

void StreamlineAdapter::shutdown() {
    free_viewport_resources();
    if (sl_initialized_ && fn_shutdown_) (void)reinterpret_cast<sl_abi::PfnSlShutdown>(fn_shutdown_)();
    sl_initialized_ = sl_common_v214_ok_ = has_dlss_nr_plugin_ = use_frame_based_tagging_ = resources_allocated_ = swapchain_upgraded_ = false;
    last_dlss_rr_executed_ = last_dlss_sr_executed_ = last_dlss_nr_executed_ = last_dlss_g_executed_ = false;
    last_fg_options_key_ = 0u;
    eval_fail_log_count_ = 0u;
    last_reflex_mode_ = LowLatencyMode::Off;
    active_backend_ = BackendType::Null;
    reset_function_pointers();
    if (sl_module_) { FreeLibrary(static_cast<HMODULE>(sl_module_)); sl_module_ = nullptr; }
    caps_.loaded = caps_.super_resolution = caps_.ray_reconstruction = caps_.frame_generation = false;
    caps_.low_latency = caps_.neural_rendering = caps_.supports_dx12 = caps_.supports_vulkan = false;
}

#else

StreamlineAdapter::~StreamlineAdapter() { shutdown(); }
void StreamlineAdapter::reset_function_pointers() noexcept {}
bool StreamlineAdapter::load_and_init_core(BackendType) { return false; }
void StreamlineAdapter::probe_supported_features(const void*, u32, void*) {}
bool StreamlineAdapter::preload_for_vulkan(StreamlineVulkanRequirements& out) { out = {}; caps_.status_label = "WINDOWS ONLY"; return false; }
bool StreamlineAdapter::attach_vulkan_device(const StreamlineVulkanBindings&, const void*) { caps_.status_label = "WINDOWS ONLY"; return false; }
bool StreamlineAdapter::initialize(BackendType, void*, void*) { caps_.status_label = "WINDOWS ONLY"; return false; }
bool StreamlineAdapter::upgrade_swapchain(void**) { return false; }
bool StreamlineAdapter::apply_low_latency(LowLatencyMode, u32) { return false; }
void StreamlineAdapter::set_pcl_marker(u32, u32) {}
bool StreamlineAdapter::evaluate(const RayTracingConfig&, const AdapterFrameInputs&) { return false; }
void StreamlineAdapter::tag_hudless_for_present(void*, void*, Extent2D, u32) {}
void StreamlineAdapter::free_viewport_resources() {}
void StreamlineAdapter::shutdown() { sl_initialized_ = sl_common_v214_ok_ = false; caps_ = {}; caps_.status_label = "WINDOWS ONLY"; }

#endif

} // namespace gsr::rhi::upscalers
