// SPDX-License-Identifier: GPL-2.0-or-later
// Bounded pixel readback statistics, format conversion, and sample scheduling (tests/pixel_diag_tests.cpp).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace DcpPixelDiag {

enum class Stage : std::uint8_t {
    GuestColorAttachment = 0,
    VideoOutSource = 1,
    PostProcessOutput = 2,
    SwapchainPrePresent = 3,
    Count = 4,
};

inline constexpr std::size_t kStageCount = static_cast<std::size_t>(Stage::Count);
inline constexpr std::array<std::uint32_t, 4> kSampleSeconds = {1u, 5u, 15u, 30u};
inline constexpr std::uint32_t kMaxPngs = 16u;
inline constexpr const char* kEnableVariable = "DCP_PIXEL_DIAG";

// Off unless asked for on every platform: each sample stalls the GPU and may write PNGs.
inline constexpr bool EnabledByValue(const char* value) noexcept {
    return value != nullptr && value[0] == '1';
}

inline constexpr const char* StageName(Stage stage) noexcept {
    switch (stage) {
    case Stage::GuestColorAttachment:
        return "guest_rt";
    case Stage::VideoOutSource:
        return "videoout_src";
    case Stage::PostProcessOutput:
        return "post_process";
    case Stage::SwapchainPrePresent:
        return "swapchain_final";
    case Stage::Count:
        break;
    }
    return "unknown";
}

enum class PixelFormat : std::uint8_t {
    Unknown = 0,
    R8G8B8A8Unorm,
    R8G8B8A8Srgb,
    B8G8R8A8Unorm,
    B8G8R8A8Srgb,
    A2B10G10R10Unorm,
    A2R10G10B10Unorm,
    R16G16B16A16Sfloat,
};

inline constexpr std::uint32_t BytesPerPixel(PixelFormat fmt) noexcept {
    switch (fmt) {
    case PixelFormat::R8G8B8A8Unorm:
    case PixelFormat::R8G8B8A8Srgb:
    case PixelFormat::B8G8R8A8Unorm:
    case PixelFormat::B8G8R8A8Srgb:
    case PixelFormat::A2B10G10R10Unorm:
    case PixelFormat::A2R10G10B10Unorm:
        return 4u;
    case PixelFormat::R16G16B16A16Sfloat:
        return 8u;
    case PixelFormat::Unknown:
        break;
    }
    return 0u;
}

inline constexpr const char* FormatName(PixelFormat fmt) noexcept {
    switch (fmt) {
    case PixelFormat::R8G8B8A8Unorm:
        return "R8G8B8A8Unorm";
    case PixelFormat::R8G8B8A8Srgb:
        return "R8G8B8A8Srgb";
    case PixelFormat::B8G8R8A8Unorm:
        return "B8G8R8A8Unorm";
    case PixelFormat::B8G8R8A8Srgb:
        return "B8G8R8A8Srgb";
    case PixelFormat::A2B10G10R10Unorm:
        return "A2B10G10R10Unorm";
    case PixelFormat::A2R10G10B10Unorm:
        return "A2R10G10B10Unorm";
    case PixelFormat::R16G16B16A16Sfloat:
        return "R16G16B16A16Sfloat";
    case PixelFormat::Unknown:
        break;
    }
    return "Unknown";
}

inline float HalfToFloat(std::uint16_t h) noexcept {
    const std::uint32_t sign = (std::uint32_t(h & 0x8000u)) << 16;
    const std::uint32_t exp = (h >> 10) & 0x1Fu;
    const std::uint32_t mant = h & 0x03FFu;
    std::uint32_t bits = 0;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            int shift = 0;
            std::uint32_t m = mant;
            while ((m & 0x0400u) == 0) {
                m <<= 1;
                --shift;
            }
            bits = sign | (std::uint32_t(127 - 14 + shift) << 23) | ((m & 0x03FFu) << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + (127 - 15)) << 23) | (mant << 13);
    }
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

inline std::uint8_t FloatToUnorm8(float v) noexcept {
    if (!std::isfinite(v) || v <= 0.0f) {
        return 0u;
    }
    if (v >= 1.0f) {
        return 255u;
    }
    return static_cast<std::uint8_t>(v * 255.0f + 0.5f);
}

