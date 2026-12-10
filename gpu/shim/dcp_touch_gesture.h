// What one finger on a touch screen means: a tap, a scroll or a plain pointer drag, and how a released scroll coasts.
// Pure arithmetic (no ImGui, no clock); dcp_touch_pointer.h applies it to Dear ImGui.
#pragma once

#include <algorithm>
#include <cmath>

namespace DcpTouchGesture {

enum class Mode { kPending, kScroll, kPointer };

struct Axes {
    bool x = false, y = false;
};

// What lies under the finger when it leaves the tap distance.
struct Surroundings {
    bool scroll_x = false, scroll_y = false; // some window under the finger can scroll on that axis
    bool keeps_pointer = false;              // a scrollbar or an edited text field: dragging belongs to the control
};

struct Decision {
    Mode mode = Mode::kPending;
    Axes axes;
};

// The distance a finger may move and still be a tap: a share of the short display side, never below 8 units.
inline float TapDistance(float display_width, float display_height) {
    return std::max(8.0f, 0.02f * std::min(display_width, display_height));
}

// dx and dy: the movement since the finger landed. A drag scrolls when a window can scroll along its main axis (both
// axes when the drag is diagonal and both can); otherwise it is a pointer drag, so sliders, drag fields, scrollbars and
// text selection keep the behaviour a mouse gives them.
inline Decision Decide(float dx, float dy, const Surroundings& around) {
    Decision result;
    if (around.keeps_pointer) {
        result.mode = Mode::kPointer;
        return result;
    }
    const float ax = std::abs(dx), ay = std::abs(dy);
    const bool horizontal = ax > ay;
    const bool main_axis = horizontal ? around.scroll_x : around.scroll_y;
    if (!main_axis) {
        result.mode = Mode::kPointer;
        return result;
    }
    const bool diagonal = horizontal ? ay * 2.0f > ax : ax * 2.0f > ay;
    result.mode = Mode::kScroll;
    result.axes.x = horizontal || (diagonal && around.scroll_x);
    result.axes.y = !horizontal || (diagonal && around.scroll_y);
    return result;
}

// Finger speed in display units per second, smoothed over the last few moves.
struct Velocity {
    float x = 0.0f, y = 0.0f;
    double at = 0.0;
    bool valid = false;

    void Reset() { *this = Velocity{}; }

    void Add(float dx, float dy, double now) {
        const double dt = now - at;
        if (valid && dt > 0.0005) {
            const float ix = static_cast<float>(dx / dt), iy = static_cast<float>(dy / dt);
            x = x * 0.4f + ix * 0.6f;
            y = y * 0.4f + iy * 0.6f;
        }
        valid = true;
        at = now;
    }

    // Still worth coasting on: the last move was recent and the finger was not resting.
    bool Flings(double now) const { return valid && now - at < 0.08; }
};

// A released scroll that keeps moving and slows down.
struct Fling {
    float x = 0.0f, y = 0.0f;
    bool active = false;

    static constexpr float kMinSpeed = 220.0f, kMaxSpeed = 7000.0f, kStopSpeed = 30.0f, kFriction = 3.2f;
    // Below this the coast looks stopped: a finger landing then is a tap, not the finger that stops the scroll.
    static constexpr float kVisibleSpeed = 150.0f;

    void Stop() { *this = Fling{}; }

    bool Visible() const { return active && std::hypot(x, y) >= kVisibleSpeed; }

    void Start(float vx, float vy, Axes axes) {
        x = axes.x ? std::clamp(vx, -kMaxSpeed, kMaxSpeed) : 0.0f;
        y = axes.y ? std::clamp(vy, -kMaxSpeed, kMaxSpeed) : 0.0f;
        active = std::hypot(x, y) >= kMinSpeed;
        if (!active) Stop();
    }

    // The distance moved in dt seconds; the speed decays exponentially and the fling ends below kStopSpeed.
    void Step(float dt, float* dx, float* dy) {
        *dx = x * dt;
        *dy = y * dt;
        const float keep = std::exp(-kFriction * dt);
        x *= keep;
        y *= keep;
        if (std::hypot(x, y) < kStopSpeed) Stop();
    }
};

} // namespace DcpTouchGesture
