/* SPDX-License-Identifier: GPL-2.0-or-later
 * Manual Vulkan smoke test: an animated color-bar pattern with the frame number, rendered on whatever surface the
 * activity currently has, paused while it is not visible, plus a one-time offscreen pixel readback. Started only
 * from the development launcher's button; never automatically. */
#ifndef DCP_ANDROID_VULKAN_SMOKE_H
#define DCP_ANDROID_VULKAN_SMOKE_H

#include <android/native_window.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Starts the render thread; it waits for a window and visibility. 0 on start, -1 when one is already running. */
int dcp_vulkan_smoke_start(void);
/* The activity's current surface, or NULL when it was destroyed. Waits at most 1.5 s for the render thread to let go
 * of the previous window: 0 when it did, -1 when the bound expired. */
int dcp_vulkan_smoke_set_window(ANativeWindow *window);
void dcp_vulkan_smoke_set_visible(int visible);
/* Current state, counters and readback result; returns 1 once the test ended by itself (time limit or error). */
int dcp_vulkan_smoke_status(char *status, size_t size);
/* Stops and joins the render thread; the final summary. */
void dcp_vulkan_smoke_stop(char *result, size_t size);

#ifdef __cplusplus
}
#endif
#endif
