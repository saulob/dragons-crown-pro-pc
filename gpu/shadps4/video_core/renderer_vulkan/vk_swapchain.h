// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <mutex>
#include <string>
#include <vector>
#include "common/types.h"
#include "dcp_present.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Frontend {
class WindowSDL;
}

namespace Vulkan {

class Instance;
class Scheduler;

class Swapchain {
public:
    explicit Swapchain(const Instance& instance, const Frontend::WindowSDL& window);
    ~Swapchain();

    /// Creates (or recreates) the swapchain with a given size. False, with the old swapchain kept and a recreation
    /// pending, while the surface has no area (minimized window).
    bool Create(u32 width, u32 height);

    /// Recreates the swapchain with a given size and current surface; false as Create.
    bool Recreate(u32 width, u32 height);

    /// The swapchain is stale although Vulkan has not said so yet: recreate before the next acquire.
    void RequestRecreation();

    /// The surface can hold a swapchain (a minimized window on Windows has a 0x0 surface).
    bool SurfaceHasArea() const;

    /// The window replaced or destroyed the surface this swapchain uses (Android).
    bool SurfaceReplaced() const;

    /// Destroys the swapchain and its surface; the next Create binds the window's current one.
    void ReleaseSurface();

    /// Acquires the next image in the swapchain.
    bool AcquireNextImage();

    /// Presents the current image and move to the next one
    bool Present();

    vk::SurfaceKHR GetSurface() const {
        return surface;
    }

    vk::Image Image() const {
        return images[image_index];
    }

    vk::ImageView ImageView() const {
        return images_view[image_index];
    }

    vk::SurfaceFormatKHR GetSurfaceFormat() const {
        return surface_format;
    }

    vk::SwapchainKHR GetHandle() const {
        return swapchain;
    }

    u32 GetWidth() const {
        return width;
    }

    u32 GetHeight() const {
        return height;
    }

    u32 GetImageCount() const {
        return image_count;
    }

    u32 GetGeneration() const {
        return generation;
    }

    u32 GetFrameIndex() const {
        return frame_index;
    }

    vk::Extent2D GetExtent() const {
        return extent;
    }

    /// Upright display-oriented extent (differs from GetExtent() on 90/270 Android pre-rotation).
    vk::Extent2D GetDisplayExtent() const {
        return display_extent.width && display_extent.height ? display_extent : extent;
    }

    vk::SurfaceTransformFlagBitsKHR GetTransform() const {
        return transform;
    }

    bool NeedsRecreation() const {
        return health.NeedsRecreation();
    }

    [[nodiscard]] vk::Semaphore GetImageAcquiredSemaphore() const {
        return image_acquired[frame_index];
    }

    [[nodiscard]] vk::Semaphore GetPresentReadySemaphore() const {
        return present_ready[image_index];
    }

    bool HasHDR() const {
        return supports_hdr;
    }

    void SetHDR(bool hdr);

    /// VSync from the settings (DcpSettings::vsync); recreates the swapchain when it changed.
    /// Present thread only.
    void UpdateVsync();

    bool GetHDR() const {
        return needs_hdr;
    }

private:
    /// Selects the best available swapchain image format
    void FindPresentFormat();

    /// False while the window has no surface.
    bool BindSurface();

    /// Selects the best available present mode
    void FindPresentMode();

    /// Sets the surface properties according to device capabilities
    void SetSurfaceProperties();

    /// Destroys current swapchain resources
    void Destroy();

    /// Performs creation of image views and framebuffers from the swapchain images
    void SetupImages();

    /// Creates the image acquired and present ready semaphores
    void RefreshSemaphores();

    void LogImages();
    void LogCreation();
    void PublishHealth();
    static void ReportFatalResult(vk::Result result);

    void DescribeSurface(const vk::SurfaceCapabilitiesKHR& capabilities);
    void ReportResult(bool presenting, vk::Result result);

    static DcpPresent::SwapResult AcquireResult(vk::Result result);
    static DcpPresent::SwapResult PresentResult(vk::Result result);
    void LogKeptSuboptimal(DcpPresent::SwapResult kind, DcpPresent::SwapStep step);

private:
    const Instance& instance;
    const Frontend::WindowSDL& window;
    vk::SwapchainKHR swapchain{};
    vk::SurfaceKHR surface{};
    u32 surface_generation = 0;
    const bool gamescope; ///< Gamescope session: low-latency image count
    vk::SurfaceFormatKHR surface_format;
    vk::Format view_format;
    vk::PresentModeKHR present_mode;
    bool vsync = true; ///< the setting present_mode was chosen for
    vk::Extent2D extent;
    vk::Extent2D display_extent;
    vk::SurfaceTransformFlagBitsKHR transform;
    vk::CompositeAlphaFlagBitsKHR composite_alpha;
    std::vector<vk::Image> images;
    std::vector<vk::ImageView> images_view;
    std::vector<vk::Semaphore> image_acquired;
    std::vector<vk::Semaphore> present_ready;
    u32 width = 0;
    u32 height = 0;
    u32 image_count = 0; ///< what the swapchain returned, not what was requested
    u32 requested_images = 0;
    u32 surface_min_images = 0;
    u32 surface_max_images = 0;
    bool logged_modes = false;
    std::string logged_images;
    u32 image_index = 0;
    u32 frame_index = 0;
    u32 generation = 0; ///< swapchains created so far, for diagnostics
    DcpPresent::SwapchainHealth health;
    bool logged_kept_suboptimal = false;
    std::string surface_summary;
    unsigned logged_creations = 0;
    DcpPresent::ResultReporter acquire_reporter;
    DcpPresent::ResultReporter present_reporter;
    bool needs_hdr = false;    // The game requested HDR swapchain
    bool supports_hdr = false; // SC supports HDR output
};

} // namespace Vulkan
