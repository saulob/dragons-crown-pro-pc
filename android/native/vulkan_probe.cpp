// SPDX-License-Identifier: GPL-2.0-or-later
// QueryDevice follows gpu/shadps4/video_core/renderer_vulkan/vk_compat_device.cpp (QueryDeviceInfo) on the C API,
// so the verdict is the one the renderer would reach on this device.
#include "vulkan_probe.h"

#include "vulkan_driver.h"
#include "vulkan_loader.h"
#include "dcp_vulkan_compat.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace DcpVulkan;
using namespace VulkanCompat;

namespace {

class Chain {
public:
    explicit Chain(VkPhysicalDeviceFeatures2& head) : tail(&head.pNext) {}
    template <typename T>
    void Add(T& next) {
        next.pNext = nullptr;
        *tail = &next;
        tail = &next.pNext;
    }

private:
    void** tail;
};

std::vector<std::string> ExtensionNames(VkPhysicalDevice physical) {
    uint32_t count = 0;
    std::vector<std::string> names;
    if (vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr) != VK_SUCCESS) return names;
    std::vector<VkExtensionProperties> extensions(count);
    if (vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, extensions.data()) < 0) return names;
    extensions.resize(count);
    for (const auto& e : extensions) names.emplace_back(e.extensionName);
    std::sort(names.begin(), names.end());
    return names;
}

std::vector<VkQueueFamilyProperties> QueueFamilies(VkPhysicalDevice physical) {
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
    return families;
}

template <typename T>
T Make(VkStructureType type) {
    T value {};
    value.sType = type;
    return value;
}

