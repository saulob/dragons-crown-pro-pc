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
| Physical touchscreen (the phone itself) | A touch that misses every on-screen control is the PS4 touchpad: drag moves the game's pointer, a quick tap clicks | `src/dcp_touchscreen.c` | Implemented (**PS4 Touchpad** mode only), untested on a device. **PS Vita Direct Touch** is not available on Android. |
| On-screen virtual controller | An Android View above the game surface, then JNI, then the pad adapter | The touch overlay of `eladharels/uncharted_android` | Implemented, untested on a device. See below. |
| Keyboard and mouse (Bluetooth, USB, DeX-style desktops) | SDL3 keyboard and mouse, as on the desktop | Mouse Controls, Pointer Control, rebinding | Untested; Android pointer capture is needed for relative mouse movement. |
| Text entry | SDL text input, which raises the Android soft keyboard | Existing text dialogs and the IME handling | Untested |

## On-screen controller (AND-15)

`TouchControllerOverlay` is a transparent Android View above the game's `SurfaceView`. The system composes it, so it
does not depend on Vulkan, the GPU vendor or the driver, and it does not change the surface or its lifecycle.

Controls: two sticks, a D-pad with diagonals, Cross, Circle, Square, Triangle, L1, R1, L2, R2, L3, R3, Options, SHARE
and TOUCH. The PS4 never delivers its Share button to a game, so SHARE does what Back or Share does on the desktop, a
left-side touchpad click; TOUCH is a right-side click. L2 and R2 are full-travel buttons.

Fingers are followed by id, so a stick and several buttons work together. A finger keeps the control it landed on until
it lifts. A finger that lands on no control belongs to the game's touch surface. A tap shorter than a frame is held
until the game has read it, and is dropped when nothing reads the pad within half a second.

The on-screen state is kept apart from the gamepad's (`pad_android_map.h`): buttons add up, a stick replaces the
gamepad's only while a finger holds it, and triggers take the larger value. Player 1 stays connected while the
controls are shown. No gamepad is needed.

The game opens Player 1's pad for user 1 and reads it through the returned handle. As on the desktop, that handle is
1 (`scePadOpen` returns the player number); other users are not logged in on Android, so their pads stay closed.
Debug builds log the touch path at four points, each only when the state changes and for a limited number of lines:
`DEBUG_SAULO pad java`, `pad jni`, `pad native virtual` and `pad guest read`.

The menu button at the top centre (or Android Back) opens the game menu:

| Setting | Values | Default |
|---|---|---|
| Touch controls | Auto (hidden while a gamepad is connected), On, Off | Auto |
| Opacity | 20% to 100% | 100% |
| Size (all controls) | 70% to 130% | 100% |
| Floating left stick | the stick appears under a thumb that lands on the left half | off |
| Edit controller layout | drag a control; - and + resize it (60% to 200%); RESET; DONE | |
| Reset controller layout | default places and sizes | |
| Stop game | asks first | |

With the controls hidden (Off, or Auto with a gamepad) the menu button remains and the screen is still the touchpad.
Controls keep to their screen edge on any aspect ratio and stay clear of display cutouts. Settings and layout are saved
in app-private storage (`files/touch/controls.properties`).

Held input is released when the menu or any dialog opens, the window loses focus, the app pauses or the game screen
closes, and on a cancelled touch.

Not implemented: vibration, a button for the desktop's Options menu and exit shortcut, the Comms Wheel shortcut.

## Game-specific interactions

| Interaction | Desktop today | Phone |
|---|---|---|
| The red hand pointer (treasure, doors, runes) | Right stick, mouse with Pointer Control, controller touchpad, physical touchscreen modes | Drag on the picture (as the PS4 touchpad) or the virtual right stick; tap to click |
| Cooking Camp | Pointer and buttons; AI Companion Cooking can run it for the player | The same pointer, with on-screen buttons. The AI cooking feature is unchanged. |
| Rune spells | Pointer selects runes on the screen | The same pointer |
| Menus, Inn, Armory | D-pad, sticks, mouse in some menus | D-pad and face buttons |
| Text dialogs, Comms Wheel | Keyboard or controller | Soft keyboard for text; the Comms Wheel through its controller binding |

None of these has been checked on a device. Direct Touch, which would place the pointer under the finger, needs the
`src/touch_absolute.c` hook that the Android boot does not install.
The pointer features above are controller emulation: the game sees only controller input, so online play and the
game's own logic are unaffected.

## Local multiplayer

Not implemented on Android: one gamepad and the on-screen controller, both Player 1.

## System integration

- While the game runs, the Android back gesture or button opens the game menu (and leaves the layout editor);
  stopping requires confirmation.
- When the app goes to the background the game pauses (see [ANDROID_VULKAN.md](ANDROID_VULKAN.md), surface lifecycle);
  controller disconnection behaves as on the desktop.
- Screen orientation is locked to landscape for the game; the launcher may allow both.

## Physical controllers (AND-13)

`GameActivity` forwards gamepad keys (`dispatchKeyEvent`) and joystick motion (`dispatchGenericMotionEvent`) to
`android/native/runtime_pad_android.c`, which keeps them under a lock and reports them as Player 1's PS4 pad. The
mapping (`pad_android_map.h`) is the desktop's SDL gamepad layout:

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
After one is seen, its removal reports Player 1 as disconnected, as on a PS4. There are no automatic presses, and the
port never presses a button for the player. The port's save list (`sceSaveDataDialog`) reads the same pad: D-pad or
left stick to move, Cross to choose, Circle to cancel. Limitations:
- one physical gamepad, as Player 1;
- no rumble, light bar or motion sensors;
- the DualShock 4 touchpad surface is not read.

## Phase 02

No input work was done. The development launcher uses standard Android buttons; the smoke test takes no input
besides Back.
