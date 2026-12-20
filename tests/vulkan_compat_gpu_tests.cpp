// Headless Vulkan execution of the compatibility fallbacks on this machine's GPU (no window, no surface): each scenario
// caps the instance to its profile, installs the renderer's compatibility runtime and checks what the GPU wrote,
// including rect and quad lists drawn through the renderer's generated tessellation and geometry shaders.
// Validation layer errors fail a scenario when the layer is installed; no usable device reports SKIPPED.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_compat_device.h"

#include "shader_recompiler/backend/spirv/emit_spirv_bda.h"
#include "shader_recompiler/backend/spirv/emit_spirv_nan_safe.h"
#include "shader_recompiler/backend/spirv/emit_spirv_quad_rect.h"
#include "shader_recompiler/profile.h"
// The renderer's headers are built without -Wall; keep this file's own warnings on.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#include "shader_recompiler/runtime_info.h"
#pragma GCC diagnostic pop

#include "compat_fill_frag.h"
#include "compat_fill_vert.h"
#include "compat_patch_frag.h"
#include "compat_patch_vert.h"
#include "compat_quad_clip_frag.h"
#include "compat_quad_clip_vert.h"
#include "compat_quad_frag.h"
#include "compat_quad_vert.h"
#include "compat_store_comp.h"
#include "compat_vertex_overlay_vert.h"
#include "compat_vertex_sprite_vert.h"
#include "fault_buffer_process_comp.h"
#include "video_core/buffer_cache/fault_report.h"
#include "video_core/renderer_vulkan/vk_quad_list_route.h"
#include "video_core/renderer_vulkan/vk_vertex_input_emit.h"
#include "video_core/renderer_vulkan/vk_vertex_input_route.h"

VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE

void assert_fail_impl() {
    std::fflush(nullptr);
    std::abort();
}

[[noreturn]] void unreachable_impl() {
    std::fflush(nullptr);
    std::abort();
}

namespace {

using namespace VulkanCompat;

int g_checks = 0;
int g_failures = 0;
int g_validation_errors = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        ++g_checks;                                                      \
        if (!(cond)) {                                                   \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);          \
            ++g_failures;                                                \
        }                                                                \
    } while (0)

VKAPI_ATTR vk::Bool32 VKAPI_CALL OnValidation(vk::DebugUtilsMessageSeverityFlagBitsEXT severity,
                                              vk::DebugUtilsMessageTypeFlagsEXT,
                                              const vk::DebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (severity == vk::DebugUtilsMessageSeverityFlagBitsEXT::eError) {
        ++g_validation_errors;
        std::printf("VALIDATION: %s\n", data->pMessage ? data->pMessage : "");
    }
    return VK_FALSE;
}

struct Scenario {
    const char* name;
    Profile profile;
    Overrides overrides;
};

bool HasLayer(const char* name) {
    const auto [result, layers] = vk::enumerateInstanceLayerProperties();
    if (result != vk::Result::eSuccess) {
        return false;
    }
    for (const auto& layer : layers) {
        if (std::strcmp(layer.layerName, name) == 0) {
            return true;
        }
    }
    return false;
}

u32 FindMemory(vk::PhysicalDevice physical, u32 bits, vk::MemoryPropertyFlags flags) {
    const auto properties = physical.getMemoryProperties();
    for (u32 i = 0; i < properties.memoryTypeCount; ++i) {
        if ((bits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & flags) == flags) {
            return i;
        }
    }
    return ~0u;
}

struct Image {
    vk::Image image;
    vk::DeviceMemory memory;
    vk::ImageView view;
};

struct Buffer {
    vk::Buffer buffer;
    vk::DeviceMemory memory;
    void* mapped = nullptr;
};

constexpr u32 kBdaQueries = 4096;

class Gpu {
public:
    Gpu(vk::PhysicalDevice physical_, vk::Device device_, u32 family_)
        : physical{physical_}, device{device_}, queue{device_.getQueue(family_, 0)} {}

    Image MakeImage(vk::Format format, vk::ImageUsageFlags usage, vk::ImageAspectFlags aspect) {
        Image out;
        const vk::ImageCreateInfo info = {
            .imageType = vk::ImageType::e2D,
            .format = format,
            .extent = {kSize, kSize, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = vk::SampleCountFlagBits::e1,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = usage,
        };
        out.image = device.createImage(info).value;
        const auto requirements = device.getImageMemoryRequirements(out.image);
        out.memory = device
                         .allocateMemory({.allocationSize = requirements.size,
                                          .memoryTypeIndex = FindMemory(physical, requirements.memoryTypeBits,
                                                                        vk::MemoryPropertyFlagBits::eDeviceLocal)})
                         .value;
        CHECK(device.bindImageMemory(out.image, out.memory, 0) == vk::Result::eSuccess);
        out.view = device
                       .createImageView({.image = out.image,
                                         .viewType = vk::ImageViewType::e2D,
                                         .format = format,
                                         .subresourceRange = {aspect, 0, 1, 0, 1}})
                       .value;
        return out;
    }

    Buffer MakeBuffer(vk::DeviceSize size, vk::BufferUsageFlags usage) {
        Buffer out;
        out.buffer = device.createBuffer({.size = size, .usage = usage}).value;
        const auto requirements = device.getBufferMemoryRequirements(out.buffer);
        out.memory = device
                         .allocateMemory({.allocationSize = requirements.size,
                                          .memoryTypeIndex = FindMemory(physical, requirements.memoryTypeBits,
                                                                        vk::MemoryPropertyFlagBits::eHostVisible |
                                                                            vk::MemoryPropertyFlagBits::eHostCoherent)})
                         .value;
        CHECK(device.bindBufferMemory(out.buffer, out.memory, 0) == vk::Result::eSuccess);
        out.mapped = device.mapMemory(out.memory, 0, size).value;
        std::memset(out.mapped, 0, size);
        return out;
    }

    void Destroy(Image& image) {
        device.destroyImageView(image.view);
        device.destroyImage(image.image);
        device.freeMemory(image.memory);
    }

    void Destroy(Buffer& buffer) {
        device.unmapMemory(buffer.memory);
        device.destroyBuffer(buffer.buffer);
        device.freeMemory(buffer.memory);
    }

    vk::ShaderModule Module(std::span<const u32> code) {
        return device.createShaderModule({.codeSize = code.size_bytes(), .pCode = code.data()}).value;
    }

    static constexpr u32 kSize = 32;
    vk::PhysicalDevice physical;
    vk::Device device;
    vk::Queue queue;
};

void Barrier(vk::CommandBuffer cmd, vk::Image image, vk::ImageAspectFlags aspect, vk::ImageLayout from,
             vk::ImageLayout to, vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
             vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
    const vk::ImageMemoryBarrier2 barrier = {
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stage,
        .dstAccessMask = dst_access,
        .oldLayout = from,
        .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {aspect, 0, 1, 0, 1},
    };
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier});
}

