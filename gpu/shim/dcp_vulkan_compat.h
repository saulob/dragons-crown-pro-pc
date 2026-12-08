// SPDX-License-Identifier: GPL-2.0-or-later
// Vulkan compatibility profiles: which API level, extension equivalents and fallbacks the renderer
// uses on a device. Pure logic: the launcher probe, the runtime and the tests share it.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace VulkanCompat {

constexpr uint32_t MakeApi(uint32_t major, uint32_t minor) {
    return (major << 22) | (minor << 12);
}
constexpr uint32_t ApiMajor(uint32_t version) {
    return (version >> 22) & 0x7f;
}
constexpr uint32_t ApiMinor(uint32_t version) {
    return (version >> 12) & 0x3ff;
}
/// The version without its patch number, for comparisons.
constexpr uint32_t ApiLevel(uint32_t version) {
    return MakeApi(ApiMajor(version), ApiMinor(version));
}
constexpr uint32_t Api10 = MakeApi(1, 0);
constexpr uint32_t Api11 = MakeApi(1, 1);
constexpr uint32_t Api12 = MakeApi(1, 2);
constexpr uint32_t Api13 = MakeApi(1, 3);

constexpr uint32_t Spirv13 = 0x00010300;
constexpr uint32_t Spirv14 = 0x00010400;
constexpr uint32_t Spirv15 = 0x00010500;
constexpr uint32_t Spirv16 = 0x00010600;

namespace Ext {
inline constexpr std::string_view Swapchain = "VK_KHR_swapchain";
inline constexpr std::string_view PushDescriptor = "VK_KHR_push_descriptor";
inline constexpr std::string_view VertexAttributeDivisor = "VK_EXT_vertex_attribute_divisor";
inline constexpr std::string_view Robustness2 = "VK_EXT_robustness2";
inline constexpr std::string_view ImageRobustness = "VK_EXT_image_robustness";
inline constexpr std::string_view DynamicRendering = "VK_KHR_dynamic_rendering";
inline constexpr std::string_view DepthStencilResolve = "VK_KHR_depth_stencil_resolve";
inline constexpr std::string_view CreateRenderPass2 = "VK_KHR_create_renderpass2";
inline constexpr std::string_view Synchronization2 = "VK_KHR_synchronization2";
inline constexpr std::string_view Maintenance4 = "VK_KHR_maintenance4";
inline constexpr std::string_view FormatFeatureFlags2 = "VK_KHR_format_feature_flags2";
inline constexpr std::string_view ExtendedDynamicState = "VK_EXT_extended_dynamic_state";
inline constexpr std::string_view ExtendedDynamicState2 = "VK_EXT_extended_dynamic_state2";
inline constexpr std::string_view DemoteToHelperInvocation = "VK_EXT_shader_demote_to_helper_invocation";
inline constexpr std::string_view SubgroupSizeControl = "VK_EXT_subgroup_size_control";
inline constexpr std::string_view ToolingInfo = "VK_EXT_tooling_info";
inline constexpr std::string_view TimelineSemaphore = "VK_KHR_timeline_semaphore";
inline constexpr std::string_view BufferDeviceAddress = "VK_KHR_buffer_device_address";
inline constexpr std::string_view SeparateDepthStencilLayouts = "VK_KHR_separate_depth_stencil_layouts";
inline constexpr std::string_view SamplerMirrorClampToEdge = "VK_KHR_sampler_mirror_clamp_to_edge";
inline constexpr std::string_view DrawIndirectCount = "VK_KHR_draw_indirect_count";
inline constexpr std::string_view Spirv14 = "VK_KHR_spirv_1_4";
inline constexpr std::string_view ShaderFloatControls = "VK_KHR_shader_float_controls";
inline constexpr std::string_view ShaderFloat16Int8 = "VK_KHR_shader_float16_int8";
inline constexpr std::string_view Storage8Bit = "VK_KHR_8bit_storage";
inline constexpr std::string_view ScalarBlockLayout = "VK_EXT_scalar_block_layout";
inline constexpr std::string_view UniformBufferStandardLayout = "VK_KHR_uniform_buffer_standard_layout";
inline constexpr std::string_view HostQueryReset = "VK_EXT_host_query_reset";
inline constexpr std::string_view DriverProperties = "VK_KHR_driver_properties";
inline constexpr std::string_view ShaderAtomicInt64 = "VK_KHR_shader_atomic_int64";
inline constexpr std::string_view ShaderViewportIndexLayer = "VK_EXT_shader_viewport_index_layer";
} // namespace Ext

