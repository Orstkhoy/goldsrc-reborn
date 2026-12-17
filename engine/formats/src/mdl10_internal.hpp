#pragma once
#include "gsr/formats/mdl10.hpp"
#include "gsr/core/math.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
namespace gsr::formats::mdl_detail {

constexpr u32 kMdlSeqMagicIdsq              = 0x51534449u; // 'I','D','S','Q' little-endian
constexpr std::size_t kMdlHeaderMinSize     = 212;
constexpr std::size_t kStudioBoneSize       = 112;
constexpr std::size_t kStudioBoneCtrlSize   = 24;
constexpr std::size_t kStudioHitboxSize     = 32;
constexpr std::size_t kStudioSeqDescSize    = 176;
constexpr std::size_t kStudioEventSize      = 76;
constexpr std::size_t kStudioTextureSize    = 80;
constexpr std::size_t kStudioBodypartSize   = 76;
constexpr std::size_t kStudioAttachmentSize = 88;
constexpr std::size_t kStudioModelSize      = 112;
constexpr std::size_t kStudioMeshSize       = 20;
constexpr i32 kMaxMdlBones                  = 256;
constexpr i32 kMaxMdlBoneControllers        = 32;
constexpr i32 kMaxMdlHitboxes               = 256;
constexpr i32 kMaxMdlAttachments            = 64;
constexpr i32 kMaxMdlSeqs                   = 512;
constexpr i32 kMaxMdlSeqEvents              = 64;
constexpr i32 kMaxMdlTextures               = 256;
constexpr i32 kMaxMdlSkinRefs               = 4096;
constexpr i32 kMaxMdlSkinFamilies           = 256;
constexpr i32 kMaxMdlBodyparts              = 64;
constexpr i32 kMaxMdlSubmodelsPerPart       = 64;
constexpr i32 kMaxMdlMeshes                 = 128;
constexpr std::size_t kMaxMdlTotalPoses     = 2500000u;
constexpr std::size_t kMaxMdlVertices       = 500000u;
constexpr std::size_t kMaxMdlIndices        = 1500000u;
constexpr std::size_t kMaxMdlTextureBytes   = 64u * 1024u * 1024u;

inline bool table_in_bounds(std::size_t buf_size, i32 offset, i32 count, std::size_t elem_size) noexcept {
    if (offset < 0 || count < 0 || elem_size == 0) {
        return false;
    }
    const std::size_t uofs = static_cast<std::size_t>(offset);
    const std::size_t ucnt = static_cast<std::size_t>(count);
    return uofs <= buf_size && ucnt <= (buf_size - uofs) / elem_size;
}

template <typename T>
T read_le(const u8* ptr) noexcept {
    T v{};
    std::memcpy(&v, ptr, sizeof(T));
    return v;
}

inline f32 sanitize_f32(f32 v, f32 fallback = 0.0f) noexcept {
    return std::isfinite(v) ? v : fallback;
}

inline Vec3 sanitize_vec3(Vec3 v, Vec3 fallback = {}) noexcept {
    return (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)) ? v : fallback;
}

inline Vec3 lerp_vec3(Vec3 a, Vec3 b, f32 t) noexcept {
    return sanitize_vec3({
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t
    });
}

inline Vec3 goldsrc_to_yup(Vec3 g) noexcept {
    return {g.x, g.z, -g.y};
}

inline std::string read_fixed_cstr(const u8* raw, std::size_t max_len) {
    const char* p = reinterpret_cast<const char*>(raw);
    std::size_t len = 0;
    while (len < max_len && p[len] != '\0') {
        ++len;
    }
    return std::string(p, len);
}

inline char ascii_lower(char c) noexcept {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

inline std::string_view trim_bone_name(std::string_view s) noexcept {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\0')) {
        s.remove_suffix(1);
    }
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    return s;
}

inline bool iequals_ascii(std::string_view a, std::string_view b) noexcept {
    a = trim_bone_name(a);
    b = trim_bone_name(b);
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (ascii_lower(a[i]) != ascii_lower(b[i])) {
            return false;
        }
    }
    return true;
}

inline bool icontains_ascii(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty() || needle.size() > haystack.size()) {
        return false;
    }
    const std::size_t limit = haystack.size() - needle.size();
    for (std::size_t i = 0; i <= limit; ++i) {
        bool match = true;
        for (std::size_t j = 0; j < needle.size(); ++j) {
            if (ascii_lower(haystack[i + j]) != ascii_lower(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

} // namespace gsr::formats::mdl_detail
