// SPDX-License-Identifier: GPL-2.0-or-later
#include "vulkan_smoke.h"

#include "dcp_android_log.h"
#include "vulkan_loader.h"
#include "vulkan_smoke_model.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace DcpVulkan;

static_assert(DcpSmoke::kSuccess == VK_SUCCESS && DcpSmoke::kNotReady == VK_NOT_READY && DcpSmoke::kTimeout == VK_TIMEOUT &&
              DcpSmoke::kSuboptimal == VK_SUBOPTIMAL_KHR && DcpSmoke::kOutOfDate == VK_ERROR_OUT_OF_DATE_KHR &&
              DcpSmoke::kSurfaceLost == VK_ERROR_SURFACE_LOST_KHR);

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kSlice = std::chrono::milliseconds(100);
constexpr uint64_t kSliceNs = 100'000'000ull;
constexpr int kFenceSlices = 50; // 5 s for one clear means the GPU is stuck
constexpr auto kVisibleLimit = std::chrono::seconds(60);
constexpr auto kReleaseLimit = std::chrono::milliseconds(1500);
constexpr uint32_t kReadbackWidth = 256, kReadbackHeight = 144;
constexpr uint64_t kReadbackFrame = 9876543210ull;
constexpr unsigned kLoggedEvents = 20;

struct Shared {
    std::mutex mutex;
    std::condition_variable cv;
    ANativeWindow* window = nullptr; // the UI thread's current surface (own reference)
    uint64_t serial = 0;
    bool rendering = false; // the render thread holds the current window
    bool visible = false;
    bool stop = false;
    bool done = false;
    std::string state = "waiting for a surface";
    uint64_t acquired = 0, submitted = 0, presented_ok = 0, presented_suboptimal = 0;
    unsigned acquire_suboptimal = 0, surfaces = 0, swapchains = 0, surface_lost = 0, pauses = 0;
    unsigned recreations[4] = {}; // by DcpSmoke::Recreate
    double active_seconds = 0;
    std::string readback = "not run";
    std::string config;
    std::string error;

    // A new test keeps the surface and visibility the UI thread already reported.
    void Reset() {
        stop = done = rendering = false;
        state = "waiting for a surface";
        acquired = submitted = presented_ok = presented_suboptimal = 0;
        acquire_suboptimal = surfaces = swapchains = surface_lost = pauses = 0;
        std::fill(std::begin(recreations), std::end(recreations), 0u);
        active_seconds = 0;
        readback = "not run";
        config.clear();
        error.clear();
    }
    uint64_t Presentations() const { return presented_ok + presented_suboptimal; }
};
Shared g;
std::thread g_thread;
std::mutex g_control; // start/stop

std::string Fail(const char* what, VkResult r) {
    return std::string(what) + " failed (VkResult " + std::to_string(static_cast<int>(r)) + ")";
}

void Count(unsigned Shared::*counter, const char* what) {
    unsigned n;
    {
        std::scoped_lock lock {g.mutex};
        n = ++(g.*counter);
    }
    if (n <= kLoggedEvents) dcp_log("Vulkan smoke test: %s (%u)", what, n);
}

VkClearValue Clear(DcpSmoke::Color c) {
    VkClearValue v {};
    v.color.float32[0] = c.r / 255.0f;
    v.color.float32[1] = c.g / 255.0f;
    v.color.float32[2] = c.b / 255.0f;
    v.color.float32[3] = c.a / 255.0f;
    return v;
}

template <typename T>
T Add(T Shared::*counter, T amount = 1) {
    std::scoped_lock lock {g.mutex};
    return g.*counter += amount;
}

// One vkCmdClearAttachments per run of equal colors, inside a render pass whose load op cleared the background.
// `picture` is the upright size; the rectangles land pre-rotated by `pre_transform`.
void DrawPattern(VkCommandBuffer cmd, uint64_t frame, VkExtent2D picture, uint32_t pre_transform) {
    DcpSmoke::Rect rects[DcpSmoke::kMaxRects];
    const size_t n = DcpSmoke::OrientedPattern(frame, picture.width, picture.height, pre_transform, rects);
    std::vector<VkClearRect> batch;
    for (size_t i = 0; i < n;) {
        size_t j = i;
        batch.clear();
        for (; j < n && std::memcmp(&rects[j].color, &rects[i].color, sizeof(DcpSmoke::Color)) == 0; ++j)
            batch.push_back({{{rects[j].x, rects[j].y}, {rects[j].w, rects[j].h}}, 0, 1});
        VkClearAttachment attachment {VK_IMAGE_ASPECT_COLOR_BIT, 0, Clear(rects[i].color)};
        vkCmdClearAttachments(cmd, 1, &attachment, static_cast<uint32_t>(batch.size()), batch.data());
        i = j;
    }
}

