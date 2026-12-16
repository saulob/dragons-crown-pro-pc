// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <chrono>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <boost/container/small_vector.hpp>

#include "common/assert.h"
#include "shader_recompiler/backend/spirv/emit_spirv_discard_frag.h"
#include "video_core/cache_storage.h"
#include "shader_recompiler/backend/spirv/emit_spirv_quad_rect.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_blend_rewrite.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_pixel_diag.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_pipeline_serialization.h"
#include "common/elf_info.h"
#include "dcp_milestone.h"
#include "dcp_present.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"

namespace Vulkan {

using Shader::Backend::SPIRV::AuxShaderType;

// dcp: where pipeline construction time goes (reported when the background warm-up ends).
std::atomic<u64> g_dcp_pipeline_total_ns, g_dcp_pipeline_driver_ns;
std::atomic<u32> g_dcp_pipelines_built;
namespace {
using Clock = std::chrono::steady_clock;
u64 NsSince(Clock::time_point start) {
    return u64(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
}

/// The auxiliary shaders are written as SPIR-V 1.5; the Vulkan 1.1 profile takes them as 1.4.
u32 AuxSpirvVersion(const Shader::Profile& profile) {
    return std::min<u32>(profile.supported_spirv, 0x00010500);
}

vk::PrimitiveTopology PipelineTopology(const GraphicsPipelineKey& key) {
    if (key.quad_list_triangles) {
        return vk::PrimitiveTopology::eTriangleList;
    }
    return key.quad_list_geometry ? vk::PrimitiveTopology::eLineListWithAdjacency
                                  : LiverpoolToVK::PrimitiveType(key.prim_type);
}

std::string DescribeKey(const GraphicsPipelineKey& key, std::span<const vk::Format> color_formats,
                        const vk::PipelineRenderingCreateInfo& rendering) {
    std::string colors;
    for (u32 i = 0; i < key.num_color_attachments; ++i) {
        colors += fmt::format("{}{}", i ? "," : "", vk::to_string(color_formats[i]));
    }
    return fmt::format("color [{}], depth {}, stencil {}, topology {}, samples {}", colors,
                       vk::to_string(rendering.depthAttachmentFormat),
                       vk::to_string(rendering.stencilAttachmentFormat), u32(key.prim_type),
                       u32(key.num_samples));
}
} // namespace

static constexpr std::array LogicalStageToStageBit = {
    vk::ShaderStageFlagBits::eFragment,
    vk::ShaderStageFlagBits::eTessellationControl,
    vk::ShaderStageFlagBits::eTessellationEvaluation,
    vk::ShaderStageFlagBits::eVertex,
    vk::ShaderStageFlagBits::eGeometry,
    vk::ShaderStageFlagBits::eCompute,
};

GraphicsPipeline::GraphicsPipeline(
    const Instance& instance, Scheduler& scheduler, DescriptorHeap& desc_heap,
    const Shader::Profile& profile, const GraphicsPipelineKey& key_,
    vk::PipelineCache pipeline_cache, std::span<const Shader::Info*, MaxShaderStages> infos,
    std::span<const Shader::RuntimeInfo, MaxShaderStages> runtime_infos,
    std::optional<const Shader::Gcn::FetchShaderData> fetch_shader_,
    std::span<const vk::ShaderModule> modules, SerializationSupport& sdata, bool preloading)
    : Pipeline{instance, scheduler, desc_heap, profile, pipeline_cache}, key{key_},
      fetch_shader{std::move(fetch_shader_)} {
    const auto started = Clock::now();
    const vk::Device device = instance.GetDevice();
    std::ranges::copy(modules, shader_modules.begin());
    const auto state_route = GpuCompat::ChoosePipelineState(instance.GetGpuCapabilities());
    std::ranges::copy(infos, stages.begin());
    BuildDescSetLayout(preloading);
    const auto debug_str = GetDebugString();

    const vk::PushConstantRange push_constants = {
        .stageFlags = AllGraphicsStageBits,
        .offset = 0,
        .size = sizeof(Shader::PushData),
    };

    const vk::DescriptorSetLayout set_layout = *desc_layout;
    const vk::PipelineLayoutCreateInfo layout_info = {
        .setLayoutCount = 1U,
        .pSetLayouts = &set_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_constants,
    };
    auto [layout_result, layout] = instance.GetDevice().createPipelineLayoutUnique(layout_info);
    ASSERT_MSG(layout_result == vk::Result::eSuccess,
               "Failed to create graphics pipeline layout: {}", vk::to_string(layout_result));
    pipeline_layout = std::move(layout);
    SetObjectName(device, *pipeline_layout, "Graphics PipelineLayout {}", debug_str);

    if (!preloading) {
        VertexInputs<AmdGpu::Buffer> guest_buffers;
        if (!state_route.dynamic_vertex_input) {
            const auto& vs_info = runtime_infos[u32(Shader::SwStage::Vertex)].sw.vs;
            GetVertexInputs(sdata.vertex_attributes, sdata.vertex_bindings, sdata.divisors,
                            guest_buffers, vs_info.step_rate_0, vs_info.step_rate_1);
        }
    }

    const bool eds1 = instance.IsExtendedDynamicStateSupported();
    const bool eds2 = instance.IsExtendedDynamicState2Supported();
    const bool divisor_ext = instance.IsVertexAttributeDivisorSupported();

    const vk::PipelineVertexInputDivisorStateCreateInfo divisor_state = {
        .vertexBindingDivisorCount = static_cast<u32>(sdata.divisors.size()),
        .pVertexBindingDivisors = sdata.divisors.data(),
    };

    const vk::PipelineVertexInputStateCreateInfo vertex_input_info = {
        .pNext = (!divisor_ext || sdata.divisors.empty()) ? nullptr : &divisor_state,
        .vertexBindingDescriptionCount = static_cast<u32>(sdata.vertex_bindings.size()),
        .pVertexBindingDescriptions = sdata.vertex_bindings.data(),
        .vertexAttributeDescriptionCount = static_cast<u32>(sdata.vertex_attributes.size()),
        .pVertexAttributeDescriptions = sdata.vertex_attributes.data(),
    };

    const auto topology = PipelineTopology(key);
    const vk::PipelineInputAssemblyStateCreateInfo input_assembly = {
        .topology = topology,
        .primitiveRestartEnable = !eds2 && bool(key.static_state.primitive_restart_enable),
    };

    const bool is_rect_list = key.prim_type == AmdGpu::PrimitiveType::RectList;
    const bool is_quad_list = key.prim_type == AmdGpu::PrimitiveType::QuadList &&
                              !key.quad_list_geometry && !key.quad_list_triangles;
    const vk::PipelineTessellationStateCreateInfo tessellation_state = {
        .patchControlPoints = is_rect_list ? 3U : (is_quad_list ? 4U : key.patch_control_points),
    };

    vk::StructureChain raster_chain = {
        vk::PipelineRasterizationStateCreateInfo{
            .depthClampEnable = key.depth_clamp_enable &&
                                (!key.depth_clip_enable || instance.IsDepthClipEnableSupported()),
            .rasterizerDiscardEnable = !eds2 && bool(key.static_state.rasterizer_discard_enable),
            .polygonMode = LiverpoolToVK::PolygonMode(key.polygon_mode),
            .cullMode = eds1 ? vk::CullModeFlags{} : vk::CullModeFlags{key.static_state.cull_mode},
            .frontFace = eds1 ? vk::FrontFace::eCounterClockwise
                              : static_cast<vk::FrontFace>(key.static_state.front_face),
            .depthBiasEnable = !eds2 && bool(key.static_state.depth_bias_enable),
            .lineWidth = 1.0f,
        },
        vk::PipelineRasterizationProvokingVertexStateCreateInfoEXT{
            .provokingVertexMode = key.provoking_vtx_last == AmdGpu::ProvokingVtxLast::First
                                       ? vk::ProvokingVertexModeEXT::eFirstVertex
                                       : vk::ProvokingVertexModeEXT::eLastVertex,
        },
        vk::PipelineRasterizationDepthClipStateCreateInfoEXT{
            .depthClipEnable = key.depth_clip_enable,
        },
    };

    if (!state_route.provoking_vertex_state) {
        raster_chain.unlink<vk::PipelineRasterizationProvokingVertexStateCreateInfoEXT>();
    }
    if (!instance.IsDepthClipEnableSupported()) {
        raster_chain.unlink<vk::PipelineRasterizationDepthClipStateCreateInfoEXT>();
    }

    if (!preloading) {
        const auto& fs_info = runtime_infos[u32(Shader::SwStage::Fragment)].hw.fs;
        sdata.multisampling = {
            .rasterizationSamples = LiverpoolToVK::NumSamples(
                key.num_samples, instance.GetColorSampleCounts() & instance.GetDepthSampleCounts()),
            .sampleShadingEnable =
                fs_info.addr_flags.persp_sample_ena || fs_info.addr_flags.linear_sample_ena,
        };
    }

    const vk::PipelineViewportDepthClipControlCreateInfoEXT clip_control = {
        .negativeOneToOne = key.clip_space == AmdGpu::ClipSpace::MinusWToW,
    };

    const u32 static_vp_count = eds1 ? 0u : std::max<u32>(1u, key.static_state.viewport_count);
    const vk::PipelineViewportStateCreateInfo viewport_info = {
        .pNext = instance.IsDepthClipControlSupported() ? &clip_control : nullptr,
        .viewportCount = static_vp_count,
        .scissorCount = static_vp_count,
    };

    boost::container::static_vector<vk::DynamicState, 32> dynamic_states = {
        vk::DynamicState::eBlendConstants,     vk::DynamicState::eDepthBias,
        vk::DynamicState::eStencilReference,   vk::DynamicState::eStencilCompareMask,
        vk::DynamicState::eStencilWriteMask,   vk::DynamicState::eLineWidth,
    };
    if (eds1) {
        dynamic_states.push_back(vk::DynamicState::eViewportWithCount);
        dynamic_states.push_back(vk::DynamicState::eScissorWithCount);
        dynamic_states.push_back(vk::DynamicState::eDepthTestEnable);
        dynamic_states.push_back(vk::DynamicState::eDepthWriteEnable);
        dynamic_states.push_back(vk::DynamicState::eDepthCompareOp);
        dynamic_states.push_back(vk::DynamicState::eStencilTestEnable);
        dynamic_states.push_back(vk::DynamicState::eStencilOp);
        dynamic_states.push_back(vk::DynamicState::eCullMode);
        dynamic_states.push_back(vk::DynamicState::eFrontFace);
    } else {
        dynamic_states.push_back(vk::DynamicState::eViewport);
        dynamic_states.push_back(vk::DynamicState::eScissor);
    }
    if (eds2) {
        dynamic_states.push_back(vk::DynamicState::eDepthBiasEnable);
        dynamic_states.push_back(vk::DynamicState::eRasterizerDiscardEnable);
        dynamic_states.push_back(vk::DynamicState::ePrimitiveRestartEnable);
    }

    if (state_route.dynamic_depth_bounds) {
        if (eds1) {
            dynamic_states.push_back(vk::DynamicState::eDepthBoundsTestEnable);
        }
        dynamic_states.push_back(vk::DynamicState::eDepthBounds);
    }
    if (state_route.dynamic_color_write_mask) {
        dynamic_states.push_back(vk::DynamicState::eColorWriteMaskEXT);
    }
    if (state_route.dynamic_vertex_input) {
        dynamic_states.push_back(vk::DynamicState::eVertexInputEXT);
    } else if (eds1 && !sdata.vertex_bindings.empty()) {
        dynamic_states.push_back(vk::DynamicState::eVertexInputBindingStride);
    }

    const vk::PipelineDynamicStateCreateInfo dynamic_info = {
        .dynamicStateCount = static_cast<u32>(dynamic_states.size()),
        .pDynamicStates = dynamic_states.data(),
    };

    boost::container::static_vector<vk::PipelineShaderStageCreateInfo, MaxShaderStages>
        shader_stages;
    auto stage = u32(Shader::SwStage::Vertex);
    if (infos[stage]) {
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eVertex,
            .module = modules[stage],
            .pName = "main",
        });
    }
    stage = u32(Shader::SwStage::Geometry);
    if (infos[stage]) {
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eGeometry,
            .module = modules[stage],
            .pName = "main",
        });
    } else if (key.quad_list_geometry) {
        if (!preloading) {
            const auto& fs_info = runtime_infos[u32(Shader::SwStage::Fragment)].hw.fs;
            sdata.geometry = Shader::Backend::SPIRV::EmitQuadListGeometryShader(
                fs_info, key.provoking_vtx_last == AmdGpu::ProvokingVtxLast::Last,
                AuxSpirvVersion(profile));
        }
        mask_geometry_module = CompileSPV(sdata.geometry, instance.GetDevice());
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eGeometry,
            .module = mask_geometry_module,
            .pName = "main",
        });
    }
    stage = u32(Shader::SwStage::TessellationControl);
    if (infos[stage]) {
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eTessellationControl,
            .module = modules[stage],
            .pName = "main",
        });
    } else if (is_rect_list || is_quad_list) {
        const auto type = is_quad_list ? AuxShaderType::QuadListTCS : AuxShaderType::RectListTCS;
        if (!preloading) {
            const auto& fs_info = runtime_infos[u32(Shader::SwStage::Fragment)].hw.fs;
            sdata.tcs = Shader::Backend::SPIRV::EmitAuxilaryTessShader(type, fs_info, AuxSpirvVersion(profile));
        }
        mask_tcs_module = CompileSPV(sdata.tcs, instance.GetDevice());
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eTessellationControl,
            .module = mask_tcs_module,
            .pName = "main",
        });
    }
    stage = u32(Shader::SwStage::TessellationEval);
    if (infos[stage]) {
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eTessellationEvaluation,
            .module = modules[stage],
            .pName = "main",
        });
    } else if (is_rect_list || is_quad_list) {
        if (!preloading) {
            const auto& fs_info = runtime_infos[u32(Shader::SwStage::Fragment)].hw.fs;
            sdata.tes = Shader::Backend::SPIRV::EmitAuxilaryTessShader(
                AuxShaderType::PassthroughTES, fs_info, AuxSpirvVersion(profile));
        }
        mask_tes_module = CompileSPV(sdata.tes, instance.GetDevice());
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eTessellationEvaluation,
            .module = mask_tes_module,
            .pName = "main",
        });
    }
    stage = u32(Shader::SwStage::Fragment);
    if (infos[stage]) {
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eFragment,
            .module = modules[stage],
            .pName = "main",
        });
    } else if (runtime_infos[u32(Shader::SwStage::Fragment)].hw.fs.clip_distance_emulation) {
        if (!preloading) {
            const auto& vs = runtime_infos[static_cast<u32>(Shader::SwStage::Vertex)].hw.vs;

            sdata.fragment = Shader::Backend::SPIRV::EmitDiscardFragmentShader(
                vs.outputs, AuxSpirvVersion(profile), instance.IsDemoteToHelperInvocationSupported());
        }
        mask_fragment_module = CompileSPV(sdata.fragment, instance.GetDevice());
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eFragment,
            .module = mask_fragment_module,
            .pName = "main",
        });
    }

    const vk::PipelineShaderStageRequiredSubgroupSizeCreateInfo subgroup_size_ci = {
        .requiredSubgroupSize = 64,
    };
    for (auto& stage : shader_stages) {
        stage.pNext = instance.IsSubgroupSize64Supported() ? &subgroup_size_ci : nullptr;
    }

    const auto depth_format =
        instance.GetSupportedFormat(LiverpoolToVK::DepthFormat(key.z_format, key.stencil_format),
                                    vk::FormatFeatureFlagBits2::eDepthStencilAttachment);
    std::array<vk::Format, Shader::IR::NumRenderTargets> color_formats;
    for (s32 i = 0; i < key.num_color_attachments; ++i) {
        const auto& col_buf = key.color_buffers[i];
        const auto format = LiverpoolToVK::SurfaceFormat(col_buf.data_format, col_buf.num_format);
        const auto color_format =
            instance.GetSupportedFormat(format, vk::FormatFeatureFlagBits2::eColorAttachment);
        if (!instance.IsFormatSupported(color_format,
                                        vk::FormatFeatureFlagBits2::eColorAttachment)) {
            LOG_WARNING(Render_Vulkan,
                        "color buffer format {} does not support COLOR_ATTACHMENT_BIT",
                        vk::to_string(color_format));
        }
        color_formats[i] = color_format;
    }

    std::array<vk::SampleCountFlagBits, AmdGpu::NUM_COLOR_BUFFERS> color_samples;
    std::array<u32, AmdGpu::NUM_COLOR_BUFFERS> color_sample_bits{};
    for (u32 i = 0; i < AmdGpu::NUM_COLOR_BUFFERS; ++i) {
        const u8 num_samples = key.color_samples[i];
        color_samples[i] =
            num_samples ? LiverpoolToVK::NumSamples(num_samples, instance.GetColorSampleCounts())
                        : vk::SampleCountFlagBits::e1;
        color_sample_bits[i] = static_cast<u32>(color_samples[i]);
    }
    const vk::SampleCountFlagBits depth_samples =
        LiverpoolToVK::NumSamples(key.depth_samples, instance.GetDepthSampleCounts());
    const bool has_depth_stencil =
        key.z_format != AmdGpu::DepthBuffer::ZFormat::Invalid ||
        key.stencil_format != AmdGpu::DepthBuffer::StencilFormat::Invalid;
    // Only attach VkAttachmentSampleCountInfoAMD when sample counts actually differ; uniform-sample
    // pipelines inherit rasterizationSamples and avoid unsupported pNext recording in Steam Fossilize.
    const bool attach_mixed_samples = GpuCompat::NeedsMixedSamplesInfo(
        state_route, static_cast<u32>(sdata.multisampling.rasterizationSamples),
        color_sample_bits.data(), key.num_color_attachments, has_depth_stencil,
        static_cast<u32>(depth_samples));
    const vk::AttachmentSampleCountInfoAMD mixed_samples = {
        .colorAttachmentCount = key.num_color_attachments,
        .pColorAttachmentSamples = color_samples.data(),
        .depthStencilAttachmentSamples = depth_samples,
    };

    const vk::PipelineRenderingCreateInfo pipeline_rendering_ci = {
        .pNext = attach_mixed_samples ? &mixed_samples : nullptr,
        .colorAttachmentCount = key.num_color_attachments,
        .pColorAttachmentFormats = color_formats.data(),
        .depthAttachmentFormat = key.z_format != AmdGpu::DepthBuffer::ZFormat::Invalid
                                     ? depth_format
                                     : vk::Format::eUndefined,
        .stencilAttachmentFormat = key.stencil_format != AmdGpu::DepthBuffer::StencilFormat::Invalid
                                       ? depth_format
                                       : vk::Format::eUndefined,
    };

    std::array<vk::PipelineColorBlendAttachmentState, AmdGpu::NUM_COLOR_BUFFERS> attachments;
    // dcp: GNM scales MIN/MAX operands, Vulkan does not (vk_blend_rewrite.h). A self-scaled
    // MIN/MAX is drawn twice: native, then this pipeline squares the destination.
    std::array<vk::PipelineColorBlendAttachmentState, AmdGpu::NUM_COLOR_BUFFERS> square_attachments;
    bool needs_square_pass = false;
    for (u32 i = 0; i < key.num_color_attachments; i++) {
        const auto& control = key.blend_controls[i];
        const auto target_format = key.color_buffers[i].num_format;
        BlendEquation color_equation{control.color_src_factor, control.color_func,
                                     control.color_dst_factor};
        BlendEquation alpha_equation{
            control.separate_alpha_blend ? control.alpha_src_factor : control.color_src_factor,
            control.separate_alpha_blend ? control.alpha_func : control.color_func,
            control.separate_alpha_blend ? control.alpha_dst_factor : control.color_dst_factor};
        const auto color_rewrite =
            RewriteScaledMinMaxBlend(color_equation, target_format, BlendChannel::Color);
        const auto alpha_rewrite =
            RewriteScaledMinMaxBlend(alpha_equation, target_format, BlendChannel::Alpha);
        const bool writes_color = bool(key.write_masks[i] & (vk::ColorComponentFlagBits::eR |
                                                             vk::ColorComponentFlagBits::eG |
                                                             vk::ColorComponentFlagBits::eB));
        const bool writes_alpha = bool(key.write_masks[i] & vk::ColorComponentFlagBits::eA);
        if (control.enable &&
            ((writes_color && color_rewrite == BlendRewriteResult::Unsupported) ||
             (writes_alpha && alpha_rewrite == BlendRewriteResult::Unsupported))) {
            LOG_WARNING(Render_Vulkan,
                        "Scaled MIN/MAX blend on attachment {} has no Vulkan equivalent "
                        "(format {}, color {}/{}/{}, alpha {}/{}/{})",
                        i, u32(target_format), u32(color_equation.src_factor),
                        u32(color_equation.function), u32(color_equation.dst_factor),
                        u32(alpha_equation.src_factor), u32(alpha_equation.function),
                        u32(alpha_equation.dst_factor));
        }
        const bool square_color =
            control.enable && writes_color && color_rewrite == BlendRewriteResult::Squared;
        const bool square_alpha =
            control.enable && writes_alpha && alpha_rewrite == BlendRewriteResult::Squared;
        needs_square_pass |= square_color || square_alpha;

        const auto src_color = LiverpoolToVK::BlendFactor(color_equation.src_factor);
        const auto dst_color = LiverpoolToVK::BlendFactor(color_equation.dst_factor);

        attachments[i] = vk::PipelineColorBlendAttachmentState{
            .blendEnable = control.enable,
            .srcColorBlendFactor = src_color,
            .dstColorBlendFactor = dst_color,
            .colorBlendOp = LiverpoolToVK::BlendOp(color_equation.function),
            .srcAlphaBlendFactor = LiverpoolToVK::BlendFactor(alpha_equation.src_factor),
            .dstAlphaBlendFactor = LiverpoolToVK::BlendFactor(alpha_equation.dst_factor),
            .alphaBlendOp = LiverpoolToVK::BlendOp(alpha_equation.function),
            .colorWriteMask =
                state_route.dynamic_color_write_mask
                    ? vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
                    : key.write_masks[i],
        };
        square_attachments[i] = vk::PipelineColorBlendAttachmentState{
            .blendEnable = true,
            .srcColorBlendFactor = vk::BlendFactor::eZero,
            .dstColorBlendFactor = square_color ? vk::BlendFactor::eDstColor : vk::BlendFactor::eOne,
            .colorBlendOp = vk::BlendOp::eAdd,
            .srcAlphaBlendFactor = vk::BlendFactor::eZero,
            .dstAlphaBlendFactor = square_alpha ? vk::BlendFactor::eDstAlpha : vk::BlendFactor::eOne,
            .alphaBlendOp = vk::BlendOp::eAdd,
            .colorWriteMask = attachments[i].colorWriteMask,
        };

        // On GCN GPU there is an additional mask which allows to control color components exported
        // from a pixel shader. A situation possible, when the game may mask out the alpha channel,
        // while it is still need to be used in blending ops. For such cases, HW will default alpha
        // to 1 and perform the blending, while shader normally outputs 0 in the last component.
        // Unfortunatelly, Vulkan doesn't provide any control on blend inputs, so below we detecting
        // such cases and override alpha value in order to emulate HW behaviour.
        const auto has_alpha_masked_out =
            (key.cb_shader_mask.GetMask(i) & AmdGpu::ColorBufferMask::ComponentA) == 0;
        const auto has_src_alpha_in_src_blend = src_color == vk::BlendFactor::eSrcAlpha ||
                                                src_color == vk::BlendFactor::eOneMinusSrcAlpha;
        const auto has_src_alpha_in_dst_blend = dst_color == vk::BlendFactor::eSrcAlpha ||
                                                dst_color == vk::BlendFactor::eOneMinusSrcAlpha;
        if (has_alpha_masked_out && has_src_alpha_in_src_blend) {
            attachments[i].srcColorBlendFactor = src_color == vk::BlendFactor::eSrcAlpha
                                                     ? vk::BlendFactor::eOne
                                                     : vk::BlendFactor::eZero; // 1-A
        }
        if (has_alpha_masked_out && has_src_alpha_in_dst_blend) {
            attachments[i].dstColorBlendFactor = dst_color == vk::BlendFactor::eSrcAlpha
                                                     ? vk::BlendFactor::eOne
                                                     : vk::BlendFactor::eZero; // 1-A
        }
    }

    const vk::PipelineColorBlendStateCreateInfo color_blending = {
        .logicOpEnable =
            instance.IsLogicOpSupported() && key.logic_op != AmdGpu::ColorControl::LogicOp::Copy,
        .logicOp = LiverpoolToVK::LogicOp(key.logic_op),
        .attachmentCount = key.num_color_attachments,
        .pAttachments = attachments.data(),
        .blendConstants = std::array{1.0f, 1.0f, 1.0f, 1.0f},
    };

    const auto make_stencil_op = [](const GraphicsPipelineKey::StaticStencilOps& s) {
        return vk::StencilOpState{
            .failOp = static_cast<vk::StencilOp>(s.fail_op),
            .passOp = static_cast<vk::StencilOp>(s.pass_op),
            .depthFailOp = static_cast<vk::StencilOp>(s.depth_fail_op),
            .compareOp = static_cast<vk::CompareOp>(s.compare_op),
        };
    };
    const vk::PipelineDepthStencilStateCreateInfo depth_stencil_info =
        eds1 ? vk::PipelineDepthStencilStateCreateInfo{}
             : vk::PipelineDepthStencilStateCreateInfo{
                   .depthTestEnable = bool(key.static_state.depth_test_enable),
                   .depthWriteEnable = bool(key.static_state.depth_write_enable),
                   .depthCompareOp = static_cast<vk::CompareOp>(key.static_state.depth_compare_op),
                   .depthBoundsTestEnable = state_route.dynamic_depth_bounds &&
                                            bool(key.static_state.depth_bounds_test_enable),
                   .stencilTestEnable = bool(key.static_state.stencil_test_enable),
                   .front = make_stencil_op(key.static_state.front_stencil),
                   .back = make_stencil_op(key.static_state.back_stencil),
               };

    const vk::GraphicsPipelineCreateInfo pipeline_info = {
        .pNext = &pipeline_rendering_ci,
        .stageCount = static_cast<u32>(shader_stages.size()),
        .pStages = shader_stages.data(),
        .pVertexInputState = !state_route.dynamic_vertex_input ? &vertex_input_info : nullptr,
        .pInputAssemblyState = &input_assembly,
        .pTessellationState = &tessellation_state,
        .pViewportState = &viewport_info,
        .pRasterizationState = &raster_chain.get(),
        .pMultisampleState = &sdata.multisampling,
        .pDepthStencilState =
            (state_route.static_depth_stencil_state || !eds1) ? &depth_stencil_info : nullptr,
        .pColorBlendState = &color_blending,
        .pDynamicState = &dynamic_info,
        .layout = *pipeline_layout,
    };

    const auto binary_directory = Storage::DataBase::Folder() / "pipeline-binaries";
    const auto create = [&](const vk::GraphicsPipelineCreateInfo& info, std::string_view pass) {
        auto [result, pipe] =
            CreateCachedGraphicsPipeline(device, pipeline_cache, info, key,
                                         instance.GetPipelineBinaryGlobalKey(), binary_directory);
        if (result == vk::Result::eSuccess) {
            return std::move(pipe);
        }
        const auto hash = std::hash<GraphicsPipelineKey>{}(key);
        LOG_WARNING(Render_Vulkan,
                    "Pipeline {}: {:#x}{} failed with {}, retrying without the pipeline cache "
                    "({}; {})",
                    preloading ? "warm-up" : "creation", hash, pass, vk::to_string(result),
                    debug_str, DescribeKey(key, color_formats, pipeline_rendering_ci));
        auto [clean_result, clean] = device.createGraphicsPipelineUnique(nullptr, info);
        if (clean_result == vk::Result::eSuccess) {
            LOG_WARNING(Render_Vulkan, "Pipeline {:#x}{}: clean retry succeeded", hash, pass);
            return std::move(clean);
        }
        throw PipelineCreationFailed{clean_result,
                                     fmt::format("pipeline {:#x}{} ({}): clean creation failed: {}",
                                                 hash, pass, debug_str,
                                                 vk::to_string(clean_result))};
    };
    const auto driver_started = Clock::now();
    DCP_GPU_MILESTONE("first graphics pipeline sent to the driver");
    pipeline = create(pipeline_info, "");
    DCP_GPU_MILESTONE("first graphics pipeline created");
    SetObjectName(device, *pipeline, "Graphics Pipeline {}", debug_str);

    if (needs_square_pass) {
        auto square_blending = color_blending;
        square_blending.logicOpEnable = false;
        square_blending.pAttachments = square_attachments.data();
        auto square_info = pipeline_info;
        square_info.pColorBlendState = &square_blending;
        square_pipeline = create(square_info, " squaring pass");
        SetObjectName(device, *square_pipeline, "Graphics Pipeline {} squaring pass", debug_str);
    }
    const u64 driver_ns = NsSince(driver_started);
    mask_vertex_attributes = sdata.vertex_attributes;
    mask_vertex_bindings = sdata.vertex_bindings;
    mask_vertex_divisors = sdata.divisors;
    mask_has_vertex_bindings = !sdata.vertex_bindings.empty();
    const u64 total_ns = NsSince(started);
    g_dcp_pipeline_total_ns += total_ns;
    ++g_dcp_pipelines_built;
    PixelDiag::CountPipelineCreated();
    DcpPresent::RecordPipelineStall("pipeline_create", static_cast<std::int64_t>(total_ns / 1000000),
                                    static_cast<std::int64_t>(driver_ns / 1000000),
                                    attach_mixed_samples, preloading);
}