enum class Profile : int { Auto = 0, Vulkan13, Vulkan12, Vulkan11 };
inline constexpr std::array<std::string_view, 4> ProfileKeys = {"auto", "vulkan13", "vulkan12", "vulkan11"};
inline constexpr std::array<std::string_view, 4> ProfileNames = {"Auto", "Vulkan 1.3", "Vulkan 1.2", "Vulkan 1.1"};

inline bool ParseProfile(std::string_view text, Profile& profile) {
    for (size_t i = 0; i < ProfileKeys.size(); ++i) {
        if (ProfileKeys[i] == text) {
            profile = Profile(i);
            return true;
        }
    }
    return false;
}

/// An unknown or missing value is Auto, so older settings files keep their behaviour.
inline Profile ParseProfileOrAuto(std::string_view text) {
    Profile profile = Profile::Auto;
    return ParseProfile(text, profile) ? profile : Profile::Auto;
}

inline std::string_view ProfileKey(Profile profile) {
    return ProfileKeys[size_t(profile)];
}

inline std::string_view ProfileName(Profile profile) {
    return ProfileNames[size_t(profile)];
}

inline uint32_t ProfileApi(Profile profile) {
    switch (profile) {
    case Profile::Vulkan12:
        return Api12;
    case Profile::Vulkan11:
        return Api11;
    default:
        return Api13;
    }
}

/// The apiVersion the game's instance requests. An explicit profile caps it, so the device really
/// behaves as that version (validation layers and drivers then reject anything newer).
inline uint32_t InstanceApiFor(Profile profile, uint32_t loader_version) {
    return profile == Profile::Auto ? loader_version : std::min(loader_version, ProfileApi(profile));
}

enum class RenderingPath { Core, Khr, RenderPass };
enum class SyncPath { Core, Khr, Legacy };
enum class DescriptorPath { Push, Sets };
enum class DynamicStatePath { Core, Ext, Static };
enum class VertexDivisorPath { Native, Fallback };
enum class IndirectCountPath { Core, Khr, CpuFallback };
enum class RobustnessPath { Robustness2, Fallback };
enum class DemotePath { Core, Ext, KillFallback };
enum class Int64Path { Native, Lowered32 };

inline std::string_view RenderingPathName(RenderingPath path) {
    switch (path) {
    case RenderingPath::Core:
        return "dynamic rendering (core)";
    case RenderingPath::Khr:
        return "dynamic rendering (VK_KHR_dynamic_rendering)";
    default:
        return "render passes";
    }
}

inline std::string_view SyncPathName(SyncPath path) {
    switch (path) {
    case SyncPath::Core:
        return "synchronization2 (core)";
    case SyncPath::Khr:
        return "synchronization2 (VK_KHR_synchronization2)";
    default:
        return "legacy barriers";
    }
}

inline std::string_view DescriptorPathName(DescriptorPath path) {
    return path == DescriptorPath::Push ? "push descriptors" : "descriptor sets";
}

inline std::string_view DynamicStatePathName(DynamicStatePath path) {
    switch (path) {
    case DynamicStatePath::Core:
        return "dynamic state (core)";
    case DynamicStatePath::Ext:
        return "dynamic state (ext)";
    default:
        return "static pipeline state";
    }
}

inline std::string_view VertexDivisorPathName(VertexDivisorPath path) {
    return path == VertexDivisorPath::Native ? "native" : "fallback";
}

inline std::string_view IndirectCountPathName(IndirectCountPath path) {
    switch (path) {
    case IndirectCountPath::Core:
        return "core";
    case IndirectCountPath::Khr:
        return "VK_KHR_draw_indirect_count";
    default:
        return "cpu fallback";
    }
}

inline std::string_view RobustnessPathName(RobustnessPath path) {
    return path == RobustnessPath::Robustness2 ? "robustness2" : "dummy descriptors + core robustness";
}

