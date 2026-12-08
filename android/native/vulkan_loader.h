// SPDX-License-Identifier: GPL-2.0-or-later
// The process's selected Vulkan driver (vulkan_driver.h), opened at runtime so the package starts without Vulkan.
#pragma once

#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>

#include <string>

namespace DcpVulkan {

#define DCP_VK_GLOBAL(X) X(vkCreateInstance) X(vkEnumerateInstanceExtensionProperties) X(vkEnumerateInstanceVersion)

#define DCP_VK_INSTANCE(X)                                                                                             \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties)                                \
    X(vkGetPhysicalDeviceProperties2) X(vkGetPhysicalDeviceFeatures) X(vkGetPhysicalDeviceFeatures2)                   \
    X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties)                                 \
    X(vkEnumerateDeviceExtensionProperties) X(vkGetPhysicalDeviceFormatProperties) X(vkCreateDevice)                   \
    X(vkGetDeviceProcAddr) X(vkCreateAndroidSurfaceKHR) X(vkDestroySurfaceKHR)                                         \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)                               \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR)

#define DCP_VK_DEVICE(X)                                                                                               \
    X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR)        \
    X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) X(vkQueuePresentKHR) X(vkQueueSubmit)                          \
    X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateRenderPass) X(vkDestroyRenderPass) X(vkCreateFramebuffer)     \
    X(vkDestroyFramebuffer) X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers)                 \
    X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkResetCommandBuffer) X(vkCmdBeginRenderPass)                      \
    X(vkCmdEndRenderPass) X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkCreateFence) X(vkDestroyFence)                \
    X(vkWaitForFences) X(vkResetFences) X(vkCmdClearAttachments) X(vkCreateImage) X(vkDestroyImage)                  \
    X(vkGetImageMemoryRequirements) X(vkBindImageMemory) X(vkCreateBuffer) X(vkDestroyBuffer)                          \
    X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkAllocateMemory) X(vkFreeMemory) X(vkMapMemory)          \
    X(vkUnmapMemory) X(vkInvalidateMappedMemoryRanges) X(vkCmdCopyImageToBuffer) X(vkCmdPipelineBarrier)

#define DCP_VK_DECLARE(name) extern PFN_##name name;
DCP_VK_GLOBAL(DCP_VK_DECLARE)
DCP_VK_INSTANCE(DCP_VK_DECLARE)
DCP_VK_DEVICE(DCP_VK_DECLARE)
#undef DCP_VK_DECLARE

// Loads the selected driver and the global entry points. false with the reason in `error`.
bool LoadLoader(std::string& error);
void LoadInstance(VkInstance instance);
void LoadDevice(VkDevice device);
uint32_t LoaderVersion();
std::string VersionText(uint32_t version);

} // namespace DcpVulkan