/// Rendering through dynamic rendering calls (emulated or aliased), then a readback.
void TestRendering(Gpu& gpu, vk::CommandPool pool, vk::Semaphore timeline, u64& tick, vk::Format depth_format) {
    const vk::Device device = gpu.device;
    Image color = gpu.MakeImage(vk::Format::eR8G8B8A8Unorm,
                                vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc,
                                vk::ImageAspectFlagBits::eColor);
    Image depth = gpu.MakeImage(depth_format, vk::ImageUsageFlagBits::eDepthStencilAttachment,
                                vk::ImageAspectFlagBits::eDepth);
    Buffer readback = gpu.MakeBuffer(Gpu::kSize * Gpu::kSize * 4, vk::BufferUsageFlagBits::eTransferDst);

    const vk::PushConstantRange push{.stageFlags = vk::ShaderStageFlagBits::eFragment, .size = 16};
    const vk::PipelineLayout layout =
        device.createPipelineLayout({.pushConstantRangeCount = 1, .pPushConstantRanges = &push}).value;
    const vk::ShaderModule vert = gpu.Module(COMPAT_FILL_VERT);
    const vk::ShaderModule frag = gpu.Module(COMPAT_FILL_FRAG);
    const vk::PipelineShaderStageCreateInfo stages[] = {
        {.stage = vk::ShaderStageFlagBits::eVertex, .module = vert, .pName = "main"},
        {.stage = vk::ShaderStageFlagBits::eFragment, .module = frag, .pName = "main"},
    };
    const vk::PipelineVertexInputStateCreateInfo vertex_input{};
    const vk::PipelineInputAssemblyStateCreateInfo assembly{.topology = vk::PrimitiveTopology::eTriangleList};
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    const vk::PipelineRasterizationStateCreateInfo raster{.cullMode = vk::CullModeFlagBits::eNone, .lineWidth = 1.0f};
    const vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples = vk::SampleCountFlagBits::e1};
    const vk::PipelineDepthStencilStateCreateInfo depth_state{
        .depthTestEnable = true, .depthWriteEnable = true, .depthCompareOp = vk::CompareOp::eAlways};
    const vk::PipelineColorBlendAttachmentState blend{.colorWriteMask = vk::ColorComponentFlagBits::eR |
                                                                        vk::ColorComponentFlagBits::eG |
                                                                        vk::ColorComponentFlagBits::eB |
                                                                        vk::ColorComponentFlagBits::eA};
    const vk::PipelineColorBlendStateCreateInfo blending{.attachmentCount = 1, .pAttachments = &blend};
    const vk::DynamicState dynamic_states[] = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{.dynamicStateCount = 2, .pDynamicStates = dynamic_states};
    const vk::Format color_format = vk::Format::eR8G8B8A8Unorm;
    const vk::PipelineRenderingCreateInfo rendering_ci{
        .colorAttachmentCount = 1, .pColorAttachmentFormats = &color_format, .depthAttachmentFormat = depth_format};
    const vk::GraphicsPipelineCreateInfo pipeline_ci{
        .pNext = &rendering_ci,
        .stageCount = 2,
        .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &assembly,
        .pViewportState = &viewport,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_state,
        .pColorBlendState = &blending,
        .pDynamicState = &dynamic,
        .layout = layout,
    };
    const auto [pipeline_result, pipeline] = device.createGraphicsPipeline({}, pipeline_ci);
    CHECK(pipeline_result == vk::Result::eSuccess);

    const vk::CommandBuffer cmd =
        device.allocateCommandBuffers({.commandPool = pool, .commandBufferCount = 1}).value.front();
    CHECK(cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}) == vk::Result::eSuccess);
    Barrier(cmd, color.image, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eUndefined,
            vk::ImageLayout::eColorAttachmentOptimal, vk::PipelineStageFlagBits2::eNone, vk::AccessFlagBits2::eNone,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::AccessFlagBits2::eColorAttachmentWrite);
    Barrier(cmd, depth.image, vk::ImageAspectFlagBits::eDepth, vk::ImageLayout::eUndefined,
            vk::ImageLayout::eDepthAttachmentOptimal, vk::PipelineStageFlagBits2::eNone, vk::AccessFlagBits2::eNone,
            vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
            vk::AccessFlagBits2::eDepthStencilAttachmentWrite);

    const auto pass = [&](vk::AttachmentLoadOp load, vk::Rect2D scissor, const float (&rgba)[4]) {
        const vk::RenderingAttachmentInfo color_attachment{
            .imageView = color.view,
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = load,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = {.color = {.float32 = std::array<float, 4>{1.0f, 0.0f, 0.0f, 1.0f}}},
        };
        const vk::RenderingAttachmentInfo depth_attachment{
            .imageView = depth.view,
            .imageLayout = vk::ImageLayout::eDepthAttachmentOptimal,
            .loadOp = load,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = {.depthStencil = {.depth = 1.0f}},
        };
        cmd.beginRendering({.renderArea = {{0, 0}, {Gpu::kSize, Gpu::kSize}},
                            .layerCount = 1,
                            .colorAttachmentCount = 1,
                            .pColorAttachments = &color_attachment,
                            .pDepthAttachment = &depth_attachment});
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
        cmd.setViewport(0, vk::Viewport{0, 0, float(Gpu::kSize), float(Gpu::kSize), 0.0f, 1.0f});
        cmd.setScissor(0, scissor);
        cmd.pushConstants(layout, vk::ShaderStageFlagBits::eFragment, 0, 16, rgba);
        cmd.draw(3, 1, 0, 0);
        cmd.endRendering();
    };
    const u32 half = Gpu::kSize / 2;
    pass(vk::AttachmentLoadOp::eClear, {{0, 0}, {half, Gpu::kSize}}, {0.0f, 1.0f, 0.0f, 1.0f});
    // A barrier between the passes, as the renderer records one between render target changes.
    Barrier(cmd, color.image, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eColorAttachmentOptimal,
            vk::ImageLayout::eColorAttachmentOptimal, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eColorAttachmentRead);
    pass(vk::AttachmentLoadOp::eLoad, {{int(half), 0}, {half, half}}, {0.0f, 0.0f, 1.0f, 1.0f});
    Barrier(cmd, color.image, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eColorAttachmentOptimal,
            vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eCopy,
            vk::AccessFlagBits2::eTransferRead);
    cmd.copyImageToBuffer(color.image, vk::ImageLayout::eTransferSrcOptimal, readback.buffer,
                          vk::BufferImageCopy{.imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                                              .imageExtent = {Gpu::kSize, Gpu::kSize, 1}});
    const vk::MemoryBarrier2 to_host{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                     .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                     .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                     .dstAccessMask = vk::AccessFlagBits2::eHostRead};
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &to_host});
    CHECK(cmd.end() == vk::Result::eSuccess);

    ++tick;
    const vk::TimelineSemaphoreSubmitInfo timeline_info{.signalSemaphoreValueCount = 1, .pSignalSemaphoreValues = &tick};
    const vk::SubmitInfo submit{.pNext = &timeline_info,
                                .commandBufferCount = 1,
                                .pCommandBuffers = &cmd,
                                .signalSemaphoreCount = 1,
                                .pSignalSemaphores = &timeline};
    CHECK(gpu.queue.submit(submit) == vk::Result::eSuccess);
    const vk::SemaphoreWaitInfo wait{.semaphoreCount = 1, .pSemaphores = &timeline, .pValues = &tick};
    CHECK(device.waitSemaphores(wait, 5'000'000'000ull) == vk::Result::eSuccess);

    const auto* pixels = static_cast<const u8*>(readback.mapped);
    const auto pixel = [&](u32 x, u32 y) {
        const u8* p = pixels + (y * Gpu::kSize + x) * 4;
        return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | p[3];
    };
    CHECK(pixel(3, 20) == 0x00ff00ffu);  // first pass: drawn
    CHECK(pixel(28, 28) == 0xff0000ffu); // first pass: cleared, then loaded and kept
    CHECK(pixel(28, 3) == 0x0000ffffu);  // second pass: drawn over the loaded contents
    CHECK(pixel(3, 3) == 0x00ff00ffu);   // first pass kept through the second

    device.destroyPipeline(pipeline);
    device.destroyShaderModule(vert);
    device.destroyShaderModule(frag);
    device.destroyPipelineLayout(layout);
    device.freeCommandBuffers(pool, cmd);
    gpu.Destroy(color);
    gpu.Destroy(depth);
    gpu.Destroy(readback);
}

/// Rect and quad lists as the renderer draws them: patches completed by the generated tessellation shaders
/// (Issue #84). Both triangles of the quad must be rasterized, with each corner keeping its own vertex.
void TestRectQuadTessellation(Gpu& gpu, vk::CommandPool pool, vk::Semaphore timeline, u64& tick) {
    using Shader::Backend::SPIRV::AuxShaderType;
    using Shader::Backend::SPIRV::EmitAuxilaryTessShader;
    constexpr u32 kSpirv13 = 0x00010300;
    const vk::Device device = gpu.device;
    Shader::HwFragmentRuntimeInfo fs{};
    fs.num_inputs = 1;
    fs.inputs[0] = {.param_index = 0, .is_default = false, .is_flat = false, .default_value = 0};
    const auto quad_tcs = EmitAuxilaryTessShader(AuxShaderType::QuadListTCS, fs, kSpirv13);
    const auto rect_tcs = EmitAuxilaryTessShader(AuxShaderType::RectListTCS, fs, kSpirv13);
    const auto tes = EmitAuxilaryTessShader(AuxShaderType::PassthroughTES, fs, kSpirv13);

    Image color = gpu.MakeImage(vk::Format::eR8G8B8A8Unorm,
                                vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc,
                                vk::ImageAspectFlagBits::eColor);
    Buffer readback = gpu.MakeBuffer(Gpu::kSize * Gpu::kSize * 4, vk::BufferUsageFlagBits::eTransferDst);
    const vk::PushConstantRange push{.stageFlags = vk::ShaderStageFlagBits::eVertex, .size = 4};
    const vk::PipelineLayout layout =
        device.createPipelineLayout({.pushConstantRangeCount = 1, .pPushConstantRanges = &push}).value;
    const vk::ShaderModule vert = gpu.Module(COMPAT_PATCH_VERT);
    const vk::ShaderModule frag = gpu.Module(COMPAT_PATCH_FRAG);
    const vk::ShaderModule tes_module = gpu.Module(tes);
    const vk::ShaderModule tcs_modules[2] = {gpu.Module(quad_tcs), gpu.Module(rect_tcs)};

    for (u32 rect = 0; rect < 2; ++rect) {
        const vk::PipelineShaderStageCreateInfo stages[] = {
            {.stage = vk::ShaderStageFlagBits::eVertex, .module = vert, .pName = "main"},
            {.stage = vk::ShaderStageFlagBits::eTessellationControl, .module = tcs_modules[rect], .pName = "main"},
            {.stage = vk::ShaderStageFlagBits::eTessellationEvaluation, .module = tes_module, .pName = "main"},
            {.stage = vk::ShaderStageFlagBits::eFragment, .module = frag, .pName = "main"},
        };
        const vk::PipelineVertexInputStateCreateInfo vertex_input{};
        const vk::PipelineInputAssemblyStateCreateInfo assembly{.topology = vk::PrimitiveTopology::ePatchList};
        const vk::PipelineTessellationStateCreateInfo tessellation{.patchControlPoints = rect ? 3u : 4u};
        const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
        const vk::PipelineRasterizationStateCreateInfo raster{.cullMode = vk::CullModeFlagBits::eNone,
                                                              .lineWidth = 1.0f};
        const vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples = vk::SampleCountFlagBits::e1};
        const vk::PipelineColorBlendAttachmentState blend{
            .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                              vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
        const vk::PipelineColorBlendStateCreateInfo blending{.attachmentCount = 1, .pAttachments = &blend};
        const vk::DynamicState dynamic_states[] = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
        const vk::PipelineDynamicStateCreateInfo dynamic{.dynamicStateCount = 2, .pDynamicStates = dynamic_states};
        const vk::Format color_format = vk::Format::eR8G8B8A8Unorm;
        const vk::PipelineRenderingCreateInfo rendering_ci{.colorAttachmentCount = 1,
                                                           .pColorAttachmentFormats = &color_format};
        const vk::GraphicsPipelineCreateInfo pipeline_ci{
            .pNext = &rendering_ci,
            .stageCount = 4,
            .pStages = stages,
            .pVertexInputState = &vertex_input,
            .pInputAssemblyState = &assembly,
            .pTessellationState = &tessellation,
            .pViewportState = &viewport,
            .pRasterizationState = &raster,
            .pMultisampleState = &multisample,
            .pColorBlendState = &blending,
            .pDynamicState = &dynamic,
            .layout = layout,
        };
        const auto [pipeline_result, pipeline] = device.createGraphicsPipeline({}, pipeline_ci);
        CHECK(pipeline_result == vk::Result::eSuccess);

        const vk::CommandBuffer cmd =
            device.allocateCommandBuffers({.commandPool = pool, .commandBufferCount = 1}).value.front();
        CHECK(cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}) == vk::Result::eSuccess);
        Barrier(cmd, color.image, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eUndefined,
                vk::ImageLayout::eColorAttachmentOptimal, vk::PipelineStageFlagBits2::eNone, vk::AccessFlagBits2::eNone,
                vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::AccessFlagBits2::eColorAttachmentWrite);
        const vk::RenderingAttachmentInfo color_attachment{
            .imageView = color.view,
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = {.color = {.float32 = std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}}},
        };
        cmd.beginRendering({.renderArea = {{0, 0}, {Gpu::kSize, Gpu::kSize}},
                            .layerCount = 1,
                            .colorAttachmentCount = 1,
                            .pColorAttachments = &color_attachment});
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
        cmd.setViewport(0, vk::Viewport{0, 0, float(Gpu::kSize), float(Gpu::kSize), 0.0f, 1.0f});
        cmd.setScissor(0, vk::Rect2D{{0, 0}, {Gpu::kSize, Gpu::kSize}});
        const s32 is_rect = s32(rect);
        cmd.pushConstants(layout, vk::ShaderStageFlagBits::eVertex, 0, 4, &is_rect);
        cmd.draw(rect ? 3 : 4, 1, 0, 0);
        cmd.endRendering();
        Barrier(cmd, color.image, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eColorAttachmentOptimal,
                vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eCopy,
                vk::AccessFlagBits2::eTransferRead);
        cmd.copyImageToBuffer(color.image, vk::ImageLayout::eTransferSrcOptimal, readback.buffer,
                              vk::BufferImageCopy{.imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                                                  .imageExtent = {Gpu::kSize, Gpu::kSize, 1}});
        const vk::MemoryBarrier2 to_host{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                         .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                         .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                         .dstAccessMask = vk::AccessFlagBits2::eHostRead};
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &to_host});
        CHECK(cmd.end() == vk::Result::eSuccess);

        ++tick;
        const vk::TimelineSemaphoreSubmitInfo timeline_info{.signalSemaphoreValueCount = 1,
                                                            .pSignalSemaphoreValues = &tick};
        const vk::SubmitInfo submit{.pNext = &timeline_info,
                                    .commandBufferCount = 1,
                                    .pCommandBuffers = &cmd,
                                    .signalSemaphoreCount = 1,
                                    .pSignalSemaphores = &timeline};
        CHECK(gpu.queue.submit(submit) == vk::Result::eSuccess);
        const vk::SemaphoreWaitInfo wait{.semaphoreCount = 1, .pSemaphores = &timeline, .pValues = &tick};
        CHECK(device.waitSemaphores(wait, 5'000'000'000ull) == vk::Result::eSuccess);

        const auto* pixels = static_cast<const u8*>(readback.mapped);
        const auto at = [&](u32 x, u32 y) { return pixels + (y * Gpu::kSize + x) * 4; };
        u32 uncovered = 0;
        for (u32 y = 0; y < Gpu::kSize; ++y) {
            for (u32 x = 0; x < Gpu::kSize; ++x) {
                uncovered += at(x, y)[3] != 255 ? 1u : 0u;
            }
        }
        const auto dominant = [&](u32 x, u32 y, bool r, bool g, bool b) {
            const u8* p = at(x, y);
            return (p[0] > 200) == r && (p[1] > 200) == g && (p[2] > 200) == b;
        };
        const u32 last = Gpu::kSize - 1;
        std::printf("  %s list: %u of %u pixels uncovered\n", rect ? "rect" : "quad", uncovered,
                    Gpu::kSize * Gpu::kSize);
        CHECK(uncovered == 0);
        if (rect) {
            // Right angle at vertex 1 (green, top left); the generated fourth corner is red + blue - green.
            CHECK(dominant(0, 0, false, true, false));
            CHECK(dominant(last, 0, true, false, false));
            CHECK(dominant(0, last, false, false, true));
            CHECK(dominant(last, last, true, false, true));
        } else {
            CHECK(dominant(0, 0, true, false, false));
            CHECK(dominant(last, 0, false, true, false));
            CHECK(dominant(last, last, false, false, true));
            CHECK(dominant(0, last, true, true, true));
        }

        device.freeCommandBuffers(pool, cmd);
        device.destroyPipeline(pipeline);
    }

    device.destroyShaderModule(vert);
    device.destroyShaderModule(frag);
    device.destroyShaderModule(tes_module);
    device.destroyShaderModule(tcs_modules[0]);
    device.destroyShaderModule(tcs_modules[1]);
    device.destroyPipelineLayout(layout);
    gpu.Destroy(color);
    gpu.Destroy(readback);
}

enum class QuadRoute { Tessellation, Geometry, Triangles };

constexpr u32 kQuadColors = 0, kQuadAffine = 1, kQuadTexture = 2, kQuadTranslucent = 3, kQuadPerspective = 4,
              kQuadFlat = 5;

struct QuadCase {
    const char* name;
    u32 mode;
    bool clip = false;
    u32 clip_mask = 0;
    bool provoking_last = false;
    bool indexed = false;
};

/// Shared state of the quad list interpolation cases: target, readback, a 32x32 texture of four 16x16
/// regions (red, green / blue, white) and the test shaders with and without clip distance emulation.
struct QuadRig {
    Gpu& gpu;
    vk::CommandPool pool;
    vk::Semaphore timeline;
    u64& tick;
    Image color{};
    Image texture{};
    Buffer readback{};
    Buffer upload{};
    Buffer indices{};
    Buffer triangle_indices{};
    vk::Sampler sampler{};
    vk::DescriptorSetLayout set_layout{};
    vk::DescriptorPool descriptor_pool{};
    vk::DescriptorSet set{};
    vk::PipelineLayout layout{};
    std::array<vk::ShaderModule, 2> vert{};
    std::array<vk::ShaderModule, 2> frag{};
};

