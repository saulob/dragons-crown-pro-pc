/* SPDX-License-Identifier: GPL-2.0-or-later
 * Android gamepad events to PS4 pad state, with the desktop mapping of src/runtime_pad.c (SDL gamepad layout,
 * stick dead zone, trigger button threshold). */
#ifndef DCP_PAD_ANDROID_MAP_H
#define DCP_PAD_ANDROID_MAP_H

#include <math.h>
#include <stdint.h>

#include "dcp_pad_buttons.h"

/* android.view.KeyEvent key codes. */
enum {
    DCP_AKEY_DPAD_UP = 19, DCP_AKEY_DPAD_DOWN = 20, DCP_AKEY_DPAD_LEFT = 21,
    DCP_AKEY_DPAD_RIGHT = 22, DCP_AKEY_BUTTON_A = 96, DCP_AKEY_BUTTON_B = 97, DCP_AKEY_BUTTON_X = 99,
    DCP_AKEY_BUTTON_Y = 100, DCP_AKEY_BUTTON_L1 = 102, DCP_AKEY_BUTTON_R1 = 103, DCP_AKEY_BUTTON_L2 = 104,
    DCP_AKEY_BUTTON_R2 = 105, DCP_AKEY_BUTTON_THUMBL = 106, DCP_AKEY_BUTTON_THUMBR = 107,
    DCP_AKEY_BUTTON_START = 108, DCP_AKEY_BUTTON_SELECT = 109,
};

#define DCP_ANDROID_STICK_DEADZONE 0.10f
#define DCP_ANDROID_TRIGGER_BUTTON 30

/* South/East/West/North as SDL's gamepad layout; Select takes the touchpad like SDL's Back on the desktop. */
static inline uint32_t dcp_android_pad_button(int keycode) {
    switch (keycode) {
    case DCP_AKEY_BUTTON_A: return BTN_CROSS;
    case DCP_AKEY_BUTTON_B: return BTN_CIRCLE;
    case DCP_AKEY_BUTTON_X: return BTN_SQUARE;
    case DCP_AKEY_BUTTON_Y: return BTN_TRIANGLE;
    case DCP_AKEY_BUTTON_L1: return BTN_L1;
    case DCP_AKEY_BUTTON_R1: return BTN_R1;
    case DCP_AKEY_BUTTON_L2: return BTN_L2;
    case DCP_AKEY_BUTTON_R2: return BTN_R2;
    case DCP_AKEY_BUTTON_THUMBL: return BTN_L3;
    case DCP_AKEY_BUTTON_THUMBR: return BTN_R3;
    case DCP_AKEY_BUTTON_START: return BTN_OPTIONS;
    case DCP_AKEY_BUTTON_SELECT: return BTN_TOUCHPAD;
    case DCP_AKEY_DPAD_UP: return BTN_UP;
    case DCP_AKEY_DPAD_DOWN: return BTN_DOWN;
    case DCP_AKEY_DPAD_LEFT: return BTN_LEFT;
    case DCP_AKEY_DPAD_RIGHT: return BTN_RIGHT;
    default: return 0;
    }
}

/* -1..1 (Android axis) to 0..255 with the desktop's scaled dead zone; NaN is centred. */
static inline uint8_t dcp_android_pad_stick(float v) {
    if (!(v == v)) v = 0.f;
    if (v > 1.f) v = 1.f;
    if (v < -1.f) v = -1.f;
    const float magnitude = fabsf(v);
    float f = magnitude <= DCP_ANDROID_STICK_DEADZONE
                  ? 0.f
                  : (v > 0 ? v - DCP_ANDROID_STICK_DEADZONE : v + DCP_ANDROID_STICK_DEADZONE) /
                        (1.f - DCP_ANDROID_STICK_DEADZONE);
    const int x = (int)lroundf(f * 127.5f + 127.5f);
    return (uint8_t)(x < 0 ? 0 : x > 255 ? 255 : x);
}

/* 0..1 to 0..255. */
static inline uint8_t dcp_android_pad_trigger(float v) {
    if (!(v == v) || v < 0.f) v = 0.f;
    if (v > 1.f) v = 1.f;
    return (uint8_t)lroundf(v * 255.f);
}

/* AXIS_HAT_X/Y (-1, 0 or 1) to D-pad bits. */
static inline uint32_t dcp_android_pad_hat(float x, float y) {
    uint32_t bits = 0;
    if (x < -0.5f) bits |= BTN_LEFT;
    if (x > 0.5f) bits |= BTN_RIGHT;
    if (y < -0.5f) bits |= BTN_UP;
    if (y > 0.5f) bits |= BTN_DOWN;
    return bits;
}

