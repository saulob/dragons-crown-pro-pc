# Dragon's Crown Pro PC v2.0.0

## Introduction

v2.0.0 brings Dragon's Crown Pro PC to **Android**. The Android version is experimental: it is the same port, with the same launcher, settings, saves and Online Co-op, running on ARM64 phones and tablets. The release also adds Keyboard Player and Controller Assignment on Windows and Linux, a single Nintendo Controls setting, a launcher that recovers from an interrupted renderer start, lobby identification of each player's version and platform, and fixes for the GPU, startup, character integrity and Teleport problems listed below.

**No game files are included.** You need your own legally obtained Dragon's Crown Pro PS4 package from a supported build.

## Highlights

- **Android (ARM64), experimental.** Install the APK, install your own game package from the launcher, and play with an on-screen controller, the screen as the PS4 touchpad, or a Bluetooth or USB controller.
- **Cross-platform Online Co-op.** Windows, Linux, Steam Deck and Android players use the same online service and protocol. The lobby now shows each player's port version and platform.
- **Keyboard Player and Controller Assignment** (Windows and Linux): choose which player the keyboard is, and give each connected controller a player or turn it off.
- **A more careful launcher start.** If a start stopped while the launcher was opening its Direct3D 11 window, the next start uses software rendering by itself.

## Android

The game's x86-64 code runs on the phone's ARM64 CPU through FEXCore, an embedded CPU translator. The PS4 system libraries are replaced by the port's own runtime and the graphics use the same Vulkan video core as the desktop builds. It is not an emulator of a PS4.

