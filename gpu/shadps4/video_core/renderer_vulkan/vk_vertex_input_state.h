// SPDX-License-Identifier: GPL-2.0-or-later
// What a pipeline holds of its vertex input: the key, the descriptions and the checks before one is reused.
#pragma once

#include <optional>
#include <type_traits>

#include "common/logging/log.h"
#include "shader_recompiler/frontend/fetch_shader.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_vertex_input_route.h"

namespace Vulkan::VertexInputRoute {

struct StepRates {
    u32 rate_0{};
    u32 rate_1{};
};

/// Adds the attribute and binding of one fetch shader input.
template <typename Attribute, typename Binding>
void AppendInput(const Shader::Gcn::VertexAttribute& attrib, vk::Format format, u32 stride, const StepRates& rates,
                 bool divisor_supported, VertexInputs<Attribute>& attributes, VertexInputs<Binding>& bindings,
                 VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT>& divisors) {
    using InstanceIdType = Shader::Gcn::VertexAttribute::InstanceIdType;
    const auto step_rate = attrib.GetStepRate();
    attributes.push_back(Attribute{
        .location = attrib.semantic,
        .binding = attrib.semantic,
        .format = format,
        .offset = 0,
    });
    bindings.push_back(Binding{
        .binding = attrib.semantic,
        .stride = stride,
        .inputRate = step_rate == InstanceIdType::None ? vk::VertexInputRate::eVertex : vk::VertexInputRate::eInstance,
    });
    const u32 divisor = step_rate == InstanceIdType::OverStepRate0   ? rates.rate_0
                        : step_rate == InstanceIdType::OverStepRate1 ? rates.rate_1
                                                                     : 1;
    if constexpr (std::is_same_v<Binding, vk::VertexInputBindingDescription2EXT>) {
        bindings.back().divisor = divisor;
    } else if (step_rate != InstanceIdType::None) {
        if (divisor_supported) {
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
}

/// The stride set with a stream in Mode::DynamicStrides, where it replaces the one AppendInput wrote.
inline u32 StreamStride(const vk::VertexInputBindingDescription2EXT& binding, u32 stride, bool divisor_supported) {
    const bool first_element_only =
        !divisor_supported && binding.inputRate == vk::VertexInputRate::eInstance && binding.divisor == 0;
    return first_element_only ? 0 : stride;
}

/// Writes the vertex formats and strides the mode keeps in the pipeline. False when a draw preparation worker read a
/// format the guest is still writing.
bool WriteKey(const Shader::Gcn::FetchShaderData& fetch, const Shader::Info& vs, Mode mode, bool worker,
              GraphicsPipelineKey& key);

/// Whether the V#s in guest memory still give the formats and strides of `key`.
bool MatchesKey(const std::optional<const Shader::Gcn::FetchShaderData>& fetch, const Shader::Info& vs, Mode mode,
                const GraphicsPipelineKey& key);

/// The fixed vertex input of a new pipeline, from the key it is stored under.
void DescribeFixedInputs(const std::optional<const Shader::Gcn::FetchShaderData>& fetch, const Shader::Info& vs,
                         Mode mode, const GraphicsPipelineKey& key, const StepRates& rates, bool divisor_supported,
                         GraphicsPipeline::SerializationSupport& sdata);

/// Whether a pipeline read from disk was written for this vertex input mode and its descriptions agree with its key.
bool StoredInputsFit(const std::optional<Shader::Gcn::FetchShaderData>& fetch, Mode mode,
                     const GraphicsPipelineKey& key, const GraphicsPipeline::SerializationSupport& sdata);

} // namespace Vulkan::VertexInputRoute
