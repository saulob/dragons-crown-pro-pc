/* SPDX-License-Identifier: GPL-2.0-or-later
 * Narrow Android libScePad adapter matching the desktop PS4 PadData (120 bytes) and ControllerInfo (28 bytes)
 * contracts without SDL3. Each gamepad GameActivity forwards takes a player as on the desktop; player 1 is also the
 * on-screen controller. Without either, player 1 reads neutral and connected until a gamepad has been seen, so the boot
 * never stops at a reconnect prompt. */
#define _GNU_SOURCE
#include "runtime.h"
#include "dcp_pad_face.h"
#include "dcp_pad_owner.h"
#include "dcpgpu.h"
#include "dcp_touchscreen.h"
#include "exit_game_hook.h"
#include "network_access.h"
#include "pad_android_map.h"
#include "runtime_pad_android.h"
#include "runtime_pad_rumble.h"
#include "touch_absolute.h"
#ifdef DCP_ANDROID_GPU
#include "comms_session.h"
#endif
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
typedef struct {
    uint32_t key_buttons, hat_buttons;
    uint8_t left_x, left_y, right_x, right_y, l2, r2;
    int present;    /* a gamepad drives this player */
    int32_t device; /* its Android input device id */
} PhysicalPad;
#define NEUTRAL_PAD {0, 0, 128, 128, 128, 128, 0, 0, 0, 0}
static PhysicalPad physical[MAX_PADS] = {NEUTRAL_PAD, NEUTRAL_PAD, NEUTRAL_PAD, NEUTRAL_PAD};
static int gamepad_seen;
static DcpPadOwners owners;
static int owners_ready;
#define MAX_LISTED 16
static int32_t listed[MAX_LISTED]; /* the connected gamepads, with a player or not */
static size_t listed_count;
static DcpVirtualInput on_screen = {DCP_VIRTUAL_PAD_NEUTRAL, {0}, 0, 0, {0}, 0};
static int on_screen_enabled;
enum { TOUCHSCREEN_PAD = 1 }; /* the touchscreen is player 1's: pad handle 1, slots[0] */
static int direct_touch = 1;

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

/* Under `lock`. */
static int player1_connected(void) { return !gamepad_seen || physical[0].present || on_screen_enabled; }
static int slot_connected(int slot) { return slot == 0 ? player1_connected() : physical[slot].present; }

static void ensure_owners(void) {
    if (owners_ready) return;
    dcp_pad_owners_init(&owners);
    owners_ready = 1;
}

static void clear_input(PhysicalPad *p) {
    p->key_buttons = p->hat_buttons = 0;
    p->left_x = p->left_y = p->right_x = p->right_y = 128;
    p->l2 = p->r2 = 0;
}

/* Under `lock`: the player a device drives; -1 for a gamepad beyond the fourth, player 1 for a device that is not a
 * gamepad. */
static int input_slot(int32_t device) {
    ensure_owners();
    const int slot = dcp_pad_owners_slot_of(&owners, (uint32_t)device);
    if (slot >= 0) return slot;
    for (size_t i = 0; i < listed_count; ++i)
        if (listed[i] == device) return -1;
    return 0;
}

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
    out->connected = (uint8_t)slot_connected(slot);
    if (out->connected) {
        const PhysicalPad *p = &physical[slot];
        uint8_t l2 = p->l2, r2 = p->r2;
        if (p->key_buttons & BTN_L2) l2 = 255;
        if (p->key_buttons & BTN_R2) r2 = 255;
        out->buttons = dcp_pad_face_bits(dcp_pad_face_swapped(dcpgpu_nintendo_controls(), slot), p->key_buttons) | p->hat_buttons |
                       dcp_android_pad_trigger_bits(l2, r2);
        out->left_x = p->left_x;
        out->left_y = p->left_y;
        out->right_x = p->right_x;
        out->right_y = p->right_y;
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
                uint16_t x = screen.x, y = screen.y;
                if (direct_touch) touch_absolute_remap(TOUCHSCREEN_PAD, &x, &y);
                out->touches[0] = (PadTouch){.x = x, .y = y, .id = screen.id};
                out->touch_count = 1;
            }
            touch_absolute_set_contact(direct_touch && screen.touch ? TOUCHSCREEN_PAD : 0);
        }
        if (v.touchpad) touch_click(out, v.touchpad == 2);
        else if (out->buttons & BTN_TOUCHPAD) touch_click(out, 0);
    }
    pthread_mutex_unlock(&lock);
    out->connected_count = out->connected;
    out->timestamp = now_us();
}

