// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <boost/container/static_vector.hpp>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <optional>

#include "common/assert.h"
#include "common/debug.h"
#include "common/types.h"
#include "imgui/renderer/imgui_core.h"
#include "dcp_graphics.h"
#include "dcp_milestone.h"
#include "dcp_present.h"
#include "dcp_renderer.h"
#include "dcp_settings.h"
#include "sdl_window.h"
#include "video_core/cache_storage.h"
#include "video_core/pipeline_cache_policy.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_host_shader.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/texture_cache/bc_decoder.h"

#include <vk_mem_alloc.h>

#ifdef __ANDROID__
#include <filesystem>
#include <fstream>

#include "vulkan_driver.h"
#endif

namespace Vulkan {

namespace {

std::vector<vk::PhysicalDevice> EnumeratePhysicalDevices(vk::UniqueInstance& instance) {
    auto [devices_result, devices] = instance->enumeratePhysicalDevices();
    ASSERT_MSG(devices_result == vk::Result::eSuccess, "Failed to enumerate physical devices: {}",
               vk::to_string(devices_result));
    return std::move(devices);
}

std::vector<std::string> GetSupportedExtensions(vk::PhysicalDevice physical) {
    const auto [extensions_result, extensions] = physical.enumerateDeviceExtensionProperties();
    if (extensions_result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "Could not query supported extensions: {}",
                  vk::to_string(extensions_result));
        return {};
    }
    std::vector<std::string> supported_extensions;
    supported_extensions.reserve(extensions.size());
    for (const auto& extension : extensions) {
        supported_extensions.emplace_back(extension.extensionName.data());
    }
    return supported_extensions;
}

std::unordered_map<vk::Format, vk::FormatProperties3> GetFormatProperties(
    vk::PhysicalDevice physical, bool flags2) {
    const vk::PhysicalDeviceFeatures features = physical.getFeatures();
    const auto query = [&](vk::Format format) {
        return Compat::QueryFormatProperties(physical, format, flags2, features);
    };
    std::unordered_map<vk::Format, vk::FormatProperties3> format_properties;
    for (const auto& format_info : LiverpoolToVK::SurfaceFormats()) {
        const auto format = format_info.vk_format;
        if (!format_properties.contains(format)) {
            format_properties.emplace(format, query(format));
        }
    }
    for (const auto& format_info : LiverpoolToVK::DepthFormats()) {
        const auto format = format_info.vk_format;
        if (!format_properties.contains(format)) {
            format_properties.emplace(format, query(format));
        }
    }
    // Other miscellaneous formats, e.g. for color buffers, swizzles, or compatibility
    static constexpr std::array misc_formats = {
        vk::Format::eA2R10G10B10UnormPack32,
        vk::Format::eB8G8R8A8Unorm,
        vk::Format::eB8G8R8A8Srgb,
        vk::Format::eD24UnormS8Uint,
    };
    for (const auto& format : misc_formats) {
        if (!format_properties.contains(format)) {
            format_properties.emplace(format, query(format));
        }
    }
    return format_properties;
}

std::string GetReadableVersion(u32 version) {
    return fmt::format("{}.{}.{}", VK_VERSION_MAJOR(version), VK_VERSION_MINOR(version),
                       VK_VERSION_PATCH(version));
}

/// The instance version an explicit profile caps the game to (0: the loader's own).
u32 ProfileApiCap(const Compat::Request& request) {
    return request.profile == VulkanCompat::Profile::Auto ? 0 : VulkanCompat::ProfileApi(request.profile);
}

} // Anonymous namespace

namespace Compat {
Request ReadRequest() {
    return RequestFor(DcpRenderer::VulkanProfile(DcpRenderer::Choice(DcpSettings::Get().renderer.load())));
}
} // namespace Compat

/// dcp: the feature structures a 1.2 or 1.1 profile reads and enables. The 1.3 profile keeps its
/// own aggregate chain in CreateDevice.
struct CompatFeatures {
    vk::PhysicalDeviceFeatures2 base{};
    vk::PhysicalDeviceVulkan11Features v11{};
    vk::PhysicalDeviceVulkan12Features v12{};
    vk::PhysicalDevice16BitStorageFeatures storage16{};
    vk::PhysicalDeviceShaderDrawParametersFeatures draw_parameters{};
    vk::PhysicalDeviceTimelineSemaphoreFeatures timeline{};
    vk::PhysicalDeviceBufferDeviceAddressFeatures address{};
    vk::PhysicalDeviceSeparateDepthStencilLayoutsFeatures layouts{};
    vk::PhysicalDeviceShaderFloat16Int8Features float16_int8{};
    vk::PhysicalDevice8BitStorageFeatures storage8{};
    vk::PhysicalDeviceScalarBlockLayoutFeatures scalar_layout{};
    vk::PhysicalDeviceUniformBufferStandardLayoutFeatures uniform_layout{};
    vk::PhysicalDeviceHostQueryResetFeatures query_reset{};
    vk::PhysicalDeviceShaderAtomicInt64Features atomic_int64{};
    vk::PhysicalDeviceDynamicRenderingFeatures rendering{};
    vk::PhysicalDeviceSynchronization2Features sync2{};
    vk::PhysicalDeviceMaintenance4Features maintenance4{};
    vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT dynamic_state{};
    vk::PhysicalDeviceExtendedDynamicState2FeaturesEXT dynamic_state2{};
    vk::PhysicalDeviceShaderDemoteToHelperInvocationFeatures demote{};
    vk::PhysicalDeviceSubgroupSizeControlFeatures subgroup_size{};
    vk::PhysicalDeviceVertexAttributeDivisorFeatures divisor{};
    vk::PhysicalDeviceRobustness2FeaturesEXT robustness2{};
    vk::PhysicalDeviceImageRobustnessFeatures image_robustness{};
    vk::PhysicalDeviceCustomBorderColorFeaturesEXT custom_border{};
    vk::PhysicalDeviceDepthClipControlFeaturesEXT depth_clip_control{};
    vk::PhysicalDeviceDepthClipEnableFeaturesEXT depth_clip_enable{};
    vk::PhysicalDeviceVertexInputDynamicStateFeaturesEXT vertex_input_dynamic{};
    vk::PhysicalDeviceFragmentShaderBarycentricFeaturesKHR barycentric{};
    vk::PhysicalDeviceImageViewMinLodFeaturesEXT image_view_min_lod{};
    vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT dynamic_state3{};
    vk::PhysicalDeviceProvokingVertexFeaturesEXT provoking_vertex{};
    vk::PhysicalDevicePrimitiveTopologyListRestartFeaturesEXT list_restart{};
    vk::PhysicalDeviceShaderAtomicFloat2FeaturesEXT atomic_float2{};
    vk::PhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR workgroup_layout{};
    vk::PhysicalDeviceImage2DViewOf3DFeaturesEXT image_2d_view_of_3d{};
    vk::PhysicalDeviceShaderClockFeaturesKHR shader_clock{};
    vk::PhysicalDevicePipelineBinaryFeaturesKHR pipeline_binary{};
    vk::PhysicalDeviceMaintenance5FeaturesKHR maintenance5{};

    /// Only structures valid for the profile's version or for an extension the device offers.
    void Query(vk::PhysicalDevice physical, const VulkanCompat::DeviceInfo& info,
               const VulkanCompat::Decision& decision) {
        namespace Ext = VulkanCompat::Ext;
        auto* tail = reinterpret_cast<vk::BaseOutStructure*>(&base);
        const auto add = [&](auto& next) {
            next.pNext = nullptr;
            tail->pNext = reinterpret_cast<vk::BaseOutStructure*>(&next);
            tail = tail->pNext;
        };
        const auto add_if = [&](std::string_view extension, auto& next) {
            if (info.Has(extension)) {
                add(next);
            }
        };
        if (decision.api_version >= VulkanCompat::Api12) {
            add(v11);
            add(v12);
        } else {
            add(storage16);
            add(draw_parameters);
            add_if(Ext::TimelineSemaphore, timeline);
            add_if(Ext::BufferDeviceAddress, address);
            add_if(Ext::SeparateDepthStencilLayouts, layouts);
            add_if(Ext::ShaderFloat16Int8, float16_int8);
            add_if(Ext::Storage8Bit, storage8);
            add_if(Ext::ScalarBlockLayout, scalar_layout);
            add_if(Ext::UniformBufferStandardLayout, uniform_layout);
            add_if(Ext::HostQueryReset, query_reset);
            add_if(Ext::ShaderAtomicInt64, atomic_int64);
        }
        add_if(Ext::DynamicRendering, rendering);
        add_if(Ext::Synchronization2, sync2);
        add_if(Ext::Maintenance4, maintenance4);
        add_if(Ext::ExtendedDynamicState, dynamic_state);
        add_if(Ext::ExtendedDynamicState2, dynamic_state2);
        add_if(Ext::DemoteToHelperInvocation, demote);
        add_if(Ext::SubgroupSizeControl, subgroup_size);
        add_if(Ext::VertexAttributeDivisor, divisor);
        add_if(Ext::Robustness2, robustness2);
        if (decision.api_version < VulkanCompat::Api13) {
            add_if(Ext::ImageRobustness, image_robustness);
        }
        add_if(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME, custom_border);
        add_if(VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME, depth_clip_control);
        add_if(VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME, depth_clip_enable);
        add_if(VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME, vertex_input_dynamic);
        add_if(VK_KHR_FRAGMENT_SHADER_BARYCENTRIC_EXTENSION_NAME, barycentric);
        add_if(VK_EXT_IMAGE_VIEW_MIN_LOD_EXTENSION_NAME, image_view_min_lod);
        add_if(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME, dynamic_state3);
        add_if(VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME, provoking_vertex);
        add_if(VK_EXT_PRIMITIVE_TOPOLOGY_LIST_RESTART_EXTENSION_NAME, list_restart);
        add_if(VK_EXT_SHADER_ATOMIC_FLOAT_2_EXTENSION_NAME, atomic_float2);
        add_if(VK_KHR_WORKGROUP_MEMORY_EXPLICIT_LAYOUT_EXTENSION_NAME, workgroup_layout);
        add_if(VK_EXT_IMAGE_2D_VIEW_OF_3D_EXTENSION_NAME, image_2d_view_of_3d);
        add_if(VK_KHR_SHADER_CLOCK_EXTENSION_NAME, shader_clock);
        add_if(VK_KHR_PIPELINE_BINARY_EXTENSION_NAME, pipeline_binary);
        add_if(VK_KHR_MAINTENANCE_5_EXTENSION_NAME, maintenance5);
        physical.getFeatures2(&base);
        if (decision.api_version < VulkanCompat::Api12) {
            v11.storageBuffer16BitAccess = storage16.storageBuffer16BitAccess;
            v11.shaderDrawParameters = draw_parameters.shaderDrawParameters;
            v12.samplerMirrorClampToEdge = info.Has(Ext::SamplerMirrorClampToEdge);
            v12.drawIndirectCount = info.Has(Ext::DrawIndirectCount);
            v12.storageBuffer8BitAccess = storage8.storageBuffer8BitAccess;
            v12.shaderBufferInt64Atomics = atomic_int64.shaderBufferInt64Atomics;
            v12.shaderSharedInt64Atomics = atomic_int64.shaderSharedInt64Atomics;
            v12.shaderFloat16 = float16_int8.shaderFloat16;
            v12.shaderInt8 = float16_int8.shaderInt8;
            v12.scalarBlockLayout = scalar_layout.scalarBlockLayout;
            v12.uniformBufferStandardLayout = uniform_layout.uniformBufferStandardLayout;
            v12.separateDepthStencilLayouts = layouts.separateDepthStencilLayouts;
            v12.hostQueryReset = query_reset.hostQueryReset;
            v12.timelineSemaphore = timeline.timelineSemaphore;
            v12.bufferDeviceAddress = address.bufferDeviceAddress;
            v12.shaderOutputLayer = info.Has(Ext::ShaderViewportIndexLayer);
        }
    }
};

