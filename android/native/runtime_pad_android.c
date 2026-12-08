/* SPDX-License-Identifier: GPL-2.0-or-later
 * Narrow Android libScePad adapter matching the desktop PS4 PadData (120 bytes) and ControllerInfo (28 bytes)
 * contracts without SDL3. Player 1 is the physical gamepad GameActivity forwards, the on-screen controller or both;
 * without either it reads neutral and connected until a gamepad has been seen, so the boot never stops at a reconnect
 * prompt. */
#define _GNU_SOURCE
#include "runtime.h"
#include "dcpgpu.h"
#include "dcp_touchscreen.h"
#include "pad_android_map.h"
#include "runtime_pad_android.h"
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define ERR_INVALID_ARG ((int32_t)0x80920001)
#define ERR_INVALID_HANDLE ((int32_t)0x80920003)
#define ERR_ALREADY_OPENED ((int32_t)0x80920004)
#define ERR_NOT_INITIALIZED ((int32_t)0x80920005)
#define ERR_NO_HANDLE ((int32_t)0x80920008)
#define ERR_USER_NOT_LOGIN ((int32_t)0x809b0081)
#define MAX_PADS 4

typedef struct { uint16_t x, y; uint8_t id, reserve[3]; } PadTouch;
typedef struct {
    uint32_t buttons;
    uint8_t left_x, left_y, right_x, right_y;
    uint8_t l2, r2, analog_padding[2];
    float orientation[4], acceleration[3], angular_velocity[3];
    uint8_t touch_count, touch_reserve[3];
    uint32_t touch_held_time;
    PadTouch touches[2];
    uint8_t connected, pad0[3];
    uint64_t timestamp;
    uint8_t extension[16];
    uint8_t connected_count, reserve[2], unique_length, unique[12];
} PadData;
typedef struct {
    float pixel_density;
    uint16_t resolution_x, resolution_y;
    uint8_t dead_zone_left, dead_zone_right, connection_type, connected_count;
    uint8_t connected, pad[3];
    int32_t device_class;
    uint8_t reserve[8];
} ControllerInfo;
_Static_assert(sizeof(PadData) == 120, "OrbisPadData layout");
_Static_assert(sizeof(PadTouch) == 8, "OrbisPadTouch layout");
_Static_assert(__builtin_offsetof(PadData, touches) == 60, "OrbisPadData touch offset");
_Static_assert(__builtin_offsetof(PadData, timestamp) == 80, "OrbisPadData timestamp offset");
_Static_assert(sizeof(ControllerInfo) == 28, "OrbisPadControllerInformation layout");

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int initialized;
static size_t pad_reads;
static struct { int opened; int32_t user; } slots[MAX_PADS];
static struct {
    uint32_t key_buttons, hat_buttons;
    uint8_t left_x, left_y, right_x, right_y, l2, r2;
    int seen, connected;
} physical = {0, 0, 128, 128, 128, 128, 0, 0, 0, 0};
static DcpVirtualInput on_screen = {DCP_VIRTUAL_PAD_NEUTRAL, {0}, 0, 0, {0}, 0};
static int on_screen_enabled;

/* DEBUG_SAULO: the first touch interactions at each stage, bounded. */
#define DEBUG_SAULO_PAD_LINES 48
static int debug_saulo_lines;
static int debug_saulo_due(void) { return __atomic_fetch_add(&debug_saulo_lines, 1, __ATOMIC_RELAXED) < DEBUG_SAULO_PAD_LINES; }
/* Under `lock`. */
static void debug_saulo_read(int32_t handle, const PadData *d) {
    static uint32_t last_buttons = UINT32_MAX;
    static uint8_t last_connected = 0xff, last_lx, last_ly, last_touch;
    const int stick_moved = d->left_x != last_lx || d->left_y != last_ly;
    if (d->buttons == last_buttons && d->connected == last_connected && d->touch_count == last_touch && !stick_moved) return;
    last_buttons = d->buttons;
    last_connected = d->connected;
    last_lx = d->left_x;
    last_ly = d->left_y;
    last_touch = d->touch_count;
    if (!debug_saulo_due()) return;
    printf("DEBUG_SAULO pad guest read: handle=%d connected=%u buttons=%#x left=%u,%u right=%u,%u l2=%u r2=%u touches=%u\n",
           handle, d->connected, d->buttons, d->left_x, d->left_y, d->right_x, d->right_y, d->l2, d->r2, d->touch_count);
}