GraphicsPipeline::~GraphicsPipeline() {
    if (mask_pipeline) {
        instance.GetDevice().destroyPipeline(mask_pipeline);
    }
}

template <typename Attribute, typename Binding>
void GraphicsPipeline::GetVertexInputs(
    VertexInputs<Attribute>& attributes, VertexInputs<Binding>& bindings,
    VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT>& divisors,
    VertexInputs<AmdGpu::Buffer>& guest_buffers, u32 step_rate_0, u32 step_rate_1) const {
    using InstanceIdType = Shader::Gcn::VertexAttribute::InstanceIdType;
    if (!fetch_shader || fetch_shader->attributes.empty()) {
        return;
    }
    const auto& vs_info = GetStage(Shader::SwStage::Vertex);
    for (const auto& attrib : fetch_shader->attributes) {
        const auto step_rate = attrib.GetStepRate();
        const auto buffer = attrib.GetSharp(vs_info);
        attributes.push_back(Attribute{
            .location = attrib.semantic,
            .binding = attrib.semantic,
            .format = LiverpoolToVK::SurfaceFormat(buffer.GetDataFmt(), buffer.GetNumberFmt()),
            .offset = 0,
        });
        bindings.push_back(Binding{
            .binding = attrib.semantic,
            .stride = buffer.GetStride(),
            .inputRate = step_rate == InstanceIdType::None ? vk::VertexInputRate::eVertex
                                                           : vk::VertexInputRate::eInstance,
        });
        const u32 divisor = step_rate == InstanceIdType::OverStepRate0
                                ? step_rate_0
                                : (step_rate == InstanceIdType::OverStepRate1 ? step_rate_1 : 1);
        if constexpr (std::is_same_v<Binding, vk::VertexInputBindingDescription2EXT>) {
            bindings.back().divisor = divisor;
        } else if (step_rate != InstanceIdType::None) {
            if (instance.IsVertexAttributeDivisorSupported()) {
                divisors.push_back(vk::VertexInputBindingDivisorDescriptionEXT{
                    .binding = attrib.semantic,
                    .divisor = divisor,
                });
            } else if (divisor == 0) {
                // Core Vulkan 1.0 eInstance reads element 0 for all instances when stride is 0.
                bindings.back().stride = 0;
            } else if (divisor != 1) {
                LOG_ERROR(Render_Vulkan,
                          "Vertex attribute divisor {} reached static vertex input without "
                          "VK_EXT_vertex_attribute_divisor",
                          divisor);
            }
        }
        guest_buffers.emplace_back(buffer);
    }
}

