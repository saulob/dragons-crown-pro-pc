/* SPDX-License-Identifier: GPL-2.0-or-later
 * The part of the NDK's header android/native/game_surface.cpp uses, defined by dcp-android-host-model-tests. */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ANativeWindow ANativeWindow;
void ANativeWindow_acquire(ANativeWindow *window);
void ANativeWindow_release(ANativeWindow *window);
int ANativeWindow_getWidth(ANativeWindow *window);
int ANativeWindow_getHeight(ANativeWindow *window);

#ifdef __cplusplus
}
#endif
