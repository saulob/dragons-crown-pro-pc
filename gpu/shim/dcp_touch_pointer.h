// One finger as the ImGui pointer, where the touch screen sends no touch-generated mouse events (Android). A tap clicks
// where the finger landed, on lift. A drag that leaves the tap distance scrolls the window under the finger (the nearest
// parent that can scroll that way, so nested regions and dialogs work) and keeps coasting after the lift; where nothing can
// scroll, or on a scrollbar or an edited text field, it is an ordinary pointer drag so sliders and text selection work.
// Nothing is pressed until the finger lifts or the drag is decided, so a scroll never activates what it starts on.
// Handle() takes the finger's events; Frame() runs once per frame right after ImGui::NewFrame(). The launcher and the
// in-game menus share it (dcp_touch_gesture.h holds the rules).
#pragma once

#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>

#include <imgui.h>
#include <imgui_internal.h>

#include "dcp_touch_gesture.h"

namespace DcpTouchPointer {

enum class Phase { kDown, kMotion, kUp, kCanceled };

struct Finger {
    int64_t id = 0;
    bool down = false;
    bool swallow = false; // the finger that stopped a coasting scroll is not a tap
    DcpTouchGesture::Mode mode = DcpTouchGesture::Mode::kPending;
    DcpTouchGesture::Axes axes;
    int frames = 0;
    float start_x = 0.0f, start_y = 0.0f, x = 0.0f, y = 0.0f; // 0..1 of the display
    float pending_dx = 0.0f, pending_dy = 0.0f;               // display units moved, not yet scrolled
    DcpTouchGesture::Velocity velocity;
    ImGuiID target_x = 0, target_y = 0; // the windows being scrolled; they outlive the finger while it coasts
    DcpTouchGesture::Fling fling;
};

inline bool Owns(const Finger& finger, int64_t id) { return finger.down && finger.id == id; }

namespace detail {

inline double Now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The nearest window from `from` up through its parents that scrolls on the axis, as the mouse wheel finds it.
inline ImGuiWindow* Scrollable(ImGuiWindow* from, ImGuiAxis axis) {
    for (ImGuiWindow* window = from; window; window = (window->Flags & ImGuiWindowFlags_ChildWindow) ? window->ParentWindow : nullptr) {
        if (window->ScrollMax[axis] > 0.0f && !(window->Flags & ImGuiWindowFlags_NoScrollWithMouse) &&
            !(window->Flags & ImGuiWindowFlags_NoMouseInputs)) {
            return window;
        }
    }
    return nullptr;
}

inline bool KeepsPointer(ImGuiWindow* from, ImGuiID hovered) {
    if (!hovered) return false;
    ImGuiContext& g = *ImGui::GetCurrentContext();
    if (hovered == g.InputTextState.ID && g.ActiveId == hovered) return true;
    for (ImGuiWindow* window = from; window; window = (window->Flags & ImGuiWindowFlags_ChildWindow) ? window->ParentWindow : nullptr) {
        if (hovered == ImGui::GetWindowScrollbarID(window, ImGuiAxis_X) || hovered == ImGui::GetWindowScrollbarID(window, ImGuiAxis_Y)) {
            return true;
        }
    }
    return false;
}

inline void End(Finger& finger) {
    Finger next;
    next.axes = finger.axes;
    next.target_x = finger.target_x;
    next.target_y = finger.target_y;
    next.fling = finger.fling;
    finger = next;
}

inline void PointerAt(ImGuiIO& io, float x, float y) { io.AddMousePosEvent(x * io.DisplaySize.x, y * io.DisplaySize.y); }

inline void Away(ImGuiIO& io) { io.AddMousePosEvent(-FLT_MAX, -FLT_MAX); }

// A finger that has left the tap distance becomes a scroll or a pointer drag. `hovered` is the item under it.
inline void Resolve(Finger& finger, ImGuiIO& io, ImGuiID hovered) {
    if (finger.mode != DcpTouchGesture::Mode::kPending) return;
    const float dx = (finger.x - finger.start_x) * io.DisplaySize.x, dy = (finger.y - finger.start_y) * io.DisplaySize.y;
    if (std::hypot(dx, dy) <= DcpTouchGesture::TapDistance(io.DisplaySize.x, io.DisplaySize.y)) return;
    ImGuiContext& g = *ImGui::GetCurrentContext();
    ImGuiWindow* window = g.HoveredWindow;
    ImGuiWindow* scroll_x = Scrollable(window, ImGuiAxis_X);
    ImGuiWindow* scroll_y = Scrollable(window, ImGuiAxis_Y);
    DcpTouchGesture::Surroundings around;
    around.scroll_x = scroll_x != nullptr;
    around.scroll_y = scroll_y != nullptr;
    around.keeps_pointer = KeepsPointer(window, hovered);
    const DcpTouchGesture::Decision decision = DcpTouchGesture::Decide(dx, dy, around);
    finger.mode = decision.mode;
    if (decision.mode == DcpTouchGesture::Mode::kScroll) {
        finger.axes = decision.axes;
        finger.target_x = decision.axes.x ? scroll_x->ID : 0;
        finger.target_y = decision.axes.y ? scroll_y->ID : 0;
        finger.pending_dx = decision.axes.x ? dx : 0.0f;
        finger.pending_dy = decision.axes.y ? dy : 0.0f;
        Away(io);
    } else {
        PointerAt(io, finger.start_x, finger.start_y);
        io.AddMouseButtonEvent(0, true);
        PointerAt(io, finger.x, finger.y);
    }
}

// Scrolls the targets by the finger's movement.
inline void Scroll(Finger& finger, float dx, float dy) {
    if (finger.target_x && dx != 0.0f) {
        if (ImGuiWindow* window = ImGui::FindWindowByID(finger.target_x)) ImGui::SetScrollX(window, window->Scroll.x - dx);
    }
    if (finger.target_y && dy != 0.0f) {
        if (ImGuiWindow* window = ImGui::FindWindowByID(finger.target_y)) ImGui::SetScrollY(window, window->Scroll.y - dy);
    }
}

// A coasting scroll that has run into the end of its window stops.
inline void StopAtEnds(Finger& finger) {
    ImGuiWindow* x = finger.target_x ? ImGui::FindWindowByID(finger.target_x) : nullptr;
    ImGuiWindow* y = finger.target_y ? ImGui::FindWindowByID(finger.target_y) : nullptr;
    if (finger.target_x && (!x || (finger.fling.x > 0.0f ? x->Scroll.x <= 0.0f : x->Scroll.x >= x->ScrollMax.x))) finger.fling.x = 0.0f;
    if (finger.target_y && (!y || (finger.fling.y > 0.0f ? y->Scroll.y <= 0.0f : y->Scroll.y >= y->ScrollMax.y))) finger.fling.y = 0.0f;
    if (finger.fling.x == 0.0f && finger.fling.y == 0.0f) finger.fling.Stop();
}

// A text field being edited scrolls into view when it gets the focus and again when the display shrinks for the keyboard.
inline void KeepTextFieldVisible(const ImGuiIO& io) {
    static ImGuiID shown = 0;
    static float shown_height = 0.0f;
    ImGuiContext& g = *ImGui::GetCurrentContext();
    const bool editing = io.WantTextInput && g.InputTextState.ID != 0 && g.ActiveId == g.InputTextState.ID;
    if (!editing) {
        shown = 0;
        return;
    }
    if (shown == g.ActiveId && shown_height == io.DisplaySize.y) return;
    shown = g.ActiveId;
    shown_height = io.DisplaySize.y;
    ImGuiWindow* nav = g.NavWindow;
    if (!nav) return;
    const ImRect field = ImGui::WindowRectRelToAbs(nav, nav->NavRectRel[g.NavLayer]);
    for (ImGuiWindow* window = nav; window; window = (window->Flags & ImGuiWindowFlags_ChildWindow) ? window->ParentWindow : nullptr) {
        ImGui::ScrollToRect(window, field, ImGuiScrollFlags_KeepVisibleEdgeY);
    }
}

} // namespace detail

// x and y are 0..1 of the display.
inline void Handle(Finger& finger, ImGuiIO& io, Phase phase, int64_t id, float x, float y) {
    using DcpTouchGesture::Mode;
    io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
    if (phase == Phase::kDown) {
        const bool stops_fling = finger.fling.Visible();
        finger.fling.Stop();
        detail::End(finger);
        finger.id = id;
        finger.down = true;
        finger.swallow = stops_fling;
        finger.start_x = finger.x = x;
        finger.start_y = finger.y = y;
        finger.velocity.Reset();
        finger.velocity.Add(0.0f, 0.0f, detail::Now());
        detail::PointerAt(io, x, y);
        return;
    }
    if (!finger.down) return;
    if (phase == Phase::kMotion) {
        const double now = detail::Now();
        finger.velocity.Add((x - finger.x) * io.DisplaySize.x, (y - finger.y) * io.DisplaySize.y, now);
        if (finger.mode == Mode::kScroll) {
            finger.pending_dx += finger.axes.x ? (x - finger.x) * io.DisplaySize.x : 0.0f;
            finger.pending_dy += finger.axes.y ? (y - finger.y) * io.DisplaySize.y : 0.0f;
        } else if (finger.mode == Mode::kPointer) {
            detail::PointerAt(io, x, y);
        }
        finger.x = x;
        finger.y = y;
        return;
    }
    if (phase == Phase::kUp) {
        finger.x = x;
        finger.y = y;
        detail::Resolve(finger, io, ImGui::GetCurrentContext()->HoveredId);
        switch (finger.mode) {
        case Mode::kPending:
            if (!finger.swallow) {
                detail::PointerAt(io, finger.start_x, finger.start_y);
                io.AddMouseButtonEvent(0, true);
                io.AddMouseButtonEvent(0, false);
            }
            break;
        case Mode::kPointer:
            detail::PointerAt(io, x, y);
            io.AddMouseButtonEvent(0, false);
            break;
        case Mode::kScroll:
            detail::Scroll(finger, finger.pending_dx, finger.pending_dy);
            if (finger.velocity.Flings(detail::Now())) finger.fling.Start(finger.velocity.x, finger.velocity.y, finger.axes);
            break;
        }
    } else if (finger.mode == Mode::kPointer) {
        io.AddMouseButtonEvent(0, false);
    }
    detail::Away(io);
    detail::End(finger);
}

// Once per frame, right after ImGui::NewFrame(): decides a finger that left the tap distance (the item under it is known
// from the second frame on) and moves the windows it scrolls, including a scroll that coasts after the finger lifted.
inline void Frame(Finger& finger, ImGuiIO& io) {
    ImGuiContext& g = *ImGui::GetCurrentContext();
    detail::KeepTextFieldVisible(io);
    const float dt = io.DeltaTime > 0.001f ? (io.DeltaTime < 0.1f ? io.DeltaTime : 0.1f) : 0.001f;
    if (finger.down) {
        if (finger.frames < 2) ++finger.frames;
        if (finger.frames >= 2) detail::Resolve(finger, io, g.HoveredIdPreviousFrame);
        if (finger.mode == DcpTouchGesture::Mode::kScroll) {
            detail::Scroll(finger, finger.pending_dx, finger.pending_dy);
            finger.pending_dx = finger.pending_dy = 0.0f;
        }
    } else if (finger.fling.active) {
        float dx = 0.0f, dy = 0.0f;
        detail::StopAtEnds(finger);
        finger.fling.Step(dt, &dx, &dy);
        detail::Scroll(finger, dx, dy);
    }
}

} // namespace DcpTouchPointer
