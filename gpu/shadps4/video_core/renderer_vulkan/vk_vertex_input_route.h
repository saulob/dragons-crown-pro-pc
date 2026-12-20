// SPDX-License-Identifier: GPL-2.0-or-later
// Where a pipeline's vertex formats and strides come from: dynamic state set per draw, or fixed in the pipeline.
// Free of Vulkan headers so it can be tested headless.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace Vulkan::VertexInputRoute {

inline constexpr const char* kVariable = "DCP_VERTEX_INPUT";
inline constexpr std::uint32_t kQualcommVendorId = 0x5143;
inline constexpr std::uint32_t kQualcommProprietaryDriverId = 8; // VK_DRIVER_ID_QUALCOMM_PROPRIETARY
/// Keeps pipelines with fixed vertex input out of the caches built with dynamic vertex input.
inline constexpr const char* kCacheSuffix = "-svi";

#ifdef _WIN32
inline constexpr bool kWindowsHost = true;
#else
inline constexpr bool kWindowsHost = false;
#endif

struct Device {
    bool windows{};
    std::uint32_t vendor_id{};
    std::uint32_t driver_id{};
    std::string_view name;
};

struct Choice {
    bool fixed{};
    const char* reason = "default";
};

/// Issue #84: on this GPU's proprietary Windows driver, 8-bit vertex colors reach the shaders above 1.0. The dynamic
/// vertex input extension, broken on other Qualcomm drivers, is the suspected cause.
constexpr bool AvoidsDynamicVertexInput(const Device& device) {
    constexpr std::string_view model = "X2-45";
    const std::size_t at = device.name.find(model);
    if (!device.windows || device.vendor_id != kQualcommVendorId ||
        device.driver_id != kQualcommProprietaryDriverId || at == std::string_view::npos) {
        return false;
    }
    const std::size_t end = at + model.size();
    return end == device.name.size() || device.name[end] < '0' || device.name[end] > '9';
}

constexpr Choice Choose(const Device& device, std::string_view requested) {
    if (requested == "static") {
        return {true, "DCP_VERTEX_INPUT"};
    }
    if (requested == "dynamic") {
        return {false, "DCP_VERTEX_INPUT"};
    }
    if (AvoidsDynamicVertexInput(device)) {
        return {true, "Qualcomm Adreno X2-45 Windows driver"};
    }
    return {};
}

inline std::string_view Requested() {
    const char* value = std::getenv(kVariable);
    return value ? std::string_view{value} : std::string_view{};
}

constexpr bool IsKnownRequest(std::string_view requested) {
    return requested.empty() || requested == "static" || requested == "dynamic";
}

constexpr const char* CacheSuffix(const Choice& choice) {
    return choice.fixed ? kCacheSuffix : "";
}

enum class Mode : std::uint8_t {
    Dynamic,        // formats and strides set per draw
    DynamicStrides, // formats in the pipeline, strides set with the buffers
    Fixed,          // formats and strides in the pipeline
};

/// `extension_enabled` is what the created device has: a request never stands in for a missing extension.
constexpr Mode Resolve(const Choice& choice, bool extension_enabled, bool extended_dynamic_state) {
    if (choice.fixed) {
        return Mode::Fixed;
    }
    if (extension_enabled) {
        return Mode::Dynamic;
    }
    return extended_dynamic_state ? Mode::DynamicStrides : Mode::Fixed;
}

struct Driver {
    std::uint32_t vendor_id{};
    std::uint32_t device_id{};
    std::uint32_t driver_id{};
    std::uint32_t driver_version{};
};

/// The log line that bug reports keep (launcher/incident_report.cpp).
inline std::string Describe(const Choice& choice, Mode mode, std::string_view requested, const Driver& driver) {
    char line[256];
    std::snprintf(line, sizeof(line), "GPU: vertex input %s (%s%s), device %#06x:%#x, driver id %u version %#x",
                  mode == Mode::Dynamic ? "dynamic" : "static",
                  choice.fixed || mode == Mode::Dynamic ? choice.reason
                                                        : "VK_EXT_vertex_input_dynamic_state unavailable",
                  IsKnownRequest(requested) ? "" : "; unknown DCP_VERTEX_INPUT value ignored",
                  unsigned(driver.vendor_id), unsigned(driver.device_id), unsigned(driver.driver_id),
                  unsigned(driver.driver_version));
    return line;
}

} // namespace Vulkan::VertexInputRoute
