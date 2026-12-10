// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/renderer_vulkan/vk_pixel_diag.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <vector>

#include <miniz.h>
#include <vk_mem_alloc.h>

#include "dcp_milestone.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan::PixelDiag {

namespace {

using Clock = std::chrono::steady_clock;

std::mutex g_mutex;
std::string g_output_dir;
std::string g_session;
DcpPixelDiag::SampleSchedule g_schedule;
bool g_started = false;
Clock::time_point g_first_flip_time{};
std::atomic<int> g_pending_guest_rt_slot{-1};
std::atomic<bool> g_logged_prerotate{false};

std::atomic<u64> g_draw_calls{0};
std::atomic<u64> g_shaders_translated{0};
std::atomic<u64> g_pipelines_created{0};
std::atomic<u64> g_texture_uploads{0};
std::atomic<u64> g_bc_uploads{0};
std::atomic<u64> g_guest_non_black{0};
std::atomic<u64> g_final_non_black{0};

DcpPixelDiag::PixelFormat ToDiagFormat(vk::Format format) noexcept {
    switch (format) {
    case vk::Format::eR8G8B8A8Unorm:
        return DcpPixelDiag::PixelFormat::R8G8B8A8Unorm;
    case vk::Format::eR8G8B8A8Srgb:
        return DcpPixelDiag::PixelFormat::R8G8B8A8Srgb;
    case vk::Format::eB8G8R8A8Unorm:
        return DcpPixelDiag::PixelFormat::B8G8R8A8Unorm;
    case vk::Format::eB8G8R8A8Srgb:
        return DcpPixelDiag::PixelFormat::B8G8R8A8Srgb;
    case vk::Format::eA2B10G10R10UnormPack32:
        return DcpPixelDiag::PixelFormat::A2B10G10R10Unorm;
    case vk::Format::eA2R10G10B10UnormPack32:
        return DcpPixelDiag::PixelFormat::A2R10G10B10Unorm;
    case vk::Format::eR16G16B16A16Sfloat:
        return DcpPixelDiag::PixelFormat::R16G16B16A16Sfloat;
    default:
        return DcpPixelDiag::PixelFormat::Unknown;
    }
}

const char* LayoutName(vk::ImageLayout layout) noexcept {
    switch (layout) {
    case vk::ImageLayout::eUndefined:
        return "Undefined";
    case vk::ImageLayout::eGeneral:
        return "General";
    case vk::ImageLayout::eColorAttachmentOptimal:
        return "ColorAttachment";
    case vk::ImageLayout::eShaderReadOnlyOptimal:
        return "ShaderReadOnly";
    case vk::ImageLayout::eTransferSrcOptimal:
        return "TransferSrc";
    case vk::ImageLayout::eTransferDstOptimal:
        return "TransferDst";
    case vk::ImageLayout::ePresentSrcKHR:
        return "PresentSrc";
    default:
        return "Other";
    }
}

bool WriteRgbPng(const std::string& path, u32 width, u32 height, const u8* rgba) {
    if (!rgba || width == 0 || height == 0 || width > 8192 || height > 8192) {
        return false;
    }
    std::vector<u8> rgb(size_t(width) * height * 3u);
    DcpPixelDiag::DropAlpha(rgba, size_t(width) * height, rgb.data());
    size_t png_len = 0;
    void* png_data = tdefl_write_image_to_png_file_in_memory_ex(
        rgb.data(), static_cast<int>(width), static_cast<int>(height), 3, &png_len, 1, MZ_FALSE);
    if (!png_data || png_len == 0) {
        if (png_data) {
            mz_free(png_data);
        }
        return false;
    }
    FILE* f = std::fopen(path.c_str(), "wb");
    const bool ok = f && std::fwrite(png_data, 1, png_len, f) == png_len;
    if (f) {
        std::fclose(f);
    }
    mz_free(png_data);
    return ok;
}

} // namespace

void SetOutputDirectory(const char* dir, const char* session_log_path) {
    std::scoped_lock lock{g_mutex};
    g_output_dir = (dir && dir[0]) ? std::string(dir) : std::string();
    g_session = std::string(DcpPixelDiag::SessionTag(session_log_path ? session_log_path : ""));
    if (!g_output_dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(g_output_dir, ec);
    }
}

bool Enabled() {
#ifdef __ANDROID__
    return true;
#else
    static const bool env_on = [] {
        const char* v = std::getenv("DCP_PIXEL_DIAG");
        return v && v[0] == '1';
    }();
    return env_on;
#endif
}

void CountDraw() {
    g_draw_calls.fetch_add(1, std::memory_order_relaxed);
}

void CountShaderTranslated() {
    g_shaders_translated.fetch_add(1, std::memory_order_relaxed);
}

void CountPipelineCreated() {
    g_pipelines_created.fetch_add(1, std::memory_order_relaxed);
}

void CountTextureUpload(bool bc_decompressed) {
    g_texture_uploads.fetch_add(1, std::memory_order_relaxed);
    if (bc_decompressed) {
        g_bc_uploads.fetch_add(1, std::memory_order_relaxed);
    }
}

