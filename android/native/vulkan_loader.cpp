// SPDX-License-Identifier: GPL-2.0-or-later
#include "vulkan_loader.h"

#include <mutex>

#include "vulkan_driver.h"

namespace DcpVulkan {

#define DCP_VK_DEFINE(name) PFN_##name name = nullptr;
DCP_VK_GLOBAL(DCP_VK_DEFINE)
DCP_VK_INSTANCE(DCP_VK_DEFINE)
DCP_VK_DEVICE(DCP_VK_DEFINE)
#undef DCP_VK_DEFINE

namespace {
PFN_vkGetInstanceProcAddr g_get_instance_proc = nullptr;
}

bool LoadLoader(std::string& error) {
    static std::once_flag once;
    static std::string load_error;
    std::call_once(once, [] {
        char reason[512] = "";
        g_get_instance_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dcp_vulkan_driver_gipa(reason, sizeof(reason)));
        if (!g_get_instance_proc) {
            load_error = reason;
            return;
        }
#define DCP_VK_LOAD(name) name = reinterpret_cast<PFN_##name>(g_get_instance_proc(nullptr, #name));
        DCP_VK_GLOBAL(DCP_VK_LOAD)
#undef DCP_VK_LOAD
        if (!vkCreateInstance) load_error = "the Vulkan loader exports no vkCreateInstance";
    });
    error = load_error;
    return load_error.empty();
}

void LoadInstance(VkInstance instance) {
#define DCP_VK_LOAD(name) name = reinterpret_cast<PFN_##name>(g_get_instance_proc(instance, #name));
    DCP_VK_INSTANCE(DCP_VK_LOAD)
#undef DCP_VK_LOAD
}

void LoadDevice(VkDevice device) {
#define DCP_VK_LOAD(name) name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device, #name));
    DCP_VK_DEVICE(DCP_VK_LOAD)
#undef DCP_VK_LOAD
}

uint32_t LoaderVersion() {
    uint32_t version = VK_API_VERSION_1_0;
    if (vkEnumerateInstanceVersion && vkEnumerateInstanceVersion(&version) != VK_SUCCESS) version = VK_API_VERSION_1_0;
    return version;
}

std::string VersionText(uint32_t version) {
    return std::to_string(VK_API_VERSION_MAJOR(version)) + "." + std::to_string(VK_API_VERSION_MINOR(version)) + "." +
           std::to_string(VK_API_VERSION_PATCH(version));
}

} // namespace DcpVulkan
