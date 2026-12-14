// Focused tests of the Vulkan compatibility profiles on synthetic devices: API negotiation, extension equivalents,
// fallback selection, synchronization2 conversion, render pass emulation, the launcher probe's profile checks and the
// renderer's use of them. No Vulkan device is used.
#include <cstdint>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "shader_recompiler/profile.h"
#include "video_core/buffer_cache/fault_report.h"
#include "video_core/texture_cache/bc_decoder.h"
#include <fstream>
#include <functional>
#include <filesystem>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "dcp_gpu_probe.h"
#include "dcp_present.h"
#include "dcp_vulkan_compat.h"
#include "dcp_vulkan_probe.h"
#include "graphics_cards.h"
#include "video_core/renderer_vulkan/vk_compat_render_pass.h"
#include "video_core/renderer_vulkan/vk_compat_sync.h"
#include "video_core/renderer_vulkan/vk_gpu_compat.h"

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

size_t Occurrences(const std::string& text, const std::string& part) {
    size_t count = 0;
    for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) ++count;
    return count;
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
    // Swapchain is mandatory on every profile.
    {
        DeviceInfo info = Compat12();
        Remove(info, Ext::Swapchain);
        for (const Profile profile : {Profile::Vulkan13, Profile::Vulkan12, Profile::Vulkan11}) {
            CHECK(Has(Evaluate(info, profile).missing, Ext::Swapchain));
        }
        CHECK(!Negotiate(info, Profile::Auto).supported);
    }
    // Vulkan 1.3 keeps strict requirements for Robustness2 and VertexAttributeDivisor.
    for (const std::string_view extension : {Ext::Robustness2, Ext::VertexAttributeDivisor}) {
        DeviceInfo info = Modern13();
        Remove(info, extension);
        CHECK(Has(Evaluate(info, Profile::Vulkan13).missing, extension));
        const Decision fallback = Negotiate(info, Profile::Auto);
        CHECK(fallback.supported && fallback.profile == Profile::Vulkan12);
        CHECK(!fallback.UsesExtension(extension));
    }
    // On Vulkan 1.2/1.1, missing robustness2, vertex divisor, EDS1/EDS2, demote, or indirect count
    // activate capability-driven fallbacks without requesting unsupported extensions.
    DeviceInfo info = Compat12();
    info.features.null_descriptor = false;
    {
        const Decision d = Evaluate(info, Profile::Vulkan12);
        CHECK(d.supported && d.robustness == RobustnessPath::Fallback);
        CHECK(!d.UsesExtension(Ext::Robustness2));
    }
    info = Compat12();
    info.features.vertex_attribute_instance_rate_divisor = false;
    {
        const Decision d = Evaluate(info, Profile::Vulkan12);
        CHECK(d.supported && d.vertex_divisor == VertexDivisorPath::Fallback);
        CHECK(!d.UsesExtension(Ext::VertexAttributeDivisor));
    }
    info = Compat12();
    info.features.extended_dynamic_state = false;
    {
        const Decision d = Evaluate(info, Profile::Vulkan12);
        CHECK(d.supported && !d.extended_dynamic_state && d.dynamic_state == DynamicStatePath::Static);
        CHECK(!d.UsesExtension(Ext::ExtendedDynamicState));
    }
    info = Compat12();
    Remove(info, Ext::ExtendedDynamicState2);
    {
        const Decision d = Evaluate(info, Profile::Vulkan12);
        CHECK(d.supported && !d.extended_dynamic_state2 && d.dynamic_state == DynamicStatePath::Static);
        CHECK(!d.UsesExtension(Ext::ExtendedDynamicState2));
    }
    info = Compat12();
    Remove(info, Ext::DemoteToHelperInvocation);
    {
        const Decision d = Evaluate(info, Profile::Vulkan12);
        CHECK(d.supported && d.demote == DemotePath::KillFallback);
        CHECK(!d.UsesExtension(Ext::DemoteToHelperInvocation));
    }
    info = Compat12();
    info.graphics_queue_sparse = false;
    CHECK(Has(Negotiate(info, Profile::Vulkan12).missing, "sparse binding on the graphics queue"));
    // A host with committed arenas accepts a device without sparse buffers and says so.
    info = Compat12();
    info.features.sparse_binding = info.features.sparse_residency_buffer = false;
    info.graphics_queue_sparse = false;
    CHECK(!Negotiate(info, Profile::Vulkan12).supported);
    CHECK(!Negotiate(info, Profile::Vulkan12).committed_arenas);
    info.allow_committed_arenas = true;
    const Decision committed = Negotiate(info, Profile::Vulkan12);
    CHECK(committed.supported && committed.committed_arenas && !committed.warnings.empty());
    CHECK(Contains(Summary(committed), "committed_arenas"));
    info = Compat12();
    info.allow_committed_arenas = true;
    CHECK(!Negotiate(info, Profile::Vulkan12).committed_arenas);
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
    Remove(info, Ext::Swapchain);
    const Decision none = Negotiate(info, Profile::Auto);
    CHECK(none.profile == Profile::Vulkan11 && none.requested == Profile::Auto && !none.supported);
    CHECK(Contains(Summary(none), "unsupported missing=["));
    const std::string failure = FormatInitFailure(info, none, "device unsupported");
    CHECK(Contains(failure, "physical device: Synthetic GPU") && Contains(failure, "remaining blockers:") &&
          Contains(failure, "VK_KHR_swapchain"));
}