PixelDiagCounters GetCounters() {
    return {
        .draw_calls = g_draw_calls.load(std::memory_order_relaxed),
        .shaders_translated = g_shaders_translated.load(std::memory_order_relaxed),
        .pipelines_created = g_pipelines_created.load(std::memory_order_relaxed),
        .texture_uploads = g_texture_uploads.load(std::memory_order_relaxed),
        .bc_uploads = g_bc_uploads.load(std::memory_order_relaxed),
        .guest_non_black_samples = g_guest_non_black.load(std::memory_order_relaxed),
        .final_non_black_samples = g_final_non_black.load(std::memory_order_relaxed),
    };
}

int BeginFlipSample(double* elapsed_out) {
    if (!Enabled()) {
        return -1;
    }
    std::scoped_lock lock{g_mutex};
    const auto now = Clock::now();
    if (!g_started) {
        g_started = true;
        g_first_flip_time = now;
    }
    const double elapsed = std::chrono::duration<double>(now - g_first_flip_time).count();
    if (elapsed_out) {
        *elapsed_out = elapsed;
    }
    const int slot = g_schedule.PollSlot(elapsed);
    if (slot >= 0) {
        g_pending_guest_rt_slot.store(slot, std::memory_order_release);
    }
    return slot;
}

int PendingGuestRtSample() {
    return g_pending_guest_rt_slot.load(std::memory_order_acquire);
}