static uint64_t now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

static int open_slot(int32_t handle) {
    if (!initialized || handle < 1 || handle > MAX_PADS) return -1;
    return slots[handle - 1].opened ? handle - 1 : -1;
}

static int player1_connected(void) { return !physical.seen || physical.connected || on_screen_enabled; }

/* As src/runtime_pad.c: a click without a finger on the surface lands on the middle of that side. */
static void touch_click(PadData *d, int right) {
    d->buttons |= BTN_TOUCHPAD;
    if (d->touch_count) return;
    d->touch_count = 1;
    d->touches[0] = (PadTouch){.x = right ? 1440 : 480, .y = 471, .id = 0};
}

/* `game_read`: a read by the game, which also takes one sample of the touch surface. */
static void fill_state(int slot, PadData *out, int game_read) {
    memset(out, 0, sizeof(*out));
    out->left_x = out->left_y = out->right_x = out->right_y = 128;
    out->orientation[3] = 1.0f;
    pthread_mutex_lock(&lock);
    out->connected = slot == 0 ? (uint8_t)player1_connected() : 0;
    if (out->connected && physical.connected) {
        uint8_t l2 = physical.l2, r2 = physical.r2;
        if (physical.key_buttons & BTN_L2) l2 = 255;
        if (physical.key_buttons & BTN_R2) r2 = 255;
        out->buttons = physical.key_buttons | physical.hat_buttons | dcp_android_pad_trigger_bits(l2, r2);
        out->left_x = physical.left_x;
        out->left_y = physical.left_y;
        out->right_x = physical.right_x;
        out->right_y = physical.right_y;
        out->l2 = l2;
        out->r2 = r2;
    }
    if (slot == 0) {
        const DcpVirtualPad v = dcp_virtual_input_read(&on_screen, now_us());
        dcp_android_pad_merge(&v, &out->buttons, &out->left_x, &out->left_y, &out->right_x, &out->right_y, &out->l2,
                              &out->r2);
        if (game_read) {
            DcpTouchSample screen;
            dcp_touchscreen_sample(dcp_touchscreen_global(), &screen);
            out->buttons |= screen.buttons;
            if (screen.touch) {
                out->touches[0] = (PadTouch){.x = screen.x, .y = screen.y, .id = screen.id};
                out->touch_count = 1;
            }
        }
        if (v.touchpad) touch_click(out, v.touchpad == 2);
        else if (out->buttons & BTN_TOUCHPAD) touch_click(out, 0);
    }
    pthread_mutex_unlock(&lock);
    out->connected_count = out->connected;
    out->timestamp = now_us();
}

int runtime_pad_android_key(int keycode, int down) {
    const uint32_t bit = dcp_android_pad_button(keycode);
    if (!bit) return 0;
    pthread_mutex_lock(&lock);
    if (down) physical.key_buttons |= bit;
    else physical.key_buttons &= ~bit;
    pthread_mutex_unlock(&lock);
    return 1;
}

void runtime_pad_android_axes(float lx, float ly, float rx, float ry, float l2, float r2, float hat_x, float hat_y) {
    pthread_mutex_lock(&lock);
    physical.left_x = dcp_android_pad_stick(lx);
    physical.left_y = dcp_android_pad_stick(ly);
    physical.right_x = dcp_android_pad_stick(rx);
    physical.right_y = dcp_android_pad_stick(ry);
    physical.l2 = dcp_android_pad_trigger(l2);
    physical.r2 = dcp_android_pad_trigger(r2);
    physical.hat_buttons = dcp_android_pad_hat(hat_x, hat_y);
    pthread_mutex_unlock(&lock);
}

void runtime_pad_android_connected(int connected) {
    pthread_mutex_lock(&lock);
    if (connected) physical.seen = 1;
    if (physical.connected != !!connected) {
        physical.key_buttons = physical.hat_buttons = 0;
        physical.left_x = physical.left_y = physical.right_x = physical.right_y = 128;
        physical.l2 = physical.r2 = 0;
    }
    physical.connected = !!connected;
    pthread_mutex_unlock(&lock);
}