void SubmitAndWait(QuadRig& rig, vk::CommandBuffer cmd) {
    ++rig.tick;
    const vk::TimelineSemaphoreSubmitInfo timeline_info{.signalSemaphoreValueCount = 1,
                                                        .pSignalSemaphoreValues = &rig.tick};
    const vk::SubmitInfo submit{.pNext = &timeline_info,
                                .commandBufferCount = 1,
                                .pCommandBuffers = &cmd,
                                .signalSemaphoreCount = 1,
                                .pSignalSemaphores = &rig.timeline};
    CHECK(rig.gpu.queue.submit(submit) == vk::Result::eSuccess);
    const vk::SemaphoreWaitInfo wait{.semaphoreCount = 1, .pSemaphores = &rig.timeline, .pValues = &rig.tick};
    CHECK(rig.gpu.device.waitSemaphores(wait, 5'000'000'000ull) == vk::Result::eSuccess);
}

constexpr std::array<std::array<u8, 4>, 4> kQuadCornerColors{{
    {255, 0, 0, 255},
    {0, 255, 0, 255},
    {0, 0, 255, 255},
    {255, 255, 255, 255},
}};

/// Corner colors by quadrant: top left, top right, bottom right, bottom left (the vertex order).
u32 QuadrantCorner(u32 x, u32 y) {
    const bool right = x >= Gpu::kSize / 2;
    const bool bottom = y >= Gpu::kSize / 2;
    return bottom ? (right ? 2u : 3u) : (right ? 1u : 0u);
}

void CreateQuadRig(QuadRig& rig) {
    Gpu& gpu = rig.gpu;
    const vk::Device device = gpu.device;
    rig.color = gpu.MakeImage(vk::Format::eR8G8B8A8Unorm,
                              vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc,
                              vk::ImageAspectFlagBits::eColor);
    rig.texture = gpu.MakeImage(vk::Format::eR8G8B8A8Unorm,
                                vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                                vk::ImageAspectFlagBits::eColor);
    rig.readback = gpu.MakeBuffer(Gpu::kSize * Gpu::kSize * 4, vk::BufferUsageFlagBits::eTransferDst);
    rig.upload = gpu.MakeBuffer(Gpu::kSize * Gpu::kSize * 4, vk::BufferUsageFlagBits::eTransferSrc);
    rig.indices = gpu.MakeBuffer(4 * sizeof(u16), vk::BufferUsageFlagBits::eIndexBuffer);
    rig.triangle_indices = gpu.MakeBuffer(6 * sizeof(u32), vk::BufferUsageFlagBits::eIndexBuffer);
    auto* texels = static_cast<u8*>(rig.upload.mapped);
    for (u32 y = 0; y < Gpu::kSize; ++y) {
        for (u32 x = 0; x < Gpu::kSize; ++x) {
            std::memcpy(texels + (y * Gpu::kSize + x) * 4, kQuadCornerColors[QuadrantCorner(x, y)].data(), 4);
        }
    }
    const std::array<u16, 4> quad_indices{0, 1, 2, 3};
    std::memcpy(rig.indices.mapped, quad_indices.data(), sizeof(quad_indices));

    rig.sampler = device
                      .createSampler({.magFilter = vk::Filter::eNearest,
                                      .minFilter = vk::Filter::eNearest,
                                      .mipmapMode = vk::SamplerMipmapMode::eNearest,
                                      .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                      .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                      .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                                      .maxLod = 0.0f})
                      .value;
    const vk::DescriptorSetLayoutBinding binding{.binding = 0,
                                                 .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                                 .descriptorCount = 1,
                                                 .stageFlags = vk::ShaderStageFlagBits::eFragment};
    rig.set_layout = device.createDescriptorSetLayout({.bindingCount = 1, .pBindings = &binding}).value;
    const vk::DescriptorPoolSize pool_size{.type = vk::DescriptorType::eCombinedImageSampler, .descriptorCount = 1};
    rig.descriptor_pool =
        device.createDescriptorPool({.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &pool_size}).value;
    rig.set = device.allocateDescriptorSets({.descriptorPool = rig.descriptor_pool,
                                             .descriptorSetCount = 1,
                                             .pSetLayouts = &rig.set_layout})
                  .value.front();
    const vk::DescriptorImageInfo image_info{.sampler = rig.sampler,
                                             .imageView = rig.texture.view,
                                             .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
    const vk::WriteDescriptorSet write{.dstSet = rig.set,
                                       .dstBinding = 0,
                                       .descriptorCount = 1,
                                       .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                       .pImageInfo = &image_info};
    device.updateDescriptorSets(1, &write, 0, nullptr);
    const vk::PushConstantRange push{
        .stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, .size = 8};
    rig.layout = device
                     .createPipelineLayout({.setLayoutCount = 1,
                                            .pSetLayouts = &rig.set_layout,
                                            .pushConstantRangeCount = 1,
                                            .pPushConstantRanges = &push})
                     .value;
    rig.vert = {gpu.Module(COMPAT_QUAD_VERT), gpu.Module(COMPAT_QUAD_CLIP_VERT)};
    rig.frag = {gpu.Module(COMPAT_QUAD_FRAG), gpu.Module(COMPAT_QUAD_CLIP_FRAG)};

    const vk::CommandBuffer cmd =
        device.allocateCommandBuffers({.commandPool = rig.pool, .commandBufferCount = 1}).value.front();
    CHECK(cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}) == vk::Result::eSuccess);
    Barrier(cmd, rig.texture.image, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eUndefined,
            vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eNone, vk::AccessFlagBits2::eNone,
            vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite);
    cmd.copyBufferToImage(rig.upload.buffer, rig.texture.image, vk::ImageLayout::eTransferDstOptimal,
                          vk::BufferImageCopy{.imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                                              .imageExtent = {Gpu::kSize, Gpu::kSize, 1}});
    Barrier(cmd, rig.texture.image, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eTransferDstOptimal,
            vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eCopy,
            vk::AccessFlagBits2::eTransferWrite, vk::PipelineStageFlagBits2::eFragmentShader,
            vk::AccessFlagBits2::eShaderSampledRead);
    CHECK(cmd.end() == vk::Result::eSuccess);
    SubmitAndWait(rig, cmd);
    device.freeCommandBuffers(rig.pool, cmd);
}

void DestroyQuadRig(QuadRig& rig) {
    const vk::Device device = rig.gpu.device;
    for (u32 i = 0; i < 2; ++i) {
        device.destroyShaderModule(rig.vert[i]);
        device.destroyShaderModule(rig.frag[i]);
    }
    device.destroyPipelineLayout(rig.layout);
    device.destroyDescriptorPool(rig.descriptor_pool);
    device.destroyDescriptorSetLayout(rig.set_layout);
    device.destroySampler(rig.sampler);
    rig.gpu.Destroy(rig.color);
    rig.gpu.Destroy(rig.texture);
    rig.gpu.Destroy(rig.readback);
    rig.gpu.Destroy(rig.upload);
    rig.gpu.Destroy(rig.indices);
    rig.gpu.Destroy(rig.triangle_indices);
}

/// The fragment inputs the renderer passes to the generated stages: a smooth parameter and a flat one.
Shader::HwFragmentRuntimeInfo QuadFragmentInputs(bool clip) {
    Shader::HwFragmentRuntimeInfo fs{};
    fs.num_inputs = 2;
    fs.inputs[0] = {.param_index = 0, .is_default = false, .is_flat = false, .default_value = 0};
    fs.inputs[1] = {.param_index = 1, .is_default = false, .is_flat = true, .default_value = 0};
    fs.clip_distance_emulation = clip;
    return fs;
}

const u8* DrawQuad(QuadRig& rig, QuadRoute route, const QuadCase& c) {
    using Shader::Backend::SPIRV::AuxShaderType;
    using Shader::Backend::SPIRV::EmitAuxilaryTessShader;
    using Shader::Backend::SPIRV::EmitQuadListGeometryShader;
    constexpr u32 kSpirv13 = 0x00010300;
    Gpu& gpu = rig.gpu;
    const vk::Device device = gpu.device;
    const auto fs = QuadFragmentInputs(c.clip);
    const bool tess = route == QuadRoute::Tessellation;
    std::vector<vk::ShaderModule> generated;
    std::vector<vk::PipelineShaderStageCreateInfo> stages{
        {.stage = vk::ShaderStageFlagBits::eVertex, .module = rig.vert[c.clip], .pName = "main"}};
    if (tess) {
        generated.push_back(gpu.Module(EmitAuxilaryTessShader(AuxShaderType::QuadListTCS, fs, kSpirv13)));
        generated.push_back(gpu.Module(EmitAuxilaryTessShader(AuxShaderType::PassthroughTES, fs, kSpirv13)));
        stages.push_back(
            {.stage = vk::ShaderStageFlagBits::eTessellationControl, .module = generated[0], .pName = "main"});
        stages.push_back(
            {.stage = vk::ShaderStageFlagBits::eTessellationEvaluation, .module = generated[1], .pName = "main"});
    } else if (route == QuadRoute::Geometry) {
        generated.push_back(gpu.Module(EmitQuadListGeometryShader(fs, c.provoking_last, kSpirv13)));
        stages.push_back({.stage = vk::ShaderStageFlagBits::eGeometry, .module = generated[0], .pName = "main"});
    }
    stages.push_back({.stage = vk::ShaderStageFlagBits::eFragment, .module = rig.frag[c.clip], .pName = "main"});

    const bool blend = c.mode == kQuadTranslucent;
    const vk::PipelineVertexInputStateCreateInfo vertex_input{};
    const vk::PipelineInputAssemblyStateCreateInfo assembly{
        .topology = tess                              ? vk::PrimitiveTopology::ePatchList
                    : route == QuadRoute::Triangles ? vk::PrimitiveTopology::eTriangleList
                                                    : vk::PrimitiveTopology::eLineListWithAdjacency};
    const vk::PipelineTessellationStateCreateInfo tessellation{.patchControlPoints = 4};
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    const vk::PipelineRasterizationStateCreateInfo raster{.cullMode = vk::CullModeFlagBits::eNone, .lineWidth = 1.0f};
    const vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples = vk::SampleCountFlagBits::e1};
    const vk::PipelineColorBlendAttachmentState blend_state{
        .blendEnable = blend,
        .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
        .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
        .colorBlendOp = vk::BlendOp::eAdd,
        .srcAlphaBlendFactor = vk::BlendFactor::eSrcAlpha,
        .dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
        .alphaBlendOp = vk::BlendOp::eAdd,
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
    const vk::PipelineColorBlendStateCreateInfo blending{.attachmentCount = 1, .pAttachments = &blend_state};
    const vk::DynamicState dynamic_states[] = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{.dynamicStateCount = 2, .pDynamicStates = dynamic_states};
    const vk::Format color_format = vk::Format::eR8G8B8A8Unorm;
    const vk::PipelineRenderingCreateInfo rendering_ci{.colorAttachmentCount = 1,
                                                       .pColorAttachmentFormats = &color_format};
    const vk::GraphicsPipelineCreateInfo pipeline_ci{
        .pNext = &rendering_ci,
        .stageCount = u32(stages.size()),
        .pStages = stages.data(),
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &assembly,
        .pTessellationState = tess ? &tessellation : nullptr,
        .pViewportState = &viewport,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pColorBlendState = &blending,
        .pDynamicState = &dynamic,
        .layout = rig.layout,
    };
    const auto [pipeline_result, pipeline] = device.createGraphicsPipeline({}, pipeline_ci);
    CHECK(pipeline_result == vk::Result::eSuccess);

    const vk::CommandBuffer cmd =
        device.allocateCommandBuffers({.commandPool = rig.pool, .commandBufferCount = 1}).value.front();
    CHECK(cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}) == vk::Result::eSuccess);
    Barrier(cmd, rig.color.image, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eUndefined,
            vk::ImageLayout::eColorAttachmentOptimal, vk::PipelineStageFlagBits2::eNone, vk::AccessFlagBits2::eNone,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eColorAttachmentRead);
    // Translucent quads blend over opaque blue; the others start from transparent black (uncovered).
    const std::array<float, 4> clear = blend ? std::array<float, 4>{0.0f, 0.0f, 1.0f, 1.0f}
                                             : std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f};
    const vk::RenderingAttachmentInfo color_attachment{
        .imageView = rig.color.view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eClear,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue = {.color = {.float32 = clear}},
    };
    cmd.beginRendering({.renderArea = {{0, 0}, {Gpu::kSize, Gpu::kSize}},
                        .layerCount = 1,
                        .colorAttachmentCount = 1,
                        .pColorAttachments = &color_attachment});
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, rig.layout, 0, rig.set, nullptr);
    cmd.setViewport(0, vk::Viewport{0, 0, float(Gpu::kSize), float(Gpu::kSize), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{{0, 0}, {Gpu::kSize, Gpu::kSize}});
    const std::array<s32, 2> push{s32(c.mode), s32(c.clip_mask)};
    cmd.pushConstants(rig.layout, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, 8,
                      push.data());
    if (route == QuadRoute::Triangles) {
        // The renderer's conversion; this device pipeline provokes with the first vertex, as without the extension.
        namespace Route = Vulkan::QuadListRoute;
        const Route::Order order = Route::TriangleOrder(c.provoking_last, false);
        auto* out = static_cast<u32*>(rig.triangle_indices.mapped);
        const u32 written = c.indexed ? Route::EmitTriangles<u16>(order, rig.indices.mapped, 4, false, 0, out)
                                      : Route::EmitSequentialTriangles(order, 4, out);
        CHECK(written == 6);
        cmd.bindIndexBuffer(rig.triangle_indices.buffer, 0, vk::IndexType::eUint32);
        cmd.drawIndexed(written, c.indexed ? 2 : 1, 0, c.indexed ? 4 : 0, 0);
    } else if (c.indexed) {
        // A vertex offset of one quad and a second instance moved off the target, as guest draws use them.
        cmd.bindIndexBuffer(rig.indices.buffer, 0, vk::IndexType::eUint16);
        cmd.drawIndexed(4, 2, 0, 4, 0);
    } else {
        cmd.draw(4, 1, 0, 0);
    }
    cmd.endRendering();
    Barrier(cmd, rig.color.image, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eColorAttachmentOptimal,
            vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eCopy,
            vk::AccessFlagBits2::eTransferRead);
    cmd.copyImageToBuffer(rig.color.image, vk::ImageLayout::eTransferSrcOptimal, rig.readback.buffer,
                          vk::BufferImageCopy{.imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                                              .imageExtent = {Gpu::kSize, Gpu::kSize, 1}});
    const vk::MemoryBarrier2 to_host{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                     .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                     .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                     .dstAccessMask = vk::AccessFlagBits2::eHostRead};
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &to_host});
    CHECK(cmd.end() == vk::Result::eSuccess);
    SubmitAndWait(rig, cmd);

    device.freeCommandBuffers(rig.pool, cmd);
    device.destroyPipeline(pipeline);
    for (const vk::ShaderModule module : generated) {
        device.destroyShaderModule(module);
    }
    return static_cast<const u8*>(rig.readback.mapped);
}

bool Near(u8 value, float expected, int tolerance = 3) {
    return std::abs(int(value) - int(expected * 255.0f + 0.5f)) <= tolerance;
}

bool SameColor(const u8* p, const std::array<u8, 4>& color) {
    for (u32 i = 0; i < 4; ++i) {
        if (std::abs(int(p[i]) - int(color[i])) > 3) {
            return false;
        }
    }
    return true;
}

float PixelCenter(u32 coordinate) {
    return (float(coordinate) + 0.5f) / float(Gpu::kSize);
}

/// Every pixel of both triangles, the diagonals included, against what the case must produce.
u32 CountQuadMismatches(QuadRoute route, const QuadCase& c, const u8* pixels) {
    const auto at = [&](u32 x, u32 y) { return pixels + (y * Gpu::kSize + x) * 4; };
    const u32 last = Gpu::kSize - 1;
    u32 mismatches = 0;
    const auto expect = [&](bool ok) { mismatches += ok ? 0u : 1u; };
    switch (c.mode) {
    case kQuadColors: {
        expect(at(0, 0)[0] > 200 && at(0, 0)[1] < 55 && at(0, 0)[2] < 55);
        expect(at(last, 0)[0] < 55 && at(last, 0)[1] > 200 && at(last, 0)[2] < 55);
        expect(at(last, last)[0] < 55 && at(last, last)[1] < 55 && at(last, last)[2] > 200);
        expect(at(0, last)[0] > 200 && at(0, last)[1] > 200 && at(0, last)[2] > 200);
        // Interpolated, not one solid color per triangle: no jump between neighbours, and the center
        // is a blend of corners.
        for (u32 y = 0; y < Gpu::kSize; ++y) {
            for (u32 x = 0; x < Gpu::kSize; ++x) {
                for (u32 ch = 0; ch < 3; ++ch) {
                    if (x + 1 < Gpu::kSize) {
                        expect(std::abs(int(at(x, y)[ch]) - int(at(x + 1, y)[ch])) <= 16);
                    }
                    if (y + 1 < Gpu::kSize) {
                        expect(std::abs(int(at(x, y)[ch]) - int(at(x, y + 1)[ch])) <= 16);
                    }
                }
            }
        }
        const u8* center = at(Gpu::kSize / 2, Gpu::kSize / 2);
        bool blended = false;
        for (u32 ch = 0; ch < 3; ++ch) {
            blended |= center[ch] >= 55 && center[ch] <= 200;
        }
        expect(blended);
        break;
    }
    case kQuadAffine:
    case kQuadPerspective:
    case kQuadTranslucent:
        for (u32 y = 0; y < Gpu::kSize; ++y) {
            for (u32 x = 0; x < Gpu::kSize; ++x) {
                const u8* p = at(x, y);
                const float s = PixelCenter(x);
                const float t = PixelCenter(y);
                const bool kept = !c.clip || (((c.clip_mask & 1) == 0 || x >= 8) &&
                                              ((c.clip_mask & 2) == 0 || y < 24) &&
                                              ((c.clip_mask & 4) == 0 || x < 24) &&
                                              ((c.clip_mask & 8) == 0 || y >= 8));
                if (!kept) {
                    expect(p[3] == 0);
                } else if (c.mode == kQuadAffine) {
                    expect(Near(p[0], s) && Near(p[1], t) && p[2] <= 3 && p[3] == 255);
                } else if (c.mode == kQuadPerspective) {
                    // Left corners at w = 1, right corners at w = 3: perspective-correct u is affine in
                    // u / w and 1 / w, so both triangles agree whatever the diagonal.
                    const float u = (s / 3.0f) / ((1.0f - s) + s / 3.0f);
                    expect(Near(p[0], u) && p[2] <= 3 && p[3] == 255);
                } else {
                    expect(Near(p[0], 0.5f * s) && Near(p[1], 0.5f * t) && Near(p[2], 0.5f) && Near(p[3], 0.75f));
                }
            }
        }
        break;
    case kQuadTexture:
        for (u32 y = 0; y < Gpu::kSize; ++y) {
            for (u32 x = 0; x < Gpu::kSize; ++x) {
                expect(SameColor(at(x, y), kQuadCornerColors[QuadrantCorner(x, y)]));
            }
        }
        break;
    case kQuadFlat: {
        // A flat input is one vertex's value over each triangle. The geometry route gives both triangles
        // the quad's provoking vertex (first or last), as a hardware quad does.
        std::set<u32> seen;
        for (u32 y = 0; y < Gpu::kSize; ++y) {
            for (u32 x = 0; x < Gpu::kSize; ++x) {
                u32 match = 4;
                for (u32 corner = 0; corner < 4; ++corner) {
                    if (SameColor(at(x, y), kQuadCornerColors[corner])) {
                        match = corner;
                    }
                }
                expect(match < 4);
                seen.insert(match);
            }
        }
        if (route != QuadRoute::Tessellation) {
            expect(seen.size() == 1 && *seen.begin() == (c.provoking_last ? 3u : 0u));
        } else {
            expect(seen.size() <= 2);
        }
        break;
    }
    default:
        expect(false);
        break;
    }
    return mismatches;
}

