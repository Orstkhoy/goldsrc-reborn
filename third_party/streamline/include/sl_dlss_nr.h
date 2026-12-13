#pragma once

#include <cstddef>
#include <cstdint>

#include "sl_core_types.h"

namespace sl
{

enum class DLSSNRMode : uint32_t
{
    eOff = 0,
    eOn  = 1,
    eCount
};

enum class DLSSNRStyle : uint32_t
{
    eBalanced  = 0,
    eSharp     = 1,
    eCinematic = 2,
    eCount
};

enum class DLSSNRPreset : uint32_t
{
    eDefault = 0,
    ePresetA = 1,
    ePresetB = 2,
    eCount
};

// Matches sl::DLSSMode performance mode values accepted by sl.dlss_nr.dll.
enum class DLSSNRPerformanceMode : uint32_t
{
    eMaxPerformance   = 1,
    eBalanced         = 2,
    eMaxQuality       = 3,
    eUltraPerformance = 4,
    eDLAA             = 6
};

//! DLSS 5 (3D-Guided Neural Rendering / kFeatureDLSS_NR) viewport options
//!
//! {29DFDFE0-273A-4E72-B492-2DC823D5B1AD}
SL_STRUCT_BEGIN(DLSSNROptions, StructType({ 0x29dfdfe0, 0x273a, 0x4e72, { 0xb4, 0x92, 0x2d, 0xc8, 0x23, 0xd5, 0xb1, 0xad } }), kStructVersion3)
    //! V1: Enable/disable DLSS-NR and strength sliders
    DLSSNRMode mode = DLSSNRMode::eOff;
    float intensity = 1.0f;
    float localToneStrength = 1.0f;
    float localStructureStrength = 1.0f;
    float globalToneStrength = 1.0f;

    //! V2: Style, preset, auto-mask, and skin structure control
    DLSSNRStyle style = DLSSNRStyle::eBalanced;
    DLSSNRPreset preset = DLSSNRPreset::eDefault;
    bool useAutoMask = false;
    float skinStructureStrength = 1.0f;

    //! V3: Performance / scaling mode (default eMaxQuality = 3, eDLAA = 6)
    DLSSNRPerformanceMode performanceMode = DLSSNRPerformanceMode::eMaxQuality;
SL_STRUCT_END()

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
static_assert(offsetof(DLSSNROptions, mode) == 0x20, "DLSSNROptions::mode ABI offset mismatch");
static_assert(offsetof(DLSSNROptions, intensity) == 0x24, "DLSSNROptions::intensity ABI offset mismatch");
static_assert(offsetof(DLSSNROptions, localToneStrength) == 0x28, "DLSSNROptions::localToneStrength ABI offset mismatch");
static_assert(offsetof(DLSSNROptions, localStructureStrength) == 0x2C, "DLSSNROptions::localStructureStrength ABI offset mismatch");
static_assert(offsetof(DLSSNROptions, globalToneStrength) == 0x30, "DLSSNROptions::globalToneStrength ABI offset mismatch");
static_assert(offsetof(DLSSNROptions, style) == 0x34, "DLSSNROptions::style ABI offset mismatch");
static_assert(offsetof(DLSSNROptions, preset) == 0x38, "DLSSNROptions::preset ABI offset mismatch");
static_assert(offsetof(DLSSNROptions, useAutoMask) == 0x3C, "DLSSNROptions::useAutoMask ABI offset mismatch");
static_assert(offsetof(DLSSNROptions, skinStructureStrength) == 0x40, "DLSSNROptions::skinStructureStrength ABI offset mismatch");
static_assert(offsetof(DLSSNROptions, performanceMode) == 0x44, "DLSSNROptions::performanceMode ABI offset mismatch");
static_assert(sizeof(DLSSNROptions) == 0x48, "DLSSNROptions ABI size mismatch");
#endif

} // namespace sl

using PFun_slDLSSNRSetOptions = sl::Result(const sl::ViewportHandle& viewport, const sl::DLSSNROptions& options);
