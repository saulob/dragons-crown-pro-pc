// SPDX-License-Identifier: GPL-2.0-or-later
// Dynamic rendering expressed as single-subpass render passes, for devices without
// VK_KHR_dynamic_rendering. Pure description logic; vk_compat_device.cpp creates the objects.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vulkan/vulkan_core.h>

namespace VulkanCompat::RenderPass {

constexpr uint32_t MaxColorAttachments = 8;

inline bool HasDepth(VkFormat format) {
    switch (format) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return true;
    default:
        return false;
    }
}

inline bool HasStencil(VkFormat format) {
    switch (format) {
    case VK_FORMAT_S8_UINT:
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return true;
    default:
        return false;
    }
}

/// Layouts that name one aspect of a depth/stencil image.
inline bool IsDepthOnlyLayout(VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL || layout == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
}
inline bool IsStencilOnlyLayout(VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_STENCIL_ATTACHMENT_OPTIMAL ||
           layout == VK_IMAGE_LAYOUT_STENCIL_READ_ONLY_OPTIMAL;
}

struct Attachment {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    VkAttachmentStoreOp store = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    VkImageLayout stencil_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkAttachmentLoadOp stencil_load = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    VkAttachmentStoreOp stencil_store = VK_ATTACHMENT_STORE_OP_DONT_CARE;

    bool Used() const {
        return format != VK_FORMAT_UNDEFINED;
    }
    bool operator==(const Attachment& other) const {
        return std::memcmp(this, &other, sizeof(Attachment)) == 0;
    }
};

/// One render pass. A pipeline-compatibility pass (`compatible_only`) has fixed layouts and
/// DONT_CARE operations: compatibility only depends on formats and sample counts.
struct Desc {
    std::array<Attachment, MaxColorAttachments> colors{};
    Attachment depth_stencil{};
    uint32_t color_count = 0;
    bool compatible_only = false;

    bool operator==(const Desc& other) const {
        return color_count == other.color_count && compatible_only == other.compatible_only &&
               depth_stencil == other.depth_stencil && colors == other.colors;
    }
    /// The stencil aspect's layout differs from the attachment layout and needs
    /// VkAttachmentDescriptionStencilLayout.
    bool SeparateStencilLayout() const {
        return depth_stencil.Used() && HasDepth(depth_stencil.format) && HasStencil(depth_stencil.format) &&
               depth_stencil.stencil_layout != depth_stencil.layout;
    }
};

struct DescHash {
    size_t operator()(const Desc& desc) const {
        uint64_t hash = 1469598103934665603ull;
        const auto mix = [&](const void* data, size_t size) {
            const auto* bytes = static_cast<const unsigned char*>(data);
            for (size_t i = 0; i < size; ++i) {
                hash = (hash ^ bytes[i]) * 1099511628211ull;
            }
        };
        mix(&desc.color_count, sizeof(desc.color_count));
        mix(desc.colors.data(), sizeof(Attachment) * desc.color_count);
        mix(&desc.depth_stencil, sizeof(desc.depth_stencil));
        mix(&desc.compatible_only, sizeof(desc.compatible_only));
        return size_t(hash);
    }
};

struct ViewInfo {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
};

struct BeginDesc {
    Desc desc{};
    /// Views in attachment order (used colour slots, then depth/stencil).
    std::array<VkImageView, MaxColorAttachments + 1> views{};
    std::array<VkClearValue, MaxColorAttachments + 1> clears{};
    uint32_t attachment_count = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t layers = 1;
    /// Empty when the rendering can be expressed as a render pass.
    std::string unsupported;
};