- **Requirements:** an ARM64 device with Android 11 or newer and Vulkan, and about 6 GB of free storage for the installed game. Qualcomm Adreno GPUs are the target: the app bundles a Mesa Turnip driver for Adreno 6xx and 7xx on Android 14 and newer, and uses the system driver otherwise.
- **Install the game on the device** from your own `.pkg` file or extracted game folder with Android's file picker, with the same checks and the same rollback on failure as the desktop installer.
- **Controls:** an on-screen controller with adjustable opacity, scale and layout; the screen as the PS4 touchpad (Direct Touch by default); Bluetooth and USB controllers, which can be used together with the on-screen controller; a game menu with Exit Game.
- **The shared port:** the launcher pages, Character Editor and Appearance, Boss Battle, cheats, Online Co-op, the Comms Wheel, Leaderboards, the supported builds and languages are the desktop code. Desktop-only rows are not shown on Android (window modes, Keyboard Player, Controller Assignment, OpenGL and Direct3D 11, overlay programs, the desktop updater).
- **Saves** use the desktop format. Import a PS4 or PS3 save from the Saves page; a save being replaced is backed up first.
- **The app** is "Dragon's Crown Pro PC" (`io.github.dragonscrownpropc`), signed with the release key that will sign every later release, so future APKs install over it and keep your data. Development test builds were a separate app (`io.github.dragonscrownpropc.dev`); nothing is moved from it automatically. Saves can be moved with Export PS4 save and Import PS4 save (see the [README](../README.md#android)); Character Editor looks, settings and the Online identity cannot be moved between the two apps in this version.
- **Problems:** Bug Report works as on the desktop; each run writes its own log. **Share Device Diagnostics** (Off by default) sends one anonymous device and run report per game run, only if you turn it on.

See [docs/ANDROID.md](ANDROID.md) and the [README](../README.md#android).

## New Features

- **Keyboard Player** and **Controller Assignment** (Windows and Linux, [Issue #108](https://github.com/saulob/dragons-crown-pro-pc/issues/108)): the keyboard can be Player 1 to 4 or off as a game controller. Each connected controller model can be Auto, Player 1 to 4 or Disabled, kept across restarts and hotplug. Identical controllers share one entry.
- **Nintendo Controls** (DCP-AJXDPZ): one global setting, Off by default, that swaps Cross with Circle and Square with Triangle on every controller, including the virtual gamepad Steam Input presents. It is separate from Japanese Menu Buttons and Controller prompts and can be changed live in the F1 menu.
- **Lobby client identification:** the lobby shows each player's port version and platform (Windows, Linux, Steam Deck or Android) as reported by their game. It does not separate players by platform and does not change the online protocol.
- **Headless startup check** for developers: `--headless` boots a build to the title screen without a window or audio.

## Improvements

- **Launcher renderer recovery** ([Issue #109](https://github.com/saulob/dragons-crown-pro-pc/issues/109)): the launcher records that it is opening its renderer and, if that start did not finish, opens the next one with software rendering until you remove `user\launcher_renderer.pending`. This is a mitigation; the cause of the reported start failure is not confirmed.
- **GPU crash reporting:** a GPU assertion or a lost Vulkan device now stops the game after writing its log, with a crash file on Windows.
- **Startup diagnostics** for the Japanese builds and for builds that fail to start.
- **Teleport afterimages keep your custom look** for the Wizard and Sorceress ([Issue #107](https://github.com/saulob/dragons-crown-pro-pc/issues/107)); see Known Limitations.
- Bug report and release checks: the packaging scripts refuse a package whose port version does not match the project version.
- **Pixel diagnostics are off by default on Android too.** Android test builds sampled the screen and wrote PNG files during the first 30 seconds of every run, stalling the GPU each time; they now run only when `pixel_diagnostics = 1` is set in `dcp.ini` (Android) or `DCP_PIXEL_DIAG=1` (Windows and Linux).

## Bug Fixes

Each entry says what was proven. "Fixed" means a defect was found in the code and corrected, with an automated regression test; it does not mean the original player report is confirmed resolved.

- **DCP-B6DQLU (Vulkan device lost):** a texture sampler could be destroyed while the GPU was still using it. Samplers are now destroyed only after the GPU finishes the work that used them. The original incident's cause is not confirmed.
- **DCP-VMBY6N (Vulkan device lost):** GPU waits could spin without end after the device was lost, and frame resources could be recreated while in use. Waits now end on device loss and frame resources are released only after the GPU finishes with them. The original incident's cause is not confirmed.
- **DCP-65HD6C (every character Unknown):** the character integrity record is now kept per character and per DATA slot, flags only grow, and the server keeps the flags a client reported. Existing records are read as before.
- **DCP-YE8YUH (Japanese startup):** reads and writes at a file position could interfere across threads and archive offsets past 4 GiB are handled. The player's original startup problem is not confirmed resolved.
- **Teleport afterimages ([Issue #107](https://github.com/saulob/dragons-crown-pro-pc/issues/107)):** the Wizard's and Sorceress's Teleport afterimages, the Sorceress hat, bodice, boots and dress and the Amazon's hair and feather use the character's custom colors. The issue is not completely resolved.
- **Gold Held leaderboard integrity:** a later upload could replace a Cheat or Editor flag on the Gold Held entry with Clean. Flags on that entry now only grow, as on character entries, and an Unknown entry can still become Clean. This needs the updated online service.
- **Vulkan sampler limit:** samplers waiting for the GPU before being destroyed were not counted against the device's sampler limit, so a long scene on a slow GPU could reach it and stop the game. They are now counted, and released as soon as the GPU finishes with them.
- **Event queues:** a game thread waiting on an event queue that another thread deleted could wait forever, and a deleted queue's slot could be reused while a thread was still inside it. A wait on a deleted queue now ends with an error, as on the PS4.
- **Controller Assignment under Proton and Wine** ([Issue #108](https://github.com/saulob/dragons-crown-pro-pc/issues/108)): the launcher now uses the same controller backend as the game, so an assignment made in the launcher matches the controller the game sees. The launcher and the game also read the `controller_assignments` setting the same way: an entry the game cannot use is skipped without discarding the others.
- **Android install cancel:** pressing Cancel just as an install started could be ignored and the install continue. The cancel is now always honored, and a cancelled install leaves the existing game untouched.
- **Steam Deck touchscreen (DCP-NW4MRP):** regression tests and documentation for the Gamescope pointer-emulation route were added. The Gamescope limitation remains.

## Compatibility

- **Game builds:** USA `CUSA10454` 1.00 and 1.01, Japan `CUSA07001` 1.00, 1.02 and 1.03, Asia / Hong Kong `CUSA10209` 1.00 and 1.02, and Europe `CUSA10487` 1.03, as before. Nothing was removed.
- **Online protocol:** unchanged (version 1). v2.0.0 plays with earlier versions that use the same protocol.
- **Saves and settings** keep their formats. Settings from v1.7.0 are read as before.
- **Platforms:** Windows 10 and 11 x64, Linux x86-64 (glibc 2.31 or newer) including the Steam Deck, and Android ARM64 (Android 11 or newer).

## Installation

See the [README](../README.md#installing). In short:

- **Windows:** extract the ZIP to a writable folder, run `dragons_crown_pro.exe`, and install your game from the Play page. To update from v1.6.1 or later, use the launcher's updater. From v1.6.0 or earlier, extract the ZIP over your installation once.
- **Linux and Steam Deck:** make the AppImage executable and run it.
- **Android:** install the APK, open the app, and install your game from the Play page. Updating needs an APK signed with the same key as the one installed.

Your game files, saves, settings and logs are kept when you update.

## Known Limitations

- **Android is experimental.** It has been tested on a small number of devices; performance and compatibility elsewhere are unknown. Arm Mali and other non-Adreno GPUs may not run the game. Devices whose kernel uses 16 KiB memory pages cannot run it yet: the CPU translator assumes 4 KiB pages, and the game stops at startup with that reason before anything else starts. Online play on Android is experimental.
- **Issue #107:** the Dwarf's cape in somersault poses keeps the game's normal colors, and builds whose Teleport code could not be located draw the afterimage with the normal look. The issue is not completely resolved.
- **Issue #109** and **DCP-B6DQLU / DCP-VMBY6N / DCP-YE8YUH:** the fixes above close defects found in the code; the original reports are not confirmed resolved.
- **DCP-NW4MRP:** a touchscreen under Gamescope can still be treated as a pointer by Gamescope itself; no attempt is made to guess whether a device is a touchscreen or a trackpad.
- **DCP-992F6F** is not resolved by this release.
- **Keyboard Player and Controller Assignment** are not available on Android, where the game uses the on-screen controller and Android's own controller order.
- **Controller Assignment** matches a controller by its SDL identity; a controller that reports a different identity on another PC, driver or compatibility layer can show as a new device.
- **Europe 1.03 and Asia / Hong Kong 1.02** rely on signature validation and synthetic coverage for several features; their executables could not be checked as the other builds were.
- **Encrypted game packages and encrypted executables remain unsupported.**

## Downloads

| File | Platform |
| --- | --- |
| `DragonsCrownProPC-v2.0.0-windows-x64.zip` | Windows 10 / 11 x64 |
| `DragonsCrownProPC-v2.0.0-x86_64.AppImage` | Linux x86-64 / Steam Deck |
| `DragonsCrownProPC-v2.0.0-android-arm64.apk` | Android ARM64 |

## SHA-256 and VirusTotal

To be filled in from the final build: the SHA-256 of each file above and its VirusTotal result. VirusTotal is an additional verification signal and not an absolute guarantee of safety.

## Thank you

Thanks to everyone who played, tested new versions, opened Issues, sent Bug Reports, provided logs and confirmed fixes. Please keep using the Bug Report page in the game's launcher when you run into a problem.

## Full comparison

[View the complete v1.7.0 to v2.0.0 comparison](https://github.com/saulob/dragons-crown-pro-pc/compare/v1.7.0...v2.0.0)
