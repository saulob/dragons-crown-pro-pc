#pragma once

#include <string>
#include <string_view>

namespace dcp {

// What the Android game process wrote when its Vulkan device came up (device, driver, Vulkan version, whether the driver
// is Turnip), and the driver request the game used. The launcher only reads them: it never starts a Vulkan runtime.
struct AndroidGpuRecord {
    bool known = false;
    std::string device, driver, api;
    bool turnip = false;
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
    record.turnip = Line(text, "turnip") == "1";
    record.known = !record.device.empty();
    return record;
}

// The first line of the selection file: auto, turnip or system; anything else is Auto.
inline const char* ConfiguredLabel(std::string_view selection_text) {
    const size_t end = selection_text.find('\n');
    std::string_view request = selection_text.substr(0, end);
    while (!request.empty() && (request.back() == '\r' || request.back() == ' ')) request.remove_suffix(1);
    if (request == "turnip") return "Turnip";
    if (request == "system") return "System";
    return "Auto";
}

inline bool ConfiguredTurnip(std::string_view selection_text) { return std::string_view(ConfiguredLabel(selection_text)) == "Turnip"; }

// The driver the last game start ran on; nothing is claimed before one ran.
inline std::string RanOn(const AndroidGpuRecord& record) {
    if (!record.known) return {};
    std::string text = record.turnip ? "Turnip" : "System";
    if (!record.driver.empty()) text += " (" + record.driver + ")";
    return text;
}

// True when the last run used another kind of driver than the one now selected; Auto matches either.
inline bool SelectionDiffers(const AndroidGpuRecord& record, std::string_view selection_text) {
    if (!record.known) return false;
    const std::string_view label = ConfiguredLabel(selection_text);
    if (label == "Auto") return false;
    return (label == "Turnip") != record.turnip;
}

} // namespace android_gpu
} // namespace dcp