DeviceInfo MaliG57RealmeFixture() {
    DeviceInfo info;
    info.name = "Mali-G57 MC2";
    info.loader_version = Api13;
    info.instance_version = Api13;
    info.device_version = Api11 | 177u;
    info.allow_committed_arenas = true;
    info.graphics_queue_sparse = false;
    info.extensions = {
        std::string(Ext::Swapchain),
        std::string(Ext::TimelineSemaphore),
        std::string(Ext::BufferDeviceAddress),
        std::string(Ext::CreateRenderPass2),
        std::string(Ext::SeparateDepthStencilLayouts),
        std::string(Ext::SamplerMirrorClampToEdge),
        std::string(Ext::ShaderFloatControls),
        std::string(Ext::Spirv14),
        std::string(Ext::UniformBufferStandardLayout),
        std::string(Ext::ImageRobustness),
    };
    Features f{};
    f.robust_buffer_access = true;
    f.robust_image_access = true;
    f.shader_int16 = true;
    f.shader_int64 = false;
    f.shader_float64 = false;
    f.shader_clip_distance = false;
    f.geometry_shader = true;
    f.tessellation_shader = true;
    f.shader_storage_image_read_without_format = true;
    f.storage_buffer_16bit_access = true;
    f.shader_draw_parameters = true;
    f.timeline_semaphore = true;
    f.buffer_device_address = true;
    f.separate_depth_stencil_layouts = true;
    f.sampler_mirror_clamp_to_edge = true;
    f.uniform_buffer_standard_layout = true;
    f.scalar_block_layout = true;
    info.features = f;
    return info;
}

// Turnip exposes the 1.3 feature set on Adreno 6xx and newer: Android must pick the modern path, with committed arenas only
// when the driver lacks sparse buffers, and none of the Mali fallbacks.
void TestTurnipAndroidProfile() {
    DeviceInfo turnip = Modern13();
    turnip.name = "Turnip Adreno (TM) 740";
    turnip.allow_committed_arenas = true;
    const Decision sparse = Negotiate(turnip, Profile::Auto);
    CHECK(sparse.supported && sparse.Modern() && sparse.api_version == Api13 && sparse.sync == SyncPath::Core);
    CHECK(!sparse.committed_arenas && EnabledFallbacks(sparse).empty());
    turnip.features.sparse_binding = turnip.features.sparse_residency_buffer = false;
    turnip.graphics_queue_sparse = false;
    const Decision committed = Negotiate(turnip, Profile::Auto);
    CHECK(committed.supported && committed.Modern() && committed.committed_arenas);
    const std::vector<std::string> fb = EnabledFallbacks(committed);
    CHECK(fb.size() == 1 && Has(fb, "committed_arenas"));
    CHECK(committed.rendering != RenderingPath::RenderPass && committed.dynamic_state != DynamicStatePath::Static);
    CHECK(committed.int64 != Int64Path::Lowered32 && committed.demote == DemotePath::Core);

    // Mesa 26.3.1 on the A635 family (Adreno 642L): Vulkan 1.3, no 8-bit storage.
    DeviceInfo a635 = turnip;
    a635.name = "Turnip Adreno (TM) 642L";
    a635.features.storage_buffer_8bit_access = false;
    const Decision six = Negotiate(a635, Profile::Auto);
    CHECK(six.supported && six.Modern() && six.missing.empty() && six.descriptors == DescriptorPath::Push);

    // One driver per process: the renderer and the probe take vkGetInstanceProcAddr from the driver selection.
    const std::string platform = ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_platform.cpp");
    CHECK(Contains(platform, "#ifdef __ANDROID__") && Contains(platform, "dcp_vulkan_driver_gipa(driver_error"));
    const std::string loader = ReadSource("android/native/vulkan_loader.cpp");
    CHECK(Contains(loader, "dcp_vulkan_driver_gipa(") && !Contains(loader, "dlopen("));
    CHECK(Contains(ReadSource("android/native/game_boot.c"), "STOP: Vulkan driver: %s"));
    CHECK(Contains(ReadSource("android/native/runtime_pad_android.c"), "dcpgpu_choice_set_input(list_buttons);"));
}