/* Analog triggers also press L2/R2 past the desktop threshold; a digital L2/R2 key reports a full trigger. */
static inline uint32_t dcp_android_pad_trigger_bits(uint8_t l2, uint8_t r2) {
    return (l2 > DCP_ANDROID_TRIGGER_BUTTON ? BTN_L2 : 0u) | (r2 > DCP_ANDROID_TRIGGER_BUTTON ? BTN_R2 : 0u);
}

/* The on-screen controller's own state; the gamepad's is never touched by it. */
typedef struct {
    uint32_t buttons;
    int touchpad;             /* 0 none, 1 left-side click, 2 right-side click */
    int lx, ly, rx, ry;       /* -1 while that stick has no finger */
    uint8_t l2, r2;
} DcpVirtualPad;

#define DCP_VIRTUAL_PAD_NEUTRAL {0, 0, -1, -1, -1, -1, 0, 0}

/* A tap shorter than a frame stays pressed until the game has read it, as the tap click of src/dcp_touchscreen.c. The age
 * limit keeps a tap made while nothing reads the pad from confirming a later dialog. */
#define DCP_VIRTUAL_PAD_TAP_READS 3
#define DCP_VIRTUAL_PAD_TAP_US 500000u

typedef struct {
    DcpVirtualPad held;
    uint32_t unread[32];      /* reads each button still owes the game */
    int side_unread, side;
    uint64_t pressed_us[32], side_us;
} DcpVirtualInput;

static inline void dcp_virtual_input_reset(DcpVirtualInput *v) {
    const DcpVirtualInput neutral = {DCP_VIRTUAL_PAD_NEUTRAL, {0}, 0, 0, {0}, 0};
    *v = neutral;
}

static inline void dcp_virtual_input_set(DcpVirtualInput *v, const DcpVirtualPad *now, uint64_t time_us) {
    for (int i = 0; i < 32; ++i) {
        const uint32_t bit = 1u << i;
        if ((now->buttons & bit) && !(v->held.buttons & bit)) {
            v->unread[i] = DCP_VIRTUAL_PAD_TAP_READS;
            v->pressed_us[i] = time_us;
        }
    }
    if (now->touchpad && now->touchpad != v->held.touchpad) {
        v->side = now->touchpad;
        v->side_unread = DCP_VIRTUAL_PAD_TAP_READS;
        v->side_us = time_us;
    }
    v->held = *now;
}

/* One game read: what is held, plus presses it has not seen yet. */
static inline DcpVirtualPad dcp_virtual_input_read(DcpVirtualInput *v, uint64_t time_us) {
    DcpVirtualPad out = v->held;
    for (int i = 0; i < 32; ++i) {
        if (!v->unread[i]) continue;
        if (time_us - v->pressed_us[i] <= DCP_VIRTUAL_PAD_TAP_US) out.buttons |= 1u << i;
        --v->unread[i];
    }
    if (v->side_unread) {
        if (!out.touchpad && time_us - v->side_us <= DCP_VIRTUAL_PAD_TAP_US) out.touchpad = v->side;
        --v->side_unread;
    }
    if (out.buttons & BTN_L2) out.l2 = 255;
    if (out.buttons & BTN_R2) out.r2 = 255;
    return out;
}

/* Buttons add up, a virtual stick replaces the gamepad's only while a finger holds it, triggers take the larger value. */
static inline void dcp_android_pad_merge(const DcpVirtualPad *v, uint32_t *buttons, uint8_t *lx, uint8_t *ly,
                                         uint8_t *rx, uint8_t *ry, uint8_t *l2, uint8_t *r2) {
    *buttons |= v->buttons;
    if (v->touchpad) *buttons |= BTN_TOUCHPAD;
    if (v->lx >= 0) *lx = (uint8_t)(v->lx > 255 ? 255 : v->lx);
    if (v->ly >= 0) *ly = (uint8_t)(v->ly > 255 ? 255 : v->ly);
    if (v->rx >= 0) *rx = (uint8_t)(v->rx > 255 ? 255 : v->rx);
    if (v->ry >= 0) *ry = (uint8_t)(v->ry > 255 ? 255 : v->ry);
    if (v->l2 > *l2) *l2 = v->l2;
    if (v->r2 > *r2) *r2 = v->r2;
}

/* The left stick as up/down in the port's save list, with the desktop's half-deflection threshold. */
static inline uint32_t dcp_android_pad_list_bits(uint8_t left_y) {
    return left_y < 65 ? BTN_UP : left_y > 191 ? BTN_DOWN : 0u;
}

#endif
