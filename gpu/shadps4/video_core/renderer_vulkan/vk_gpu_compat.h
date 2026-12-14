// SPDX-License-Identifier: GPL-2.0-or-later
// dcp: capability-driven renderer routes, kept free of Vulkan headers so they can be tested headless.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

namespace Vulkan::GpuCompat {

struct Capabilities {
    std::uint32_t vendor_id{};
    bool nvidia_proprietary{};
    bool amd_explicit_vertex_parameter{};
    bool fragment_shader_barycentric{};
    bool dynamic_state3{};
    bool dynamic_state3_color_write_mask{};
    bool depth_bounds{};
    bool vertex_input_dynamic_state{};
    bool feedback_loop{};
    bool mixed_depth_samples{};
    bool mixed_any_samples{};
    bool provoking_vertex{};
};

enum class Interpolation { AmdExplicit, NativeBarycentric, Fallback };

struct InterpolationRoute {
    Interpolation interpolation{};
    bool manual_interpolation{};
    bool integer_fix{};
};

constexpr InterpolationRoute ChooseInterpolation(const Capabilities& caps) {
    InterpolationRoute route{};
    if (caps.amd_explicit_vertex_parameter) {
        route.interpolation = Interpolation::AmdExplicit;
    } else if (caps.fragment_shader_barycentric) {
        route.interpolation = Interpolation::NativeBarycentric;
    } else {
        route.interpolation = Interpolation::Fallback;
    }
    route.manual_interpolation =
        route.interpolation == Interpolation::NativeBarycentric && caps.nvidia_proprietary;
    // Only GCN-style interpolation (AMD) and the manual FMA path reproduce equal vertex values
    // exactly; Vulkan leaves driver interpolation precision implementation-defined.
    route.integer_fix =
        route.interpolation != Interpolation::AmdExplicit && !route.manual_interpolation;
    return route;
}

struct PipelineStateRoute {
    bool dynamic_color_write_mask{};
    bool dynamic_depth_bounds{};
    bool dynamic_vertex_input{};
    bool static_depth_stencil_state{};
    bool feedback_loop{};
    bool provoking_vertex_state{};
    bool mixed_samples_info{};
};

constexpr PipelineStateRoute ChoosePipelineState(const Capabilities& caps) {
    return {
        .dynamic_color_write_mask = caps.dynamic_state3 && caps.dynamic_state3_color_write_mask,
        .dynamic_depth_bounds = caps.depth_bounds,
        .dynamic_vertex_input = caps.vertex_input_dynamic_state,
        // dcp: pDepthStencilState may be NULL only when every depth-stencil state, depth bounds included,
        // is dynamic (VUID-VkGraphicsPipelineCreateInfo-renderPass-09033); Mali dereferences it otherwise.
        .static_depth_stencil_state = !caps.dynamic_state3 || !caps.depth_bounds,
        .feedback_loop = caps.feedback_loop,
        .provoking_vertex_state = caps.provoking_vertex,
        .mixed_samples_info = caps.mixed_depth_samples,
    };
}

enum class TargetSampleAction {
    NormalSample,
    StorageGeneral,
    FeedbackLoopLayout,
    SnapshotCopy,
};

// Without VK_EXT_attachment_feedback_loop_layout, sampling an active color attachment in GENERAL
// layout is undefined behavior (and breaks TBDR tile memory coherency). Sample a pre-draw copy.
constexpr TargetSampleAction ChooseTargetSampleAction(const PipelineStateRoute& route,
                                                      bool is_target, bool is_storage,
                                                      bool force_general, bool is_depth) {
    if (is_storage) {
        return TargetSampleAction::StorageGeneral;
    }
    if (is_depth) {
        return TargetSampleAction::NormalSample;
    }
    if (is_target && !force_general) {
        return route.feedback_loop ? TargetSampleAction::FeedbackLoopLayout
                                   : TargetSampleAction::SnapshotCopy;
    }
    if (force_general) {
        return TargetSampleAction::StorageGeneral;
    }
    return TargetSampleAction::NormalSample;
}

constexpr bool UsesFeedbackLoopAttachment(const PipelineStateRoute& route, bool is_bound,
                                          bool sampled_snapshot) {
    return route.feedback_loop ? is_bound : (is_bound && !sampled_snapshot);
}

constexpr bool NeedsProvokingVertexPassBreak(bool provoking_supported, bool per_pipeline_supported,
                                             bool active_rendering, bool current_last,
                                             bool next_last) {
    return provoking_supported && !per_pipeline_supported && active_rendering &&
           current_last != next_last;
}

constexpr bool ForceColorSamplesToDepth(const Capabilities& caps, bool all_color_samples_same,
                                        bool depth_mismatch) {
    return (!all_color_samples_same && !caps.mixed_any_samples) ||
           (all_color_samples_same && depth_mismatch && !caps.mixed_depth_samples);
}

constexpr bool NeedsMixedSamplesInfo(const PipelineStateRoute& route,
                                     std::uint32_t rasterization_samples,
                                     const std::uint32_t* color_samples,
                                     std::uint32_t color_attachment_count,
                                     bool has_depth_stencil, std::uint32_t depth_samples) {
    if (!route.mixed_samples_info) {
        return false;
    }
    const std::uint32_t raster = rasterization_samples ? rasterization_samples : 1u;
    for (std::uint32_t i = 0; i < color_attachment_count; ++i) {
        const std::uint32_t samples = color_samples[i] ? color_samples[i] : 1u;
        if (samples != raster) {
            return true;
        }
    }
    if (has_depth_stencil) {
        const std::uint32_t depth = depth_samples ? depth_samples : 1u;
        if (depth != raster) {
            return true;
        }
    }
    return false;
}

constexpr std::uint64_t ClampStorageBufferRange(std::uint64_t requested, std::uint64_t buffer_size,
                                                std::uint64_t offset_aligned,
                                                std::uint64_t max_storage_buffer_range) noexcept {
    if (buffer_size <= offset_aligned || requested == 0) {
        return 0;
    }
    const std::uint64_t avail = buffer_size - offset_aligned;
    const std::uint64_t limit = max_storage_buffer_range >= 4 ? max_storage_buffer_range : 4;
    const std::uint64_t capped = avail < limit ? avail : limit;
    return requested < capped ? requested : capped;
}

constexpr std::uint32_t ResolveIndirectDrawCount(std::uint32_t raw_count,
                                                 std::uint32_t max_count) noexcept {
    return raw_count < max_count ? raw_count : max_count;
}

constexpr const char* InterpolationName(Interpolation interpolation) {
    switch (interpolation) {
    case Interpolation::AmdExplicit:
        return "amd_explicit";
    case Interpolation::NativeBarycentric:
        return "native_barycentric";
    case Interpolation::Fallback:
        return "fallback";
    }
    return "unknown";
}

inline std::string Summary(const Capabilities& caps) {
    const InterpolationRoute route = ChooseInterpolation(caps);
    const auto yes_no = [](bool value) { return value ? "yes" : "no"; };
    char line[320];
    std::snprintf(line, sizeof(line),
                  "GPU compatibility: vendor=%#06x interpolation=%s manual_interpolation=%s "
                  "integer_fix=%s dynamic_state3=%s depth_bounds=%s static_depth_stencil=%s "
                  "feedback_loop=%s mixed_samples=%s provoking_vertex=%s",
                  static_cast<unsigned>(caps.vendor_id), InterpolationName(route.interpolation),
                  route.manual_interpolation ? "on" : "off", route.integer_fix ? "on" : "off",
                  yes_no(caps.dynamic_state3), yes_no(caps.depth_bounds),
                  yes_no(ChoosePipelineState(caps).static_depth_stencil_state),
                  yes_no(caps.feedback_loop), yes_no(caps.mixed_depth_samples),
                  yes_no(caps.provoking_vertex));
    return line;
}

} // namespace Vulkan::GpuCompat
