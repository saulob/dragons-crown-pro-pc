// SPDX-License-Identifier: GPL-2.0-or-later
// synchronization2 barriers expressed with Vulkan 1.0 vkCmdPipelineBarrier, for devices without
// VK_KHR_synchronization2. Stage and access mapping follows the Khronos synchronization2 emulation
// layer (Vulkan-ExtensionLayer).
#pragma once

#include <bit>
#include <cstdint>
#include <vector>
#include <vulkan/vulkan_core.h>

namespace VulkanCompat::Sync {

struct StageSupport {
    bool geometry_shader = false;
    bool tessellation_shader = false;
};

struct Conversion {
    VkPipelineStageFlags stages = 0;
    /// A 64-bit flag had no legacy equivalent and was widened to ALL_COMMANDS (or MEMORY_*).
    bool widened = false;
};

constexpr VkPipelineStageFlags2 kLow32 = 0xFFFFFFFFull;

inline Conversion ToLegacyStages(VkPipelineStageFlags2 stages, StageSupport support, bool source) {
    Conversion result;
    VkPipelineStageFlags legacy = VkPipelineStageFlags(stages & kLow32);
    VkPipelineStageFlags2 high = stages & ~kLow32;
    const auto take = [&](VkPipelineStageFlags2 bits, VkPipelineStageFlags mapped) {
        if (high & bits) {
            legacy |= mapped;
            high &= ~bits;
        }
    };
    take(VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_RESOLVE_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT |
             VK_PIPELINE_STAGE_2_CLEAR_BIT,
         VK_PIPELINE_STAGE_TRANSFER_BIT);
    take(VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT,
         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT);
    take(VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT,
         VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT |
             VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT | VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT);
    if (high) {
        legacy |= VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        result.widened = true;
    }
    // Legacy stage masks may not name stages whose feature is off.
    if (!support.geometry_shader) {
        legacy &= ~VkPipelineStageFlags(VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT);
    }
    if (!support.tessellation_shader) {
        legacy &= ~VkPipelineStageFlags(VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT |
                                        VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT);
    }
    // VK_PIPELINE_STAGE_2_NONE has no legacy form: an empty scope is the pipeline's start or end.
    if (legacy == 0) {
        legacy = source ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    }
    result.stages = legacy;
    return result;
}

struct AccessConversion {
    VkAccessFlags access = 0;
    bool widened = false;
};

inline AccessConversion ToLegacyAccess(VkAccessFlags2 access) {
    AccessConversion result;
    VkAccessFlags legacy = VkAccessFlags(access & kLow32);
    VkAccessFlags2 high = access & ~kLow32;
    const auto take = [&](VkAccessFlags2 bits, VkAccessFlags mapped) {
        if (high & bits) {
            legacy |= mapped;
            high &= ~bits;
        }
    };
    take(VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT, VK_ACCESS_SHADER_READ_BIT);
    take(VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_SHADER_WRITE_BIT);
    if (high) {
        legacy |= VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        result.widened = true;
    }
    result.access = legacy;
    return result;
}

/// Layouts that only synchronization2 defines.
inline bool IsSync2OnlyLayout(VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL || layout == VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
}

/// One vkCmdPipelineBarrier call. Barriers keep their own stage pair: grouping by pair instead of
/// merging every mask keeps each dependency as narrow as the original.
struct LegacyBarrier {
    VkPipelineStageFlags src_stages = 0;
    VkPipelineStageFlags dst_stages = 0;
    std::vector<VkMemoryBarrier> memory;
    std::vector<VkBufferMemoryBarrier> buffers;
    std::vector<VkImageMemoryBarrier> images;
};

struct LegacyDependency {
    VkDependencyFlags flags = 0;
    std::vector<LegacyBarrier> barriers;
    bool widened = false;
    bool unsupported_layout = false;
};

inline LegacyDependency ToLegacy(const VkDependencyInfo& info, StageSupport support) {
    LegacyDependency out;
    out.flags = info.dependencyFlags;
    const auto group = [&](VkPipelineStageFlags2 src, VkPipelineStageFlags2 dst) -> LegacyBarrier& {
        const Conversion s = ToLegacyStages(src, support, true);
        const Conversion d = ToLegacyStages(dst, support, false);
        out.widened |= s.widened || d.widened;
        for (LegacyBarrier& barrier : out.barriers) {
            if (barrier.src_stages == s.stages && barrier.dst_stages == d.stages) {
                return barrier;
            }
        }
        return out.barriers.emplace_back(LegacyBarrier{.src_stages = s.stages, .dst_stages = d.stages});
    };
    const auto access = [&](VkAccessFlags2 flags) {
        const AccessConversion a = ToLegacyAccess(flags);
        out.widened |= a.widened;
        return a.access;
    };
    for (uint32_t i = 0; i < info.memoryBarrierCount; ++i) {
        const VkMemoryBarrier2& b = info.pMemoryBarriers[i];
        group(b.srcStageMask, b.dstStageMask)
            .memory.push_back({
                .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                .srcAccessMask = access(b.srcAccessMask),
                .dstAccessMask = access(b.dstAccessMask),
            });
    }
    for (uint32_t i = 0; i < info.bufferMemoryBarrierCount; ++i) {
        const VkBufferMemoryBarrier2& b = info.pBufferMemoryBarriers[i];
        group(b.srcStageMask, b.dstStageMask)
            .buffers.push_back({
                .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                .srcAccessMask = access(b.srcAccessMask),
                .dstAccessMask = access(b.dstAccessMask),
                .srcQueueFamilyIndex = b.srcQueueFamilyIndex,
                .dstQueueFamilyIndex = b.dstQueueFamilyIndex,
                .buffer = b.buffer,
                .offset = b.offset,
                .size = b.size,
            });
    }
    for (uint32_t i = 0; i < info.imageMemoryBarrierCount; ++i) {
        const VkImageMemoryBarrier2& b = info.pImageMemoryBarriers[i];
        out.unsupported_layout |= IsSync2OnlyLayout(b.oldLayout) || IsSync2OnlyLayout(b.newLayout);
        group(b.srcStageMask, b.dstStageMask)
            .images.push_back({
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .srcAccessMask = access(b.srcAccessMask),
                .dstAccessMask = access(b.dstAccessMask),
                .oldLayout = b.oldLayout,
                .newLayout = b.newLayout,
                .srcQueueFamilyIndex = b.srcQueueFamilyIndex,
                .dstQueueFamilyIndex = b.dstQueueFamilyIndex,
                .image = b.image,
                .subresourceRange = b.subresourceRange,
            });
    }
    return out;
}

/// vkCmdWriteTimestamp takes one stage; a converted mask naming several becomes ALL_COMMANDS.
inline VkPipelineStageFlagBits ToLegacyTimestampStage(VkPipelineStageFlags2 stage, StageSupport support) {
    const VkPipelineStageFlags legacy = ToLegacyStages(stage, support, false).stages;
    return std::popcount(legacy) == 1 ? VkPipelineStageFlagBits(legacy) : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
}

} // namespace VulkanCompat::Sync