bool IsDeviceUsable(vk::PhysicalDevice physical, u32 loader_version, u32 instance_version,
                    const Compat::Request& request) {
    return Compat::Evaluate(physical, loader_version, instance_version, request).supported;
}

Instance::Instance(bool enable_validation, bool enable_crash_diagnostic)
    : instance{CreateInstance(Frontend::WindowSystemType::Headless, enable_validation,
                              enable_crash_diagnostic, ProfileApiCap(Compat::ReadRequest()))},
      physical_devices{EnumeratePhysicalDevices(instance)} {}

Instance::Instance(Frontend::WindowSDL& window, s32 physical_device_index,
                   bool enable_validation /*= false*/, bool enable_crash_diagnostic /*= false*/)
    : Instance(window.GetWindowInfo(), physical_device_index, enable_validation, enable_crash_diagnostic) {}

Instance::Instance(s32 index, bool validation)
    : Instance(Frontend::WindowSystemInfo{}, index, validation, false) {}

Instance::Instance(const Frontend::WindowSystemInfo& window_info, s32 physical_device_index,
                   bool enable_validation, bool enable_crash_diagnostic)
    : instance{CreateInstance(window_info.type, enable_validation, enable_crash_diagnostic,
                              ProfileApiCap(Compat::ReadRequest()))},
      physical_devices{EnumeratePhysicalDevices(instance)} {
    request = Compat::ReadRequest();
    loader_version = Compat::LoaderVersion();
    instance_version = VulkanCompat::InstanceApiFor(request.profile, loader_version);
    const auto usable = [&](vk::PhysicalDevice physical) {
        return IsDeviceUsable(physical, loader_version, instance_version, request);
    };
    if (enable_validation) {
        debug_callback = CreateDebugCallback(*instance);
    }
    const std::size_t num_physical_devices = static_cast<u16>(physical_devices.size());
    if (num_physical_devices == 0) {
        VulkanCompat::DeviceInfo empty_info{};
        empty_info.loader_version = loader_version;
        empty_info.instance_version = instance_version;
        VulkanCompat::Decision empty_decision{};
        empty_decision.requested = request.profile;
        empty_decision.missing.emplace_back("physical Vulkan device");
        throw DeviceInitializationError(
            VulkanCompat::FormatInitFailure(empty_info, empty_decision, "No physical devices found"));
    }
    LOG_INFO(Render_Vulkan, "Found {} physical devices", num_physical_devices);

    if (physical_device_index < 0) {
        std::vector<std::string> names;
        names.reserve(physical_devices.size());
        for (const auto& physical : physical_devices) {
            names.push_back(usable(physical)
                                ? std::string(physical.getProperties().deviceName.data())
                                : std::string());
        }
        const std::string& requested = DcpSettings::Get().graphics_card;
        const int found = DcpGraphics::ResolveGpuByName(names, requested);
        if (found >= 0) {
            if (!requested.empty() && names[found] != requested) {
                std::printf("GPU: requested %s is not available\n", requested.c_str());
            }
            std::printf("GPU: selected %s\n", names[found].c_str());
            physical_device_index = found;
        }
    }
    if (physical_device_index < 0) {
        std::vector<std::tuple<size_t, vk::PhysicalDeviceProperties2,
                               vk::PhysicalDeviceMemoryProperties, bool>>
            properties2{};
        for (auto const& physical : physical_devices) {
            properties2.emplace_back(properties2.size(), physical.getProperties2(),
                                     physical.getMemoryProperties(), usable(physical));
        }
        std::sort(properties2.begin(), properties2.end(), [](const auto& left, const auto& right) {
            // dcp: a device the renderer can use (the launcher's list) before any other.
            if (std::get<3>(left) != std::get<3>(right)) {
                return std::get<3>(left);
            }
            const vk::PhysicalDeviceProperties& left_prop = std::get<1>(left).properties;
            const vk::PhysicalDeviceProperties& right_prop = std::get<1>(right).properties;
            const bool left_supports_api = left_prop.apiVersion >= TargetVulkanApiVersion;
            const bool right_supports_api = right_prop.apiVersion >= TargetVulkanApiVersion;
            if (left_supports_api != right_supports_api) {
                return left_supports_api;
            }

            const bool left_is_discrete =
                left_prop.deviceType == vk::PhysicalDeviceType::eDiscreteGpu;
            const bool right_is_discrete =
                right_prop.deviceType == vk::PhysicalDeviceType::eDiscreteGpu;
            if (left_is_discrete != right_is_discrete) {
                return left_is_discrete;
            }

            // Software renderers advertise system memory as device local, so they
            // would win the memory comparison below against real hardware.
            const bool left_is_cpu = left_prop.deviceType == vk::PhysicalDeviceType::eCpu;
            const bool right_is_cpu = right_prop.deviceType == vk::PhysicalDeviceType::eCpu;
            if (left_is_cpu != right_is_cpu) {
                return right_is_cpu;
            }

            constexpr auto get_mem = [](const vk::PhysicalDeviceMemoryProperties& mem) -> size_t {
                size_t max = 0;
                for (u32 i = 0; i < mem.memoryHeapCount; i++) {
                    const vk::MemoryHeap& heap = mem.memoryHeaps[i];
                    if (heap.flags & vk::MemoryHeapFlagBits::eDeviceLocal && heap.size > max) {
                        max = heap.size;
                    }
                }
                return max;
            };
            size_t left_mem_size = get_mem(std::get<2>(left));
            size_t right_mem_size = get_mem(std::get<2>(right));
            return left_mem_size > right_mem_size;
        });
        physical_device = physical_devices[std::get<0>(properties2[0])];
    } else {
        ASSERT_MSG(physical_device_index < num_physical_devices,
                   "Invalid physical device index {} provided when only {} devices exist",
                   physical_device_index, num_physical_devices);

        physical_device = physical_devices[physical_device_index];
    }

    available_extensions = GetSupportedExtensions(physical_device);
    properties = physical_device.getProperties();
    memory_properties = physical_device.getMemoryProperties();
    device_info = Compat::QueryDeviceInfo(physical_device, loader_version, instance_version);
    compat = VulkanCompat::Negotiate(device_info, request.profile, request.overrides);
    format_properties = GetFormatProperties(
        physical_device, compat.Modern() || compat.UsesExtension(VulkanCompat::Ext::FormatFeatureFlags2));
    CollectDeviceParameters();
    LogCompatibility();
    vertex_input_choice = VertexInputRoute::Choose({.windows = VertexInputRoute::kWindowsHost,
                                                    .vendor_id = properties.vendorID,
                                                    .driver_id = u32(driver_id),
                                                    .name = properties.deviceName.data()},
                                                   VertexInputRoute::Requested());
    Storage::DataBase::SetNamespace(VulkanCompat::CacheNamespace(compat) + DriverCacheSuffix() +
                                    VertexInputRoute::CacheSuffix(vertex_input_choice));
    SetHostShaderTarget(!compat.Modern());
    DCP_GPU_MILESTONE("Vulkan physical device selected and compatibility profile evaluated");
    if (!compat.supported) {
        const std::string failure = VulkanCompat::FormatInitFailure(
            device_info, compat,
            fmt::format("Vulkan Compatibility {}: {} cannot run the renderer",
                        VulkanCompat::ProfileName(request.profile), GetModelName()));
        LOG_CRITICAL(Render_Vulkan, "{}", failure);
        std::printf("GPU: %s", failure.c_str());
        std::fflush(stdout);
        throw DeviceInitializationError(failure);
    }

    if (!CreateDevice()) {
        const std::string failure = VulkanCompat::FormatInitFailure(
            device_info, compat, "vkCreateDevice failed for selected profile");
        LOG_CRITICAL(Render_Vulkan, "{}", failure);
        std::printf("GPU: %s", failure.c_str());
        std::fflush(stdout);
        throw DeviceInitializationError(failure);
    }
    LogVertexInput();
#ifdef __ANDROID__
    dcp_vulkan_driver_device_ready(properties.vendorID, properties.deviceID, properties.deviceName.data());
#endif
    CollectPhysicalMemoryInfo();
    CollectImageFormatInfo();
    CollectToolingInfo();
}

