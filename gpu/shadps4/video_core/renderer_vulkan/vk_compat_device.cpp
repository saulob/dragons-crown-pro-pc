// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>
#include <boost/container/small_vector.hpp>

#include "common/assert.h"
#include "common/logging/log.h"
#include "video_core/renderer_vulkan/vk_compat_device.h"
#include "video_core/renderer_vulkan/vk_compat_render_pass.h"

namespace Vulkan::Compat {

using namespace VulkanCompat;

namespace {

/// Appends structures to a pNext chain.
class Chain {
public:
    template <typename T>
    explicit Chain(T& head) : tail{reinterpret_cast<void**>(const_cast<void**>(
                                  reinterpret_cast<void* const*>(&head.pNext)))} {}

    template <typename T>
    T& Add(T& next) {
        next.pNext = nullptr;
        *tail = &next;
        tail = reinterpret_cast<void**>(const_cast<void**>(reinterpret_cast<void* const*>(&next.pNext)));
        return next;
    }

private:
    void** tail;
};

std::vector<std::string> ExtensionNames(vk::PhysicalDevice physical) {
    std::vector<std::string> names;
    const auto [result, extensions] = physical.enumerateDeviceExtensionProperties();
    if (result != vk::Result::eSuccess) {
        return names;
    }
    names.reserve(extensions.size());
    for (const auto& extension : extensions) {
        names.emplace_back(extension.extensionName.data());
    }
    return names;
}

/// The family the renderer takes: the last one with graphics.
std::optional<vk::QueueFamilyProperties> GraphicsFamily(vk::PhysicalDevice physical) {
    std::optional<vk::QueueFamilyProperties> family;
    for (const auto& properties : physical.getQueueFamilyProperties()) {
        if (properties.queueFlags & vk::QueueFlagBits::eGraphics) {
            family = properties;
        }
    }
    return family;
}

} // namespace

u32 LoaderVersion() {
    if (!VULKAN_HPP_DEFAULT_DISPATCHER.vkEnumerateInstanceVersion) {
        return VK_API_VERSION_1_0;
    }
    const auto [result, version] = vk::enumerateInstanceVersion();
    return result == vk::Result::eSuccess ? version : VK_API_VERSION_1_0;
}

Request RequestFor(Profile saved) {
    Request request;
    request.profile = saved;
    if (const char* forced = std::getenv("DCP_VULKAN_PROFILE"); forced && *forced) {
        Profile profile{};
        if (ParseProfile(forced, profile)) {
            request.profile = profile;
            request.development = true;
        } else {
            std::printf("GPU: DCP_VULKAN_PROFILE=%s is not a profile (auto, vulkan13, vulkan12, vulkan11)\n",
                        forced);
        }
    }
    if (const char* fallbacks = std::getenv("DCP_VULKAN_FALLBACKS"); fallbacks && *fallbacks) {
        std::vector<std::string> unknown;
        request.overrides = ParseOverrides(fallbacks, &unknown);
        request.development |= request.overrides.Any();
        for (const std::string& name : unknown) {
            std::printf("GPU: DCP_VULKAN_FALLBACKS: unknown fallback %s\n", name.c_str());
        }
    }
    return request;
}

DeviceInfo QueryDeviceInfo(vk::PhysicalDevice physical, u32 loader_version, u32 instance_version) {
    DeviceInfo info;
    const vk::PhysicalDeviceProperties properties = physical.getProperties();
    info.name = properties.deviceName.data();
    info.loader_version = loader_version;
    info.instance_version = instance_version;
    info.device_version = properties.apiVersion;
    info.extensions = ExtensionNames(physical);
#ifdef __ANDROID__
    info.allow_committed_arenas = true;
#endif
    if (const auto family = GraphicsFamily(physical)) {
        info.graphics_queue_sparse = bool(family->queueFlags & vk::QueueFlagBits::eSparseBinding);
    } else {
        info.graphics_queue = false;
        info.graphics_queue_sparse = false;
    }
    const u32 effective = info.EffectiveVersion();
    if (effective < Api11) {
        return info;
    }

    vk::PhysicalDeviceFeatures2 base{};
    vk::PhysicalDeviceVulkan11Features v11{};
    vk::PhysicalDeviceVulkan12Features v12{};
    vk::PhysicalDeviceVulkan13Features v13{};
    vk::PhysicalDevice16BitStorageFeatures storage16{};
    vk::PhysicalDeviceShaderDrawParametersFeatures draw_parameters{};
    vk::PhysicalDeviceTimelineSemaphoreFeatures timeline{};
    vk::PhysicalDeviceBufferDeviceAddressFeatures address{};
    vk::PhysicalDeviceSeparateDepthStencilLayoutsFeatures layouts{};
    vk::PhysicalDeviceShaderFloat16Int8Features float16_int8{};
    vk::PhysicalDevice8BitStorageFeatures storage8{};
    vk::PhysicalDeviceUniformBufferStandardLayoutFeatures uniform_layout{};
    vk::PhysicalDeviceScalarBlockLayoutFeatures scalar_layout{};
    vk::PhysicalDeviceDynamicRenderingFeatures rendering{};
    vk::PhysicalDeviceSynchronization2Features sync2{};
    vk::PhysicalDeviceMaintenance4Features maintenance4{};
    vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT dynamic_state{};
    vk::PhysicalDeviceExtendedDynamicState2FeaturesEXT dynamic_state2{};
    vk::PhysicalDeviceShaderDemoteToHelperInvocationFeatures demote{};
    vk::PhysicalDeviceSubgroupSizeControlFeatures subgroup_size{};
    vk::PhysicalDeviceRobustness2FeaturesEXT robustness2{};
    vk::PhysicalDeviceImageRobustnessFeatures image_robustness{};
    vk::PhysicalDeviceVertexAttributeDivisorFeatures divisor{};

    Chain chain{base};
    if (effective >= Api12) {
        chain.Add(v11);
        chain.Add(v12);
    } else {
        chain.Add(storage16);
        chain.Add(draw_parameters);
        if (info.Has(Ext::TimelineSemaphore)) {
            chain.Add(timeline);
        }
        if (info.Has(Ext::BufferDeviceAddress)) {
            chain.Add(address);
        }
        if (info.Has(Ext::SeparateDepthStencilLayouts)) {
            chain.Add(layouts);
        }
        if (info.Has(Ext::ShaderFloat16Int8)) {
            chain.Add(float16_int8);
        }
        if (info.Has(Ext::Storage8Bit)) {
            chain.Add(storage8);
        }
        if (info.Has(Ext::UniformBufferStandardLayout)) {
            chain.Add(uniform_layout);
        }
        if (info.Has(Ext::ScalarBlockLayout)) {
            chain.Add(scalar_layout);
        }
    }
    if (effective >= Api13) {
        chain.Add(v13);
    } else {
        if (info.Has(Ext::DynamicRendering)) {
            chain.Add(rendering);
        }
        if (info.Has(Ext::Synchronization2)) {
            chain.Add(sync2);
        }
        if (info.Has(Ext::Maintenance4)) {
            chain.Add(maintenance4);
        }
        if (info.Has(Ext::ExtendedDynamicState)) {
            chain.Add(dynamic_state);
        }
        if (info.Has(Ext::ExtendedDynamicState2)) {
            chain.Add(dynamic_state2);
        }
        if (info.Has(Ext::DemoteToHelperInvocation)) {
            chain.Add(demote);
        }
        if (info.Has(Ext::SubgroupSizeControl)) {
            chain.Add(subgroup_size);
        }
    }
    if (info.Has(Ext::Robustness2)) {
        chain.Add(robustness2);
    }
    if (effective < Api13 && info.Has(Ext::ImageRobustness)) {
        chain.Add(image_robustness);
    }
    if (info.Has(Ext::VertexAttributeDivisor)) {
        chain.Add(divisor);
    }
    physical.getFeatures2(&base);

    Features& f = info.features;
    const vk::PhysicalDeviceFeatures& core = base.features;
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
        // Core in 1.3 as dynamic states, not as feature bits.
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

Decision Evaluate(vk::PhysicalDevice physical, u32 loader_version, u32 instance_version, const Request& request) {
    return Negotiate(QueryDeviceInfo(physical, loader_version, instance_version), request.profile,
                     request.overrides);
}

Properties QueryProperties(vk::PhysicalDevice physical, const DeviceInfo& info, const Decision& decision) {
    Properties out;
    const u32 effective = info.EffectiveVersion();
    vk::PhysicalDeviceProperties2 base{};
    vk::PhysicalDeviceVulkan11Properties v11{};
    vk::PhysicalDeviceVulkan12Properties v12{};
    vk::PhysicalDeviceVulkan13Properties v13{};
    vk::PhysicalDeviceSubgroupProperties subgroup{};
    vk::PhysicalDeviceMaintenance3Properties maintenance3{};
    vk::PhysicalDeviceFloatControlsProperties float_controls{};
    vk::PhysicalDeviceDriverProperties driver{};
    vk::PhysicalDeviceMaintenance4Properties maintenance4{};
    vk::PhysicalDeviceSubgroupSizeControlProperties subgroup_size{};
    vk::PhysicalDevicePushDescriptorPropertiesKHR push_descriptor{};

    Chain chain{base};
    if (effective >= Api12) {
        chain.Add(v11);
        chain.Add(v12);
    } else {
        chain.Add(subgroup);
        chain.Add(maintenance3);
        if (info.Has(Ext::ShaderFloatControls)) {
            chain.Add(float_controls);
        }
        if (info.Has(Ext::DriverProperties)) {
            chain.Add(driver);
        }
    }
    const bool core13 = decision.Modern() && effective >= Api13;
    if (core13) {
        chain.Add(v13);
    } else {
        if (decision.UsesExtension(Ext::Maintenance4)) {
            chain.Add(maintenance4);
        }
        if (decision.UsesExtension(Ext::SubgroupSizeControl)) {
            chain.Add(subgroup_size);
        }
    }
    if (decision.descriptors == DescriptorPath::Push && info.Has(Ext::PushDescriptor)) {
        chain.Add(push_descriptor);
    }
    physical.getProperties2(&base);

    if (effective >= Api12) {
        out.vk11 = v11;
        out.vk12 = v12;
    } else {
        out.vk11.subgroupSize = subgroup.subgroupSize;
        out.vk11.subgroupSupportedStages = subgroup.supportedStages;
        out.vk11.subgroupSupportedOperations = subgroup.supportedOperations;
        out.vk11.subgroupQuadOperationsInAllStages = subgroup.quadOperationsInAllStages;
        out.vk11.maxPerSetDescriptors = maintenance3.maxPerSetDescriptors;
        out.vk11.maxMemoryAllocationSize = maintenance3.maxMemoryAllocationSize;
        out.vk12.driverID = driver.driverID;
        out.vk12.driverName = driver.driverName;
        out.vk12.driverInfo = driver.driverInfo;
        out.vk12.conformanceVersion = driver.conformanceVersion;
        out.vk12.denormBehaviorIndependence = float_controls.denormBehaviorIndependence;
        out.vk12.roundingModeIndependence = float_controls.roundingModeIndependence;
        out.vk12.shaderSignedZeroInfNanPreserveFloat16 = float_controls.shaderSignedZeroInfNanPreserveFloat16;
        out.vk12.shaderSignedZeroInfNanPreserveFloat32 = float_controls.shaderSignedZeroInfNanPreserveFloat32;
        out.vk12.shaderSignedZeroInfNanPreserveFloat64 = float_controls.shaderSignedZeroInfNanPreserveFloat64;
        out.vk12.shaderDenormPreserveFloat16 = float_controls.shaderDenormPreserveFloat16;
        out.vk12.shaderDenormPreserveFloat32 = float_controls.shaderDenormPreserveFloat32;
        out.vk12.shaderDenormPreserveFloat64 = float_controls.shaderDenormPreserveFloat64;
        out.vk12.shaderDenormFlushToZeroFloat16 = float_controls.shaderDenormFlushToZeroFloat16;
        out.vk12.shaderDenormFlushToZeroFloat32 = float_controls.shaderDenormFlushToZeroFloat32;
        out.vk12.shaderDenormFlushToZeroFloat64 = float_controls.shaderDenormFlushToZeroFloat64;
        out.vk12.shaderRoundingModeRTEFloat16 = float_controls.shaderRoundingModeRTEFloat16;
        out.vk12.shaderRoundingModeRTEFloat32 = float_controls.shaderRoundingModeRTEFloat32;
        out.vk12.shaderRoundingModeRTEFloat64 = float_controls.shaderRoundingModeRTEFloat64;
        out.vk12.shaderRoundingModeRTZFloat16 = float_controls.shaderRoundingModeRTZFloat16;
        out.vk12.shaderRoundingModeRTZFloat32 = float_controls.shaderRoundingModeRTZFloat32;
        out.vk12.shaderRoundingModeRTZFloat64 = float_controls.shaderRoundingModeRTZFloat64;
    }
    if (core13) {
        out.vk13 = v13;
    } else {
        // Without VK_KHR_maintenance4 the buffer limit is not reported; the smallest limit seen on
        // shipping drivers (2 GiB) keeps every buffer creatable.
        out.vk13.maxBufferSize = decision.UsesExtension(Ext::Maintenance4)
                                     ? maintenance4.maxBufferSize
                                     : std::min<vk::DeviceSize>(out.vk11.maxMemoryAllocationSize, 2ull << 30);
        if (decision.UsesExtension(Ext::SubgroupSizeControl)) {
            out.vk13.minSubgroupSize = subgroup_size.minSubgroupSize;
            out.vk13.maxSubgroupSize = subgroup_size.maxSubgroupSize;
            out.vk13.maxComputeWorkgroupSubgroups = subgroup_size.maxComputeWorkgroupSubgroups;
            out.vk13.requiredSubgroupSizeStages = subgroup_size.requiredSubgroupSizeStages;
        }
    }
    out.push_descriptor = push_descriptor;
    return out;
}

vk::FormatProperties3 QueryFormatProperties(vk::PhysicalDevice physical, vk::Format format, bool flags2,
                                            const vk::PhysicalDeviceFeatures& features) {
    vk::FormatProperties3 properties3{};
    if (flags2) {
        vk::FormatProperties2 properties2{.pNext = &properties3};
        physical.getFormatProperties2(format, &properties2);
        return properties3;
    }
    // VK_KHR_format_feature_flags2 defines the 64-bit flags of a legacy query: the low 32 bits are
    // the same, read/write without format follow the device features, and every sampled depth
    // format supports comparison.
    const vk::FormatProperties legacy = physical.getFormatProperties(format);
    const auto widen = [&](vk::FormatFeatureFlags flags) {
        auto wide = vk::FormatFeatureFlags2(VkFormatFeatureFlags2(VkFormatFeatureFlags(flags)));
        if (flags & vk::FormatFeatureFlagBits::eStorageImage) {
            if (features.shaderStorageImageReadWithoutFormat) {
                wide |= vk::FormatFeatureFlagBits2::eStorageReadWithoutFormat;
            }
            if (features.shaderStorageImageWriteWithoutFormat) {
                wide |= vk::FormatFeatureFlagBits2::eStorageWriteWithoutFormat;
            }
        }
        if ((flags & vk::FormatFeatureFlagBits::eSampledImage) &&
            RenderPass::HasDepth(static_cast<VkFormat>(format))) {
            wide |= vk::FormatFeatureFlagBits2::eSampledImageDepthComparison;
        }
        return wide;
    };
    properties3.linearTilingFeatures = widen(legacy.linearTilingFeatures);
    properties3.optimalTilingFeatures = widen(legacy.optimalTilingFeatures);
    properties3.bufferFeatures = widen(legacy.bufferFeatures);
    return properties3;
}

// ---------------------------------------------------------------------------------------------
// Fallback state and dispatch entries.

struct Runtime::Impl {
    Decision decision;
    VkDevice device;
    Sync::StageSupport stages;

    struct Real {
        PFN_vkCmdPipelineBarrier cmd_pipeline_barrier{};
        PFN_vkCmdWriteTimestamp cmd_write_timestamp{};
        PFN_vkCreateRenderPass2 create_render_pass2{};
        PFN_vkDestroyRenderPass destroy_render_pass{};
        PFN_vkCreateFramebuffer create_framebuffer{};
        PFN_vkDestroyFramebuffer destroy_framebuffer{};
        PFN_vkCmdBeginRenderPass cmd_begin_render_pass{};
        PFN_vkCmdEndRenderPass cmd_end_render_pass{};
        PFN_vkCreateGraphicsPipelines create_graphics_pipelines{};
        PFN_vkCreateImage create_image{};
        PFN_vkDestroyImage destroy_image{};
        PFN_vkCreateImageView create_image_view{};
        PFN_vkDestroyImageView destroy_image_view{};
        PFN_vkCreateDescriptorSetLayout create_descriptor_set_layout{};
        PFN_vkCreatePipelineLayout create_pipeline_layout{};
        PFN_vkDestroyPipelineLayout destroy_pipeline_layout{};
        PFN_vkAllocateCommandBuffers allocate_command_buffers{};
        PFN_vkFreeCommandBuffers free_command_buffers{};
        PFN_vkDestroyCommandPool destroy_command_pool{};
        PFN_vkBeginCommandBuffer begin_command_buffer{};
        PFN_vkCreateDescriptorPool create_descriptor_pool{};
        PFN_vkDestroyDescriptorPool destroy_descriptor_pool{};
        PFN_vkResetDescriptorPool reset_descriptor_pool{};
        PFN_vkAllocateDescriptorSets allocate_descriptor_sets{};
        PFN_vkUpdateDescriptorSets update_descriptor_sets{};
        PFN_vkCmdBindDescriptorSets cmd_bind_descriptor_sets{};
        PFN_vkCreateBuffer create_buffer{};
        PFN_vkDestroyBuffer destroy_buffer{};
        PFN_vkGetBufferMemoryRequirements2 get_buffer_memory_requirements2{};
    } real;

    // Render passes standing in for dynamic rendering.
    struct FramebufferKey {
        VkRenderPass pass{};
        std::array<VkImageView, RenderPass::MaxColorAttachments + 1> views{};
        u32 count{};
        u32 width{};
        u32 height{};
        u32 layers{};
        bool operator==(const FramebufferKey&) const = default;
    };
    struct FramebufferKeyHash {
        size_t operator()(const FramebufferKey& key) const {
            size_t hash = std::hash<u64>{}(u64(key.pass));
            for (u32 i = 0; i < key.count; ++i) {
                hash = hash * 31 + std::hash<u64>{}(u64(key.views[i]));
            }
            return hash ^ (size_t(key.width) << 1) ^ (size_t(key.height) << 17) ^ (size_t(key.layers) << 33);
        }
    };
    mutable std::mutex pass_mutex;
    std::unordered_map<VkImage, VkSampleCountFlagBits> image_samples;
    std::unordered_map<VkImageView, RenderPass::ViewInfo> views;
    mutable std::unordered_map<RenderPass::Desc, VkRenderPass, RenderPass::DescHash> passes;
    std::unordered_map<FramebufferKey, VkFramebuffer, FramebufferKeyHash> framebuffers;
    std::unordered_multimap<VkImageView, FramebufferKey> view_framebuffers;

    // Descriptor pools standing in for push descriptors.
    struct CommandPools {
        std::vector<VkDescriptorPool> pools;
        size_t current = 0;
    };
    std::mutex descriptor_mutex;
    std::unordered_map<VkPipelineLayout, std::vector<VkDescriptorSetLayout>> pipeline_layouts;
    std::unordered_map<VkCommandBuffer, CommandPools> command_pools;
    std::unordered_map<VkCommandBuffer, VkCommandPool> owners;
    std::vector<VkDescriptorPool> spare_pools;

    std::atomic<bool> widened_logged{false};
    std::atomic<bool> chain_logged{false};

    bool EmulatesRendering() const {
        return decision.rendering == RenderingPath::RenderPass;
    }
    bool EmulatesPushDescriptors() const {
        return decision.descriptors == DescriptorPath::Sets;
    }

    VkRenderPass Pass(const RenderPass::Desc& desc) const;
    VkFramebuffer Framebuffer(VkRenderPass pass, const RenderPass::BeginDesc& begin);
    void ForgetView(VkImageView view);
    VkDescriptorPool NewDescriptorPool();
    void ReleasePools(VkCommandBuffer buffer);
    ~Impl();
};

namespace {

Runtime* g_active = nullptr;
Runtime::Impl* g_impl = nullptr;

VkRenderPass CreatePass(const Runtime::Impl& impl, const RenderPass::Desc& desc) {
    std::array<VkAttachmentDescription2, RenderPass::MaxColorAttachments + 1> attachments{};
    std::array<VkAttachmentReference2, RenderPass::MaxColorAttachments> color_refs{};
    VkAttachmentReference2 depth_ref{.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
    VkAttachmentDescriptionStencilLayout stencil_layout{.sType =
                                                            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_STENCIL_LAYOUT};
    VkAttachmentReferenceStencilLayout stencil_ref{.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_STENCIL_LAYOUT};
    u32 count = 0;
    for (u32 i = 0; i < desc.color_count; ++i) {
        const RenderPass::Attachment& color = desc.colors[i];
        color_refs[i] = {
            .sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2,
            .attachment = VK_ATTACHMENT_UNUSED,
            .layout = VK_IMAGE_LAYOUT_UNDEFINED,
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        };
        if (!color.Used()) {
            continue;
        }
        attachments[count] = {
            .sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2,
            .format = color.format,
            .samples = color.samples,
            .loadOp = color.load,
            .storeOp = color.store,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = color.layout,
            .finalLayout = color.layout,
        };
        color_refs[i].attachment = count++;
        color_refs[i].layout = color.layout;
    }
    const RenderPass::Attachment& ds = desc.depth_stencil;
    if (ds.Used()) {
        attachments[count] = {
            .sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2,
            .format = ds.format,
            .samples = ds.samples,
            .loadOp = ds.load,
            .storeOp = ds.store,
            .stencilLoadOp = ds.stencil_load,
            .stencilStoreOp = ds.stencil_store,
            .initialLayout = ds.layout,
            .finalLayout = ds.layout,
        };
        VkImageAspectFlags aspects = 0;
        if (RenderPass::HasDepth(ds.format)) {
            aspects |= VK_IMAGE_ASPECT_DEPTH_BIT;
        }
        if (RenderPass::HasStencil(ds.format)) {
            aspects |= VK_IMAGE_ASPECT_STENCIL_BIT;
        }
        depth_ref.attachment = count;
        depth_ref.layout = ds.layout;
        depth_ref.aspectMask = aspects;
        if (desc.SeparateStencilLayout()) {
            stencil_layout.stencilInitialLayout = ds.stencil_layout;
            stencil_layout.stencilFinalLayout = ds.stencil_layout;
            attachments[count].pNext = &stencil_layout;
            stencil_ref.stencilLayout = ds.stencil_layout;
            depth_ref.pNext = &stencil_ref;
        }
        ++count;
    }
    const VkSubpassDescription2 subpass = {
        .sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2,
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = desc.color_count,
        .pColorAttachments = color_refs.data(),
        .pDepthStencilAttachment = ds.Used() ? &depth_ref : nullptr,
    };
    const VkRenderPassCreateInfo2 info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2,
        .attachmentCount = count,
        .pAttachments = attachments.data(),
        .subpassCount = 1,
        .pSubpasses = &subpass,
    };
    VkRenderPass pass{};
    const VkResult result = impl.real.create_render_pass2(impl.device, &info, nullptr, &pass);
    ASSERT_MSG(result == VK_SUCCESS, "Vulkan compatibility: render pass creation failed: {}",
               vk::to_string(vk::Result(result)));
    return pass;
}

void LogWidenedOnce(Runtime::Impl& impl) {
    if (!impl.widened_logged.exchange(true)) {
        std::printf("GPU: legacy barriers: a synchronization2 flag without a 1.0 equivalent was widened\n");
    }
}

VKAPI_ATTR void VKAPI_CALL PipelineBarrier2(VkCommandBuffer cmdbuf, const VkDependencyInfo* info) {
    auto& impl = *g_impl;
    const Sync::LegacyDependency dependency = Sync::ToLegacy(*info, impl.stages);
    ASSERT_MSG(!dependency.unsupported_layout,
               "Vulkan compatibility: a barrier uses a layout that needs synchronization2");
    if (dependency.widened) {
        LogWidenedOnce(impl);
    }
    for (const Sync::LegacyBarrier& barrier : dependency.barriers) {
        impl.real.cmd_pipeline_barrier(cmdbuf, barrier.src_stages, barrier.dst_stages, dependency.flags,
                                       u32(barrier.memory.size()), barrier.memory.data(),
                                       u32(barrier.buffers.size()), barrier.buffers.data(),
                                       u32(barrier.images.size()), barrier.images.data());
    }
}

VKAPI_ATTR void VKAPI_CALL WriteTimestamp2(VkCommandBuffer cmdbuf, VkPipelineStageFlags2 stage, VkQueryPool pool,
                                           uint32_t query) {
    g_impl->real.cmd_write_timestamp(cmdbuf, Sync::ToLegacyTimestampStage(stage, g_impl->stages), pool, query);
}

VKAPI_ATTR void VKAPI_CALL BeginRendering(VkCommandBuffer cmdbuf, const VkRenderingInfo* info) {
    auto& impl = *g_impl;
    const RenderPass::BeginDesc begin = RenderPass::DescribeBegin(*info, [&](VkImageView view) {
        std::scoped_lock lock{impl.pass_mutex};
        const auto it = impl.views.find(view);
        ASSERT_MSG(it != impl.views.end(), "Vulkan compatibility: rendering to an image view it never saw created");
        return it->second;
    });
    ASSERT_MSG(begin.unsupported.empty(), "Vulkan compatibility: render passes cannot express {}",
               begin.unsupported);
    const VkRenderPass pass = impl.Pass(begin.desc);
    // Clear and load passes over the same targets share one framebuffer.
    const VkRenderPass framebuffer_pass = impl.Pass(RenderPass::CompatibleOnly(begin.desc));
    const VkRenderPassBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = pass,
        .framebuffer = impl.Framebuffer(framebuffer_pass, begin),
        .renderArea = info->renderArea,
        .clearValueCount = begin.attachment_count,
        .pClearValues = begin.clears.data(),
    };
    const VkSubpassContents contents = (info->flags & VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT)
                                           ? VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS
                                           : VK_SUBPASS_CONTENTS_INLINE;
    impl.real.cmd_begin_render_pass(cmdbuf, &begin_info, contents);
}

VKAPI_ATTR void VKAPI_CALL EndRendering(VkCommandBuffer cmdbuf) {
    g_impl->real.cmd_end_render_pass(cmdbuf);
}

const VkBaseInStructure* FindInChain(const void* next, VkStructureType type) {
    for (auto* item = static_cast<const VkBaseInStructure*>(next); item; item = item->pNext) {
        if (item->sType == type) {
            return item;
        }
    }
    return nullptr;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateGraphicsPipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                                       const VkGraphicsPipelineCreateInfo* infos,
                                                       const VkAllocationCallbacks* allocator,
                                                       VkPipeline* pipelines) {
    auto& impl = *g_impl;
    boost::container::small_vector<VkGraphicsPipelineCreateInfo, 4> patched(infos, infos + count);
    for (VkGraphicsPipelineCreateInfo& info : patched) {
        if (info.renderPass != VK_NULL_HANDLE) {
            continue;
        }
        const auto* rendering = reinterpret_cast<const VkPipelineRenderingCreateInfo*>(
            FindInChain(info.pNext, VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO));
        const auto* mixed = reinterpret_cast<const VkAttachmentSampleCountInfoAMD*>(
            FindInChain(info.pNext, VK_STRUCTURE_TYPE_ATTACHMENT_SAMPLE_COUNT_INFO_AMD));
        const VkPipelineRenderingCreateInfo none{.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        const VkSampleCountFlagBits samples =
            info.pMultisampleState ? info.pMultisampleState->rasterizationSamples : VK_SAMPLE_COUNT_1_BIT;
        info.renderPass = impl.Pass(RenderPass::DescribePipeline(rendering ? *rendering : none, samples, mixed));
        info.subpass = 0;
        // The dynamic rendering structures only describe what the render pass now does.
        const void* next = info.pNext;
        while (next) {
            const auto* item = static_cast<const VkBaseInStructure*>(next);
            if (item->sType != VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO &&
                item->sType != VK_STRUCTURE_TYPE_ATTACHMENT_SAMPLE_COUNT_INFO_AMD) {
                break;
            }
            next = item->pNext;
        }
        info.pNext = next;
        if ((rendering && FindInChain(next, VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO)) &&
            !impl.chain_logged.exchange(true)) {
            std::printf("GPU: render passes: a pipeline keeps VkPipelineRenderingCreateInfo deeper in its chain\n");
        }
    }
    return impl.real.create_graphics_pipelines(device, cache, count, patched.data(), allocator, pipelines);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice device, const VkImageCreateInfo* info,
                                           const VkAllocationCallbacks* allocator, VkImage* image) {
    auto& impl = *g_impl;
    const VkResult result = impl.real.create_image(device, info, allocator, image);
    if (result == VK_SUCCESS) {
        std::scoped_lock lock{impl.pass_mutex};
        impl.image_samples[*image] = info->samples;
    }
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks* allocator) {
    auto& impl = *g_impl;
    {
        std::scoped_lock lock{impl.pass_mutex};
        impl.image_samples.erase(image);
    }
    impl.real.destroy_image(device, image, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImageView(VkDevice device, const VkImageViewCreateInfo* info,
                                               const VkAllocationCallbacks* allocator, VkImageView* view) {
    auto& impl = *g_impl;
    const VkResult result = impl.real.create_image_view(device, info, allocator, view);
    if (result == VK_SUCCESS) {
        std::scoped_lock lock{impl.pass_mutex};
        // Swapchain images are not created through vkCreateImage and have one sample.
        const auto image = impl.image_samples.find(info->image);
        impl.views[*view] = {
            .format = info->format,
            .samples = image != impl.image_samples.end() ? image->second : VK_SAMPLE_COUNT_1_BIT,
        };
    }
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyImageView(VkDevice device, VkImageView view,
                                            const VkAllocationCallbacks* allocator) {
    g_impl->ForgetView(view);
    g_impl->real.destroy_image_view(device, view, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDescriptorSetLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo* info,
                                                         const VkAllocationCallbacks* allocator,
                                                         VkDescriptorSetLayout* layout) {
    VkDescriptorSetLayoutCreateInfo copy = *info;
    copy.flags &= ~VkDescriptorSetLayoutCreateFlags(VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR);
    return g_impl->real.create_descriptor_set_layout(device, &copy, allocator, layout);
}

VKAPI_ATTR VkResult VKAPI_CALL CreatePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo* info,
                                                    const VkAllocationCallbacks* allocator, VkPipelineLayout* layout) {
    auto& impl = *g_impl;
    const VkResult result = impl.real.create_pipeline_layout(device, info, allocator, layout);
    if (result == VK_SUCCESS) {
        std::scoped_lock lock{impl.descriptor_mutex};
        impl.pipeline_layouts[*layout].assign(info->pSetLayouts, info->pSetLayouts + info->setLayoutCount);
    }
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyPipelineLayout(VkDevice device, VkPipelineLayout layout,
                                                 const VkAllocationCallbacks* allocator) {
    auto& impl = *g_impl;
    {
        std::scoped_lock lock{impl.descriptor_mutex};
        impl.pipeline_layouts.erase(layout);
    }
    impl.real.destroy_pipeline_layout(device, layout, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL AllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo* info,
                                                      VkCommandBuffer* buffers) {
    auto& impl = *g_impl;
    const VkResult result = impl.real.allocate_command_buffers(device, info, buffers);
    if (result == VK_SUCCESS) {
        std::scoped_lock lock{impl.descriptor_mutex};
        for (u32 i = 0; i < info->commandBufferCount; ++i) {
            impl.owners[buffers[i]] = info->commandPool;
        }
    }
    return result;
}

VKAPI_ATTR void VKAPI_CALL FreeCommandBuffers(VkDevice device, VkCommandPool pool, uint32_t count,
                                              const VkCommandBuffer* buffers) {
    auto& impl = *g_impl;
    {
        std::scoped_lock lock{impl.descriptor_mutex};
        for (u32 i = 0; i < count; ++i) {
            impl.ReleasePools(buffers[i]);
            impl.owners.erase(buffers[i]);
        }
    }
    impl.real.free_command_buffers(device, pool, count, buffers);
}

VKAPI_ATTR void VKAPI_CALL DestroyCommandPool(VkDevice device, VkCommandPool pool,
                                              const VkAllocationCallbacks* allocator) {
    auto& impl = *g_impl;
    {
        std::scoped_lock lock{impl.descriptor_mutex};
        std::erase_if(impl.owners, [&](const auto& owner) {
            if (owner.second != pool) {
                return false;
            }
            impl.ReleasePools(owner.first);
            return true;
        });
    }
    impl.real.destroy_command_pool(device, pool, allocator);
}

// A command buffer may only begin when none of its earlier submissions is pending, so the sets it
// used are free again.
VKAPI_ATTR VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer cmdbuf, const VkCommandBufferBeginInfo* info) {
    auto& impl = *g_impl;
    {
        std::scoped_lock lock{impl.descriptor_mutex};
        if (const auto it = impl.command_pools.find(cmdbuf); it != impl.command_pools.end()) {
            for (size_t i = 0; i <= it->second.current && i < it->second.pools.size(); ++i) {
                impl.real.reset_descriptor_pool(impl.device, it->second.pools[i], 0);
            }
            it->second.current = 0;
        }
    }
    return impl.real.begin_command_buffer(cmdbuf, info);
}

VKAPI_ATTR void VKAPI_CALL PushDescriptorSet(VkCommandBuffer cmdbuf, VkPipelineBindPoint bind_point,
                                             VkPipelineLayout layout, uint32_t set, uint32_t count,
                                             const VkWriteDescriptorSet* writes) {
    auto& impl = *g_impl;
    VkDescriptorSetLayout set_layout{};
    Runtime::Impl::CommandPools* pools{};
    {
        std::scoped_lock lock{impl.descriptor_mutex};
        const auto it = impl.pipeline_layouts.find(layout);
        ASSERT_MSG(it != impl.pipeline_layouts.end() && set < it->second.size(),
                   "Vulkan compatibility: push descriptors for an unknown pipeline layout");
        set_layout = it->second[set];
        pools = &impl.command_pools[cmdbuf];
    }
    // The command buffer is externally synchronised, and so are the pools only it uses.
    VkDescriptorSet descriptor_set{};
    while (true) {
        if (pools->current == pools->pools.size()) {
            std::scoped_lock lock{impl.descriptor_mutex};
            pools->pools.push_back(impl.NewDescriptorPool());
        }
        const VkDescriptorSetAllocateInfo allocate = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = pools->pools[pools->current],
            .descriptorSetCount = 1,
            .pSetLayouts = &set_layout,
        };
        const VkResult result = impl.real.allocate_descriptor_sets(impl.device, &allocate, &descriptor_set);
        if (result == VK_SUCCESS) {
            break;
        }
        ASSERT_MSG(result == VK_ERROR_OUT_OF_POOL_MEMORY || result == VK_ERROR_FRAGMENTED_POOL,
                   "Vulkan compatibility: descriptor set allocation failed: {}", vk::to_string(vk::Result(result)));
        ++pools->current;
    }
    boost::container::small_vector<VkWriteDescriptorSet, 16> copies(writes, writes + count);
    for (VkWriteDescriptorSet& write : copies) {
        write.dstSet = descriptor_set;
    }
    impl.real.update_descriptor_sets(impl.device, count, copies.data(), 0, nullptr);
    impl.real.cmd_bind_descriptor_sets(cmdbuf, bind_point, layout, set, 1, &descriptor_set, 0, nullptr);
}

VKAPI_ATTR void VKAPI_CALL GetDeviceBufferMemoryRequirements(VkDevice device,
                                                             const VkDeviceBufferMemoryRequirements* info,
                                                             VkMemoryRequirements2* requirements) {
    // Without VK_KHR_maintenance4: the requirements of a buffer created with the same parameters.
    auto& impl = *g_impl;
    VkBuffer buffer{};
    const VkResult result = impl.real.create_buffer(device, info->pCreateInfo, nullptr, &buffer);
    ASSERT_MSG(result == VK_SUCCESS, "Vulkan compatibility: buffer requirement probe failed: {}",
               vk::to_string(vk::Result(result)));
    const VkBufferMemoryRequirementsInfo2 query = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,
        .buffer = buffer,
    };
    impl.real.get_buffer_memory_requirements2(device, &query, requirements);
    impl.real.destroy_buffer(device, buffer, nullptr);
}

} // namespace

VkRenderPass Runtime::Impl::Pass(const RenderPass::Desc& desc) const {
    std::scoped_lock lock{pass_mutex};
    if (const auto it = passes.find(desc); it != passes.end()) {
        return it->second;
    }
    const VkRenderPass pass = CreatePass(*this, desc);
    passes.emplace(desc, pass);
    return pass;
}

VkFramebuffer Runtime::Impl::Framebuffer(VkRenderPass pass, const RenderPass::BeginDesc& begin) {
    FramebufferKey key{
        .pass = pass,
        .count = begin.attachment_count,
        .width = begin.width,
        .height = begin.height,
        .layers = begin.layers,
    };
    std::copy_n(begin.views.begin(), begin.attachment_count, key.views.begin());
    std::scoped_lock lock{pass_mutex};
    if (const auto it = framebuffers.find(key); it != framebuffers.end()) {
        return it->second;
    }
    const VkFramebufferCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = pass,
        .attachmentCount = key.count,
        .pAttachments = key.views.data(),
        .width = std::max(key.width, 1u),
        .height = std::max(key.height, 1u),
        .layers = key.layers,
    };
    VkFramebuffer framebuffer{};
    const VkResult result = real.create_framebuffer(device, &info, nullptr, &framebuffer);
    ASSERT_MSG(result == VK_SUCCESS, "Vulkan compatibility: framebuffer creation failed: {}",
               vk::to_string(vk::Result(result)));
    framebuffers.emplace(key, framebuffer);
    for (u32 i = 0; i < key.count; ++i) {
        view_framebuffers.emplace(key.views[i], key);
    }
    return framebuffer;
}

// Work using the view has completed (a condition of destroying it), so has work using its framebuffers.
void Runtime::Impl::ForgetView(VkImageView view) {
    std::scoped_lock lock{pass_mutex};
    views.erase(view);
    const auto [first, last] = view_framebuffers.equal_range(view);
    std::vector<FramebufferKey> keys;
    for (auto it = first; it != last; ++it) {
        keys.push_back(it->second);
    }
    view_framebuffers.erase(view);
    for (const FramebufferKey& key : keys) {
        if (const auto it = framebuffers.find(key); it != framebuffers.end()) {
            real.destroy_framebuffer(device, it->second, nullptr);
            framebuffers.erase(it);
        }
        for (u32 i = 0; i < key.count; ++i) {
            if (key.views[i] == view) {
                continue;
            }
            const auto [begin, end] = view_framebuffers.equal_range(key.views[i]);
            for (auto it = begin; it != end;) {
                it = it->second == key ? view_framebuffers.erase(it) : std::next(it);
            }
        }
    }
}

VkDescriptorPool Runtime::Impl::NewDescriptorPool() {
    if (!spare_pools.empty()) {
        const VkDescriptorPool pool = spare_pools.back();
        spare_pools.pop_back();
        return pool;
    }
    static constexpr std::array types = {
        VK_DESCRIPTOR_TYPE_SAMPLER,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
    };
    std::array<VkDescriptorPoolSize, types.size()> sizes{};
    for (size_t i = 0; i < types.size(); ++i) {
        sizes[i] = {.type = types[i], .descriptorCount = 512};
    }
    const VkDescriptorPoolCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 128,
        .poolSizeCount = u32(sizes.size()),
        .pPoolSizes = sizes.data(),
    };
    VkDescriptorPool pool{};
    const VkResult result = real.create_descriptor_pool(device, &info, nullptr, &pool);
    ASSERT_MSG(result == VK_SUCCESS, "Vulkan compatibility: descriptor pool creation failed: {}",
               vk::to_string(vk::Result(result)));
    return pool;
}

// descriptor_mutex held; the command buffer is not pending (a condition of freeing it).
void Runtime::Impl::ReleasePools(VkCommandBuffer buffer) {
    const auto it = command_pools.find(buffer);
    if (it == command_pools.end()) {
        return;
    }
    for (const VkDescriptorPool pool : it->second.pools) {
        real.reset_descriptor_pool(device, pool, 0);
        spare_pools.push_back(pool);
    }
    command_pools.erase(it);
}

Runtime::Impl::~Impl() {
    for (const auto& [key, framebuffer] : framebuffers) {
        real.destroy_framebuffer(device, framebuffer, nullptr);
    }
    for (const auto& [desc, pass] : passes) {
        real.destroy_render_pass(device, pass, nullptr);
    }
    for (auto& [buffer, pools] : command_pools) {
        spare_pools.insert(spare_pools.end(), pools.pools.begin(), pools.pools.end());
    }
    for (const VkDescriptorPool pool : spare_pools) {
        real.destroy_descriptor_pool(device, pool, nullptr);
    }
}

Runtime::Runtime(const Decision& decision, vk::Device device, Sync::StageSupport stages)
    : impl{std::make_unique<Impl>()} {
    impl->decision = decision;
    impl->device = device;
    impl->stages = stages;
}

Runtime::~Runtime() {
    if (g_active != this) {
        return;
    }
    // Objects destroyed after this one still call through the dispatcher.
    auto& d = VULKAN_HPP_DEFAULT_DISPATCHER;
    const auto& r = impl->real;
    if (impl->EmulatesRendering()) {
        d.vkCreateGraphicsPipelines = r.create_graphics_pipelines;
        d.vkCreateImage = r.create_image;
        d.vkDestroyImage = r.destroy_image;
        d.vkCreateImageView = r.create_image_view;
        d.vkDestroyImageView = r.destroy_image_view;
        d.vkCmdBeginRendering = nullptr;
        d.vkCmdEndRendering = nullptr;
    }
    if (impl->EmulatesPushDescriptors()) {
        d.vkCreateDescriptorSetLayout = r.create_descriptor_set_layout;
        d.vkCreatePipelineLayout = r.create_pipeline_layout;
        d.vkDestroyPipelineLayout = r.destroy_pipeline_layout;
        d.vkAllocateCommandBuffers = r.allocate_command_buffers;
        d.vkFreeCommandBuffers = r.free_command_buffers;
        d.vkDestroyCommandPool = r.destroy_command_pool;
        d.vkBeginCommandBuffer = r.begin_command_buffer;
        d.vkCmdPushDescriptorSetKHR = nullptr;
    }
    if (impl->decision.sync == SyncPath::Legacy) {
        d.vkCmdPipelineBarrier2 = nullptr;
        d.vkCmdWriteTimestamp2 = nullptr;
    }
    if (!impl->decision.UsesExtension(Ext::Maintenance4)) {
        d.vkGetDeviceBufferMemoryRequirements = nullptr;
    }
    g_active = nullptr;
    g_impl = nullptr;
}

Runtime* Active() {
    return g_active;
}

vk::RenderPass Runtime::CompatibleRenderPass(std::span<const vk::Format> colors, vk::Format depth_stencil) const {
    if (!impl->EmulatesRendering()) {
        return {};
    }
    std::array<VkFormat, RenderPass::MaxColorAttachments> formats{};
    const u32 count = u32(std::min<size_t>(colors.size(), formats.size()));
    for (u32 i = 0; i < count; ++i) {
        formats[i] = static_cast<VkFormat>(colors[i]);
    }
    const VkPipelineRenderingCreateInfo rendering = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = count,
        .pColorAttachmentFormats = formats.data(),
        .depthAttachmentFormat = RenderPass::HasDepth(static_cast<VkFormat>(depth_stencil))
                                     ? static_cast<VkFormat>(depth_stencil)
                                     : VK_FORMAT_UNDEFINED,
        .stencilAttachmentFormat = RenderPass::HasStencil(static_cast<VkFormat>(depth_stencil))
                                       ? static_cast<VkFormat>(depth_stencil)
                                       : VK_FORMAT_UNDEFINED,
    };
    return impl->Pass(RenderPass::DescribePipeline(rendering, VK_SAMPLE_COUNT_1_BIT, nullptr));
}

std::string ValidateDispatch(const Decision& decision,
                             const vk::detail::DispatchLoaderDynamic& d) {
    std::vector<const char*> missing;
    const auto req = [&](auto fn, const char* name) {
        if (!fn) {
            missing.push_back(name);
        }
    };
    req(d.vkCreateCommandPool, "vkCreateCommandPool");
    req(d.vkAllocateCommandBuffers, "vkAllocateCommandBuffers");
    req(d.vkBeginCommandBuffer, "vkBeginCommandBuffer");
    req(d.vkEndCommandBuffer, "vkEndCommandBuffer");
    req(d.vkCmdPipelineBarrier, "vkCmdPipelineBarrier");
    req(d.vkCmdBeginRenderPass, "vkCmdBeginRenderPass");
    req(d.vkCmdEndRenderPass, "vkCmdEndRenderPass");
    req(d.vkCreateFramebuffer, "vkCreateFramebuffer");
    req(d.vkCreateDescriptorPool, "vkCreateDescriptorPool");
    req(d.vkAllocateDescriptorSets, "vkAllocateDescriptorSets");
    req(d.vkUpdateDescriptorSets, "vkUpdateDescriptorSets");
    req(d.vkCmdBindDescriptorSets, "vkCmdBindDescriptorSets");
    req(d.vkCreateGraphicsPipelines, "vkCreateGraphicsPipelines");
    req(d.vkCreateBuffer, "vkCreateBuffer");
    req(d.vkGetBufferMemoryRequirements2, "vkGetBufferMemoryRequirements2");
    req(d.vkCreateImage, "vkCreateImage");
    req(d.vkCreateImageView, "vkCreateImageView");
    req(d.vkQueueSubmit, "vkQueueSubmit");

    if (decision.rendering == RenderingPath::Core) {
        req(d.vkCmdBeginRendering, "vkCmdBeginRendering");
        req(d.vkCmdEndRendering, "vkCmdEndRendering");
    } else if (decision.rendering == RenderingPath::Khr) {
        req(d.vkCmdBeginRenderingKHR, "vkCmdBeginRenderingKHR");
        req(d.vkCmdEndRenderingKHR, "vkCmdEndRenderingKHR");
    } else {
        if (decision.api_version >= Api12) {
            req(d.vkCreateRenderPass2, "vkCreateRenderPass2");
        } else {
            req(d.vkCreateRenderPass2KHR, "vkCreateRenderPass2KHR");
        }
    }

    if (decision.sync == SyncPath::Core) {
        req(d.vkCmdPipelineBarrier2, "vkCmdPipelineBarrier2");
    } else if (decision.sync == SyncPath::Khr) {
        req(d.vkCmdPipelineBarrier2KHR, "vkCmdPipelineBarrier2KHR");
    }

    if (decision.descriptors == DescriptorPath::Push) {
        req(d.vkCmdPushDescriptorSetKHR, "vkCmdPushDescriptorSetKHR");
    }

    if (decision.api_version < Api12) {
        req(d.vkGetSemaphoreCounterValueKHR, "vkGetSemaphoreCounterValueKHR");
        req(d.vkWaitSemaphoresKHR, "vkWaitSemaphoresKHR");
        req(d.vkSignalSemaphoreKHR, "vkSignalSemaphoreKHR");
        req(d.vkGetBufferDeviceAddressKHR, "vkGetBufferDeviceAddressKHR");
        req(d.vkCreateRenderPass2KHR, "vkCreateRenderPass2KHR");
    } else {
        req(d.vkGetSemaphoreCounterValue, "vkGetSemaphoreCounterValue");
        req(d.vkWaitSemaphores, "vkWaitSemaphores");
        req(d.vkSignalSemaphore, "vkSignalSemaphore");
        req(d.vkGetBufferDeviceAddress, "vkGetBufferDeviceAddress");
        req(d.vkCreateRenderPass2, "vkCreateRenderPass2");
    }

    if (decision.extended_dynamic_state) {
        if (decision.api_version >= Api13) {
            req(d.vkCmdSetViewportWithCount, "vkCmdSetViewportWithCount");
            req(d.vkCmdSetScissorWithCount, "vkCmdSetScissorWithCount");
        } else {
            req(d.vkCmdSetViewportWithCountEXT, "vkCmdSetViewportWithCountEXT");
            req(d.vkCmdSetScissorWithCountEXT, "vkCmdSetScissorWithCountEXT");
        }
    }
    if (decision.extended_dynamic_state2) {
        if (decision.api_version >= Api13) {
            req(d.vkCmdSetRasterizerDiscardEnable, "vkCmdSetRasterizerDiscardEnable");
            req(d.vkCmdSetDepthBiasEnable, "vkCmdSetDepthBiasEnable");
            req(d.vkCmdSetPrimitiveRestartEnable, "vkCmdSetPrimitiveRestartEnable");
        } else {
            req(d.vkCmdSetRasterizerDiscardEnableEXT, "vkCmdSetRasterizerDiscardEnableEXT");
            req(d.vkCmdSetDepthBiasEnableEXT, "vkCmdSetDepthBiasEnableEXT");
            req(d.vkCmdSetPrimitiveRestartEnableEXT, "vkCmdSetPrimitiveRestartEnableEXT");
        }
    }

    if (missing.empty()) {
        return {};
    }
    std::string result = "Missing required Vulkan dispatch entry points:";
    for (const char* name : missing) {
        result += ' ';
        result += name;
    }
    return result;
}

bool Runtime::Install(std::string* error) {
    auto& d = VULKAN_HPP_DEFAULT_DISPATCHER;
    auto& r = impl->real;
    const Decision& decision = impl->decision;
    if (const std::string dispatch_error = ValidateDispatch(decision, d); !dispatch_error.empty()) {
        if (error) {
            *error = dispatch_error;
        }
        return false;
    }
    r.cmd_pipeline_barrier = d.vkCmdPipelineBarrier;
    r.cmd_write_timestamp = d.vkCmdWriteTimestamp;
    r.create_render_pass2 = decision.api_version >= Api12 ? d.vkCreateRenderPass2 : d.vkCreateRenderPass2KHR;
    r.destroy_render_pass = d.vkDestroyRenderPass;
    r.create_framebuffer = d.vkCreateFramebuffer;
    r.destroy_framebuffer = d.vkDestroyFramebuffer;
    r.cmd_begin_render_pass = d.vkCmdBeginRenderPass;
    r.cmd_end_render_pass = d.vkCmdEndRenderPass;
    r.create_graphics_pipelines = d.vkCreateGraphicsPipelines;
    r.create_image = d.vkCreateImage;
    r.destroy_image = d.vkDestroyImage;
    r.create_image_view = d.vkCreateImageView;
    r.destroy_image_view = d.vkDestroyImageView;
    r.create_descriptor_set_layout = d.vkCreateDescriptorSetLayout;
    r.create_pipeline_layout = d.vkCreatePipelineLayout;
    r.destroy_pipeline_layout = d.vkDestroyPipelineLayout;
    r.allocate_command_buffers = d.vkAllocateCommandBuffers;
    r.free_command_buffers = d.vkFreeCommandBuffers;
    r.destroy_command_pool = d.vkDestroyCommandPool;
    r.begin_command_buffer = d.vkBeginCommandBuffer;
    r.create_descriptor_pool = d.vkCreateDescriptorPool;
    r.destroy_descriptor_pool = d.vkDestroyDescriptorPool;
    r.reset_descriptor_pool = d.vkResetDescriptorPool;
    r.allocate_descriptor_sets = d.vkAllocateDescriptorSets;
    r.update_descriptor_sets = d.vkUpdateDescriptorSets;
    r.cmd_bind_descriptor_sets = d.vkCmdBindDescriptorSets;
    r.create_buffer = d.vkCreateBuffer;
    r.destroy_buffer = d.vkDestroyBuffer;
    r.get_buffer_memory_requirements2 = d.vkGetBufferMemoryRequirements2;
    g_impl = impl.get();
    g_active = this;

    // Vulkan 1.3 commands: the extension's entry point, a fallback, or nothing. The core pointer is
    // never left as the driver returned it, as some drivers hand out commands above the version.
    d.vkCmdBeginRendering = nullptr;
    d.vkCmdEndRendering = nullptr;
    if (decision.rendering == RenderingPath::Khr) {
        d.vkCmdBeginRendering = d.vkCmdBeginRenderingKHR;
        d.vkCmdEndRendering = d.vkCmdEndRenderingKHR;
    } else {
        ASSERT_MSG(r.create_render_pass2, "Vulkan compatibility: vkCreateRenderPass2 is unavailable");
        d.vkCmdBeginRendering = &BeginRendering;
        d.vkCmdEndRendering = &EndRendering;
        d.vkCreateGraphicsPipelines = &CreateGraphicsPipelines;
        d.vkCreateImage = &CreateImage;
        d.vkDestroyImage = &DestroyImage;
        d.vkCreateImageView = &CreateImageView;
        d.vkDestroyImageView = &DestroyImageView;
    }
    const bool khr_sync = decision.sync == SyncPath::Khr;
    d.vkCmdPipelineBarrier2 = khr_sync ? d.vkCmdPipelineBarrier2KHR : &PipelineBarrier2;
    d.vkCmdWriteTimestamp2 = khr_sync ? d.vkCmdWriteTimestamp2KHR : &WriteTimestamp2;
    d.vkQueueSubmit2 = khr_sync ? d.vkQueueSubmit2KHR : nullptr;
    d.vkCmdSetEvent2 = khr_sync ? d.vkCmdSetEvent2KHR : nullptr;
    d.vkCmdResetEvent2 = khr_sync ? d.vkCmdResetEvent2KHR : nullptr;
    d.vkCmdWaitEvents2 = khr_sync ? d.vkCmdWaitEvents2KHR : nullptr;

    const bool eds1 = decision.extended_dynamic_state;
    d.vkCmdSetCullMode = eds1 ? d.vkCmdSetCullModeEXT : nullptr;
    d.vkCmdSetFrontFace = eds1 ? d.vkCmdSetFrontFaceEXT : nullptr;
    d.vkCmdSetPrimitiveTopology = eds1 ? d.vkCmdSetPrimitiveTopologyEXT : nullptr;
    d.vkCmdSetViewportWithCount = eds1 ? d.vkCmdSetViewportWithCountEXT : nullptr;
    d.vkCmdSetScissorWithCount = eds1 ? d.vkCmdSetScissorWithCountEXT : nullptr;
    d.vkCmdBindVertexBuffers2 = eds1 ? d.vkCmdBindVertexBuffers2EXT : nullptr;
    d.vkCmdSetDepthTestEnable = eds1 ? d.vkCmdSetDepthTestEnableEXT : nullptr;
    d.vkCmdSetDepthWriteEnable = eds1 ? d.vkCmdSetDepthWriteEnableEXT : nullptr;
    d.vkCmdSetDepthCompareOp = eds1 ? d.vkCmdSetDepthCompareOpEXT : nullptr;
    d.vkCmdSetDepthBoundsTestEnable = eds1 ? d.vkCmdSetDepthBoundsTestEnableEXT : nullptr;
    d.vkCmdSetStencilTestEnable = eds1 ? d.vkCmdSetStencilTestEnableEXT : nullptr;
    d.vkCmdSetStencilOp = eds1 ? d.vkCmdSetStencilOpEXT : nullptr;
    const bool eds2 = decision.extended_dynamic_state2;
    d.vkCmdSetRasterizerDiscardEnable = eds2 ? d.vkCmdSetRasterizerDiscardEnableEXT : nullptr;
    d.vkCmdSetDepthBiasEnable = eds2 ? d.vkCmdSetDepthBiasEnableEXT : nullptr;
    d.vkCmdSetPrimitiveRestartEnable = eds2 ? d.vkCmdSetPrimitiveRestartEnableEXT : nullptr;

    const bool maintenance4 = decision.UsesExtension(Ext::Maintenance4);
    d.vkGetDeviceBufferMemoryRequirements =
        maintenance4 ? d.vkGetDeviceBufferMemoryRequirementsKHR : &GetDeviceBufferMemoryRequirements;
    d.vkGetDeviceImageMemoryRequirements = maintenance4 ? d.vkGetDeviceImageMemoryRequirementsKHR : nullptr;
    d.vkGetDeviceImageSparseMemoryRequirements =
        maintenance4 ? d.vkGetDeviceImageSparseMemoryRequirementsKHR : nullptr;
    d.vkCmdCopyBuffer2 = nullptr;
    d.vkCmdCopyImage2 = nullptr;
    d.vkCmdCopyBufferToImage2 = nullptr;
    d.vkCmdCopyImageToBuffer2 = nullptr;
    d.vkCmdBlitImage2 = nullptr;
    d.vkCmdResolveImage2 = nullptr;

    if (decision.descriptors == DescriptorPath::Sets) {
        d.vkCmdPushDescriptorSetKHR = &PushDescriptorSet;
        d.vkCmdPushDescriptorSetWithTemplateKHR = nullptr;
        d.vkCreateDescriptorSetLayout = &CreateDescriptorSetLayout;
        d.vkCreatePipelineLayout = &CreatePipelineLayout;
        d.vkDestroyPipelineLayout = &DestroyPipelineLayout;
        d.vkAllocateCommandBuffers = &AllocateCommandBuffers;
        d.vkFreeCommandBuffers = &FreeCommandBuffers;
        d.vkDestroyCommandPool = &DestroyCommandPool;
        d.vkBeginCommandBuffer = &BeginCommandBuffer;
    }

    if (decision.api_version < Api12) {
        const bool khr_indirect_count = decision.indirect_count == IndirectCountPath::Khr;
        d.vkCmdDrawIndirectCount = khr_indirect_count ? d.vkCmdDrawIndirectCountKHR : nullptr;
        d.vkCmdDrawIndexedIndirectCount = khr_indirect_count ? d.vkCmdDrawIndexedIndirectCountKHR : nullptr;
        d.vkCreateRenderPass2 = d.vkCreateRenderPass2KHR;
        d.vkCmdBeginRenderPass2 = d.vkCmdBeginRenderPass2KHR;
        d.vkCmdNextSubpass2 = d.vkCmdNextSubpass2KHR;
        d.vkCmdEndRenderPass2 = d.vkCmdEndRenderPass2KHR;
        d.vkResetQueryPool = decision.UsesExtension(Ext::HostQueryReset) ? d.vkResetQueryPoolEXT : nullptr;
        d.vkGetSemaphoreCounterValue = d.vkGetSemaphoreCounterValueKHR;
        d.vkWaitSemaphores = d.vkWaitSemaphoresKHR;
        d.vkSignalSemaphore = d.vkSignalSemaphoreKHR;
        d.vkGetBufferDeviceAddress = d.vkGetBufferDeviceAddressKHR;
        d.vkGetBufferOpaqueCaptureAddress = d.vkGetBufferOpaqueCaptureAddressKHR;
        d.vkGetDeviceMemoryOpaqueCaptureAddress = d.vkGetDeviceMemoryOpaqueCaptureAddressKHR;
    }
    return true;
}

} // namespace Vulkan::Compat
