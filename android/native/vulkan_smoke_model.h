// SPDX-License-Identifier: GPL-2.0-or-later
// The Vulkan smoke test's pure parts: the frame pattern (clear rectangles, also the pixel-readback reference) and the
// action each swapchain result asks for. No Vulkan or Android dependency, so desktop tests cover them.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace DcpSmoke {

struct Color {
    uint8_t r, g, b, a;
};

struct Rect {
    int32_t x, y;
    uint32_t w, h;
    Color color;
};

constexpr Color kBackground {24, 24, 32, 255};
constexpr Color kBars[6] = {{220, 40, 40, 255}, {40, 200, 60, 255},  {50, 80, 230, 255},
                            {230, 210, 40, 255}, {40, 200, 210, 255}, {210, 50, 200, 255}};
constexpr Color kCounterBox {0, 0, 0, 255};
constexpr Color kCounterDigit {255, 255, 255, 255};
constexpr size_t kMaxRects = 288; // 12 bar pieces, the box and 20 digits of up to 13 cells

// 3 x 5 cells per digit, rows from the top.
constexpr const char* kGlyphs[10] = {"111101101101111", "010110010010111", "111001111100111", "111001111001111",
                                     "101101111001001", "111100111001111", "111100111101111", "111001001001001",
                                     "111101111101111", "111101111001111"};

// Six vertical color bars scrolling right, and the frame number in white cells on a black box at the top-left.
// Returns the rectangle count; later rectangles cover earlier ones.
inline size_t Pattern(uint64_t frame, uint32_t width, uint32_t height, Rect* out) {
    size_t n = 0;
    if (!width || !height) return 0;
    const uint32_t bar = std::max(1u, width / 6);
    const uint32_t step = std::max(1u, width / 240);
    const uint32_t offset = static_cast<uint32_t>((frame * step) % width);
    for (uint32_t i = 0; i < 6; ++i) {
        const uint32_t x = (i * bar + offset) % width;
        const uint32_t first = std::min(bar, width - x);
        out[n++] = {static_cast<int32_t>(x), 0, first, height, kBars[i]};
        if (first < bar) out[n++] = {0, 0, bar - first, height, kBars[i]};
    }

    char digits[21];
    size_t count = 0;
    do {
        digits[count++] = static_cast<char>('0' + frame % 10);
        frame /= 10;
    } while (frame && count < 20);
    const uint32_t u = std::max(1u, height / 54);
    const uint32_t box_w = static_cast<uint32_t>(count) * 4 * u + u, box_h = 7 * u;
    if (2 * u + box_w > width || 2 * u + box_h > height) return n;
    out[n++] = {static_cast<int32_t>(2 * u), static_cast<int32_t>(2 * u), box_w, box_h, kCounterBox};
    for (size_t d = 0; d < count; ++d) {
        const char* glyph = kGlyphs[digits[count - 1 - d] - '0'];
        for (uint32_t cell = 0; cell < 15 && n < kMaxRects; ++cell) {
            if (glyph[cell] != '1') continue;
            const uint32_t x = 3 * u + static_cast<uint32_t>(d) * 4 * u + (cell % 3) * u;
            const uint32_t y = 3 * u + (cell / 3) * u;
            out[n++] = {static_cast<int32_t>(x), static_cast<int32_t>(y), u, u, kCounterDigit};
        }
    }
    return n;
}

inline Color ColorAt(const Rect* rects, size_t count, uint32_t x, uint32_t y) {
    for (size_t i = count; i-- > 0;) {
        const Rect& r = rects[i];
        if (x >= static_cast<uint32_t>(r.x) && x < static_cast<uint32_t>(r.x) + r.w && y >= static_cast<uint32_t>(r.y) &&
            y < static_cast<uint32_t>(r.y) + r.h)
            return r.color;
    }
    return kBackground;
}

// Pixels of a tightly packed RGBA8 image that differ from the pattern by more than one step in any channel.
inline size_t CountMismatches(const uint8_t* rgba, uint32_t width, uint32_t height, const Rect* rects, size_t count) {
    size_t bad = 0;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t* p = rgba + (static_cast<size_t>(y) * width + x) * 4;
            const Color c = ColorAt(rects, count, x, y);
            const uint8_t want[4] = {c.r, c.g, c.b, c.a};
            for (int i = 0; i < 4; ++i) {
                if (std::abs(static_cast<int>(p[i]) - static_cast<int>(want[i])) > 1) {
                    ++bad;
                    break;
                }
            }
        }
    }
    return bad;
}

// VkResult values the decisions depend on (vulkan_smoke.cpp checks them against the Vulkan headers).
constexpr int32_t kSuccess = 0;
constexpr int32_t kNotReady = 1;
constexpr int32_t kTimeout = 2;
constexpr int32_t kSuboptimal = 1000001003;
constexpr int32_t kOutOfDate = -1000001004;
constexpr int32_t kSurfaceLost = -1000000000;

enum class Step { Render, Retry, RecreateSwapchain, RecreateSurface, Stop };

// After vkAcquireNextImageKHR. A suboptimal image is still acquired: it is rendered and presented first.
inline Step AfterAcquire(int32_t result) {
    switch (result) {
    case kSuccess:
    case kSuboptimal: return Step::Render;
    case kTimeout:
    case kNotReady: return Step::Retry;
    case kOutOfDate: return Step::RecreateSwapchain;
    case kSurfaceLost: return Step::RecreateSurface;
    default: return Step::Stop;
    }
}

