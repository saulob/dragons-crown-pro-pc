// SPDX-License-Identifier: GPL-2.0-or-later
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "dcp_pixel_diag.h"
#include "dcp_present.h"

namespace {

int g_failures = 0;

void Check(bool ok, const char* label) {
    if (!ok) {
        std::printf("FAIL: %s\n", label);
        ++g_failures;
    }
}

void TestBlackAndNonBlackStats() {
    std::vector<std::uint8_t> black(4 * 4 * 4, 0u);
    for (std::size_t i = 0; i < 16; ++i) {
        black[i * 4 + 3] = 255u;
    }
    const auto s_black = DcpPixelDiag::ComputeStats(black.data(), 4, 4);
    Check(s_black.total_pixels == 16, "black: total pixels");
    Check(s_black.non_black_pixels == 0, "black: zero non-black pixels");
    Check(!s_black.HasVisibleContent(), "black: no visible content");
    Check(s_black.uniform, "black: uniform");
    Check(s_black.min_alpha == 255 && s_black.max_alpha == 255, "black: alpha range 255..255");

    auto mixed = black;
    mixed[0] = 200;
    mixed[1] = 100;
    mixed[2] = 50;
    mixed[3] = 128;
    const auto s_mixed = DcpPixelDiag::ComputeStats(mixed.data(), 4, 4);
    Check(s_mixed.non_black_pixels == 1, "mixed: one non-black pixel");
    Check(s_mixed.HasVisibleContent(), "mixed: has visible content");
    Check(!s_mixed.uniform, "mixed: not uniform");
    Check(s_mixed.max_rgb[0] == 200 && s_mixed.max_rgb[1] == 100 && s_mixed.max_rgb[2] == 50,
          "mixed: max rgb");
    Check(s_mixed.min_alpha == 128 && s_mixed.max_alpha == 255, "mixed: alpha range");
    Check(s_mixed.checksum != s_black.checksum, "mixed: checksum differs from black");
}

void TestFormatConversionAndRowPitch() {
    // 2x2 BGRA8 with 16-byte padded row pitch (8 bytes pixel data + 8 bytes padding per row)
    std::uint8_t src[32]{};
    // Row 0: pixel(0,0) BGRA=(10,20,30,255), pixel(1,0) BGRA=(40,50,60,200)
    src[0] = 10; src[1] = 20; src[2] = 30; src[3] = 255;
    src[4] = 40; src[5] = 50; src[6] = 60; src[7] = 200;
    // Row 1 at offset 16: pixel(0,1) BGRA=(70,80,90,150), pixel(1,1) BGRA=(100,110,120,100)
    src[16] = 70; src[17] = 80; src[18] = 90; src[19] = 150;
    src[20] = 100; src[21] = 110; src[22] = 120; src[23] = 100;

    std::uint8_t dst[16]{};
    Check(DcpPixelDiag::ConvertToRgba8(DcpPixelDiag::PixelFormat::B8G8R8A8Unorm, src, sizeof(src),
                                       2, 2, 16, dst, sizeof(dst)),
          "BGRA8 padded pitch conversion succeeds");
    Check(dst[0] == 30 && dst[1] == 20 && dst[2] == 10 && dst[3] == 255, "BGRA8 pixel(0,0) swapped");
    Check(dst[8] == 90 && dst[9] == 80 && dst[10] == 70 && dst[11] == 150, "BGRA8 row 1 pitch respected");
    Check(!DcpPixelDiag::ConvertToRgba8(DcpPixelDiag::PixelFormat::B8G8R8A8Unorm, src, sizeof(src),
                                        2, 2, 4, dst, sizeof(dst)),
          "row pitch smaller than width*bpp rejected");

    // A2B10G10R10: R=1023 (low 10), G=512 (mid 10), B=0 (high 10), A=3 (top 2)
    const std::uint32_t packed_abgr = (3u << 30) | (0u << 20) | (512u << 10) | 1023u;
    std::uint8_t out10[4]{};
    Check(DcpPixelDiag::ConvertToRgba8(DcpPixelDiag::PixelFormat::A2B10G10R10Unorm,
                                       reinterpret_cast<const std::uint8_t*>(&packed_abgr), 4, 1, 1,
                                       4, out10, 4),
          "A2B10G10R10 conversion succeeds");
    Check(out10[0] == 255 && out10[1] >= 127 && out10[1] <= 128 && out10[2] == 0 && out10[3] == 255,
          "A2B10G10R10 channels decoded");

    // R16G16B16A16Sfloat: (1.0, 0.5, 0.0, 1.0) in IEEE 754 half
    const std::uint16_t fp16[4] = {0x3C00u, 0x3800u, 0x0000u, 0x3C00u};
    std::uint8_t out_fp16[4]{};
    Check(DcpPixelDiag::ConvertToRgba8(DcpPixelDiag::PixelFormat::R16G16B16A16Sfloat,
                                       reinterpret_cast<const std::uint8_t*>(fp16), 8, 1, 1, 8,
                                       out_fp16, 4),
          "R16G16B16A16Sfloat conversion succeeds");
    Check(out_fp16[0] == 255 && out_fp16[1] >= 127 && out_fp16[1] <= 128 && out_fp16[2] == 0 &&
              out_fp16[3] == 255,
          "R16G16B16A16Sfloat channels decoded");
}

void TestOffUnlessRequested() {
    Check(!DcpPixelDiag::EnabledByValue(nullptr), "enable: no variable keeps diagnostics off");
    Check(!DcpPixelDiag::EnabledByValue(""), "enable: an empty value keeps diagnostics off");
    Check(!DcpPixelDiag::EnabledByValue("0"), "enable: 0 keeps diagnostics off");
    Check(DcpPixelDiag::EnabledByValue("1"), "enable: 1 turns diagnostics on");
    Check(std::strcmp(DcpPixelDiag::kEnableVariable, "DCP_PIXEL_DIAG") == 0,
          "enable: the variable name is unchanged");
}

void TestScheduleAndBounds() {
    DcpPixelDiag::SampleSchedule sched;
    Check(sched.PollSlot(0.5) == -1, "schedule: before 1s not armed");
    Check(sched.PollSlot(1.0) == 0, "schedule: 1s -> slot 0");
    Check(sched.PollSlot(2.0) == -1, "schedule: between 1s and 5s not armed");
    Check(sched.PollSlot(5.0) == 1, "schedule: 5s -> slot 1");
    Check(sched.PollSlot(15.0) == 2, "schedule: 15s -> slot 2");
    Check(sched.PollSlot(30.0) == 3, "schedule: 30s -> slot 3");
    Check(sched.PollSlot(60.0) == -1, "schedule: bounded after 4 samples");

    Check(std::strcmp(sched.RecordChecksum(DcpPixelDiag::Stage::VideoOutSource, 0x1111), "first") == 0,
          "checksum: first sample");
    Check(std::strcmp(sched.RecordChecksum(DcpPixelDiag::Stage::VideoOutSource, 0x1111), "no") == 0,
          "checksum: unchanged");
    Check(std::strcmp(sched.RecordChecksum(DcpPixelDiag::Stage::VideoOutSource, 0x2222), "yes") == 0,
          "checksum: changed");

    for (std::uint32_t i = 0; i < DcpPixelDiag::kMaxPngs; ++i) {
        Check(sched.TryReservePngSlot(), "png cap allows up to kMaxPngs");
    }
    Check(!sched.TryReservePngSlot(), "png cap rejects beyond kMaxPngs");

    DcpPixelDiag::SampleSchedule visible;
    Check(visible.PollSlot(1.0) == 0, "visible: 1s sample still taken");
    Check(visible.PollSlot(5.0) == 1, "visible: 5s sample still taken");
    visible.StopAfterVisibleFrame();
    Check(visible.PollSlot(15.0) == -1, "visible: no 15s sample after a visible final image");
    Check(visible.PollSlot(30.0) == -1, "visible: no 30s sample after a visible final image");

    DcpPixelDiag::SampleSchedule black;
    for (const double t : {1.0, 5.0, 15.0, 30.0}) {
        Check(black.PollSlot(t) >= 0, "black screen: every sample is still taken");
    }
}

void TestSessionImageNames() {
    Check(DcpPixelDiag::SessionTag("/data/user/0/pkg/files/logs/dcp_android_015.log") == "015",
          "session tag: digits of the log stem");
    Check(DcpPixelDiag::SessionTag("dcp_android_1203.log") == "1203", "session tag: no directory");
    Check(DcpPixelDiag::SessionTag("/logs/dcp_android.log").empty(), "session tag: none without digits");
    Check(DcpPixelDiag::SessionTag("").empty(), "session tag: empty path");
    char name[96];
    DcpPixelDiag::FormatPngName(name, sizeof(name), "015", 2, DcpPixelDiag::Stage::SwapchainPrePresent);
    Check(std::strcmp(name, "dcp_diag_015_s2_swapchain_final.png") == 0, "png name carries the session");
    char other[96];
    DcpPixelDiag::FormatPngName(other, sizeof(other), "016", 2, DcpPixelDiag::Stage::SwapchainPrePresent);
    Check(std::strcmp(name, other) != 0, "png names of two boots differ");

    const std::uint8_t rgba[8] = {10, 20, 30, 0, 40, 50, 60, 255};
    std::uint8_t rgb[6]{};
    Check(DcpPixelDiag::DropAlpha(rgba, 2, rgb), "drop alpha succeeds");
    Check(rgb[0] == 10 && rgb[1] == 20 && rgb[2] == 30 && rgb[3] == 40 && rgb[5] == 60,
          "drop alpha keeps rgb of alpha-0 pixels");
}

void TestVideoOutViewChannelOrder() {
    // Session 015, YES button: the guest's A8R8G8B8 bytes as stored in the RGBA source image.
    const std::uint8_t stored[4] = {29, 56, 114, 255};
    std::uint8_t px[4]{};
    Check(DcpPixelDiag::ConvertToRgba8(DcpPixelDiag::PixelFormat::B8G8R8A8Srgb, stored, sizeof(stored),
                                       1, 1, 4, px, sizeof(px)),
          "videoout view-order conversion succeeds");
    Check(px[0] == 114 && px[1] == 56 && px[2] == 29, "videoout read in BGRA view order matches post_process");
    Check(DcpPixelDiag::ConvertToRgba8(DcpPixelDiag::PixelFormat::R8G8B8A8Srgb, stored, sizeof(stored),
                                       1, 1, 4, px, sizeof(px)),
          "videoout storage-order conversion succeeds");
    Check(px[0] == 29 && px[2] == 114, "storage order shows the swapped (blue) button");
}

void TestAndroidPreRotationGeometry() {
    // Realme RMX3630: landscape display 2161x1080, portrait swapchain 1080x2161 (ROTATE_90)
    const DcpPresent::Size display{2161, 1080};
    const DcpPresent::Size swap =
        DcpPresent::SwapchainImageSize(display, DcpPresent::kTransformRotate90);
    Check(swap.width == 1080 && swap.height == 2161, "pre-rotation: swapchain extent 1080x2161");
    const DcpPresent::Region fit = DcpPresent::FitRegion({1920, 1080}, display);
    Check(fit.width == 1920 && fit.height == 1080 && fit.x == 120 && fit.y == 0,
          "pre-rotation: 16:9 fit in 2161x1080");
    const DcpPresent::Region rot90 =
        DcpPresent::OrientRegion(fit, display, DcpPresent::kTransformRotate90);
    Check(rot90.x == 0 && rot90.y == 120 && rot90.width == 1080 && rot90.height == 1920,
          "pre-rotation: rotated dst rect fits inside 1080x2161");
    Check(DcpPresent::PreRotateMode(DcpPresent::kTransformRotate90) == 1u, "pre-rotation mode 90");
    Check(DcpPresent::PreRotateMode(DcpPresent::kTransformRotate270) == 3u, "pre-rotation mode 270");
}

} // namespace

int main() {
    TestBlackAndNonBlackStats();
    TestFormatConversionAndRowPitch();
    TestOffUnlessRequested();
    TestScheduleAndBounds();
    TestSessionImageNames();
    TestVideoOutViewChannelOrder();
    TestAndroidPreRotationGeometry();
    if (g_failures) {
        std::printf("%d pixel diag test(s) failed\n", g_failures);
        return 1;
    }
    std::printf("all pixel diag tests passed\n");
    return 0;
}
