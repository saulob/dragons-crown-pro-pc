/* SPDX-License-Identifier: GPL-2.0-or-later
 * The Android pad adapter through the guest's own imports (scePadInit, scePadOpen, scePadReadState) with the calls the
 * JNI bridge makes, without a physical controller. */
#include "../android/native/runtime_pad_android.c"

#include <stdlib.h>

static int failures;
static void check(int ok, const char *what) {
    if (!ok) {
        ++failures;
        printf("FAIL  %s\n", what);
    }
}

/* The contract of src/runtime_services.c: user ids 1-4 are players 1-4 once logged in, 0 otherwise; user 1 is logged
 * in from the start and the others when a controller takes their slot. */
static unsigned logged_in = 1;
int runtime_user_player(int32_t user) {
    if (user < 1 || user > 4) return 0;
    return logged_in >> (user - 1) & 1 ? user : 0;
}

static uint32_t (*list_input)(void);
void dcpgpu_choice_set_input(uint32_t (*buttons)(void)) { list_input = buttons; }

typedef ABI int32_t (*PadInit)(void);
typedef ABI int32_t (*PadOpen)(int32_t, int32_t, int32_t, const void *);
typedef ABI int32_t (*PadGetHandle)(int32_t, int32_t, int32_t);
typedef ABI int32_t (*PadReadState)(int32_t, PadData *);
typedef ABI int32_t (*PadRead)(int32_t, PadData *, int32_t);
typedef ABI int32_t (*PadInfo)(int32_t, ControllerInfo *);

static PadReadState read_state;
static PadRead read_buffered;
static int32_t handle;

static PadData guest_read(void) {
    PadData d;
    memset(&d, 0xcd, sizeof(d));
    check(read_state(handle, &d) == 0, "scePadReadState succeeds on the opened handle");
    return d;
}

static void press(uint32_t buttons, int lx, int ly) { runtime_pad_android_virtual(buttons, 0, lx, ly, -1, -1, 0, 0); }

/* Reads until the presses the game has not seen are used up, as a held button that was read DCP_VIRTUAL_PAD_TAP_READS
 * times. */
static void settle(void) {
    for (int i = 0; i < DCP_VIRTUAL_PAD_TAP_READS; ++i) guest_read();
}