void runtime_pad_android_virtual(uint32_t buttons, int touchpad, int lx, int ly, int rx, int ry, int l2, int r2) {
    const DcpVirtualPad now = {buttons, touchpad == 1 || touchpad == 2 ? touchpad : 0, lx, ly, rx, ry,
                               (uint8_t)(l2 < 0 ? 0 : l2 > 255 ? 255 : l2),
                               (uint8_t)(r2 < 0 ? 0 : r2 > 255 ? 255 : r2)};
    pthread_mutex_lock(&lock);
    const int changed = now.buttons != on_screen.held.buttons || now.touchpad != on_screen.held.touchpad ||
                        (now.lx < 0) != (on_screen.held.lx < 0);
    dcp_virtual_input_set(&on_screen, &now, now_us());
    const int enabled = on_screen_enabled;
    pthread_mutex_unlock(&lock);
    if (changed && debug_saulo_due())
        printf("DEBUG_SAULO pad native virtual: enabled=%d buttons=%#x touchpad=%d left=%d,%d right=%d,%d\n", enabled,
               now.buttons, now.touchpad, now.lx, now.ly, now.rx, now.ry);
}

void runtime_pad_android_virtual_enabled(int enabled) {
    pthread_mutex_lock(&lock);
    on_screen_enabled = !!enabled;
    if (!enabled) dcp_virtual_input_reset(&on_screen);
    pthread_mutex_unlock(&lock);
    printf("Runtime: on-screen controller %s\n", enabled ? "enabled as player 1" : "disabled");
}

void runtime_pad_android_release(void) {
    pthread_mutex_lock(&lock);
    dcp_virtual_input_reset(&on_screen);
    physical.key_buttons = physical.hat_buttons = 0;
    physical.left_x = physical.left_y = physical.right_x = physical.right_y = 128;
    physical.l2 = physical.r2 = 0;
    pthread_mutex_unlock(&lock);
    dcp_touchscreen_release_all(dcp_touchscreen_global());
}

/* The save list (sceSaveDataDialog) reads the pad itself: the game stops reading it while the list is open. */
static uint32_t list_buttons(void) {
    PadData state;
    fill_state(0, &state, 0);
    return state.buttons | dcp_android_pad_list_bits(state.left_y);
}

static ABI int32_t pad_init(void) {
    pthread_mutex_lock(&lock);
    initialized = 1;
    pthread_mutex_unlock(&lock);
    dcpgpu_choice_set_input(list_buttons);
    return 0;
}

static ABI int32_t pad_open(int32_t user, int32_t type, int32_t index, const void *param) {
    (void)param;
    if (!initialized) return ERR_NOT_INITIALIZED;
    if ((type != 0 && type != 2) || index) return ERR_INVALID_ARG;
    /* runtime_user_player is 1-based (0: not logged in); the handle is the player, as on the desktop. */
    const int player = runtime_user_player(user);
    if (player < 1 || player > MAX_PADS) return ERR_USER_NOT_LOGIN;
    const int slot = player - 1;
    pthread_mutex_lock(&lock);
    if (slots[slot].opened) {
        pthread_mutex_unlock(&lock);
        return ERR_ALREADY_OPENED;
    }
    slots[slot].opened = 1;
    slots[slot].user = user;
    pthread_mutex_unlock(&lock);
    printf("Runtime: pad %d opened for user %d (%s)\n", player, user,
           player == 1 ? "on-screen controller or Android gamepad" : "not connected on Android");
    return player;
}

static ABI int32_t pad_close(int32_t handle) {
    pthread_mutex_lock(&lock);
    const int slot = open_slot(handle);
    if (slot >= 0) {
        slots[slot].opened = 0;
        slots[slot].user = 0;
    }
    pthread_mutex_unlock(&lock);
    return slot >= 0 ? 0 : ERR_INVALID_HANDLE;
}

static ABI int32_t pad_get_handle(int32_t user, int32_t type, int32_t index) {
    if (!initialized) return ERR_NOT_INITIALIZED;
    if ((type != 0 && type != 2) || index) return ERR_INVALID_ARG;
    int32_t handle = ERR_NO_HANDLE;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < MAX_PADS; ++i)
        if (slots[i].opened && slots[i].user == user) handle = i + 1;
    pthread_mutex_unlock(&lock);
    return handle;
}

