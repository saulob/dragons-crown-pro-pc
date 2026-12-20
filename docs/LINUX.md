# Linux port

The loader, runtime and video core run natively on Linux x86-64 exactly as on Windows: the game's own code executes on
the host CPU, the PS4 system libraries are replaced by `src/runtime_*.c`, and the renderer is the same Vulkan video
core. This page lists what differs from Windows, how to build and package it, and what has been verified.

## Building

Releases are built on Ubuntu 20.04. `packaging/linux/ci-deps.sh` prepares a clean 20.04 system as root: Clang 20 from
apt.llvm.org and the GCC 14 C++ library from the `ubuntu-toolchain-r/test` PPA (both signing keys checked by
fingerprint), CMake 3.31.8, and the distribution's development packages. What 20.04 lacks or ships too old is built into
`/usr/local` from pinned commits or SHA-256-checked archives: Vulkan-Headers, VMA, glslang, Boost 1.83 headers, fmt,
Zydis and Zycore, xxHash, robin-map, OpenSSL 3.5 (libcrypto), SDL3, Linux 6.8's `userfaultfd.h`, and the libdecor and
PipeWire headers SDL needs to build those backends (SDL loads both at run time; they are not bundled). Then:

| Command | Result |
| --- | --- |
| `tools/build.sh` | fetches `gpu/deps.txt`, builds `build/cmake/linux/bin/dragons_crown_pro` |
| `tools/build.sh --test` | also builds and runs the focused tests (`dcp-launcher-tests`, `dcp-cheats-tests`, `dcp-update-tests` and the others) |
| `tools/build.sh --run` | starts the loader that was just built |
| `tools/build.sh --validate-all` | the build, the tests and the Android checks that run on Linux, with one report |
| `tools/package-linux.sh` | `dist/DragonsCrownProPC-v<version>-x86_64.AppImage` and `.sha256`; debug symbols in `dist/<name>-symbols/` (`--out-dir DIR` writes all three to DIR instead) |
| `tools\package-release.ps1` (Windows) | the Windows ZIP and this AppImage, in one run: the AppImage is built in the WSL2 distribution `UbuntuBuild` (`tools/package-release-linux.sh` mirrors the sources into the build's work directory, `/var/lib/ubuntu-build/work/dcp/release` there and `~/.cache/dragons-crown-pro-pc-build` elsewhere, runs `package-linux.sh` there and copies the result back) |

`tools/build.sh` shows its progress and a final report and keeps the full output in `build/logs/validation`
(`latest/summary.txt`); `--verbose` prints everything, and CI output is not captured
([reports](ANDROID_BUILD.md#build-and-test-reports)).

The AppImage embeds `recomplauncher.json` at the AppDir root. The packager compares its bytes with the repository copy before and after making the AppImage. RecompLauncher unpacks the image and starts `AppRun` with its own data directory. Standalone AppImage data goes beside the original image or to the existing XDG fallback. [RecompLauncher setup and rollout](LAUNCHER.md#recomplauncher)

The AppImage needs glibc 2.31 (Ubuntu 20.04) or newer: its newest glibc import is 2.30 (the loader's `gettid` and
`pthread_cond_clockwait`). `package-linux.sh` refuses to package on a system with a newer glibc, and before and after
writing the AppImage it reads the version needs of every ELF file in it (found by content, not by name) and stops if
any needs more than 2.31, or if the package carries a part of glibc. The loader also needs `GLIBCXX_3.4.32`; older
systems get the bundled fallback C++ library. `.github/workflows/linux-appimage.yml` builds it in an Ubuntu 20.04
container and opens its launcher on Debian 13, Fedora 42, Ubuntu 24.04, Arch and openSUSE, whose stock Vulkan loaders
support 1.3 (20.04's does not); it is started by hand, publishes nothing and has not been run yet.

The release environment is the WSL2 distribution `UbuntuBuild` (Ubuntu 20.04, glibc 2.31), shared by several projects and
provisioned once for all of them (`ub-doctor` checks it). A PC that has it needs nothing below: do not run `ci-deps.sh`
on it. The Linux scripts enter `ub-run --project dcp` themselves (`--config release` for packaging, `--config test` for
the tests), so each build has its own work directory, `/var/lib/ubuntu-build/work/dcp/<config>`, and a private `TMPDIR`;
`DCP_WSL_BUILD_DIR` still overrides it. There `tools/build.sh` run from a checkout builds in
`<work directory>/build/cmake/linux-checkout` instead of the checkout's `build/cmake/linux`. A build tree made by another
distribution, CMake, compiler or glibc is refused and left untouched; `tools/build.sh --clean` deletes and rebuilds it.

To make an equivalent environment on another PC, import the Ubuntu 20.04.5 base image
(`ubuntu-base-20.04.5-base-amd64.tar.gz` from https://cdimage.ubuntu.com/ubuntu-base/releases/20.04/release/, SHA-256
`60e216b60947653dc8989be3821380268315b99b2959c29882781541bfe5a426`, listed in that folder's signed `SHA256SUMS`) under the
name `tools\package-release.ps1` expects, and prepare it once:

```powershell
wsl --import UbuntuBuild <folder> ubuntu-base-20.04.5-base-amd64.tar.gz --version 2
wsl -d UbuntuBuild -u root -- bash packaging/linux/ci-deps.sh
```

Run the second command from the repository folder. A Docker `ubuntu:20.04` container works the same way.

## What differs from Windows

| Area | Linux |
| --- | --- |
| Toolchain | Clang, non-PIE (`-no-pie`): the host heap handed to the guest (thread handles, TLS) must stay below 1 TiB, as guest code packs pointers into 40 bits. `-rdynamic` names host symbols in fault reports. |
| Guest address range | `runtime_memory_reserve` claims `[64 GiB, 1 TiB)` as `PROT_NONE` at startup with `MAP_FIXED_NOREPLACE` and stops with a message if the kernel cannot give it. Guest mappings then replace parts of that reservation with `MAP_FIXED`, which cannot touch host memory; a fixed request outside the range fails, and an unmap puts the reservation back. Host-owned guest-visible memory (image, stacks) lives in `[32 GiB, 64 GiB)` with `MAP_FIXED_NOREPLACE`. |
| Guest memory | One sparse `memfd` backs direct and flexible memory (as on Windows, a pagefile section plays that part). |
| Guest TCB | `arch_prctl(ARCH_SET_GS)` per thread: the boot image reads the TCB through `gs:[0]`. |
| Faults | `SIGSEGV` handler (GPU page tracking, speculative reads) in `loader.c`. |
| Threads and fibers | Stacks come from `runtime_stack_acquire` (below 1 TiB, guard page at the bottom). Released stacks are never unmapped: they are kept by size with their pages returned to the kernel, so the address range does not grow. A joined thread's stack is released after `pthread_join`; a detached thread's host thread stays joinable and is joined, then released, when the next thread is created. Fibers (`runtime_fiber.c`) switch with a small assembly routine and may continue on another thread. |
| File names | The PS4 file system ignores case, Linux does not: `runtime_file.c` matches a missing path component against the folder's entries without case (the game opens `DRACRO.cpk`, the package has `DRACRO.CPK`). |
| Hashes and ciphers | `launcher/crypto_openssl.cpp` (libcrypto) instead of CNG; the interface is `launcher/crypto.h`. Results are identical: the boot image built on Linux is byte-identical to the Windows one. |
| Online lobby connection | `src/net/websocket_posix.cpp` (sockets and the bundled OpenSSL) instead of WinHTTP. Certificates come from the distribution's CA bundle (`/etc/ssl/certs/ca-certificates.crt`, `/etc/pki/tls/certs/ca-bundle.crt` and others), since the bundled OpenSSL's own folder does not exist on players' systems. Everything above the connection (lobby, Friends, rooms, STUN, UPnP, P2P and RUDP) is the same code. |
| Logs | `runtime_log_posix.c`: stdout and stderr go to `logs/dragons_crown_pro_NNN.log` and are echoed to the console through a pipe. Linux keeps the textual crash report only: it writes no minidump, so the Bug Report page offers no crash report and sends the log. |
| Data folders | Next to the AppImage file (`$APPIMAGE`), else next to the executable; `DCP_PORTABLE_DIR` overrides; a read-only AppImage folder falls back to `$XDG_DATA_HOME/DragonsCrownProPC` (`launcher/paths.cpp`). |
| Launcher | The same TRG launcher and installer. File chooser: `zenity` or `kdialog` when installed, otherwise the launcher's own chooser (`launcher/package_browser.cpp`: mouse, keyboard and controller; it lists the program's folder, Downloads, Home and mounted drives such as the SD card). `DCP_FILE_CHOOSER=builtin` or `native` forces one. Open folder: `xdg-open`. Shift at start is read from the X11 server (`launcher/shift_key.cpp`); `--launcher` does the same in any session. `./dragons_crown_pro --install <PKG or extracted game folder>` and `--check-game` run the installer and the readiness check without a window or the game, with the same exit codes as on Windows (see [LAUNCHER.md](LAUNCHER.md#headless-commands)); the AppImage passes its arguments through. |
| Windowing | SDL3 on X11 or Wayland; Vulkan surface, F11, resize and VSync are the existing SDL code. When Steam starts the game (a non-Steam shortcut) on a Wayland desktop, outside Gamescope, the port asks SDL for XWayland first (`src/dcp_video_backend.h`), because Steam cannot tell which native Wayland window is the shortcut and leaves its Steam Input layout on Desktop. Without XWayland, with an `SDL_VIDEO_DRIVER` or `SDL_VIDEODRIVER` of your own, in Gaming Mode or outside Steam, the default backend is kept. |
| Mouse and trackpad | The same code and the same `dcp.ini` lines as Windows (`src/dcp_keys.c`, `src/dcp_mouse.c`): any mouse button can press any PS4 control, and Pointer Control Mode is `hold` or `always_on`. On a Steam Deck in Gaming Mode the trackpad moves the game's pointer without a held button (see Steam Deck trackpad below). |

## Windows parity

Linux offers every Windows feature except **Allow overlay programs**. Where the platforms differ, this is the Linux-native equivalent:

| Windows | Linux |
| --- | --- |
| Native file dialog for **Install game...** | `zenity` or `kdialog` when installed, else the launcher's own chooser |
| **Export PS4 save...** / **Import PS4 save...** / **Import PS3 save...** on the Saves page | Use the built-in picker for folders, or `zenity` or `kdialog` to select a ZIP or a decrypted `SAVE0.DAT` directly. For an encrypted PS3 save, keep the matching `PARAM.PFD` beside `SAVE0.DAT` in the folder or ZIP. [PS3 save import](LAUNCHER.md#ps3-save-import) |
| Hold Shift while starting | Shift is read from the X server in an X11 session; a Wayland desktop shows X11 programs no keys while another window has focus, so there, and in Gaming Mode, use `--launcher` (the Steam Deck's Launch Options) or the desktop entry's **Show launcher** action |
| **Show settings file** selects the file in Explorer | opens the settings folder with `xdg-open` |
| Launcher and game window positions are restored | restored on X11; a Wayland compositor decides where windows go, so the position may not be restored there |
| Data next to `dragons_crown_pro.exe` | next to the AppImage file (the AppImage's own mount is read-only); `$XDG_DATA_HOME/DragonsCrownProPC` when that folder is not writable |
| `tools\package-release.ps1` | builds the AppImage in WSL2 with `tools/package-release-linux.sh`, or run `tools/package-linux.sh` on Linux |
| **Allow overlay programs** starts the game as a process of its own so overlay DLLs attach to a clean process | not offered: Linux overlays are Vulkan layers and `LD_PRELOAD` libraries that attach to every process the same way, and no Linux overlay crash has been reported |

Everything else (display mode, F11, the Exit Game shortcuts F9 and L1 + R1 + Options, window size, monitor and graphics card selection, VSync, render resolutions,
the Frame rate option, Experimental True Ultrawide, True Aspect Ratio (16:10 on the Steam Deck), SMAA, texture filtering, FSR 1 and RCAS, the experimental AMD water workaround,
the processor check, BMI1 emulation and the LZCNT rewrite, Online Play (Friends, rooms, the connection test, the cheat
lock, the System type on player cards), the Story and Tutorial Skip Offers, the Menu & Subtitles languages, F2 frame
rate and F3 Ping readouts, the in-game overlays, controller and keyboard input, saves,
shader cache, per-run logs, audio, reinstalling without losing user data) is the same code on both platforms.
The graphics card list is the Vulkan loader's order on both. Under Gamescope (Steam Deck Gaming Mode) the game also holds
a guest flip until the presenter has taken the previous frame and asks for the surface's minimum image count, which keeps
a Steam frame limit from queueing frames. Gamescope paces presentation itself, so VSync Off and Frame rate settings above
the display's refresh may not show there.

**Touchscreens under Gamescope** (SteamOS, Steam Deck, Xbox Ally X and similar handhelds): Gamescope turns a touch into
a mouse pointer and a left click unless its touch click mode is Passthrough, and it keeps one mode for the whole
compositor: the newest `STEAM_TOUCH_CLICK_MODE` write on any of its Xwayland roots wins. Gaming Mode usually runs two
roots, the game's and the one Steam uses, and Steam writes its own Left mode there again. While the game window has focus
the game therefore asks for Passthrough through libX11 on its own display and on any other local Gamescope root it can
discover, and rewrites it about once a second; a write is needed even when the game's own root still reads Passthrough,
because the competing write lands on the other root. Each root's previous value is restored on focus loss and on exit,
and a value Steam changed in the meantime is left alone. A physical touchscreen is then the DualShock 4 touch surface: a
contact is a touchpad contact and a short tap is a touchpad click; it moves no host cursor and presses no mouse button.
**Touchscreen Mode** on the launcher's Controls page (`touchscreen_mode`) chooses how that contact moves the game's pointer:
`ps4_touchpad` (the default) drags it like the DualShock 4 touchpad, `ps_vita_direct_touch` places it under the finger (the
log shows `Touchscreen mode: PS Vita Direct Touch`, or says why it stays a PS4 Touchpad).
Mice, the Steam Deck trackpads and Steam Virtual Gamepads are unchanged. `DCP_TOUCH_GAMESCOPE=0` in the environment keeps
Gamescope's own touch handling. The log shows `Touchscreen telemetry: event=touch_route_ready video=<wayland|x11>
gamescope=<yes|no> direct_devices=<n>`, then `gamescope_touch_claim roots=<n> compositor=<yes|no>` (or
`gamescope_touch_claim_failed reason=<x11|display>`), the bounded `gamescope_touch_reassert`, and per touch
`touchscreen_detected`, `touchscreen_touchpad_used` and `touchscreen_synthetic_mouse_suppressed`; bug reports DCP-8G6HDU
and DCP-Y9F9QZ.
Known limitation (DCP-NW4MRP, under investigation): when the Passthrough claim does not win, Gamescope delivers a touch as
an absolute pointer warp plus a left click on the same pointer that serves the trackpads and mice, so the game cannot tell it
from an absolute trackpad or from Gamescope's own warps, and the game treats it as an ordinary mouse input. Only Passthrough
yields real touch events. The game does not try to guess the source of a pointer event.

**Steam Deck trackpad** (Gaming Mode, `SteamDeck=1` under Gamescope): Steam Input presents the trackpads to the game as a
mouse, and the Steam Virtual Gamepad (28de:11ff) has no touchpad, so the game cannot read them as a controller touchpad. With
`mouse_steam_deck_trackpad = auto` (the default, a row on the launcher's Controls page on a Steam Deck) the pointer follows
the Always On rules whatever Pointer Control Mode says: moving the trackpad moves the game's red hand pointer without holding
Pointer Control, the click (Left Mouse by default) is the Pointer Interaction instead of Square, and the right-pad click stays
Circle. The touchscreen keeps priority while a finger is down, and sticks and buttons are unaffected. Gamescope gives the game
one pointer, so a mouse plugged into the Steam Deck is handled the same way; set `mouse_steam_deck_trackpad = off` to keep
ordinary mouse behavior. Steam Deck desktop mode and other systems are unchanged. When Steam Input is off for the game and
SDL opens the Steam Deck itself, its trackpads are controller touchpads: the pad in use becomes the touch surface and the
mouse fallback stays off. The log shows `Trackpad telemetry: event=trackpad_route_ready ... mode=<native|mouse_fallback|none>`,
then `trackpad_mouse_fallback_used`, `trackpad_pointer_interaction`, `trackpad_native_used` or `trackpad_unavailable`.
A trackpad Steam Input maps as a joystick is a gamepad stick like any other and keeps the right stick's speed; use the mouse
configuration.

## AppImage

`usr/bin/dragons_crown_pro` with `DT_RPATH=$ORIGIN/../lib` finds the bundled libraries (SDL3, FreeType, libpng, OpenSSL's
libcrypto, fmt, Zydis, xxHash and their dependencies); no `LD_LIBRARY_PATH` is set, so programs the launcher starts
(`zenity`, `xdg-open`) are not affected. glibc, the Vulkan loader and drivers, X11/Wayland and the audio libraries come
from the system. The Vulkan loader must support at least Vulkan 1.1; with a 1.2 loader, such as Ubuntu 20.04's own
`libvulkan1` (1.2.131), the game can only use the experimental Vulkan 1.2 level (Renderer Auto or Vulkan 1.2,
docs/GRAPHICS.md), which needs a driver with the listed extensions. Without a usable loader or card the launcher still opens, and Play explains the problem in a dialog of the launcher's own (no `zenity` or other helper)
and stays open, so a driver can be installed and Play pressed again. When the launcher is not shown (**Show this
launcher** off, `--dcp-skip-launcher`) the same text appears in a small window and the program exits with status 1.
Without any `libvulkan.so.1` it cannot start at all.
`libstdc++` and `libgcc_s` are carried in `usr/lib/compat` and used by `AppRun` only when the system's are older than
the build needs. The package contains no game package or executable, no drivers and no local paths (`package-linux.sh`
checks the staged folder before it writes the AppImage).

### FUSE and the AppImage runtime

An AppImage mounts itself with FUSE before `AppRun` runs. The runtime still tries that mount first and nothing changes
where it works. If the mount cannot be made (no usable `fusermount`, a restricted environment such as Steam's launcher),
the runtime unpacks the AppImage into a private folder under `/tmp`, runs `AppRun` from there with the same arguments,
returns its exit status and removes the folder afterwards. Termination signals are passed on to the game. A damaged
AppImage is not mistaken for a FUSE failure and is reported as before. `APPIMAGE_EXTRACT_AND_RUN=1` (or
`--appimage-extract-and-run`) still forces the unpacked mode without trying FUSE. `$APPIMAGE` keeps naming the original
file, so `game`, `user` and `logs` stay next to it (or in the fallback folder above), never in the temporary folder.

The released upstream runtime stops when FUSE fails, so the project builds its own:

- `patches/appimage-runtime/baseline.env` pins the upstream [AppImage/type2-runtime](https://github.com/AppImage/type2-runtime)
  commit (`dd6cebe`, tag `20251108`, the runtime used before), the Alpine root file system the build runs in, and the
  SHA-256 of the reviewed result.
- `patches/appimage-runtime/0001-extract-and-run-when-fuse-fails.patch` adds the fallback, gives each run its own
  extraction folder and fixes the cleanup, which upstream's musl build skips (`nftw` ignores a descriptor limit of 0).
- `tools/build-appimage-runtime.sh` fetches the pinned commit, applies the patch and runs upstream's chroot build; it
  needs root or passwordless `sudo`, `git`, `tar`, `unshare` and network access, and rebuilds only when the pins, the patches or the
  script changed. The result must match the pinned SHA-256, otherwise packaging stops. `--check FILE` verifies a runtime or
  a finished AppImage. `tools/package-linux.sh` runs both; `UbuntuBuild` runs as root, so `tools/package-release.ps1` needs
  nothing extra; the CI container is started with `--privileged` for the chroot and mounts.

## Verification

Everything below ran on Ubuntu 24.04 (WSL2) with Xvfb and Mesa's software Vulkan driver (llvmpipe), against the real
package:

- configure, full build (no compiler warnings), `dcp-launcher-tests`, `dcp-runtime-tests` (reservation, mapping,
  protection, executable pages, aliasing, fibers across threads);
- installing the `.pkg` with the launcher's installer: the extracted `eboot.bin` matches the pinned SHA-256 and the boot
  image is byte-identical to the one the Windows build makes;
- the game running natively from the loader and from the AppImage: window, Vulkan device and swapchain, guest start-up,
  threads, audio output, keyboard input, the logo, the save-data dialog and the title menu, with save data and the shader
  cache written next to the AppImage;
- the AppImage's libraries (`ldd`, `readelf`), contents and licences, and its launcher smoke test, also on a clean
  Ubuntu 20.04 with a Vulkan 1.3 loader, where the bundled fallback C++ library is used;
- the launcher's own file chooser installing the package, Shift at start on an X11 server, and the launcher on WSLg's
  Wayland compositor.

Reported by community testers (issue #5): Bazzite with KDE Plasma on Wayland and an AMD Radeon RX 9070 XT (RADV), 4K
borderless fullscreen, and a Steam Deck LCD. Without a graphical session (`DISPLAY` and `WAYLAND_DISPLAY` both unset, or
the window cannot be created) the game prints the SDL error and exits with status 1 before Vulkan starts.

Not verified: NVIDIA and Intel GPUs, other distributions, the Steam Deck OLED, gamescope / Gaming Mode, longer play,
performance.

Known validation-layer findings, shared with Windows and upstream shadPS4: images of 4,194,304 texels or more (a
2048×2048 texture) are detiled with one compute dispatch of more than 65535 workgroups
(`video_core/texture_cache/tile_manager.cpp`), above the `maxComputeWorkGroupCount[0]` of drivers that report the
minimum 65535, such as lavapipe; `vkCmdDispatchBase` cannot split it within that limit, so a fix needs a change to the
tiling shader. Whether real drivers accept it is part of the hardware testing. `VUID-vkCmdDrawIndexed-None-07848`
(stencil state set only while the stencil test is on) appears on every draw.