inline std::string_view DemotePathName(DemotePath path) {
    switch (path) {
    case DemotePath::Core:
        return "core";
    case DemotePath::Ext:
        return "VK_EXT_shader_demote_to_helper_invocation";
    default:
        return "deferred kill fallback";
    }
}

inline std::string_view Int64PathName(Int64Path path) {
    return path == Int64Path::Native ? "native" : "lowered 32-bit pairs";
}

/// Feature bits as reported by the structure that suits the device's effective version: the core
/// aggregate (VkPhysicalDeviceVulkan1xFeatures) when it may be queried, else the extension's own.
struct Features {
    bool sparse_binding = false;
    bool sparse_residency_buffer = false;
    bool robust_buffer_access = false;
    bool robust_image_access = false;
    bool shader_int16 = false;
    bool shader_int64 = false;
    bool shader_float64 = false;
    bool shader_clip_distance = false;
    bool geometry_shader = false;
    bool tessellation_shader = false;
    bool shader_storage_image_read_without_format = false;
    bool storage_buffer_16bit_access = false;
    bool shader_draw_parameters = false;
    bool timeline_semaphore = false;
    bool buffer_device_address = false;
    bool separate_depth_stencil_layouts = false;
    bool shader_int8 = false;
    bool storage_buffer_8bit_access = false;
    bool sampler_mirror_clamp_to_edge = false;
    bool draw_indirect_count = false;
    bool shader_output_layer = false;
    bool uniform_buffer_standard_layout = false;
    bool scalar_block_layout = false;
    bool dynamic_rendering = false;
    bool synchronization2 = false;
    bool maintenance4 = false;
    bool extended_dynamic_state = false;
    bool extended_dynamic_state2 = false;
    bool shader_demote_to_helper_invocation = false;
    bool subgroup_size_control = false;
    bool robust_buffer_access2 = false;
    bool robust_image_access2 = false;
    bool null_descriptor = false;
    bool vertex_attribute_instance_rate_divisor = false;
};

struct DeviceInfo {
    std::string name;
    uint32_t loader_version = 0;
    uint32_t instance_version = 0;
    uint32_t device_version = 0;
    std::vector<std::string> extensions;
    Features features;
    bool graphics_queue = true;
    bool graphics_queue_sparse = true;
    /// Set by hosts whose buffer cache can run without sparse buffers (Android).
    bool allow_committed_arenas = false;

    bool SparseBuffers() const {
        return features.sparse_binding && features.sparse_residency_buffer && graphics_queue_sparse;
    }
    bool Has(std::string_view extension) const {
        return std::find(extensions.begin(), extensions.end(), extension) != extensions.end();
    }
    /// What the device can be used as: the lower of the instance's and the device's versions.
    uint32_t EffectiveVersion() const {
        return std::min(ApiLevel(instance_version), ApiLevel(device_version));
    }
};

/// Development and manual validation only: forces a fallback on hardware that would not need it.
/// Applies to the 1.2 and 1.1 profiles; the 1.3 profile always keeps its own paths.
struct Overrides {
    bool render_pass = false;
    bool legacy_sync = false;
    bool descriptor_sets = false;

    bool Any() const {
        return render_pass || legacy_sync || descriptor_sets;
    }
};

/// "render_pass,legacy_sync,descriptor_sets" or "all"; names it does not know go to `unknown`.
inline Overrides ParseOverrides(std::string_view text, std::vector<std::string>* unknown = nullptr) {
    Overrides overrides;
    while (!text.empty()) {
        const size_t comma = text.find(',');
        std::string_view item = text.substr(0, comma);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        while (!item.empty() && item.front() == ' ') {
            item.remove_prefix(1);
        }
        while (!item.empty() && item.back() == ' ') {
            item.remove_suffix(1);
        }
        if (item.empty()) {
            continue;
        }
        if (item == "all") {
            overrides = {true, true, true};
        } else if (item == "render_pass") {
            overrides.render_pass = true;
        } else if (item == "legacy_sync") {
            overrides.legacy_sync = true;
        } else if (item == "descriptor_sets") {
            overrides.descriptor_sets = true;
        } else if (unknown) {
            unknown->emplace_back(item);
        }
    }
    return overrides;
}