/// Quad lists through the renderer's generated stages (DCP-PGWAAY, Issue #84): tessellation patches, the
/// default, and the opt-in geometry and indexed triangles routes. Real shader paths, checked over both triangles
/// and the diagonal.
void TestQuadListInterpolation(Gpu& gpu, vk::CommandPool pool, vk::Semaphore timeline, u64& tick, bool tessellation,
                               bool geometry) {
    QuadRig rig{gpu, pool, timeline, tick};
    CreateQuadRig(rig);
    const QuadCase cases[] = {
        {"four vertex colors", kQuadColors},
        {"affine attribute", kQuadAffine},
        {"indexed, vertex offset, two instances", kQuadAffine, false, 0, false, true},
        {"four-region texture", kQuadTexture},
        {"translucent over blue", kQuadTranslucent},
        {"perspective", kQuadPerspective},
        {"flat, provoking first", kQuadFlat},
        {"flat, provoking last", kQuadFlat, false, 0, true},
        {"clip emulation, no planes", kQuadAffine, true, 0},
        {"clip emulation, x planes (components 0, 2)", kQuadAffine, true, 0b0101},
        {"clip emulation, y planes (components 1, 3)", kQuadAffine, true, 0b1010},
        {"clip emulation, all planes", kQuadAffine, true, 0b1111},
    };
    for (const QuadRoute route : {QuadRoute::Tessellation, QuadRoute::Geometry, QuadRoute::Triangles}) {
        const bool tess = route == QuadRoute::Tessellation;
        const char* name = tess ? "tessellation" : route == QuadRoute::Geometry ? "geometry" : "indexed triangles";
        if (route != QuadRoute::Triangles && !(tess ? tessellation : geometry)) {
            std::printf("  quad list %s route: not supported by this device\n", name);
            continue;
        }
        for (const QuadCase& c : cases) {
            if (tess && c.provoking_last) {
                continue; // the patch stages have no provoking vertex input
            }
            const u32 mismatches = CountQuadMismatches(route, c, DrawQuad(rig, route, c));
            std::printf("  quad list %s route, %s: %u mismatched checks\n", name, c.name, mismatches);
            CHECK(mismatches == 0);
        }
    }
    DestroyQuadRig(rig);
}

/// One vertex as the menu's draws read it: a position, texture coordinates and an 8-bit color, 32 bytes apart.
struct LayoutVertex {
    std::array<float, 3> position;
    std::array<float, 2> uv;
    std::array<u8, 4> color;
    std::array<u16, 4> wide_color;
};
static_assert(sizeof(LayoutVertex) == 32);

struct SceneQuad {
    vk::Rect2D area;
    u32 stride;
    std::array<u8, 4> color;
    std::array<u8, 4> wide_color;
};

struct SceneDraw {
    u32 quad;
    bool sprite; // the sprite's shader, else the overlay's
    bool quad_list; // through the generated tessellation stages, else a triangle fan
    bool blend = false;
    bool wide = false; // reads the 16-bit color
};

struct Scene {
    const char* name;
    std::vector<SceneQuad> quads;
    std::vector<SceneDraw> draws;
};

using ScenePixels = std::array<std::array<float, 4>, Gpu::kSize * Gpu::kSize>;

constexpr u32 kSceneFrames = 32;
constexpr std::array<u8, 4> kOverlayColor{16, 24, 49, 160};

vk::Rect2D CellArea(u32 cell) {
    constexpr u32 size = Gpu::kSize / 4;
    return {{s32(cell % 4 * size), s32(cell / 4 * size)}, {size, size}};
}

std::array<u8, 4> CellColor(u32 cell) {
    return {u8(40 + cell * 8), u8(200 - cell * 8), u8(cell * 16), u8(255 - cell * 4)};
}

std::array<u8, 4> Inverted(const std::array<u8, 4>& color) {
    return {u8(255 - color[0]), u8(255 - color[1]), u8(255 - color[2]), u8(255 - color[3] / 2)};
}

std::vector<SceneQuad> CellQuads(u32 even_stride, u32 odd_stride) {
    std::vector<SceneQuad> quads;
    for (u32 cell = 0; cell < 16; ++cell) {
        quads.push_back({CellArea(cell), cell % 2 ? odd_stride : even_stride, CellColor(cell),
                         Inverted(CellColor(cell))});
    }
    return quads;
}

/// The draws around the translucent menu overlay of Issue #84, and the state changes that could break them.
std::vector<Scene> VertexInputScenes() {
    const vk::Rect2D full{{0, 0}, {Gpu::kSize, Gpu::kSize}};
    const SceneQuad overlay{full, 32, kOverlayColor, Inverted(kOverlayColor)};
    const SceneQuad backdrop{full, 32, {220, 190, 120, 255}, {0, 0, 0, 255}};
    std::vector<Scene> scenes;

    Scene alternating{"alternating incompatible layouts", CellQuads(48, 32), {}};
    for (u32 round = 0; round < 4; ++round) {
        for (u32 cell = 0; cell < 16; ++cell) {
            alternating.draws.push_back({.quad = cell, .sprite = cell % 2 != 0, .quad_list = cell % 2 == 0});
        }
    }
    scenes.push_back(std::move(alternating));

    Scene strides{"one shader, two strides", CellQuads(32, 64), {}};
    Scene formats{"one shader, two color formats", CellQuads(32, 32), {}};
    Scene reread{"one buffer read two ways", CellQuads(32, 32), {}};
    Scene replay{"two draws replayed without other state", CellQuads(32, 48), {}};
    for (u32 cell = 0; cell < 16; ++cell) {
        const bool odd = cell % 2 != 0;
        strides.draws.push_back({.quad = cell, .sprite = false, .quad_list = true});
        formats.draws.push_back({.quad = cell, .sprite = false, .quad_list = true, .wide = odd});
        reread.draws.push_back({.quad = cell, .sprite = odd, .quad_list = !odd, .wide = odd});
        reread.draws.push_back({.quad = cell, .sprite = !odd, .quad_list = odd, .blend = true, .wide = !odd});
        replay.draws.push_back({.quad = cell % 2, .sprite = odd, .quad_list = !odd});
    }
    scenes.push_back(std::move(strides));
    scenes.push_back(std::move(formats));
    scenes.push_back(std::move(reread));
    scenes.push_back(std::move(replay));

    Scene menu{"translucent overlay between sprites", CellQuads(32, 32), {}};
    menu.quads.push_back(overlay);
    for (u32 cell = 0; cell < 16; ++cell) {
        menu.draws.push_back({.quad = cell, .sprite = true, .quad_list = false});
    }
    menu.draws.push_back({.quad = 16, .sprite = false, .quad_list = true, .blend = true});
    for (u32 cell = 5; cell < 11; ++cell) {
        menu.draws.push_back({.quad = cell, .sprite = true, .quad_list = false, .blend = true});
    }
    scenes.push_back(std::move(menu));

    scenes.push_back({"triangle fan, then quad list",
                      {backdrop, overlay},
                      {{.quad = 0, .sprite = true, .quad_list = false},
                       {.quad = 1, .sprite = false, .quad_list = true, .blend = true}}});
    scenes.push_back({"quad list, then triangle fan",
                      {backdrop, overlay},
                      {{.quad = 0, .sprite = false, .quad_list = true},
                       {.quad = 1, .sprite = true, .quad_list = false, .blend = true}}});
    return scenes;
}

/// Changes every frame, so a pixel left over from another frame shows.
std::array<u8, 4> SceneClearColor(u32 frame) {
    return {u8(frame * 37), u8(255 - frame * 5), u8(frame * 91), 255};
}

/// What the frame must hold, computed from the vertex data alone.
ScenePixels ReferencePixels(const Scene& scene, u32 frame) {
    ScenePixels pixels;
    const std::array<u8, 4> clear = SceneClearColor(frame);
    pixels.fill({float(clear[0]), float(clear[1]), float(clear[2]), float(clear[3])});
    for (const SceneDraw& draw : scene.draws) {
        const SceneQuad& quad = scene.quads[draw.quad];
        const std::array<u8, 4>& color = draw.wide ? quad.wide_color : quad.color;
        const float alpha = draw.blend ? float(color[3]) / 255.0f : 1.0f;
        for (u32 y = 0; y < quad.area.extent.height; ++y) {
            for (u32 x = 0; x < quad.area.extent.width; ++x) {
                auto& pixel = pixels[(u32(quad.area.offset.y) + y) * Gpu::kSize + u32(quad.area.offset.x) + x];
                for (u32 i = 0; i < 4; ++i) {
                    pixel[i] = std::round(float(color[i]) * alpha + pixel[i] * (1.0f - alpha));
                }
            }
        }
    }
    return pixels;
}

/// Draws scenes through the renderer's own vertex input calls (vk_vertex_input_emit.h), one mode at a time.
class SceneRenderer {
public:
    SceneRenderer(QuadRig& rig_, Vulkan::VertexInputRoute::Mode mode_, bool tessellation_)
        : rig{rig_}, device{rig_.gpu.device}, mode{mode_}, tessellation{tessellation_} {
        using Shader::Backend::SPIRV::AuxShaderType;
        using Shader::Backend::SPIRV::EmitAuxilaryTessShader;
        constexpr u32 kSpirv13 = 0x00010300;
        const auto fs = QuadFragmentInputs(false);
        overlay_vert = rig.gpu.Module(COMPAT_VERTEX_OVERLAY_VERT);
        sprite_vert = rig.gpu.Module(COMPAT_VERTEX_SPRITE_VERT);
        if (tessellation) {
            control = rig.gpu.Module(EmitAuxilaryTessShader(AuxShaderType::QuadListTCS, fs, kSpirv13));
            evaluation = rig.gpu.Module(EmitAuxilaryTessShader(AuxShaderType::PassthroughTES, fs, kSpirv13));
        }
        cache = device.createPipelineCache({}).value;
    }

    SceneRenderer(const SceneRenderer&) = delete;
    SceneRenderer& operator=(const SceneRenderer&) = delete;

    ~SceneRenderer() {
        DestroyPipelines();
        device.destroyPipelineCache(cache);
        for (const vk::ShaderModule module : {overlay_vert, sprite_vert, control, evaluation}) {
            device.destroyShaderModule(module);
        }
    }

    /// The wrong pixels of every frame; half way, the pipelines are built again from the saved driver cache.
    u32 Run(const Scene& scene) {
        Buffer vertices = Upload(scene);
        u32 wrong = 0;
        for (u32 frame = 0; frame < kSceneFrames; ++frame) {
            if (frame == kSceneFrames / 2) {
                ReloadCache();
            }
            DrawFrame(scene, vertices.buffer, frame);
            wrong += Compare(scene, frame, wrong == 0);
        }
        rig.gpu.Destroy(vertices);
        return wrong;
    }

private:
    using Mode = Vulkan::VertexInputRoute::Mode;

    struct Layout {
        std::vector<vk::VertexInputBindingDescription2EXT> bindings;
        std::vector<vk::VertexInputAttributeDescription2EXT> attributes;
        std::vector<vk::DeviceSize> offsets;
        std::vector<vk::DeviceSize> strides;
    };

    /// One binding per attribute over the same memory, like a guest fetch shader.
    static Layout MakeLayout(const SceneDraw& draw, u32 stride) {
        Layout out;
        const auto add = [&](vk::Format format, std::size_t offset) {
            const u32 slot = u32(out.bindings.size());
            out.bindings.push_back({.binding = slot,
                                    .stride = stride,
                                    .inputRate = vk::VertexInputRate::eVertex,
                                    .divisor = 1});
            out.attributes.push_back({.location = slot, .binding = slot, .format = format, .offset = 0});
            out.offsets.push_back(offset);
            out.strides.push_back(stride);
        };
        add(vk::Format::eR32G32B32Sfloat, offsetof(LayoutVertex, position));
        if (draw.sprite) {
            add(vk::Format::eR32G32Sfloat, offsetof(LayoutVertex, uv));
        }
        add(draw.wide ? vk::Format::eR16G16B16A16Uint : vk::Format::eR8G8B8A8Uint,
            draw.wide ? offsetof(LayoutVertex, wide_color) : offsetof(LayoutVertex, color));
        return out;
    }

    bool Patches(const SceneDraw& draw) const {
        return draw.quad_list && tessellation;
    }

    Buffer Upload(const Scene& scene) {
        size = 0;
        bases.clear();
        for (const SceneQuad& quad : scene.quads) {
            bases.push_back(size);
            size += vk::DeviceSize{quad.stride} * 4;
        }
        const Buffer vertices = rig.gpu.MakeBuffer(size, vk::BufferUsageFlagBits::eVertexBuffer);
        std::memset(vertices.mapped, 0x5a, size);
        for (std::size_t i = 0; i < scene.quads.size(); ++i) {
            const SceneQuad& quad = scene.quads[i];
            const auto ndc = [](u32 pixel) { return float(pixel) / float(Gpu::kSize) * 2.0f - 1.0f; };
            const u32 left = u32(quad.area.offset.x);
            const u32 top = u32(quad.area.offset.y);
            for (u32 corner = 0; corner < 4; ++corner) {
                const u32 x = left + (corner == 1 || corner == 2 ? quad.area.extent.width : 0);
                const u32 y = top + (corner >= 2 ? quad.area.extent.height : 0);
                const LayoutVertex vertex{
                    .position = {ndc(x), ndc(y), 0.5f},
                    .uv = {1.0f, 1.0f},
                    .color = quad.color,
                    .wide_color = {quad.wide_color[0], quad.wide_color[1], quad.wide_color[2], quad.wide_color[3]}};
                std::memcpy(static_cast<u8*>(vertices.mapped) + bases[i] + corner * quad.stride, &vertex,
                            sizeof(vertex));
            }
        }
        return vertices;
    }

    vk::Pipeline Pipeline(const SceneDraw& draw, u32 stride) {
        const bool fixed_format = mode != Mode::Dynamic;
        const auto key = std::make_tuple(draw.sprite, draw.quad_list, draw.blend, fixed_format && draw.wide,
                                         mode == Mode::Fixed ? stride : 0u);
        const auto [it, created] = pipelines.try_emplace(key);
        if (created) {
            it->second = CreatePipeline(draw, stride);
        }
        return it->second;
    }