DeviceInfo QueryDevice(VkPhysicalDevice physical, uint32_t loader_version, uint32_t instance_version,
                       VkPhysicalDeviceFeatures& core) {
    DeviceInfo info;
    VkPhysicalDeviceProperties properties {};
    vkGetPhysicalDeviceProperties(physical, &properties);
    info.name = properties.deviceName;
    info.loader_version = loader_version;
    info.instance_version = instance_version;
    info.device_version = properties.apiVersion;
    info.extensions = ExtensionNames(physical);
    info.allow_committed_arenas = true;
    bool found = false;
    for (const auto& family : QueueFamilies(physical)) {
        if (family.queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            found = true;
            info.graphics_queue_sparse = (family.queueFlags & VK_QUEUE_SPARSE_BINDING_BIT) != 0;
        }
    }
    if (!found) info.graphics_queue = info.graphics_queue_sparse = false;
    vkGetPhysicalDeviceFeatures(physical, &core);
    const uint32_t effective = info.EffectiveVersion();
    if (effective < Api11 || !vkGetPhysicalDeviceFeatures2) return info;

    auto base = Make<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    auto v11 = Make<VkPhysicalDeviceVulkan11Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
    auto v12 = Make<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    auto v13 = Make<VkPhysicalDeviceVulkan13Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
    auto storage16 = Make<VkPhysicalDevice16BitStorageFeatures>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES);
    auto draw_parameters = Make<VkPhysicalDeviceShaderDrawParametersFeatures>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES);
    auto timeline = Make<VkPhysicalDeviceTimelineSemaphoreFeatures>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES);
    auto address = Make<VkPhysicalDeviceBufferDeviceAddressFeatures>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES);
    auto layouts = Make<VkPhysicalDeviceSeparateDepthStencilLayoutsFeatures>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES);
    auto float16_int8 = Make<VkPhysicalDeviceShaderFloat16Int8Features>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES);
    auto storage8 = Make<VkPhysicalDevice8BitStorageFeatures>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES);
    auto uniform_layout = Make<VkPhysicalDeviceUniformBufferStandardLayoutFeatures>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_UNIFORM_BUFFER_STANDARD_LAYOUT_FEATURES);
    auto scalar_layout = Make<VkPhysicalDeviceScalarBlockLayoutFeatures>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES);
    auto rendering = Make<VkPhysicalDeviceDynamicRenderingFeatures>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES);
    auto sync2 = Make<VkPhysicalDeviceSynchronization2Features>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES);
    auto maintenance4 = Make<VkPhysicalDeviceMaintenance4Features>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_FEATURES);
    auto dynamic_state = Make<VkPhysicalDeviceExtendedDynamicStateFeaturesEXT>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT);
    auto dynamic_state2 = Make<VkPhysicalDeviceExtendedDynamicState2FeaturesEXT>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_2_FEATURES_EXT);
    auto demote = Make<VkPhysicalDeviceShaderDemoteToHelperInvocationFeatures>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DEMOTE_TO_HELPER_INVOCATION_FEATURES);
    auto subgroup_size = Make<VkPhysicalDeviceSubgroupSizeControlFeatures>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES);
    auto robustness2 = Make<VkPhysicalDeviceRobustness2FeaturesEXT>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT);
    auto image_robustness = Make<VkPhysicalDeviceImageRobustnessFeatures>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_ROBUSTNESS_FEATURES);
    auto divisor = Make<VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_EXT);

    Chain chain {base};
    if (effective >= Api12) {
        chain.Add(v11);
        chain.Add(v12);
    } else {
        chain.Add(storage16);
        chain.Add(draw_parameters);
        if (info.Has(Ext::TimelineSemaphore)) chain.Add(timeline);
        if (info.Has(Ext::BufferDeviceAddress)) chain.Add(address);
        if (info.Has(Ext::SeparateDepthStencilLayouts)) chain.Add(layouts);
        if (info.Has(Ext::ShaderFloat16Int8)) chain.Add(float16_int8);
        if (info.Has(Ext::Storage8Bit)) chain.Add(storage8);
        if (info.Has(Ext::UniformBufferStandardLayout)) chain.Add(uniform_layout);
        if (info.Has(Ext::ScalarBlockLayout)) chain.Add(scalar_layout);
    }
    if (effective >= Api13) {
        chain.Add(v13);
    } else {
        if (info.Has(Ext::DynamicRendering)) chain.Add(rendering);
        if (info.Has(Ext::Synchronization2)) chain.Add(sync2);
        if (info.Has(Ext::Maintenance4)) chain.Add(maintenance4);
        if (info.Has(Ext::ExtendedDynamicState)) chain.Add(dynamic_state);
        if (info.Has(Ext::ExtendedDynamicState2)) chain.Add(dynamic_state2);
        if (info.Has(Ext::DemoteToHelperInvocation)) chain.Add(demote);
        if (info.Has(Ext::SubgroupSizeControl)) chain.Add(subgroup_size);
    }
    if (info.Has(Ext::Robustness2)) chain.Add(robustness2);
    if (effective < Api13 && info.Has(Ext::ImageRobustness)) chain.Add(image_robustness);
    if (info.Has(Ext::VertexAttributeDivisor)) chain.Add(divisor);
    vkGetPhysicalDeviceFeatures2(physical, &base);
    core = base.features;

    Features& f = info.features;
    f.sparse_binding = core.sparseBinding;
    f.sparse_residency_buffer = core.sparseResidencyBuffer;
    f.robust_buffer_access = core.robustBufferAccess;
    f.shader_int16 = core.shaderInt16;
    f.shader_int64 = core.shaderInt64;
    f.shader_float64 = core.shaderFloat64;
    f.shader_clip_distance = core.shaderClipDistance;
    f.geometry_shader = core.geometryShader;
    f.tessellation_shader = core.tessellationShader;
    f.shader_storage_image_read_without_format = core.shaderStorageImageReadWithoutFormat;
    if (effective >= Api12) {
        f.storage_buffer_16bit_access = v11.storageBuffer16BitAccess;
        f.shader_draw_parameters = v11.shaderDrawParameters;
        f.timeline_semaphore = v12.timelineSemaphore;
        f.buffer_device_address = v12.bufferDeviceAddress;
        f.separate_depth_stencil_layouts = v12.separateDepthStencilLayouts;
        f.shader_int8 = v12.shaderInt8;
        f.storage_buffer_8bit_access = v12.storageBuffer8BitAccess;
        f.sampler_mirror_clamp_to_edge = v12.samplerMirrorClampToEdge;
        f.draw_indirect_count = v12.drawIndirectCount;
        f.shader_output_layer = v12.shaderOutputLayer;
        f.uniform_buffer_standard_layout = v12.uniformBufferStandardLayout;
        f.scalar_block_layout = v12.scalarBlockLayout;
    } else {
        f.storage_buffer_16bit_access = storage16.storageBuffer16BitAccess;
        f.shader_draw_parameters = draw_parameters.shaderDrawParameters;
        f.timeline_semaphore = timeline.timelineSemaphore;
        f.buffer_device_address = address.bufferDeviceAddress;
        f.separate_depth_stencil_layouts = layouts.separateDepthStencilLayouts;
        f.shader_int8 = float16_int8.shaderInt8;
        f.storage_buffer_8bit_access = storage8.storageBuffer8BitAccess;
        f.sampler_mirror_clamp_to_edge = info.Has(Ext::SamplerMirrorClampToEdge);
        f.draw_indirect_count = info.Has(Ext::DrawIndirectCount);
        f.uniform_buffer_standard_layout = uniform_layout.uniformBufferStandardLayout;
        f.scalar_block_layout = scalar_layout.scalarBlockLayout;
    }
    if (effective >= Api13) {
        f.dynamic_rendering = v13.dynamicRendering;
        f.synchronization2 = v13.synchronization2;
        f.maintenance4 = v13.maintenance4;
        f.robust_image_access = v13.robustImageAccess;
        f.extended_dynamic_state = true;
        f.extended_dynamic_state2 = true;
        f.shader_demote_to_helper_invocation = v13.shaderDemoteToHelperInvocation;
        f.subgroup_size_control = v13.subgroupSizeControl;
    } else {
        f.dynamic_rendering = rendering.dynamicRendering;
        f.synchronization2 = sync2.synchronization2;
        f.maintenance4 = maintenance4.maintenance4;
        f.robust_image_access = image_robustness.robustImageAccess;
        f.extended_dynamic_state = dynamic_state.extendedDynamicState;
        f.extended_dynamic_state2 = dynamic_state2.extendedDynamicState2;
        f.shader_demote_to_helper_invocation = demote.shaderDemoteToHelperInvocation;
        f.subgroup_size_control = subgroup_size.subgroupSizeControl;
    }
    f.robust_buffer_access2 = robustness2.robustBufferAccess2;
    f.robust_image_access2 = robustness2.robustImageAccess2;
    f.null_descriptor = robustness2.nullDescriptor;
    f.vertex_attribute_instance_rate_divisor = divisor.vertexAttributeInstanceRateDivisor;
    return info;
}