struct Decision {
    Profile requested = Profile::Auto;
    Profile profile = Profile::Vulkan11;
    bool supported = false;
    uint32_t api_version = 0;
    RenderingPath rendering = RenderingPath::Core;
    SyncPath sync = SyncPath::Core;
    DescriptorPath descriptors = DescriptorPath::Push;
    DynamicStatePath dynamic_state = DynamicStatePath::Core;
    bool extended_dynamic_state = true;
    bool extended_dynamic_state2 = true;
    VertexDivisorPath vertex_divisor = VertexDivisorPath::Native;
    IndirectCountPath indirect_count = IndirectCountPath::Core;
    RobustnessPath robustness = RobustnessPath::Robustness2;
    DemotePath demote = DemotePath::Core;
    Int64Path int64 = Int64Path::Native;
    uint32_t spirv_version = Spirv16;
    /// The extensions this profile adds to the device besides the ones every profile enables.
    std::vector<std::string> extensions;
    std::vector<std::string> missing;
    std::vector<std::string> warnings;
    bool forced = false;
    bool committed_arenas = false;

    bool Modern() const {
        return profile == Profile::Vulkan13;
    }
    bool UsesExtension(std::string_view extension) const {
        return std::find(extensions.begin(), extensions.end(), extension) != extensions.end();
    }
};

namespace Detail {

class Check {
public:
    Check(const DeviceInfo& device, Decision& decision) : device_{device}, decision_{decision} {}

