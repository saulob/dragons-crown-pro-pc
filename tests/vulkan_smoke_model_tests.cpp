// The Android Vulkan smoke test's pure parts: the frame pattern used for display and for the pixel readback, and the
// action taken for each swapchain result.
#include "vulkan_smoke_model.h"

#include <cstdio>
#include <vector>

using namespace DcpSmoke;

static int g_failures;

static void check(bool ok, const char* name) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++g_failures;
}

static bool same(Color a, Color b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }

static bool inside(const Rect* rects, size_t n, uint32_t w, uint32_t h) {
    for (size_t i = 0; i < n; ++i) {
        if (rects[i].x < 0 || rects[i].y < 0 || !rects[i].w || !rects[i].h) return false;
        if (uint64_t(rects[i].x) + rects[i].w > w || uint64_t(rects[i].y) + rects[i].h > h) return false;
    }
    return true;
}

static void pattern_tests() {
    Rect rects[kMaxRects];
    const uint32_t sizes[][2] = {{2161, 1080}, {1080, 2161}, {256, 144}, {7, 3}, {1, 1}};
    const uint64_t frames[] = {0, 1, 9, 10, 359, 123456789, 18446744073709551615ull};
    bool bounded = true;
    for (const auto& s : sizes)
        for (uint64_t f : frames) {
            const size_t n = Pattern(f, s[0], s[1], rects);
            bounded = bounded && n <= kMaxRects && inside(rects, n, s[0], s[1]);
        }
    check(bounded, "every clear rectangle lies inside the extent, for any frame number");
    check(Pattern(5, 0, 100, rects) == 0 && Pattern(5, 100, 0, rects) == 0, "an empty extent has no rectangles");

    // 2161 / 6 = 360-pixel bars moving 9 pixels a frame: frame 0 starts red at x 0, frame 1 shifts it right.
    size_t n = Pattern(0, 2161, 1080, rects);
    check(same(ColorAt(rects, n, 1000, 1000), kBars[2]) && same(ColorAt(rects, n, 2160, 1000), kBackground),
          "frame 0: bars from the left, the remainder is background");
    const Color before = ColorAt(rects, n, 4, 1000);
    n = Pattern(1, 2161, 1080, rects);
    check(!same(ColorAt(rects, n, 4, 1000), before) && same(ColorAt(rects, n, 4, 1000), kBars[5]),
          "frame 1: the pattern moved (the last bar wraps to the left edge)");
    n = Pattern(1, 2161, 1080, rects);
    size_t pieces = 0;
    for (size_t i = 0; i < n; ++i) pieces += same(rects[i].color, kBars[5]) ? 1 : 0;
    check(pieces == 2, "a bar crossing the right edge is split into two rectangles");

    // 144 / 54 = 2-pixel cells; frame 10 shows "1" then "0".
    n = Pattern(10, 256, 144, rects);
    check(same(ColorAt(rects, n, 8, 6), kCounterDigit) && same(ColorAt(rects, n, 6, 6), kCounterBox),
          "counter: the top row of '1' is lit only in its middle column");
    check(same(ColorAt(rects, n, 16, 10), kCounterBox) && same(ColorAt(rects, n, 14, 10), kCounterDigit),
          "counter: '0' is hollow in the middle");
    n = Pattern(18446744073709551615ull, 2161, 1080, rects);
    size_t cells = 0;
    for (size_t i = 0; i < n; ++i) cells += same(rects[i].color, kCounterDigit) ? 1 : 0;
    check(cells == 198, "counter: all 20 digits of the largest frame number are drawn");
    n = Pattern(42, 7, 3, rects);
    bool no_counter = true;
    for (size_t i = 0; i < n; ++i) no_counter = no_counter && !same(rects[i].color, kCounterBox);
    check(no_counter, "counter: left out when it does not fit");
}