// DCP-CGJH5E: Qualcomm's Adreno 740 driver 512.676.53 (Retroid Pocket 6, API 33) keeps sparse arenas and the 1.3 path
// but has no shaderInt64, so no host shader built at renderer start may declare the Int64 capability.
void TestAdrenoProprietaryProfile() {
    DeviceInfo adreno = Modern13();
    adreno.name = "Adreno (TM) 740";
    adreno.allow_committed_arenas = true;
    adreno.features.shader_int64 = false;
    const Decision d = Negotiate(adreno, Profile::Auto);
    CHECK(d.supported && d.Modern() && d.api_version == Api13 && d.missing.empty());
    CHECK(!d.committed_arenas && d.int64 == Int64Path::Lowered32);
    const std::vector<std::string> fb = EnabledFallbacks(d);
    CHECK(fb.size() == 1 && Has(fb, "shader_int64_lowered32"));

    const std::string fault = ReadSource("gpu/shadps4/video_core/host_shaders/fault_buffer_process.comp");
    CHECK(!fault.empty() && !Contains(fault, "int64") && !Contains(fault, "uint64_t"));
    CHECK(Contains(fault, "download_buffer32[store_index * 2u] = address.x;") &&
          Contains(fault, "download_buffer32[store_index * 2u + 1u] = address.y;"));
    CHECK(Contains(fault, "return uvec2(page << CACHING_PAGEBITS, page >> (32u - CACHING_PAGEBITS));"));
    for (const char* shader : {"buffer_multi_copy.comp", "character_highlight_outline.frag", "color_to_ms_depth.frag",
                               "fs_tri.vert", "ms_image_blit.frag", "post_process.frag", "tiling.comp"}) {
        const std::string text = ReadSource((std::string("gpu/shadps4/video_core/host_shaders/") + shader).c_str());
        CHECK(!text.empty() && !Contains(text, "int64") && !Contains(text, "uint64_t"));
    }
    // The host reads each fault as a u64 whose count sits in entry 0.
    const std::string manager = ReadSource("gpu/shadps4/video_core/buffer_cache/fault_manager.cpp");
    CHECK(Contains(manager, "ReadFaultReport(std::bit_cast<const u64*>(mapped),"));
    CHECK(Contains(manager, "Vulkan::Check<\"create fault buffer descriptor set layout\">(") &&
          Contains(manager, "Vulkan::Check<\"create fault buffer pipeline layout\">(") &&
          Contains(manager, "Vulkan::Check<\"create fault buffer compute pipeline\">("));
    CHECK(!Contains(manager, "Vulkan::Check("));
    const std::string buffer = ReadSource("gpu/shadps4/video_core/buffer_cache/buffer.cpp");
    CHECK(Contains(buffer, "\"Failed allocating {} buffer of {:#x} bytes: vk::Result={}\"") &&
          Contains(buffer, "\"Failed to create sparse buffer of {:#x} bytes: vk::Result={}\""));
    CHECK(Contains(ReadSource("gpu/shadps4/video_core/buffer_cache/buffer_cache.cpp"),
                   "\"Failed to allocate {:#x} bytes of sparse arena memory (type {}, heap {}): vk::Result={}\""));
}

void TestFaultReportBounds() {
    using VideoCore::MaxPageFaults;
    using VideoCore::MaxReportedFaults;
    std::vector<std::uint64_t> report(MaxPageFaults + 1);
    for (std::size_t i = 0; i < report.size(); ++i) report[i] = i;
    const auto read = [&](std::uint32_t counter) {
        report[0] = counter;
        std::vector<std::uint64_t> seen;
        CHECK(VideoCore::ReadFaultReport(report.data(), [&](std::uint64_t a) { seen.push_back(a); }) == counter);
        return seen;
    };
    CHECK(read(0).empty());
    CHECK(read(1) == std::vector<std::uint64_t>{1});
    for (const std::uint32_t counter : {MaxReportedFaults, MaxPageFaults, 5000u, 0xffffffffu}) {
        const auto seen = read(counter);
        CHECK(seen.size() == MaxReportedFaults && seen.front() == 1 && seen.back() == MaxReportedFaults);
    }
    CHECK(read(3).size() == 3);

    const std::string shader = ReadSource("gpu/shadps4/video_core/host_shaders/fault_buffer_process.comp");
    CHECK(Contains(shader, "fault_buffer[id] |= word;"));
    const std::string manager = ReadSource("gpu/shadps4/video_core/buffer_cache/fault_manager.cpp");
    CHECK(Contains(manager, "ReadFaultReport(") && !Contains(manager, "fault_count"));
    CHECK(Contains(manager, "download_buffer.Flush(offset, PageFaultAreaSize);") &&
          Contains(manager, "download_buffer.Invalidate(offset, PageFaultAreaSize);") &&
          Contains(manager, ".dstAccessMask = vk::AccessFlagBits2::eHostRead,"));
    CHECK(Contains(ReadSource("gpu/shadps4/video_core/buffer_cache/buffer_cache.cpp"),
                   "runtime.FillBuffer(fault_buffer, 0u, fault_buffer->SizeBytes(), 0u);"));
    CHECK(Contains(ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp"),
                   "if (fault_process_pending || buffer_cache.HasDeferredFaults()) {"));
    // Completion callbacks only record pages: ObtainBuffer can flush and re-enter them.
    const std::size_t callback = manager.find("scheduler.DeferOperation(");
    CHECK(callback != std::string::npos && manager.find("ObtainBuffer", callback) == std::string::npos);
    CHECK(Contains(manager, "ready.Swap(fault_ranges);"));
    CHECK(Contains(ReadSource("gpu/shadps4/shader_recompiler/backend/spirv/spirv_emit_context.cpp"),
                   "return DefineBdaPointerFunction(*this, {"));
    CHECK(Contains(ReadSource("gpu/shadps4/shader_recompiler/ir/passes/shader_info_collection_pass.cpp"),
                   "disabling DMA fallback to avoid invalid Int64 SPIR-V"));
    static_assert(Shader::GuestAddressBits == 40 && Shader::GuestPointerBits == 48);
}

