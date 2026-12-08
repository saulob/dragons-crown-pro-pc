// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <fmt/format.h>

#include "common/assert.h"
#include "common/logging/log.h"
#include "common/string_literal.h"
#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Frontend {
enum class WindowSystemType : u8;
class WindowSDL;
} // namespace Frontend

namespace Vulkan {

constexpr u32 TargetVulkanApiVersion = VK_API_VERSION_1_3;
/// dcp: the oldest Vulkan the compatibility profiles run on.
constexpr u32 MinimumVulkanApiVersion = VK_API_VERSION_1_1;

vk::SurfaceKHR CreateSurface(vk::Instance instance, const Frontend::WindowSDL& emu_window);

/// dcp: `api_version` is the version the instance requests (0: the loader's own).
vk::UniqueInstance CreateInstance(Frontend::WindowSystemType window_type, bool enable_validation,
                                  bool enable_crash_diagnostic, u32 api_version = 0);

// dcp: a bare instance for asking what Vulkan offers; loads its commands like CreateInstance.
vk::ResultValue<vk::UniqueInstance> CreateProbeInstance(u32 api_version);

vk::UniqueDebugUtilsMessengerEXT CreateDebugCallback(vk::Instance instance);

bool IsDebugUtilsEnabled() noexcept;
void SetDebugUtilsEnabled(bool enabled) noexcept;
void ClearDebugUtilsDispatch() noexcept;

inline void BeginDebugLabel(vk::CommandBuffer cmdbuf, const vk::DebugUtilsLabelEXT& label) {
    if (!IsDebugUtilsEnabled() || !VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdBeginDebugUtilsLabelEXT) {
        return;
    }
    cmdbuf.beginDebugUtilsLabelEXT(label);
}

inline void EndDebugLabel(vk::CommandBuffer cmdbuf) {
    if (!IsDebugUtilsEnabled() || !VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdEndDebugUtilsLabelEXT) {
        return;
    }
    cmdbuf.endDebugUtilsLabelEXT();
}

inline void InsertDebugLabel(vk::CommandBuffer cmdbuf, const vk::DebugUtilsLabelEXT& label) {
    if (!IsDebugUtilsEnabled() || !VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdInsertDebugUtilsLabelEXT) {
        return;
    }
    cmdbuf.insertDebugUtilsLabelEXT(label);
}

template <typename T>
concept VulkanHandleType = vk::isVulkanHandleType<T>::value;

template <VulkanHandleType HandleType>
void SetObjectName(vk::Device device, const HandleType& handle, std::string_view debug_name) {
    if (!IsDebugUtilsEnabled() || !VULKAN_HPP_DEFAULT_DISPATCHER.vkSetDebugUtilsObjectNameEXT) {
        return;
    }
    const vk::DebugUtilsObjectNameInfoEXT name_info = {
        .objectType = HandleType::objectType,
        .objectHandle = reinterpret_cast<u64>(static_cast<typename HandleType::NativeType>(handle)),
        .pObjectName = debug_name.data(),
    };
    auto result = device.setDebugUtilsObjectNameEXT(name_info);
    if (result != vk::Result::eSuccess) {
        LOG_DEBUG(Render_Vulkan, "Could not set object debug name: {}", vk::to_string(result));
    }
}

template <VulkanHandleType HandleType, typename... Args>
void SetObjectName(vk::Device device, const HandleType& handle, const char* format,
                   const Args&... args) {
    if (!IsDebugUtilsEnabled() || !VULKAN_HPP_DEFAULT_DISPATCHER.vkSetDebugUtilsObjectNameEXT) {
        return;
    }
    const std::string debug_name = fmt::vformat(format, fmt::make_format_args(args...));
    SetObjectName(device, handle, debug_name);
}

template <StringLiteral msg = "">
static void Check(vk::Result r) {
    if constexpr (msg.len <= 1) {
        ASSERT_MSG(r == vk::Result::eSuccess, "vk::Result={}", vk::to_string(r));
    } else {
        ASSERT_MSG(r == vk::Result::eSuccess, "Failed to {}: vk::Result={}", msg.value,
                   vk::to_string(r));
    }
}

template <StringLiteral msg = "", typename T>
static T Check(vk::ResultValue<T> r) {
    if constexpr (msg.len <= 1) {
        ASSERT_MSG(r.result == vk::Result::eSuccess, "vk::Result={}", vk::to_string(r.result));
    } else {
        ASSERT_MSG(r.result == vk::Result::eSuccess, "Failed to {}: vk::Result={}", msg.value,
                   vk::to_string(r.result));
    }
    return std::move(r.value);
}

} // namespace Vulkan
