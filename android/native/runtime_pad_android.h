/* SPDX-License-Identifier: GPL-2.0-or-later
 * Gamepad and on-screen controller input for the Android pad adapter; any thread. */
#ifndef DCP_RUNTIME_PAD_ANDROID_H
#define DCP_RUNTIME_PAD_ANDROID_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* An Android key code pressed or released; 1 when it maps to a PS4 button. */
int runtime_pad_android_key(int keycode, int down);
/* Sticks -1..1, triggers 0..1, hat -1..1. */
void runtime_pad_android_axes(float lx, float ly, float rx, float ry, float l2, float r2, float hat_x, float hat_y);
void runtime_pad_android_connected(int connected);
/* PS4 button bits, touchpad side (0, 1 left, 2 right), stick axes 0..255 or -1 while untouched, triggers 0..255. */
void runtime_pad_android_virtual(uint32_t buttons, int touchpad, int lx, int ly, int rx, int ry, int l2, int r2);
void runtime_pad_android_virtual_enabled(int enabled);
void runtime_pad_android_release(void);

#ifdef __cplusplus
}
#endif

#endif