int main(void) {
    runtime_pad_android_virtual_enabled(1);
    press(BTN_CROSS, -1, -1);

    PadInit init = (PadInit)runtime_pad_resolve("scePadInit");
    PadOpen open_pad = (PadOpen)runtime_pad_resolve("scePadOpen");
    PadGetHandle get_handle = (PadGetHandle)runtime_pad_resolve("scePadGetHandle");
    PadInfo info = (PadInfo)runtime_pad_resolve("scePadGetControllerInformation");
    read_state = (PadReadState)runtime_pad_resolve("scePadReadState");
    read_buffered = (PadRead)runtime_pad_resolve("scePadRead");
    if (!init || !open_pad || !get_handle || !info || !read_state || !read_buffered) {
        printf("FAIL  the pad imports resolve\n");
        return 1;
    }
    check(init() == 0, "scePadInit");
    handle = open_pad(1, 0, 0, NULL);
    check(handle == 1, "user 1 opens pad handle 1, as the desktop runtime");
    check(open_pad(1, 0, 0, NULL) == ERR_ALREADY_OPENED, "a second open of user 1 is refused");
    check(get_handle(1, 0, 0) == 1, "scePadGetHandle finds user 1's handle");
    check(open_pad(2, 0, 0, NULL) == ERR_USER_NOT_LOGIN, "user 2 is not logged in");
    PadData unused;
    check(read_state(2, &unused) == ERR_INVALID_HANDLE, "handle 2 is not open");

    ControllerInfo controller;
    check(info(handle, &controller) == 0 && controller.connected == 1 && controller.connected_count == 1,
          "the on-screen controller is a connected player 1 without any gamepad");

    PadData d = guest_read();
    check(d.connected == 1 && d.connected_count == 1, "player 1 reads connected without any gamepad");
    check((d.buttons & BTN_CROSS) != 0, "a press made before the game opened its pad is not reset by scePadInit");
    check(d.left_x == 128 && d.left_y == 128 && d.right_x == 128 && d.right_y == 128, "untouched sticks are centred");
    check(d.timestamp != 0, "reads carry a timestamp");
    settle();
    press(0, -1, -1);
    d = guest_read();
    check(d.buttons == 0, "releasing Cross reaches the guest");

    press(BTN_CROSS, -1, -1);
    press(0, -1, -1);
    d = guest_read();
    check(d.buttons == BTN_CROSS, "a tap between two guest reads still reaches the guest");
    settle();
    check(guest_read().buttons == 0, "the tap ends after the reads it owed");

    press(BTN_LEFT, -1, -1);
    check(guest_read().buttons == BTN_LEFT, "D-pad left reaches the guest");
    press(BTN_RIGHT, -1, -1);
    check(guest_read().buttons & BTN_RIGHT, "D-pad right reaches the guest");
    settle();
    press(0, -1, -1);
    settle();

    press(BTN_SQUARE, 0, 255);
    d = guest_read();
    check(d.buttons == BTN_SQUARE && d.left_x == 0 && d.left_y == 255 && d.right_x == 128,
          "movement and attack at the same time");
    PadData buffered;
    check(read_buffered(handle, &buffered, 1) == 1 && buffered.left_x == 0 && (buffered.buttons & BTN_SQUARE),
          "scePadRead returns the same state");

    runtime_pad_android_release();
    d = guest_read();
    check(d.buttons == 0 && d.left_x == 128 && d.left_y == 128 && d.touch_count == 0, "a cancelled touch leaves nothing held");

    runtime_pad_android_virtual(0, 2, -1, -1, -1, -1, 0, 0);
    d = guest_read();
    check((d.buttons & BTN_TOUCHPAD) && d.touch_count == 1 && d.touches[0].x == 1440,
          "TOUCH is a right-side touchpad click");
    runtime_pad_android_release();
    settle();

    runtime_pad_android_virtual(BTN_R2, 0, -1, -1, -1, -1, 255, 0);
    d = guest_read();
    check((d.buttons & BTN_R2) && d.r2 == 255, "R2 reports full travel");
    runtime_pad_android_release();

    runtime_pad_android_connected(1);
    runtime_pad_android_key(DCP_AKEY_BUTTON_X, 1);
    runtime_pad_android_axes(0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    press(BTN_CROSS, 255, -1);
    d = guest_read();
    check(d.buttons == (BTN_SQUARE | BTN_CROSS), "gamepad and on-screen buttons add up");
    check(d.left_x == 255 && d.right_x == 255, "the touched stick replaces the gamepad's, the other stays the gamepad's");
    settle();
    press(0, -1, -1);
    d = guest_read();
    check(d.buttons == BTN_SQUARE && d.left_x == 128, "releasing the on-screen controls keeps the gamepad's input");
    runtime_pad_android_key(DCP_AKEY_BUTTON_X, 0);
    runtime_pad_android_connected(0);
    check(guest_read().connected == 1, "a removed gamepad leaves player 1 connected while the on-screen controls are on");
    runtime_pad_android_virtual_enabled(0);
    check(guest_read().connected == 0, "with neither, a gamepad that was removed reads disconnected, as on a PS4");
    runtime_pad_android_virtual_enabled(1);

    press(BTN_DOWN, -1, -1);
    check(list_input && (list_input() & BTN_DOWN), "the save list reads the on-screen controls");

    if (failures) {
        printf("FAIL  %d Android pad check(s) failed\n", failures);
        return 1;
    }
    printf("PASS  Android pad tests\n");
    return 0;
}