const char* VendorName(uint32_t id) {
    switch (id) {
    case 0x5143: return "Qualcomm (Adreno)";
    case 0x13B5: return "ARM (Mali)";
    case 0x1010: return "Imagination (PowerVR)";
    case 0x144D: return "Samsung (Xclipse)";
    case 0x10DE: return "NVIDIA";
    case 0x1002: return "AMD";
    case 0x8086: return "Intel";
    case 0x10005: return "Mesa software";
    default: return "unknown";
    }
}

const char* DeviceTypeName(VkPhysicalDeviceType type) {
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete";
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual";
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return "cpu";
    default: return "other";
    }
}

void Line(std::string& out, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void Line(std::string& out, const char* fmt, ...) {
    char buffer[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, ap);
    va_end(ap);
    out += buffer;
    out += '\n';
}

std::string Flags(VkQueueFlags flags) {
    std::string text;
    if (flags & VK_QUEUE_GRAPHICS_BIT) text += "graphics ";
    if (flags & VK_QUEUE_COMPUTE_BIT) text += "compute ";
    if (flags & VK_QUEUE_TRANSFER_BIT) text += "transfer ";
    if (flags & VK_QUEUE_SPARSE_BINDING_BIT) text += "sparse ";
    if (!text.empty()) text.pop_back();
    return text;
}

void Describe(std::string& out, VkPhysicalDevice physical, uint32_t index, uint32_t loader, uint32_t instance_version,
              bool& any_supported) {
    VkPhysicalDeviceProperties props {};
    vkGetPhysicalDeviceProperties(physical, &props);
    VkPhysicalDeviceFeatures core {};
    const DeviceInfo info = QueryDevice(physical, loader, instance_version, core);

    Line(out, "device %u: %s", index, props.deviceName);
    Line(out, "  type: %s, vendor %#06x %s, device id %#06x", DeviceTypeName(props.deviceType), props.vendorID,
         VendorName(props.vendorID), props.deviceID);
    Line(out, "  api: %s (instance %s, effective %s)", VersionText(props.apiVersion).c_str(),
         VersionText(instance_version).c_str(), VersionText(info.EffectiveVersion()).c_str());
    Line(out, "  driver version (raw): %#x", props.driverVersion);

    if (vkGetPhysicalDeviceProperties2 && (info.EffectiveVersion() >= Api12 || info.Has(Ext::DriverProperties))) {
        auto driver = Make<VkPhysicalDeviceDriverProperties>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES);
        auto props2 = Make<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
        props2.pNext = &driver;
        vkGetPhysicalDeviceProperties2(physical, &props2);
        Line(out, "  driver: %s %s (id %d, conformance %u.%u.%u.%u)", driver.driverName, driver.driverInfo,
             (int)driver.driverID, driver.conformanceVersion.major, driver.conformanceVersion.minor,
             driver.conformanceVersion.subminor, driver.conformanceVersion.patch);
        if (driver.driverID == VK_DRIVER_ID_MESA_TURNIP)
            Line(out, "  driver family: Mesa Turnip (open-source Adreno driver)");
        else if (driver.driverID == VK_DRIVER_ID_QUALCOMM_PROPRIETARY)
            Line(out, "  driver family: Qualcomm proprietary (a Turnip build may be offered as an option for Adreno)");
        else if (driver.driverID == VK_DRIVER_ID_ARM_PROPRIETARY)
            Line(out, "  driver family: ARM proprietary (Mali): evaluated, not rejected by default");
    }

    const VkPhysicalDeviceLimits& l = props.limits;
    Line(out, "  tessellation: %s (max patch size %u), geometry shader: %s", core.tessellationShader ? "yes" : "NO",
         l.maxTessellationPatchSize, core.geometryShader ? "yes" : "no");
    Line(out, "  shader caps: int16 %d, int64 %d, float64 %d, storage image read without format %d, clip distance %d",
         core.shaderInt16, core.shaderInt64, core.shaderFloat64, core.shaderStorageImageReadWithoutFormat,
         core.shaderClipDistance);
    Line(out, "  descriptors: per-stage samplers %u, sampled images %u, storage buffers %u, uniform buffers %u,"
              " bound sets %u, push constants %u bytes",
         l.maxPerStageDescriptorSamplers, l.maxPerStageDescriptorSampledImages,
         l.maxPerStageDescriptorStorageBuffers, l.maxPerStageDescriptorUniformBuffers, l.maxBoundDescriptorSets,
         l.maxPushConstantsSize);
    Line(out, "  limits: image 2D %u, storage buffer range %u, vertex input bindings %u, viewports %u",
         l.maxImageDimension2D, l.maxStorageBufferRange, l.maxVertexInputBindings, l.maxViewports);
    Line(out, "  features: robustBufferAccess %d, robustImageAccess %d, robustness2 (buffer %d, image %d, null descriptor %d),"
              " vertex divisor %d, timeline %d, buffer device address %d, dynamic rendering %d, synchronization2 %d, sparse binding %d",
         info.features.robust_buffer_access, info.features.robust_image_access,
         info.features.robust_buffer_access2, info.features.robust_image_access2, info.features.null_descriptor,
         info.features.vertex_attribute_instance_rate_divisor, info.features.timeline_semaphore,
         info.features.buffer_device_address, info.features.dynamic_rendering, info.features.synchronization2,
         info.features.sparse_binding);

    const auto families = QueueFamilies(physical);
    for (uint32_t i = 0; i < families.size(); ++i)
        Line(out, "  queue family %u: %u x %s", i, families[i].queueCount, Flags(families[i].queueFlags).c_str());

    VkPhysicalDeviceMemoryProperties memory {};
    vkGetPhysicalDeviceMemoryProperties(physical, &memory);
    for (uint32_t i = 0; i < memory.memoryHeapCount; ++i)
        Line(out, "  memory heap %u: %llu MiB%s", i, (unsigned long long)(memory.memoryHeaps[i].size >> 20),
             (memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) ? " device-local" : "");
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
        const VkMemoryPropertyFlags p = memory.memoryTypes[i].propertyFlags;
        Line(out, "  memory type %u: heap %u%s%s%s%s", i, memory.memoryTypes[i].heapIndex,
             (p & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ? " device-local" : "",
             (p & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ? " host-visible" : "",
             (p & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ? " coherent" : "",
             (p & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) ? " cached" : "");
    }

    out += "  extensions (" + std::to_string(info.extensions.size()) + "): " + Join(info.extensions, " ") + "\n";

    for (Profile profile : {Profile::Vulkan13, Profile::Vulkan12, Profile::Vulkan11}) {
        const Decision d = Evaluate(info, profile);
        Line(out, "  profile %s: %s%s%s", std::string(ProfileName(profile)).c_str(),
             d.supported ? "supported" : "NOT supported", d.missing.empty() ? "" : "; missing: ",
             Join(d.missing).c_str());
    }
    const Decision chosen = Negotiate(info, Profile::Auto);
    any_supported |= chosen.supported;
    Line(out, "  renderer decision (auto): %s%s", chosen.supported ? "" : "NO PROFILE FITS; ",
         Summary(chosen).c_str());
    const std::vector<std::string> fallbacks = EnabledFallbacks(chosen);
    if (!fallbacks.empty()) {
        out += "  enabled fallbacks: " + Join(fallbacks) + "\n";
    }
    for (const std::string& w : chosen.warnings) Line(out, "  warning: %s", w.c_str());
    if (!core.tessellationShader)
        Line(out, "  note: no tessellation shaders; rect and quad primitives need the non-tessellation path");
}

void Copy(const std::string& text, char* out, size_t size) {
    if (!out || !size) return;
    const size_t n = std::min(text.size(), size - 1);
    std::memcpy(out, text.data(), n);
    out[n] = 0;
}

std::string IdentityValue(const std::string& identity, const std::string& key) {
    const std::string lines = "\n" + identity;
    const std::string prefix = "\n" + key + "=";
    const size_t at = lines.find(prefix);
    if (at == std::string::npos) return {};
    const size_t start = at + prefix.size();
    return lines.substr(start, lines.find('\n', start) - start);
}

std::string LoadedDriverLabel() {
    char identity[1024] = "";
    dcp_vulkan_driver_identity(identity, sizeof(identity));
    const std::string family = IdentityValue(identity, "driver_family");
    if (family.empty() || family == "system") return "system driver";
    return IdentityValue(identity, "driver_name") + " (" + family + ")";
}

} // namespace

extern "C" int dcp_vulkan_probe(char* out, size_t size, char* status, size_t status_size) {
    std::string report, error;
    const bool loaded = LoadLoader(error);
    char driver[2048] = "";
    dcp_vulkan_driver_describe(driver, sizeof(driver));
    report = driver;
    if (!loaded) {
        Copy(report + "Vulkan unavailable: " + error + "\n", out, size);
        Copy("Vulkan unavailable: " + error, status, status_size);
        return -1;
    }
    const std::string driver_label = LoadedDriverLabel();
    const uint32_t loader = LoaderVersion();
    const uint32_t requested = std::min(loader, uint32_t(VK_API_VERSION_1_3));
    Line(report, "loader: Vulkan %s", VersionText(loader).c_str());

    VkApplicationInfo app {};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "Dragon's Crown Pro PC (Vulkan probe)";
    app.apiVersion = requested;
    VkInstanceCreateInfo create {};
    create.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create.pApplicationInfo = &app;
    VkInstance instance = VK_NULL_HANDLE;
    const VkResult result = vkCreateInstance(&create, nullptr, &instance);
    if (result != VK_SUCCESS) {
        Line(report, "vkCreateInstance failed: %d", (int)result);
        Copy(report, out, size);
        Copy("Vulkan instance creation failed", status, status_size);
        return -1;
    }
    LoadInstance(instance);
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    if (count) vkEnumeratePhysicalDevices(instance, &count, devices.data());
    Line(report, "physical devices: %u", count);
    bool any_supported = false;
    for (uint32_t i = 0; i < count; ++i) Describe(report, devices[i], i, loader, requested, any_supported);
    uint32_t device_api = 0;
    if (count) {
        VkPhysicalDeviceProperties props {};
        vkGetPhysicalDeviceProperties(devices[0], &props);
        device_api = props.apiVersion;
    }
    vkDestroyInstance(instance, nullptr);

    const std::string versions = "device " + VersionText(device_api) + ", loader " + VersionText(loader);
    std::string verdict;
    if (!count) verdict = driver_label + ": no physical device";
    else if (any_supported) verdict = driver_label + ", Vulkan " + versions + ": a renderer profile fits";
    else verdict = driver_label + ", Vulkan " + versions + ": no renderer profile fits (see missing features)";
    Copy(report, out, size);
    Copy(verdict, status, status_size);
    return any_supported ? 1 : 0;
}