// After vkQueuePresentKHR. Suboptimal is a success: whether the swapchain must change is the SwapchainPolicy's call.
inline Step AfterPresent(int32_t result) {
    switch (result) {
    case kSuccess:
    case kSuboptimal: return Step::Render;
    case kOutOfDate: return Step::RecreateSwapchain;
    case kSurfaceLost: return Step::RecreateSurface;
    default: return Step::Stop;
    }
}

// Whether presenting counted: a suboptimal present reached the screen, an out-of-date one did not.
inline bool Presented(int32_t present_result) { return present_result == kSuccess || present_result == kSuboptimal; }

// The surface's current size (0xFFFFFFFF = chosen by the swapchain) against the swapchain's.
inline bool ExtentChanged(uint32_t current_w, uint32_t current_h, uint32_t swap_w, uint32_t swap_h) {
    return current_w != 0xFFFFFFFFu && (current_w != swap_w || current_h != swap_h);
}

// VkSurfaceTransformFlagBitsKHR values of the plain rotations.
constexpr uint32_t kIdentity = 0x1, kRotate90 = 0x2, kRotate180 = 0x4, kRotate270 = 0x8;

inline bool IsRotation(uint32_t t) { return t == kIdentity || t == kRotate90 || t == kRotate180 || t == kRotate270; }
inline bool SwapsAxes(uint32_t t) { return t == kRotate90 || t == kRotate270; }

// The surface's own transform, so the compositor does not rotate again: Android reports every present of a swapchain
// whose preTransform differs from currentTransform as VK_SUBOPTIMAL_KHR. Identity when it is not a plain rotation.
inline uint32_t ChoosePreTransform(uint32_t current, uint32_t supported) {
    if (IsRotation(current) && (supported & current)) return current;
    return (supported & kIdentity) ? kIdentity : current;
}

struct Size {
    uint32_t width, height;
};

// The surface's current extent is display-oriented; a quarter-turn pre-rotated image has the axes swapped.
inline Size ImageSize(Size surface, uint32_t pre_transform) {
    return SwapsAxes(pre_transform) ? Size {surface.height, surface.width} : surface;
}

// A rectangle of the upright width x height picture, placed in an image pre-rotated clockwise by `pre_transform`.
inline Rect Orient(const Rect& r, uint32_t width, uint32_t height, uint32_t pre_transform) {
    const uint32_t x = static_cast<uint32_t>(r.x), y = static_cast<uint32_t>(r.y);
    switch (pre_transform) {
    case kRotate90: return {static_cast<int32_t>(height - y - r.h), static_cast<int32_t>(x), r.h, r.w, r.color};
    case kRotate180:
        return {static_cast<int32_t>(width - x - r.w), static_cast<int32_t>(height - y - r.h), r.w, r.h, r.color};
    case kRotate270: return {static_cast<int32_t>(y), static_cast<int32_t>(width - x - r.w), r.h, r.w, r.color};
    default: return r;
    }
}

// The pattern of a width x height picture, as rectangles of the pre-rotated image.
inline size_t OrientedPattern(uint64_t frame, uint32_t width, uint32_t height, uint32_t pre_transform, Rect* out) {
    const size_t n = Pattern(frame, width, height, out);
    for (size_t i = 0; i < n; ++i) out[i] = Orient(out[i], width, height, pre_transform);
    return n;
}

// What the surface reported when the swapchain was built: its current extent and current transform.
struct SurfaceState {
    uint32_t width, height, transform;
};

enum class Recreate { None, OutOfDate, Extent, Transform };

inline const char* RecreateName(Recreate r) {
    switch (r) {
    case Recreate::OutOfDate: return "out of date";
    case Recreate::Extent: return "surface extent changed";
    case Recreate::Transform: return "surface transform changed";
    default: return "none";
    }
}

constexpr unsigned kMaxRecreationsWithoutPresent = 8;

// When to rebuild the swapchain: on VK_ERROR_OUT_OF_DATE_KHR or a real change of the surface's extent or transform,
// never on VK_SUBOPTIMAL_KHR alone. Requests until the next rebuild coalesce into one, keeping the first reason.
class SwapchainPolicy {
public:
    void Built(SurfaceState state) {
        built_ = state;
        pending_ = Recreate::None;
        ++without_present_;
    }
    void Presented() { without_present_ = 0; }
    void OutOfDate() { Request(Recreate::OutOfDate); }
    void Surface(SurfaceState now) {
        if (ExtentChanged(now.width, now.height, built_.width, built_.height)) Request(Recreate::Extent);
        else if (now.transform != built_.transform) Request(Recreate::Transform);
    }
    Recreate Pending() const { return pending_; }
    // Rebuilt swapchains that never presented: a driver that rejects every new swapchain would otherwise spin.
    bool Looping() const { return without_present_ > kMaxRecreationsWithoutPresent; }

private:
    void Request(Recreate reason) {
        if (pending_ == Recreate::None) pending_ = reason;
    }

    SurfaceState built_ {};
    Recreate pending_ = Recreate::None;
    unsigned without_present_ = 0;
};

} // namespace DcpSmoke