void CaptureImage(const Instance& instance, Scheduler& scheduler, DcpPixelDiag::Stage stage,
                  int sample_index, double elapsed_sec, vk::Image image, vk::Format vk_format,
                  vk::Extent2D extent, vk::ImageLayout current_layout, u64 guest_address,
                  u64 resource_id, u32 mip_level, u32 array_layer) {
    if (!Enabled() || sample_index < 0 || !image || extent.width == 0 || extent.height == 0) {
        return;
    }
    if (stage == DcpPixelDiag::Stage::GuestColorAttachment) {
        int expected = sample_index;
        if (!g_pending_guest_rt_slot.compare_exchange_strong(expected, -1,
                                                             std::memory_order_acq_rel)) {
            return;
        }
    }

    const DcpPixelDiag::PixelFormat diag_fmt = ToDiagFormat(vk_format);
    const u32 bpp = DcpPixelDiag::BytesPerPixel(diag_fmt);
    if (bpp == 0) {
        std::printf("PixelDiag: stage=%s sample=%d skipped unsupported vk_format=%s size=%ux%u\n",
                    DcpPixelDiag::StageName(stage), sample_index, vk::to_string(vk_format).c_str(),
                    extent.width, extent.height);
        return;
    }

    const u64 copy_bytes = u64(extent.width) * extent.height * bpp;
    const u32 row_pitch = extent.width * bpp;
    const VmaAllocator allocator = instance.GetAllocator();

    const VkBufferCreateInfo bci{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = copy_bytes,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer staging_buf = VK_NULL_HANDLE;
    VmaAllocation staging_alloc = VK_NULL_HANDLE;
    VmaAllocationInfo alloc_info{};
    if (vmaCreateBuffer(allocator, &bci, &aci, &staging_buf, &staging_alloc, &alloc_info) !=
            VK_SUCCESS ||
        !alloc_info.pMappedData) {
        std::printf("PixelDiag: stage=%s sample=%d staging alloc failed (%llu bytes)\n",
                    DcpPixelDiag::StageName(stage), sample_index,
                    static_cast<unsigned long long>(copy_bytes));
        if (staging_buf) {
            vmaDestroyBuffer(allocator, staging_buf, staging_alloc);
        }
        return;
    }

    scheduler.EndRendering();
    const vk::CommandBuffer cmdbuf = scheduler.CommandBuffer();
    const vk::ImageSubresourceRange range{
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = mip_level,
        .levelCount = 1,
        .baseArrayLayer = array_layer,
        .layerCount = 1,
    };
    const vk::ImageMemoryBarrier to_src{
        .srcAccessMask = vk::AccessFlagBits::eMemoryWrite | vk::AccessFlagBits::eColorAttachmentWrite |
                         vk::AccessFlagBits::eTransferWrite | vk::AccessFlagBits::eShaderWrite,
        .dstAccessMask = vk::AccessFlagBits::eTransferRead,
        .oldLayout = current_layout,
        .newLayout = vk::ImageLayout::eTransferSrcOptimal,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = range,
    };
    cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands,
                           vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, to_src);

    const vk::BufferImageCopy region{
        .bufferOffset = 0,
        .bufferRowLength = 0,
        .bufferImageHeight = 0,
        .imageSubresource =
            {
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .mipLevel = mip_level,
                .baseArrayLayer = array_layer,
                .layerCount = 1,
            },
        .imageOffset = {0, 0, 0},
        .imageExtent = {extent.width, extent.height, 1},
    };
    cmdbuf.copyImageToBuffer(image, vk::ImageLayout::eTransferSrcOptimal, vk::Buffer{staging_buf},
                             region);

    const vk::ImageMemoryBarrier restore{
        .srcAccessMask = vk::AccessFlagBits::eTransferRead,
        .dstAccessMask = vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite,
        .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
        .newLayout = current_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = range,
    };
    cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                           vk::PipelineStageFlagBits::eAllCommands, {}, {}, {}, restore);

    // Wait for GPU copy completion and invalidate host-cached staging memory before CPU read.
    scheduler.Finish();
    vmaInvalidateAllocation(allocator, staging_alloc, 0, VK_WHOLE_SIZE);

    std::vector<u8> rgba(size_t(extent.width) * extent.height * 4u);
    const bool converted = DcpPixelDiag::ConvertToRgba8(
        diag_fmt, static_cast<const u8*>(alloc_info.pMappedData), size_t(copy_bytes), extent.width,
        extent.height, row_pitch, rgba.data(), rgba.size());
    vmaDestroyBuffer(allocator, staging_buf, staging_alloc);

    if (!converted) {
        std::printf("PixelDiag: stage=%s sample=%d format conversion failed\n",
                    DcpPixelDiag::StageName(stage), sample_index);
        return;
    }

    const DcpPixelDiag::PixelStats stats =
        DcpPixelDiag::ComputeStats(rgba.data(), extent.width, extent.height);

    const char* changed = "first";
    std::string png_name = "none";
    std::string png_full_path;
    {
        std::scoped_lock lock{g_mutex};
        changed = g_schedule.RecordChecksum(stage, stats.checksum);
        if (!g_output_dir.empty() && g_schedule.TryReservePngSlot()) {
            char fname[96];
            DcpPixelDiag::FormatPngName(fname, sizeof(fname), g_session, sample_index, stage);
            png_name = fname;
            png_full_path = g_output_dir + "/" + png_name;
        }
    }

    if (!png_full_path.empty() && !WriteRgbPng(png_full_path, extent.width, extent.height, rgba.data())) {
        png_name = "write_failed";
    }

    if (stats.HasVisibleContent()) {
        if (stage == DcpPixelDiag::Stage::GuestColorAttachment ||
            stage == DcpPixelDiag::Stage::VideoOutSource) {
            g_guest_non_black.fetch_add(1, std::memory_order_relaxed);
            DCP_GPU_MILESTONE("non-black guest image detected");
        } else if (stage == DcpPixelDiag::Stage::SwapchainPrePresent) {
            g_final_non_black.fetch_add(1, std::memory_order_relaxed);
            DCP_GPU_MILESTONE("non-black final presentation image detected");
            std::scoped_lock lock{g_mutex};
            g_schedule.StopAfterVisibleFrame();
        }
    }

    char subres[32];
    std::snprintf(subres, sizeof(subres), "mip%u/layer%u", mip_level, array_layer);
    const DcpPixelDiag::CaptureMeta meta{
        .stage = stage,
        .sample_index = sample_index,
        .elapsed_sec = elapsed_sec,
        .guest_address = guest_address,
        .resource_id = resource_id,
        .width = extent.width,
        .height = extent.height,
        .format = diag_fmt,
        .row_pitch = row_pitch,
        .layout = LayoutName(current_layout),
        .subresource = subres,
        .sync_state = "gpu_finished+invalidated",
        .changed = changed,
        .png_name = png_name.c_str(),
    };
    char line[512];
    DcpPixelDiag::FormatReport(meta, stats, line, sizeof(line));
    const PixelDiagCounters c = GetCounters();
    std::printf("%s | draws=%llu shaders=%llu pipes=%llu tex=%llu bc=%llu\n", line,
                static_cast<unsigned long long>(c.draw_calls),
                static_cast<unsigned long long>(c.shaders_translated),
                static_cast<unsigned long long>(c.pipelines_created),
                static_cast<unsigned long long>(c.texture_uploads),
                static_cast<unsigned long long>(c.bc_uploads));
    std::fflush(stdout);
}

void LogPreRotateSummary(u32 transform, vk::Extent2D display_extent, vk::Extent2D swap_extent,
                         u32 frame_w, u32 frame_h, s32 dst_x, s32 dst_y, u32 dst_w, u32 dst_h,
                         bool pre_rotate_pass_active) {
    if (!Enabled() || g_logged_prerotate.exchange(true, std::memory_order_relaxed)) {
        return;
    }
    std::printf("PixelDiag: present_geometry transform=%#x display=%ux%u swapchain=%ux%u "
                "frame=%ux%u rotated_dst=(%d,%d %ux%u) pre_rotate_pass=%s\n",
                transform, display_extent.width, display_extent.height, swap_extent.width,
                swap_extent.height, frame_w, frame_h, dst_x, dst_y, dst_w, dst_h,
                pre_rotate_pass_active ? "yes" : "no");
    std::fflush(stdout);
}

} // namespace Vulkan::PixelDiag
