// SPDX-License-Identifier: GPL-2.0-or-later
// Bounded Vulkan image readback and renderer counters for black-screen diagnosis.
#pragma once

#include <cstdint>
#include <string>

#include "common/types.h"
#include "dcp_pixel_diag.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {

class Instance;
class Scheduler;

struct PixelDiagCounters {
    u64 draw_calls = 0;
    u64 shaders_translated = 0;
    u64 pipelines_created = 0;
    u64 texture_uploads = 0;
    u64 bc_uploads = 0;
    u64 guest_non_black_samples = 0;
    u64 final_non_black_samples = 0;
};

namespace PixelDiag {

void SetOutputDirectory(const char* dir, const char* session_log_path);
bool Enabled();

void CountDraw();
void CountShaderTranslated();
void CountPipelineCreated();
void CountTextureUpload(bool bc_decompressed);
PixelDiagCounters GetCounters();

/// Arms a new sample slot at 1s, 5s, 15s, 30s after the first guest flip; returns slot or -1.
int BeginFlipSample(double* elapsed_out = nullptr);

/// Returns the active sample slot if a GuestColorAttachment capture is still needed for this slot.
int PendingGuestRtSample();

/// Captures a Vulkan 2D color image via host-cached staging buffer, logs stats and optional PNG.
void CaptureImage(const Instance& instance, Scheduler& scheduler, DcpPixelDiag::Stage stage,
                  int sample_index, double elapsed_sec, vk::Image image, vk::Format vk_format,
                  vk::Extent2D extent, vk::ImageLayout current_layout, u64 guest_address,
                  u64 resource_id, u32 mip_level = 0, u32 array_layer = 0);

void LogPreRotateSummary(u32 transform, vk::Extent2D display_extent, vk::Extent2D swap_extent,
                         u32 frame_w, u32 frame_h, s32 dst_x, s32 dst_y, u32 dst_w, u32 dst_h,
                         bool pre_rotate_pass_active);

} // namespace PixelDiag

} // namespace Vulkan