    void Extension(std::string_view extension) {
        if (!device_.Has(extension)) {
            Missing(std::string(extension));
        }
    }
    void Feature(bool supported, std::string_view name) {
        if (!supported) {
            Missing(std::string(name));
        }
    }
    /// A feature that is core at `core_version` and comes from `extension` before it.
    bool Promoted(uint32_t core_version, std::string_view extension, bool bit) const {
        if (decision_.api_version >= core_version && device_.EffectiveVersion() >= core_version) {
            return bit;
        }
        return device_.Has(extension) && bit;
    }
    void RequirePromoted(uint32_t core_version, std::string_view extension, bool bit, std::string_view feature) {
        if (Promoted(core_version, extension, bit)) {
            Enable(core_version, extension);
            return;
        }
        if (decision_.api_version >= core_version) {
            Missing(std::string(feature));
        } else if (!device_.Has(extension)) {
            Missing(std::string(extension));
        } else {
            Missing(std::string(extension) + " (" + std::string(feature) + ")");
        }
    }
    void Enable(uint32_t core_version, std::string_view extension) {
        if (decision_.api_version < core_version && !decision_.UsesExtension(extension)) {
            decision_.extensions.emplace_back(extension);
        }
    }
    void Optional(uint32_t core_version, std::string_view extension) {
        if (decision_.api_version < core_version && device_.Has(extension)) {
            Enable(core_version, extension);
        }
    }
    void Missing(std::string what) {
        if (std::find(decision_.missing.begin(), decision_.missing.end(), what) == decision_.missing.end()) {
            decision_.missing.push_back(std::move(what));
        }
    }
    void Warn(std::string what) {
        decision_.warnings.push_back(std::move(what));
    }

private:
    const DeviceInfo& device_;
    Decision& decision_;
};

inline void CommonRequirements(const DeviceInfo& device, Check& check) {
    if (!device.graphics_queue) {
        check.Missing("graphics queue");
    }
    check.Extension(Ext::Swapchain);
}

/// Assumed by code every profile shares: reported, never used to reject a device the 1.3
/// profile accepted before profiles existed.
inline void SharedAssumptions(const DeviceInfo& device, const Decision& decision, Check& check) {
    const Features& f = device.features;
    if (!device.SparseBuffers()) {
        check.Warn(device.allow_committed_arenas
                       ? "no sparse buffers: the buffer cache commits whole arenas up to a budget from device memory"
                       : "sparse buffers (sparseBinding, sparseResidencyBuffer, sparse graphics queue) are used by "
                         "the buffer cache");
    }
    if (decision.int64 == Int64Path::Lowered32) {
        check.Warn("shaderInt64 unavailable: 64-bit integer shader ops lowered to 32-bit pairs (DMA/int64 atomics unsupported)");
    }
    if (!f.shader_int8 || !f.storage_buffer_8bit_access || !f.shader_int16 || !f.storage_buffer_16bit_access) {
        check.Warn("optional 8-bit/16-bit shader capabilities will be emitted only when required and supported");
    }
    if (!f.scalar_block_layout) {
        check.Warn("96-bit texture tiling needs scalarBlockLayout");
    }
}

inline void ModernRequirements(const DeviceInfo& device, Check& check) {
    const Features& f = device.features;
    check.Extension(Ext::PushDescriptor);
    check.Extension(Ext::VertexAttributeDivisor);
    if (device.Has(Ext::VertexAttributeDivisor)) {
        check.Feature(f.vertex_attribute_instance_rate_divisor, "vertexAttributeInstanceRateDivisor");
    }
    check.Extension(Ext::Robustness2);
    if (device.Has(Ext::Robustness2)) {
        check.Feature(f.robust_buffer_access2, "robustBufferAccess2");
        check.Feature(f.robust_image_access2, "robustImageAccess2");
        check.Feature(f.null_descriptor, "nullDescriptor");
    }
}

inline void CompatRequirements(const DeviceInfo& device, const Overrides& overrides, Decision& decision,
                               Check& check) {
    const Features& f = device.features;
    const uint32_t api = decision.api_version;

    if (!device.allow_committed_arenas) {
        check.Feature(f.sparse_binding, "sparseBinding");
        check.Feature(f.sparse_residency_buffer, "sparseResidencyBuffer");
        if (!device.graphics_queue_sparse) {
            check.Missing("sparse binding on the graphics queue");
        }
    }
    check.Feature(f.shader_draw_parameters, "shaderDrawParameters");

    check.RequirePromoted(Api12, Ext::TimelineSemaphore, f.timeline_semaphore, "timelineSemaphore");
    check.RequirePromoted(Api12, Ext::BufferDeviceAddress, f.buffer_device_address, "bufferDeviceAddress");
    if (api < Api12 && !device.Has(Ext::CreateRenderPass2)) {
        check.Missing(std::string(Ext::CreateRenderPass2));
    } else {
        check.Enable(Api12, Ext::CreateRenderPass2);
    }
    check.RequirePromoted(Api12, Ext::SeparateDepthStencilLayouts, f.separate_depth_stencil_layouts,
                          "separateDepthStencilLayouts");
    // The texture tiler reads an array from a uniform block with std430 offsets.
    check.RequirePromoted(Api12, Ext::UniformBufferStandardLayout, f.uniform_buffer_standard_layout,
                          "uniformBufferStandardLayout");
    if (api >= Api12) {
        check.Feature(f.sampler_mirror_clamp_to_edge, "samplerMirrorClampToEdge");
        decision.indirect_count = f.draw_indirect_count ? IndirectCountPath::Core : IndirectCountPath::CpuFallback;
    } else {
        check.Extension(Ext::SamplerMirrorClampToEdge);
        check.Enable(Api12, Ext::SamplerMirrorClampToEdge);
        if (device.Has(Ext::DrawIndirectCount)) {
            decision.indirect_count = IndirectCountPath::Khr;
            check.Enable(Api12, Ext::DrawIndirectCount);
        } else {
            decision.indirect_count = IndirectCountPath::CpuFallback;
        }
        check.Extension(Ext::ShaderFloatControls);
        check.Enable(Api12, Ext::ShaderFloatControls);
        check.Extension(Ext::Spirv14);
        check.Enable(Api12, Ext::Spirv14);
    }

    if (device.Has(Ext::VertexAttributeDivisor) && f.vertex_attribute_instance_rate_divisor) {
        decision.vertex_divisor = VertexDivisorPath::Native;
        check.Enable(Api13, Ext::VertexAttributeDivisor);
    } else {
        decision.vertex_divisor = VertexDivisorPath::Fallback;
    }

    if (device.Has(Ext::Robustness2) && f.robust_buffer_access2 && f.robust_image_access2 && f.null_descriptor) {
        decision.robustness = RobustnessPath::Robustness2;
        check.Enable(Api13, Ext::Robustness2);
    } else {
        decision.robustness = RobustnessPath::Fallback;
        if (device.Has(Ext::ImageRobustness) && f.robust_image_access) {
            check.Enable(Api13, Ext::ImageRobustness);
        }
    }

    decision.extended_dynamic_state = check.Promoted(Api13, Ext::ExtendedDynamicState, f.extended_dynamic_state);
    if (decision.extended_dynamic_state) {
        check.Enable(Api13, Ext::ExtendedDynamicState);
    }
    decision.extended_dynamic_state2 = check.Promoted(Api13, Ext::ExtendedDynamicState2, f.extended_dynamic_state2);
    if (decision.extended_dynamic_state2) {
        check.Enable(Api13, Ext::ExtendedDynamicState2);
    }
    decision.dynamic_state = (decision.extended_dynamic_state && decision.extended_dynamic_state2)
                                 ? DynamicStatePath::Ext
                                 : DynamicStatePath::Static;

    if (check.Promoted(Api13, Ext::DemoteToHelperInvocation, f.shader_demote_to_helper_invocation)) {
        decision.demote = DemotePath::Ext;
        check.Enable(Api13, Ext::DemoteToHelperInvocation);
    } else {
        decision.demote = DemotePath::KillFallback;
    }

    // VK_KHR_dynamic_rendering needs VK_KHR_depth_stencil_resolve below Vulkan 1.2.
    const bool dynamic_rendering_deps = api >= Api12 || device.Has(Ext::DepthStencilResolve);
    if (!overrides.render_pass && dynamic_rendering_deps &&
        check.Promoted(Api13, Ext::DynamicRendering, f.dynamic_rendering)) {
        decision.rendering = RenderingPath::Khr;
        check.Enable(Api12, Ext::DepthStencilResolve);
        check.Enable(Api13, Ext::DynamicRendering);
    } else {
        decision.rendering = RenderingPath::RenderPass;
    }
    if (!overrides.legacy_sync && check.Promoted(Api13, Ext::Synchronization2, f.synchronization2)) {
        decision.sync = SyncPath::Khr;
        check.Enable(Api13, Ext::Synchronization2);
    } else {
        decision.sync = SyncPath::Legacy;
    }
    if (!overrides.descriptor_sets && device.Has(Ext::PushDescriptor)) {
        decision.descriptors = DescriptorPath::Push;
        check.Enable(Api13, Ext::PushDescriptor);
    } else {
        decision.descriptors = DescriptorPath::Sets;
    }

    if (check.Promoted(Api13, Ext::Maintenance4, f.maintenance4)) {
        check.Enable(Api13, Ext::Maintenance4);
    }
    if (check.Promoted(Api13, Ext::SubgroupSizeControl, f.subgroup_size_control)) {
        check.Enable(Api13, Ext::SubgroupSizeControl);
    }
    check.Optional(Api13, Ext::FormatFeatureFlags2);
    if (!device.Has(Ext::FormatFeatureFlags2) && !f.shader_storage_image_read_without_format) {
        check.Warn("storage image reads without format need shaderStorageImageReadWithoutFormat or "
                   "VK_KHR_format_feature_flags2");
    }
    check.Optional(Api13, Ext::ToolingInfo);
    check.Optional(Api12, Ext::DriverProperties);
    check.Optional(Api12, Ext::ShaderFloat16Int8);
    check.Optional(Api12, Ext::Storage8Bit);
    check.Optional(Api12, Ext::ScalarBlockLayout);
    check.Optional(Api12, Ext::HostQueryReset);
    check.Optional(Api12, Ext::ShaderAtomicInt64);
    check.Optional(Api12, Ext::ShaderViewportIndexLayer);
    if (api >= Api12 ? !f.shader_output_layer : !device.Has(Ext::ShaderViewportIndexLayer)) {
        check.Warn("vertex shaders cannot write the render target layer or viewport index");
    }
    decision.spirv_version = api >= Api12 ? Spirv15 : Spirv14;
}

} // namespace Detail

