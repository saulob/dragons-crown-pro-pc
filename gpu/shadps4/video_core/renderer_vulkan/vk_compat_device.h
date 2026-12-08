// SPDX-License-Identifier: GPL-2.0-or-later
// The Vulkan side of the compatibility profiles: version-correct capability queries, the requested
// profile, and the dispatch entries (extension aliases and fallbacks) a 1.2 or 1.1 device uses.
#pragma once

#include <memory>
#include <span>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "dcp_vulkan_compat.h"
#include "video_core/renderer_vulkan/vk_compat_sync.h"

namespace Vulkan::Compat {

struct Request {
    VulkanCompat::Profile profile = VulkanCompat::Profile::Auto;
    VulkanCompat::Overrides overrides{};
    /// DCP_VULKAN_PROFILE or DCP_VULKAN_FALLBACKS replaced the saved setting.
    bool development = false;
};

/// The Vulkan level the Renderer setting names, overridden by DCP_VULKAN_PROFILE and DCP_VULKAN_FALLBACKS.
Request ReadRequest();

/// A saved profile with the development overrides applied (the launcher passes its own setting).
Request RequestFor(VulkanCompat::Profile saved);

/// vkEnumerateInstanceVersion, or 1.0 for a loader without it.
u32 LoaderVersion();

/// Feature bits, extensions and queues read with structures valid for the device's effective
/// version (`instance_version` is what its instance requested).
VulkanCompat::DeviceInfo QueryDeviceInfo(vk::PhysicalDevice physical, u32 loader_version, u32 instance_version);

VulkanCompat::Decision Evaluate(vk::PhysicalDevice physical, u32 loader_version, u32 instance_version,
                                const Request& request);

/// The Vulkan 1.1, 1.2 and 1.3 property values the renderer reads, from the structures this
/// device may be asked for.
struct Properties {
    vk::PhysicalDeviceVulkan11Properties vk11{};
    vk::PhysicalDeviceVulkan12Properties vk12{};
    vk::PhysicalDeviceVulkan13Properties vk13{};
    vk::PhysicalDevicePushDescriptorPropertiesKHR push_descriptor{};
};
Properties QueryProperties(vk::PhysicalDevice physical, const VulkanCompat::DeviceInfo& info,
                           const VulkanCompat::Decision& decision);

/// Format properties in the 64-bit form, also on devices without VK_KHR_format_feature_flags2.
vk::FormatProperties3 QueryFormatProperties(vk::PhysicalDevice physical, vk::Format format, bool flags2,
                                            const vk::PhysicalDeviceFeatures& features);

/// Owns the fallback state of a 1.2 or 1.1 device (render passes standing in for dynamic
/// rendering, descriptor pools standing in for push descriptors). One per device.
class Runtime {
public:
    Runtime(const VulkanCompat::Decision& decision, vk::Device device, VulkanCompat::Sync::StageSupport stages);
    ~Runtime();
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    /// Points the default dispatcher's core 1.2/1.3 entries at their extension equivalents or at
    /// the fallbacks. Call once, right after the dispatcher was initialised for the device.
    bool Install(std::string* error = nullptr);

    /// A render pass the given attachment formats are compatible with, when dynamic rendering is
    /// emulated (for code that creates pipelines outside the dispatcher, such as ImGui); else null.
    vk::RenderPass CompatibleRenderPass(std::span<const vk::Format> colors, vk::Format depth_stencil) const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl;
};

/// Checks that every Vulkan command required by the negotiated decision is populated in `d`.
/// Returns an empty string when complete, or a message naming the missing entry points.
std::string ValidateDispatch(const VulkanCompat::Decision& decision,
                             const vk::detail::DispatchLoaderDynamic& d);

/// The active device's runtime, or null on the Vulkan 1.3 profile.
Runtime* Active();

} // namespace Vulkan::Compat
