# Android input

Status: **gamepad, on-screen controller and touchpad touch are implemented and untested on a device.** Desktop input
behaviour is documented in the README's controls section; this document maps it onto phones.

## Principle

The game only ever sees PS4 controller state through the runtime's pad layer (`src/runtime_pad.c`, player ownership in
`src/dcp_pad_owner.c`). Every Android input method must arrive through that same layer, so that local co-op ownership,
rebinding, online play and the existing pointer features keep working unchanged. Touch and on-screen controls are
additional sources, not a separate input system.

## Sources

| Source | Path into the game | Reuse | Status |
|---|---|---|---|
| Bluetooth and USB controllers (DualShock 4, DualSense, Xbox and others) | Android key and motion events in the game screen, then JNI, then the pad adapter (AND-13) | The desktop SDL gamepad layout, stick dead zone and trigger threshold of `src/runtime_pad.c` | Implemented, untested on a device. See below. |
| Physical touchscreen (the phone itself) | A touch that misses every on-screen control goes to the game's touch surface. **Direct Touch** (default): the game's own hand pointer jumps under the finger, slightly above it, and follows it; a quick tap clicks there. **PS4 Touchpad**: drag moves the pointer, a quick tap clicks | `src/dcp_touchscreen.c`, `src/touch_absolute.c` | Implemented, untested on a device. See "Direct Touch" below. |
| On-screen virtual controller | An Android View above the game surface, then JNI, then the pad adapter | The touch overlay of `eladharels/uncharted_android` | Implemented, untested on a device. See below. |
| Keyboard and mouse (Bluetooth, USB, DeX-style desktops) | SDL3 keyboard and mouse, as on the desktop | Mouse Controls, Pointer Control, rebinding | Untested; Android pointer capture is needed for relative mouse movement. |
| Text entry | SDL text input, which raises the Android soft keyboard | Existing text dialogs and the IME handling | Untested |

## On-screen controller (AND-15)

`TouchControllerOverlay` is a transparent Android View above the game's `SurfaceView`. The system composes it, so it
does not depend on Vulkan, the GPU vendor or the driver, and it does not change the surface or its lifecycle.

Controls: two sticks, a D-pad with diagonals, Cross, Circle, Square, Triangle, L1, R1, L2, R2, L3, R3, START and MENU. START is the
Options button (the game's pause). MENU is the touchpad's left-side click, as Back or Select is on the desktop; it is the
game's menu action. There is no PS Home button. The touchpad's right-side click is the game menu's "Touchpad right
click" button. L2 and R2 are full-travel buttons. START and MENU are wide buttons; layouts saved before them lose the
obsolete SHARE, TOUCH and Options controls and keep every other place and size.

The button pictures follow the launcher's Controller prompts setting (`controller_prompts` in `dcp.ini`, read again when the
game screen resumes or its menu opens; there is no separate setting). PlayStation keeps the shapes; Xbox shows A (green,
bottom), B (red), X (blue), Y (yellow), LB, RB, LT, RT, LS, RS, MENU (the Options button) and VIEW (the touchpad click).
Only the pictures change: positions, sizes, opacity, hit areas and the buttons sent to the game stay the same.

Fingers are followed by id, so a stick and several buttons work together. A finger keeps the control it landed on until
it lifts. A finger that lands on no control belongs to the game's touch surface. A tap shorter than a frame is held
until the game has read it, and is dropped when nothing reads the pad within half a second.

The on-screen state is kept apart from the gamepad's (`pad_android_map.h`): buttons add up, a stick replaces the
gamepad's only while a finger holds it, and triggers take the larger value. Player 1 stays connected while the
controls are shown. No gamepad is needed.

The game opens Player 1's pad for user 1 and reads it through the returned handle. As on the desktop, that handle is
1 (`scePadOpen` returns the player number); other users are not logged in on Android, so their pads stay closed.

The menu button at the top (larger than the other controls) or Android Back opens the game menu. Its title and its Resume and
Exit Game buttons stay fixed while the settings between them scroll, so both stay reachable on any screen size:

| Setting | Values | Default |
|---|---|---|
| On-screen Controller (also on the launcher's **Controls** page) | Off, On | On. It stays on with a physical controller connected; the Auto of 2.0.0 becomes On |
| Show Settings Button (also on the launcher's **Controls** page) | Off, On | On. Off removes the menu button and its touch area; it does not depend on the on-screen controller, a physical controller, Direct Touch or the screen's orientation |
| Opacity | 20% to 100% | 60%. An opacity that was never changed (100% or 80% saved by an earlier version) becomes 60%; a value you picked is kept, and Reset Layout returns to 60% |
| Size (all controls) | 70% to 130% | 100% |
| Cursor sensitivity (right stick) | 10% to 100%, steps of 5 | 30% (an untouched 50% from an earlier version becomes 30%) |
| Direct Touch | the game's pointer follows a finger on the picture; off: the screen is a PS4 touchpad | on |
| Pointer above the finger (Direct Touch) | 0 to 64 dp | 24 dp |
| Floating left stick | the stick appears under a thumb that lands on the left half | off |
| Edit controller layout | drag a control; - and + resize it (60% to 200%); RESET; DONE | |
| Reset controller layout | default places and sizes | |

With the controls Off the menu button remains and the screen is still the touchpad. With Show Settings Button Off the whole
screen is the touchpad; the game menu opens with the Android Back gesture or button, Options opens with L3 + R3 on a
controller (the virtual one included), and the launcher's **Controls** page turns the button on again. A change in the
game menu applies at once; the launcher's page reads the file again each time it is opened.
Controls keep to their screen edge on any aspect ratio and stay clear of display cutouts. Settings and layout are saved
in app-private storage (`files/touch/controls.properties`).

Held input is released when the menu or any dialog opens, the window loses focus, the app pauses or the game screen
closes, and on a cancelled touch.

The touch overlay's game menu has an Options button that opens the desktop Options overlay; Back closes it. It also
has Comms Wheel (enabled in an online room; the virtual right stick picks a message, Cross sends it, Circle cancels) and
Exit Game (after any save in progress, as the title row). On gamepads the desktop shortcuts apply: the Comms Wheel's
controller shortcut on player 1, and the exit shortcut (L1 + R1 + Options held for two seconds), L3 + R3 for Options and
the Character Highlight shortcut on any player. While a menu of the port is open the game sees no input from any player,
and it never sees the L3 + R3 and exit shortcut chords.
Triangle (Y on an Xbox-style pad) opens the Network Menu where the desktop's shortcut does (Hydeland with Early Story
Online on, the Boss Battle prompt), on the virtual controller and on gamepads alike; START and MENU keep the game's
own actions.

The port's overlays (Options, its Online page, dialogs, the Comms Wheel) are drawn about 25% larger than on the desktop
and the frame counter about 30% larger, kept inside the screen's cutout and rounded corners. While Options is open the
game is dimmed and the menu stays below the top row of virtual buttons; online play keeps running. Button names follow
the launcher's Controller prompts setting; keyboard keys are not listed.

The launcher takes touch (a tap activates; a finger drag scrolls the page, lists, tables and dialogs, vertically and
horizontally, and keeps scrolling briefly after a lift; a drag that starts on a slider, a scrollbar or a text field being
edited keeps its own meaning), the system keyboard for text fields, a physical keyboard and gamepad
navigation (Dear ImGui's: D-pad to move, Cross to activate, Circle to cancel); Back closes a dialog or goes back.

### Right stick as the pointer

The virtual right stick moves the game's hand pointer, whose speed follows the stick deflection. The stick is radial
(a diagonal never exceeds the circle) and linear past a small dead zone. Cursor sensitivity caps the pointer's speed:
the stick edge sends that percentage of full deflection, so 30% moves the pointer at 30% of its top speed at the edge
and 100% at full speed. The left stick and physical controllers are unchanged.

### Direct Touch

The Android boot installs the same two hooks as the desktop's PS Vita Direct Touch (`src/touch_absolute.c`), with the
stubs placed after the boot image and calling their handler through a FEX veneer. While Direct Touch is on and a finger
is on the picture, the game's pointer update for player 1's port reads the Absolute position mode and the contact is
mapped with the game's own constants, so the pointer lands under the finger (lifted by the setting above, in
density-independent pixels). The saved Touch Pad Cursor Control option is never written. Turning Direct Touch off in
the menu takes effect at once. A build where the hook sites are not found logs
`Touchscreen mode: PS Vita Direct Touch is not available` (the shared hook's log line) and the screen stays a PS4 touchpad.

Touches on on-screen controls never reach the picture; one finger on the left stick and another on the picture work
together. Only the first finger on the picture is followed.

## Game-specific interactions

| Interaction | Desktop today | Phone |
|---|---|---|
| The red hand pointer (treasure, doors, runes) | Right stick, mouse with Pointer Control, controller touchpad, physical touchscreen modes | Touch the picture (Direct Touch) or drag on it (PS4 Touchpad), or the virtual right stick; tap to click |
| Cooking Camp | Pointer and buttons; AI Companion Cooking can run it for the player | The same pointer, with on-screen buttons. The AI cooking feature is unchanged. |
| Rune spells | Pointer selects runes on the screen | The same pointer |
| Menus, Inn, Armory | D-pad, sticks, mouse in some menus | D-pad and face buttons |
| Text dialogs, Comms Wheel | Keyboard or controller | Soft keyboard for text; the Comms Wheel through its controller shortcut or the game menu |

None of these has been checked on a device.
The pointer features above are controller emulation: the game sees only controller input, so online play and the
game's own logic are unaffected.

## Local multiplayer

Each connected gamepad takes a player, as on the desktop: `GameActivity` sends the gamepad list (device id, a hash of
the device descriptor, Android's controller number) and every key and motion event with its device id;
`runtime_pad_android.c` assigns players with the desktop ownership table (`src/dcp_pad_owner.c`) and logs the player
in through the shared UserService, so the game opens that player's pad. A removed gamepad frees its player, who stays
logged in, as on a PS4; a returning gamepad takes its old player back when it is free. A fifth gamepad drives nobody.
The on-screen controller and keys from devices that are not gamepads are Player 1's. Not checked on a device.
The desktop's Keyboard Player setting (`keyboard_player`, `src/dcp_keyboard_player.h`) is not used here: Android never
reserves a player for a keyboard, and keys from devices that are not gamepads stay Player 1's.
The desktop's Controller Assignment (`controller_assignments`, `src/dcp_pad_assign.h`) is not used here either: Android scans with
`dcp_pad_owners_assign`, which asks nothing of any gamepad, so the order of the scan alone decides the players.

## System integration

- While the game runs, the Android back gesture or button opens the game menu (and leaves the layout editor);
  stopping requires confirmation.
- The system bars stay hidden during the game (`GameActivity.immersive`, the platform's insets controller, no permission):
  a swipe from the screen edge shows them for a moment. They are hidden again when the window gets focus, on resume, when
  the surface or orientation changes, when a gamepad is added or removed, after any game dialog, and when a bar is still
  visible 4 seconds after its insets arrive; that case, and the navigation mode (gestures or buttons), are written to the
  log (`game screen: ... system bars stayed visible`). The safe area and the display cutout mode are not touched.
- When the game screen is stopped (the app is no longer visible) an offline game waits at its next flip: simulation,
  rendering and audio stop, and the repeat cadence restarts on return. The wait is skipped while a save is not settled
  and in an online session, which keeps running as before. Surface recreation and audio focus follow
  [ANDROID_VULKAN.md](ANDROID_VULKAN.md). Controller disconnection behaves as on the desktop. Needs a device check.
- Screen orientation is locked to landscape for the game; the launcher may allow both.

## Physical controllers (AND-13)

`GameActivity` forwards gamepad keys (`dispatchKeyEvent`) and joystick motion (`dispatchGenericMotionEvent`) to
`android/native/runtime_pad_android.c`, which keeps them under a lock and reports them as the PS4 pad of the gamepad's
player (see Local multiplayer). The mapping (`pad_android_map.h`) is the desktop's SDL gamepad layout:

| Android | PS4 |
|---|---|
| A, B, X, Y | Cross, Circle, Square, Triangle |
| L1, R1, L2, R2, stick clicks | L1, R1, L2, R2, L3, R3 |
| Start, Select | Options, touchpad button |
| D-pad keys or hat axes | D-pad |
| X/Y, Z/RZ (RX/RY when the device has no Z axis) | left and right stick, 10% dead zone |
| LTRIGGER/BRAKE, RTRIGGER/GAS | L2/R2 analog, pressed past the desktop threshold |

Every key from a gamepad is consumed, so **B (Circle) and a gamepad Back never act as Android Back**. The touchscreen
Back gesture opens the game menu. Select is a left-side touchpad click.

Until a gamepad has been seen, Player 1 reads neutral and connected, so the boot never waits at a reconnect prompt.
After one is seen, the removal of Player 1's gamepad reports Player 1 as disconnected, as on a PS4, unless the
on-screen controller is on. There are no automatic presses, and the
port never presses a button for the player. The port's save list (`sceSaveDataDialog`) reads the same pad: D-pad or
left stick to move, Cross to choose, Circle to cancel. Limitations:
- vibration (Controller Rumble) uses the gamepad's vibrators: two motors when it has two, one otherwise;
- no light bar or motion sensors;
- the DualShock 4 touchpad surface is not read.

## Phase 02

No input work was done. The development launcher uses standard Android buttons; the smoke test takes no input
besides Back.