static int listed_in(const int32_t *ids, size_t count, int32_t device) {
    for (size_t i = 0; i < count; ++i)
        if (ids[i] == device) return 1;
    return 0;
}

/* As refresh_gamepads in src/runtime_pad.c: a removed gamepad frees its player, who stays logged in, as on the PS4. */
void runtime_pad_android_devices(const int32_t *ids, const uint64_t *identities, const int32_t *numbers, size_t count) {
    if (count > MAX_LISTED) count = MAX_LISTED;
    DcpPadDevice devices[MAX_LISTED];
    for (size_t i = 0; i < count; ++i)
        devices[i] = (DcpPadDevice){(uint32_t)ids[i], identities[i], numbers[i] > 0 ? numbers[i] - 1 : -1};
    DcpPadAssignment assigned[MAX_PADS];
    pthread_mutex_lock(&lock);
    ensure_owners();
    for (int slot = 0; slot < MAX_PADS; ++slot) {
        if (!physical[slot].present || listed_in(ids, count, physical[slot].device)) continue;
        printf("Runtime: gamepad %d disconnected\n", slot + 1);
        dcp_pad_owners_release(&owners, slot);
        clear_input(&physical[slot]);
        physical[slot].present = 0;
    }
    if (count) memcpy(listed, ids, count * sizeof(*ids));
    listed_count = count;
    const size_t n = dcp_pad_owners_assign(&owners, devices, count, assigned, MAX_PADS);
    for (size_t i = 0; i < n; ++i) {
        PhysicalPad *p = &physical[assigned[i].slot];
        clear_input(p);
        p->present = 1;
        p->device = (int32_t)assigned[i].device.instance;
        gamepad_seen = 1;
    }
    pthread_mutex_unlock(&lock);
    for (size_t i = 0; i < n; ++i) {
        printf("Runtime: gamepad %d connected (Android input device %d)\n", assigned[i].slot + 1,
               (int)assigned[i].device.instance);
        dcp_pad_telemetry_record(&assigned[i]);
        runtime_user_login(assigned[i].slot + 1);
    }
}

int runtime_pad_android_key(int32_t device, int keycode, int down) {
    const uint32_t bit = dcp_android_pad_button(keycode);
    if (!bit) return 0;
    pthread_mutex_lock(&lock);
    const int slot = input_slot(device);
    if (slot >= 0 && down) physical[slot].key_buttons |= bit;
    else if (slot >= 0) physical[slot].key_buttons &= ~bit;
    pthread_mutex_unlock(&lock);
    return 1;
}

