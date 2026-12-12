#pragma once

#include "gsr/core/types.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::net {

// Compact, bounds-checked little-endian binary serializer with GoldSrc coord/angle quantization.
class BitWriter {
public:
    explicit BitWriter(std::size_t reserve_bytes = 256) { buf_.reserve(reserve_bytes); }

    void write_u8(u8 v) { buf_.push_back(v); }

    void write_u16(u16 v) {
        buf_.push_back(static_cast<u8>(v & 0xFFu));
        buf_.push_back(static_cast<u8>((v >> 8u) & 0xFFu));
    }

    void write_i16(i16 v) { write_u16(static_cast<u16>(v)); }

    void write_u32(u32 v) {
        buf_.push_back(static_cast<u8>(v & 0xFFu));
        buf_.push_back(static_cast<u8>((v >> 8u) & 0xFFu));
        buf_.push_back(static_cast<u8>((v >> 16u) & 0xFFu));
        buf_.push_back(static_cast<u8>((v >> 24u) & 0xFFu));
    }

    void write_i32(i32 v) { write_u32(static_cast<u32>(v)); }

    void write_f32(f32 v) {
        u32 bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        write_u32(bits);
    }

    // Quantized GoldSrc world coordinate (1/8 unit resolution, range +/- 4095.875)
    void write_coord(f32 v) {
        if (!std::isfinite(v)) v = 0.0f;
        const f32 clamped = std::clamp(v * 8.0f, -32767.0f, 32767.0f);
        write_i16(static_cast<i16>(std::lround(clamped)));
    }

    void write_vec3_coord(Vec3 v) {
        write_coord(v.x);
        write_coord(v.y);
        write_coord(v.z);
    }

    // Quantized radian angle in [-pi, +pi] -> 16-bit signed
    void write_angle16(f32 rad) {
        if (!std::isfinite(rad)) rad = 0.0f;
        constexpr f32 kScale = 32767.0f / 3.14159265358979323846f;
        const f32 wrapped = std::remainder(rad, 6.28318530717958647692f);
        write_i16(static_cast<i16>(std::clamp(std::lround(wrapped * kScale), -32767l, 32767l)));
    }

    void write_string(std::string_view s, std::size_t max_len = 255) {
        const std::size_t capped_max = std::min<std::size_t>(max_len, 255u);
        const std::size_t n = std::min(s.size(), capped_max);
        write_u8(static_cast<u8>(n));
        for (std::size_t i = 0; i < n; ++i) {
            buf_.push_back(static_cast<u8>(s[i]));
        }
    }

    void write_cstr(std::string_view s) {
        for (char c : s) buf_.push_back(static_cast<u8>(c));
        buf_.push_back(0u);
    }

    void write_bytes(std::span<const u8> data) {
        buf_.insert(buf_.end(), data.begin(), data.end());
    }

    [[nodiscard]] const std::vector<u8>& data() const noexcept { return buf_; }
    [[nodiscard]] std::span<const u8> span() const noexcept { return buf_; }
    [[nodiscard]] std::size_t size() const noexcept { return buf_.size(); }
    void clear() noexcept { buf_.clear(); }

private:
    std::vector<u8> buf_;
};

class BitReader {
public:
    explicit BitReader(std::span<const u8> data) noexcept : data_(data) {}

    [[nodiscard]] bool ok() const noexcept { return !overflow_; }
    [[nodiscard]] std::size_t remaining() const noexcept {
        return (pos_ <= data_.size()) ? (data_.size() - pos_) : 0u;
    }
    [[nodiscard]] std::size_t position() const noexcept { return pos_; }

    u8 read_u8() noexcept {
        if (remaining() < 1u) { overflow_ = true; return 0u; }
        return data_[pos_++];
    }

    u16 read_u16() noexcept {
        if (remaining() < 2u) { overflow_ = true; return 0u; }
        const u16 v = static_cast<u16>(data_[pos_]) |
                      (static_cast<u16>(data_[pos_ + 1]) << 8u);
        pos_ += 2u;
        return v;
    }

    i16 read_i16() noexcept { return static_cast<i16>(read_u16()); }

    u32 read_u32() noexcept {
        if (remaining() < 4u) { overflow_ = true; return 0u; }
        const u32 v = static_cast<u32>(data_[pos_]) |
                      (static_cast<u32>(data_[pos_ + 1]) << 8u) |
                      (static_cast<u32>(data_[pos_ + 2]) << 16u) |
                      (static_cast<u32>(data_[pos_ + 3]) << 24u);
        pos_ += 4u;
        return v;
    }

    i32 read_i32() noexcept { return static_cast<i32>(read_u32()); }

    f32 read_f32() noexcept {
        const u32 bits = read_u32();
        f32 v = 0.0f;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }

    f32 read_coord() noexcept {
        return static_cast<f32>(read_i16()) * 0.125f;
    }

    Vec3 read_vec3_coord() noexcept {
        const f32 x = read_coord();
        const f32 y = read_coord();
        const f32 z = read_coord();
        return {x, y, z};
    }

    f32 read_angle16() noexcept {
        constexpr f32 kInvScale = 3.14159265358979323846f / 32767.0f;
        return static_cast<f32>(read_i16()) * kInvScale;
    }

    std::string read_string() {
        const u8 n = read_u8();
        if (overflow_ || remaining() < n) {
            overflow_ = true;
            return {};
        }
        std::string s(reinterpret_cast<const char*>(data_.data() + pos_), n);
        pos_ += n;
        return s;
    }

    std::string read_cstr() {
        std::string out;
        while (pos_ < data_.size()) {
            const u8 c = data_[pos_++];
            if (c == 0u) return out;
            out.push_back(static_cast<char>(c));
        }
        overflow_ = true;
        return out;
    }

    std::span<const u8> read_bytes(std::size_t n) noexcept {
        if (remaining() < n) {
            overflow_ = true;
            return {};
        }
        const auto s = data_.subspan(pos_, n);
        pos_ += n;
        return s;
    }

private:
    std::span<const u8> data_;
    std::size_t pos_ = 0;
    bool overflow_ = false;
};

} // namespace gsr::net