Instance::~Instance() {
    ImGui::Core::Shutdown(GetDevice());
    vmaDestroyAllocator(allocator);
}

std::string Instance::GetDriverVersionName() {
    // Extracted from
    // https://github.com/SaschaWillems/vulkan.gpuinfo.org/blob/5dddea46ea1120b0df14eef8f15ff8e318e35462/functions.php#L308-L314
    const u32 version = properties.driverVersion;
    if (driver_id == vk::DriverId::eNvidiaProprietary) {
        const u32 major = (version >> 22) & 0x3ff;
        const u32 minor = (version >> 14) & 0x0ff;
        const u32 secondary = (version >> 6) & 0x0ff;
        const u32 tertiary = version & 0x003f;
        return fmt::format("{}.{}.{}.{}", major, minor, secondary, tertiary);
    }
    if (driver_id == vk::DriverId::eIntelProprietaryWindows) {
        const u32 major = version >> 14;
        const u32 minor = version & 0x3fff;
        return fmt::format("{}.{}", major, minor);
    }
    return GetReadableVersion(version);
}

bool InitializePipelineBinaryCache(vk::Device device, bool supported,
                                   vk::PipelineBinaryKeyKHR& global_key) {
    global_key = {};
    if (!supported) {
        LOG_INFO(Render_Vulkan, "Pipeline binary cache unsupported; using normal compilation");
        return false;
    }
    const auto& dispatch = VULKAN_HPP_DEFAULT_DISPATCHER;
    if (!dispatch.vkGetPipelineKeyKHR || !dispatch.vkCreatePipelineBinariesKHR ||
        !dispatch.vkGetPipelineBinaryDataKHR || !dispatch.vkDestroyPipelineBinaryKHR ||
        !dispatch.vkReleaseCapturedPipelineDataKHR) {
        LOG_WARNING(Render_Vulkan, "Pipeline binary cache functions unavailable; using normal compilation");
        return false;
    }
    const auto result = device.getPipelineKeyKHR(nullptr, &global_key);
    if (result != vk::Result::eSuccess || !global_key.keySize ||
        global_key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
        const auto key_size = global_key.keySize;
        global_key = {};
        LOG_WARNING(Render_Vulkan,
                    "Pipeline binary cache key unavailable (result {}, size {}); using normal compilation",
                    vk::to_string(result), key_size);
        return false;
    }
    LOG_INFO(Render_Vulkan, "Pipeline binary disk cache enabled");
    return true;
}

