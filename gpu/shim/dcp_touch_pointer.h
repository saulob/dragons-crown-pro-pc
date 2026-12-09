// One finger as the ImGui pointer, where the touch screen sends no touch-generated mouse events (Android): a tap clicks;
// a drag that leaves the tap distance scrolls instead and clicks nothing. The in-game menus and the launcher share it.
#pragma once

#include <cfloat>
#include <cmath>
#include <cstdint>

#include <imgui.h>

namespace DcpTouchPointer {

enum class Phase { kDown, kMotion, kUp, kCanceled };

struct Finger {
    int64_t id = 0;
    bool down = false, dragging = false;
    float start_y = 0.0f, scrolled = 0.0f;
};

inline bool Owns(const Finger& finger, int64_t id) { return finger.down && finger.id == id; }

// x and y are 0..1 of the display; `step` is the share of its height one wheel step scrolls.
inline void Handle(Finger& finger, ImGuiIO& io, Phase phase, int64_t id, float x, float y, float step) {
    io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
    if (phase == Phase::kDown) {
        finger = {id, true, false, y, 0.0f};
        io.AddMousePosEvent(x * io.DisplaySize.x, y * io.DisplaySize.y);
        io.AddMouseButtonEvent(0, true);
        return;
    }
    if (phase == Phase::kMotion) {
        if (!finger.dragging && std::abs(y - finger.start_y) > step * 0.75f) {
            finger.dragging = true;
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        }
        if (finger.dragging) {
            const float rows = (y - finger.start_y) / step;
            const float ticks = std::trunc(rows - finger.scrolled);
            if (ticks != 0.0f) {
                finger.scrolled += ticks;
                io.AddMouseWheelEvent(0.0f, ticks);
            }
        } else {
            io.AddMousePosEvent(x * io.DisplaySize.x, y * io.DisplaySize.y);
        }
        return;
    }
    if (phase == Phase::kUp && !finger.dragging) {
        io.AddMousePosEvent(x * io.DisplaySize.x, y * io.DisplaySize.y);
    } else {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    }
    io.AddMouseButtonEvent(0, false);
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    finger = {};
}

} // namespace DcpTouchPointer