void TestMaliG57Profile() {
    const DeviceInfo mali = MaliG57RealmeFixture();
    const Decision d = Negotiate(mali, Profile::Auto);
    CHECK(d.supported && d.profile == Profile::Vulkan11 && d.api_version == Api11 && d.spirv_version == Spirv14);
    CHECK(d.missing.empty());
    CHECK(d.rendering == RenderingPath::RenderPass);
    CHECK(d.sync == SyncPath::Legacy);
    CHECK(d.descriptors == DescriptorPath::Sets);
    CHECK(d.dynamic_state == DynamicStatePath::Static && !d.extended_dynamic_state && !d.extended_dynamic_state2);
    CHECK(d.vertex_divisor == VertexDivisorPath::Fallback);
    CHECK(d.indirect_count == IndirectCountPath::CpuFallback);
    CHECK(d.robustness == RobustnessPath::Fallback);
    CHECK(d.demote == DemotePath::KillFallback);
    CHECK(d.int64 == Int64Path::Lowered32);
    CHECK(d.committed_arenas);
    CHECK(d.UsesExtension(Ext::ImageRobustness));
    // None of the six missing extensions may ever be requested on the Mali-G57 feature chain.
    for (const std::string_view absent :
         {Ext::VertexAttributeDivisor, Ext::Robustness2, Ext::DrawIndirectCount, Ext::ExtendedDynamicState,
          Ext::ExtendedDynamicState2, Ext::DemoteToHelperInvocation, Ext::PushDescriptor}) {
        CHECK(!d.UsesExtension(absent));
    }
    const std::vector<std::string> fb = EnabledFallbacks(d);
    CHECK(Has(fb, "static_extended_dynamic_state") && Has(fb, "static_extended_dynamic_state2") &&
          Has(fb, "vertex_divisor_fallback") && Has(fb, "indirect_draw_count_cpu") &&
          Has(fb, "robustness_dummy_descriptors") && Has(fb, "shader_demote_deferred_kill") &&
          Has(fb, "shader_int64_lowered32") && Has(fb, "committed_arenas"));

    // Without allow_committed_arenas (desktop without sparse), Mali is still rejected for missing sparse.
    DeviceInfo desktop_like = mali;
    desktop_like.allow_committed_arenas = false;
    const Decision no_sparse = Negotiate(desktop_like, Profile::Auto);
    CHECK(!no_sparse.supported && Has(no_sparse.missing, "sparseBinding"));

    // Storage buffer range clamping respects Mali-G57's 256 MiB maxStorageBufferRange and buffer bounds.
    constexpr uint64_t MaliMaxSsbo = 268435456ull;
    CHECK(Vulkan::GpuCompat::ClampStorageBufferRange(512ull << 20, 512ull << 20, 0, MaliMaxSsbo) == MaliMaxSsbo);
    CHECK(Vulkan::GpuCompat::ClampStorageBufferRange(1024, 512, 256, MaliMaxSsbo) == 256);
    CHECK(Vulkan::GpuCompat::ClampStorageBufferRange(1024, 256, 256, MaliMaxSsbo) == 0);
    CHECK(Vulkan::GpuCompat::ClampStorageBufferRange(0, 4096, 0, MaliMaxSsbo) == 0);

    // Indirect draw count clamping.
    CHECK(Vulkan::GpuCompat::ResolveIndirectDrawCount(0, 16) == 0);
    CHECK(Vulkan::GpuCompat::ResolveIndirectDrawCount(5, 16) == 5);
    CHECK(Vulkan::GpuCompat::ResolveIndirectDrawCount(99, 16) == 16);

    // Android pre-rotation transform, image extent, region orientation, and suboptimal policy.
    using namespace DcpPresent;
    const uint32_t supported_rots =
        kTransformIdentity | kTransformRotate90 | kTransformRotate180 | kTransformRotate270;
    CHECK(ChoosePreTransform(kTransformRotate90, supported_rots, true) == kTransformRotate90);
    CHECK(ChoosePreTransform(kTransformRotate90, supported_rots, false) == kTransformIdentity);
    const Size realme_display{2161, 1080};
    const Size rot90_extent = SwapchainImageSize(realme_display, kTransformRotate90);
    CHECK(rot90_extent.width == 1080 && rot90_extent.height == 2161);
    const Size id_extent = SwapchainImageSize(realme_display, kTransformIdentity);
    CHECK(id_extent.width == 2161 && id_extent.height == 1080);
    const Region letterbox{120, 0, 1920, 1080};
    const Region r90 = OrientRegion(letterbox, realme_display, kTransformRotate90);
    CHECK(r90.x == 0 && r90.y == 120 && r90.width == 1080 && r90.height == 1920);
    const Region r270 = OrientRegion(letterbox, realme_display, kTransformRotate270);
    CHECK(r270.x == 0 && r270.y == 121 && r270.width == 1080 && r270.height == 1920);
    // A point maps as a zero-size region: the overlay's vertices follow the game picture.
    for (const std::uint32_t t : {kTransformIdentity, kTransformRotate90, kTransformRotate180, kTransformRotate270}) {
        const Region corner = OrientRegion(Region{100, 40, 0, 0}, realme_display, t);
        const PointF p = OrientPoint(PointF{100.0f, 40.0f}, realme_display, t);
        CHECK(p.x == float(corner.x) && p.y == float(corner.y));
    }
    const PointF top_left = OrientPoint(PointF{0.0f, 0.0f}, realme_display, kTransformRotate90);
    CHECK(top_left.x == 1080.0f && top_left.y == 0.0f);
    CHECK(PreRotateMode(kTransformIdentity) == 0u && PreRotateMode(kTransformRotate90) == 1u &&
          PreRotateMode(kTransformRotate180) == 2u && PreRotateMode(kTransformRotate270) == 3u);
    CHECK(!SuboptimalNeedsRecreate(2161, 1080, kTransformRotate90, realme_display, kTransformRotate90));
    CHECK(SuboptimalNeedsRecreate(1080, 2161, kTransformRotate90, realme_display, kTransformRotate90));
    CHECK(SuboptimalNeedsRecreate(2161, 1080, kTransformRotate270, realme_display, kTransformRotate90));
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
    CHECK(Contains(instance, "throw DeviceInitializationError(\n            VulkanCompat::FormatInitFailure(empty_info, empty_decision, \"No physical devices found\"));"));
    CHECK(Occurrences(instance, "const std::string failure = VulkanCompat::FormatInitFailure(") == 2 &&
          Occurrences(instance, "throw DeviceInitializationError(failure);") == 2);
    CHECK(Contains(instance, "Storage::DataBase::SetNamespace(VulkanCompat::CacheNamespace(compat) + DriverCacheSuffix());"));
    // Android: the renderer keys its caches, its runtime record and the probe its report on the driver vulkan_driver.cpp
    // really loaded, so the three always name the same driver.
    const std::string probe = ReadSource("android/native/vulkan_probe.cpp");
    CHECK(Contains(instance, "dcp_vulkan_driver_cache_identity(&loaded);") &&
          Contains(instance, "return PipelineCachePolicy::DriverCacheNamespace(identity);"));
    CHECK(Contains(instance, "dcp_vulkan_driver_identity(identity, sizeof(identity));") &&
          Contains(probe, "dcp_vulkan_driver_identity(identity, sizeof(identity));") &&
          Contains(probe, "const std::string driver_label = LoadedDriverLabel();"));
    CHECK(Contains(instance, "dcp_vulkan_driver_device_ready(properties.vendorID, properties.deviceID, properties.deviceName.data());"));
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
    CHECK(Contains(device, "d.vkCmdSetCullMode = eds1 ? d.vkCmdSetCullModeEXT : nullptr;"));
    CHECK(Contains(device, "const bool khr_indirect_count = decision.indirect_count == IndirectCountPath::Khr;"));
    CHECK(Contains(device, "d.vkCmdDrawIndirectCount = khr_indirect_count ? d.vkCmdDrawIndirectCountKHR : nullptr;"));
    CHECK(Contains(device, "d.vkCmdDrawIndexedIndirectCount = khr_indirect_count ? d.vkCmdDrawIndexedIndirectCountKHR : nullptr;"));
    CHECK(!Contains(device, "vkDeviceWaitIdle") && !Contains(device, "vkQueueWaitIdle"));

    const std::string cache = ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_pipeline_cache.cpp");
    CHECK(Contains(cache, ".supported_spirv = instance.GetCompatDecision().Modern() ? SpirvVersion1_6"));
    CHECK(Contains(cache, "!instance.IsShaderClipDistanceSupported()"));
    const std::string emit = ReadSource("gpu/shadps4/shader_recompiler/backend/spirv/emit_spirv.cpp");
    CHECK(Contains(emit, "ctx.AddExtension(\"SPV_EXT_demote_to_helper_invocation\");"));
    CHECK(Contains(emit, "ctx.AddExtension(\"SPV_KHR_8bit_storage\");"));
    CHECK(Contains(emit, "ctx.AddCapability(spv::Capability::ShaderViewportIndexLayerEXT);"));
    CHECK(Contains(emit, "if (info.uses_int64 || info.uses_dma || ctx.VertexMotion())"));
    CHECK(Contains(emit, "if (info.has_discard && ctx.profile.supports_demote_to_helper_invocation)"));
    CHECK(Contains(ReadSource("gpu/shadps4/shader_recompiler/recompiler.cpp"), "LowerInt64ToInt32"));
    CHECK(Contains(ReadSource("gpu/shadps4/shader_recompiler/frontend/translate/translate.cpp"),
                   "!profile.supports_vertex_attribute_divisor"));
    CHECK(Contains(ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp"),
                   "IsDrawIndirectCountSupported()"));
    CHECK(Contains(ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_runtime.cpp"),
                   "InitNullResources()"));
    CHECK(Contains(ReadSource("android/native/vulkan_probe.cpp"), "info.allow_committed_arenas = true;"));
    CHECK(Contains(ReadSource("android/native/game_boot.c"), "dcpgpu_last_error()"));
    CHECK(Contains(ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_presenter.cpp"),
                   "DcpPixelDiag::Stage::VideoOutSource,\n                                diag_slot, diag_elapsed, "
                   "image.GetImage(), view_info.format,"));
    CHECK(Contains(ReadSource("gpu/CMakeLists.txt"), "include(host_shaders.cmake)"));
    const std::string cmake = ReadSource("gpu/host_shaders.cmake");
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

    // Optional debug-utils dispatch must be gated on both extension enablement and non-null function pointers.
    const std::string platform_h = ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_platform.h");
    CHECK(Contains(platform_h, "!IsDebugUtilsEnabled() || !VULKAN_HPP_DEFAULT_DISPATCHER.vkSetDebugUtilsObjectNameEXT"));
    CHECK(Contains(platform_h, "!IsDebugUtilsEnabled() || !VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdBeginDebugUtilsLabelEXT"));
    CHECK(Contains(platform_h, "!IsDebugUtilsEnabled() || !VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdEndDebugUtilsLabelEXT"));
    CHECK(Contains(platform_h, "!IsDebugUtilsEnabled() || !VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdInsertDebugUtilsLabelEXT"));
    const std::string platform_cpp = ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_platform.cpp");
    CHECK(Contains(platform_cpp, "ClearDebugUtilsDispatch();"));
    CHECK(Contains(platform_cpp, "!IsDebugUtilsEnabled() || !VULKAN_HPP_DEFAULT_DISPATCHER.vkCreateDebugUtilsMessengerEXT"));
    CHECK(Contains(instance, "ClearDebugUtilsDispatch();"));
    CHECK(Contains(instance, "compat_runtime->Install(&dispatch_error)"));
    CHECK(Contains(instance, "Compat::ValidateDispatch(compat, VULKAN_HPP_DEFAULT_DISPATCHER)"));
    CHECK(Contains(instance, "VULKAN_HPP_DEFAULT_DISPATCHER.vkGetPhysicalDeviceCalibrateableTimeDomainsEXT"));
    CHECK(Contains(instance, "if (!VULKAN_HPP_DEFAULT_DISPATCHER.vkGetPhysicalDeviceToolProperties)"));
    CHECK(Contains(instance, "VideoCore::UncompressedFallbackFormat(format)"));
    CHECK(Contains(instance, "case vk::Format::eD16UnormS8Uint:"));
    CHECK(Contains(ReadSource("gpu/shadps4/video_core/texture_cache/blit_helper.cpp"),
                   "instance.IsExtendedDynamicStateSupported()"));
    CHECK(Contains(ReadSource("gpu/shadps4/video_core/texture_cache/texture_cache.cpp"),
                   "if (image.IsBcDecompressed())"));
    CHECK(Contains(ReadSource("android/native/game_boot.c"), "last GPU milestone: "));
}