/// Whether `profile` can run on `device`, with the paths it would take. Never Auto.
inline Decision Evaluate(const DeviceInfo& device, Profile profile, const Overrides& overrides = {}) {
    Decision decision;
    decision.requested = profile;
    decision.profile = profile == Profile::Auto ? Profile::Vulkan13 : profile;
    decision.api_version = ProfileApi(decision.profile);
    Detail::Check check{device, decision};

    if (ApiLevel(device.loader_version) < Api11) {
        check.Missing("Vulkan 1.1 loader");
    }
    if (device.EffectiveVersion() < decision.api_version) {
        const uint32_t effective = device.EffectiveVersion();
        check.Missing("Vulkan " + std::to_string(ApiMajor(decision.api_version)) + "." +
                      std::to_string(ApiMinor(decision.api_version)) + " (the device offers " +
                      std::to_string(ApiMajor(effective)) + "." + std::to_string(ApiMinor(effective)) + ")");
    }
    Detail::CommonRequirements(device, check);
    decision.int64 = device.features.shader_int64 ? Int64Path::Native : Int64Path::Lowered32;
    if (decision.Modern()) {
        decision.rendering = RenderingPath::Core;
        decision.sync = SyncPath::Core;
        decision.descriptors = DescriptorPath::Push;
        decision.dynamic_state = DynamicStatePath::Core;
        decision.extended_dynamic_state = true;
        decision.extended_dynamic_state2 = true;
        decision.vertex_divisor = VertexDivisorPath::Native;
        decision.indirect_count = IndirectCountPath::Core;
        decision.robustness = RobustnessPath::Robustness2;
        decision.demote = DemotePath::Core;
        decision.spirv_version = Spirv16;
        Detail::ModernRequirements(device, check);
        if (overrides.Any()) {
            check.Warn("fallback overrides apply only to the Vulkan 1.2 and 1.1 profiles");
        }
    } else {
        Detail::CompatRequirements(device, overrides, decision, check);
        decision.forced = overrides.Any();
    }
    Detail::SharedAssumptions(device, decision, check);
    decision.committed_arenas = device.allow_committed_arenas && !device.SparseBuffers();
    decision.supported = decision.missing.empty();
    return decision;
}