    vk::Pipeline CreatePipeline(const SceneDraw& draw, u32 stride) {
        const bool patches = Patches(draw);
        std::vector<vk::PipelineShaderStageCreateInfo> stages{{.stage = vk::ShaderStageFlagBits::eVertex,
                                                               .module = draw.sprite ? sprite_vert : overlay_vert,
                                                               .pName = "main"}};
        if (patches) {
            stages.push_back(
                {.stage = vk::ShaderStageFlagBits::eTessellationControl, .module = control, .pName = "main"});
            stages.push_back(
                {.stage = vk::ShaderStageFlagBits::eTessellationEvaluation, .module = evaluation, .pName = "main"});
        }
        stages.push_back({.stage = vk::ShaderStageFlagBits::eFragment, .module = rig.frag[0], .pName = "main"});

        const Layout layout = MakeLayout(draw, stride);
        std::vector<vk::VertexInputBindingDescription> bindings;
        std::vector<vk::VertexInputAttributeDescription> attributes;
        for (const auto& binding : layout.bindings) {
            bindings.push_back(
                {.binding = binding.binding, .stride = binding.stride, .inputRate = binding.inputRate});
        }
        for (const auto& attribute : layout.attributes) {
            attributes.push_back({.location = attribute.location,
                                  .binding = attribute.binding,
                                  .format = attribute.format,
                                  .offset = attribute.offset});
        }
        const vk::PipelineVertexInputStateCreateInfo vertex_input{
            .vertexBindingDescriptionCount = u32(bindings.size()),
            .pVertexBindingDescriptions = bindings.data(),
            .vertexAttributeDescriptionCount = u32(attributes.size()),
            .pVertexAttributeDescriptions = attributes.data()};
        const vk::PipelineInputAssemblyStateCreateInfo assembly{
            .topology = patches ? vk::PrimitiveTopology::ePatchList : vk::PrimitiveTopology::eTriangleFan};
        const vk::PipelineTessellationStateCreateInfo tess{.patchControlPoints = 4};
        const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
        const vk::PipelineRasterizationStateCreateInfo raster{.cullMode = vk::CullModeFlagBits::eNone,
                                                              .lineWidth = 1.0f};
        const vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples = vk::SampleCountFlagBits::e1};
        const vk::PipelineColorBlendAttachmentState blend{
            .blendEnable = draw.blend,
            .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
            .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
            .colorBlendOp = vk::BlendOp::eAdd,
            .srcAlphaBlendFactor = vk::BlendFactor::eSrcAlpha,
            .dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
            .alphaBlendOp = vk::BlendOp::eAdd,
            .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                              vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
        const vk::PipelineColorBlendStateCreateInfo blending{.attachmentCount = 1, .pAttachments = &blend};
        std::vector<vk::DynamicState> dynamic_states{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
        if (const auto state = Vulkan::VertexInputRoute::PipelineDynamicState(mode, !bindings.empty())) {
            dynamic_states.push_back(*state);
        }
        const vk::PipelineDynamicStateCreateInfo dynamic{.dynamicStateCount = u32(dynamic_states.size()),
                                                         .pDynamicStates = dynamic_states.data()};
        const vk::Format color_format = vk::Format::eR8G8B8A8Unorm;
        const vk::PipelineRenderingCreateInfo rendering{.colorAttachmentCount = 1,
                                                        .pColorAttachmentFormats = &color_format};
        const vk::GraphicsPipelineCreateInfo info{
            .pNext = &rendering,
            .stageCount = u32(stages.size()),
            .pStages = stages.data(),
            .pVertexInputState = mode == Mode::Dynamic ? nullptr : &vertex_input,
            .pInputAssemblyState = &assembly,
            .pTessellationState = patches ? &tess : nullptr,
            .pViewportState = &viewport,
            .pRasterizationState = &raster,
            .pMultisampleState = &multisample,
            .pColorBlendState = &blending,
            .pDynamicState = &dynamic,
            .layout = rig.layout,
        };
        const auto [result, pipeline] = device.createGraphicsPipeline(cache, info);
        CHECK(result == vk::Result::eSuccess);
        return pipeline;
    }

    void DestroyPipelines() {
        for (const auto& [key, pipeline] : pipelines) {
            device.destroyPipeline(pipeline);
        }
        pipelines.clear();
    }

    void ReloadCache() {
        const auto [result, data] = device.getPipelineCacheData(cache);
        CHECK(result == vk::Result::eSuccess);
        DestroyPipelines();
        device.destroyPipelineCache(cache);
        cache = device.createPipelineCache({.initialDataSize = data.size(), .pInitialData = data.data()}).value;
    }

    void RecordDraws(vk::CommandBuffer cmd, const Scene& scene, vk::Buffer vertices) {
        namespace Route = Vulkan::VertexInputRoute;
        vk::Pipeline bound{};
        for (const SceneDraw& draw : scene.draws) {
            const u32 stride = scene.quads[draw.quad].stride;
            const vk::Pipeline pipeline = Pipeline(draw, stride);
            if (pipeline != bound) {
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
                bound = pipeline;
            }
            Layout layout = MakeLayout(draw, stride);
            for (vk::DeviceSize& offset : layout.offsets) {
                offset += bases[draw.quad];
            }
            if (mode == Mode::Dynamic) {
                Route::SetLayout(cmd, layout.bindings, layout.attributes);
            }
            const std::vector<vk::Buffer> buffers(layout.offsets.size(), vertices);
            std::vector<vk::DeviceSize> sizes;
            for (const vk::DeviceSize offset : layout.offsets) {
                sizes.push_back(size - offset);
            }
            Route::BindStreams(cmd, mode,
                               {.buffers = buffers,
                                .offsets = layout.offsets,
                                .sizes = sizes,
                                .strides = layout.strides});
            cmd.draw(4, 1, 0, 0);
        }
    }

    void DrawFrame(const Scene& scene, vk::Buffer vertices, u32 frame) {
        const vk::CommandBuffer cmd =
            device.allocateCommandBuffers({.commandPool = rig.pool, .commandBufferCount = 1}).value.front();
        CHECK(cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}) == vk::Result::eSuccess);
        Barrier(cmd, rig.color.image, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eUndefined,
                vk::ImageLayout::eColorAttachmentOptimal, vk::PipelineStageFlagBits2::eNone,
                vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eColorAttachmentRead);
        const std::array<u8, 4> clear = SceneClearColor(frame);
        const std::array<float, 4> clear_color{float(clear[0]) / 255.0f, float(clear[1]) / 255.0f,
                                               float(clear[2]) / 255.0f, float(clear[3]) / 255.0f};
        const vk::RenderingAttachmentInfo color_attachment{.imageView = rig.color.view,
                                                           .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                                           .loadOp = vk::AttachmentLoadOp::eClear,
                                                           .storeOp = vk::AttachmentStoreOp::eStore,
                                                           .clearValue = {.color = {.float32 = clear_color}}};
        cmd.beginRendering({.renderArea = {{0, 0}, {Gpu::kSize, Gpu::kSize}},
                            .layerCount = 1,
                            .colorAttachmentCount = 1,
                            .pColorAttachments = &color_attachment});
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, rig.layout, 0, rig.set, nullptr);
        cmd.setViewport(0, vk::Viewport{0, 0, float(Gpu::kSize), float(Gpu::kSize), 0.0f, 1.0f});
        cmd.setScissor(0, vk::Rect2D{{0, 0}, {Gpu::kSize, Gpu::kSize}});
        const std::array<s32, 2> push{s32(kQuadColors), 0};
        cmd.pushConstants(rig.layout, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, 8,
                          push.data());
        RecordDraws(cmd, scene, vertices);
        cmd.endRendering();
        Barrier(cmd, rig.color.image, vk::ImageAspectFlagBits::eColor, vk::ImageLayout::eColorAttachmentOptimal,
                vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eCopy,
                vk::AccessFlagBits2::eTransferRead);
        cmd.copyImageToBuffer(rig.color.image, vk::ImageLayout::eTransferSrcOptimal, rig.readback.buffer,
                              vk::BufferImageCopy{.imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                                                  .imageExtent = {Gpu::kSize, Gpu::kSize, 1}});
        const vk::MemoryBarrier2 to_host{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                         .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                         .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                         .dstAccessMask = vk::AccessFlagBits2::eHostRead};
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &to_host});
        CHECK(cmd.end() == vk::Result::eSuccess);
        SubmitAndWait(rig, cmd);
        device.freeCommandBuffers(rig.pool, cmd);
    }

    u32 Compare(const Scene& scene, u32 frame, bool report) {
        const ScenePixels expected = ReferencePixels(scene, frame);
        const auto* pixels = static_cast<const u8*>(rig.readback.mapped);
        u32 wrong = 0;
        for (u32 i = 0; i < expected.size(); ++i) {
            const auto& e = expected[i];
            const u8* p = pixels + i * 4;
            if (SameColor(p, {u8(e[0]), u8(e[1]), u8(e[2]), u8(e[3])})) {
                continue;
            }
            if (report && wrong == 0) {
                std::printf("  %s: frame %u, pixel %u,%u is %u,%u,%u,%u, expected %.0f,%.0f,%.0f,%.0f\n", scene.name,
                            frame, i % Gpu::kSize, i / Gpu::kSize, unsigned(p[0]), unsigned(p[1]), unsigned(p[2]),
                            unsigned(p[3]), double(e[0]), double(e[1]), double(e[2]), double(e[3]));
            }
            ++wrong;
        }
        return wrong;
    }

    QuadRig& rig;
    vk::Device device;
    Mode mode;
    bool tessellation;
    vk::ShaderModule overlay_vert{};
    vk::ShaderModule sprite_vert{};
    vk::ShaderModule control{};
    vk::ShaderModule evaluation{};
    vk::PipelineCache cache{};
    std::map<std::tuple<bool, bool, bool, bool, u32>, vk::Pipeline> pipelines;
    std::vector<vk::DeviceSize> bases;
    vk::DeviceSize size = 0;
};

bool HasVertexInputDynamicState(vk::PhysicalDevice physical) {
    const auto extensions = physical.enumerateDeviceExtensionProperties().value;
    if (std::none_of(extensions.begin(), extensions.end(), [](const vk::ExtensionProperties& extension) {
            return std::strcmp(extension.extensionName, VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME) == 0;
        })) {
        return false;
    }
    vk::PhysicalDeviceVertexInputDynamicStateFeaturesEXT dynamic_input{};
    vk::PhysicalDeviceFeatures2 features{.pNext = &dynamic_input};
    physical.getFeatures2(&features);
    return dynamic_input.vertexInputDynamicState;
}

struct VertexInputTally {
    u32 scenarios = 0;
    u32 failures = 0;
};
VertexInputTally g_vertex_input;

/// Issue #84: every vertex input mode this device can run has to draw the scenes right. On a device that gets fixed
/// vertex input, the dynamic result is only printed: a mismatch there reproduces the driver's defect.
void TestVertexInputScenes(Gpu& gpu, vk::CommandPool pool, vk::Semaphore timeline, u64& tick, const DeviceInfo& info,
                           bool extended_dynamic_state, bool tessellation) {
    namespace Route = Vulkan::VertexInputRoute;
    const int failures_before = g_failures;
    vk::PhysicalDeviceDriverProperties driver{};
    if (info.EffectiveVersion() >= Api12 || info.Has(Ext::DriverProperties)) {
        vk::PhysicalDeviceProperties2 properties{.pNext = &driver};
        gpu.physical.getProperties2(&properties);
    }
    const Route::Choice choice = Route::Choose({.windows = Route::kWindowsHost,
                                                .vendor_id = gpu.physical.getProperties().vendorID,
                                                .driver_id = u32(driver.driverID),
                                                .name = info.name},
                                               "");
    const bool extension = HasVertexInputDynamicState(gpu.physical);
    const Route::Mode chosen = Route::Resolve(choice, extension, extended_dynamic_state);

    QuadRig rig{gpu, pool, timeline, tick};
    CreateQuadRig(rig);
    const auto scenes = VertexInputScenes();
    const auto run = [&](Route::Mode mode, const char* name, bool available) {
        if (!available) {
            std::printf("  vertex input %s: not supported by this device\n", name);
            return;
        }
        SceneRenderer renderer{rig, mode, tessellation};
        u32 wrong = 0;
        for (const Scene& scene : scenes) {
            const u32 pixels = renderer.Run(scene);
            if (pixels != 0) {
                std::printf("  vertex input %s, %s: %u wrong pixel(s)\n", name, scene.name, pixels);
            }
            wrong += pixels;
        }
        const bool avoided = choice.fixed && mode != Route::Mode::Fixed;
        std::printf("  vertex input %s: %u scenes, %u frames each, %u wrong pixel(s)%s%s\n", name,
                    unsigned(scenes.size()), kSceneFrames, wrong, mode == chosen ? ", used by the renderer" : "",
                    avoided ? ", avoided on this driver" : "");
        CHECK(avoided || wrong == 0);
    };
    run(Route::Mode::Fixed, "fixed", true);
    run(Route::Mode::DynamicStrides, "dynamic strides", extended_dynamic_state);
    run(Route::Mode::Dynamic, "dynamic", extension);
    DestroyQuadRig(rig);
    ++g_vertex_input.scenarios;
    g_vertex_input.failures += u32(g_failures - failures_before);
}

/// Push descriptor calls (emulated or native) on one command buffer recorded twice.
void TestDescriptors(Gpu& gpu, vk::CommandPool pool, vk::Semaphore timeline, u64& tick) {
    const vk::Device device = gpu.device;
    const vk::DescriptorSetLayoutBinding binding{.binding = 0,
                                                 .descriptorType = vk::DescriptorType::eStorageBuffer,
                                                 .descriptorCount = 1,
                                                 .stageFlags = vk::ShaderStageFlagBits::eCompute};
    const vk::DescriptorSetLayout set_layout =
        device
            .createDescriptorSetLayout({.flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
                                        .bindingCount = 1,
                                        .pBindings = &binding})
            .value;
    const vk::PushConstantRange push{.stageFlags = vk::ShaderStageFlagBits::eCompute, .size = 4};
    const vk::PipelineLayout layout = device
                                          .createPipelineLayout({.setLayoutCount = 1,
                                                                 .pSetLayouts = &set_layout,
                                                                 .pushConstantRangeCount = 1,
                                                                 .pPushConstantRanges = &push})
                                          .value;
    const vk::ShaderModule module = gpu.Module(COMPAT_STORE_COMP);
    const auto [pipeline_result, pipeline] = device.createComputePipeline(
        {}, {.stage = {.stage = vk::ShaderStageFlagBits::eCompute, .module = module, .pName = "main"}, .layout = layout});
    CHECK(pipeline_result == vk::Result::eSuccess);
    Buffer outputs[2] = {gpu.MakeBuffer(256, vk::BufferUsageFlagBits::eStorageBuffer),
                         gpu.MakeBuffer(256, vk::BufferUsageFlagBits::eStorageBuffer)};
    const vk::CommandBuffer cmd =
        device.allocateCommandBuffers({.commandPool = pool, .commandBufferCount = 1}).value.front();

    for (u32 round = 0; round < 2; ++round) {
        CHECK(cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}) == vk::Result::eSuccess);
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
        for (u32 i = 0; i < 2; ++i) {
            const vk::DescriptorBufferInfo info{.buffer = outputs[i].buffer, .range = VK_WHOLE_SIZE};
            const vk::WriteDescriptorSet write{.dstBinding = 0,
                                               .descriptorCount = 1,
                                               .descriptorType = vk::DescriptorType::eStorageBuffer,
                                               .pBufferInfo = &info};
            cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, layout, 0, write);
            const u32 base = 1000 * (round + 1) + 100 * i;
            cmd.pushConstants(layout, vk::ShaderStageFlagBits::eCompute, 0, 4, &base);
            cmd.dispatch(1, 1, 1);
        }
        const vk::MemoryBarrier2 to_host{.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                                         .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
                                         .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                         .dstAccessMask = vk::AccessFlagBits2::eHostRead};
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &to_host});
        CHECK(cmd.end() == vk::Result::eSuccess);
        ++tick;
        const vk::TimelineSemaphoreSubmitInfo timeline_info{.signalSemaphoreValueCount = 1,
                                                            .pSignalSemaphoreValues = &tick};
        const vk::SubmitInfo submit{.pNext = &timeline_info,
                                    .commandBufferCount = 1,
                                    .pCommandBuffers = &cmd,
                                    .signalSemaphoreCount = 1,
                                    .pSignalSemaphores = &timeline};
        CHECK(gpu.queue.submit(submit) == vk::Result::eSuccess);
        const vk::SemaphoreWaitInfo wait{.semaphoreCount = 1, .pSemaphores = &timeline, .pValues = &tick};
        CHECK(device.waitSemaphores(wait, 5'000'000'000ull) == vk::Result::eSuccess);
        for (u32 i = 0; i < 2; ++i) {
            const auto* values = static_cast<const u32*>(outputs[i].mapped);
            const u32 base = 1000 * (round + 1) + 100 * i;
            CHECK(values[0] == base && values[63] == base + 63);
        }
    }

    device.freeCommandBuffers(pool, cmd);
    device.destroyPipeline(pipeline);
    device.destroyShaderModule(module);
    device.destroyPipelineLayout(layout);
    device.destroyDescriptorSetLayout(set_layout);
    gpu.Destroy(outputs[0]);
    gpu.Destroy(outputs[1]);
}