void TestStorage8BitFallback() {
    const std::string patching =
        ReadSource("gpu/shadps4/shader_recompiler/ir/passes/resource_patching_pass.cpp");
    CHECK(Contains(patching,
                   "return profile.support_storage_buffer_8bit ? IR::Type::U8 : IR::Type::U32;"));
    CHECK(Contains(patching,
                   "(profile.support_storage_buffer_8bit ? IR::Type::U8 : IR::Type::Void)"));
    CHECK(Contains(ReadSource("gpu/shadps4/shader_recompiler/ir/passes/shader_info_collection_pass.cpp"),
                   "info.uses_storage_buffer_8bit |= profile.support_storage_buffer_8bit;"));

    const std::string get_set =
        ReadSource("gpu/shadps4/shader_recompiler/backend/spirv/emit_spirv_context_get_set.cpp");
    const size_t load = get_set.find("Id EmitLoadBufferU8(");
    const size_t store = get_set.find("void EmitStoreBufferU8(");
    CHECK(load != std::string::npos && store != std::string::npos);
    const std::string load_body = get_set.substr(load, get_set.find("\n}\n", load) - load);
    const std::string store_body = get_set.substr(store, get_set.find("\n}\n", store) - store);
    CHECK(Contains(load_body, "if (!ctx.profile.support_storage_buffer_8bit)"));
    CHECK(Contains(load_body, "spv_buffer.Alias(PointerType::U32)"));
    CHECK(Contains(load_body, "ctx.OpUConvert(ctx.U8, byte)"));
    CHECK(Contains(store_body, "if (!ctx.profile.support_storage_buffer_8bit)"));
    CHECK(Contains(store_body, "ctx.OpAtomicAnd(ctx.U32[1], ptr, scope, ctx.u32_zero_value, keep);"));
    CHECK(Contains(store_body, "ctx.OpAtomicOr(ctx.U32[1], ptr, scope, ctx.u32_zero_value, bits);"));
    CHECK(Contains(store_body, "ctx.GuardDemotedSideEffect("));
    CHECK(!Contains(store_body.substr(0, store_body.find("return;")), "OpStore("));
    CHECK(Contains(get_set, "ctx.OpBitwiseAnd(ctx.U32[1], byte_address, ctx.ConstU32(3U))"));

    CHECK(Contains(ReadSource("gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp"),
                   ": Common::AlignUp(size + adjust, 4);"));
}