static void game_read(int32_t handle, int slot, PadData *out) {
    fill_state(slot, out, 1);
    __atomic_add_fetch(&pad_reads, 1, __ATOMIC_RELAXED);
    if (slot != 0) return;
    pthread_mutex_lock(&lock);
    debug_saulo_read(handle, out);
    pthread_mutex_unlock(&lock);
}

static ABI int32_t pad_read_state(int32_t handle, PadData *out) {
    const int slot = open_slot(handle);
    if (slot < 0) {
        static int debug_saulo_closed;
        if (__atomic_fetch_add(&debug_saulo_closed, 1, __ATOMIC_RELAXED) < 4)
            printf("DEBUG_SAULO pad guest read: handle=%d is not open\n", handle);
        return ERR_INVALID_HANDLE;
    }
    if (!out) return ERR_INVALID_ARG;
    game_read(handle, slot, out);
    return 0;
}

static ABI int32_t pad_read(int32_t handle, PadData *out, int32_t count) {
    const int slot = open_slot(handle);
    if (slot < 0) return ERR_INVALID_HANDLE;
    if (!out || count < 1) return ERR_INVALID_ARG;
    game_read(handle, slot, out);
    return 1;
}

static ABI int32_t pad_info(int32_t handle, ControllerInfo *info) {
    const int slot = open_slot(handle);
    if (slot < 0) return ERR_INVALID_HANDLE;
    if (!info) return ERR_INVALID_ARG;
    memset(info, 0, sizeof(*info));
    info->pixel_density = 44.86f;
    info->resolution_x = 1920;
    info->resolution_y = 943;
    info->dead_zone_left = info->dead_zone_right = 2;
    pthread_mutex_lock(&lock);
    info->connected = slot == 0 ? (uint8_t)player1_connected() : 0;
    pthread_mutex_unlock(&lock);
    info->connected_count = info->connected;
    return 0;
}

static ABI int32_t pad_ok_handle(int32_t handle) { return open_slot(handle) >= 0 ? 0 : ERR_INVALID_HANDLE; }
static ABI int32_t pad_ok_handle_flag(int32_t handle, uint8_t flag) { (void)flag; return pad_ok_handle(handle); }
static ABI int32_t pad_ok_handle_ptr(int32_t handle, const uint8_t *p) { (void)p; return pad_ok_handle(handle); }

void runtime_pad_set_settings(const char *settings_file) { (void)settings_file; }
void runtime_pad_set_rumble(int enabled) { (void)enabled; }
int runtime_pad_slot_human(int slot) { return slot == 0; }
int runtime_pad_player_of_instance(uint32_t instance) { (void)instance; return -1; }

static const RuntimeExport exports[] = {
    {"scePadGetHandle", pad_get_handle},
    {"scePadSetLightBar", pad_ok_handle_ptr},
    {"scePadResetLightBar", pad_ok_handle},
    {"scePadInit", pad_init},
    {"scePadOpen", pad_open},
    {"scePadClose", pad_close},
    {"scePadReadState", pad_read_state},
    {"scePadRead", pad_read},
    {"scePadGetControllerInformation", pad_info},
    {"scePadSetVibration", pad_ok_handle_ptr},
    {"scePadResetOrientation", pad_ok_handle},
    {"scePadSetAngularVelocityDeadbandState", pad_ok_handle_flag},
    {"scePadSetTiltCorrectionState", pad_ok_handle_flag},
    {"scePadSetMotionSensorState", pad_ok_handle_flag},
};

uintptr_t runtime_pad_resolve(const char *name) { return RUNTIME_LOOKUP(exports, name); }

void runtime_pad_report(void) {
    pthread_mutex_lock(&lock);
    const int seen = physical.seen, connected = physical.connected;
    pthread_mutex_unlock(&lock);
    printf("Runtime: pad reads=%zu (Android gamepad: %s)\n", __atomic_load_n(&pad_reads, __ATOMIC_RELAXED),
           connected ? "connected" : seen ? "disconnected" : "none seen, neutral");
}