bool RequiresInt64(std::span<const u32> spirv) {
    constexpr u32 OpCapability = 17, CapabilityInt64 = 11;
    for (std::size_t at = 5; at < spirv.size() && spirv[at] >> 16; at += spirv[at] >> 16) {
        if ((spirv[at] & 0xffff) == OpCapability && spirv[at + 1] == CapabilityInt64) {
            return true;
        }
    }
    return false;
}

/// The renderer's fault shader and report reader, pass after pass as FaultManager runs them.
void TestFaultReport(Gpu& gpu, vk::CommandPool pool, vk::Semaphore timeline, u64& tick) {
    constexpr u32 Words = 128, Pages = Words * 32, PageBits = 30; // 30: addresses use both 32-bit halves
    constexpr u32 ReportBytes = VideoCore::MaxPageFaults * sizeof(u64);
    constexpr u32 Guard = 0xa5a5a5a5u;
    CHECK(!RequiresInt64(FAULT_BUFFER_PROCESS_COMP));

    const vk::Device device = gpu.device;
    std::array<vk::DescriptorSetLayoutBinding, 2> bindings;
    for (u32 i = 0; i < 2; ++i) {
        bindings[i] = {.binding = i,
                       .descriptorType = vk::DescriptorType::eStorageBuffer,
                       .descriptorCount = 1,
                       .stageFlags = vk::ShaderStageFlagBits::eCompute};
    }
    const vk::DescriptorSetLayout set_layout =
        device.createDescriptorSetLayout({.bindingCount = 2, .pBindings = bindings.data()}).value;
    const vk::PipelineLayout layout =
        device.createPipelineLayout({.setLayoutCount = 1, .pSetLayouts = &set_layout}).value;
    const vk::ShaderModule module = gpu.Module(FAULT_BUFFER_PROCESS_COMP);
    const std::array<u32, 2> constants{PageBits, VideoCore::MaxPageFaults};
    const std::array<vk::SpecializationMapEntry, 2> entries{{{0, 0, 4}, {1, 4, 4}}};
    const vk::SpecializationInfo specialization{.mapEntryCount = 2,
                                                .pMapEntries = entries.data(),
                                                .dataSize = sizeof(constants),
                                                .pData = constants.data()};
    const auto [pipeline_result, pipeline] = device.createComputePipeline(
        {}, {.stage = {.stage = vk::ShaderStageFlagBits::eCompute,
                       .module = module,
                       .pName = "main",
                       .pSpecializationInfo = &specialization},
             .layout = layout});
    CHECK(pipeline_result == vk::Result::eSuccess);

    Buffer faults = gpu.MakeBuffer(Words * 4, vk::BufferUsageFlagBits::eStorageBuffer);
    Buffer report = gpu.MakeBuffer(ReportBytes * 2, vk::BufferUsageFlagBits::eStorageBuffer);
    const vk::DescriptorPoolSize size{vk::DescriptorType::eStorageBuffer, 2};
    const vk::DescriptorPool descriptors =
        device.createDescriptorPool({.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size}).value;
    const vk::DescriptorSet set =
        device.allocateDescriptorSets({.descriptorPool = descriptors, .descriptorSetCount = 1, .pSetLayouts = &set_layout})
            .value.front();
    const std::array<vk::DescriptorBufferInfo, 2> infos{{{faults.buffer, 0, VK_WHOLE_SIZE}, {report.buffer, 0, ReportBytes}}};
    std::array<vk::WriteDescriptorSet, 2> writes;
    for (u32 i = 0; i < 2; ++i) {
        writes[i] = {.dstSet = set,
                     .dstBinding = i,
                     .descriptorCount = 1,
                     .descriptorType = vk::DescriptorType::eStorageBuffer,
                     .pBufferInfo = &infos[i]};
    }
    device.updateDescriptorSets(writes, {});
    const vk::CommandBuffer cmd =
        device.allocateCommandBuffers({.commandPool = pool, .commandBufferCount = 1}).value.front();

    auto* words = static_cast<u32*>(faults.mapped);
    auto* bytes = static_cast<u8*>(report.mapped);
    std::set<u64> reported;
    u32 duplicates = 0;
    const auto pass = [&] {
        std::memset(bytes, 0, ReportBytes);
        std::memset(bytes + ReportBytes, int(Guard & 0xff), ReportBytes);
        CHECK(cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}) == vk::Result::eSuccess);
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, layout, 0, set, {});
        cmd.dispatch(Words / 64, 1, 1);
        const vk::MemoryBarrier2 to_host{.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                                         .srcAccessMask = vk::AccessFlagBits2::eShaderWrite,
                                         .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                         .dstAccessMask = vk::AccessFlagBits2::eHostRead};
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &to_host});
        CHECK(cmd.end() == vk::Result::eSuccess);
        ++tick;
        const vk::TimelineSemaphoreSubmitInfo timeline_info{.signalSemaphoreValueCount = 1,
                                                            .pSignalSemaphoreValues = &tick};
        const vk::SubmitInfo submit{.pNext = &timeline_info,
                                    .commandBufferCount = 1,
                                    .pCommandBuffers = &cmd,
                                    .signalSemaphoreCount = 1,
                                    .pSignalSemaphores = &timeline};
        CHECK(gpu.queue.submit(submit) == vk::Result::eSuccess);
        const vk::SemaphoreWaitInfo wait{.semaphoreCount = 1, .pSemaphores = &timeline, .pValues = &tick};
        CHECK(device.waitSemaphores(wait, 5'000'000'000ull) == vk::Result::eSuccess);
        CHECK(*reinterpret_cast<const u32*>(bytes + ReportBytes) == Guard);
        CHECK(*reinterpret_cast<const u32*>(bytes + ReportBytes * 2 - 4) == Guard);
        return VideoCore::ReadFaultReport(reinterpret_cast<const std::uint64_t*>(bytes),
                                          [&](u64 address) { duplicates += !reported.insert(address).second; });
    };
    const auto request = [&](u32 count) {
        reported.clear();
        for (u32 i = 0; i < count; ++i) {
            const u32 page = Pages - 1 - i;
            words[page / 32] |= 1u << (page % 32);
        }
    };
    const auto pending = [&] {
        u32 bits = 0;
        for (u32 i = 0; i < Words; ++i) bits += std::popcount(words[i]);
        return bits;
    };
    const auto all_reported = [&](u32 count) {
        bool ok = reported.size() == count;
        for (u32 i = 0; i < count; ++i) ok &= reported.contains(u64(Pages - 1 - i) << PageBits);
        return ok;
    };

    CHECK(pass() == 0 && reported.empty() && pending() == 0);

    request(VideoCore::MaxReportedFaults);
    CHECK(pass() == VideoCore::MaxReportedFaults && all_reported(VideoCore::MaxReportedFaults) && pending() == 0);

    constexpr u32 Excess = 3000;
    request(Excess);
    CHECK(pass() > VideoCore::MaxReportedFaults);
    CHECK(reported.size() == VideoCore::MaxReportedFaults && pending() == Excess - VideoCore::MaxReportedFaults);
    CHECK(pass() > VideoCore::MaxReportedFaults && pending() == Excess - 2 * VideoCore::MaxReportedFaults);
    CHECK(pass() == Excess - 2 * VideoCore::MaxReportedFaults);
    CHECK(all_reported(Excess) && pending() == 0 && duplicates == 0);
    CHECK(pass() == 0);

    device.freeCommandBuffers(pool, cmd);
    device.destroyDescriptorPool(descriptors);
    device.destroyPipeline(pipeline);
    device.destroyShaderModule(module);
    device.destroyPipelineLayout(layout);
    device.destroyDescriptorSetLayout(set_layout);
    gpu.Destroy(faults);
    gpu.Destroy(report);
}

/// A compute shader around the recompiler's own get_bda_pointer: result[i] = get_bda_pointer(address[i]).
std::vector<u32> BdaPointerShader(u32 page_shift) {
    using Sirit::Id;
    Sirit::Module module{0x00010300};
    module.AddCapability(spv::Capability::Shader);
    module.AddCapability(spv::Capability::Int64);
    module.SetMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::GLSL450);
    const Id void_type = module.TypeVoid();
    const Id u1 = module.TypeBool();
    const Id u32_type = module.TypeUInt(32);
    const Id u64_type = module.TypeUInt(64);
    const Id uvec3 = module.TypeVector(u32_type, 3);
    const auto block = [&](Id element, u32 stride, u32 binding) {
        const Id array = module.TypeRuntimeArray(element);
        module.Decorate(array, spv::Decoration::ArrayStride, stride);
        const Id type = module.TypeStruct(array);
        module.Decorate(type, spv::Decoration::Block);
        module.MemberDecorate(type, 0, spv::Decoration::Offset, 0U);
        const Id variable = module.AddGlobalVariable(
            module.TypePointer(spv::StorageClass::StorageBuffer, type), spv::StorageClass::StorageBuffer);
        module.Decorate(variable, spv::Decoration::DescriptorSet, 0U);
        module.Decorate(variable, spv::Decoration::Binding, binding);
        return variable;
    };
    const Id addresses = block(u64_type, 8, 0);
    const Id u64_block_pointer = module.TypePointer(spv::StorageClass::StorageBuffer, u64_type);
    const Id u32_block_pointer = module.TypePointer(spv::StorageClass::StorageBuffer, u32_type);
    const Id fault_bits = block(u32_type, 4, 2);
    const Id invocation = module.AddGlobalVariable(
        module.TypePointer(spv::StorageClass::Input, uvec3), spv::StorageClass::Input);
    module.Decorate(invocation, spv::Decoration::BuiltIn, spv::BuiltIn::GlobalInvocationId);

    const Id function = Shader::Backend::SPIRV::DefineBdaPointerFunction(
        module, {.u1 = u1,
                 .u32_type = u32_type,
                 .u64_type = u64_type,
                 .page_table = addresses,
                 .page_table_element = u64_block_pointer,
                 .fault_bits = fault_bits,
                 .fault_bits_element = u32_block_pointer,
                 .page_shift = page_shift});

    const Id entry = module.OpFunction(void_type, spv::FunctionControlMask::MaskNone,
                                      module.TypeFunction(void_type));
    module.AddLabel();
    const Id id = module.OpCompositeExtract(u32_type, module.OpLoad(uvec3, invocation), 0U);
    // The table and the queries share one buffer: entries [0, pages), then queries, then results.
    const u32 pages = 1u << (Shader::GuestAddressBits - page_shift);
    const Id zero = module.Constant(u32_type, 0U);
    const auto element = [&](u32 first) {
        return module.OpAccessChain(u64_block_pointer, addresses, zero,
                                    module.OpIAdd(u32_type, id, module.Constant(u32_type, first)));
    };
    const Id query = module.OpLoad(u64_type, element(pages));
    module.OpStore(element(pages + kBdaQueries),
                   module.OpFunctionCall(u64_type, function, query));
    module.OpReturn();
    module.OpFunctionEnd();
    module.AddEntryPoint(spv::ExecutionModel::GLCompute, entry, "main", invocation);
    module.AddExecutionMode(entry, spv::ExecutionMode::LocalSize, 64U, 1U, 1U);
    return module.Assemble();
}