// Declare templated GetVertexInputs for necessary types.
template void GraphicsPipeline::GetVertexInputs(
    VertexInputs<vk::VertexInputAttributeDescription>& attributes,
    VertexInputs<vk::VertexInputBindingDescription>& bindings,
    VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT>& divisors,
    VertexInputs<AmdGpu::Buffer>& guest_buffers, u32 step_rate_0, u32 step_rate_1) const;
template void GraphicsPipeline::GetVertexInputs(
    VertexInputs<vk::VertexInputAttributeDescription2EXT>& attributes,
    VertexInputs<vk::VertexInputBindingDescription2EXT>& bindings,
    VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT>& divisors,
    VertexInputs<AmdGpu::Buffer>& guest_buffers, u32 step_rate_0, u32 step_rate_1) const;

vk::Pipeline GraphicsPipeline::HighlightMaskPipeline() const {
    std::scoped_lock lock{mask_pipeline_mutex};
    if (mask_pipeline || mask_pipeline_failed) {
        return mask_pipeline;
    }
    if (!CreateHighlightMaskPipeline()) {
        mask_pipeline_failed = true;
    }
    return mask_pipeline;
}

bool GraphicsPipeline::CreateHighlightMaskPipeline() const {
    const vk::Device device = instance.GetDevice();
    const auto state_route = GpuCompat::ChoosePipelineState(instance.GetGpuCapabilities());
    const bool is_rect_list = key.prim_type == AmdGpu::PrimitiveType::RectList;
    const bool is_quad_list = key.prim_type == AmdGpu::PrimitiveType::QuadList &&
                              !key.quad_list_geometry && !key.quad_list_triangles;

    const bool eds1 = instance.IsExtendedDynamicStateSupported();
    const bool eds2 = instance.IsExtendedDynamicState2Supported();
    const bool divisor_ext = instance.IsVertexAttributeDivisorSupported();

    const vk::PipelineVertexInputDivisorStateCreateInfo divisor_state = {
        .vertexBindingDivisorCount = static_cast<u32>(mask_vertex_divisors.size()),
        .pVertexBindingDivisors = mask_vertex_divisors.data(),
    };
    const vk::PipelineVertexInputStateCreateInfo vertex_input_info = {
        .pNext = (!divisor_ext || mask_vertex_divisors.empty()) ? nullptr : &divisor_state,
        .vertexBindingDescriptionCount = static_cast<u32>(mask_vertex_bindings.size()),
        .pVertexBindingDescriptions = mask_vertex_bindings.data(),
        .vertexAttributeDescriptionCount = static_cast<u32>(mask_vertex_attributes.size()),
        .pVertexAttributeDescriptions = mask_vertex_attributes.data(),
    };
    const vk::PipelineInputAssemblyStateCreateInfo input_assembly = {
        .topology = PipelineTopology(key),
        .primitiveRestartEnable = !eds2 && bool(key.static_state.primitive_restart_enable),
    };
    const vk::PipelineTessellationStateCreateInfo tessellation_state = {
        .patchControlPoints = is_rect_list ? 3U : (is_quad_list ? 4U : key.patch_control_points),
    };

    vk::StructureChain raster_chain = {
        vk::PipelineRasterizationStateCreateInfo{
            .depthClampEnable = key.depth_clamp_enable &&
                                (!key.depth_clip_enable || instance.IsDepthClipEnableSupported()),
            .rasterizerDiscardEnable = !eds2 && bool(key.static_state.rasterizer_discard_enable),
            .polygonMode = LiverpoolToVK::PolygonMode(key.polygon_mode),
            .cullMode = eds1 ? vk::CullModeFlags{} : vk::CullModeFlags{key.static_state.cull_mode},
            .frontFace = eds1 ? vk::FrontFace::eCounterClockwise
                              : static_cast<vk::FrontFace>(key.static_state.front_face),
            .depthBiasEnable = !eds2 && bool(key.static_state.depth_bias_enable),
            .lineWidth = 1.0f,
        },
        vk::PipelineRasterizationProvokingVertexStateCreateInfoEXT{
            .provokingVertexMode = key.provoking_vtx_last == AmdGpu::ProvokingVtxLast::First
                                       ? vk::ProvokingVertexModeEXT::eFirstVertex
                                       : vk::ProvokingVertexModeEXT::eLastVertex,
        },
        vk::PipelineRasterizationDepthClipStateCreateInfoEXT{
            .depthClipEnable = key.depth_clip_enable,
        },
    };
    if (!state_route.provoking_vertex_state) {
        raster_chain.unlink<vk::PipelineRasterizationProvokingVertexStateCreateInfoEXT>();
    }
    if (!instance.IsDepthClipEnableSupported()) {
        raster_chain.unlink<vk::PipelineRasterizationDepthClipStateCreateInfoEXT>();
    }

    const vk::PipelineViewportDepthClipControlCreateInfoEXT clip_control = {
        .negativeOneToOne = key.clip_space == AmdGpu::ClipSpace::MinusWToW,
    };
    const u32 static_vp_count = eds1 ? 0u : std::max<u32>(1u, key.static_state.viewport_count);
    const vk::PipelineViewportStateCreateInfo viewport_info = {
        .pNext = instance.IsDepthClipControlSupported() ? &clip_control : nullptr,
        .viewportCount = static_vp_count,
        .scissorCount = static_vp_count,
    };

    boost::container::static_vector<vk::DynamicState, 32> dynamic_states = {
        vk::DynamicState::eBlendConstants,     vk::DynamicState::eDepthBias,
        vk::DynamicState::eStencilReference,   vk::DynamicState::eStencilCompareMask,
        vk::DynamicState::eStencilWriteMask,   vk::DynamicState::eLineWidth,
    };
    if (eds1) {
        dynamic_states.push_back(vk::DynamicState::eViewportWithCount);
        dynamic_states.push_back(vk::DynamicState::eScissorWithCount);
        dynamic_states.push_back(vk::DynamicState::eDepthTestEnable);
        dynamic_states.push_back(vk::DynamicState::eDepthWriteEnable);
        dynamic_states.push_back(vk::DynamicState::eDepthCompareOp);
        dynamic_states.push_back(vk::DynamicState::eStencilTestEnable);
        dynamic_states.push_back(vk::DynamicState::eStencilOp);
        dynamic_states.push_back(vk::DynamicState::eCullMode);
        dynamic_states.push_back(vk::DynamicState::eFrontFace);
    } else {
        dynamic_states.push_back(vk::DynamicState::eViewport);
        dynamic_states.push_back(vk::DynamicState::eScissor);
    }
    if (eds2) {
        dynamic_states.push_back(vk::DynamicState::eDepthBiasEnable);
        dynamic_states.push_back(vk::DynamicState::eRasterizerDiscardEnable);
        dynamic_states.push_back(vk::DynamicState::ePrimitiveRestartEnable);
    }
    if (state_route.dynamic_depth_bounds) {
        if (eds1) {
            dynamic_states.push_back(vk::DynamicState::eDepthBoundsTestEnable);
        }
        dynamic_states.push_back(vk::DynamicState::eDepthBounds);
    }
    if (state_route.dynamic_color_write_mask) {
        dynamic_states.push_back(vk::DynamicState::eColorWriteMaskEXT);
    }
    if (state_route.dynamic_vertex_input) {
        dynamic_states.push_back(vk::DynamicState::eVertexInputEXT);
    } else if (eds1 && mask_has_vertex_bindings) {
        dynamic_states.push_back(vk::DynamicState::eVertexInputBindingStride);
    }
    const vk::PipelineDynamicStateCreateInfo dynamic_info = {
        .dynamicStateCount = static_cast<u32>(dynamic_states.size()),
        .pDynamicStates = dynamic_states.data(),
    };

    boost::container::static_vector<vk::PipelineShaderStageCreateInfo, MaxShaderStages>
        shader_stages;
    const auto add_stage = [&](vk::ShaderStageFlagBits stage, vk::ShaderModule module) {
        if (module) {
            shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
                .stage = stage,
                .module = module,
                .pName = "main",
            });
        }
    };
    add_stage(vk::ShaderStageFlagBits::eVertex, shader_modules[u32(Shader::SwStage::Vertex)]);
    add_stage(vk::ShaderStageFlagBits::eGeometry, shader_modules[u32(Shader::SwStage::Geometry)]
                                                      ? shader_modules[u32(Shader::SwStage::Geometry)]
                                                      : mask_geometry_module);
    add_stage(vk::ShaderStageFlagBits::eTessellationControl,
              shader_modules[u32(Shader::SwStage::TessellationControl)]
                  ? shader_modules[u32(Shader::SwStage::TessellationControl)]
                  : mask_tcs_module);
    add_stage(vk::ShaderStageFlagBits::eTessellationEvaluation,
              shader_modules[u32(Shader::SwStage::TessellationEval)]
                  ? shader_modules[u32(Shader::SwStage::TessellationEval)]
                  : mask_tes_module);
    add_stage(vk::ShaderStageFlagBits::eFragment,
              shader_modules[u32(Shader::SwStage::Fragment)]
                  ? shader_modules[u32(Shader::SwStage::Fragment)]
                  : mask_fragment_module);
    if (shader_stages.empty()) {
        return false;
    }

    const vk::PipelineShaderStageRequiredSubgroupSizeCreateInfo subgroup_size_ci = {
        .requiredSubgroupSize = 64,
    };
    for (auto& stage : shader_stages) {
        stage.pNext = instance.IsSubgroupSize64Supported() ? &subgroup_size_ci : nullptr;
    }

    constexpr vk::Format mask_color_format = vk::Format::eR8G8B8A8Unorm;
    const auto depth_format =
        HighlightMaskUsesDepth()
            ? instance.GetSupportedFormat(LiverpoolToVK::DepthFormat(key.z_format, key.stencil_format),
                                          vk::FormatFeatureFlagBits2::eDepthStencilAttachment)
            : vk::Format::eUndefined;
    const vk::PipelineRenderingCreateInfo pipeline_rendering_ci = {
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &mask_color_format,
        .depthAttachmentFormat = depth_format,
    };

    const vk::PipelineColorBlendAttachmentState attachment{
        .blendEnable = true,
        .srcColorBlendFactor = vk::BlendFactor::eOne,
        .dstColorBlendFactor = vk::BlendFactor::eOne,
        .colorBlendOp = vk::BlendOp::eMax,
        .srcAlphaBlendFactor = vk::BlendFactor::eOne,
        .dstAlphaBlendFactor = vk::BlendFactor::eOne,
        .alphaBlendOp = vk::BlendOp::eMax,
        .colorWriteMask = vk::ColorComponentFlagBits::eA,
    };
    const vk::PipelineColorBlendStateCreateInfo color_blending = {
        .attachmentCount = 1,
        .pAttachments = &attachment,
    };
    const vk::PipelineDepthStencilStateCreateInfo depth_stencil_info =
        eds1 ? vk::PipelineDepthStencilStateCreateInfo{}
             : vk::PipelineDepthStencilStateCreateInfo{
                   .depthTestEnable = HighlightMaskUsesDepth() &&
                                      bool(key.static_state.depth_test_enable),
                   .depthWriteEnable = false,
                   .depthCompareOp = static_cast<vk::CompareOp>(key.static_state.depth_compare_op),
                   .depthBoundsTestEnable = state_route.dynamic_depth_bounds &&
                                            bool(key.static_state.depth_bounds_test_enable),
                   .stencilTestEnable = false,
               };
    const vk::PipelineMultisampleStateCreateInfo multisampling = {
        .rasterizationSamples = vk::SampleCountFlagBits::e1,
    };
    const vk::GraphicsPipelineCreateInfo pipeline_info = {
        .pNext = &pipeline_rendering_ci,
        .stageCount = static_cast<u32>(shader_stages.size()),
        .pStages = shader_stages.data(),
        .pVertexInputState = !state_route.dynamic_vertex_input ? &vertex_input_info : nullptr,
        .pInputAssemblyState = &input_assembly,
        .pTessellationState = &tessellation_state,
        .pViewportState = &viewport_info,
        .pRasterizationState = &raster_chain.get(),
        .pMultisampleState = &multisampling,
        .pDepthStencilState =
            (state_route.static_depth_stencil_state || !eds1) ? &depth_stencil_info : nullptr,
        .pColorBlendState = &color_blending,
        .pDynamicState = &dynamic_info,
        .layout = GetLayout(),
    };
    auto [result, pipeline] = device.createGraphicsPipelineUnique(nullptr, pipeline_info);
    if (result != vk::Result::eSuccess) {
        LOG_WARNING(Render_Vulkan, "Character Highlight mask pipeline creation failed: {}",
                    vk::to_string(result));
        return false;
    }
    mask_pipeline = pipeline.release();
    SetObjectName(device, mask_pipeline, "Character Highlight mask {}", GetDebugString());
    return true;
}

