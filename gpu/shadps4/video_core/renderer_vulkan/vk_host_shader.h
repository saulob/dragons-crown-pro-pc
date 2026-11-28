// SPDX-License-Identifier: GPL-2.0-or-later
// dcp: host shaders exist as a Vulkan 1.3 build (SPIR-V 1.6) and a Vulkan 1.1 build (SPIR-V 1.3,
// <NAME>_COMPAT); the 1.2 and 1.1 compatibility profiles must load the latter.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

namespace Vulkan {

inline std::atomic<bool> host_shaders_compat{false};

/// Set once by the instance, before any host shader module is created.
inline void SetHostShaderTarget(bool compat) {
    host_shaders_compat.store(compat, std::memory_order_relaxed);
}

template <std::size_t Modern, std::size_t Compat>
std::span<const std::uint32_t> HostShader(const std::uint32_t (&modern)[Modern],
                                          const std::uint32_t (&compat)[Compat]) {
    if (host_shaders_compat.load(std::memory_order_relaxed)) {
        return compat;
    }
    return modern;
}

} // namespace Vulkan

#define HOST_SHADER(name) ::Vulkan::HostShader(name, name##_COMPAT)