void TestBdaPointer(Gpu& gpu, vk::CommandPool pool, vk::Semaphore timeline, u64& tick) {
    constexpr u32 PageShift = 22;
    constexpr u32 Pages = 1u << (Shader::GuestAddressBits - PageShift);
    constexpr u32 FaultBytes = Pages / 8;
    constexpr u64 PageSize = u64{1} << PageShift, Limit = u64{1} << Shader::GuestAddressBits;
    constexpr u32 SharedPage = 5000, ResidentPage = 6000, TaggedPage = 7000;
    constexpr u64 ResidentAddress = 0x1234500000ull;

    const std::vector<u32> code = BdaPointerShader(PageShift);
    u32 atomics = 0;
    for (std::size_t at = 5; at < code.size() && code[at] >> 16; at += code[at] >> 16) {
        atomics += (code[at] & 0xffff) == 241; // OpAtomicOr
    }
    CHECK(atomics == 1);

    const vk::Device device = gpu.device;
    const std::array<vk::DescriptorSetLayoutBinding, 2> bindings{{
        {0, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eCompute},
        {2, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eCompute}}};
    const vk::DescriptorSetLayout set_layout =
        device.createDescriptorSetLayout({.bindingCount = 2, .pBindings = bindings.data()}).value;
    const vk::PipelineLayout layout =
        device.createPipelineLayout({.setLayoutCount = 1, .pSetLayouts = &set_layout}).value;
    const vk::ShaderModule module = gpu.Module(code);
    const auto [pipeline_result, pipeline] = device.createComputePipeline(
        {}, {.stage = {.stage = vk::ShaderStageFlagBits::eCompute, .module = module, .pName = "main"},
             .layout = layout});
    CHECK(pipeline_result == vk::Result::eSuccess);

    Buffer table = gpu.MakeBuffer((Pages + 2 * kBdaQueries) * sizeof(u64), vk::BufferUsageFlagBits::eStorageBuffer);
    // Twice the size: the second half catches a bit written past the last page.
    Buffer faults = gpu.MakeBuffer(FaultBytes * 2, vk::BufferUsageFlagBits::eStorageBuffer);
    auto* entries = static_cast<u64*>(table.mapped);
    u64* queries = entries + Pages;
    u64* results = queries + kBdaQueries;
    auto* words = static_cast<u32*>(faults.mapped);
    entries[ResidentPage] = ResidentAddress;

    // 1024 pages that share words 32 to a word, 1024 requests for one page, then the edges.
    std::vector<u32> expected(FaultBytes / 4);
    const auto mark = [&](u32 page) { expected[page / 32] |= 1u << (page % 32); };
    for (u32 i = 0; i < kBdaQueries; ++i) {
        queries[i] = Limit + i * PageSize; // rejected: outside the address space
    }
    for (u32 i = 0; i < 1024; ++i) {
        queries[i] = i * PageSize + 4;
        mark(i);
        queries[1024 + i] = SharedPage * PageSize;
    }
    mark(SharedPage);
    const std::array<u64, 7> edges{Limit - 4,
                                   Limit,
                                   (u64{1} << 41) + 3 * PageSize,
                                   u64{1} << 47,
                                   ~u64{0},
                                   (u64{0xffff} << Shader::GuestPointerBits) | (TaggedPage * PageSize),
                                   ResidentPage * PageSize + 0x1234};
    for (u32 i = 0; i < edges.size(); ++i) {
        queries[2048 + i] = edges[i];
    }
    mark(Pages - 1);
    mark(TaggedPage);

    const vk::DescriptorPoolSize size{vk::DescriptorType::eStorageBuffer, 2};
    const vk::DescriptorPool descriptors =
        device.createDescriptorPool({.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size}).value;
    const vk::DescriptorSet set =
        device.allocateDescriptorSets({.descriptorPool = descriptors, .descriptorSetCount = 1, .pSetLayouts = &set_layout})
            .value.front();
    const std::array<vk::DescriptorBufferInfo, 2> infos{{{table.buffer, 0, VK_WHOLE_SIZE}, {faults.buffer, 0, FaultBytes}}};
    const std::array<vk::WriteDescriptorSet, 2> writes{{
        {.dstSet = set, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = vk::DescriptorType::eStorageBuffer, .pBufferInfo = &infos[0]},
        {.dstSet = set, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = vk::DescriptorType::eStorageBuffer, .pBufferInfo = &infos[1]}}};
    device.updateDescriptorSets(writes, {});
    const vk::CommandBuffer cmd =
        device.allocateCommandBuffers({.commandPool = pool, .commandBufferCount = 1}).value.front();

    for (u32 round = 0; round < 4; ++round) {
        std::memset(words, 0, FaultBytes * 2);
        std::memset(results, 0xff, kBdaQueries * sizeof(u64));
        CHECK(cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}) == vk::Result::eSuccess);
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, layout, 0, set, {});
        cmd.dispatch(kBdaQueries / 64, 1, 1);
        const vk::MemoryBarrier2 to_host{.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                                         .srcAccessMask = vk::AccessFlagBits2::eShaderWrite,
                                         .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                         .dstAccessMask = vk::AccessFlagBits2::eHostRead};
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &to_host});
        CHECK(cmd.end() == vk::Result::eSuccess);
        ++tick;
        const vk::TimelineSemaphoreSubmitInfo timeline_info{.signalSemaphoreValueCount = 1,
                                                            .pSignalSemaphoreValues = &tick};
        const vk::SubmitInfo submit{.pNext = &timeline_info,
                                    .commandBufferCount = 1,
                                    .pCommandBuffers = &cmd,
                                    .signalSemaphoreCount = 1,
                                    .pSignalSemaphores = &timeline};
        CHECK(gpu.queue.submit(submit) == vk::Result::eSuccess);
        const vk::SemaphoreWaitInfo wait{.semaphoreCount = 1, .pSemaphores = &timeline, .pValues = &tick};
        CHECK(device.waitSemaphores(wait, 5'000'000'000ull) == vk::Result::eSuccess);

        CHECK(std::memcmp(words, expected.data(), FaultBytes) == 0);
        u32 past_the_end = 0;
        for (u32 i = FaultBytes / 4; i < FaultBytes / 2; ++i) past_the_end |= words[i];
        CHECK(past_the_end == 0);
        u32 non_null = 0;
        for (u32 i = 0; i < kBdaQueries; ++i) non_null += results[i] != 0;
        CHECK(non_null == 1 && results[2048 + edges.size() - 1] == ResidentAddress + 0x1234);
    }

    device.freeCommandBuffers(pool, cmd);
    device.destroyDescriptorPool(descriptors);
    device.destroyPipeline(pipeline);
    device.destroyShaderModule(module);
    device.destroyPipelineLayout(layout);
    device.destroyDescriptorSetLayout(set_layout);
    gpu.Destroy(table);
    gpu.Destroy(faults);
}

constexpr u32 kNanResults = 6;

/// A compute shader around the recompiler's NaN-safe float helpers: for each (a, b, c) it stores min(a, b),
/// max(a, b), min3, max3, med3 and the DX10 clamp of a.
std::vector<u32> NanSafeShader(u32 cases) {
    using Sirit::Id;
    namespace NanSafe = Shader::Backend::SPIRV::NanSafe;
    Sirit::Module module{0x00010300};
    module.AddCapability(spv::Capability::Shader);
    module.SetMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::GLSL450);
    const Id void_type = module.TypeVoid();
    const Id u1 = module.TypeBool();
    const Id u32_type = module.TypeUInt(32);
    const Id f32 = module.TypeFloat(32);
    const Id uvec3 = module.TypeVector(u32_type, 3);
    const Id array = module.TypeRuntimeArray(f32);
    module.Decorate(array, spv::Decoration::ArrayStride, 4U);
    const Id block = module.TypeStruct(array);
    module.Decorate(block, spv::Decoration::Block);
    module.MemberDecorate(block, 0, spv::Decoration::Offset, 0U);
    const Id values = module.AddGlobalVariable(module.TypePointer(spv::StorageClass::StorageBuffer, block),
                                               spv::StorageClass::StorageBuffer);
    module.Decorate(values, spv::Decoration::DescriptorSet, 0U);
    module.Decorate(values, spv::Decoration::Binding, 0U);
    const Id element_pointer = module.TypePointer(spv::StorageClass::StorageBuffer, f32);
    const Id invocation =
        module.AddGlobalVariable(module.TypePointer(spv::StorageClass::Input, uvec3), spv::StorageClass::Input);
    module.Decorate(invocation, spv::Decoration::BuiltIn, spv::BuiltIn::GlobalInvocationId);

    const Id entry =
        module.OpFunction(void_type, spv::FunctionControlMask::MaskNone, module.TypeFunction(void_type));
    module.AddLabel();
    const Id id = module.OpCompositeExtract(u32_type, module.OpLoad(uvec3, invocation), 0U);
    const Id zero_index = module.Constant(u32_type, 0U);
    const auto element = [&](Id index) { return module.OpAccessChain(element_pointer, values, zero_index, index); };
    const auto at = [&](u32 base, u32 stride, u32 offset) {
        return module.OpIAdd(u32_type, module.Constant(u32_type, base + offset),
                             module.OpIMul(u32_type, id, module.Constant(u32_type, stride)));
    };
    const Id a = module.OpLoad(f32, element(at(0, 3, 0)));
    const Id b = module.OpLoad(f32, element(at(0, 3, 1)));
    const Id c = module.OpLoad(f32, element(at(0, 3, 2)));
    const Id zero = module.Constant(f32, 0.0f);
    const Id one = module.Constant(f32, 1.0f);
    const std::array<Id, kNanResults> results{
        NanSafe::Min(module, f32, a, b),          NanSafe::Max(module, f32, a, b),
        NanSafe::Min3(module, f32, a, b, c),      NanSafe::Max3(module, f32, a, b, c),
        NanSafe::Med3(module, f32, u1, a, b, c),  NanSafe::Saturate(module, f32, zero, one, a)};
    for (u32 i = 0; i < kNanResults; ++i) {
        module.OpStore(element(at(cases * 3, kNanResults, i)), results[i]);
    }
    module.OpReturn();
    module.OpFunctionEnd();
    module.AddEntryPoint(spv::ExecutionModel::GLCompute, entry, "main", invocation);
    module.AddExecutionMode(entry, spv::ExecutionMode::LocalSize, 1U, 1U, 1U);
    return module.Assemble();
}

/// GCN V_MIN/MAX(3)_F32 return the operand that is not NaN; V_MED3_F32 is V_MIN3_F32 when any input is NaN;
/// the DX10 clamp turns NaN into 0.
std::array<float, kNanResults> GcnNanReference(float a, float b, float c) {
    const auto min = [](float x, float y) { return std::isnan(x) ? y : std::isnan(y) ? x : std::fmin(x, y); };
    const auto max = [](float x, float y) { return std::isnan(x) ? y : std::isnan(y) ? x : std::fmax(x, y); };
    const float min3 = min(a, min(b, c));
    const bool any_nan = std::isnan(a) || std::isnan(b) || std::isnan(c);
    const float med3 = any_nan ? min3 : std::fmax(std::fmin(a, b), std::fmin(std::fmax(a, b), c));
    const float saturate = std::isnan(a) ? 0.0f : std::fmin(std::fmax(a, 0.0f), 1.0f);
    return {min(a, b), max(a, b), min3, max(a, max(b, c)), med3, saturate};
}