class Renderer {
public:
    std::string CreateInstance() {
        std::string error;
        if (!LoadLoader(error)) return error;
        const char* ext[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
        VkApplicationInfo app {};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.pApplicationName = "Dragon's Crown Pro PC (Vulkan smoke test)";
        app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo ici {};
        ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ici.pApplicationInfo = &app;
        ici.enabledExtensionCount = 2;
        ici.ppEnabledExtensionNames = ext;
        const VkResult r = vkCreateInstance(&ici, nullptr, &instance_);
        if (r != VK_SUCCESS) return Fail("vkCreateInstance", r);
        LoadInstance(instance_);
        return {};
    }

    std::string CreateSurface(ANativeWindow* window) {
        window_ = window;
        VkAndroidSurfaceCreateInfoKHR sci {};
        sci.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
        sci.window = window;
        const VkResult r = vkCreateAndroidSurfaceKHR(instance_, &sci, nullptr, &surface_);
        if (r != VK_SUCCESS) return Fail("vkCreateAndroidSurfaceKHR", r);
        Count(&Shared::surfaces, "surface created");
        if (device_) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(physical_, family_, surface_, &present);
            return present ? std::string() : "the new surface cannot be presented from the chosen queue";
        }
        std::string error = CreateDevice();
        if (error.empty()) Readback();
        return error;
    }