/// `lookup` returns the format and sample count a view was created with.
inline BeginDesc DescribeBegin(const VkRenderingInfo& info, const std::function<ViewInfo(VkImageView)>& lookup) {
    BeginDesc out;
    if (info.pNext) {
        out.unsupported = "VkRenderingInfo pNext structures";
        return out;
    }
    if (info.flags & (VK_RENDERING_SUSPENDING_BIT | VK_RENDERING_RESUMING_BIT)) {
        out.unsupported = "suspending or resuming rendering";
        return out;
    }
    if (info.viewMask != 0) {
        out.unsupported = "multiview rendering";
        return out;
    }
    if (info.colorAttachmentCount > MaxColorAttachments) {
        out.unsupported = "more than 8 color attachments";
        return out;
    }
    out.width = uint32_t(info.renderArea.offset.x) + info.renderArea.extent.width;
    out.height = uint32_t(info.renderArea.offset.y) + info.renderArea.extent.height;
    out.layers = info.layerCount ? info.layerCount : 1;
    out.desc.color_count = info.colorAttachmentCount;
    for (uint32_t i = 0; i < info.colorAttachmentCount; ++i) {
        const VkRenderingAttachmentInfo& color = info.pColorAttachments[i];
        if (color.imageView == VK_NULL_HANDLE) {
            continue;
        }
        if (color.resolveMode != VK_RESOLVE_MODE_NONE) {
            out.unsupported = "attachment resolves";
            return out;
        }
        const ViewInfo view = lookup(color.imageView);
        out.desc.colors[i] = {
            .format = view.format,
            .samples = view.samples,
            .layout = color.imageLayout,
            .load = color.loadOp,
            .store = color.storeOp,
        };
        out.views[out.attachment_count] = color.imageView;
        out.clears[out.attachment_count] = color.clearValue;
        ++out.attachment_count;
    }

    const VkRenderingAttachmentInfo* depth = info.pDepthAttachment;
    const VkRenderingAttachmentInfo* stencil = info.pStencilAttachment;
    if (depth && depth->imageView == VK_NULL_HANDLE) {
        depth = nullptr;
    }
    if (stencil && stencil->imageView == VK_NULL_HANDLE) {
        stencil = nullptr;
    }
    if (!depth && !stencil) {
        return out;
    }
    if (depth && stencil && depth->imageView != stencil->imageView) {
        out.unsupported = "different depth and stencil views";
        return out;
    }
    if ((depth && depth->resolveMode != VK_RESOLVE_MODE_NONE) ||
        (stencil && stencil->resolveMode != VK_RESOLVE_MODE_NONE)) {
        out.unsupported = "attachment resolves";
        return out;
    }
    const VkImageView view_handle = depth ? depth->imageView : stencil->imageView;
    const ViewInfo view = lookup(view_handle);
    Attachment ds{.format = view.format, .samples = view.samples};
    const bool format_depth = HasDepth(view.format);
    const bool format_stencil = HasStencil(view.format);
    // An aspect the rendering leaves out is loaded and stored back unchanged in the other
    // aspect's layout; that is only sound when the layout covers both aspects.
    const VkImageLayout depth_layout = depth ? depth->imageLayout : stencil->imageLayout;
    const VkImageLayout stencil_layout = stencil ? stencil->imageLayout : depth->imageLayout;
    if ((format_depth && !depth && IsStencilOnlyLayout(stencil_layout)) ||
        (format_stencil && !stencil && IsDepthOnlyLayout(depth_layout))) {
        out.unsupported = "an aspect left out with a single-aspect layout";
        return out;
    }
    ds.layout = format_depth ? depth_layout : stencil_layout;
    ds.load = depth ? depth->loadOp : VK_ATTACHMENT_LOAD_OP_LOAD;
    ds.store = depth ? depth->storeOp : VK_ATTACHMENT_STORE_OP_STORE;
    ds.stencil_layout = format_stencil ? stencil_layout : ds.layout;
    ds.stencil_load = stencil ? stencil->loadOp : VK_ATTACHMENT_LOAD_OP_LOAD;
    ds.stencil_store = stencil ? stencil->storeOp : VK_ATTACHMENT_STORE_OP_STORE;
    if (!format_depth) {
        ds.load = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        ds.store = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    if (!format_stencil) {
        ds.stencil_load = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        ds.stencil_store = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    out.desc.depth_stencil = ds;
    VkClearValue clear{};
    clear.depthStencil.depth = depth ? depth->clearValue.depthStencil.depth : 0.0f;
    clear.depthStencil.stencil = stencil ? stencil->clearValue.depthStencil.stencil : 0u;
    out.views[out.attachment_count] = view_handle;
    out.clears[out.attachment_count] = clear;
    ++out.attachment_count;
    return out;
}

/// The render pass a pipeline created for dynamic rendering is compatible with. Sample counts come
/// from VkAttachmentSampleCountInfoAMD when the pipeline has one, else its rasterization samples.
inline Desc DescribePipeline(const VkPipelineRenderingCreateInfo& rendering,
                             VkSampleCountFlagBits rasterization_samples,
                             const VkAttachmentSampleCountInfoAMD* mixed_samples) {
    Desc desc;
    desc.compatible_only = true;
    desc.color_count = std::min(rendering.colorAttachmentCount, MaxColorAttachments);
    for (uint32_t i = 0; i < desc.color_count; ++i) {
        const VkFormat format = rendering.pColorAttachmentFormats ? rendering.pColorAttachmentFormats[i]
                                                                  : VK_FORMAT_UNDEFINED;
        if (format == VK_FORMAT_UNDEFINED) {
            continue;
        }
        const VkSampleCountFlagBits samples =
            mixed_samples && mixed_samples->pColorAttachmentSamples && i < mixed_samples->colorAttachmentCount
                ? mixed_samples->pColorAttachmentSamples[i]
                : rasterization_samples;
        desc.colors[i] = {
            .format = format,
            .samples = samples,
            .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        };
    }
    const VkFormat ds_format = rendering.depthAttachmentFormat != VK_FORMAT_UNDEFINED
                                   ? rendering.depthAttachmentFormat
                                   : rendering.stencilAttachmentFormat;
    if (ds_format != VK_FORMAT_UNDEFINED) {
        const VkSampleCountFlagBits samples =
            mixed_samples && mixed_samples->depthStencilAttachmentSamples
                ? mixed_samples->depthStencilAttachmentSamples
                : rasterization_samples;
        desc.depth_stencil = {
            .format = ds_format,
            .samples = samples,
            .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .stencil_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        };
    }
    return desc;
}

/// The pass that only fixes formats and sample counts: framebuffers are made for it, and so serve
/// every pass compatible with it.
inline Desc CompatibleOnly(const Desc& desc) {
    Desc out;
    out.compatible_only = true;
    out.color_count = desc.color_count;
    for (uint32_t i = 0; i < desc.color_count; ++i) {
        if (desc.colors[i].Used()) {
            out.colors[i] = {.format = desc.colors[i].format,
                             .samples = desc.colors[i].samples,
                             .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        }
    }
    if (desc.depth_stencil.Used()) {
        out.depth_stencil = {.format = desc.depth_stencil.format,
                             .samples = desc.depth_stencil.samples,
                             .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                             .stencil_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    }
    return out;
}

/// Render pass compatibility (Vulkan spec, "Render Pass Compatibility"): matching formats and
/// sample counts per attachment reference, unused slots matching unused slots.
inline bool Compatible(const Desc& a, const Desc& b) {
    const uint32_t count = std::max(a.color_count, b.color_count);
    for (uint32_t i = 0; i < count; ++i) {
        const Attachment none{};
        const Attachment& x = i < a.color_count ? a.colors[i] : none;
        const Attachment& y = i < b.color_count ? b.colors[i] : none;
        if (x.Used() != y.Used() || (x.Used() && (x.format != y.format || x.samples != y.samples))) {
            return false;
        }
    }
    const Attachment& x = a.depth_stencil;
    const Attachment& y = b.depth_stencil;
    return x.Used() == y.Used() && (!x.Used() || (x.format == y.format && x.samples == y.samples));
}

} // namespace VulkanCompat::RenderPass