void GraphicsPipeline::BuildDescSetLayout(bool preloading) {
    boost::container::small_vector<vk::DescriptorSetLayoutBinding, 32> bindings;
    u32 binding{};

    for (const auto* stage : stages) {
        if (!stage) {
            continue;
        }
        const auto stage_bit = LogicalStageToStageBit[u32(stage->sw_stage)];
        for (const auto& buffer : stage->buffers) {
            const auto sharp =
                preloading ? AmdGpu::Buffer{}
                           : buffer.GetSharp(*stage); // See for the comment in compute PL creation
            bindings.push_back({
                .binding = binding++,
                .descriptorType = vk::DescriptorType::eStorageBuffer,
                .descriptorCount = 1,
                .stageFlags = stage_bit,
            });
        }
        for (const auto& image : stage->images) {
            // Preloading runs on warm-up threads while the GPU thread rewrites this stage's user
            // data; preloadable stages have no per-mip bindings (IsPreloadable).
            const u32 num_bindings = preloading ? 1 : image.NumBindings(*stage);
            bindings.push_back({
                .binding = binding,
                .descriptorType = image.is_written ? vk::DescriptorType::eStorageImage
                                                   : vk::DescriptorType::eSampledImage,
                .descriptorCount = num_bindings,
                .stageFlags = stage_bit,
            });
            binding += num_bindings;
        }
        for (const auto& sampler : stage->samplers) {
            bindings.push_back({
                .binding = binding++,
                .descriptorType = vk::DescriptorType::eSampler,
                .descriptorCount = 1,
                .stageFlags = stage_bit,
            });
        }
    }
    uses_push_descriptors = binding < instance.MaxPushDescriptors();
    const auto flags = uses_push_descriptors
                           ? vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR
                           : vk::DescriptorSetLayoutCreateFlagBits{};
    const vk::DescriptorSetLayoutCreateInfo desc_layout_ci = {
        .flags = flags,
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    };
    auto [layout_result, layout] =
        instance.GetDevice().createDescriptorSetLayoutUnique(desc_layout_ci);
    ASSERT_MSG(layout_result == vk::Result::eSuccess,
               "Failed to create graphics descriptor set layout: {}", vk::to_string(layout_result));
    desc_layout = std::move(layout);
}

} // namespace Vulkan
