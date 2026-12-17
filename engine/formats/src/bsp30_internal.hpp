#pragma once
#include "gsr/formats/bsp30.hpp"
#include "gsr/core/math.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::formats::bsp_detail {

template <typename T>
inline T read_le(const u8* ptr) noexcept {
    T val{};
    std::memcpy(&val, ptr, sizeof(T));
    return val;
}

inline Vec3 goldsrc_to_yup(Vec3 g) noexcept { return {g.x, g.z, -g.y}; }
inline Vec3 yup_to_goldsrc(Vec3 y) noexcept { return {y.x, -y.z, y.y}; }

void write_padded_lightmap_block(
    std::vector<u8>& atlas_rgba8,
    u32 atlas_width,
    u32 atlas_height,
    u32 interior_x,
    u32 interior_y,
    u32 block_w,
    u32 block_h,
    const u8* rgb_src
) noexcept;

inline constexpr std::size_t kBspPlaneDiskSize   = 20;
inline constexpr std::size_t kBspNodeDiskSize    = 24;
inline constexpr std::size_t kBspTexInfoDiskSize = 40;
inline constexpr std::size_t kBspFaceDiskSize    = 20;
inline constexpr std::size_t kBspLeafDiskSize    = 28;
inline constexpr std::size_t kBspEdgeDiskSize    = 4;
inline constexpr std::size_t kBspModelDiskSize   = 64;

struct BspPlane {
    Vec3 normal{};
    f32 dist = 0.0f;
    i32 type = 0;
};

struct BspTexInfo {
    f32 s_vec[4]{};
    f32 t_vec[4]{};
    i32 miptex = 0;
    i32 flags = 0;
};

struct BspFace {
    u16 planenum = 0;
    i16 side = 0;
    i32 firstedge = 0;
    i16 numedges = 0;
    i16 texinfo = 0;
    u8 styles[4]{};
    i32 lightofs = -1;
};

struct BspEdge {
    u16 v0 = 0;
    u16 v1 = 0;
};

struct BspModel {
    Vec3 mins{};
    Vec3 maxs{};
    Vec3 origin{};
    i32 headnode0 = 0;
    i32 visleafs = 0;
    i32 firstface = 0;
    i32 numfaces = 0;
};

struct ParsedEntity {
    std::unordered_map<std::string, std::string> kv;
};


std::vector<ParsedEntity> parse_entity_lump(std::string_view text);
f32 sanitize_f32(f32 v, f32 fallback = 0.0f) noexcept;
Vec3 sanitize_vec3(Vec3 v, Vec3 fallback = {}) noexcept;
bool parse_strict_u32(std::string_view sv, u32& out) noexcept;
bool parse_c_f32(std::string_view sv, f32& out) noexcept;
bool parse_c_i32(std::string_view sv, i32& out) noexcept;
bool parse_vec3_string(std::string_view s, Vec3& out) noexcept;
bool is_invisible_tool_texture(const std::string& lower_name);
bool is_sky_texture(const std::string& lower_name);
bool is_liquid_texture(const std::string& lower_name);
u32 hash_face_tile_seed(Vec3 center_goldsrc, std::size_t face_idx) noexcept;
DecodedTexture make_fallback_texture(const std::string& name, u32 width, u32 height);

class LightmapAtlasPacker {
public:
    static constexpr u32 kMaxHeight = 4096u;

    LightmapAtlasPacker(u32 width, u32 initial_height)
        : width_(width),
          height_(initial_height),
          rgba_(static_cast<std::size_t>(width) * initial_height * 4u, 0u) {
        // Reserve top-left 6x6 pure white block (0..5, 0..5) for unlit maps & special/additive faces,
        // and 6x6 pure black block (6..11, 0..5) for shadowed lightofs<0 faces in lit BSPs (#33).
        for (u32 y = 0; y < 6u && y < height_; ++y) {
            for (u32 x = 0; x < 6u && x < width_; ++x) {
                const std::size_t idx = (static_cast<std::size_t>(y) * width_ + x) * 4u;
                rgba_[idx + 0] = 255u;
                rgba_[idx + 1] = 255u;
                rgba_[idx + 2] = 255u;
                rgba_[idx + 3] = 255u;
            }
            for (u32 x = 6u; x < 12u && x < width_; ++x) {
                const std::size_t idx = (static_cast<std::size_t>(y) * width_ + x) * 4u;
                rgba_[idx + 0] = 0u;
                rgba_[idx + 1] = 0u;
                rgba_[idx + 2] = 0u;
                rgba_[idx + 3] = 255u;
            }
        }
        cursor_x_ = 12u;
        cursor_y_ = 0u;
        shelf_h_ = 6u;
    }

    bool allocate_and_write(u32 block_w, u32 block_h, const u8* rgb_src, u32& out_x, u32& out_y) {
        if (block_w == 0u || block_h == 0u || rgb_src == nullptr) {
            return false;
        }
        // Add 1px clamped border around each lightmap block to prevent bilinear atlas bleeding.
        const u32 padded_w = block_w + 2u;
        const u32 padded_h = block_h + 2u;
        if (padded_w > width_) {
            return false;
        }

        if (cursor_x_ + padded_w > width_) {
            cursor_x_ = 0u;
            cursor_y_ += shelf_h_;
            shelf_h_ = 0u;
        }
        while (cursor_y_ + padded_h > height_) {
            if (height_ >= kMaxHeight) {
                return false;
            }
            const u32 next_h = std::min(height_ * 2u, kMaxHeight);
            rgba_.resize(static_cast<std::size_t>(width_) * next_h * 4u, 0u);
            height_ = next_h;
        }

        const u32 px = cursor_x_;
        const u32 py = cursor_y_;
        cursor_x_ += padded_w;
        shelf_h_ = std::max(shelf_h_, padded_h);

        out_x = px + 1u;
        out_y = py + 1u;
        write_padded_lightmap_block(rgba_, width_, height_, out_x, out_y, block_w, block_h, rgb_src);
        return true;
    }

    [[nodiscard]] u32 width() const noexcept { return width_; }
    [[nodiscard]] u32 height() const noexcept { return height_; }
    [[nodiscard]] std::vector<u8> take_rgba8() noexcept { return std::move(rgba_); }

private:
    u32 width_ = 0;
    u32 height_ = 0;
    u32 cursor_x_ = 0;
    u32 cursor_y_ = 0;
    u32 shelf_h_ = 0;
    std::vector<u8> rgba_;
};


} // namespace gsr::formats::bsp_detail