inline std::uint8_t Unorm10To8(std::uint32_t v) noexcept {
    return static_cast<std::uint8_t>((v * 255u + 511u) / 1023u);
}

inline std::uint8_t Unorm2To8(std::uint32_t v) noexcept {
    return static_cast<std::uint8_t>(v * 85u);
}

/// Converts a linear image buffer with `src_row_pitch` bytes per row into tightly packed RGBA8.
inline bool ConvertToRgba8(PixelFormat fmt, const std::uint8_t* src, std::size_t src_bytes,
                           std::uint32_t width, std::uint32_t height, std::uint32_t src_row_pitch,
                           std::uint8_t* dst_rgba, std::size_t dst_bytes) noexcept {
    const std::uint32_t bpp = BytesPerPixel(fmt);
    if (!src || !dst_rgba || width == 0 || height == 0 || bpp == 0) {
        return false;
    }
    const std::uint64_t min_row = std::uint64_t(width) * bpp;
    if (src_row_pitch < min_row) {
        return false;
    }
    const std::uint64_t required_src = std::uint64_t(height - 1u) * src_row_pitch + min_row;
    const std::uint64_t required_dst = std::uint64_t(width) * height * 4u;
    if (src_bytes < required_src || dst_bytes < required_dst) {
        return false;
    }

    for (std::uint32_t y = 0; y < height; ++y) {
        const std::uint8_t* row = src + std::size_t(y) * src_row_pitch;
        std::uint8_t* out = dst_rgba + std::size_t(y) * width * 4u;
        switch (fmt) {
        case PixelFormat::R8G8B8A8Unorm:
        case PixelFormat::R8G8B8A8Srgb:
            std::memcpy(out, row, std::size_t(width) * 4u);
            break;
        case PixelFormat::B8G8R8A8Unorm:
        case PixelFormat::B8G8R8A8Srgb:
            for (std::uint32_t x = 0; x < width; ++x) {
                out[x * 4u + 0u] = row[x * 4u + 2u];
                out[x * 4u + 1u] = row[x * 4u + 1u];
                out[x * 4u + 2u] = row[x * 4u + 0u];
                out[x * 4u + 3u] = row[x * 4u + 3u];
            }
            break;
        case PixelFormat::A2B10G10R10Unorm:
            for (std::uint32_t x = 0; x < width; ++x) {
                std::uint32_t p = 0;
                std::memcpy(&p, row + x * 4u, 4u);
                out[x * 4u + 0u] = Unorm10To8(p & 0x3FFu);
                out[x * 4u + 1u] = Unorm10To8((p >> 10) & 0x3FFu);
                out[x * 4u + 2u] = Unorm10To8((p >> 20) & 0x3FFu);
                out[x * 4u + 3u] = Unorm2To8((p >> 30) & 0x3u);
            }
            break;
        case PixelFormat::A2R10G10B10Unorm:
            for (std::uint32_t x = 0; x < width; ++x) {
                std::uint32_t p = 0;
                std::memcpy(&p, row + x * 4u, 4u);
                out[x * 4u + 0u] = Unorm10To8((p >> 20) & 0x3FFu);
                out[x * 4u + 1u] = Unorm10To8((p >> 10) & 0x3FFu);
                out[x * 4u + 2u] = Unorm10To8(p & 0x3FFu);
                out[x * 4u + 3u] = Unorm2To8((p >> 30) & 0x3u);
            }
            break;
        case PixelFormat::R16G16B16A16Sfloat:
            for (std::uint32_t x = 0; x < width; ++x) {
                std::uint16_t h[4]{};
                std::memcpy(h, row + x * 8u, 8u);
                out[x * 4u + 0u] = FloatToUnorm8(HalfToFloat(h[0]));
                out[x * 4u + 1u] = FloatToUnorm8(HalfToFloat(h[1]));
                out[x * 4u + 2u] = FloatToUnorm8(HalfToFloat(h[2]));
                out[x * 4u + 3u] = FloatToUnorm8(HalfToFloat(h[3]));
            }
            break;
        case PixelFormat::Unknown:
            return false;
        }
    }
    return true;
}