void runtime_pad_android_axes(int32_t device, float lx, float ly, float rx, float ry, float l2, float r2, float hat_x,
                              float hat_y) {
    pthread_mutex_lock(&lock);
    const int slot = input_slot(device);
    if (slot >= 0) {
        PhysicalPad *p = &physical[slot];
        p->left_x = dcp_android_pad_stick(lx);
        p->left_y = dcp_android_pad_stick(ly);
        p->right_x = dcp_android_pad_stick(rx);
        p->right_y = dcp_android_pad_stick(ry);
        p->l2 = dcp_android_pad_trigger(l2);
        p->r2 = dcp_android_pad_trigger(r2);
        p->hat_buttons = dcp_android_pad_hat(hat_x, hat_y);
    }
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

void runtime_pad_android_direct_touch(int enabled) {
    pthread_mutex_lock(&lock);
    const int changed = direct_touch != !!enabled;
    direct_touch = !!enabled;
    pthread_mutex_unlock(&lock);
    if (!enabled) touch_absolute_set_contact(0);
    if (changed)
        printf("Runtime: touchscreen %s\n", enabled ? (touch_absolute_ready() ? "Direct Touch" : "Direct Touch "
               "requested; this build uses PS4 Touchpad") : "PS4 Touchpad");
}

void runtime_pad_android_release(void) {
    pthread_mutex_lock(&lock);
    dcp_virtual_input_reset(&on_screen);
    for (int slot = 0; slot < MAX_PADS; ++slot) clear_input(&physical[slot]);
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
    const int present = physical[slot].present;
    pthread_mutex_unlock(&lock);
    printf("Runtime: pad %d opened for user %d (%s)\n", player, user,
           player == 1 ? "on-screen controller or Android gamepad" : present ? "Android gamepad" : "no gamepad yet");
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

static void neutral(PadData *d) {
    memset(d->touches, 0, sizeof(d->touches));
    d->buttons = 0;
    d->left_x = d->left_y = d->right_x = d->right_y = 128;
    d->l2 = d->r2 = 0;
    d->touch_count = 0;
}

static int comms_open_request;

void runtime_pad_android_comms_open(void) { __atomic_store_n(&comms_open_request, 1, __ATOMIC_RELEASE); }

/* As src/runtime_pad.c: the Network Menu shortcut keeps player 1's Triangle while it is armed, and after the Network
 * Menu closes the buttons stay hidden until released. */
static void apply_network_shortcut(PadData *d) {
    if (network_shortcut_pad_filter((d->buttons & BTN_TRIANGLE) != 0)) d->buttons &= ~BTN_TRIANGLE;
    if (network_menu_pad_hold(d->buttons != 0)) d->buttons = 0;
}

#ifdef DCP_ANDROID_GPU
/* src/runtime_pad.c's Comms Wheel step for player 1: the wheel is modal and owns D-pad Up, the right stick, Cross and
 * Circle while open. Player 1's Select (the touchpad click) is the desktop's Back button. */
static void apply_comms_wheel(PadData *d) {
    uint8_t pad_buttons = 0;
    if (d->buttons & BTN_TOUCHPAD) pad_buttons |= DCP_COMMS_PAD_BACK;
    if (d->buttons & BTN_L1) pad_buttons |= DCP_COMMS_PAD_L1;
    if (d->buttons & BTN_R1) pad_buttons |= DCP_COMMS_PAD_R1;
    if (d->buttons & BTN_UP) pad_buttons |= DCP_COMMS_PAD_DPAD_UP;
    const DcpCommsPadIn in = {pad_buttons, comms_session_available(), d->right_x, d->right_y,
                              (d->buttons & BTN_CIRCLE) != 0, (d->buttons & BTN_CROSS) != 0, 0,
                              __atomic_exchange_n(&comms_open_request, 0, __ATOMIC_ACQ_REL)};
    DcpCommsPadOut wheel;
    dcpgpu_comms_wheel_step(&in, &wheel);
    if (wheel.hide_dpad_up) d->buttons &= ~BTN_UP;
    if (wheel.hide_pad_buttons & DCP_COMMS_PAD_BACK) {
        d->buttons &= ~BTN_TOUCHPAD;
        memset(d->touches, 0, sizeof(d->touches));
        d->touch_count = 0;
    }
    if (wheel.hide_pad_buttons & DCP_COMMS_PAD_L1) d->buttons &= ~BTN_L1;
    if (wheel.hide_pad_buttons & DCP_COMMS_PAD_R1) d->buttons &= ~BTN_R1;
    if (wheel.hide_cross) d->buttons &= ~BTN_CROSS;
    if (wheel.hide_circle) d->buttons &= ~BTN_CIRCLE;
    if (wheel.neutral_right_stick) d->right_x = d->right_y = 128;
    if (wheel.neutral_keyboard_axes) d->left_x = d->left_y = d->right_x = d->right_y = 128;
    if (wheel.send >= 0) comms_session_send(wheel.send);
}
#endif

static void game_read(int32_t handle, int slot, PadData *out) {
    static int hold_after_capture;
    fill_state(slot, out, 1);
    __atomic_add_fetch(&pad_reads, 1, __ATOMIC_RELAXED);
    if (slot != 0) return;
    pthread_mutex_lock(&lock);
    /* As src/runtime_pad.c: the Options menu, the cheat menu and the port's dialogs hold the game's input neutral, and
     * what is still held when they close (the Cross that accepted) stays hidden until released. The port-owned Exit
     * Game row takes player 1's accept the same way. */
    if (dcpgpu_overlay_captures_input()) {
        neutral(out);
        hold_after_capture = 1;
    } else if (exit_game_filter_accept((out->buttons & (exit_game_accept_east() ? BTN_CIRCLE : BTN_CROSS)) != 0)) {
        neutral(out);
        hold_after_capture = 1;
    } else {
        apply_network_shortcut(out);
#ifdef DCP_ANDROID_GPU
        apply_comms_wheel(out);
#endif
        if (hold_after_capture) {
            if (out->buttons) out->buttons = 0;
            else hold_after_capture = 0;
        }
    }
    debug_saulo_read(handle, out);
    pthread_mutex_unlock(&lock);
}

void runtime_pad_android_menu_state(uint32_t *buttons, uint8_t *left_x, uint8_t *left_y) {
    PadData d;
    fill_state(0, &d, 0);
    *buttons = d.buttons;
    *left_x = d.left_x;
    *left_y = d.left_y;
}

uint32_t runtime_pad_android_gamepad_buttons(int player) {
    if (player < 1 || player > MAX_PADS) return 0;
    pthread_mutex_lock(&lock);
    const PhysicalPad *p = &physical[player - 1];
    const uint32_t buttons = p->present ? p->key_buttons | p->hat_buttons : 0;
    pthread_mutex_unlock(&lock);
    return buttons;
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
    info->connected = (uint8_t)slot_connected(slot);
    pthread_mutex_unlock(&lock);
    info->connected_count = info->connected;
    return 0;
}

static ABI int32_t pad_ok_handle(int32_t handle) { return open_slot(handle) >= 0 ? 0 : ERR_INVALID_HANDLE; }
static ABI int32_t pad_ok_handle_flag(int32_t handle, uint8_t flag) { (void)flag; return pad_ok_handle(handle); }
static ABI int32_t pad_ok_handle_ptr(int32_t handle, const uint8_t *p) { (void)p; return pad_ok_handle(handle); }

/* As src/runtime_pad.c: each player's motors, large << 8 | small, while Controller Rumble is on, and in bits 16-30 a
 * count of the game's calls, so that a renewed vibration is renewed; the activity drives that player's gamepad from it. */
static uint32_t rumble_motors[MAX_PADS], rumble_calls;
static ABI int32_t pad_vibration(int32_t handle, const uint8_t *param) {
    const int slot = open_slot(handle);
    if (slot < 0) return ERR_INVALID_HANDLE;
    if (!param) return ERR_INVALID_ARG;
    const uint32_t call = (__atomic_add_fetch(&rumble_calls, 1, __ATOMIC_RELAXED) & 0x7fff) << 16;
    __atomic_store_n(&rumble_motors[slot], call | (dcpgpu_controller_rumble() ? (uint32_t)param[0] << 8 | param[1] : 0),
                     __ATOMIC_RELEASE);
    return 0;
}
int runtime_pad_android_rumble(int player) {
    if (player < 1 || player > MAX_PADS) return 0;
    return (int)__atomic_load_n(&rumble_motors[player - 1], __ATOMIC_ACQUIRE);
}
int32_t runtime_pad_android_device(int player) {
    if (player < 1 || player > MAX_PADS) return -1;
    pthread_mutex_lock(&lock);
    const int32_t device = physical[player - 1].present ? physical[player - 1].device : -1;
    pthread_mutex_unlock(&lock);
    return device;
}
static void log_rumble(const char *source) {
    printf("Controller rumble: %s%s\n", dcpgpu_controller_rumble() ? "on" : "off", source);
}
void runtime_pad_rumble_changed(void) {
    log_rumble(" (Options menu)");
    if (dcpgpu_controller_rumble()) return;
    for (int slot = 0; slot < MAX_PADS; ++slot) __atomic_store_n(&rumble_motors[slot], 0, __ATOMIC_RELEASE);
}

void runtime_pad_set_settings(const char *settings_file) { (void)settings_file; }
void runtime_pad_set_rumble(int enabled) {
    dcpgpu_set_controller_rumble(enabled);
    log_rumble("");
}
int runtime_pad_slot_human(int slot) {
    if (slot == 0) return 1;
    if (slot < 0 || slot >= MAX_PADS) return 0;
    pthread_mutex_lock(&lock);
    const int present = physical[slot].present;
    pthread_mutex_unlock(&lock);
    return present;
}
int runtime_pad_player_of_instance(uint32_t instance) {
    pthread_mutex_lock(&lock);
    const int slot = owners_ready ? dcp_pad_owners_slot_of(&owners, instance) : -1;
    pthread_mutex_unlock(&lock);
    return slot;
}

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
    {"scePadSetVibration", pad_vibration},
    {"scePadResetOrientation", pad_ok_handle},
    {"scePadSetAngularVelocityDeadbandState", pad_ok_handle_flag},
    {"scePadSetTiltCorrectionState", pad_ok_handle_flag},
    {"scePadSetMotionSensorState", pad_ok_handle_flag},
};

uintptr_t runtime_pad_resolve(const char *name) { return RUNTIME_LOOKUP(exports, name); }

void runtime_pad_report(void) {
    int present[MAX_PADS];
    pthread_mutex_lock(&lock);
    const int seen = gamepad_seen;
    for (int slot = 0; slot < MAX_PADS; ++slot) present[slot] = physical[slot].present;
    pthread_mutex_unlock(&lock);
    printf("Runtime: pad reads=%zu", __atomic_load_n(&pad_reads, __ATOMIC_RELAXED));
    for (int slot = 0; slot < MAX_PADS; ++slot)
        printf(", gamepad %d=%s", slot + 1, present[slot] ? "Android gamepad" : seen ? "none" : "none seen");
    putchar('\n');
}
