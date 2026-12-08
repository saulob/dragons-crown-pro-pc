// SPDX-License-Identifier: GPL-2.0-or-later
// The video core's window on Android: the surface of GameActivity, published through game_surface.h. It takes the
// place of gpu/shim/window.cpp; the swapchain, presenter and VideoOut are the desktop ones.
#include <cstdio>

#include "dcp_android_log.h"
#include "game_surface.h"
#include "sdl_window.h"

namespace Frontend {

WindowSDL::WindowSDL(s32 width_, s32 height_, const char*, GraphicsApi) : width{width_}, height{height_} {
    window_info.type = WindowSystemType::Android;
    PollEvents();
    dcp_log("game surface: renderer window %dx%d", GetWidth(), GetHeight());
}

WindowSDL::~WindowSDL() {
    dcp_game_surface_unbind();
}

WindowSystemInfo WindowSDL::GetWindowInfo() const {
    WindowSystemInfo info = window_info;
    info.render_surface = dcp_game_surface_bind();
    return info;
}

u32 WindowSDL::SurfaceGeneration() const {
    return dcp_game_surface_generation();
}

void WindowSDL::UnbindSurface() const {
    dcp_game_surface_unbind();
}

bool WindowSDL::PollEvents() {
    int w = 0, h = 0;
    dcp_game_surface_size(&w, &h);
    if (w > 0 && h > 0) {
        width.store(w, std::memory_order_relaxed);
        height.store(h, std::memory_order_relaxed);
    }
    DcpPresent::WindowVisibility next;
    next.hidden = dcp_game_surface_hidden() != 0;
    visibility_bits.store(next.Pack(), std::memory_order_relaxed);
    if (!close_requested.load()) return true;
    is_open.store(false);
    return false;
}

void WindowSDL::BeginTextInput(const std::string&, const std::string& prompt) {
    std::printf("Text input: not available on Android yet; \"%s\" is cancelled\n", prompt.c_str());
}

int WindowSDL::PollTextInput(std::string& out) {
    out.clear();
    return 2; // cancelled, as the player closing the desktop entry
}

} // namespace Frontend