/// Auto takes the highest profile the device supports; an explicit profile is evaluated alone.
/// When nothing fits, Auto reports the 1.1 profile's needs: the least the renderer can run with.
inline Decision Negotiate(const DeviceInfo& device, Profile requested, const Overrides& overrides = {}) {
    if (requested != Profile::Auto) {
        return Evaluate(device, requested, overrides);
    }
    Decision last;
    for (const Profile profile : {Profile::Vulkan13, Profile::Vulkan12, Profile::Vulkan11}) {
        last = Evaluate(device, profile, overrides);
        last.requested = Profile::Auto;
        if (last.supported) {
            break;
        }
    }
    return last;
}

inline std::string Join(const std::vector<std::string>& items, std::string_view separator = ", ") {
    std::string text;
    for (const std::string& item : items) {
        if (!text.empty()) {
            text += separator;
        }
        text += item;
    }
    return text;
}

/// One log line describing the decision.
inline std::string Summary(const Decision& decision) {
    std::string text = "profile=" + std::string(ProfileKey(decision.profile)) +
                       " requested=" + std::string(ProfileKey(decision.requested)) +
                       (decision.supported ? " supported" : " unsupported");
    if (!decision.supported) {
        return text + " missing=[" + Join(decision.missing) + "]";
    }
    text += " api=" + std::to_string(ApiMajor(decision.api_version)) + "." +
            std::to_string(ApiMinor(decision.api_version));
    text += " rendering=" + std::string(RenderingPathName(decision.rendering));
    text += " sync=" + std::string(SyncPathName(decision.sync));
    text += " descriptors=" + std::string(DescriptorPathName(decision.descriptors));
    text += " dynamic_state=" + std::string(DynamicStatePathName(decision.dynamic_state));
    if (decision.vertex_divisor != VertexDivisorPath::Native) {
        text += " vertex_divisor=fallback";
    }
    if (decision.indirect_count == IndirectCountPath::CpuFallback) {
        text += " indirect_count=cpu";
    }
    if (decision.robustness == RobustnessPath::Fallback) {
        text += " robustness=fallback";
    }
    if (decision.demote == DemotePath::KillFallback) {
        text += " demote=kill_fallback";
    }
    if (decision.int64 == Int64Path::Lowered32) {
        text += " int64=lowered32";
    }
    text += " spirv=1." + std::to_string((decision.spirv_version >> 8) & 0xff);
    if (!decision.extensions.empty()) {
        text += " compat_extensions=[" + Join(decision.extensions) + "]";
    }
    if (decision.forced) {
        text += " forced_fallbacks";
    }
    if (decision.committed_arenas) {
        text += " committed_arenas";
    }
    return text;
}