bool Instance::CreateDevice() {
    using ModernFeatureChain = vk::StructureChain<
        vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan11Features,
        vk::PhysicalDeviceVulkan12Features, vk::PhysicalDeviceVulkan13Features,
        vk::PhysicalDeviceRobustness2FeaturesEXT,
        vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT,
        vk::PhysicalDeviceProvokingVertexFeaturesEXT,
        vk::PhysicalDevicePrimitiveTopologyListRestartFeaturesEXT,
        vk::PhysicalDeviceShaderAtomicFloat2FeaturesEXT,
        vk::PhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR,
        vk::PhysicalDeviceImage2DViewOf3DFeaturesEXT, vk::PhysicalDeviceShaderClockFeaturesKHR,
        vk::PhysicalDevicePipelineBinaryFeaturesKHR,
        vk::PhysicalDeviceMaintenance5FeaturesKHR>;
    const bool modern = compat.Modern();
    // dcp: the 1.3 profile reads the aggregate chain as it always has; 1.2 and 1.1 read only
    // structures their version or offered extensions allow.
    std::optional<ModernFeatureChain> modern_chain;
    CompatFeatures reported{};
    if (modern) {
        modern_chain = physical_device.getFeatures2<
            vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan11Features,
            vk::PhysicalDeviceVulkan12Features, vk::PhysicalDeviceVulkan13Features,
            vk::PhysicalDeviceRobustness2FeaturesEXT,
            vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT,
            vk::PhysicalDeviceProvokingVertexFeaturesEXT,
            vk::PhysicalDevicePrimitiveTopologyListRestartFeaturesEXT,
            vk::PhysicalDeviceShaderAtomicFloat2FeaturesEXT,
            vk::PhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR,
            vk::PhysicalDeviceImage2DViewOf3DFeaturesEXT, vk::PhysicalDeviceShaderClockFeaturesKHR,
            vk::PhysicalDevicePipelineBinaryFeaturesKHR,
            vk::PhysicalDeviceMaintenance5FeaturesKHR>();
        const ModernFeatureChain& feature_chain = *modern_chain;
        reported.base = feature_chain.get();
        reported.robustness2 = feature_chain.get<vk::PhysicalDeviceRobustness2FeaturesEXT>();
        reported.dynamic_state3 = feature_chain.get<vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT>();
        reported.provoking_vertex = feature_chain.get<vk::PhysicalDeviceProvokingVertexFeaturesEXT>();
        reported.list_restart = feature_chain.get<vk::PhysicalDevicePrimitiveTopologyListRestartFeaturesEXT>();
        reported.atomic_float2 = feature_chain.get<vk::PhysicalDeviceShaderAtomicFloat2FeaturesEXT>();
        reported.workgroup_layout =
            feature_chain.get<vk::PhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR>();
        reported.image_2d_view_of_3d = feature_chain.get<vk::PhysicalDeviceImage2DViewOf3DFeaturesEXT>();
        reported.shader_clock = feature_chain.get<vk::PhysicalDeviceShaderClockFeaturesKHR>();
        reported.pipeline_binary = feature_chain.get<vk::PhysicalDevicePipelineBinaryFeaturesKHR>();
        reported.maintenance5 = feature_chain.get<vk::PhysicalDeviceMaintenance5FeaturesKHR>();

        const vk::StructureChain properties_chain = physical_device.getProperties2<
            vk::PhysicalDeviceProperties2, vk::PhysicalDeviceVulkan11Properties,
            vk::PhysicalDeviceVulkan12Properties, vk::PhysicalDeviceVulkan13Properties,
            vk::PhysicalDevicePushDescriptorPropertiesKHR>();
        vk11_props = properties_chain.get<vk::PhysicalDeviceVulkan11Properties>();
        vk12_props = properties_chain.get<vk::PhysicalDeviceVulkan12Properties>();
        vk13_props = properties_chain.get<vk::PhysicalDeviceVulkan13Properties>();
        push_descriptor_props = properties_chain.get<vk::PhysicalDevicePushDescriptorPropertiesKHR>();
    } else {
        reported.Query(physical_device, device_info, compat);
        const Compat::Properties compat_properties =
            Compat::QueryProperties(physical_device, device_info, compat);
        vk11_props = compat_properties.vk11;
        vk12_props = compat_properties.vk12;
        vk13_props = compat_properties.vk13;
        push_descriptor_props = compat_properties.push_descriptor;
    }
    features = reported.base.features;
    LOG_INFO(Render_Vulkan, "Physical device subgroup size {}", vk11_props.subgroupSize);

    if (available_extensions.empty()) {
        LOG_CRITICAL(Render_Vulkan, "No extensions supported by device.");
        return false;
    }

    boost::container::static_vector<const char*, 64> enabled_extensions;
    const auto add_extension = [&](std::string_view extension) -> bool {
        const auto result =
            std::find_if(available_extensions.begin(), available_extensions.end(),
                         [&](const std::string& name) { return name == extension; });

        if (result != available_extensions.end()) {
            LOG_INFO(Render_Vulkan, "Enabling extension: {}", extension);
            enabled_extensions.push_back(extension.data());
            return true;
        }

        LOG_WARNING(Render_Vulkan, "Extension {} unavailable.", extension);
        return false;
    };

    // Required
    ASSERT_MSG(add_extension(VK_KHR_SWAPCHAIN_EXTENSION_NAME),
               "Required Vulkan extension unavailable: {}", VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    if (modern) {
        ASSERT_MSG(add_extension(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME),
                   "Required Vulkan extension unavailable: {}", VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
        ASSERT_MSG(add_extension(VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME),
                   "Required Vulkan extension unavailable: {}",
                   VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME);
        ASSERT_MSG(add_extension(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME),
                   "Required Vulkan extension unavailable: {}", VK_EXT_ROBUSTNESS_2_EXTENSION_NAME);

        const auto& robustness2_features = reported.robustness2;
        ASSERT_MSG(robustness2_features.robustBufferAccess2,
                   "Required Vulkan feature unavailable: robustBufferAccess2");
        ASSERT_MSG(robustness2_features.robustImageAccess2,
                   "Required Vulkan feature unavailable: robustImageAccess2");
        ASSERT_MSG(robustness2_features.nullDescriptor,
                   "Required Vulkan feature unavailable: nullDescriptor");
    }

    for (const std::string& extension : compat.extensions) {
        ASSERT_MSG(add_extension(extension), "Required Vulkan extension unavailable: {}", extension);
    }
    // dcp: VK_KHR_maintenance5 needs dynamic rendering, and the feedback loop extensions need it
    // to express their layouts; the render pass fallback does without all three.
    const bool render_passes = compat.rendering == VulkanCompat::RenderingPath::RenderPass;

    // Optional
    maintenance_5 = !render_passes && add_extension(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);
    pipeline_binaries = maintenance_5 && reported.maintenance5.maintenance5 &&
                        reported.pipeline_binary.pipelineBinaries &&
                        add_extension(VK_KHR_PIPELINE_BINARY_EXTENSION_NAME);
    maintenance_8 = add_extension(VK_KHR_MAINTENANCE_8_EXTENSION_NAME);
    attachment_feedback_loop =
        !render_passes && add_extension(VK_EXT_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_EXTENSION_NAME);
    if (attachment_feedback_loop) {
        attachment_feedback_loop =
            add_extension(VK_EXT_ATTACHMENT_FEEDBACK_LOOP_DYNAMIC_STATE_EXTENSION_NAME);
        if (!attachment_feedback_loop) {
            // We want both extensions so remove the first if the second isn't available
            enabled_extensions.pop_back();
            attachment_feedback_loop_layout_only = true;
        }
    }
    depth_range_unrestricted = add_extension(VK_EXT_DEPTH_RANGE_UNRESTRICTED_EXTENSION_NAME);
    dynamic_state_3 = add_extension(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME);
    if (dynamic_state_3) {
        dynamic_state_3_features = reported.dynamic_state3;
        LOG_INFO(Render_Vulkan, "- extendedDynamicState3ColorWriteMask: {}",
                 dynamic_state_3_features.extendedDynamicState3ColorWriteMask);
    }
    custom_border_color =
        (modern || (reported.custom_border.customBorderColors &&
                    reported.custom_border.customBorderColorWithoutFormat)) &&
        add_extension(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
    depth_clip_control = (modern || reported.depth_clip_control.depthClipControl) &&
                         add_extension(VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME);
    depth_clip_enable = (modern || reported.depth_clip_enable.depthClipEnable) &&
                        add_extension(VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME);
    vertex_input_dynamic_state =
        !vertex_input_choice.fixed &&
        (modern || reported.vertex_input_dynamic.vertexInputDynamicState) &&
        add_extension(VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME);
    list_restart = add_extension(VK_EXT_PRIMITIVE_TOPOLOGY_LIST_RESTART_EXTENSION_NAME);
    if (list_restart) {
        list_restart_features = reported.list_restart;
        LOG_INFO(Render_Vulkan, "- primitiveTopologyListRestart: {}",
                 list_restart_features.primitiveTopologyListRestart);
        LOG_INFO(Render_Vulkan, "- primitiveTopologyPatchListRestart: {}",
                 list_restart_features.primitiveTopologyPatchListRestart);
    }
    amd_shader_explicit_vertex_parameter =
        add_extension(VK_AMD_SHADER_EXPLICIT_VERTEX_PARAMETER_EXTENSION_NAME);
    if (!amd_shader_explicit_vertex_parameter) {
        fragment_shader_barycentric =
            (modern || reported.barycentric.fragmentShaderBarycentric) &&
            add_extension(VK_KHR_FRAGMENT_SHADER_BARYCENTRIC_EXTENSION_NAME);
    }
    provoking_vertex =
        reported.provoking_vertex.provokingVertexLast &&
        add_extension(VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME);
    if (provoking_vertex) {
        const auto provoking_props =
            physical_device
                .getProperties2<vk::PhysicalDeviceProperties2,
                                vk::PhysicalDeviceProvokingVertexPropertiesEXT>()
                .get<vk::PhysicalDeviceProvokingVertexPropertiesEXT>();
        provoking_vertex_mode_per_pipeline =
            bool(provoking_props.provokingVertexModePerPipeline);
    }
    shader_stencil_export = add_extension(VK_EXT_SHADER_STENCIL_EXPORT_EXTENSION_NAME);
    image_load_store_lod = add_extension(VK_AMD_SHADER_IMAGE_LOAD_STORE_LOD_EXTENSION_NAME);
    amd_gcn_shader = add_extension(VK_AMD_GCN_SHADER_EXTENSION_NAME);
    amd_shader_trinary_minmax = add_extension(VK_AMD_SHADER_TRINARY_MINMAX_EXTENSION_NAME);
    nv_framebuffer_mixed_samples = add_extension(VK_NV_FRAMEBUFFER_MIXED_SAMPLES_EXTENSION_NAME);
    amd_mixed_attachment_samples = add_extension(VK_AMD_MIXED_ATTACHMENT_SAMPLES_EXTENSION_NAME);
    shader_atomic_float = add_extension(VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME);
    shader_atomic_float2 = add_extension(VK_EXT_SHADER_ATOMIC_FLOAT_2_EXTENSION_NAME);
    if (shader_atomic_float2) {
        shader_atomic_float2_features = reported.atomic_float2;
        LOG_INFO(Render_Vulkan, "- shaderBufferFloat32AtomicMinMax: {}",
                 shader_atomic_float2_features.shaderBufferFloat32AtomicMinMax);
        LOG_INFO(Render_Vulkan, "- shaderImageFloat32AtomicMinMax: {}",
                 shader_atomic_float2_features.shaderImageFloat32AtomicMinMax);
    }
    workgroup_memory_explicit_layout =
        add_extension(VK_KHR_WORKGROUP_MEMORY_EXPLICIT_LAYOUT_EXTENSION_NAME);
    if (workgroup_memory_explicit_layout) {
        workgroup_memory_explicit_layout_features = reported.workgroup_layout;
        LOG_INFO(Render_Vulkan, "- workgroupMemoryExplicitLayout: {}",
                 workgroup_memory_explicit_layout_features.workgroupMemoryExplicitLayout);
        LOG_INFO(Render_Vulkan, "- workgroupMemoryExplicitLayoutScalarBlockLayout: {}",
                 workgroup_memory_explicit_layout_features
                     .workgroupMemoryExplicitLayoutScalarBlockLayout);
        LOG_INFO(
            Render_Vulkan, "- workgroupMemoryExplicitLayout16BitAccess: {}",
            workgroup_memory_explicit_layout_features.workgroupMemoryExplicitLayout16BitAccess);
    }
    image_2d_view_of_3d = add_extension(VK_EXT_IMAGE_2D_VIEW_OF_3D_EXTENSION_NAME);
    if (image_2d_view_of_3d) {
        image_2d_view_of_3d_features = reported.image_2d_view_of_3d;
        LOG_INFO(Render_Vulkan, "- image2DViewOf3D: {}",
                 image_2d_view_of_3d_features.image2DViewOf3D);
        LOG_INFO(Render_Vulkan, "- sampler2DViewOf3D: {}",
                 image_2d_view_of_3d_features.sampler2DViewOf3D);
    }
    image_view_min_lod = (modern || reported.image_view_min_lod.minLod) &&
                         add_extension(VK_EXT_IMAGE_VIEW_MIN_LOD_EXTENSION_NAME);
    supports_memory_budget = add_extension(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    shader_clock = add_extension(VK_KHR_SHADER_CLOCK_EXTENSION_NAME);
    if (shader_clock) {
        shader_clock_features = reported.shader_clock;
        LOG_INFO(Render_Vulkan, "- shaderSubgroupClock: {}",
                 shader_clock_features.shaderSubgroupClock);
    }
    const bool calibrated_timestamps =
        TRACY_GPU_ENABLED ? add_extension(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME) : false;

    const auto family_properties = physical_device.getQueueFamilyProperties();
    if (family_properties.empty()) {
        LOG_CRITICAL(Render_Vulkan, "Physical device reported no queues.");
        return false;
    }

    bool graphics_queue_found = false;
    for (std::size_t i = 0; i < family_properties.size(); i++) {
        const u32 index = static_cast<u32>(i);
        if (family_properties[i].queueFlags & vk::QueueFlagBits::eGraphics) {
            queue_family_index = index;
            graphics_queue_found = true;
        }
    }

    if (!graphics_queue_found) {
        LOG_CRITICAL(Render_Vulkan, "Unable to find graphics and/or present queues.");
        return false;
    }

    static constexpr std::array queue_priorities = {1.0f};
    const vk::DeviceQueueCreateInfo queue_info = {
        .queueFamilyIndex = queue_family_index,
        .queueCount = static_cast<u32>(queue_priorities.size()),
        .pQueuePriorities = queue_priorities.data(),
    };

    if (!modern) {
        if (!CreateCompatDevice(enabled_extensions, queue_info, reported)) {
            return false;
        }
        return FinishDevice(enabled_extensions, calibrated_timestamps);
    }
    const auto vk11_features = modern_chain->get<vk::PhysicalDeviceVulkan11Features>();
    storage_buffer_16bit_access = bool(vk11_features.storageBuffer16BitAccess);
    vk12_features = modern_chain->get<vk::PhysicalDeviceVulkan12Features>();
    vk13_features = modern_chain->get<vk::PhysicalDeviceVulkan13Features>();
    vk::StructureChain device_chain = {
        vk::DeviceCreateInfo{
            .queueCreateInfoCount = 1u,
            .pQueueCreateInfos = &queue_info,
            .enabledExtensionCount = static_cast<u32>(enabled_extensions.size()),
            .ppEnabledExtensionNames = enabled_extensions.data(),
        },
        vk::PhysicalDeviceFeatures2{
            .features{
                .robustBufferAccess = features.robustBufferAccess,
                .imageCubeArray = features.imageCubeArray,
                .independentBlend = features.independentBlend,
                .geometryShader = features.geometryShader,
                .tessellationShader = features.tessellationShader,
                .sampleRateShading = features.sampleRateShading,
                .dualSrcBlend = features.dualSrcBlend,
                .logicOp = features.logicOp,
                .multiDrawIndirect = features.multiDrawIndirect,
                .depthClamp = features.depthClamp,
                .depthBiasClamp = features.depthBiasClamp,
                .fillModeNonSolid = features.fillModeNonSolid,
                .depthBounds = features.depthBounds,
                .wideLines = features.wideLines,
                .multiViewport = features.multiViewport,
                .samplerAnisotropy = features.samplerAnisotropy,
                .vertexPipelineStoresAndAtomics = features.vertexPipelineStoresAndAtomics,
                .fragmentStoresAndAtomics = features.fragmentStoresAndAtomics,
                .shaderImageGatherExtended = features.shaderImageGatherExtended,
                .shaderStorageImageExtendedFormats = features.shaderStorageImageExtendedFormats,
                .shaderStorageImageMultisample = features.shaderStorageImageMultisample,
                .shaderStorageImageWriteWithoutFormat =
                    features.shaderStorageImageWriteWithoutFormat,
                .shaderClipDistance = features.shaderClipDistance,
                .shaderFloat64 = features.shaderFloat64,
                .shaderInt64 = features.shaderInt64,
                .shaderInt16 = features.shaderInt16,
                .sparseBinding = features.sparseBinding,
                .sparseResidencyBuffer = features.sparseResidencyBuffer,
            },
        },
        vk::PhysicalDeviceVulkan11Features{
            .storageBuffer16BitAccess = vk11_features.storageBuffer16BitAccess,
            .shaderDrawParameters = vk11_features.shaderDrawParameters,
        },
        vk::PhysicalDeviceVulkan12Features{
            .samplerMirrorClampToEdge = vk12_features.samplerMirrorClampToEdge,
            .drawIndirectCount = vk12_features.drawIndirectCount,
            .storageBuffer8BitAccess = vk12_features.storageBuffer8BitAccess,
            .shaderBufferInt64Atomics = vk12_features.shaderBufferInt64Atomics,
            .shaderSharedInt64Atomics = vk12_features.shaderSharedInt64Atomics,
            .shaderFloat16 = vk12_features.shaderFloat16,
            .shaderInt8 = vk12_features.shaderInt8,
            .scalarBlockLayout = vk12_features.scalarBlockLayout,
            .uniformBufferStandardLayout = vk12_features.uniformBufferStandardLayout,
            .separateDepthStencilLayouts = vk12_features.separateDepthStencilLayouts,
            .hostQueryReset = vk12_features.hostQueryReset,
            .timelineSemaphore = vk12_features.timelineSemaphore,
            .bufferDeviceAddress = vk12_features.bufferDeviceAddress,
            .shaderOutputLayer = vk12_features.shaderOutputLayer,
        },
        vk::PhysicalDeviceVulkan13Features{
            .robustImageAccess = vk13_features.robustImageAccess,
            .shaderDemoteToHelperInvocation = vk13_features.shaderDemoteToHelperInvocation,
            .subgroupSizeControl = vk13_features.subgroupSizeControl,
            .synchronization2 = vk13_features.synchronization2,
            .dynamicRendering = vk13_features.dynamicRendering,
            .shaderIntegerDotProduct = vk13_features.shaderIntegerDotProduct,
            .maintenance4 = vk13_features.maintenance4,
        },
        // Extensions
        vk::PhysicalDeviceCustomBorderColorFeaturesEXT{
            .customBorderColors = true,
            .customBorderColorWithoutFormat = true,
        },
        vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT{
            .extendedDynamicState3ColorWriteMask =
                dynamic_state_3_features.extendedDynamicState3ColorWriteMask,
        },
        vk::PhysicalDeviceDepthClipControlFeaturesEXT{
            .depthClipControl = true,
        },
        vk::PhysicalDeviceDepthClipEnableFeaturesEXT{
            .depthClipEnable = true,
        },
        vk::PhysicalDeviceRobustness2FeaturesEXT{
            .robustBufferAccess2 = true,
            .robustImageAccess2 = true,
            .nullDescriptor = true,
        },
        vk::PhysicalDeviceVertexInputDynamicStateFeaturesEXT{
            .vertexInputDynamicState = true,
        },
        vk::PhysicalDevicePrimitiveTopologyListRestartFeaturesEXT{
            .primitiveTopologyListRestart = list_restart_features.primitiveTopologyListRestart,
            .primitiveTopologyPatchListRestart =
                list_restart_features.primitiveTopologyPatchListRestart,
        },
        vk::PhysicalDeviceFragmentShaderBarycentricFeaturesKHR{
            .fragmentShaderBarycentric = true,
        },
        vk::PhysicalDeviceProvokingVertexFeaturesEXT{
            .provokingVertexLast = true,
        },
        vk::PhysicalDeviceVertexAttributeDivisorFeatures{
            .vertexAttributeInstanceRateDivisor = true,
        },
        vk::PhysicalDeviceMaintenance5FeaturesKHR{
            .maintenance5 = true,
        },
        vk::PhysicalDevicePipelineBinaryFeaturesKHR{
            .pipelineBinaries = true,
        },
        vk::PhysicalDeviceMaintenance8FeaturesKHR{
            .maintenance8 = true,
        },
        vk::PhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT{
            .attachmentFeedbackLoopLayout = true,
        },
        vk::PhysicalDeviceAttachmentFeedbackLoopDynamicStateFeaturesEXT{
            .attachmentFeedbackLoopDynamicState = true,
        },
        vk::PhysicalDeviceShaderAtomicFloat2FeaturesEXT{
            .shaderBufferFloat32AtomicMinMax =
                shader_atomic_float2_features.shaderBufferFloat32AtomicMinMax,
            .shaderImageFloat32AtomicMinMax =
                shader_atomic_float2_features.shaderImageFloat32AtomicMinMax,
        },
        vk::PhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR{
            .workgroupMemoryExplicitLayout =
                workgroup_memory_explicit_layout_features.workgroupMemoryExplicitLayout,
            .workgroupMemoryExplicitLayoutScalarBlockLayout =
                workgroup_memory_explicit_layout_features
                    .workgroupMemoryExplicitLayoutScalarBlockLayout,
            .workgroupMemoryExplicitLayout16BitAccess =
                workgroup_memory_explicit_layout_features.workgroupMemoryExplicitLayout16BitAccess,
        },
        vk::PhysicalDeviceImage2DViewOf3DFeaturesEXT{
            .image2DViewOf3D = image_2d_view_of_3d_features.image2DViewOf3D,
            .sampler2DViewOf3D = image_2d_view_of_3d_features.sampler2DViewOf3D,
        },
        vk::PhysicalDeviceImageViewMinLodFeaturesEXT{
            .minLod = true,
        },
        vk::PhysicalDeviceShaderClockFeaturesKHR{
            .shaderSubgroupClock = shader_clock_features.shaderSubgroupClock,
        },
    };

    if (!custom_border_color) {
        device_chain.unlink<vk::PhysicalDeviceCustomBorderColorFeaturesEXT>();
    }
    if (!dynamic_state_3) {
        device_chain.unlink<vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT>();
    }
    if (!depth_clip_control) {
        device_chain.unlink<vk::PhysicalDeviceDepthClipControlFeaturesEXT>();
    }
    if (!depth_clip_enable) {
        device_chain.unlink<vk::PhysicalDeviceDepthClipEnableFeaturesEXT>();
    }
    if (!vertex_input_dynamic_state) {
        device_chain.unlink<vk::PhysicalDeviceVertexInputDynamicStateFeaturesEXT>();
    }
    if (!list_restart) {
        device_chain.unlink<vk::PhysicalDevicePrimitiveTopologyListRestartFeaturesEXT>();
    }
    if (!fragment_shader_barycentric) {
        device_chain.unlink<vk::PhysicalDeviceFragmentShaderBarycentricFeaturesKHR>();
    }
    if (!provoking_vertex) {
        device_chain.unlink<vk::PhysicalDeviceProvokingVertexFeaturesEXT>();
    }
    if (!maintenance_5) {
        device_chain.unlink<vk::PhysicalDeviceMaintenance5FeaturesKHR>();
    }
    if (!pipeline_binaries) {
        device_chain.unlink<vk::PhysicalDevicePipelineBinaryFeaturesKHR>();
    }
    if (!maintenance_8) {
        device_chain.unlink<vk::PhysicalDeviceMaintenance8FeaturesKHR>();
    }
    if (!attachment_feedback_loop) {
        device_chain.unlink<vk::PhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT>();
        device_chain.unlink<vk::PhysicalDeviceAttachmentFeedbackLoopDynamicStateFeaturesEXT>();
    }
    if (!shader_atomic_float2) {
        device_chain.unlink<vk::PhysicalDeviceShaderAtomicFloat2FeaturesEXT>();
    }
    if (!workgroup_memory_explicit_layout) {
        device_chain.unlink<vk::PhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR>();
    }
    if (!image_2d_view_of_3d) {
        device_chain.unlink<vk::PhysicalDeviceImage2DViewOf3DFeaturesEXT>();
    }
    if (!image_view_min_lod) {
        device_chain.unlink<vk::PhysicalDeviceImageViewMinLodFeaturesEXT>();
    }
    if (!shader_clock) {
        device_chain.unlink<vk::PhysicalDeviceShaderClockFeaturesKHR>();
    }

    auto [device_result, dev] = physical_device.createDeviceUnique(device_chain.get());
    if (device_result != vk::Result::eSuccess) {
        LOG_CRITICAL(Render_Vulkan, "Failed to create device: {}", vk::to_string(device_result));
        return false;
    }
    device = std::move(dev);
    return FinishDevice(enabled_extensions, calibrated_timestamps);
}

bool Instance::FinishDevice(std::span<const char* const> enabled_extensions, bool calibrated_timestamps) {
    DCP_GPU_MILESTONE("Vulkan logical device created");
    fmt::print("GPU: Vulkan device extensions: {}\n", fmt::join(enabled_extensions, ", "));

    VULKAN_HPP_DEFAULT_DISPATCHER.init(*device);
    if (!IsDebugUtilsEnabled()) {
        ClearDebugUtilsDispatch();
    }
    if (!compat.Modern()) {
        compat_runtime = std::make_unique<Compat::Runtime>(
            compat, *device,
            VulkanCompat::Sync::StageSupport{
                .geometry_shader = bool(features.geometryShader),
                .tessellation_shader = bool(features.tessellationShader),
            });
        std::string dispatch_error;
        if (!compat_runtime->Install(&dispatch_error)) {
            LOG_CRITICAL(Render_Vulkan, "Vulkan compatibility dispatch failed: {}", dispatch_error);
            std::printf("GPU: %s\n", dispatch_error.c_str());
            compat_runtime.reset();
            return false;
        }
    } else if (const std::string dispatch_error =
                   Compat::ValidateDispatch(compat, VULKAN_HPP_DEFAULT_DISPATCHER);
               !dispatch_error.empty()) {
        LOG_CRITICAL(Render_Vulkan, "Vulkan dispatch validation failed: {}", dispatch_error);
        std::printf("GPU: %s\n", dispatch_error.c_str());
        return false;
    }
    DCP_GPU_MILESTONE("Vulkan device dispatch ready");
    pipeline_binaries =
        InitializePipelineBinaryCache(*device, pipeline_binaries, pipeline_binary_global_key);

    graphics_queue = device->getQueue(queue_family_index, 0);
    present_queue = device->getQueue(queue_family_index, 0);

    if (calibrated_timestamps &&
        VULKAN_HPP_DEFAULT_DISPATCHER.vkGetPhysicalDeviceCalibrateableTimeDomainsEXT) {
        const auto [time_domains_result, time_domains] =
            physical_device.getCalibrateableTimeDomainsEXT();
        if (time_domains_result == vk::Result::eSuccess) {
#if _WIN64
            const bool has_host_time_domain =
                std::find(time_domains.cbegin(), time_domains.cend(),
                          vk::TimeDomainEXT::eQueryPerformanceCounter) != time_domains.cend();
#elif __linux__
            const bool has_host_time_domain =
                std::find(time_domains.cbegin(), time_domains.cend(),
                          vk::TimeDomainEXT::eClockMonotonicRaw) != time_domains.cend();
#else
            // Tracy limitation means only Windows and Linux can use host time domain.
            // https://github.com/shadps4-emu/tracy/blob/c6d779d78508514102fbe1b8eb28bda10d95bb2a/public/tracy/TracyVulkan.hpp#L384-L389
            const bool has_host_time_domain = false;
#endif
            if (has_host_time_domain) {
                static constexpr std::string_view context_name{"vk_rasterizer"};
                profiler_context = TracyVkContextHostCalibrated(
                    *instance, physical_device, *device,
                    VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr,
                    VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr);
                TracyVkContextName(profiler_context, context_name.data(), context_name.size());
            }
        } else {
            LOG_WARNING(Render_Vulkan, "Could not query calibrated time domains for profiling: {}",
                        vk::to_string(time_domains_result));
        }
    }

    CreateAllocator();
    DCP_GPU_MILESTONE("VMA initialized");
    return true;
}

bool Instance::CreateCompatDevice(std::span<const char* const> extensions,
                                  const vk::DeviceQueueCreateInfo& queue_info, const CompatFeatures& reported) {
    using VulkanCompat::RenderingPath;
    using VulkanCompat::SyncPath;
    namespace Ext = VulkanCompat::Ext;
    const vk::PhysicalDeviceFeatures& f = reported.base.features;
    CompatFeatures enabled{};
    vk::DeviceCreateInfo device_ci{
        .queueCreateInfoCount = 1u,
        .pQueueCreateInfos = &queue_info,
        .enabledExtensionCount = static_cast<u32>(extensions.size()),
        .ppEnabledExtensionNames = extensions.data(),
    };
    const void** tail = &device_ci.pNext;
    const auto add = [&](auto& next) {
        next.pNext = nullptr;
        *tail = &next;
        tail = const_cast<const void**>(reinterpret_cast<void* const*>(&next.pNext));
    };

    // The same selection the 1.3 profile enables, plus read-without-format: without
    // VK_KHR_format_feature_flags2 that feature is what allows the shaders' untyped image reads.
    enabled.base.features = vk::PhysicalDeviceFeatures{
        .robustBufferAccess = f.robustBufferAccess,
        .imageCubeArray = f.imageCubeArray,
        .independentBlend = f.independentBlend,
        .geometryShader = f.geometryShader,
        .tessellationShader = f.tessellationShader,
        .sampleRateShading = f.sampleRateShading,
        .dualSrcBlend = f.dualSrcBlend,
        .logicOp = f.logicOp,
        .multiDrawIndirect = f.multiDrawIndirect,
        .depthClamp = f.depthClamp,
        .depthBiasClamp = f.depthBiasClamp,
        .fillModeNonSolid = f.fillModeNonSolid,
        .depthBounds = f.depthBounds,
        .wideLines = f.wideLines,
        .multiViewport = f.multiViewport,
        .samplerAnisotropy = f.samplerAnisotropy,
        .vertexPipelineStoresAndAtomics = f.vertexPipelineStoresAndAtomics,
        .fragmentStoresAndAtomics = f.fragmentStoresAndAtomics,
        .shaderImageGatherExtended = f.shaderImageGatherExtended,
        .shaderStorageImageExtendedFormats = f.shaderStorageImageExtendedFormats,
        .shaderStorageImageMultisample = f.shaderStorageImageMultisample,
        .shaderStorageImageReadWithoutFormat = f.shaderStorageImageReadWithoutFormat,
        .shaderStorageImageWriteWithoutFormat = f.shaderStorageImageWriteWithoutFormat,
        .shaderClipDistance = f.shaderClipDistance,
        .shaderFloat64 = f.shaderFloat64,
        .shaderInt64 = f.shaderInt64,
        .shaderInt16 = f.shaderInt16,
        .sparseBinding = f.sparseBinding,
        .sparseResidencyBuffer = f.sparseResidencyBuffer,
    };
    add(enabled.base);

    storage_buffer_16bit_access = bool(reported.v11.storageBuffer16BitAccess);
    const vk::PhysicalDeviceVulkan12Features& r12 = reported.v12;
    vk12_features = vk::PhysicalDeviceVulkan12Features{
        .samplerMirrorClampToEdge = r12.samplerMirrorClampToEdge,
        .drawIndirectCount = r12.drawIndirectCount,
        .storageBuffer8BitAccess = r12.storageBuffer8BitAccess,
        .shaderBufferInt64Atomics = r12.shaderBufferInt64Atomics,
        .shaderSharedInt64Atomics = r12.shaderSharedInt64Atomics,
        .shaderFloat16 = r12.shaderFloat16,
        .shaderInt8 = r12.shaderInt8,
        .scalarBlockLayout = r12.scalarBlockLayout,
        .uniformBufferStandardLayout = r12.uniformBufferStandardLayout,
        .separateDepthStencilLayouts = r12.separateDepthStencilLayouts,
        .hostQueryReset = r12.hostQueryReset,
        .timelineSemaphore = r12.timelineSemaphore,
        .bufferDeviceAddress = r12.bufferDeviceAddress,
        .shaderOutputLayer = r12.shaderOutputLayer,
    };
    if (compat.api_version >= VulkanCompat::Api12) {
        enabled.v11 = vk::PhysicalDeviceVulkan11Features{
            .storageBuffer16BitAccess = reported.v11.storageBuffer16BitAccess,
            .shaderDrawParameters = reported.v11.shaderDrawParameters,
        };
        enabled.v12 = vk12_features;
        add(enabled.v11);
        add(enabled.v12);
    } else {
        enabled.storage16.storageBuffer16BitAccess = reported.v11.storageBuffer16BitAccess;
        enabled.draw_parameters.shaderDrawParameters = reported.v11.shaderDrawParameters;
        enabled.timeline.timelineSemaphore = vk::True;
        enabled.address.bufferDeviceAddress = vk::True;
        enabled.layouts.separateDepthStencilLayouts = vk::True;
        add(enabled.storage16);
        add(enabled.draw_parameters);
        add(enabled.timeline);
        add(enabled.address);
        add(enabled.layouts);
        if (compat.UsesExtension(Ext::ShaderFloat16Int8)) {
            enabled.float16_int8.shaderFloat16 = r12.shaderFloat16;
            enabled.float16_int8.shaderInt8 = r12.shaderInt8;
            add(enabled.float16_int8);
        }
        if (compat.UsesExtension(Ext::Storage8Bit)) {
            enabled.storage8.storageBuffer8BitAccess = r12.storageBuffer8BitAccess;
            add(enabled.storage8);
        }
        if (compat.UsesExtension(Ext::ScalarBlockLayout)) {
            enabled.scalar_layout.scalarBlockLayout = r12.scalarBlockLayout;
            add(enabled.scalar_layout);
        }
        if (compat.UsesExtension(Ext::UniformBufferStandardLayout)) {
            enabled.uniform_layout.uniformBufferStandardLayout = r12.uniformBufferStandardLayout;
            add(enabled.uniform_layout);
        }
        if (compat.UsesExtension(Ext::HostQueryReset)) {
            enabled.query_reset.hostQueryReset = r12.hostQueryReset;
            add(enabled.query_reset);
        }
        if (compat.UsesExtension(Ext::ShaderAtomicInt64)) {
            enabled.atomic_int64.shaderBufferInt64Atomics = r12.shaderBufferInt64Atomics;
            enabled.atomic_int64.shaderSharedInt64Atomics = r12.shaderSharedInt64Atomics;
            add(enabled.atomic_int64);
        }
    }

    if (compat.rendering == RenderingPath::Khr) {
        enabled.rendering.dynamicRendering = vk::True;
        add(enabled.rendering);
    }
    if (compat.sync == SyncPath::Khr) {
        enabled.sync2.synchronization2 = vk::True;
        add(enabled.sync2);
    }
    if (compat.UsesExtension(Ext::Maintenance4)) {
        enabled.maintenance4.maintenance4 = vk::True;
        add(enabled.maintenance4);
    }
    if (compat.extended_dynamic_state) {
        enabled.dynamic_state.extendedDynamicState = vk::True;
        add(enabled.dynamic_state);
    }
    if (compat.extended_dynamic_state2) {
        enabled.dynamic_state2.extendedDynamicState2 = vk::True;
        add(enabled.dynamic_state2);
    }
    const bool has_demote = compat.demote == VulkanCompat::DemotePath::Ext;
    if (has_demote) {
        enabled.demote.shaderDemoteToHelperInvocation = vk::True;
        add(enabled.demote);
    }
    const bool has_image_robustness =
        compat.robustness == VulkanCompat::RobustnessPath::Fallback &&
        compat.UsesExtension(Ext::ImageRobustness) && reported.image_robustness.robustImageAccess;
    if (has_image_robustness) {
        enabled.image_robustness.robustImageAccess = vk::True;
        add(enabled.image_robustness);
    }
    vk13_features = vk::PhysicalDeviceVulkan13Features{
        .robustImageAccess = has_image_robustness,
        .shaderDemoteToHelperInvocation = has_demote,
        .synchronization2 = compat.sync == SyncPath::Khr,
        .dynamicRendering = compat.rendering == RenderingPath::Khr,
        .maintenance4 = compat.UsesExtension(Ext::Maintenance4),
    };
    if (compat.UsesExtension(Ext::SubgroupSizeControl)) {
        enabled.subgroup_size.subgroupSizeControl = vk::True;
        add(enabled.subgroup_size);
        vk13_features.subgroupSizeControl = vk::True;
    }

    // Extensions every profile enables when present, with the values the 1.3 profile uses.
    vk::PhysicalDeviceCustomBorderColorFeaturesEXT custom_border{
        .customBorderColors = true,
        .customBorderColorWithoutFormat = true,
    };
    vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT dynamic_state3{
        .extendedDynamicState3ColorWriteMask = dynamic_state_3_features.extendedDynamicState3ColorWriteMask,
    };
    vk::PhysicalDeviceDepthClipControlFeaturesEXT clip_control{.depthClipControl = true};
    vk::PhysicalDeviceDepthClipEnableFeaturesEXT clip_enable{.depthClipEnable = true};
    vk::PhysicalDeviceVertexInputDynamicStateFeaturesEXT vertex_input{.vertexInputDynamicState = true};
    vk::PhysicalDevicePrimitiveTopologyListRestartFeaturesEXT list_restart_enable{
        .primitiveTopologyListRestart = list_restart_features.primitiveTopologyListRestart,
        .primitiveTopologyPatchListRestart = list_restart_features.primitiveTopologyPatchListRestart,
    };
    vk::PhysicalDeviceFragmentShaderBarycentricFeaturesKHR barycentric{.fragmentShaderBarycentric = true};
    vk::PhysicalDeviceProvokingVertexFeaturesEXT provoking{.provokingVertexLast = true};
    vk::PhysicalDeviceMaintenance5FeaturesKHR maintenance5_enable{.maintenance5 = true};
    vk::PhysicalDevicePipelineBinaryFeaturesKHR binaries{.pipelineBinaries = true};
    vk::PhysicalDeviceMaintenance8FeaturesKHR maintenance8_enable{.maintenance8 = true};
    vk::PhysicalDeviceShaderAtomicFloat2FeaturesEXT atomic_float2{
        .shaderBufferFloat32AtomicMinMax = shader_atomic_float2_features.shaderBufferFloat32AtomicMinMax,
        .shaderImageFloat32AtomicMinMax = shader_atomic_float2_features.shaderImageFloat32AtomicMinMax,
    };
    vk::PhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR workgroup{
        .workgroupMemoryExplicitLayout = workgroup_memory_explicit_layout_features.workgroupMemoryExplicitLayout,
        .workgroupMemoryExplicitLayoutScalarBlockLayout =
            workgroup_memory_explicit_layout_features.workgroupMemoryExplicitLayoutScalarBlockLayout,
        .workgroupMemoryExplicitLayout16BitAccess =
            workgroup_memory_explicit_layout_features.workgroupMemoryExplicitLayout16BitAccess,
    };
    vk::PhysicalDeviceImage2DViewOf3DFeaturesEXT view_2d_of_3d{
        .image2DViewOf3D = image_2d_view_of_3d_features.image2DViewOf3D,
        .sampler2DViewOf3D = image_2d_view_of_3d_features.sampler2DViewOf3D,
    };
    vk::PhysicalDeviceImageViewMinLodFeaturesEXT min_lod{.minLod = true};
    vk::PhysicalDeviceShaderClockFeaturesKHR clock{.shaderSubgroupClock = shader_clock_features.shaderSubgroupClock};
    if (compat.robustness == VulkanCompat::RobustnessPath::Robustness2) {
        enabled.robustness2 = vk::PhysicalDeviceRobustness2FeaturesEXT{
            .robustBufferAccess2 = true,
            .robustImageAccess2 = true,
            .nullDescriptor = true,
        };
        add(enabled.robustness2);
    }
    if (compat.vertex_divisor == VulkanCompat::VertexDivisorPath::Native) {
        enabled.divisor.vertexAttributeInstanceRateDivisor = true;
        add(enabled.divisor);
    }
    if (custom_border_color) {
        add(custom_border);
    }
    if (dynamic_state_3) {
        add(dynamic_state3);
    }
    if (depth_clip_control) {
        add(clip_control);
    }
    if (depth_clip_enable) {
        add(clip_enable);
    }
    if (vertex_input_dynamic_state) {
        add(vertex_input);
    }
    if (list_restart) {
        add(list_restart_enable);
    }
    if (fragment_shader_barycentric) {
        add(barycentric);
    }
    if (provoking_vertex) {
        add(provoking);
    }
    if (maintenance_5) {
        add(maintenance5_enable);
    }
    if (pipeline_binaries) {
        add(binaries);
    }
    if (maintenance_8) {
        add(maintenance8_enable);
    }
    if (shader_atomic_float2) {
        add(atomic_float2);
    }
    if (workgroup_memory_explicit_layout) {
        add(workgroup);
    }
    if (image_2d_view_of_3d) {
        add(view_2d_of_3d);
    }
    if (image_view_min_lod) {
        add(min_lod);
    }
    if (shader_clock) {
        add(clock);
    }

    auto [device_result, dev] = physical_device.createDeviceUnique(device_ci);
    if (device_result != vk::Result::eSuccess) {
        LOG_CRITICAL(Render_Vulkan, "Failed to create device: {}", vk::to_string(device_result));
        std::printf("GPU: Vulkan compatibility device creation failed: %s\n", vk::to_string(device_result).c_str());
        return false;
    }
    device = std::move(dev);
    return true;
}

void Instance::LogCompatibility() const {
    using namespace VulkanCompat;
    const auto version = [](u32 v) { return fmt::format("{}.{}", ApiMajor(v), ApiMinor(v)); };
    fmt::print("GPU: Vulkan compatibility: requested {}{}, loader {}, instance {}, device {}\n",
               ProfileName(request.profile), request.development ? " (development override)" : "",
               version(loader_version), version(instance_version), version(properties.apiVersion));
    fmt::print("GPU: Vulkan compatibility: {}\n", Summary(compat));
    for (const std::string& warning : compat.warnings) {
        fmt::print("GPU: Vulkan compatibility warning: {}\n", warning);
    }
    std::fflush(stdout);
}

void Instance::LogVertexInput() const {
    fmt::print("{}\n", VertexInputRoute::Describe(vertex_input_choice, GetVertexInputMode(),
                                                 VertexInputRoute::Requested(),
                                                 {properties.vendorID, properties.deviceID,
                                                  u32(driver_id), properties.driverVersion}));
    std::fflush(stdout);
}

void Instance::CreateAllocator() {
    VmaVulkanFunctions functions = {
        .vkGetInstanceProcAddr = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr,
        .vkGetDeviceProcAddr = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr,
    };
    if (compat.rendering == VulkanCompat::RenderingPath::RenderPass) {
        // The render pass fallback must see every image's sample count.
        functions.vkCreateImage = VULKAN_HPP_DEFAULT_DISPATCHER.vkCreateImage;
        functions.vkDestroyImage = VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyImage;
    }

    const VmaAllocatorCreateInfo allocator_info = {
        .flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT,
        .physicalDevice = physical_device,
        .device = *device,
        .pVulkanFunctions = &functions,
        .instance = *instance,
        .vulkanApiVersion = compat.Modern() ? TargetVulkanApiVersion : compat.api_version,
    };

    const VkResult result = vmaCreateAllocator(&allocator_info, &allocator);
    if (result != VK_SUCCESS) {
        UNREACHABLE_MSG("Failed to initialize VMA with error {}",
                        vk::to_string(vk::Result{result}));
    }
}

#ifdef __ANDROID__
// The launcher shows what this process really runs on, not what the system driver would report.
static void WriteRuntimeRecord(const std::string& model, const std::string& driver, const std::string& version,
                               const std::string& api, std::string_view profile, std::string_view requested,
                               const VulkanCompat::Decision& compat) {
    const char* path = std::getenv("DCP_GPU_RUNTIME_RECORD");
    if (!path || !*path) return;
    const std::string temp = std::string(path) + ".tmp";
    char identity[1024] = "";
    dcp_vulkan_driver_identity(identity, sizeof(identity));
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << "device=" << model << "\ndriver=" << driver << "\nversion=" << version << "\napi=" << api << "\nturnip="
            << dcp_vulkan_driver_is_turnip() << "\nprofile=" << profile << "\nrequested=" << requested << "\n"
            << identity << "missing=" << fmt::format("{}", fmt::join(compat.missing, ", ")) << "\nfallbacks="
            << fmt::format("{}", fmt::join(VulkanCompat::EnabledFallbacks(compat), ", ")) << "\n";
        if (!out) return;
    }
    std::error_code ec;
    std::filesystem::rename(temp, path, ec);
}
#endif

// Android loads one of several drivers that report the same GPU ids; each keeps its own caches.
std::string Instance::DriverCacheSuffix() const {
#ifdef __ANDROID__
    dcp_driver_cache_identity loaded{};
    dcp_vulkan_driver_cache_identity(&loaded);
    PipelineCachePolicy::DriverCacheIdentity identity{
        .driver_key = loaded.key,
        .package_version = loaded.version,
        .library_sha256 = loaded.library_sha256,
        .vendor_id = properties.vendorID,
        .device_id = properties.deviceID,
        .driver_id = u32(driver_id),
        .driver_version = properties.driverVersion,
        .device_name = properties.deviceName.data(),
    };
    std::copy(properties.pipelineCacheUUID.begin(), properties.pipelineCacheUUID.end(),
              identity.pipeline_cache_uuid.begin());
    return PipelineCachePolicy::DriverCacheNamespace(identity);
#else
    return {};
#endif
}

void Instance::CollectDeviceParameters() {
    vk::PhysicalDeviceDriverProperties driver{};
    if (device_info.EffectiveVersion() >= VulkanCompat::Api12 ||
        device_info.Has(VulkanCompat::Ext::DriverProperties)) {
        vk::PhysicalDeviceProperties2 properties2{.pNext = &driver};
        physical_device.getProperties2(&properties2);
    }
    driver_id = driver.driverID;
    vendor_name = driver.driverName.data();

    const std::string model_name{GetModelName()};
    const std::string driver_version = GetDriverVersionName();
    const std::string driver_name = fmt::format("{} {}", vendor_name, driver_version);
    const std::string api_version = GetReadableVersion(properties.apiVersion);
    const std::string extensions = fmt::format("{}", fmt::join(available_extensions, ", "));

    LOG_INFO(Render_Vulkan, "GPU_Vendor: {}", vendor_name);
    LOG_INFO(Render_Vulkan, "GPU_Model: {}", model_name);
    LOG_INFO(Render_Vulkan, "GPU_Integrated: {}", IsIntegrated() ? "Yes" : "No");
    LOG_INFO(Render_Vulkan, "GPU_Vulkan_Driver: {}", driver_name);
    LOG_INFO(Render_Vulkan, "GPU_Vulkan_Version: {}", api_version);
    LOG_INFO(Render_Vulkan, "GPU_Vulkan_Extensions: {}", extensions);
    fmt::print("GPU: Vulkan device {} ({}, Vulkan {})\n", model_name, driver_name, api_version);
    std::fflush(stdout);
    DcpPresent::SetDeviceIdentity(
        DcpPresent::g_progress,
        fmt::format("{} ({}, Vulkan {}), profile {}{}", model_name, driver_name, api_version,
                    VulkanCompat::ProfileKey(compat.profile), IsIntegrated() ? ", integrated" : "")
            .c_str());
#ifdef __ANDROID__
    WriteRuntimeRecord(model_name, driver_name, driver_version, api_version, VulkanCompat::ProfileKey(compat.profile),
                       VulkanCompat::ProfileKey(request.profile), compat);
#endif
}

void Instance::CollectPhysicalMemoryInfo() {
    vk::PhysicalDeviceMemoryBudgetPropertiesEXT budget{};
    vk::PhysicalDeviceMemoryProperties2 props = {
        .pNext = supports_memory_budget ? &budget : nullptr,
    };
    physical_device.getMemoryProperties2(&props);
    const auto& memory_props = props.memoryProperties;
    const size_t num_props = memory_props.memoryHeapCount;
    total_memory_budget = 0;
    u64 device_initial_usage = 0;
    u64 local_memory = 0;
    for (size_t i = 0; i < num_props; ++i) {
        const bool is_device_local =
            (memory_props.memoryHeaps[i].flags & vk::MemoryHeapFlagBits::eDeviceLocal) !=
            vk::MemoryHeapFlags{};
        if (!IsIntegrated() && !is_device_local) {
            // Ignore non-device local memory on discrete GPUs.
            continue;
        }
        valid_heaps.push_back(i);
        if (is_device_local) {
            local_memory += memory_props.memoryHeaps[i].size;
        }
        if (supports_memory_budget) {
            device_initial_usage += budget.heapUsage[i];
            total_memory_budget += budget.heapBudget[i];
            continue;
        }
        // If memory budget is not supported, use the size of the heap as the budget.
        total_memory_budget += memory_props.memoryHeaps[i].size;
    }
    DcpPresent::g_progress.device_local_bytes.store(local_memory, std::memory_order_relaxed);
    if (!IsIntegrated()) {
        // We reserve some memory for the system.
        const u64 system_memory = std::min<u64>(total_memory_budget / 8, 1_GB);
        total_memory_budget -= system_memory;
        DcpPresent::g_progress.memory_budget_bytes.store(total_memory_budget, std::memory_order_relaxed);
        return;
    }
    // Leave at least 8 GB for the system on integrated GPUs.
    const s64 available_memory = static_cast<s64>(total_memory_budget - device_initial_usage);
    total_memory_budget =
        static_cast<u64>(std::max<s64>(available_memory - 8_GB, static_cast<s64>(local_memory)));
    DcpPresent::g_progress.memory_budget_bytes.store(total_memory_budget, std::memory_order_relaxed);
}

void Instance::CollectImageFormatInfo() {
    // Check for block texel view support using basic image format info.
    const vk::PhysicalDeviceImageFormatInfo2 block_texel_view_info{
        .format = vk::Format::eBc1RgbaUnormBlock,
        .type = vk::ImageType::e2D,
        .tiling = vk::ImageTiling::eOptimal,
        .usage = vk::ImageUsageFlagBits::eSampled,
        .flags = vk::ImageCreateFlagBits::eBlockTexelViewCompatible,
    };
    const auto block_texel_view_props =
        physical_device.getImageFormatProperties2(block_texel_view_info);
    supports_block_texel_view = block_texel_view_props.result == vk::Result::eSuccess;
    LOG_INFO(Render_Vulkan, "Block Texel View support: {}",
             supports_block_texel_view ? "Yes" : "No");

    // Check and log format support details.
    for (const auto& format : LiverpoolToVK::SurfaceFormats()) {
        if (!IsFormatSupported(format.vk_format, format.flags)) {
            LOG_WARNING(Render_Vulkan,
                        "Surface format data_format={}, number_format={} is not fully supported "
                        "(vk_format={}, missing features={})",
                        static_cast<u32>(format.data_format),
                        static_cast<u32>(format.number_format), vk::to_string(format.vk_format),
                        vk::to_string(format.flags & ~GetFormatFeatureFlags(format.vk_format)));
        }
    }
    for (const auto& format : LiverpoolToVK::DepthFormats()) {
        if (!IsFormatSupported(format.vk_format, format.flags)) {
            LOG_WARNING(Render_Vulkan,
                        "Depth format z_format={}, stencil_format={} is not fully supported "
                        "(vk_format={}, missing features={})",
                        static_cast<u32>(format.z_format), static_cast<u32>(format.stencil_format),
                        vk::to_string(format.vk_format),
                        vk::to_string(format.flags & ~GetFormatFeatureFlags(format.vk_format)));
        }
    }
}

void Instance::CollectToolingInfo() const {
    if (driver_id == vk::DriverId::eAmdProprietary ||
        driver_id == vk::DriverId::eIntelProprietaryWindows) {
        // AMD: Causes issues with Reshade.
        // Intel: Causes crash on start.
        return;
    }
    // dcp: core in 1.3, else VK_EXT_tooling_info.
    if (!compat.Modern() && !device_info.Has(VulkanCompat::Ext::ToolingInfo)) {
        return;
    }
    if (!compat.Modern()) {
        VULKAN_HPP_DEFAULT_DISPATCHER.vkGetPhysicalDeviceToolProperties =
            VULKAN_HPP_DEFAULT_DISPATCHER.vkGetPhysicalDeviceToolPropertiesEXT;
    }
    if (!VULKAN_HPP_DEFAULT_DISPATCHER.vkGetPhysicalDeviceToolProperties) {
        return;
    }
    const auto [tools_result, tools] = physical_device.getToolProperties();
    if (tools_result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "Could not get Vulkan tool properties: {}",
                  vk::to_string(tools_result));
        return;
    }
    for (const vk::PhysicalDeviceToolProperties& tool : tools) {
        const std::string_view name = tool.name;
        LOG_INFO(Render_Vulkan, "Attached debugging tool: {}", name);
    }
}

u64 Instance::GetDeviceMemoryUsage() const {
    vk::PhysicalDeviceMemoryBudgetPropertiesEXT memory_budget_props{};
    vk::PhysicalDeviceMemoryProperties2 props = {
        .pNext = &memory_budget_props,
    };
    physical_device.getMemoryProperties2(&props);

    u64 total_usage = 0;
    for (const size_t heap : valid_heaps) {
        total_usage += memory_budget_props.heapUsage[heap];
    }
    return total_usage;
}

u64 Instance::GetDeviceMemoryBudgetNow() const {
    vk::PhysicalDeviceMemoryBudgetPropertiesEXT memory_budget_props{};
    vk::PhysicalDeviceMemoryProperties2 props = {
        .pNext = &memory_budget_props,
    };
    physical_device.getMemoryProperties2(&props);

    u64 total_budget = 0;
    for (const size_t heap : valid_heaps) {
        total_budget += memory_budget_props.heapBudget[heap];
    }
    return total_budget;
}

vk::FormatFeatureFlags2 Instance::GetFormatFeatureFlags(vk::Format format) const {
    const auto it = format_properties.find(format);
    if (it == format_properties.end()) {
        UNIMPLEMENTED_MSG("Properties of format {} have not been queried.", vk::to_string(format));
    }

    return it->second.optimalTilingFeatures | it->second.bufferFeatures;
}

bool Instance::IsFormatSupported(const vk::Format format,
                                 const vk::FormatFeatureFlags2 flags) const {
    if (format == vk::Format::eUndefined) [[unlikely]] {
        return true;
    }
    return (GetFormatFeatureFlags(format) & flags) == flags;
}

vk::Format Instance::GetSupportedFormat(const vk::Format format,
                                        const vk::FormatFeatureFlags2 flags) const {
    if (!IsFormatSupported(format, flags)) [[unlikely]] {
        switch (format) {
        case vk::Format::eD16UnormS8Uint:
            if (IsFormatSupported(vk::Format::eD24UnormS8Uint, flags)) {
                return vk::Format::eD24UnormS8Uint;
            }
            if (IsFormatSupported(vk::Format::eD32SfloatS8Uint, flags)) {
                return vk::Format::eD32SfloatS8Uint;
            }
            break;
        case vk::Format::eR8Srgb:
            if (IsFormatSupported(vk::Format::eR8Unorm, flags)) {
                return vk::Format::eR8Unorm;
            }
            break;
        case vk::Format::eR8G8Srgb:
            if (IsFormatSupported(vk::Format::eR8G8Unorm, flags)) {
                return vk::Format::eR8G8Unorm;
            }
            break;
        default:
            if (const vk::Format fallback = VideoCore::UncompressedFallbackFormat(format);
                fallback != vk::Format::eUndefined && IsFormatSupported(fallback, flags)) {
                return fallback;
            }
            break;
        }
    }
    return format;
}

} // namespace Vulkan
