// SPDX-License-Identifier: GPL-2.0-or-later
#include "game_surface.h"

#include <chrono>
#include <condition_variable>
#include <mutex>

#include "game_surface_model.h"

namespace {

std::mutex g_mutex;
std::condition_variable g_changed;
DcpGameSurface::Model g_model;
ANativeWindow* g_bound = nullptr; // the renderer's own reference

constexpr auto kReleaseLimit = std::chrono::milliseconds(1500);
constexpr auto kSlice = std::chrono::milliseconds(50);

void DropBound() {
    if (g_bound) ANativeWindow_release(g_bound);
    g_bound = nullptr;
    g_model.Unbind();
}

} // namespace

extern "C" int dcp_game_surface_set(ANativeWindow* window) {
    std::unique_lock lock{g_mutex};
    auto* const previous = static_cast<ANativeWindow*>(g_model.window);
    if (!g_model.Publish(window)) return 0;
    if (window) ANativeWindow_acquire(window);
    if (previous) ANativeWindow_release(previous);
    g_changed.notify_all();
    return g_changed.wait_for(lock, kReleaseLimit, [] { return !g_model.Stale(); }) ? 0 : -1;
}

extern "C" void dcp_game_surface_set_visible(int visible) {
    std::scoped_lock lock{g_mutex};
    g_model.visible = visible != 0;
}

extern "C" uint32_t dcp_game_surface_generation(void) {
    std::scoped_lock lock{g_mutex};
    return g_model.generation;
}

extern "C" ANativeWindow* dcp_game_surface_bind(void) {
    std::scoped_lock lock{g_mutex};
    DropBound();
    g_bound = static_cast<ANativeWindow*>(g_model.Bind());
    if (g_bound) ANativeWindow_acquire(g_bound);
    g_changed.notify_all();
    return g_bound;
}

extern "C" void dcp_game_surface_unbind(void) {
    std::scoped_lock lock{g_mutex};
    DropBound();
    g_changed.notify_all();
}

extern "C" int dcp_game_surface_hidden(void) {
    std::scoped_lock lock{g_mutex};
    return g_model.Hidden() ? 1 : 0;
}

extern "C" void dcp_game_surface_size(int* width, int* height) {
    std::scoped_lock lock{g_mutex};
    auto* const window = static_cast<ANativeWindow*>(g_model.window);
    const int w = window ? ANativeWindow_getWidth(window) : 0;
    const int h = window ? ANativeWindow_getHeight(window) : 0;
    if (width) *width = w > 0 ? w : 0;
    if (height) *height = h > 0 ? h : 0;
}

extern "C" int dcp_game_surface_wait(int timeout_ms, const volatile int* cancelled) {
    std::unique_lock lock{g_mutex};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (!g_model.window && std::chrono::steady_clock::now() < deadline && !(cancelled && *cancelled)) {
        g_changed.wait_for(lock, kSlice);
    }
    return g_model.window ? 1 : 0;
}
