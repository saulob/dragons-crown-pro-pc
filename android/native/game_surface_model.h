// SPDX-License-Identifier: GPL-2.0-or-later
// Ownership of the one game surface between the activity, which publishes it, and the renderer, which uses it.
#pragma once

#include <cstdint>

namespace DcpGameSurface {

struct Model {
    void* window = nullptr;
    std::uint32_t generation = 0;
    std::uint32_t bound = 0; ///< the generation the renderer holds a VkSurfaceKHR for; 0 when none
    bool visible = true;

    bool Publish(void* next) {
        if (next == window) return false;
        window = next;
        ++generation;
        return true;
    }
    /// The renderer takes the published window; null when there is none.
    void* Bind() {
        bound = window ? generation : 0;
        return window;
    }
    void Unbind() { bound = 0; }
    /// The renderer still uses a window the activity already replaced or destroyed.
    bool Stale() const { return bound != 0 && bound != generation; }
    bool Hidden() const { return !window || !visible; }
};

} // namespace DcpGameSurface
