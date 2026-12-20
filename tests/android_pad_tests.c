/* SPDX-License-Identifier: GPL-2.0-or-later
 * The Android pad adapter through the guest's own imports (scePadInit, scePadOpen, scePadReadState) with the calls the
 * JNI bridge makes, with simulated gamepads. */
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
void runtime_user_login(int player) {
    if (player >= 1 && player <= 4) logged_in |= 1u << (player - 1);
}

/* The adapter's exports are matched by name: the NID table has no entry for scePadGetHandle or scePadRead. */
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    for (size_t i = 0; i < count; ++i)
        if (!strcmp(table[i].name, name)) return (uintptr_t)table[i].function;
    return 0;
}

static int nintendo_controls;
int dcpgpu_controller_rumble(void) { return 1; }
int dcpgpu_nintendo_controls(void) { return nintendo_controls; }
void dcpgpu_set_nintendo_controls(int enabled) { nintendo_controls = enabled != 0; }
void dcpgpu_set_controller_rumble(int enabled) { (void)enabled; }
static int overlay_open, exit_shortcut = 1;
int dcpgpu_overlay_captures_input(void) { return overlay_open; }
int dcpgpu_controller_exit_shortcut(void) { return exit_shortcut; }
int exit_game_filter_accept(int accept_down) { (void)accept_down; return 0; }
int exit_game_accept_east(void) { return 0; }

static uint32_t (*list_input)(void);
void dcpgpu_choice_set_input(uint32_t (*buttons)(void)) { list_input = buttons; }

typedef ABI int32_t (*PadInit)(void);
typedef ABI int32_t (*PadOpen)(int32_t, int32_t, int32_t, const void *);
typedef ABI int32_t (*PadGetHandle)(int32_t, int32_t, int32_t);
typedef ABI int32_t (*PadReadState)(int32_t, PadData *);
typedef ABI int32_t (*PadRead)(int32_t, PadData *, int32_t);
typedef ABI int32_t (*PadInfo)(int32_t, ControllerInfo *);
typedef ABI int32_t (*PadVibration)(int32_t, const uint8_t *);

static PadReadState read_state;
static PadRead read_buffered;
static int32_t handle;

static PadData guest_read(void) {
    PadData d;
    memset(&d, 0xcd, sizeof(d));
    check(read_state(handle, &d) == 0, "scePadReadState succeeds on the opened handle");
    return d;
}

