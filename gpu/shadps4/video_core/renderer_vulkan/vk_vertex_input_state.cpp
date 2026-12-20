// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>

#include "common/assert.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_vertex_input_state.h"

namespace Vulkan::VertexInputRoute {

bool WriteKey(const Shader::Gcn::FetchShaderData& fetch, const Shader::Info& vs, Mode mode, bool worker,
              GraphicsPipelineKey& key) {
    if (mode == Mode::Dynamic) {
        return true;
    }
    ASSERT_MSG(fetch.attributes.size() <= MaxVertexBufferCount, "Vertex attribute binding count exceeded limit: {} > {}",
               fetch.attributes.size(), MaxVertexBufferCount);
    for (size_t i = 0; i < fetch.attributes.size(); ++i) {
        const auto buffer = fetch.attributes[i].GetSharp(vs);
        // A worker may read a V# the guest is still writing: the GPU thread resolves that draw.
        if (worker && buffer.GetDataFmt() != AmdGpu::DataFormat::FormatInvalid &&
            LiverpoolToVK::TrySurfaceFormat(buffer.GetDataFmt(), buffer.GetNumberFmt()) == vk::Format::eUndefined) {
            return false;
        }
        key.vertex_buffer_formats[i] = LiverpoolToVK::SurfaceFormat(buffer.GetDataFmt(), buffer.GetNumberFmt());
        if (mode == Mode::Fixed) {
            key.static_state.vertex_buffer_strides[i] = static_cast<u16>(buffer.GetStride());
        }
    }
    return true;
}

bool MatchesKey(const std::optional<const Shader::Gcn::FetchShaderData>& fetch, const Shader::Info& vs, Mode mode,
                const GraphicsPipelineKey& key) {
    if (mode == Mode::Dynamic || !fetch) {
        return true;
    }
    for (size_t i = 0; i < fetch->attributes.size(); ++i) {
        const auto buffer = fetch->attributes[i].GetSharp(vs);
        if (key.vertex_buffer_formats[i] !=
                LiverpoolToVK::TrySurfaceFormat(buffer.GetDataFmt(), buffer.GetNumberFmt()) ||
            (mode == Mode::Fixed && key.static_state.vertex_buffer_strides[i] != buffer.GetStride())) {
            return false;
        }
    }
    return true;
}

void DescribeFixedInputs(const std::optional<const Shader::Gcn::FetchShaderData>& fetch, const Shader::Info& vs,
                         Mode mode, const GraphicsPipelineKey& key, const StepRates& rates, bool divisor_supported,
                         GraphicsPipeline::SerializationSupport& sdata) {
    if (mode == Mode::Dynamic || !fetch) {
        return;
    }
    for (size_t i = 0; i < fetch->attributes.size(); ++i) {
        const auto& attrib = fetch->attributes[i];
        // Outside Mode::Fixed the stride is not keyed and the draw sets it again.
        const u32 stride =
            mode == Mode::Fixed ? key.static_state.vertex_buffer_strides[i] : attrib.GetSharp(vs).GetStride();
        AppendInput(attrib, key.vertex_buffer_formats[i], stride, rates, divisor_supported, sdata.vertex_attributes,
                    sdata.vertex_bindings, sdata.divisors);
    }
}

bool StoredInputsFit(const std::optional<Shader::Gcn::FetchShaderData>& fetch, Mode mode,
                     const GraphicsPipelineKey& key, const GraphicsPipeline::SerializationSupport& sdata) {
    const size_t inputs = mode == Mode::Dynamic || !fetch ? 0 : fetch->attributes.size();
    if (inputs > MaxVertexBufferCount || sdata.vertex_attributes.size() != inputs ||
        sdata.vertex_bindings.size() != inputs) {
        return false;
    }
    for (size_t i = 0; i < inputs; ++i) {
        const auto& attrib = fetch->attributes[i];
        const auto& attribute = sdata.vertex_attributes[i];
        const auto& binding = sdata.vertex_bindings[i];
        if (attribute.location != attrib.semantic || attribute.binding != attrib.semantic ||
            binding.binding != attrib.semantic || attribute.format != key.vertex_buffer_formats[i]) {
            return false;
        }
        // Without the divisor extension, a divisor of 0 is written as stride 0.
        if (mode == Mode::Fixed && binding.stride != key.static_state.vertex_buffer_strides[i] && binding.stride != 0) {
            return false;
        }
    }
    const auto unused_format = [](vk::Format format) { return format == vk::Format::eUndefined; };
    const auto unused_stride = [](u16 stride) { return stride == 0; };
    const size_t strides = mode == Mode::Fixed ? inputs : 0;
    return std::all_of(key.vertex_buffer_formats.begin() + inputs, key.vertex_buffer_formats.end(), unused_format) &&
           std::all_of(key.static_state.vertex_buffer_strides.begin() + strides,
                       key.static_state.vertex_buffer_strides.end(), unused_stride);
}

} // namespace Vulkan::VertexInputRoute