    std::string CreateSwapchain() {
        VkSurfaceCapabilitiesKHR caps {};
        VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps);
        if (r != VK_SUCCESS) return Fail("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", r);
        uint32_t count = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(count);
        if (count) vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, formats.data());
        if (formats.empty()) return "the surface reports no formats";
        VkSurfaceFormatKHR chosen = formats[0];
        for (const auto& f : formats)
            if (f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM) chosen = f;
        VkExtent2D surface = caps.currentExtent;
        if (surface.width == UINT32_MAX) {
            surface.width = static_cast<uint32_t>(ANativeWindow_getWidth(window_));
            surface.height = static_cast<uint32_t>(ANativeWindow_getHeight(window_));
        }
        if (!surface.width || !surface.height) { // hidden: no swapchain until the surface has a size again
            DestroySwapchain();
            return {};
        }
        const uint32_t pre = DcpSmoke::ChoosePreTransform(caps.currentTransform, caps.supportedTransforms);
        const DcpSmoke::Size image = DcpSmoke::ImageSize({surface.width, surface.height}, pre);
        const VkExtent2D extent {std::clamp(image.width, caps.minImageExtent.width, caps.maxImageExtent.width),
                                 std::clamp(image.height, caps.minImageExtent.height, caps.maxImageExtent.height)};
        VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        for (VkCompositeAlphaFlagBitsKHR a : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR})
            if (caps.supportedCompositeAlpha & a) {
                alpha = a;
                break;
            }
        VkSwapchainKHR old = swapchain_;
        VkSwapchainCreateInfoKHR sci {};
        sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        sci.surface = surface_;
        sci.minImageCount = std::max(caps.minImageCount, 2u);
        if (caps.maxImageCount && sci.minImageCount > caps.maxImageCount) sci.minImageCount = caps.maxImageCount;
        sci.imageFormat = chosen.format;
        sci.imageColorSpace = chosen.colorSpace;
        sci.imageExtent = extent;
        sci.imageArrayLayers = 1;
        sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        sci.preTransform = static_cast<VkSurfaceTransformFlagBitsKHR>(pre);
        sci.compositeAlpha = alpha;
        sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        sci.clipped = VK_TRUE;
        sci.oldSwapchain = old;
        r = vkCreateSwapchainKHR(device_, &sci, nullptr, &swapchain_);
        // The last present of the old swapchain may still wait on its semaphores; no fence covers presentation.
        if (old) vkDeviceWaitIdle(device_);
        ReleaseImages();
        if (old) vkDestroySwapchainKHR(device_, old, nullptr);
        if (r != VK_SUCCESS) {
            swapchain_ = VK_NULL_HANDLE;
            return Fail("vkCreateSwapchainKHR", r);
        }
        if (format_ != chosen.format && render_pass_) {
            vkDestroyRenderPass(device_, render_pass_, nullptr);
            render_pass_ = VK_NULL_HANDLE;
        }
        format_ = chosen.format;
        extent_ = extent;
        picture_ = DcpSmoke::SwapsAxes(pre) ? VkExtent2D {extent.height, extent.width} : extent;
        pre_transform_ = pre;
        if (!render_pass_ && (r = MakeRenderPass(format_, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, &render_pass_)) != VK_SUCCESS)
            return Fail("vkCreateRenderPass", r);

        uint32_t images_count = 0;
        vkGetSwapchainImagesKHR(device_, swapchain_, &images_count, nullptr);
        std::vector<VkImage> images(images_count);
        vkGetSwapchainImagesKHR(device_, swapchain_, &images_count, images.data());
        for (VkImage image : images) {
            VkImageView view = VK_NULL_HANDLE;
            VkFramebuffer fb = VK_NULL_HANDLE;
            if ((r = MakeTarget(image, format_, extent_, render_pass_, &view, &fb)) != VK_SUCCESS)
                return Fail("swapchain image view or framebuffer", r);
            views_.push_back(view);
            framebuffers_.push_back(fb);
        }
        // One render-finished semaphore per image: an image is not acquired again before its present consumed it.
        VkSemaphoreCreateInfo semi {};
        semi.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        rendered_.assign(images_count, VK_NULL_HANDLE);
        if (vkCreateSemaphore(device_, &semi, nullptr, &acquired_) != VK_SUCCESS) return "cannot create semaphores";
        for (VkSemaphore& s : rendered_)
            if (vkCreateSemaphore(device_, &semi, nullptr, &s) != VK_SUCCESS) return "cannot create semaphores";
        policy_.Built({surface.width, surface.height, static_cast<uint32_t>(caps.currentTransform)});
        if (policy_.Looping()) return "swapchain recreation loop: no frame was presented by the last swapchains";
        Count(&Shared::swapchains, "swapchain created");
        char config[256];
        std::snprintf(config, sizeof(config),
                      "surface %ux%u, image %ux%u, format %d, surface transform %#x, preTransform %#x "
                      "(supported %#x), %u images",
                      surface.width, surface.height, extent_.width, extent_.height, static_cast<int>(format_),
                      static_cast<unsigned>(caps.currentTransform), pre,
                      static_cast<unsigned>(caps.supportedTransforms), images_count);
        dcp_log("Vulkan smoke test: swapchain %s", config);
        std::scoped_lock lock {g.mutex};
        g.config = config;
        return {};
    }

    bool HasSwapchain() const { return swapchain_ != VK_NULL_HANDLE; }

    // Why the swapchain must be rebuilt before the next frame: out of date, or the surface's extent or transform
    // changed (rotation, resize). A hidden surface without a swapchain gets one once it has a size again.
    DcpSmoke::Recreate NeedsNewSwapchain() {
        VkSurfaceCapabilitiesKHR caps {};
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps) != VK_SUCCESS) return policy_.Pending();
        if (!swapchain_)
            return caps.currentExtent.width && caps.currentExtent.height ? DcpSmoke::Recreate::Extent
                                                                         : DcpSmoke::Recreate::None;
        policy_.Surface({caps.currentExtent.width, caps.currentExtent.height, static_cast<uint32_t>(caps.currentTransform)});
        return policy_.Pending();
    }

    void ResetPolicy() { policy_ = DcpSmoke::SwapchainPolicy {}; }

    DcpSmoke::Step Frame(uint64_t number, std::string& error) {
        VkResult r = vkWaitForFences(device_, 1, &fence_, VK_TRUE, kSliceNs);
        if (r == VK_TIMEOUT) {
            if (++fence_slices_ < kFenceSlices) return DcpSmoke::Step::Retry;
            error = "the GPU did not finish a frame within 5 s";
            return DcpSmoke::Step::Stop;
        }
        fence_slices_ = 0;
        if (r != VK_SUCCESS) {
            error = Fail("vkWaitForFences", r);
            return DcpSmoke::Step::Stop;
        }
        uint32_t index = 0;
        r = vkAcquireNextImageKHR(device_, swapchain_, kSliceNs, acquired_, VK_NULL_HANDLE, &index);
        DcpSmoke::Step step = DcpSmoke::AfterAcquire(r);
        if (r == VK_SUBOPTIMAL_KHR) Count(&Shared::acquire_suboptimal, "acquire suboptimal (image kept)");
        if (r == VK_ERROR_OUT_OF_DATE_KHR) policy_.OutOfDate();
        if (step != DcpSmoke::Step::Render) {
            if (step == DcpSmoke::Step::Stop) error = Fail("vkAcquireNextImageKHR", r);
            return step;
        }
        Add(&Shared::acquired, uint64_t {1});
        vkResetFences(device_, 1, &fence_);
        vkResetCommandBuffer(cmd_, 0);
        VkCommandBufferBeginInfo bi {};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd_, &bi);
        BeginPass(render_pass_, framebuffers_[index], extent_);
        DrawPattern(cmd_, number, picture_, pre_transform_);
        vkCmdEndRenderPass(cmd_);
        vkEndCommandBuffer(cmd_);
        const VkPipelineStageFlags wait = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSemaphore rendered = rendered_[index];
        VkSubmitInfo si {};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &acquired_;
        si.pWaitDstStageMask = &wait;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd_;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &rendered;
        if ((r = vkQueueSubmit(queue_, 1, &si, fence_)) != VK_SUCCESS) {
            error = Fail("vkQueueSubmit", r);
            return DcpSmoke::Step::Stop;
        }
        Add(&Shared::submitted, uint64_t {1});
        VkPresentInfoKHR pi {};
        pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &rendered;
        pi.swapchainCount = 1;
        pi.pSwapchains = &swapchain_;
        pi.pImageIndices = &index;
        r = vkQueuePresentKHR(queue_, &pi);
        if (r == VK_SUCCESS) Add(&Shared::presented_ok, uint64_t {1});
        if (r == VK_SUBOPTIMAL_KHR) {
            if (Add(&Shared::presented_suboptimal, uint64_t {1}) <= kLoggedEvents) dcp_log("Vulkan smoke test: present suboptimal (swapchain kept)");
        }
        if (DcpSmoke::Presented(r)) policy_.Presented();
        if (r == VK_ERROR_OUT_OF_DATE_KHR) policy_.OutOfDate();
        step = DcpSmoke::AfterPresent(r);
        if (step == DcpSmoke::Step::Stop) error = Fail("vkQueuePresentKHR", r);
        return step;
    }

    // Waits for the last submission, bounded. false when the GPU never finished: nothing may be destroyed then.
    bool Idle() {
        if (!device_) return true;
        for (int i = 0; i < kFenceSlices; ++i) {
            const VkResult r = vkWaitForFences(device_, 1, &fence_, VK_TRUE, kSliceNs);
            if (r != VK_TIMEOUT) return r == VK_SUCCESS;
        }
        return false;
    }

    void DestroySwapchain() {
        ReleaseImages();
        if (swapchain_) vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }

    void DestroySurface() {
        DestroySwapchain();
        if (surface_) vkDestroySurfaceKHR(instance_, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
        window_ = nullptr;
    }

    void Destroy() {
        DestroySurface();
        if (device_) {
            if (render_pass_) vkDestroyRenderPass(device_, render_pass_, nullptr);
            if (fence_) vkDestroyFence(device_, fence_, nullptr);
            if (pool_) vkDestroyCommandPool(device_, pool_, nullptr);
            vkDestroyDevice(device_, nullptr);
        }
        if (instance_) vkDestroyInstance(instance_, nullptr);
        *this = Renderer {};
    }

private:
    std::string CreateDevice() {
        uint32_t count = 0;
        vkEnumeratePhysicalDevices(instance_, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        if (count) vkEnumeratePhysicalDevices(instance_, &count, devices.data());
        for (VkPhysicalDevice d : devices) {
            uint32_t families = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(d, &families, nullptr);
            std::vector<VkQueueFamilyProperties> props(families);
            vkGetPhysicalDeviceQueueFamilyProperties(d, &families, props.data());
            for (uint32_t i = 0; i < families && physical_ == VK_NULL_HANDLE; ++i) {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(d, i, surface_, &present);
                if ((props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                    physical_ = d;
                    family_ = i;
                }
            }
        }
        if (physical_ == VK_NULL_HANDLE) return "no device can present to this window";
        vkGetPhysicalDeviceMemoryProperties(physical_, &memory_);
        const float priority = 1.0f;
        VkDeviceQueueCreateInfo qci {};
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = family_;
        qci.queueCount = 1;
        qci.pQueuePriorities = &priority;
        const char* ext[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        VkDeviceCreateInfo dci {};
        dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        dci.enabledExtensionCount = 1;
        dci.ppEnabledExtensionNames = ext;
        VkResult r = vkCreateDevice(physical_, &dci, nullptr, &device_);
        if (r != VK_SUCCESS) return Fail("vkCreateDevice", r);
        LoadDevice(device_);
        vkGetDeviceQueue(device_, family_, 0, &queue_);
        VkCommandPoolCreateInfo pci {};
        pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pci.queueFamilyIndex = family_;
        if ((r = vkCreateCommandPool(device_, &pci, nullptr, &pool_)) != VK_SUCCESS) return Fail("vkCreateCommandPool", r);
        VkCommandBufferAllocateInfo cai {};
        cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cai.commandPool = pool_;
        cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cai.commandBufferCount = 1;
        if ((r = vkAllocateCommandBuffers(device_, &cai, &cmd_)) != VK_SUCCESS)
            return Fail("vkAllocateCommandBuffers", r);
        VkFenceCreateInfo fi {};
        fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if ((r = vkCreateFence(device_, &fi, nullptr, &fence_)) != VK_SUCCESS) return Fail("vkCreateFence", r);
        return {};
    }

    VkResult MakeRenderPass(VkFormat format, VkImageLayout final_layout, VkRenderPass* out) {
        VkAttachmentDescription color {};
        color.format = format;
        color.samples = VK_SAMPLE_COUNT_1_BIT;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color.finalLayout = final_layout;
        VkAttachmentReference ref {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass {};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &ref;
        VkSubpassDependency deps[2] {};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
        deps[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        VkRenderPassCreateInfo rpci {};
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = 1;
        rpci.pAttachments = &color;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &subpass;
        rpci.dependencyCount = final_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL ? 2 : 1;
        rpci.pDependencies = deps;
        return vkCreateRenderPass(device_, &rpci, nullptr, out);
    }

    VkResult MakeTarget(VkImage image, VkFormat format, VkExtent2D extent, VkRenderPass pass, VkImageView* view,
                        VkFramebuffer* fb) {
        VkImageViewCreateInfo vci {};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = format;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkResult r = vkCreateImageView(device_, &vci, nullptr, view);
        if (r != VK_SUCCESS) return r;
        VkFramebufferCreateInfo fci {};
        fci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fci.renderPass = pass;
        fci.attachmentCount = 1;
        fci.pAttachments = view;
        fci.width = extent.width;
        fci.height = extent.height;
        fci.layers = 1;
        return vkCreateFramebuffer(device_, &fci, nullptr, fb);
    }

    void BeginPass(VkRenderPass pass, VkFramebuffer fb, VkExtent2D extent) {
        const VkClearValue background = Clear(DcpSmoke::kBackground);
        VkRenderPassBeginInfo rbi {};
        rbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rbi.renderPass = pass;
        rbi.framebuffer = fb;
        rbi.renderArea.extent = extent;
        rbi.clearValueCount = 1;
        rbi.pClearValues = &background;
        vkCmdBeginRenderPass(cmd_, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    }

    int MemoryType(uint32_t bits, VkMemoryPropertyFlags want) const {
        for (uint32_t i = 0; i < memory_.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (memory_.memoryTypes[i].propertyFlags & want) == want) return static_cast<int>(i);
        return -1;
    }

    // Renders the pattern into an offscreen RGBA8 image and compares every pixel read back with the model: proof
    // that GPU output is correct, independent of whether presented frames reach the screen.
    void Readback() {
        VkSurfaceCapabilitiesKHR caps {};
        uint32_t pre = DcpSmoke::kIdentity;
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps) == VK_SUCCESS)
            pre = DcpSmoke::ChoosePreTransform(caps.currentTransform, caps.supportedTransforms);
        const std::string result = RunReadback(pre);
        dcp_log("Vulkan smoke test: pixel readback: %s", result.c_str());
        std::scoped_lock lock {g.mutex};
        g.readback = result;
    }

    // The picture is drawn pre-rotated as on the swapchain, and compared in image coordinates.
    std::string RunReadback(uint32_t pre) {
        const VkExtent2D picture {kReadbackWidth, kReadbackHeight};
        const DcpSmoke::Size shape = DcpSmoke::ImageSize({kReadbackWidth, kReadbackHeight}, pre);
        const VkExtent2D extent {shape.width, shape.height};
        const VkDeviceSize size = VkDeviceSize(kReadbackWidth) * kReadbackHeight * 4;
        VkImage image = VK_NULL_HANDLE;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory image_memory = VK_NULL_HANDLE, buffer_memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkFramebuffer fb = VK_NULL_HANDLE;
        VkRenderPass pass = VK_NULL_HANDLE;
        std::string result;
        bool coherent = true;
        auto cleanup = [&] {
            if (fb) vkDestroyFramebuffer(device_, fb, nullptr);
            if (view) vkDestroyImageView(device_, view, nullptr);
            if (pass) vkDestroyRenderPass(device_, pass, nullptr);
            if (image) vkDestroyImage(device_, image, nullptr);
            if (buffer) vkDestroyBuffer(device_, buffer, nullptr);
            if (image_memory) vkFreeMemory(device_, image_memory, nullptr);
            if (buffer_memory) vkFreeMemory(device_, buffer_memory, nullptr);
        };

        VkImageCreateInfo ici {};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = {extent.width, extent.height, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkResult r = vkCreateImage(device_, &ici, nullptr, &image);
        if (r != VK_SUCCESS) return cleanup(), Fail("vkCreateImage", r);
        VkMemoryRequirements req {};
        vkGetImageMemoryRequirements(device_, image, &req);
        int type = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (type < 0) type = MemoryType(req.memoryTypeBits, 0);
        VkMemoryAllocateInfo mai {};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = static_cast<uint32_t>(type);
        if (type < 0 || (r = vkAllocateMemory(device_, &mai, nullptr, &image_memory)) != VK_SUCCESS ||
            (r = vkBindImageMemory(device_, image, image_memory, 0)) != VK_SUCCESS)
            return cleanup(), Fail("image memory", type < 0 ? VK_ERROR_FEATURE_NOT_PRESENT : r);

        VkBufferCreateInfo bci {};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = size;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if ((r = vkCreateBuffer(device_, &bci, nullptr, &buffer)) != VK_SUCCESS) return cleanup(), Fail("vkCreateBuffer", r);
        vkGetBufferMemoryRequirements(device_, buffer, &req);
        type = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (type < 0) {
            type = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
            coherent = false;
        }
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = static_cast<uint32_t>(type);
        if (type < 0 || (r = vkAllocateMemory(device_, &mai, nullptr, &buffer_memory)) != VK_SUCCESS ||
            (r = vkBindBufferMemory(device_, buffer, buffer_memory, 0)) != VK_SUCCESS)
            return cleanup(), Fail("readback buffer memory", type < 0 ? VK_ERROR_FEATURE_NOT_PRESENT : r);

        if ((r = MakeRenderPass(VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, &pass)) != VK_SUCCESS ||
            (r = MakeTarget(image, VK_FORMAT_R8G8B8A8_UNORM, extent, pass, &view, &fb)) != VK_SUCCESS)
            return cleanup(), Fail("readback render target", r);

        vkResetFences(device_, 1, &fence_);
        vkResetCommandBuffer(cmd_, 0);
        VkCommandBufferBeginInfo bi {};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd_, &bi);
        BeginPass(pass, fb, extent);
        DrawPattern(cmd_, kReadbackFrame, picture, pre);
        vkCmdEndRenderPass(cmd_);
        VkBufferImageCopy copy {};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {extent.width, extent.height, 1};
        vkCmdCopyImageToBuffer(cmd_, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
        VkBufferMemoryBarrier barrier {};
        barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = buffer;
        barrier.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &barrier,
                             0, nullptr);
        vkEndCommandBuffer(cmd_);
        VkSubmitInfo si {};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd_;
        if ((r = vkQueueSubmit(queue_, 1, &si, fence_)) != VK_SUCCESS) return cleanup(), Fail("vkQueueSubmit", r);
        if (!Idle()) return "the GPU did not finish the readback within 5 s (resources kept)";

        void* mapped = nullptr;
        if ((r = vkMapMemory(device_, buffer_memory, 0, VK_WHOLE_SIZE, 0, &mapped)) != VK_SUCCESS)
            return cleanup(), Fail("vkMapMemory", r);
        if (!coherent) {
            VkMappedMemoryRange range {};
            range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
            range.memory = buffer_memory;
            range.size = VK_WHOLE_SIZE;
            vkInvalidateMappedMemoryRanges(device_, 1, &range);
        }
        DcpSmoke::Rect rects[DcpSmoke::kMaxRects];
        const size_t n = DcpSmoke::OrientedPattern(kReadbackFrame, picture.width, picture.height, pre, rects);
        const size_t bad =
            DcpSmoke::CountMismatches(static_cast<const uint8_t*>(mapped), extent.width, extent.height, rects, n);
        vkUnmapMemory(device_, buffer_memory);
        cleanup();
        const size_t total = size_t(extent.width) * extent.height;
        result = std::string(bad ? "MISMATCH: " : "verified: ") + std::to_string(total - bad) + " of " +
                 std::to_string(total) + " pixels match (" + std::to_string(extent.width) + "x" +
                 std::to_string(extent.height) + " RGBA8 offscreen, preTransform " + std::to_string(pre) + ", " +
                 std::to_string(n) + " clear rectangles)";
        return result;
    }

    void ReleaseImages() {
        for (VkFramebuffer fb : framebuffers_) vkDestroyFramebuffer(device_, fb, nullptr);
        for (VkImageView v : views_) vkDestroyImageView(device_, v, nullptr);
        framebuffers_.clear();
        views_.clear();
        if (acquired_) vkDestroySemaphore(device_, acquired_, nullptr);
        for (VkSemaphore s : rendered_)
            if (s) vkDestroySemaphore(device_, s, nullptr);
        acquired_ = VK_NULL_HANDLE;
        rendered_.clear();
    }

    ANativeWindow* window_ = nullptr;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memory_ {};
    uint32_t family_ = 0;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat format_ = VK_FORMAT_UNDEFINED;
    VkExtent2D extent_ {};  // swapchain images
    VkExtent2D picture_ {}; // the upright picture drawn into them
    uint32_t pre_transform_ = DcpSmoke::kIdentity;
    DcpSmoke::SwapchainPolicy policy_;
    VkRenderPass render_pass_ = VK_NULL_HANDLE;
    std::vector<VkImageView> views_;
    std::vector<VkFramebuffer> framebuffers_;
    VkSemaphore acquired_ = VK_NULL_HANDLE;
    std::vector<VkSemaphore> rendered_;
    int fence_slices_ = 0;
};

enum class SessionEnd { WindowGone, Stopped, Finished, Failed };

// Renders on one window until it is replaced or removed, the test is stopped, the visible time is used up or a
// Vulkan error ends it.
SessionEnd RunSession(Renderer& renderer, ANativeWindow* window, uint64_t serial, Clock::duration& visible_time,
                      std::string& error) {
    renderer.ResetPolicy();
    error = renderer.CreateSurface(window);
    if (error.empty()) error = renderer.CreateSwapchain();
    bool was_visible = true;
    auto last = Clock::now();
    while (error.empty()) {
        bool visible;
        {
            std::unique_lock lock {g.mutex};
            if (g.stop) return SessionEnd::Stopped;
            if (g.serial != serial) return SessionEnd::WindowGone;
            visible = g.visible;
            if (!visible) {
                if (was_visible) {
                    ++g.pauses;
                    g.state = "paused (not visible)";
                    dcp_log("Vulkan smoke test: paused, the activity is not visible");
                }
                was_visible = false;
                g.cv.wait_for(lock, kSlice);
                last = Clock::now();
                continue;
            }
            if (!was_visible) dcp_log("Vulkan smoke test: visible again, rendering resumes");
            was_visible = true;
            g.state = "rendering";
        }
        const auto now = Clock::now();
        visible_time += now - last;
        last = now;
        if (visible_time >= kVisibleLimit) return SessionEnd::Finished;
        const DcpSmoke::Recreate reason = renderer.NeedsNewSwapchain();
        if (reason != DcpSmoke::Recreate::None) {
            if (renderer.HasSwapchain()) {
                unsigned n;
                {
                    std::scoped_lock lock {g.mutex};
                    n = ++g.recreations[static_cast<int>(reason)];
                }
                if (n <= kLoggedEvents)
                    dcp_log("Vulkan smoke test: recreating the swapchain: %s (%u)", DcpSmoke::RecreateName(reason), n);
            }
            if (!renderer.Idle()) {
                error = "the GPU did not finish before the swapchain was recreated";
                break;
            }
            error = renderer.CreateSwapchain();
            continue;
        }
        if (!renderer.HasSwapchain()) {
            std::this_thread::sleep_for(kSlice);
            continue;
        }
        uint64_t number;
        {
            std::scoped_lock lock {g.mutex};
            number = g.Presentations();
            g.active_seconds = std::chrono::duration<double>(visible_time).count();
        }
        switch (renderer.Frame(number, error)) {
        case DcpSmoke::Step::Render:
        case DcpSmoke::Step::Retry:
        case DcpSmoke::Step::RecreateSwapchain: break; // the next iteration rebuilds it, once, with its reason

        case DcpSmoke::Step::RecreateSurface:
            Count(&Shared::surface_lost, "surface lost, recreating");
            if (!renderer.Idle()) {
                error = "the GPU did not finish before the surface was recreated";
                break;
            }
            renderer.DestroySurface();
            error = renderer.CreateSurface(window);
            if (error.empty()) error = renderer.CreateSwapchain();
            break;
        case DcpSmoke::Step::Stop: break;
        }
    }
    return SessionEnd::Failed;
}

void RenderThread() {
    Renderer renderer;
    std::string error = renderer.CreateInstance();
    Clock::duration visible_time {};
    bool finished = false;
    while (error.empty() && !finished) {
        ANativeWindow* window = nullptr;
        uint64_t serial = 0;
        {
            std::unique_lock lock {g.mutex};
            g.cv.wait_for(lock, kSlice, [] { return g.stop || g.window; });
            if (g.stop) break;
            if (!g.window) {
                g.state = "waiting for a surface";
                continue;
            }
            window = g.window;
            ANativeWindow_acquire(window);
            serial = g.serial;
            g.rendering = true;
        }
        const SessionEnd end = RunSession(renderer, window, serial, visible_time, error);
        const bool idle = renderer.Idle();
        if (idle) renderer.DestroySurface();
        else if (error.empty()) error = "the GPU did not finish before the surface was released";
        ANativeWindow_release(window);
        {
            std::scoped_lock lock {g.mutex};
            g.rendering = false;
        }
        g.cv.notify_all();
        finished = end == SessionEnd::Finished || end == SessionEnd::Stopped || !idle;
        if (end == SessionEnd::Finished) dcp_log("Vulkan smoke test: visible time limit reached");
    }
    if (renderer.Idle()) renderer.Destroy();
    std::scoped_lock lock {g.mutex};
    g.error = error;
    g.state = error.empty() ? "finished" : "failed";
    g.done = true;
    g.cv.notify_all();
}

// Presentation counts say the driver accepted the frames, not that their pixels reached the display.
std::string Summary() {
    using std::to_string;
    using DcpSmoke::Recreate;
    char rate[64];
    std::snprintf(rate, sizeof(rate), "%.1f s active, %.1f presentations/s", g.active_seconds,
                  g.active_seconds > 0 ? static_cast<double>(g.Presentations()) / g.active_seconds : 0.0);
    std::string s = "state: " + g.state + "\npresentations accepted: " + to_string(g.Presentations()) + " (success " +
                    to_string(g.presented_ok) + ", suboptimal " + to_string(g.presented_suboptimal) +
                    ")\nframes acquired " + to_string(g.acquired) + ", submitted " + to_string(g.submitted) +
                    ", acquire suboptimal " + to_string(g.acquire_suboptimal) + "\n" + rate +
                    "\npixel readback: " + g.readback;
    if (!g.config.empty()) s += "\nswapchain: " + g.config;
    s += "\nsurfaces " + to_string(g.surfaces) + ", swapchains " + to_string(g.swapchains) +
         ", recreations: out of date " + to_string(g.recreations[static_cast<int>(Recreate::OutOfDate)]) +
         ", extent " + to_string(g.recreations[static_cast<int>(Recreate::Extent)]) + ", transform " +
         to_string(g.recreations[static_cast<int>(Recreate::Transform)]) + "; surface lost " +
         to_string(g.surface_lost) + ", pauses " + to_string(g.pauses);
    if (!g.error.empty()) s += "\nerror: " + g.error;
    return s;
}

} // namespace

extern "C" int dcp_vulkan_smoke_start(void) {
    std::scoped_lock control {g_control};
    if (g_thread.joinable()) return -1;
    {
        std::scoped_lock lock {g.mutex};
        g.Reset();
    }
    g_thread = std::thread(RenderThread);
    return 0;
}

extern "C" int dcp_vulkan_smoke_set_window(ANativeWindow* window) {
    std::unique_lock lock {g.mutex};
    if (window == g.window) return 0;
    if (window) ANativeWindow_acquire(window);
    if (g.window) ANativeWindow_release(g.window);
    g.window = window;
    ++g.serial;
    g.cv.notify_all();
    // Android may reuse the old surface's buffers once surfaceDestroyed returns: wait, bounded, for the render
    // thread to let go of it.
    return g.cv.wait_for(lock, kReleaseLimit, [] { return !g.rendering || g.done; }) ? 0 : -1;
}

extern "C" void dcp_vulkan_smoke_set_visible(int visible) {
    std::scoped_lock lock {g.mutex};
    g.visible = visible != 0;
    g.cv.notify_all();
}

extern "C" int dcp_vulkan_smoke_status(char* status, size_t size) {
    std::scoped_lock lock {g.mutex};
    if (status && size) std::snprintf(status, size, "%s", Summary().c_str());
    return g.done ? 1 : 0;
}

extern "C" void dcp_vulkan_smoke_stop(char* result, size_t size) {
    std::scoped_lock control {g_control};
    {
        std::scoped_lock lock {g.mutex};
        g.stop = true;
        g.cv.notify_all();
    }
    if (g_thread.joinable()) g_thread.join();
    std::scoped_lock lock {g.mutex};
    if (result && size) std::snprintf(result, size, "%s", Summary().c_str());
}
