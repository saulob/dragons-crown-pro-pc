// SPDX-License-Identifier: GPL-2.0-or-later
// The Vulkan calls of each vertex input mode, shared by the renderer and its GPU tests.
#pragma once

#include <optional>
#include <span>

#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_vertex_input_route.h"

namespace Vulkan::VertexInputRoute {

/// The vertex input state a pipeline leaves to the command buffer.
inline std::optional<vk::DynamicState> PipelineDynamicState(Mode mode, bool has_bindings) {
    if (mode == Mode::Dynamic) {
        return vk::DynamicState::eVertexInputEXT;
    }
    if (mode == Mode::DynamicStrides && has_bindings) {
        return vk::DynamicState::eVertexInputBindingStride;
    }
    return std::nullopt;
}

inline void SetLayout(vk::CommandBuffer cmdbuf, std::span<const vk::VertexInputBindingDescription2EXT> bindings,
                      std::span<const vk::VertexInputAttributeDescription2EXT> attributes) {
    cmdbuf.setVertexInputEXT(bindings, attributes);
}

/// `sizes` and `strides` are only read with Mode::DynamicStrides.
struct Streams {
    std::span<const vk::Buffer> buffers;
    std::span<const vk::DeviceSize> offsets;
    std::span<const vk::DeviceSize> sizes;
    std::span<const vk::DeviceSize> strides;
};

inline void BindStreams(vk::CommandBuffer cmdbuf, Mode mode, const Streams& streams) {
    const auto count = static_cast<std::uint32_t>(streams.buffers.size());
    if (mode == Mode::DynamicStrides) {
        cmdbuf.bindVertexBuffers2(0, count, streams.buffers.data(), streams.offsets.data(), streams.sizes.data(),
                                  streams.strides.data());
    } else {
        cmdbuf.bindVertexBuffers(0, count, streams.buffers.data(), streams.offsets.data());
    }
}

} // namespace Vulkan::VertexInputRoute