struct PixelStats {
    std::uint64_t checksum = 0;
    std::uint64_t total_pixels = 0;
    std::uint64_t non_black_pixels = 0;
    double non_black_percent = 0.0;
    std::uint8_t min_rgb[3] = {255, 255, 255};
    std::uint8_t max_rgb[3] = {0, 0, 0};
    std::uint8_t min_alpha = 255;
    std::uint8_t max_alpha = 0;
    bool uniform = true;

    [[nodiscard]] bool HasVisibleContent() const noexcept {
        return non_black_pixels > 0;
    }
};

inline PixelStats ComputeStats(const std::uint8_t* rgba, std::uint32_t width,
                               std::uint32_t height) noexcept {
    PixelStats s{};
    if (!rgba || width == 0 || height == 0) {
        s.min_rgb[0] = s.min_rgb[1] = s.min_rgb[2] = 0;
        s.min_alpha = 0;
        return s;
    }
    s.total_pixels = std::uint64_t(width) * height;
    std::uint64_t hash = 0xcbf29ce484222325ull;
    const std::uint8_t first[4] = {rgba[0], rgba[1], rgba[2], rgba[3]};
    for (std::uint64_t i = 0; i < s.total_pixels; ++i) {
        const std::uint8_t* p = rgba + i * 4u;
        const std::uint32_t packed = std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
                                     (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
        hash ^= packed;
        hash *= 0x100000001b3ull;
        if (p[0] != 0 || p[1] != 0 || p[2] != 0) {
            ++s.non_black_pixels;
        }
        if (p[0] < s.min_rgb[0]) s.min_rgb[0] = p[0];
        if (p[1] < s.min_rgb[1]) s.min_rgb[1] = p[1];
        if (p[2] < s.min_rgb[2]) s.min_rgb[2] = p[2];
        if (p[0] > s.max_rgb[0]) s.max_rgb[0] = p[0];
        if (p[1] > s.max_rgb[1]) s.max_rgb[1] = p[1];
        if (p[2] > s.max_rgb[2]) s.max_rgb[2] = p[2];
        if (p[3] < s.min_alpha) s.min_alpha = p[3];
        if (p[3] > s.max_alpha) s.max_alpha = p[3];
        if (s.uniform &&
            (p[0] != first[0] || p[1] != first[1] || p[2] != first[2] || p[3] != first[3])) {
            s.uniform = false;
        }
    }
    s.checksum = hash;
    s.non_black_percent = 100.0 * double(s.non_black_pixels) / double(s.total_pixels);
    return s;
}

class SampleSchedule {
public:
    /// Returns the 0-based sample slot [0..3] when a new scheduled checkpoint is reached, or -1.
    int PollSlot(double elapsed_seconds) noexcept {
        if (next_slot_ >= kSampleSeconds.size()) {
            return -1;
        }
        if (elapsed_seconds < double(kSampleSeconds[next_slot_])) {
            return -1;
        }
        return static_cast<int>(next_slot_++);
    }

    /// Records the stage checksum and returns whether it changed relative to the previous sample.
    const char* RecordChecksum(Stage stage, std::uint64_t checksum) noexcept {
        const std::size_t idx = static_cast<std::size_t>(stage);
        if (idx >= kStageCount) {
            return "n/a";
        }
        if (!has_prev_[idx]) {
            has_prev_[idx] = true;
            prev_checksum_[idx] = checksum;
            return "first";
        }
        const bool changed = prev_checksum_[idx] != checksum;
        prev_checksum_[idx] = checksum;
        return changed ? "yes" : "no";
    }

    bool TryReservePngSlot() noexcept {
        if (pngs_written_ >= kMaxPngs) {
            return false;
        }
        ++pngs_written_;
        return true;
    }

    std::uint32_t PngsWritten() const noexcept {
        return pngs_written_;
    }

    std::size_t NextSlot() const noexcept {
        return next_slot_;
    }

    /// Each sample stalls the render thread on a readback and a PNG encode; once the
    /// presented image is visible the later samples cannot explain a black screen.
    void StopAfterVisibleFrame() noexcept {
        next_slot_ = kSampleSeconds.size();
    }

private:
    std::size_t next_slot_ = 0;
    std::uint32_t pngs_written_ = 0;
    std::array<bool, kStageCount> has_prev_{};
    std::array<std::uint64_t, kStageCount> prev_checksum_{};
};

/// Digits ending the session log's stem (".../dcp_android_015.log" -> "015"), or "" when there are none.
inline std::string_view SessionTag(std::string_view log_path) noexcept {
    const std::size_t slash = log_path.find_last_of("/\\");
    std::string_view stem = slash == std::string_view::npos ? log_path : log_path.substr(slash + 1);
    if (const std::size_t dot = stem.rfind('.'); dot != std::string_view::npos) {
        stem = stem.substr(0, dot);
    }
    std::size_t first = stem.size();
    while (first > 0 && stem[first - 1] >= '0' && stem[first - 1] <= '9') {
        --first;
    }
    const std::size_t digits = stem.size() - first;
    return digits >= 1 && digits <= 8 ? stem.substr(first) : std::string_view{};
}

/// One boot's images never share a name with another boot's in the same directory.
inline int FormatPngName(char* out, std::size_t size, std::string_view session, int sample_index,
                         Stage stage) noexcept {
    if (session.empty()) {
        return std::snprintf(out, size, "dcp_diag_s%d_%s.png", sample_index, StageName(stage));
    }
    return std::snprintf(out, size, "dcp_diag_%.*s_s%d_%s.png", static_cast<int>(session.size()),
                         session.data(), sample_index, StageName(stage));
}

/// Packs RGBA8 into RGB8: guest targets often keep alpha 0, which image viewers show as transparent.
inline bool DropAlpha(const std::uint8_t* rgba, std::size_t pixels, std::uint8_t* rgb) noexcept {
    if (!rgba || !rgb) {
        return false;
    }
    for (std::size_t i = 0; i < pixels; ++i) {
        rgb[i * 3u + 0u] = rgba[i * 4u + 0u];
        rgb[i * 3u + 1u] = rgba[i * 4u + 1u];
        rgb[i * 3u + 2u] = rgba[i * 4u + 2u];
    }
    return true;
}

struct CaptureMeta {
    Stage stage = Stage::VideoOutSource;
    int sample_index = 0;
    double elapsed_sec = 0.0;
    std::uint64_t guest_address = 0;
    std::uint64_t resource_id = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    PixelFormat format = PixelFormat::Unknown;
    std::uint32_t row_pitch = 0;
    const char* layout = "unknown";
    const char* subresource = "mip0/layer0";
    const char* sync_state = "gpu_finished";
    const char* changed = "first";
    const char* png_name = "none";
};

inline int FormatReport(const CaptureMeta& m, const PixelStats& s, char* out,
                        std::size_t size) noexcept {
    return std::snprintf(
        out, size,
        "PixelDiag: stage=%s sample=%d t=%.1fs guest=%#llx id=%llu size=%ux%u fmt=%s pitch=%u "
        "layout=%s subres=%s sync=%s csum=%016llx rgb_min=(%u,%u,%u) rgb_max=(%u,%u,%u) "
        "non_black=%llu/%llu (%.2f%%) alpha=(%u..%u) uniform=%s changed=%s png=%s",
        StageName(m.stage), m.sample_index, m.elapsed_sec,
        static_cast<unsigned long long>(m.guest_address),
        static_cast<unsigned long long>(m.resource_id), m.width, m.height, FormatName(m.format),
        m.row_pitch, m.layout ? m.layout : "?", m.subresource ? m.subresource : "?",
        m.sync_state ? m.sync_state : "?", static_cast<unsigned long long>(s.checksum),
        unsigned(s.min_rgb[0]), unsigned(s.min_rgb[1]), unsigned(s.min_rgb[2]),
        unsigned(s.max_rgb[0]), unsigned(s.max_rgb[1]), unsigned(s.max_rgb[2]),
        static_cast<unsigned long long>(s.non_black_pixels),
        static_cast<unsigned long long>(s.total_pixels), s.non_black_percent, unsigned(s.min_alpha),
        unsigned(s.max_alpha), s.uniform ? "yes" : "no", m.changed ? m.changed : "?",
        m.png_name ? m.png_name : "none");
}

} // namespace DcpPixelDiag