static void readback_tests() {
    const uint32_t w = 256, h = 144;
    Rect rects[kMaxRects];
    const size_t n = Pattern(9876543210ull, w, h, rects);
    std::vector<uint8_t> image(size_t(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            const Color c = ColorAt(rects, n, x, y);
            uint8_t* p = &image[(size_t(y) * w + x) * 4];
            p[0] = c.r, p[1] = c.g, p[2] = c.b, p[3] = c.a;
        }
    check(CountMismatches(image.data(), w, h, rects, n) == 0, "readback: the model image matches itself");
    // (200, 100) is in a magenta bar (green 50), (100, 120) in a blue one: below the counter.
    image[(100 * w + 200) * 4 + 1] += 1;
    check(CountMismatches(image.data(), w, h, rects, n) == 0, "readback: one step of rounding is accepted");
    image[(100 * w + 200) * 4 + 1] += 1;
    image[(120 * w + 100) * 4 + 3] = 0;
    check(CountMismatches(image.data(), w, h, rects, n) == 2, "readback: wrong pixels are counted once each");
    std::vector<uint8_t> black(image.size(), 0);
    check(CountMismatches(black.data(), w, h, rects, n) == size_t(w) * h, "readback: a black image fails everywhere");
}

static void lifecycle_tests() {
    check(AfterAcquire(kSuccess) == Step::Render && AfterAcquire(kSuboptimal) == Step::Render,
          "acquire: success and suboptimal render the acquired image");
    check(AfterAcquire(kTimeout) == Step::Retry && AfterAcquire(kNotReady) == Step::Retry,
          "acquire: timeout retries (bounded waits keep Back responsive)");
    check(AfterAcquire(kOutOfDate) == Step::RecreateSwapchain, "acquire: out of date recreates the swapchain");
    check(AfterAcquire(kSurfaceLost) == Step::RecreateSurface, "acquire: surface lost recreates the surface");
    check(AfterAcquire(-4) == Step::Stop && AfterAcquire(-1) == Step::Stop, "acquire: device lost or OOM stops");
    check(AfterPresent(kSuccess) == Step::Render, "present: success continues");
    check(AfterPresent(kSuboptimal) == Step::Render, "present: suboptimal is a success and keeps rendering");
    check(AfterPresent(kOutOfDate) == Step::RecreateSwapchain, "present: out of date recreates the swapchain");
    check(AfterPresent(kSurfaceLost) == Step::RecreateSurface && AfterPresent(-4) == Step::Stop,
          "present: surface lost recreates the surface, device lost stops");
    check(Presented(kSuccess) && Presented(kSuboptimal) && !Presented(kOutOfDate) && !Presented(kSurfaceLost),
          "present: only success and suboptimal count as presented frames");
    check(ExtentChanged(1080, 2161, 2161, 1080) && !ExtentChanged(2161, 1080, 2161, 1080),
          "rotation changes the extent; an unchanged surface does not");
    check(!ExtentChanged(0xFFFFFFFFu, 0xFFFFFFFFu, 2161, 1080) && ExtentChanged(0, 0, 2161, 1080),
          "a swapchain-chosen extent is no change; a hidden (0 x 0) surface is");
}

// The Realme 10 surface: landscape 2161x1080 with currentTransform ROTATE_90.
constexpr SurfaceState kRealme {2161, 1080, kRotate90};
constexpr uint32_t kAllRotations = kIdentity | kRotate90 | kRotate180 | kRotate270;

// Drives the policy as the render loop does, one frame per result; returns how many swapchains were rebuilt.
static unsigned run_frames(SwapchainPolicy& policy, unsigned frames, int32_t present, SurfaceState surface) {
    unsigned rebuilt = 0;
    for (unsigned i = 0; i < frames; ++i) {
        policy.Surface(surface);
        if (policy.Pending() != Recreate::None) {
            policy.Built(surface);
            ++rebuilt;
        }
        if (AfterPresent(present) == Step::RecreateSwapchain) policy.OutOfDate();
        if (Presented(present)) policy.Presented();
    }
    return rebuilt;
}

static void transform_tests() {
    check(ChoosePreTransform(kRotate90, kAllRotations) == kRotate90,
          "preTransform: the surface's own rotation (Realme: 0x2), not identity");
    check(ChoosePreTransform(kIdentity, kAllRotations) == kIdentity, "preTransform: identity when the surface is upright");
    check(ChoosePreTransform(kRotate270, kIdentity) == kIdentity, "preTransform: identity when the rotation is unsupported");
    check(ChoosePreTransform(0x10, kAllRotations | 0x10) == kIdentity, "preTransform: a mirror transform is not applied");
    const Size image = ImageSize({2161, 1080}, kRotate90);
    check(image.width == 1080 && image.height == 2161, "image extent: a quarter turn swaps the surface's axes");
    const Size same_axes = ImageSize({2161, 1080}, kRotate180);
    check(same_axes.width == 2161 && same_axes.height == 1080, "image extent: a half turn keeps them");

    // Every pixel of the upright picture must land where a clockwise rotation puts it.
    const uint32_t w = 40, h = 24;
    for (const uint32_t pre : {kIdentity, kRotate90, kRotate180, kRotate270}) {
        Rect upright[kMaxRects], rotated[kMaxRects];
        const size_t n = Pattern(5, w, h, upright);
        const size_t m = OrientedPattern(5, w, h, pre, rotated);
        const Size img = ImageSize({w, h}, pre);
        bool ok = n == m && inside(rotated, m, img.width, img.height);
        for (uint32_t y = 0; ok && y < h; ++y) {
            for (uint32_t x = 0; ok && x < w; ++x) {
                uint32_t ix = x, iy = y;
                if (pre == kRotate90) ix = h - 1 - y, iy = x;
                if (pre == kRotate180) ix = w - 1 - x, iy = h - 1 - y;
                if (pre == kRotate270) ix = y, iy = w - 1 - x;
                ok = same(ColorAt(upright, n, x, y), ColorAt(rotated, m, ix, iy));
            }
        }
        static const char* names[] = {"orientation: identity keeps every pixel", "orientation: ROTATE_90 maps every pixel",
                                      "orientation: ROTATE_180 maps every pixel", "orientation: ROTATE_270 maps every pixel"};
        check(ok, names[pre == kIdentity ? 0 : pre == kRotate90 ? 1 : pre == kRotate180 ? 2 : 3]);
    }
}

static void recreation_tests() {
    SwapchainPolicy policy;
    policy.Built(kRealme);
    check(run_frames(policy, 1000, kSuboptimal, kRealme) == 0,
          "1000 suboptimal presents on an unchanged surface rebuild nothing");
    check(run_frames(policy, 1000, kSuccess, kRealme) == 0, "1000 clean presents rebuild nothing");

    policy.Built(kRealme);
    check(run_frames(policy, 100, kSuboptimal, {2161, 1080, kRotate270}) == 1,
          "a turn to the other landscape (transform change) rebuilds once");
    policy.Built(kRealme);
    check(run_frames(policy, 100, kSuccess, {1080, 2161, kIdentity}) == 1, "a rotation to portrait (extent change) rebuilds once");

    policy.Built(kRealme);
    policy.OutOfDate();
    policy.Surface({2161, 1080, kRotate270});
    policy.OutOfDate();
    check(policy.Pending() == Recreate::OutOfDate, "requests before the rebuild coalesce, keeping the first reason");
    policy.Built({2161, 1080, kRotate270});
    check(policy.Pending() == Recreate::None, "a rebuild clears the pending request");

    SwapchainPolicy stuck;
    for (unsigned i = 0; i <= kMaxRecreationsWithoutPresent; ++i) stuck.Built(kRealme);
    check(stuck.Looping(), "rebuilds that never present are detected as a loop");
    stuck.Presented();
    stuck.Built(kRealme);
    check(!stuck.Looping(), "a presented frame ends the loop count");
}

int main() {
    pattern_tests();
    readback_tests();
    lifecycle_tests();
    transform_tests();
    recreation_tests();
    std::printf("%s\n", g_failures ? "FAILED" : "all Vulkan smoke model tests passed");
    return g_failures ? 1 : 0;
}
