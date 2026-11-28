// Focused tests of the Vulkan compatibility profiles on synthetic devices: API negotiation, extension equivalents,
// fallback selection, synchronization2 conversion, render pass emulation, the launcher probe's profile checks and the
// renderer's use of them. No Vulkan device is used.
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <filesystem>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "dcp_gpu_probe.h"
#include "dcp_vulkan_compat.h"
#include "dcp_vulkan_probe.h"
#include "graphics_cards.h"
#include "video_core/renderer_vulkan/vk_compat_render_pass.h"
#include "video_core/renderer_vulkan/vk_compat_sync.h"

namespace {

int g_checks = 0;
int g_failures = 0;
int g_group_failures = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        ++g_checks;                                                      \
        if (!(cond)) {                                                   \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);          \
            ++g_failures;                                                \
            ++g_group_failures;                                          \
        }                                                                \
    } while (0)

void Group(const char* name, const std::function<void()>& body) {
    g_group_failures = 0;
    body();
    std::printf("GROUP|vulkan-compat-%s|%s\n", name, g_group_failures ? "FAIL" : "PASS");
}

using namespace VulkanCompat;
namespace Sync = VulkanCompat::Sync;
namespace RP = VulkanCompat::RenderPass;

bool Contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

bool Has(const std::vector<std::string>& list, std::string_view item) {
    for (const std::string& entry : list) {
        if (entry == item) {
            return true;
        }
    }
    return false;
}

