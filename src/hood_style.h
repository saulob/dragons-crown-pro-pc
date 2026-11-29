#pragma once

#include <cstdint>

namespace dcp {

enum class HoodStyle : uint8_t { kOriginal, kUp, kDown, kHidden };

constexpr bool ForcesHoodPosition(HoodStyle style) {
    return style == HoodStyle::kUp || style == HoodStyle::kDown;
}

} // namespace dcp
