/* SPDX-License-Identifier: GPL-2.0-or-later
 * Gamepad and on-screen controller input for the Android pad adapter; any thread. */
#ifndef DCP_RUNTIME_PAD_ANDROID_H
#define DCP_RUNTIME_PAD_ANDROID_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The connected gamepads: Android input device ids, a stable identity per device (0: unknown) and the controller
 * number Android gave it (0: none). Each new one takes a player as on the desktop (src/dcp_pad_owner.h). */
void runtime_pad_android_devices(const int32_t *ids, const uint64_t *identities, const int32_t *numbers, size_t count);
/* An Android key code pressed or released on a device; 1 when it maps to a PS4 button. A device that is not one of the
 * gamepads (a keyboard) is player 1's. */
int runtime_pad_android_key(int32_t device, int keycode, int down);
/* Sticks -1..1, triggers 0..1, hat -1..1. */
void runtime_pad_android_axes(int32_t device, float lx, float ly, float rx, float ry, float l2, float r2, float hat_x,
                              float hat_y);
/* PS4 button bits, touchpad side (0, 1 left, 2 right), stick axes 0..255 or -1 while untouched, triggers 0..255. */
void runtime_pad_android_virtual(uint32_t buttons, int touchpad, int lx, int ly, int rx, int ry, int l2, int r2);
void runtime_pad_android_virtual_enabled(int enabled);
/* Direct Touch (on by default): a finger on the game picture places the game's own pointer under it, where the
 * installed build supports it; otherwise the touchscreen is a PS4 touchpad. */
void runtime_pad_android_direct_touch(int enabled);
void runtime_pad_android_release(void);
/* Player 1-4's buttons (PS4 bits) and left stick from every source, for the port's own menus; never taken by the game. */
void runtime_pad_android_menu_state(int player, uint32_t *buttons, uint8_t *left_x, uint8_t *left_y);
/* Opens the Comms Wheel at player 1's next pad read, as its controller shortcut would (Android's game menu). */
void runtime_pad_android_comms_open(void);
/* PS4 bits held on player 1-4's own gamepad alone (0 without one): the controller Exit Game chord's input. */
uint32_t runtime_pad_android_gamepad_buttons(int player);
/* Player 1-4's vibration as the game last set it, with Controller Rumble on: large motor << 8 | small motor (0: still),
 * and in bits 16-30 a count of the game's calls. */
int runtime_pad_android_rumble(int player);
/* The input device id of player 1-4's gamepad, -1 without one. */
int32_t runtime_pad_android_device(int player);

#ifdef __cplusplus
}
#endif

#endif