/// The NaN-safe helpers the recompiler emits for float min, max, min3, max3, med3 and the clamp modifier.
void TestNanSafeFloatOps(Gpu& gpu, vk::CommandPool pool, vk::Semaphore timeline, u64& tick) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const std::vector<std::array<float, 3>> cases{
        {1.0f, 2.0f, 3.0f},   {3.0f, 1.0f, 2.0f},  {2.0f, 3.0f, 1.0f},   {-4.0f, 0.5f, 0.25f},
        {nan, 2.0f, 3.0f},    {2.0f, nan, 3.0f},   {2.0f, 3.0f, nan},    {nan, 3.0f, 2.0f},
        {nan, nan, 3.0f},     {nan, 3.0f, nan},    {3.0f, nan, nan},     {nan, nan, nan},
        {-nan, 1.0f, 2.0f},   {inf, -inf, 0.0f},   {-inf, 5.0f, inf},    {nan, inf, -inf},
        {-0.0f, 0.0f, 1.0f},  {0.0f, -0.0f, -1.0f}, {1.5f, 0.0f, 0.0f},  {-0.5f, 0.0f, 0.0f},
        {inf, 0.0f, 0.0f},    {-inf, 0.0f, 0.0f},  {0.25f, nan, nan},    {1.0f, 1.0f, 1.0f},
    };
    const u32 count = u32(cases.size());
    const vk::Device device = gpu.device;
    const vk::DescriptorSetLayoutBinding binding{0, vk::DescriptorType::eStorageBuffer, 1,
                                                 vk::ShaderStageFlagBits::eCompute};
    const vk::DescriptorSetLayout set_layout =
        device.createDescriptorSetLayout({.bindingCount = 1, .pBindings = &binding}).value;
    const vk::PipelineLayout layout =
        device.createPipelineLayout({.setLayoutCount = 1, .pSetLayouts = &set_layout}).value;
    const vk::ShaderModule module = gpu.Module(NanSafeShader(count));
    const auto [pipeline_result, pipeline] = device.createComputePipeline(
        {}, {.stage = {.stage = vk::ShaderStageFlagBits::eCompute, .module = module, .pName = "main"},
             .layout = layout});
    CHECK(pipeline_result == vk::Result::eSuccess);

    Buffer values = gpu.MakeBuffer(count * (3 + kNanResults) * sizeof(float), vk::BufferUsageFlagBits::eStorageBuffer);
    auto* data = static_cast<float*>(values.mapped);
    for (u32 i = 0; i < count; ++i) {
        std::memcpy(data + i * 3, cases[i].data(), sizeof(cases[i]));
    }
    float* results = data + count * 3;
    std::fill(results, results + count * kNanResults, 12345.0f);

    const vk::DescriptorPoolSize size{vk::DescriptorType::eStorageBuffer, 1};
    const vk::DescriptorPool descriptors =
        device.createDescriptorPool({.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size}).value;
    const vk::DescriptorSet set =
        device.allocateDescriptorSets({.descriptorPool = descriptors, .descriptorSetCount = 1, .pSetLayouts = &set_layout})
            .value.front();
    const vk::DescriptorBufferInfo info{values.buffer, 0, VK_WHOLE_SIZE};
    device.updateDescriptorSets(vk::WriteDescriptorSet{.dstSet = set, .dstBinding = 0, .descriptorCount = 1,
                                                       .descriptorType = vk::DescriptorType::eStorageBuffer,
                                                       .pBufferInfo = &info},
                                {});
    const vk::CommandBuffer cmd =
        device.allocateCommandBuffers({.commandPool = pool, .commandBufferCount = 1}).value.front();
    CHECK(cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}) == vk::Result::eSuccess);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, layout, 0, set, {});
    cmd.dispatch(count, 1, 1);
    const vk::MemoryBarrier2 to_host{.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                                     .srcAccessMask = vk::AccessFlagBits2::eShaderWrite,
                                     .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                     .dstAccessMask = vk::AccessFlagBits2::eHostRead};
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &to_host});
    CHECK(cmd.end() == vk::Result::eSuccess);
    ++tick;
    const vk::TimelineSemaphoreSubmitInfo timeline_info{.signalSemaphoreValueCount = 1, .pSignalSemaphoreValues = &tick};
    const vk::SubmitInfo submit{.pNext = &timeline_info,
                                .commandBufferCount = 1,
                                .pCommandBuffers = &cmd,
                                .signalSemaphoreCount = 1,
                                .pSignalSemaphores = &timeline};
    CHECK(gpu.queue.submit(submit) == vk::Result::eSuccess);
    const vk::SemaphoreWaitInfo wait{.semaphoreCount = 1, .pSemaphores = &timeline, .pValues = &tick};
    CHECK(device.waitSemaphores(wait, 5'000'000'000ull) == vk::Result::eSuccess);

    // The sign of a zero result is not compared: SPIR-V leaves it open without SignedZeroInfNanPreserve.
    static constexpr const char* kOps[kNanResults] = {"min", "max", "min3", "max3", "med3", "clamp"};
    u32 mismatches = 0;
    for (u32 i = 0; i < count; ++i) {
        const auto expected = GcnNanReference(cases[i][0], cases[i][1], cases[i][2]);
        for (u32 op = 0; op < kNanResults; ++op) {
            const float got = results[i * kNanResults + op];
            const bool same = std::isnan(expected[op]) ? std::isnan(got) : got == expected[op];
            if (!same) {
                ++mismatches;
                std::printf("  NaN-safe %s(%g, %g, %g): got %g, GCN gives %g\n", kOps[op], cases[i][0], cases[i][1],
                            cases[i][2], got, expected[op]);
            }
        }
    }
    std::printf("  NaN-safe float min/max/min3/max3/med3/clamp: %u case(s), %u mismatch(es)\n", count, mismatches);
    CHECK(mismatches == 0);

    device.freeCommandBuffers(pool, cmd);
    device.destroyDescriptorPool(descriptors);
    device.destroyPipeline(pipeline);
    device.destroyShaderModule(module);
    device.destroyPipelineLayout(layout);
    device.destroyDescriptorSetLayout(set_layout);
    gpu.Destroy(values);
}

void TestBufferRequirements(Gpu& gpu) {
    const vk::BufferCreateInfo info{.size = 1 << 20,
                                    .usage = vk::BufferUsageFlagBits::eStorageBuffer |
                                             vk::BufferUsageFlagBits::eTransferDst};
    const vk::DeviceBufferMemoryRequirements query{.pCreateInfo = &info};
    const vk::MemoryRequirements by_info = gpu.device.getBufferMemoryRequirements(query).memoryRequirements;
    const vk::Buffer buffer = gpu.device.createBuffer(info).value;
    const vk::MemoryRequirements by_buffer = gpu.device.getBufferMemoryRequirements(buffer);
    gpu.device.destroyBuffer(buffer);
    CHECK(by_info.size == by_buffer.size && by_info.alignment == by_buffer.alignment &&
          by_info.memoryTypeBits == by_buffer.memoryTypeBits);
}

/// The features and extensions the scenario's operations need, with the profile's own structures.
bool CreateDevice(vk::PhysicalDevice physical, const Decision& decision, u32 family, vk::Device& device) {
    std::vector<const char*> extensions;
    for (const std::string& extension : decision.extensions) {
        extensions.push_back(extension.c_str());
    }
    const float priority = 1.0f;
    const vk::DeviceQueueCreateInfo queue{.queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority};
    vk::PhysicalDeviceFeatures2 base{};
    base.features.tessellationShader = physical.getFeatures().tessellationShader;
    base.features.geometryShader = physical.getFeatures().geometryShader;
    base.features.shaderInt64 = physical.getFeatures().shaderInt64;
    vk::PhysicalDeviceVulkan12Features v12{.separateDepthStencilLayouts = true, .timelineSemaphore = true};
    vk::PhysicalDeviceTimelineSemaphoreFeatures timeline{.timelineSemaphore = true};
    vk::PhysicalDeviceSeparateDepthStencilLayoutsFeatures layouts{.separateDepthStencilLayouts = true};
    vk::PhysicalDeviceDynamicRenderingFeatures rendering{.dynamicRendering = true};
    vk::PhysicalDeviceSynchronization2Features sync2{.synchronization2 = true};
    void** tail = &base.pNext;
    const auto add = [&](auto& next) {
        *tail = &next;
        tail = &next.pNext;
    };
    if (decision.api_version >= Api12) {
        add(v12);
    } else {
        add(timeline);
        add(layouts);
    }
    if (decision.rendering == RenderingPath::Khr) {
        add(rendering);
    }
    if (decision.sync == SyncPath::Khr) {
        add(sync2);
    }
    vk::PhysicalDeviceVertexInputDynamicStateFeaturesEXT dynamic_input{.vertexInputDynamicState = true};
    if (HasVertexInputDynamicState(physical)) {
        extensions.push_back(VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME);
        add(dynamic_input);
    }
    vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT dynamic_state{.extendedDynamicState = true};
    if (decision.extended_dynamic_state) {
        add(dynamic_state);
    }
    const vk::DeviceCreateInfo info{.pNext = &base,
                                    .queueCreateInfoCount = 1,
                                    .pQueueCreateInfos = &queue,
                                    .enabledExtensionCount = u32(extensions.size()),
                                    .ppEnabledExtensionNames = extensions.data()};
    auto [result, created] = physical.createDevice(info);
    if (result != vk::Result::eSuccess) {
        std::printf("  device creation failed: %s\n", vk::to_string(result).c_str());
        return false;
    }
    device = created;
    return true;
}

enum class Outcome { Pass, Fail, Skip };

Outcome Run(const Scenario& scenario, vk::detail::DynamicLoader& loader) {
    const int failures_before = g_failures;
    VULKAN_HPP_DEFAULT_DISPATCHER.init(loader.getProcAddress<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr"));
    const u32 loader_version = Vulkan::Compat::LoaderVersion();
    const u32 instance_version = InstanceApiFor(scenario.profile, loader_version);
    if (loader_version < VK_API_VERSION_1_1) {
        std::printf("  SKIPPED: Vulkan loader %u.%u\n", ApiMajor(loader_version), ApiMinor(loader_version));
        return Outcome::Skip;
    }
    const char* validation = "VK_LAYER_KHRONOS_validation";
    const bool validate = std::getenv("DCP_VULKAN_TEST_NO_VALIDATION") == nullptr && HasLayer(validation);
    const char* debug_utils = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    const vk::ApplicationInfo app{.pApplicationName = "dcp-vulkan-compat-gpu-tests", .apiVersion = instance_version};
    const auto [instance_result, instance] = vk::createInstance({.pApplicationInfo = &app,
                                                                 .enabledLayerCount = validate ? 1u : 0u,
                                                                 .ppEnabledLayerNames = &validation,
                                                                 .enabledExtensionCount = validate ? 1u : 0u,
                                                                 .ppEnabledExtensionNames = &debug_utils});
    if (instance_result != vk::Result::eSuccess) {
        std::printf("  SKIPPED: no Vulkan instance (%s)\n", vk::to_string(instance_result).c_str());
        return Outcome::Skip;
    }
    VULKAN_HPP_DEFAULT_DISPATCHER.init(instance);
    vk::DebugUtilsMessengerEXT messenger{};
    if (validate) {
        messenger = instance
                        .createDebugUtilsMessengerEXT(
                            {.messageSeverity = vk::DebugUtilsMessageSeverityFlagBitsEXT::eError,
                             .messageType = vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation |
                                            vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral,
                             .pfnUserCallback = &OnValidation})
                        .value;
    }
    g_validation_errors = 0;

    Outcome outcome = Outcome::Skip;
    vk::PhysicalDevice chosen{};
    // The first hardware device, else a software one.
    for (const vk::PhysicalDevice physical : instance.enumeratePhysicalDevices().value) {
        if (!chosen) {
            chosen = physical;
        }
        if (physical.getProperties().deviceType != vk::PhysicalDeviceType::eCpu) {
            chosen = physical;
            break;
        }
    }
    if (!chosen) {
        std::printf("  SKIPPED: no Vulkan device\n");
    } else {
        const DeviceInfo info = Vulkan::Compat::QueryDeviceInfo(chosen, loader_version, instance_version);
        const Decision decision = Evaluate(info, scenario.profile, scenario.overrides);
        std::printf("  device %s (Vulkan %u.%u), validation %s\n  %s\n", info.name.c_str(),
                    ApiMajor(info.device_version), ApiMinor(info.device_version), validate ? "on" : "not installed",
                    Summary(decision).c_str());
        if (decision.supported) {
            // The profile's property structures report float controls exactly as the device's own structure does.
            vk::PhysicalDeviceFloatControlsProperties direct{};
            vk::PhysicalDeviceProperties2 base{.pNext = &direct};
            chosen.getProperties2(&base);
            const auto compat = Vulkan::Compat::QueryProperties(chosen, info, decision).vk12;
            CHECK(compat.shaderDenormFlushToZeroFloat32 == direct.shaderDenormFlushToZeroFloat32);
            CHECK(compat.shaderDenormPreserveFloat32 == direct.shaderDenormPreserveFloat32);
            CHECK(compat.shaderRoundingModeRTZFloat32 == direct.shaderRoundingModeRTZFloat32);
            CHECK(compat.shaderSignedZeroInfNanPreserveFloat32 == direct.shaderSignedZeroInfNanPreserveFloat32);
            CHECK(compat.denormBehaviorIndependence == direct.denormBehaviorIndependence);
            std::printf("  float controls: fp32 denorm flush %u, preserve %u, rtz %u\n",
                        u32(direct.shaderDenormFlushToZeroFloat32), u32(direct.shaderDenormPreserveFloat32),
                        u32(direct.shaderRoundingModeRTZFloat32));
        }
        u32 family = ~0u;
        const auto families = chosen.getQueueFamilyProperties();
        for (u32 i = 0; i < families.size(); ++i) {
            if (families[i].queueFlags & vk::QueueFlagBits::eGraphics) {
                family = i;
            }
        }
        vk::Device device{};
        if (!decision.supported) {
            std::printf("  SKIPPED: the device cannot run this profile\n");
        } else if (CreateDevice(chosen, decision, family, device)) {
            VULKAN_HPP_DEFAULT_DISPATCHER.init(device);
            {
                Vulkan::Compat::Runtime runtime{decision, device,
                                                {.geometry_shader = bool(chosen.getFeatures().geometryShader),
                                                 .tessellation_shader = bool(chosen.getFeatures().tessellationShader)}};
                runtime.Install();
                Gpu gpu{chosen, device, family};
                const vk::SemaphoreTypeCreateInfo timeline_type{.semaphoreType = vk::SemaphoreType::eTimeline};
                const vk::Semaphore timeline = device.createSemaphore({.pNext = &timeline_type}).value;
                const vk::CommandPool pool =
                    device.createCommandPool({.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
                                              .queueFamilyIndex = family})
                        .value;
                u64 tick = 0;
                vk::Format depth_format = vk::Format::eD32Sfloat;
                if (!(chosen.getFormatProperties(depth_format).optimalTilingFeatures &
                      vk::FormatFeatureFlagBits::eDepthStencilAttachment)) {
                    depth_format = vk::Format::eD16Unorm;
                }
                TestRendering(gpu, pool, timeline, tick, depth_format);
                if (chosen.getFeatures().tessellationShader) {
                    TestRectQuadTessellation(gpu, pool, timeline, tick);
                } else {
                    std::printf("  rect and quad lists: no tessellation shaders on this device\n");
                }
                TestQuadListInterpolation(gpu, pool, timeline, tick, chosen.getFeatures().tessellationShader,
                                          chosen.getFeatures().geometryShader);
                TestVertexInputScenes(gpu, pool, timeline, tick, info, decision.extended_dynamic_state,
                                      chosen.getFeatures().tessellationShader);
                TestDescriptors(gpu, pool, timeline, tick);
                TestFaultReport(gpu, pool, timeline, tick);
                if (chosen.getFeatures().shaderInt64) {
                    TestBdaPointer(gpu, pool, timeline, tick);
                } else {
                    std::printf("  guest pointer lookup: no shaderInt64 on this device\n");
                }
                TestNanSafeFloatOps(gpu, pool, timeline, tick);
                TestBufferRequirements(gpu);
                CHECK(device.waitIdle() == vk::Result::eSuccess);
                device.destroyCommandPool(pool);
                device.destroySemaphore(timeline);
            }
            device.destroy();
            outcome = Outcome::Pass;
        } else {
            CHECK(false);
        }
    }
    if (messenger) {
        instance.destroyDebugUtilsMessengerEXT(messenger);
    }
    instance.destroy();
    if (g_validation_errors) {
        std::printf("  %d validation error(s)\n", g_validation_errors);
        g_failures += g_validation_errors;
    }
    if (outcome == Outcome::Pass && g_failures != failures_before) {
        outcome = Outcome::Fail;
    }
    return outcome;
}

void TestSyntheticDispatchValidation() {
    auto dummy = [] {};
    const auto fn = [&](auto& field) {
        using Fn = std::remove_reference_t<decltype(field)>;
        field = reinterpret_cast<Fn>(+dummy);
    };
    vk::detail::DispatchLoaderDynamic d{};
    fn(d.vkCreateCommandPool);
    fn(d.vkAllocateCommandBuffers);
    fn(d.vkBeginCommandBuffer);
    fn(d.vkEndCommandBuffer);
    fn(d.vkCmdPipelineBarrier);
    fn(d.vkCmdBeginRenderPass);
    fn(d.vkCmdEndRenderPass);
    fn(d.vkCreateFramebuffer);
    fn(d.vkCreateDescriptorPool);
    fn(d.vkAllocateDescriptorSets);
    fn(d.vkUpdateDescriptorSets);
    fn(d.vkCmdBindDescriptorSets);
    fn(d.vkCreateGraphicsPipelines);
    fn(d.vkCreateBuffer);
    fn(d.vkGetBufferMemoryRequirements2);
    fn(d.vkCreateImage);
    fn(d.vkCreateImageView);
    fn(d.vkQueueSubmit);
    fn(d.vkCreateRenderPass2KHR);
    fn(d.vkGetSemaphoreCounterValueKHR);
    fn(d.vkWaitSemaphoresKHR);
    fn(d.vkSignalSemaphoreKHR);
    fn(d.vkGetBufferDeviceAddressKHR);

    Decision mali{};
    mali.supported = true;
    mali.api_version = Api11;
    mali.rendering = RenderingPath::RenderPass;
    mali.sync = SyncPath::Legacy;
    mali.descriptors = DescriptorPath::Sets;
    mali.extended_dynamic_state = false;
    mali.extended_dynamic_state2 = false;

    // Optional debug-utils pointers remain null and must not fail validation.
    CHECK(d.vkSetDebugUtilsObjectNameEXT == nullptr);
    CHECK(d.vkCmdBeginDebugUtilsLabelEXT == nullptr);
    CHECK(Vulkan::Compat::ValidateDispatch(mali, d).empty());

    // Missing required Vulkan 1.1 KHR entry point fails cleanly with its name.
    d.vkWaitSemaphoresKHR = nullptr;
    const std::string missing_sem = Vulkan::Compat::ValidateDispatch(mali, d);
    CHECK(missing_sem.find("vkWaitSemaphoresKHR") != std::string::npos);
    fn(d.vkWaitSemaphoresKHR);

    // Core Vulkan 1.3 requires core dynamic rendering and sync2 entry points.
    Decision vk13{};
    vk13.supported = true;
    vk13.api_version = Api13;
    vk13.rendering = RenderingPath::Core;
    vk13.sync = SyncPath::Core;
    vk13.descriptors = DescriptorPath::Push;
    vk13.extended_dynamic_state = true;
    vk13.extended_dynamic_state2 = true;
    const std::string missing_13 = Vulkan::Compat::ValidateDispatch(vk13, d);
    CHECK(missing_13.find("vkCmdBeginRendering") != std::string::npos);
    CHECK(missing_13.find("vkCmdPipelineBarrier2") != std::string::npos);
}

} // namespace

int main() {
    TestSyntheticDispatchValidation();
    vk::detail::DynamicLoader loader;
    if (!loader.success()) {
        std::printf("GROUP|vertex-input-gpu|SKIPPED\n");
        std::printf("vulkan compat gpu tests: SKIPPED (no Vulkan loader)\n");
        return 0;
    }
    const Scenario scenarios[] = {
        {"vulkan12-render-pass-legacy-sync-descriptor-sets", Profile::Vulkan12, ParseOverrides("all")},
        {"vulkan11-render-pass-legacy-sync-descriptor-sets", Profile::Vulkan11, ParseOverrides("all")},
        {"vulkan12-extensions", Profile::Vulkan12, {}},
        {"vulkan11-extensions", Profile::Vulkan11, {}},
    };
    int passed = 0, failed = 0, skipped = 0;
    for (const Scenario& scenario : scenarios) {
        std::printf("scenario %s\n", scenario.name);
        switch (Run(scenario, loader)) {
        case Outcome::Pass:
            ++passed;
            std::printf("GROUP|vulkan-compat-gpu-%s|PASS\n", scenario.name);
            break;
        case Outcome::Fail:
            ++failed;
            std::printf("GROUP|vulkan-compat-gpu-%s|FAIL\n", scenario.name);
            break;
        case Outcome::Skip:
            ++skipped;
            std::printf("GROUP|vulkan-compat-gpu-%s|SKIPPED\n", scenario.name);
            break;
        }
    }
    std::printf("GROUP|vertex-input-gpu|%s\n", g_vertex_input.failures != 0    ? "FAIL"
                                               : g_vertex_input.scenarios != 0 ? "PASS"
                                                                               : "SKIPPED");
    std::printf("vulkan compat gpu tests: %d scenarios, %d passed, %d failed, %d skipped; %d checks, %d failed\n",
                int(std::size(scenarios)), passed, failed, skipped, g_checks, g_failures);
    return failed || g_failures ? 1 : 0;
}