static uint64_t fake_clock(void) { return 5000; }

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

    const int32_t first_id[] = {10}, first_number[] = {1};
    const uint64_t first_identity[] = {100};
    runtime_pad_android_devices(first_id, first_identity, first_number, 1);
    runtime_pad_android_key(10, DCP_AKEY_BUTTON_X, 1);
    runtime_pad_android_axes(10, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    press(BTN_CROSS, 255, -1);
    d = guest_read();
    check(d.buttons == (BTN_SQUARE | BTN_CROSS), "gamepad and on-screen buttons add up");
    check(d.left_x == 255 && d.right_x == 255, "the touched stick replaces the gamepad's, the other stays the gamepad's");
    settle();
    press(0, -1, -1);
    d = guest_read();
    check(d.buttons == BTN_SQUARE && d.left_x == 128, "releasing the on-screen controls keeps the gamepad's input");
    runtime_pad_android_key(10, DCP_AKEY_BUTTON_X, 0);
    runtime_pad_android_devices(NULL, NULL, NULL, 0);
    check(guest_read().connected == 1, "a removed gamepad leaves player 1 connected while the on-screen controls are on");
    runtime_pad_android_virtual_enabled(0);
    check(guest_read().connected == 0, "with neither, a gamepad that was removed reads disconnected, as on a PS4");
    runtime_pad_android_virtual_enabled(1);

    /* DCP-MGBAAJ: the on-screen controls stay as chosen through any gamepad, which remains player 1 beside them. */
    press(BTN_CROSS, -1, -1);
    runtime_pad_android_devices(first_id, first_identity, first_number, 1);
    runtime_pad_android_key(10, DCP_AKEY_BUTTON_X, 1);
    check(guest_read().buttons == (BTN_SQUARE | BTN_CROSS) && runtime_pad_android_device(1) == 10 &&
              runtime_pad_android_device(2) == -1 && logged_in == 1,
          "a connecting gamepad joins player 1 and keeps the on-screen input, with no second player");
    runtime_pad_android_virtual_enabled(0);
    PadData off = guest_read();
    check(off.connected == 1 && off.buttons == BTN_SQUARE,
          "Off releases what the on-screen controls held and leaves the gamepad working");
    runtime_pad_android_virtual_enabled(1);
    check(guest_read().buttons == BTN_SQUARE, "On again holds nothing stale");
    press(BTN_CROSS, -1, -1);
    runtime_pad_android_devices(NULL, NULL, NULL, 0);
    check(guest_read().buttons == BTN_CROSS, "a removed gamepad frees its buttons and keeps the on-screen input");
    runtime_pad_android_release();
    settle();

    press(BTN_DOWN, -1, -1);
    check(list_input && (list_input() & BTN_DOWN), "the save list reads the on-screen controls");
    runtime_pad_android_release();
    settle();

    /* The Network Menu shortcut, as src/runtime_pad.c: an armed shortcut keeps player 1's Triangle (on-screen or
     * gamepad) for the scene director, a disarmed one leaves it to the game, and the Network Menu's close hides what is
     * still held. */
    network_access_set_clock(fake_clock);
    network_shortcut_arm(NETWORK_SHORTCUT_EARLY_STORY, 1);
    network_shortcut_poll();
    press(BTN_TRIANGLE, -1, -1);
    check((guest_read().buttons & BTN_TRIANGLE) == 0 && network_shortcut_take_press(),
          "an armed Network Menu shortcut takes the on-screen Triangle instead of the game");
    runtime_pad_android_release();
    settle();
    network_shortcut_arm(NETWORK_SHORTCUT_EARLY_STORY, 0);
    press(BTN_TRIANGLE, -1, -1);
    check((guest_read().buttons & BTN_TRIANGLE) != 0 && !network_shortcut_take_press(),
          "Triangle reaches the game while the shortcut is not armed");
    runtime_pad_android_release();
    settle();
    network_menu_quarantine_begin();
    press(BTN_CROSS, -1, -1);
    check(guest_read().buttons == 0, "the button that closed the Network Menu is hidden from the game");
    runtime_pad_android_release();
    settle();
    check(!network_menu_quarantine_active(), "releasing every button ends the hold");
    network_access_set_clock(NULL);
    network_shortcut_reset();

    /* A finger on the picture and another on the left stick at once: both reach the guest; a third finger on the picture
     * is not followed. Without the game's hooks (no image here) the point stays the PS4 Touchpad point. */
    const DcpTouchArea whole = {0.0f, 0.0f, 1.0f, 1.0f};
    DcpTouchscreen *screen = dcp_touchscreen_global();
    runtime_pad_android_direct_touch(1);
    press(0, 0, 128);
    dcp_touchscreen_down(screen, 7, whole, 0.25f, 0.5f, 1000000);
    dcp_touchscreen_down(screen, 8, whole, 0.75f, 0.25f, 2000000);
    d = guest_read();
    uint16_t want_x = 0, want_y = 0;
    dcp_touch_point(whole, 0.25f, 0.5f, &want_x, &want_y);
    check(d.left_x == 0 && d.touch_count == 1 && d.touches[0].x == want_x && d.touches[0].y == want_y,
          "the left stick and a finger on the picture work at the same time; only the first picture finger is followed");
    dcp_touchscreen_motion(screen, 7, whole, 0.5f, 0.5f);
    d = guest_read();
    check(d.touch_count == 1 && d.touches[0].x > want_x, "the followed finger moves the contact");
    runtime_pad_android_direct_touch(0);
    d = guest_read();
    check(d.touch_count == 1, "PS4 Touchpad keeps the contact while the finger stays");
    runtime_pad_android_direct_touch(1);
    dcp_touchscreen_cancel(screen, 7);
    dcp_touchscreen_cancel(screen, 8);
    runtime_pad_android_release();
    d = guest_read();
    check(d.touch_count == 0 && d.left_x == 128, "lifting every finger leaves nothing on the surface or the stick");

    /* Local multiplayer, as src/runtime_pad.c: each gamepad takes a player and logs that player in; the game then opens
     * that player's pad. A returning gamepad takes its player back. */
    const int32_t five_ids[] = {10, 11, 12, 13, 14}, five_numbers[] = {1, 2, 3, 4, 0};
    const uint64_t five_identities[] = {100, 200, 300, 400, 500};
    runtime_pad_android_devices(five_ids, five_identities, five_numbers, 5);
    check(logged_in == 0xf, "four gamepads log players 1-4 in");
    check(runtime_pad_android_device(1) == 10 && runtime_pad_android_device(2) == 11 &&
              runtime_pad_android_device(4) == 13 && runtime_pad_slot_human(1) && runtime_pad_player_of_instance(12) == 2,
          "the gamepads take players in their Android controller order");
    const int32_t second = open_pad(2, 0, 0, NULL);
    check(second == 2, "user 2 opens pad handle 2 once logged in");
    PadData two;
    runtime_pad_android_key(11, DCP_AKEY_BUTTON_X, 1);
    check(read_state(second, &two) == 0 && two.connected == 1 && two.buttons == BTN_SQUARE,
          "player 2's gamepad drives player 2");
    check((guest_read().buttons & BTN_SQUARE) == 0, "player 2's gamepad does not drive player 1");
    runtime_pad_android_key(11, DCP_AKEY_BUTTON_X, 0);
    runtime_pad_android_key(14, DCP_AKEY_BUTTON_X, 1);
    check((guest_read().buttons & BTN_SQUARE) == 0 && read_state(second, &two) == 0 && two.buttons == 0,
          "a fifth gamepad drives nobody");
    runtime_pad_android_key(14, DCP_AKEY_BUTTON_X, 0);
    runtime_pad_android_key(99, DCP_AKEY_BUTTON_X, 1);
    check((guest_read().buttons & BTN_SQUARE) != 0, "a key from a device that is not a gamepad is player 1's");
    runtime_pad_android_key(99, DCP_AKEY_BUTTON_X, 0);

    PadVibration vibrate = (PadVibration)runtime_pad_resolve("scePadSetVibration");
    const uint8_t motors[2] = {200, 50};
    check(vibrate && vibrate(second, motors) == 0 && (runtime_pad_android_rumble(2) & 0xffff) == (200 << 8 | 50) &&
              (runtime_pad_android_rumble(1) & 0xffff) == 0,
          "a player's vibration reaches that player's gamepad only");

    runtime_pad_android_devices(five_ids, five_identities, five_numbers, 4);
    const int32_t without_second[] = {10, 12, 13}, without_numbers[] = {1, 3, 4};
    const uint64_t without_identities[] = {100, 300, 400};
    runtime_pad_android_devices(without_second, without_identities, without_numbers, 3);
    check(read_state(second, &two) == 0 && two.connected == 0 && runtime_pad_android_device(2) == -1 &&
              logged_in == 0xf,
          "a removed gamepad leaves its player disconnected and logged in, as on a PS4");
    const int32_t returned[] = {10, 21, 12, 13}, returned_numbers[] = {1, 0, 3, 4};
    const uint64_t returned_identities[] = {100, 200, 300, 400};
    runtime_pad_android_devices(returned, returned_identities, returned_numbers, 4);
    check(runtime_pad_android_device(2) == 21 && read_state(second, &two) == 0 && two.connected == 1,
          "a returning gamepad takes its player back");

    /* Nintendo Controls trades the face buttons of every physical gamepad; the on-screen controls and the other buttons do
     * not, and the setting follows at once. */
    runtime_pad_android_key(10, DCP_AKEY_BUTTON_A, 1);
    runtime_pad_android_key(10, DCP_AKEY_BUTTON_L1, 1);
    runtime_pad_android_key(21, DCP_AKEY_BUTTON_Y, 1);
    check(guest_read().buttons == (BTN_CROSS | BTN_L1) && read_state(second, &two) == 0 && two.buttons == BTN_TRIANGLE,
          "Nintendo Controls off: the face buttons keep their positions");
    dcpgpu_set_nintendo_controls(1);
    check(guest_read().buttons == (BTN_CIRCLE | BTN_L1) && read_state(second, &two) == 0 && two.buttons == BTN_SQUARE,
          "Nintendo Controls on: both gamepads trade, L1 stays");
    runtime_pad_android_key(10, DCP_AKEY_BUTTON_A, 0);
    runtime_pad_android_key(10, DCP_AKEY_BUTTON_B, 1);
    runtime_pad_android_key(10, DCP_AKEY_BUTTON_X, 1);
    check(guest_read().buttons == (BTN_CROSS | BTN_TRIANGLE | BTN_L1), "B reaches the game as Cross and X as Triangle");
    runtime_pad_android_key(10, DCP_AKEY_BUTTON_B, 0);
    runtime_pad_android_key(10, DCP_AKEY_BUTTON_X, 0);
    runtime_pad_android_key(10, DCP_AKEY_BUTTON_L1, 0);
    press(BTN_CROSS, -1, -1);
    check(guest_read().buttons == BTN_CROSS, "the on-screen Cross is never swapped, with the setting on");
    runtime_pad_android_release();
    settle();
    dcpgpu_set_nintendo_controls(0);
    runtime_pad_android_key(21, DCP_AKEY_BUTTON_Y, 0);

    /* As on the desktop, every gamepad reaches the port's menus and no player's game sees what belongs to them. */
    const int32_t pads[2] = {10, 21}, opened[2] = {handle, second};
    for (int i = 0; i < 2; ++i) {
        const int player = i + 1, other = 2 - i;
        uint32_t held = 0, others = 0;
        uint8_t x = 0, y = 0;
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_THUMBL, 1);
        check(read_state(opened[i], &d) == 0 && d.buttons == BTN_L3, "L3 alone reaches the game");
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_THUMBR, 1);
        runtime_pad_android_menu_state(player, &held, &x, &y);
        runtime_pad_android_menu_state(other, &others, &x, &y);
        check(held == (BTN_L3 | BTN_R3) && others == 0 && x == 128 && y == 128,
              "the menus read L3 + R3 of the gamepad that holds them");
        check(read_state(opened[i], &d) == 0 && d.buttons == 0, "the game never sees the Options menu chord");
        overlay_open = 1;
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_THUMBL, 0);
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_THUMBR, 0);
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_A, 1);
        check(read_state(opened[i], &d) == 0 && d.buttons == 0 && d.connected == 1, "an open menu keeps every player neutral");
        overlay_open = 0;
        check(read_state(opened[i], &d) == 0 && d.buttons == 0, "the button that closed the menu stays hidden while held");
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_A, 0);
        check(read_state(opened[i], &d) == 0 && d.buttons == 0, "nothing is held after the release");
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_A, 1);
        check(read_state(opened[i], &d) == 0 && d.buttons == BTN_CROSS, "the next press reaches the game");
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_A, 0);

        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_L1, 1);
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_R1, 1);
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_START, 1);
        for (int reads = 0; reads < 3; ++reads)
            check(read_state(opened[i], &d) == 0 && d.buttons == 0, "the game never sees the Exit Game chord");
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_START, 0);
        check(read_state(opened[i], &d) == 0 && d.buttons == 0, "what is left of a cancelled chord stays hidden");
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_L1, 0);
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_R1, 0);
        check(read_state(opened[i], &d) == 0 && d.buttons == 0, "the chord is released");
        exit_shortcut = 0;
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_L1, 1);
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_R1, 1);
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_START, 1);
        check(read_state(opened[i], &d) == 0 && d.buttons == (BTN_L1 | BTN_R1 | BTN_OPTIONS),
              "with the shortcut off the three buttons are the game's");
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_L1, 0);
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_R1, 0);
        runtime_pad_android_key(pads[i], DCP_AKEY_BUTTON_START, 0);
        exit_shortcut = 1;
        check(read_state(opened[i], &d) == 0 && d.buttons == 0, "the player ends with nothing held");
    }

    /* ISSUE108-F8C294: the desktop Keyboard Player reserves a player through dcp_pad_owners_reserve. Android never does, so its
     * gamepads keep filling the lowest free player, up to four. */
    check(owners_ready && owners.reserved == -1, "Android reserves no player for a keyboard");
    DcpPadOwners fresh;
    dcp_pad_owners_init(&fresh);
    check(fresh.reserved == -1 && dcp_pad_owners_free_slot(&fresh) == 0, "a table nobody reserved from offers player 1 first");
    const DcpPadDevice four[4] = {{1, 11, 0}, {2, 22, 1}, {3, 33, 2}, {4, 44, 3}};
    DcpPadAssignment placed[4];
    check(dcp_pad_owners_assign(&fresh, four, 4, placed, 4) == 4 && placed[0].slot == 0 && placed[1].slot == 1 &&
              placed[2].slot == 2 && placed[3].slot == 3,
          "four Android gamepads take players 1 to 4 in order");

    /* ISSUE108-A6E391: Controller Assignment is desktop only. The Android runtime scans through dcp_pad_owners_assign, which
     * asks nothing of any gamepad, so the order of the scan alone decides the players. */
    DcpPadOwners plain, wished;
    DcpPadArrangement plan;
    dcp_pad_owners_init(&plain);
    dcp_pad_owners_init(&wished);
    DcpPadAssignment automatic[4];
    check(dcp_pad_owners_assign(&plain, four, 4, automatic, 4) == 4, "an Android scan places four gamepads");
    dcp_pad_owners_arrange(&wished, four, NULL, 4, &plan);
    int same = plan.assigned_count == 4 && plan.released_count == 0 && plan.unplaced_count == 0;
    for (size_t i = 0; same && i < 4; ++i)
        same = plan.assigned[i].slot == automatic[i].slot && plan.assigned[i].reason == automatic[i].reason &&
               automatic[i].requested == 0 && automatic[i].conflict_slot == -1 && !automatic[i].displaced;
    check(same, "an Android scan never carries a requested player, a conflict or a move");
    check(dcp_pad_owners_slot_of(&plain, 3) == 2 && dcp_pad_owners_free_slot(&plain) == -1, "an Android scan fills the table in order");
    dcp_pad_owners_release(&plain, 1);
    DcpPadAssignment returning[4];
    check(dcp_pad_owners_assign(&plain, four, 4, returning, 4) == 1 && returning[0].slot == 1 && returning[0].device.instance == 2 &&
              returning[0].reason == DCP_PAD_ASSIGN_RECLAIM,
          "an Android gamepad that returns takes its player back");

    if (failures) {
        printf("FAIL  %d Android pad check(s) failed\n", failures);
        return 1;
    }
    printf("PASS  Android pad tests\n");
    return 0;
}
