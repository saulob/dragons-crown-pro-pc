// SPDX-License-Identifier: GPL-2.0-or-later
// The controller buttons the port's own overlays name, in the family the game's prompts show: the launcher's Controller
// prompts setting, and PlayStation while Android's on-screen controller is player 1's only controller.
#pragma once

#include <array>
#include <string>
#include <string_view>

namespace DcpControllerLabels {

enum class Family { kPlayStation, kXbox };

enum class Button { kSouth, kEast, kWest, kNorth, kL1, kR1, kL2, kR2, kL3, kR3, kStart, kSelect };

// The desktop reads Back from SDL, which is Share on a DualShock 4; Android's Back is the touchpad button.
#ifdef __ANDROID__
inline constexpr char kPlayStationSelect[] = "Touchpad";
#else
inline constexpr char kPlayStationSelect[] = "Share";
#endif
inline constexpr std::array<const char*, 12> kPlayStationNames = {
    "Cross", "Circle", "Square", "Triangle", "L1", "R1", "L2", "R2", "L3", "R3", "Options", kPlayStationSelect};
inline constexpr std::array<const char*, 12> kXboxNames = {
    "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "LS", "RS", "Menu", "View"};

constexpr Family Resolve(bool xbox_prompts, bool on_screen_controller_only) {
    return xbox_prompts && !on_screen_controller_only ? Family::kXbox : Family::kPlayStation;
}

constexpr const char* Name(Family family, Button button) {
    return (family == Family::kXbox ? kXboxNames : kPlayStationNames)[static_cast<size_t>(button)];
}

// One button of a shortcut label as the shared tables write it ("L1", "Options", "View / Back").
inline std::string PartName(Family family, std::string_view part) {
    if (part == "View / Back") return Name(family, Button::kSelect);
    for (size_t i = 0; i < kPlayStationNames.size(); ++i)
        if (part == kPlayStationNames[i]) return Name(family, static_cast<Button>(i));
    return std::string(part);
}

// A shortcut label such as "L1 + R1 + Options" with each button named in `family`.
inline std::string Shortcut(Family family, std::string_view label) {
    std::string out;
    constexpr std::string_view kJoin = " + ";
    for (size_t start = 0;;) {
        const size_t end = label.find(kJoin, start);
        out += PartName(family, label.substr(start, end == std::string_view::npos ? end : end - start));
        if (end == std::string_view::npos) return out;
        out += kJoin;
        start = end + kJoin.size();
    }
}

} // namespace DcpControllerLabels
