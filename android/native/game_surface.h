// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <android/native_window.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Activity side. Takes its own reference. 0 once the renderer no longer uses a replaced window, -1 after 1.5 s. */
int dcp_game_surface_set(ANativeWindow *window);
void dcp_game_surface_set_visible(int visible);

/* Renderer side. */
uint32_t dcp_game_surface_generation(void);
/* The published window, referenced until dcp_game_surface_unbind or the next bind; NULL when there is none. */
ANativeWindow *dcp_game_surface_bind(void);
void dcp_game_surface_unbind(void);
int dcp_game_surface_hidden(void);
/* The published window's size in pixels; both 0 without a window. */
void dcp_game_surface_size(int *width, int *height);
/* 1 once a window is published, 0 after timeout_ms or when *cancelled becomes non-zero. */
int dcp_game_surface_wait(int timeout_ms, const volatile int *cancelled);

#ifdef __cplusplus
}
#endif