void TestBcTextureFallback() {
    using VideoCore::BcBlockBytes;
    using VideoCore::DecompressBcImage2D;
    using VideoCore::IsBcFormat;
    using VideoCore::UncompressedBytesPerPixel;
    using VideoCore::UncompressedFallbackFormat;

    CHECK(IsBcFormat(vk::Format::eBc1RgbaUnormBlock));
    CHECK(IsBcFormat(vk::Format::eBc7SrgbBlock));
    CHECK(!IsBcFormat(vk::Format::eR8G8B8A8Unorm));
    CHECK(UncompressedFallbackFormat(vk::Format::eBc1RgbaUnormBlock) == vk::Format::eR8G8B8A8Unorm);
    CHECK(UncompressedFallbackFormat(vk::Format::eBc1RgbaSrgbBlock) == vk::Format::eR8G8B8A8Srgb);
    CHECK(UncompressedFallbackFormat(vk::Format::eBc2UnormBlock) == vk::Format::eR8G8B8A8Unorm);
    CHECK(UncompressedFallbackFormat(vk::Format::eBc2SrgbBlock) == vk::Format::eR8G8B8A8Srgb);
    CHECK(UncompressedFallbackFormat(vk::Format::eBc3UnormBlock) == vk::Format::eR8G8B8A8Unorm);
    CHECK(UncompressedFallbackFormat(vk::Format::eBc3SrgbBlock) == vk::Format::eR8G8B8A8Srgb);
    CHECK(UncompressedFallbackFormat(vk::Format::eBc4UnormBlock) == vk::Format::eR8Unorm);
    CHECK(UncompressedFallbackFormat(vk::Format::eBc4SnormBlock) == vk::Format::eR8Snorm);
    CHECK(UncompressedFallbackFormat(vk::Format::eBc5UnormBlock) == vk::Format::eR8G8Unorm);
    CHECK(UncompressedFallbackFormat(vk::Format::eBc5SnormBlock) == vk::Format::eR8G8Snorm);
    CHECK(UncompressedFallbackFormat(vk::Format::eBc6HUfloatBlock) == vk::Format::eR16G16B16A16Sfloat);
    CHECK(UncompressedFallbackFormat(vk::Format::eBc6HSfloatBlock) == vk::Format::eR16G16B16A16Sfloat);
    CHECK(UncompressedFallbackFormat(vk::Format::eBc7UnormBlock) == vk::Format::eR8G8B8A8Unorm);
    CHECK(UncompressedFallbackFormat(vk::Format::eBc7SrgbBlock) == vk::Format::eR8G8B8A8Srgb);
    CHECK(BcBlockBytes(vk::Format::eBc1RgbaUnormBlock) == 8u && BcBlockBytes(vk::Format::eBc7UnormBlock) == 16u);
    CHECK(UncompressedBytesPerPixel(vk::Format::eBc4UnormBlock) == 1u);
    CHECK(UncompressedBytesPerPixel(vk::Format::eBc5SnormBlock) == 2u);
    CHECK(UncompressedBytesPerPixel(vk::Format::eBc3SrgbBlock) == 4u);
    CHECK(UncompressedBytesPerPixel(vk::Format::eBc6HUfloatBlock) == 8u);

    // BC1 opaque (c0=0xF800 red > c1=0x001F blue), index 0 -> red, index 1 -> blue.
    const u8 bc1_opaque[8] = {0x00, 0xF8, 0x1F, 0x00, 0x04, 0x00, 0x00, 0x00};
    u8 rgba[64]{};
    CHECK(DecompressBcImage2D(vk::Format::eBc1RgbaUnormBlock, bc1_opaque, sizeof(bc1_opaque), 4, 4, 0,
                              rgba, sizeof(rgba)));
    CHECK(rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 0 && rgba[3] == 255);
    CHECK(rgba[4] == 0 && rgba[5] == 0 && rgba[6] == 255 && rgba[7] == 255);

    // BC1 transparent (c0=0x001F <= c1=0xF800), index 3 -> (0,0,0,0) on 1x1 mip tail.
    const u8 bc1_alpha[8] = {0x1F, 0x00, 0x00, 0xF8, 0x03, 0x00, 0x00, 0x00};
    u8 px1x1[4] = {99, 99, 99, 99};
    CHECK(DecompressBcImage2D(vk::Format::eBc1RgbaSrgbBlock, bc1_alpha, sizeof(bc1_alpha), 1, 1, 0,
                              px1x1, sizeof(px1x1)));
    CHECK(px1x1[0] == 0 && px1x1[1] == 0 && px1x1[2] == 0 && px1x1[3] == 0);

    // BC2 explicit 4-bit alpha (0x8 -> 0x88) + solid red color.
    const u8 bc2[16] = {0x08, 0, 0, 0, 0, 0, 0, 0, 0x00, 0xF8, 0x00, 0x00, 0, 0, 0, 0};
    CHECK(DecompressBcImage2D(vk::Format::eBc2UnormBlock, bc2, sizeof(bc2), 2, 2, 0, rgba, 16));
    CHECK(rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 0 && rgba[3] == 0x88);

    // BC3 interpolated alpha (a0=200, a1=100, index 0 -> 200, index 1 -> 100).
    const u8 bc3[16] = {200, 100, 0x08, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0x00, 0x00, 0, 0, 0, 0};
    CHECK(DecompressBcImage2D(vk::Format::eBc3SrgbBlock, bc3, sizeof(bc3), 4, 4, 0, rgba, sizeof(rgba)));
    CHECK(rgba[0] == 255 && rgba[3] == 200 && rgba[7] == 100);

    // BC4 UNORM & SNORM.
    const u8 bc4_u[8] = {240, 40, 0x08, 0, 0, 0, 0, 0};
    u8 r8[16]{};
    CHECK(DecompressBcImage2D(vk::Format::eBc4UnormBlock, bc4_u, sizeof(bc4_u), 4, 4, 0, r8, sizeof(r8)));
    CHECK(r8[0] == 240 && r8[1] == 40);
    const u8 bc4_s[8] = {static_cast<u8>(s8(-128)), static_cast<u8>(s8(120)), 0x08, 0, 0, 0, 0, 0};
    CHECK(DecompressBcImage2D(vk::Format::eBc4SnormBlock, bc4_s, sizeof(bc4_s), 4, 4, 0, r8, sizeof(r8)));
    CHECK(static_cast<s8>(r8[0]) == -127 && static_cast<s8>(r8[1]) == 120);

    // BC5 UNORM (R=200, G=50).
    const u8 bc5[16] = {200, 200, 0, 0, 0, 0, 0, 0, 50, 50, 0, 0, 0, 0, 0, 0};
    u8 rg8[32]{};
    CHECK(DecompressBcImage2D(vk::Format::eBc5UnormBlock, bc5, sizeof(bc5), 4, 4, 0, rg8, sizeof(rg8)));
    CHECK(rg8[0] == 200 && rg8[1] == 50);

    // BC6H UFLOAT mode 0x03 (1-subset 10-bit untransformed) -> A=1.0h (0x3C00).
    u8 bc6[16]{};
    bc6[0] = 0x03; // mode 0x03, all endpoints 0 -> (0,0,0,1.0h)
    u16 rgba16f[64]{};
    CHECK(DecompressBcImage2D(vk::Format::eBc6HUfloatBlock, bc6, sizeof(bc6), 4, 4, 0,
                              reinterpret_cast<u8*>(rgba16f), sizeof(rgba16f)));
    CHECK(rgba16f[0] == 0 && rgba16f[1] == 0 && rgba16f[2] == 0 && rgba16f[3] == 0x3C00);

    // BC7 mode 6 (bit 6 set: 0x40), all endpoints max -> white opaque (255,255,255,255).
    u8 bc7[16];
    std::memset(bc7, 0xFF, sizeof(bc7));
    bc7[0] = 0xC0; // 6 zero bits + 1 mode bit + MSB=1
    CHECK(DecompressBcImage2D(vk::Format::eBc7UnormBlock, bc7, sizeof(bc7), 3, 3, 0, rgba, 36));
    CHECK(rgba[0] == 255 && rgba[1] == 255 && rgba[2] == 255 && rgba[3] == 255);
}

