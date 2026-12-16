#pragma once

#include <string>
#include <string_view>

namespace dcp {

// What the Android game process wrote when its Vulkan device came up (device, driver, Vulkan version, whether the driver
// is Turnip, the driver package it loaded and why, the renderer profile and what that profile lacks), and the driver
// request the game used. The launcher only reads them: it never starts a Vulkan runtime.
struct AndroidGpuRecord {
    bool known = false;
    std::string device, driver, api, version, profile, requested_profile;
    bool turnip = false;
    // Empty in records of 2.0.0, which named no package.
    std::string driver_key, driver_source, driver_family, driver_name, driver_request, driver_reason;
    bool driver_recovery = false;
    std::string driver_memory_mode; // the TU_DEBUG mode requested from a bundled Turnip; empty when none
    std::string missing, fallbacks;
};

namespace android_gpu {

inline std::string_view Line(std::string_view text, std::string_view key) {
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view line = text.substr(at, end - at);
        if (line.size() > key.size() && line.substr(0, key.size()) == key && line[key.size()] == '=') {
            std::string_view value = line.substr(key.size() + 1);
            while (!value.empty() && (value.back() == '\r' || value.back() == ' ')) value.remove_suffix(1);
            return value;
        }
        at = end + 1;
    }
    return {};
}

inline AndroidGpuRecord Parse(std::string_view text) {
    AndroidGpuRecord record;
    record.device = std::string(Line(text, "device"));
    record.driver = std::string(Line(text, "driver"));
    record.api = std::string(Line(text, "api"));
    record.version = std::string(Line(text, "version"));
    record.profile = std::string(Line(text, "profile"));
    record.requested_profile = std::string(Line(text, "requested"));
    record.turnip = Line(text, "turnip") == "1";
    record.driver_key = std::string(Line(text, "driver_key"));
    record.driver_source = std::string(Line(text, "driver_source"));
    record.driver_family = std::string(Line(text, "driver_family"));
    record.driver_name = std::string(Line(text, "driver_name"));
    record.driver_request = std::string(Line(text, "driver_request"));
    record.driver_reason = std::string(Line(text, "driver_reason"));
    record.driver_recovery = Line(text, "driver_recovery") == "1";
    record.driver_memory_mode = std::string(Line(text, "driver_memory_mode"));
    record.missing = std::string(Line(text, "missing"));
    record.fallbacks = std::string(Line(text, "fallbacks"));
    record.known = !record.device.empty();
    return record;
}

// The first line of the selection file: auto, turnip, turnip-legacy, custom or system (vendor in early builds);
// anything else is Auto.
inline const char* ConfiguredLabel(std::string_view selection_text) {
    const size_t end = selection_text.find('\n');
    std::string_view request = selection_text.substr(0, end);
    while (!request.empty() && (request.back() == '\r' || request.back() == ' ')) request.remove_suffix(1);
    if (request == "turnip") return "Turnip";
    if (request == "turnip-legacy") return "Turnip Legacy";
    if (request == "custom") return "Imported";
    if (request == "extra") return "Bundled (chosen)";
    if (request == "system" || request == "vendor") return "System";
    return "Auto";
}

inline bool ConfiguredTurnip(std::string_view selection_text) { return std::string_view(ConfiguredLabel(selection_text)) == "Turnip"; }

// The driver the last game start ran on; nothing is claimed before one ran.
inline std::string RanOn(const AndroidGpuRecord& record) {
    if (!record.known) return {};
    std::string text = record.turnip ? "Turnip" : "System";
    if (!record.driver_family.empty() && record.driver_family != "system" && !record.driver_name.empty()) {
        text = record.driver_name;
    }
    if (!record.driver.empty()) text += " (" + record.driver + ")";
    return text;
}

// The last game start's driver by name alone; empty before one ran.
inline std::string LastUsed(const AndroidGpuRecord& record) {
    if (!record.known) return {};
    if (!record.driver_family.empty() && record.driver_family != "system" && !record.driver_name.empty()) {
        return record.driver_name;
    }
    return record.turnip ? "Turnip (Mesa)" : "System Driver";
}

// True when the last run used another kind of driver than the one now selected; Auto matches either.
inline bool SelectionDiffers(const AndroidGpuRecord& record, std::string_view selection_text) {
    if (!record.known) return false;
    const std::string_view label = ConfiguredLabel(selection_text);
    if (label == "Auto") return false;
    if (label == "System") return record.turnip || (!record.driver_family.empty() && record.driver_family != "system");
    if (label == "Imported") return record.driver_source != "custom";
    return !record.turnip;
}

} // namespace android_gpu
} // namespace dcp