std::string ReadSource(const char* path) {
    std::ifstream in(std::string(DCP_SOURCE_DIR) + "/" + path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

Features AllFeatures() {
    Features f;
    f.sparse_binding = f.sparse_residency_buffer = true;
    f.shader_int16 = f.shader_int64 = f.shader_storage_image_read_without_format = true;
    f.storage_buffer_16bit_access = f.shader_draw_parameters = true;
    f.timeline_semaphore = f.buffer_device_address = f.separate_depth_stencil_layouts = true;
    f.shader_int8 = f.storage_buffer_8bit_access = f.sampler_mirror_clamp_to_edge = f.draw_indirect_count = true;
    f.shader_output_layer = f.uniform_buffer_standard_layout = f.scalar_block_layout = true;
    f.dynamic_rendering = f.synchronization2 = f.maintenance4 = true;
    f.extended_dynamic_state = f.extended_dynamic_state2 = true;
    f.shader_demote_to_helper_invocation = f.subgroup_size_control = true;
    f.robust_buffer_access2 = f.robust_image_access2 = f.null_descriptor = true;
    f.vertex_attribute_instance_rate_divisor = true;
    return f;
}

const std::vector<std::string> kBaseExtensions = {
    std::string(Ext::Swapchain), std::string(Ext::PushDescriptor), std::string(Ext::VertexAttributeDivisor),
    std::string(Ext::Robustness2)};

DeviceInfo Device(uint32_t device_version, std::vector<std::string> extra = {}, uint32_t loader = Api13) {
    DeviceInfo info;
    info.name = "Synthetic GPU";
    info.loader_version = loader;
    info.instance_version = loader;
    info.device_version = device_version | 204; // a patch level never matters
    info.extensions = kBaseExtensions;
    info.extensions.insert(info.extensions.end(), extra.begin(), extra.end());
    info.features = AllFeatures();
    return info;
}

DeviceInfo Modern13() {
    return Device(Api13, {std::string(Ext::DynamicRendering), std::string(Ext::Synchronization2),
                          std::string(Ext::ExtendedDynamicState), std::string(Ext::ExtendedDynamicState2),
                          std::string(Ext::DemoteToHelperInvocation), std::string(Ext::Maintenance4)});
}

std::vector<std::string> Compat12Extensions() {
    return {std::string(Ext::DynamicRendering), std::string(Ext::Synchronization2), std::string(Ext::Maintenance4),
            std::string(Ext::ExtendedDynamicState), std::string(Ext::ExtendedDynamicState2),
            std::string(Ext::DemoteToHelperInvocation), std::string(Ext::SubgroupSizeControl),
            std::string(Ext::FormatFeatureFlags2)};
}

DeviceInfo Compat12() {
    return Device(Api12, Compat12Extensions());
}

std::vector<std::string> Legacy11Extensions() {
    return {std::string(Ext::TimelineSemaphore), std::string(Ext::BufferDeviceAddress),
            std::string(Ext::CreateRenderPass2), std::string(Ext::SeparateDepthStencilLayouts),
            std::string(Ext::SamplerMirrorClampToEdge), std::string(Ext::DrawIndirectCount),
            std::string(Ext::ShaderFloatControls), std::string(Ext::Spirv14),
            std::string(Ext::UniformBufferStandardLayout), std::string(Ext::ExtendedDynamicState),
            std::string(Ext::ExtendedDynamicState2), std::string(Ext::DemoteToHelperInvocation)};
}

DeviceInfo Legacy11() {
    return Device(Api11, Legacy11Extensions());
}

void Remove(DeviceInfo& info, std::string_view extension) {
    std::erase(info.extensions, std::string(extension));
}

void TestProfileKeys() {
    Profile profile{};
    for (size_t i = 0; i < ProfileKeys.size(); ++i) {
        CHECK(ParseProfile(ProfileKeys[i], profile) && profile == Profile(i));
        CHECK(ProfileKey(Profile(i)) == ProfileKeys[i]);
    }
    CHECK(ProfileName(Profile::Auto) == "Auto" && ProfileName(Profile::Vulkan12) == "Vulkan 1.2");
    for (const char* invalid : {"", "Auto", "vulkan14", "vulkan1.2", "12", "vulkan10", " auto"}) {
        CHECK(!ParseProfile(invalid, profile));
        CHECK(ParseProfileOrAuto(invalid) == Profile::Auto);
    }
    CHECK(ParseProfileOrAuto("vulkan11") == Profile::Vulkan11);
    CHECK(ProfileApi(Profile::Auto) == Api13 && ProfileApi(Profile::Vulkan11) == Api11);

    std::vector<std::string> unknown;
    const Overrides all = ParseOverrides(" render_pass, legacy_sync ,descriptor_sets,,bogus", &unknown);
    CHECK(all.render_pass && all.legacy_sync && all.descriptor_sets && all.Any());
    CHECK(unknown.size() == 1 && unknown[0] == "bogus");
    CHECK(ParseOverrides("all").render_pass && ParseOverrides("all").descriptor_sets);
    CHECK(!ParseOverrides("").Any());
}

void TestApiNegotiation() {
    // Loader and device version mismatches: the lower one decides.
    DeviceInfo info = Modern13();
    info.loader_version = info.instance_version = Api12;
    CHECK(info.EffectiveVersion() == Api12);
    CHECK(!Evaluate(info, Profile::Vulkan13).supported);
    CHECK(Contains(Join(Evaluate(info, Profile::Vulkan13).missing), "Vulkan 1.3 (the device offers 1.2)"));
    const Decision on_old_loader = Negotiate(info, Profile::Auto);
    CHECK(on_old_loader.supported && on_old_loader.profile == Profile::Vulkan12);

    // The instance version an explicit profile requests caps the device.
    CHECK(InstanceApiFor(Profile::Auto, MakeApi(1, 4)) == MakeApi(1, 4));
    CHECK(InstanceApiFor(Profile::Vulkan12, Api13) == Api12);
    CHECK(InstanceApiFor(Profile::Vulkan11, Api13) == Api11);
    CHECK(InstanceApiFor(Profile::Vulkan13, Api12) == Api12);
    info = Modern13();
    info.instance_version = InstanceApiFor(Profile::Vulkan12, info.loader_version);
    const Decision capped = Evaluate(info, Profile::Vulkan12);
    CHECK(capped.supported && capped.api_version == Api12 && capped.rendering == RenderingPath::Khr);

    // A 1.0 loader cannot run any profile.
    info = Legacy11();
    info.loader_version = info.instance_version = Api10;
    const Decision no_loader = Negotiate(info, Profile::Auto);
    CHECK(!no_loader.supported && Has(no_loader.missing, "Vulkan 1.1 loader"));
    CHECK(no_loader.requested == Profile::Auto);
}

void TestVulkan13() {
    const Decision d = Negotiate(Modern13(), Profile::Auto);
    CHECK(d.supported && d.profile == Profile::Vulkan13 && d.Modern() && d.api_version == Api13);
    CHECK(d.rendering == RenderingPath::Core && d.sync == SyncPath::Core && d.descriptors == DescriptorPath::Push);
    CHECK(d.dynamic_state == DynamicStatePath::Core && d.spirv_version == Spirv16);
    CHECK(d.extensions.empty());
    CHECK(CacheNamespace(d).empty());
    CHECK(Contains(Summary(d), "profile=vulkan13 requested=auto supported"));
    // Overrides never touch the 1.3 profile.
    const Decision forced = Evaluate(Modern13(), Profile::Vulkan13, ParseOverrides("all"));
    CHECK(forced.supported && forced.rendering == RenderingPath::Core && !forced.forced);
    CHECK(!forced.warnings.empty());
}

void TestVulkan12() {
    const Decision d = Negotiate(Compat12(), Profile::Auto);
    CHECK(d.supported && d.profile == Profile::Vulkan12 && d.api_version == Api12);
    CHECK(d.rendering == RenderingPath::Khr && d.sync == SyncPath::Khr && d.descriptors == DescriptorPath::Push);
    CHECK(d.dynamic_state == DynamicStatePath::Ext && d.spirv_version == Spirv15);
    for (const std::string_view extension :
         {Ext::DynamicRendering, Ext::Synchronization2, Ext::PushDescriptor, Ext::ExtendedDynamicState,
          Ext::ExtendedDynamicState2, Ext::DemoteToHelperInvocation, Ext::Maintenance4, Ext::SubgroupSizeControl,
          Ext::FormatFeatureFlags2}) {
        CHECK(d.UsesExtension(extension));
    }
    // Promoted to 1.2: never enabled as extensions on the 1.2 profile.
    for (const std::string_view extension :
         {Ext::TimelineSemaphore, Ext::BufferDeviceAddress, Ext::CreateRenderPass2, Ext::DepthStencilResolve,
          Ext::Spirv14, Ext::UniformBufferStandardLayout}) {
        CHECK(!d.UsesExtension(extension));
    }
    CHECK(CacheNamespace(d) == "-vk12");
    CHECK(Negotiate(Compat12(), Profile::Vulkan13).supported == false);

    // A 1.2 device without dynamic rendering renders through render passes.
    DeviceInfo info = Compat12();
    Remove(info, Ext::DynamicRendering);
    const Decision passes = Negotiate(info, Profile::Auto);
    CHECK(passes.supported && passes.rendering == RenderingPath::RenderPass);
    CHECK(!passes.UsesExtension(Ext::DynamicRendering));
    // ...and so does one that lists the extension without the feature bit.
    info = Compat12();
    info.features.dynamic_rendering = false;
    CHECK(Negotiate(info, Profile::Auto).rendering == RenderingPath::RenderPass);
    // Without synchronization2: legacy barriers. Without push descriptors: descriptor sets.
    info = Compat12();
    Remove(info, Ext::Synchronization2);
    Remove(info, Ext::PushDescriptor);
    const Decision legacy = Negotiate(info, Profile::Auto);
    CHECK(legacy.supported && legacy.sync == SyncPath::Legacy && legacy.descriptors == DescriptorPath::Sets);
    CHECK(!legacy.UsesExtension(Ext::PushDescriptor));
    // A 1.3 device without push descriptors runs as 1.2 with descriptor sets.
    info = Modern13();
    Remove(info, Ext::PushDescriptor);
    const Decision fallback = Negotiate(info, Profile::Auto);
    CHECK(fallback.supported && fallback.profile == Profile::Vulkan12 && fallback.descriptors == DescriptorPath::Sets);
    // Missing maintenance4 is optional.
    info = Compat12();
    Remove(info, Ext::Maintenance4);
    const Decision no_m4 = Negotiate(info, Profile::Vulkan12);
    CHECK(no_m4.supported && !no_m4.UsesExtension(Ext::Maintenance4));
}

void TestVulkan11() {
    const Decision d = Negotiate(Legacy11(), Profile::Auto);
    CHECK(d.supported && d.profile == Profile::Vulkan11 && d.api_version == Api11 && d.spirv_version == Spirv14);
    CHECK(d.rendering == RenderingPath::RenderPass && d.sync == SyncPath::Legacy);
    CHECK(d.descriptors == DescriptorPath::Push);
    for (const std::string_view extension :
         {Ext::TimelineSemaphore, Ext::BufferDeviceAddress, Ext::CreateRenderPass2, Ext::SeparateDepthStencilLayouts,
          Ext::SamplerMirrorClampToEdge, Ext::DrawIndirectCount, Ext::ShaderFloatControls, Ext::Spirv14,
          Ext::UniformBufferStandardLayout, Ext::ExtendedDynamicState}) {
        CHECK(d.UsesExtension(extension));
    }
    CHECK(CacheNamespace(d) == "-vk11");
    CHECK(!Negotiate(Legacy11(), Profile::Vulkan12).supported);

    // A Vulkan 1.1 device without timeline semaphores cannot run the renderer.
    DeviceInfo info = Legacy11();
    Remove(info, Ext::TimelineSemaphore);
    const Decision no_timeline = Negotiate(info, Profile::Auto);
    CHECK(!no_timeline.supported && Has(no_timeline.missing, Ext::TimelineSemaphore));
    // Extension listed, feature bit off: named with the feature.
    info = Legacy11();
    info.features.timeline_semaphore = false;
    CHECK(Has(Negotiate(info, Profile::Vulkan11).missing, "VK_KHR_timeline_semaphore (timelineSemaphore)"));
    // Missing dependencies: dynamic rendering needs depth_stencil_resolve below 1.2.
    info = Legacy11();
    info.extensions.emplace_back(Ext::DynamicRendering);
    CHECK(Negotiate(info, Profile::Vulkan11).rendering == RenderingPath::RenderPass);
    info.extensions.emplace_back(Ext::DepthStencilResolve);
    const Decision with_resolve = Negotiate(info, Profile::Vulkan11);
    CHECK(with_resolve.rendering == RenderingPath::Khr && with_resolve.UsesExtension(Ext::DepthStencilResolve));
    // SPIR-V 1.4 needs both its extension and float controls.
    info = Legacy11();
    Remove(info, Ext::ShaderFloatControls);
    CHECK(Has(Negotiate(info, Profile::Vulkan11).missing, Ext::ShaderFloatControls));
    info = Legacy11();
    Remove(info, Ext::Spirv14);
    CHECK(Has(Negotiate(info, Profile::Vulkan11).missing, Ext::Spirv14));
    info = Legacy11();
    Remove(info, Ext::CreateRenderPass2);
    CHECK(Has(Negotiate(info, Profile::Vulkan11).missing, Ext::CreateRenderPass2));
    info = Legacy11();
    Remove(info, Ext::UniformBufferStandardLayout);
    CHECK(Has(Negotiate(info, Profile::Vulkan11).missing, Ext::UniformBufferStandardLayout));
}

void TestUnsupported() {
    // A Vulkan 1.0 device.
    const Decision old = Negotiate(Device(Api10), Profile::Auto);
    CHECK(!old.supported && Contains(Join(old.missing), "Vulkan 1.1 (the device offers 1.0)"));
    // Requirements every profile keeps.
    for (const std::string_view extension : {Ext::Robustness2, Ext::VertexAttributeDivisor, Ext::Swapchain}) {
        DeviceInfo info = Compat12();
        Remove(info, extension);
        for (const Profile profile : {Profile::Vulkan13, Profile::Vulkan12, Profile::Vulkan11}) {
            CHECK(Has(Evaluate(info, profile).missing, extension));
        }
        CHECK(!Negotiate(info, Profile::Auto).supported);
    }
    DeviceInfo info = Compat12();
    info.features.null_descriptor = false;
    CHECK(Has(Negotiate(info, Profile::Auto).missing, "nullDescriptor"));
    info = Compat12();
    info.features.vertex_attribute_instance_rate_divisor = false;
    CHECK(Has(Negotiate(info, Profile::Auto).missing, "vertexAttributeInstanceRateDivisor"));
    info = Compat12();
    info.features.extended_dynamic_state = false;
    CHECK(Has(Negotiate(info, Profile::Vulkan12).missing, "VK_EXT_extended_dynamic_state (extendedDynamicState)"));
    info = Compat12();
    Remove(info, Ext::ExtendedDynamicState2);
    CHECK(Has(Negotiate(info, Profile::Vulkan12).missing, Ext::ExtendedDynamicState2));
    info = Compat12();
    Remove(info, Ext::DemoteToHelperInvocation);
    CHECK(Has(Negotiate(info, Profile::Vulkan12).missing, Ext::DemoteToHelperInvocation));
    info = Compat12();
    info.graphics_queue_sparse = false;
    CHECK(Has(Negotiate(info, Profile::Vulkan12).missing, "sparse binding on the graphics queue"));
    info = Compat12();
    info.features.uniform_buffer_standard_layout = false;
    CHECK(Has(Negotiate(info, Profile::Vulkan12).missing, "uniformBufferStandardLayout"));
    // The 1.3 profile keeps its acceptance; shared assumptions only warn.
    info = Modern13();
    info.features.sparse_residency_buffer = false;
    info.features.scalar_block_layout = false;
    const Decision warned = Negotiate(info, Profile::Vulkan13);
    CHECK(warned.supported && warned.warnings.size() >= 2);
    // Nothing fits: Auto reports what the least profile lacks.
    info = Compat12();
    Remove(info, Ext::Robustness2);
    const Decision none = Negotiate(info, Profile::Auto);
    CHECK(none.profile == Profile::Vulkan11 && none.requested == Profile::Auto && !none.supported);
    CHECK(Contains(Summary(none), "unsupported missing=["));
}

void TestForcedFallbacks() {
    for (const DeviceInfo& info : {Compat12(), Legacy11()}) {
        const Profile profile = info.device_version >= Api12 ? Profile::Vulkan12 : Profile::Vulkan11;
        const Decision d = Evaluate(info, profile, ParseOverrides("render_pass,legacy_sync,descriptor_sets"));
        CHECK(d.supported && d.forced);
        CHECK(d.rendering == RenderingPath::RenderPass && d.sync == SyncPath::Legacy &&
              d.descriptors == DescriptorPath::Sets);
        CHECK(!d.UsesExtension(Ext::DynamicRendering) && !d.UsesExtension(Ext::Synchronization2) &&
              !d.UsesExtension(Ext::PushDescriptor));
        CHECK(Contains(Summary(d), "forced_fallbacks"));
    }
    // A forced profile on modern hardware evaluates with the instance it would get.
    DeviceInfo info = Modern13();
    info.instance_version = InstanceApiFor(Profile::Vulkan11, info.loader_version);
    const Decision d = Evaluate(info, Profile::Vulkan11, ParseOverrides("render_pass"));
    CHECK(!d.supported); // the modern device lacks the 1.1 extension equivalents listed by Legacy11()
    const std::vector<std::string> legacy_extensions = Legacy11Extensions();
    info.extensions.insert(info.extensions.end(), legacy_extensions.begin(), legacy_extensions.end());
    const Decision legacy = Evaluate(info, Profile::Vulkan11, ParseOverrides("render_pass"));
    if (!legacy.supported) {
        std::printf("  %s\n", Summary(legacy).c_str());
    }
    CHECK(legacy.supported && legacy.api_version == Api11 && legacy.rendering == RenderingPath::RenderPass);
}

VkMemoryBarrier2 Memory(VkPipelineStageFlags2 src, VkPipelineStageFlags2 dst) {
    return {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = src, .dstStageMask = dst};
}

void TestSynchronization() {
    const Sync::StageSupport full{.geometry_shader = true, .tessellation_shader = true};
    const Sync::StageSupport none{};
    CHECK(Sync::ToLegacyStages(VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT, full, true).stages ==
          VK_PIPELINE_STAGE_TRANSFER_BIT);
    CHECK(Sync::ToLegacyStages(VK_PIPELINE_STAGE_2_CLEAR_BIT | VK_PIPELINE_STAGE_2_RESOLVE_BIT, full, true).stages ==
          VK_PIPELINE_STAGE_TRANSFER_BIT);
    CHECK(Sync::ToLegacyStages(VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT, full, false).stages ==
          VK_PIPELINE_STAGE_VERTEX_INPUT_BIT);
    CHECK(Sync::ToLegacyStages(VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT, full, false).stages ==
          (VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT |
           VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT | VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT));
    CHECK(Sync::ToLegacyStages(VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT, none, false).stages ==
          VK_PIPELINE_STAGE_VERTEX_SHADER_BIT);
    CHECK(Sync::ToLegacyStages(VK_PIPELINE_STAGE_2_NONE, full, true).stages == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
    CHECK(Sync::ToLegacyStages(VK_PIPELINE_STAGE_2_NONE, full, false).stages == VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    CHECK(Sync::ToLegacyStages(VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                               full, true).stages ==
          (VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT));
    constexpr VkFlags64 kUnassigned = VkFlags64(1) << 50;
    const Sync::Conversion unknown = Sync::ToLegacyStages(kUnassigned, full, true);
    CHECK(unknown.widened && unknown.stages == VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    CHECK(!Sync::ToLegacyStages(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, full, true).widened);

    CHECK(Sync::ToLegacyAccess(VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT).access ==
          VK_ACCESS_SHADER_READ_BIT);
    CHECK(Sync::ToLegacyAccess(VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT).access == VK_ACCESS_SHADER_WRITE_BIT);
    CHECK(Sync::ToLegacyAccess(VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT).access ==
          (VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT));
    const Sync::AccessConversion wide = Sync::ToLegacyAccess(kUnassigned);
    CHECK(wide.widened && wide.access == (VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT));

    const VkImageMemoryBarrier2 images[] = {
        {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
         .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
         .srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
         .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
         .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
         .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
         .srcQueueFamilyIndex = 1,
         .dstQueueFamilyIndex = 2,
         .image = reinterpret_cast<VkImage>(uintptr_t(0x10)),
         .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 2, 3, 4}},
        {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
         .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
         .image = reinterpret_cast<VkImage>(uintptr_t(0x20))},
        {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
         .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
         .image = reinterpret_cast<VkImage>(uintptr_t(0x30))},
    };
    const VkBufferMemoryBarrier2 buffer = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT,
        .dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT,
        .buffer = reinterpret_cast<VkBuffer>(uintptr_t(0x40)),
        .offset = 16,
        .size = 32,
    };
    const VkMemoryBarrier2 memory = Memory(VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
    const VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &memory,
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &buffer,
        .imageMemoryBarrierCount = 3,
        .pImageMemoryBarriers = images,
    };
    const Sync::LegacyDependency legacy = Sync::ToLegacy(dependency, full);
    CHECK(legacy.flags == VK_DEPENDENCY_BY_REGION_BIT && !legacy.widened && !legacy.unsupported_layout);
    // One call per stage pair: memory, buffer, the two attachment images, the copy image.
    CHECK(legacy.barriers.size() == 4);
    const Sync::LegacyBarrier& attachments = legacy.barriers[2];
    CHECK(attachments.src_stages == VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT &&
          attachments.dst_stages == VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT && attachments.images.size() == 2);
    const VkImageMemoryBarrier& first = attachments.images[0];
    CHECK(first.srcAccessMask == VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT && first.dstAccessMask == VK_ACCESS_SHADER_READ_BIT);
    CHECK(first.oldLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL &&
          first.newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    CHECK(first.srcQueueFamilyIndex == 1 && first.dstQueueFamilyIndex == 2 && first.subresourceRange.layerCount == 4);
    CHECK(legacy.barriers[0].src_stages == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT && legacy.barriers[0].memory.size() == 1);
    const Sync::LegacyBarrier& buffers = legacy.barriers[1];
    CHECK(buffers.src_stages == VK_PIPELINE_STAGE_TRANSFER_BIT && buffers.dst_stages == VK_PIPELINE_STAGE_VERTEX_INPUT_BIT);
    CHECK(buffers.buffers.size() == 1 && buffers.buffers[0].offset == 16 && buffers.buffers[0].size == 32 &&
          buffers.buffers[0].dstAccessMask == VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT);
    CHECK(legacy.barriers[3].src_stages == VK_PIPELINE_STAGE_TRANSFER_BIT &&
          legacy.barriers[3].dst_stages == VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

    VkImageMemoryBarrier2 generic = images[0];
    generic.newLayout = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
    const VkDependencyInfo generic_dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &generic};
    CHECK(Sync::ToLegacy(generic_dependency, full).unsupported_layout);

    CHECK(Sync::ToLegacyTimestampStage(VK_PIPELINE_STAGE_2_COPY_BIT, full) == VK_PIPELINE_STAGE_TRANSFER_BIT);
    CHECK(Sync::ToLegacyTimestampStage(VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT, full) ==
          VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    CHECK(Sync::ToLegacyTimestampStage(VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT, none) ==
          VK_PIPELINE_STAGE_VERTEX_SHADER_BIT);
}

VkImageView View(uintptr_t value) {
    return reinterpret_cast<VkImageView>(value);
}

RP::ViewInfo Lookup(VkImageView view) {
    switch (reinterpret_cast<uintptr_t>(view)) {
    case 1:
        return {VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT};
    case 2:
        return {VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_SAMPLE_COUNT_4_BIT};
    case 3:
        return {VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_1_BIT};
    case 4:
        return {VK_FORMAT_D32_SFLOAT_S8_UINT, VK_SAMPLE_COUNT_1_BIT};
    default:
        return {};
    }
}

void TestRenderPasses() {
    VkRenderingAttachmentInfo colors[3] = {
        {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
         .imageView = View(1),
         .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
         .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
         .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
         .clearValue = {.color = {.uint32 = {1, 2, 3, 4}}}},
        {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO},
        {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
         .imageView = View(1),
         .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
         .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
         .storeOp = VK_ATTACHMENT_STORE_OP_STORE},
    };
    VkRenderingAttachmentInfo depth = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = View(3),
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = {.depthStencil = {.depth = 0.25f}},
    };
    VkRenderingInfo info = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {{8, 4}, {100, 50}},
        .layerCount = 2,
        .colorAttachmentCount = 3,
        .pColorAttachments = colors,
        .pDepthAttachment = &depth,
    };
    const RP::BeginDesc begin = RP::DescribeBegin(info, Lookup);
    CHECK(begin.unsupported.empty());
    CHECK(begin.width == 108 && begin.height == 54 && begin.layers == 2);
    CHECK(begin.desc.color_count == 3 && begin.attachment_count == 3);
    CHECK(begin.desc.colors[0].format == VK_FORMAT_R8G8B8A8_UNORM && begin.desc.colors[0].load == VK_ATTACHMENT_LOAD_OP_CLEAR);
    CHECK(!begin.desc.colors[1].Used());
    CHECK(begin.desc.colors[2].layout == VK_IMAGE_LAYOUT_GENERAL && begin.desc.colors[2].load == VK_ATTACHMENT_LOAD_OP_LOAD);
    CHECK(begin.views[0] == View(1) && begin.views[1] == View(1) && begin.views[2] == View(3));
    CHECK(begin.clears[0].color.uint32[3] == 4 && begin.clears[2].depthStencil.depth == 0.25f);
    const RP::Attachment& ds = begin.desc.depth_stencil;
    CHECK(ds.format == VK_FORMAT_D32_SFLOAT && ds.layout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
    CHECK(ds.stencil_load == VK_ATTACHMENT_LOAD_OP_DONT_CARE && !begin.desc.SeparateStencilLayout());

    // A combined depth/stencil image with only depth attached keeps its stencil: loaded and stored back.
    depth.imageView = View(4);
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    info.colorAttachmentCount = 0;
    const RP::BeginDesc combined = RP::DescribeBegin(info, Lookup);
    CHECK(combined.unsupported.empty() && combined.attachment_count == 1);
    CHECK(combined.desc.depth_stencil.stencil_load == VK_ATTACHMENT_LOAD_OP_LOAD &&
          combined.desc.depth_stencil.stencil_store == VK_ATTACHMENT_STORE_OP_STORE);
    CHECK(combined.desc.depth_stencil.stencil_layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    // ...but not when the layout names only depth: the stencil layout is unknown.
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    CHECK(!RP::DescribeBegin(info, Lookup).unsupported.empty());
    // Separate depth and stencil layouts need the stencil layout structure.
    VkRenderingAttachmentInfo stencil = depth;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
    stencil.imageLayout = VK_IMAGE_LAYOUT_STENCIL_ATTACHMENT_OPTIMAL;
    stencil.clearValue = {.depthStencil = {.stencil = 7}};
    info.pStencilAttachment = &stencil;
    const RP::BeginDesc separate = RP::DescribeBegin(info, Lookup);
    CHECK(separate.unsupported.empty() && separate.desc.SeparateStencilLayout());
    CHECK(separate.clears[0].depthStencil.stencil == 7);

    // What render passes cannot express is refused, never skipped.
    stencil.imageView = View(3);
    CHECK(!RP::DescribeBegin(info, Lookup).unsupported.empty());
    info.pStencilAttachment = nullptr;
    depth.imageView = View(3);
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    CHECK(RP::DescribeBegin(info, Lookup).unsupported.empty());
    VkRenderingInfo bad = info;
    bad.flags = VK_RENDERING_SUSPENDING_BIT;
    CHECK(!RP::DescribeBegin(bad, Lookup).unsupported.empty());
    bad = info;
    bad.viewMask = 1;
    CHECK(!RP::DescribeBegin(bad, Lookup).unsupported.empty());
    bad = info;
    bad.pNext = &info;
    CHECK(!RP::DescribeBegin(bad, Lookup).unsupported.empty());
    colors[0].resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
    bad = info;
    bad.colorAttachmentCount = 1;
    CHECK(Contains(RP::DescribeBegin(bad, Lookup).unsupported, "resolve"));
    colors[0].resolveMode = VK_RESOLVE_MODE_NONE;

    // Pipelines get a pass compatible with the one their rendering begins.
    const VkFormat pipeline_colors[3] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_UNDEFINED, VK_FORMAT_R8G8B8A8_UNORM};
    const VkPipelineRenderingCreateInfo rendering = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 3,
        .pColorAttachmentFormats = pipeline_colors,
        .depthAttachmentFormat = VK_FORMAT_D32_SFLOAT,
    };
    const RP::Desc pipeline = RP::DescribePipeline(rendering, VK_SAMPLE_COUNT_1_BIT, nullptr);
    CHECK(pipeline.compatible_only && pipeline.color_count == 3 && !pipeline.colors[1].Used());
    CHECK(RP::Compatible(pipeline, begin.desc));
    const RP::Desc four = RP::DescribePipeline(rendering, VK_SAMPLE_COUNT_4_BIT, nullptr);
    CHECK(!RP::Compatible(four, begin.desc));
    const VkSampleCountFlagBits mixed_colors[3] = {VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_1_BIT};
    const VkAttachmentSampleCountInfoAMD mixed = {
        .sType = VK_STRUCTURE_TYPE_ATTACHMENT_SAMPLE_COUNT_INFO_AMD,
        .colorAttachmentCount = 3,
        .pColorAttachmentSamples = mixed_colors,
        .depthStencilAttachmentSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    CHECK(RP::Compatible(RP::DescribePipeline(rendering, VK_SAMPLE_COUNT_4_BIT, &mixed), begin.desc));
    VkPipelineRenderingCreateInfo stencil_only = rendering;
    stencil_only.depthAttachmentFormat = VK_FORMAT_UNDEFINED;
    stencil_only.stencilAttachmentFormat = VK_FORMAT_S8_UINT;
    CHECK(RP::DescribePipeline(stencil_only, VK_SAMPLE_COUNT_1_BIT, nullptr).depth_stencil.format == VK_FORMAT_S8_UINT);
    VkPipelineRenderingCreateInfo fewer = rendering;
    fewer.colorAttachmentCount = 1;
    CHECK(!RP::Compatible(RP::DescribePipeline(fewer, VK_SAMPLE_COUNT_1_BIT, nullptr), begin.desc));

    // Framebuffers are made for the formats-only pass, which every begin pass is compatible with.
    const RP::Desc formats_only = RP::CompatibleOnly(begin.desc);
    CHECK(formats_only.compatible_only && RP::Compatible(formats_only, begin.desc));
    CHECK(RP::CompatibleOnly(separate.desc) == RP::CompatibleOnly(combined.desc));
    CHECK(RP::CompatibleOnly(pipeline) == pipeline);

    // The pass cache keys on everything that makes passes differ.
    RP::Desc a = begin.desc;
    RP::Desc b = begin.desc;
    CHECK(a == b && RP::DescHash{}(a) == RP::DescHash{}(b));
    b.colors[0].load = VK_ATTACHMENT_LOAD_OP_LOAD;
    CHECK(!(a == b));
    CHECK(!(pipeline == begin.desc));
    CHECK(RP::HasDepth(VK_FORMAT_X8_D24_UNORM_PACK32) && !RP::HasStencil(VK_FORMAT_D16_UNORM));
    CHECK(RP::HasStencil(VK_FORMAT_D24_UNORM_S8_UINT) && !RP::HasDepth(VK_FORMAT_S8_UINT));
}

void TestProbe() {
    namespace probe = DcpVulkanProbe;
    probe::Report report;
    report.status = probe::Status::Available;
    probe::Device old;
    old.name = "Old GPU";
    old.usable = true;
    old.profiles = (1u << unsigned(Profile::Auto)) | (1u << unsigned(Profile::Vulkan11));
    old.auto_profile = int(Profile::Vulkan11);
    old.missing[size_t(Profile::Vulkan13)] = "Vulkan 1.3 (the device offers 1.1), VK_KHR_push_descriptor";
    report.devices.push_back(old);

    CHECK(probe::CheckProfile(report, Profile::Auto, "").ok);
    CHECK(probe::CheckProfile(report, Profile::Vulkan11, "Old GPU").ok);
    const probe::ProfileCheck refused = probe::CheckProfile(report, Profile::Vulkan13, "Old GPU");
    CHECK(!refused.ok && refused.device == "Old GPU" && Contains(refused.missing, "VK_KHR_push_descriptor"));
    const probe::Problem problem = probe::DescribeProfile(refused, Profile::Vulkan13);
    CHECK(Contains(problem.cause, "Old GPU cannot use Vulkan Compatibility Vulkan 1.3."));
    CHECK(Contains(problem.cause, "Missing: Vulkan 1.3 (the device offers 1.1)"));
    CHECK(Contains(problem.advice, "Auto"));
    CHECK(probe::DescribeProfile(probe::CheckProfile(report, Profile::Auto, ""), Profile::Auto).cause.empty());

    probe::Device modern;
    modern.name = "New GPU";
    modern.usable = true;
    modern.profiles = 0xf;
    report.devices.push_back(modern);
    CHECK(probe::CheckProfile(report, Profile::Vulkan13, "Old GPU").ok); // the game takes the card that can

    probe::Report none;
    none.status = probe::Status::NoUsableDevice;
    probe::Device lacking;
    lacking.name = "Tiny GPU";
    lacking.missing[0] = "VK_EXT_robustness2";
    none.devices.push_back(lacking);
    const std::string cause = probe::Describe(none, Api11).cause;
    CHECK(Contains(cause, "supports Vulkan 1.1") && Contains(cause, "Missing on Tiny GPU: VK_EXT_robustness2."));
}

void TestLauncherRow() {
    dcp::CardProfiles card;
    card.name = "GPU";
    card.profiles = (1u << unsigned(Profile::Auto)) | (1u << unsigned(Profile::Vulkan12));
    card.auto_profile = int(Profile::Vulkan12);
    card.device_version = Api12;
    card.missing[size_t(Profile::Vulkan13)] = "Vulkan 1.3 (the device offers 1.2)";
    CHECK(card.Supports(Profile::Vulkan12) && !card.Supports(Profile::Vulkan13));

    // The Renderer row: Auto names the Vulkan level it takes, a level the card cannot run is marked and explained,
    // OpenGL and Direct3D 11 have nothing to say.
    using Choice = DcpRenderer::Choice;
    dcp::GraphicsCards one;
    one.state = dcp::GraphicsCards::State::kProbed;
    one.cards.push_back(card);
    const dcp::RendererNote automatic = dcp::RendererRowNote(one, "GPU", DcpRenderer::Auto);
    CHECK(std::string(automatic.format) == "Auto uses %s on this graphics card." && automatic.profile == "Vulkan 1.2");
    CHECK(!*dcp::RendererRowNote(one, "GPU", DcpRenderer::Vulkan12).format);
    const dcp::RendererNote refused = dcp::RendererRowNote(one, "GPU", DcpRenderer::Vulkan13);
    CHECK(std::string(refused.format) == "This graphics card cannot use %s. Missing: %s.");
    CHECK(refused.profile == "Vulkan 1.3" && Contains(refused.missing, "offers 1.2"));
    for (const Choice other_renderer : {DcpRenderer::OpenGL, DcpRenderer::Direct3D11}) {
        CHECK(!*dcp::RendererRowNote(one, "GPU", other_renderer).format);
        CHECK(!dcp::RendererUnsupported(&card, other_renderer));
    }
    CHECK(dcp::RendererUnsupported(&card, DcpRenderer::Vulkan13) && !dcp::RendererUnsupported(&card, DcpRenderer::Vulkan12));
    CHECK(dcp::RendererUnsupported(&card, DcpRenderer::Vulkan11));
    CHECK(!dcp::RendererUnsupported(&card, DcpRenderer::Auto) && !dcp::RendererUnsupported(nullptr, DcpRenderer::Vulkan13));
    // No card can run Vulkan: Auto says it takes OpenGL; before the probe ran, it says nothing.
    dcp::GraphicsCards none;
    CHECK(!*dcp::RendererRowNote(none, "", DcpRenderer::Auto).format);
    none.state = dcp::GraphicsCards::State::kProbed;
    CHECK(Contains(dcp::RendererRowNote(none, "", DcpRenderer::Auto).format, "Auto uses OpenGL"));
    CHECK(!*dcp::RendererRowNote(none, "", DcpRenderer::Vulkan12).format);
    // The saved card decides, else the first.
    dcp::CardProfiles modern = card;
    modern.name = "Modern";
    modern.profiles = 0xf;
    modern.auto_profile = int(Profile::Vulkan13);
    one.cards.push_back(modern);
    CHECK(dcp::RendererRowNote(one, "Modern", DcpRenderer::Auto).profile == "Vulkan 1.3");
    CHECK(!*dcp::RendererRowNote(one, "Modern", DcpRenderer::Vulkan13).format);
    CHECK(dcp::RendererRowNote(one, "Gone", DcpRenderer::Auto).profile == "Vulkan 1.2");

    dcp::GraphicsCards cards;
    CHECK(cards.Selected("") == nullptr);
    cards.cards.push_back(card);
    dcp::CardProfiles other = card;
    other.name = "Other";
    cards.cards.push_back(other);
    CHECK(cards.Selected("Other") == &cards.cards[1] && cards.Selected("") == &cards.cards[0]);
    CHECK(cards.Selected("Gone") == &cards.cards[0]);

    // The probe's C structure carries every card's profiles to the launcher.
    DcpGpuProbe result{};
    result.status = int(DcpVulkanProbe::Status::Available);
    result.count = 1;
    std::snprintf(result.names[0], sizeof(result.names[0]), "%s", "GPU");
    result.profiles[0] = card.profiles;
    result.auto_profiles[0] = int(Profile::Vulkan12);
    std::snprintf(result.missing[0][1], sizeof(result.missing[0][1]), "%s", "VK_KHR_push_descriptor");
    // The marker lives in a folder of its own under the system temp folder, removed afterwards.
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path temp = fs::weakly_canonical(fs::temp_directory_path(ec));
    const fs::path folder = temp / ("dcp-vulkan-compat-tests-" + std::to_string(std::random_device{}()));
    CHECK(!temp.empty() && folder.parent_path() == temp && !fs::exists(folder));
    CHECK(fs::create_directory(folder, ec));
    const fs::path marker = folder / dcp::kGpuProbeMarker;
    const dcp::GraphicsCards probed = dcp::DetectGraphicsCards(false, marker, nullptr, [&] { return result; });
    CHECK(!fs::exists(marker));
    CHECK(probed.names.size() == 1 && probed.cards.size() == 1);
    CHECK(probed.cards[0].name == "GPU" && probed.cards[0].Supports(Profile::Vulkan12));
    CHECK(probed.cards[0].auto_profile == int(Profile::Vulkan12));
    CHECK(probed.cards[0].missing[1] == "VK_KHR_push_descriptor");
    if (fs::canonical(folder, ec).parent_path() == temp) {
        CHECK(fs::remove(folder, ec));
    }
}

void TestRendererUsesProfiles() {
    const std::string instance = ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_instance.cpp");
    CHECK(Contains(instance, "compat = VulkanCompat::Negotiate(device_info, request.profile, request.overrides);"));
    CHECK(Contains(instance, "ASSERT_MSG(compat.supported, \"Vulkan Compatibility {}: {} cannot run the renderer; missing: {}\""));
    CHECK(Contains(instance, "Storage::DataBase::SetNamespace(VulkanCompat::CacheNamespace(compat));"));
    CHECK(Contains(instance, "SetHostShaderTarget(!compat.Modern());"));
    CHECK(Contains(instance, ".vulkanApiVersion = compat.Modern() ? TargetVulkanApiVersion : compat.api_version,"));
    // The 1.3 profile keeps its aggregate feature chain and its required push descriptors.
    CHECK(Contains(instance, "if (modern) {\n        ASSERT_MSG(add_extension(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME),"));
    CHECK(Contains(instance, "vk::PhysicalDeviceVulkan13Features{\n            .robustImageAccess = vk13_features.robustImageAccess,"));
    // Render passes do without the extensions that need dynamic rendering.
    CHECK(Contains(instance, "maintenance_5 = !render_passes && add_extension(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);"));
    CHECK(Contains(instance, "!render_passes && add_extension(VK_EXT_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_EXTENSION_NAME);"));

    const std::string device = ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_compat_device.cpp");
    CHECK(Contains(device, "d.vkCmdBeginRendering = d.vkCmdBeginRenderingKHR;"));
    CHECK(Contains(device, "d.vkCmdPipelineBarrier2 = khr_sync ? d.vkCmdPipelineBarrier2KHR : &PipelineBarrier2;"));
    CHECK(Contains(device, "d.vkCmdPushDescriptorSetKHR = &PushDescriptorSet;"));
    CHECK(Contains(device, "d.vkWaitSemaphores = d.vkWaitSemaphoresKHR;"));
    CHECK(Contains(device, "d.vkCmdSetCullMode = d.vkCmdSetCullModeEXT;"));
    CHECK(!Contains(device, "vkDeviceWaitIdle") && !Contains(device, "vkQueueWaitIdle"));

    const std::string cache = ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_pipeline_cache.cpp");
    CHECK(Contains(cache, ".supported_spirv = instance.GetCompatDecision().Modern() ? SpirvVersion1_6"));
    const std::string emit = ReadSource("gpu/shadps4/shader_recompiler/backend/spirv/emit_spirv.cpp");
    CHECK(Contains(emit, "ctx.AddExtension(\"SPV_EXT_demote_to_helper_invocation\");"));
    CHECK(Contains(emit, "ctx.AddExtension(\"SPV_KHR_8bit_storage\");"));
    CHECK(Contains(emit, "ctx.AddCapability(spv::Capability::ShaderViewportIndexLayerEXT);"));
    const std::string cmake = ReadSource("gpu/CMakeLists.txt");
    CHECK(Contains(cmake, "--target-env vulkan1.1 -o ${OUT_COMPAT} --vn ${SYMBOL}_COMPAT"));
    CHECK(Contains(cmake, "--target-env vulkan1.3 -o ${OUT} --vn ${SYMBOL}"));
    for (const char* file : {"gpu/shadps4/video_core/texture_cache/tile_manager.cpp",
                             "gpu/shadps4/video_core/renderer_vulkan/host_passes/fsr_pass.cpp",
                             "gpu/shadps4/video_core/renderer_vulkan/vk_scene_resolution.cpp"}) {
        CHECK(Contains(ReadSource(file), "HOST_SHADER("));
    }
    const std::string list = ReadSource("gpu/shim/dcp_gpu_list.cpp");
    CHECK(Contains(list, "DcpVulkanProbe::Run(source, Vulkan::MinimumVulkanApiVersion)"));
    CHECK(Contains(list, "return check.profile_problem ? Report(check, cause, cause_size, advice, advice_size) : 1;"));
    CHECK(Contains(list, "return DcpRenderer::VulkanProfile(DcpRenderer::Choice(values.renderer.load()));"));
    const std::string settings = ReadSource("gpu/shim/dcp_settings.cpp");
    CHECK(Contains(settings, "values.renderer = DcpRenderer::Migrate(renderer, legacy);"));
    CHECK(!Contains(settings, "v.vulkan_compatibility"));
    CHECK(Contains(instance, "return RequestFor(DcpRenderer::VulkanProfile(DcpRenderer::Choice(DcpSettings::Get().renderer.load())));"));
    const std::string compat_device = ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_compat_device.cpp");
    CHECK(Contains(compat_device, "std::getenv(\"DCP_VULKAN_PROFILE\")") && Contains(compat_device, "std::getenv(\"DCP_VULKAN_FALLBACKS\")"));
    // Development overrides are read from the environment only, never written to dcp.ini.
    for (const char* file : {"gpu/shim/dcp_settings.cpp", "launcher/settings.cpp", "launcher/launcher.cpp",
                             "gpu/shim/dcp_options_menu.h"}) {
        const std::string text = ReadSource(file);
        CHECK(!Contains(text, "DCP_VULKAN_PROFILE") && !Contains(text, "DCP_VULKAN_FALLBACKS"));
    }
}

} // namespace

int main() {
    Group("profiles", TestProfileKeys);
    Group("negotiation", TestApiNegotiation);
    Group("vulkan13", TestVulkan13);
    Group("vulkan12", TestVulkan12);
    Group("vulkan11", TestVulkan11);
    Group("unsupported", TestUnsupported);
    Group("forced", TestForcedFallbacks);
    Group("sync", TestSynchronization);
    Group("render-pass", TestRenderPasses);
    Group("probe", TestProbe);
    Group("launcher-row", TestLauncherRow);
    Group("renderer", TestRendererUsesProfiles);
    std::printf("vulkan compat tests: %d checks, %d passed, %d failed\n", g_checks, g_checks - g_failures, g_failures);
    return g_failures ? 1 : 0;
}