inline std::vector<std::string> EnabledFallbacks(const Decision& decision) {
    std::vector<std::string> fallbacks;
    if (decision.rendering == RenderingPath::RenderPass) {
        fallbacks.emplace_back("render_passes");
    }
    if (decision.sync == SyncPath::Legacy) {
        fallbacks.emplace_back("legacy_barriers");
    }
    if (decision.descriptors == DescriptorPath::Sets) {
        fallbacks.emplace_back("descriptor_sets");
    }
    if (!decision.extended_dynamic_state) {
        fallbacks.emplace_back("static_extended_dynamic_state");
    }
    if (!decision.extended_dynamic_state2) {
        fallbacks.emplace_back("static_extended_dynamic_state2");
    }
    if (decision.vertex_divisor == VertexDivisorPath::Fallback) {
        fallbacks.emplace_back("vertex_divisor_fallback");
    }
    if (decision.indirect_count == IndirectCountPath::CpuFallback) {
        fallbacks.emplace_back("indirect_draw_count_cpu");
    }
    if (decision.robustness == RobustnessPath::Fallback) {
        fallbacks.emplace_back("robustness_dummy_descriptors");
    }
    if (decision.demote == DemotePath::KillFallback) {
        fallbacks.emplace_back("shader_demote_deferred_kill");
    }
    if (decision.int64 == Int64Path::Lowered32) {
        fallbacks.emplace_back("shader_int64_lowered32");
    }
    if (decision.committed_arenas) {
        fallbacks.emplace_back("committed_arenas");
    }
    return fallbacks;
}

inline std::string FormatInitFailure(const DeviceInfo& device, const Decision& decision,
                                     std::string_view reason = {}) {
    const auto ver = [](uint32_t v) {
        return std::to_string(ApiMajor(v)) + "." + std::to_string(ApiMinor(v)) + "." + std::to_string(v & 0xfffu);
    };
    const Features& f = device.features;
    std::vector<std::string> native;
    if (f.timeline_semaphore) native.emplace_back("timelineSemaphore");
    if (f.buffer_device_address) native.emplace_back("bufferDeviceAddress");
    if (f.robust_buffer_access) native.emplace_back("robustBufferAccess");
    if (f.robust_image_access) native.emplace_back("robustImageAccess");
    if (f.shader_int16) native.emplace_back("shaderInt16");
    if (f.shader_int64) native.emplace_back("shaderInt64");
    if (f.shader_float64) native.emplace_back("shaderFloat64");
    if (f.shader_clip_distance) native.emplace_back("shaderClipDistance");
    if (f.geometry_shader) native.emplace_back("geometryShader");
    if (f.tessellation_shader) native.emplace_back("tessellationShader");
    if (device.SparseBuffers()) native.emplace_back("sparseBuffers");
    const std::vector<std::string> fallbacks = EnabledFallbacks(decision);
    std::string out = "Vulkan initialization failed\n";
    if (!reason.empty()) {
        out += "  reason: " + std::string(reason) + "\n";
    }
    out += "  physical device: " + (device.name.empty() ? std::string("none") : device.name) + "\n";
    out += "  physical device API: " + ver(device.device_version) + " (loader " + ver(device.loader_version) +
           ", effective " + std::to_string(ApiMajor(device.EffectiveVersion())) + "." +
           std::to_string(ApiMinor(device.EffectiveVersion())) + ")\n";
    out += "  selected profile: " + std::string(ProfileName(decision.profile)) + " (requested " +
           std::string(ProfileName(decision.requested)) + ")\n";
    out += "  available native capabilities: " + (native.empty() ? std::string("none") : Join(native)) + "\n";
    out += "  enabled fallback paths: " + (fallbacks.empty() ? std::string("none") : Join(fallbacks)) + "\n";
    out += "  remaining blockers: " +
           (decision.missing.empty() ? std::string("none") : Join(decision.missing)) + "\n";
    return out;
}

/// The folder suffix keeping a profile's shader and pipeline caches apart (their SPIR-V targets
/// differ); empty for Vulkan 1.3, whose caches stay where they always were.
inline std::string CacheNamespace(const Decision& decision) {
    if (decision.Modern()) {
        return {};
    }
    return decision.profile == Profile::Vulkan12 ? "-vk12" : "-vk11";
}

} // namespace VulkanCompat