// Field widths per two-subset BC6H mode (endpoint.red-delta.green-delta.blue-delta, from the mode names in the
// BC6H specification), checked against the decoder's bit layout: every endpoint bit is read exactly once.
void TestBc6hTwoSubsetLayouts() {
    struct ModeWidths {
        u32 mode, mode_bits, ep, d[3];
        bool transformed;
    };
    constexpr ModeWidths modes[] = {
        {0x00, 2, 10, {5, 5, 5}, true},  {0x01, 2, 7, {6, 6, 6}, true},  {0x02, 5, 11, {5, 4, 4}, true},
        {0x06, 5, 11, {4, 5, 4}, true},  {0x0A, 5, 11, {4, 4, 5}, true}, {0x0E, 5, 9, {5, 5, 5}, true},
        {0x12, 5, 8, {6, 5, 5}, true},   {0x16, 5, 8, {5, 6, 5}, true},  {0x1A, 5, 8, {5, 5, 6}, true},
        {0x1E, 5, 6, {6, 6, 6}, false},
    };
    constexpr u32 EndpointEnd = 77; // 128 - 46 index bits - 5 partition bits
    const auto set_bit = [](u8* block, u32 bit) { block[bit >> 3] |= u8(1u << (bit & 7u)); };
    const auto width_of = [](const ModeWidths& m, u32 endpoint) {
        const u32 channel = endpoint / 4, which = endpoint % 4;
        return which == 0 || !m.transformed ? m.ep : m.d[channel];
    };
    for (const ModeWidths& m : modes) {
        u8 block[16]{};
        for (u32 i = 0; i < m.mode_bits; ++i) {
            if ((m.mode >> i) & 1u) set_bit(block, i);
        }
        u8 full[16];
        std::memcpy(full, block, sizeof(full));
        for (u32 bit = m.mode_bits; bit < EndpointEnd; ++bit) set_bit(full, bit);
        set_bit(full, EndpointEnd + 1);
        set_bit(full, EndpointEnd + 2);
        set_bit(full, EndpointEnd + 4);
        s32 ep[12]{};
        u32 partition = 0;
        CHECK(VideoCore::UnpackBc6hTwoSubsetEndpoints(full, ep, &partition));
        CHECK(partition == 0x16u);
        for (u32 e = 0; e < 12; ++e) {
            CHECK(ep[e] == s32((1u << width_of(m, e)) - 1u));
        }
        for (u32 bit = m.mode_bits; bit < EndpointEnd; ++bit) {
            u8 single[16];
            std::memcpy(single, block, sizeof(single));
            set_bit(single, bit);
            CHECK(VideoCore::UnpackBc6hTwoSubsetEndpoints(single, ep, &partition));
            u32 set_fields = 0, set_bits = 0;
            for (u32 e = 0; e < 12; ++e) {
                set_fields += ep[e] != 0;
                set_bits += u32(std::popcount(u32(ep[e])));
            }
            CHECK(set_fields == 1 && set_bits == 1 && partition == 0);
        }
    }
    // Mode 0x00 bit 41 is gy[0]: the second subset's first green endpoint.
    u8 gy0[16]{};
    gy0[5] = 0x02;
    s32 ep[12]{};
    CHECK(VideoCore::UnpackBc6hTwoSubsetEndpoints(gy0, ep, nullptr));
    CHECK(ep[6] == 1 && ep[4] == 0 && ep[5] == 0 && ep[7] == 0);
    u8 one_subset[16]{};
    one_subset[0] = 0x03;
    CHECK(!VideoCore::UnpackBc6hTwoSubsetEndpoints(one_subset, ep, nullptr));
}

} // namespace

int main() {
    Group("profiles", TestProfileKeys);
    Group("negotiation", TestApiNegotiation);
    Group("vulkan13", TestVulkan13);
    Group("vulkan12", TestVulkan12);
    Group("vulkan11", TestVulkan11);
    Group("unsupported", TestUnsupported);
    Group("mali-g57", TestMaliG57Profile);
    Group("turnip-android", TestTurnipAndroidProfile);
    Group("adreno-proprietary", TestAdrenoProprietaryProfile);
    Group("fault-report", TestFaultReportBounds);
    Group("forced", TestForcedFallbacks);
    Group("sync", TestSynchronization);
    Group("render-pass", TestRenderPasses);
    Group("probe", TestProbe);
    Group("launcher-row", TestLauncherRow);
    Group("renderer", TestRendererUsesProfiles);
    Group("storage-8bit-fallback", TestStorage8BitFallback);
    Group("bc-texture-fallback", TestBcTextureFallback);
    Group("bc6h-two-subset-layouts", TestBc6hTwoSubsetLayouts);
    std::printf("vulkan compat tests: %d checks, %d passed, %d failed\n", g_checks, g_checks - g_failures, g_failures);
    return g_failures ? 1 : 0;
}
