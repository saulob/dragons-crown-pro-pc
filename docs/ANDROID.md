# Android (ARM64)

Status: **experimental, first released in v2.0.0; 2.1.0, with the bundled GPU drivers, is in preparation.** The Android port runs the game's own x86-64 code on ARM64 through
FEXCore (an embedded CPU translator), with the same PS4 runtime replacement, Vulkan video core, launcher, settings,
saves and online client as the Windows and Linux builds. It is not a general emulator and does not emulate a PS4.

What is true of the current source, and what is not:

- The package is an ARM64 (`arm64-v8a`) APK for Android 11 (API 30) and newer, aligned for 16 KiB pages. Its CPU
  translator needs a kernel with 4 KiB pages, so devices that run a 16 KiB-page kernel stop at startup, before any game code or graphics start, with
  `STOP: guest CPU backend ... FEXCore needs 4 KiB pages` on screen and in the log. FEXCore hard-codes a 4 KiB page
  (`FEX_PAGE_SIZE`) in its code cache, lookup tables and allocators; the runtime and the APK alignment are not the limit.
- The game is installed on the device from the player's own PKG or extracted game folder with the desktop installer;
  nothing is downloaded and no game data is in the APK.
- The maintainer has run the port on physical devices. There is no automated Android device test: the repository's
  automated checks are host-side (native model tests, Java tests and package validation scripts). Performance, device
  compatibility and long-session stability are not established, and no list of working devices exists.
- Qualcomm Adreno is the target GPU. The APK bundles Mesa Turnip (Android 14 and newer) and Mesa Turnip Legacy (Android
  11 to 13, and the fallback on 14 and newer after Mesa Turnip failed), Turnip faux123 and three experimental PanVK builds for Mali, with no download and no root. Arm Mali and
  other GPUs use the phone's driver unless you choose another, and are experimental: the Mali-G57 MC2 tested during
  bring-up shows a black screen with its own driver and runs with PanVK Faux123 2.0.0 (about 21 FPS), which Automatic
  uses on that phone (Realme 10, Android 14) only; **no other bundled
  or imported driver is validated with this game on a device.** The Display page's **GPU Driver** section (first on the
  page, with a shortcut on Play) chooses, imports and removes drivers and recovers from one that fails. See [ANDROID_VULKAN.md](ANDROID_VULKAN.md#drivers) for the catalog, selection,
  compatibility and [troubleshooting](ANDROID_VULKAN.md#troubleshooting).
- Desktop-only rows (window modes, Keyboard Player, Controller Assignment, OpenGL and Direct3D 11, overlay programs and the desktop
  updater) are not shown on Android.
- The public APK is `io.github.dragonscrownpropc` ("Dragon's Crown Pro PC", versionCode 20000), signed with the
  maintainer's release key; development builds are `io.github.dragonscrownpropc.dev` and keep their own data. Updating
  over an earlier install needs the same key ([ANDROID_BUILD.md](ANDROID_BUILD.md#release-identity-and-signing)).

The phase documents below were written during the bring-up and keep their dated wording ("not built", "untested");
where they disagree with this page, this page and the source are current.

The port stays in this repository and shares its runtime, video core, launcher logic, online client, and per-build
data with the Windows and Linux builds. Android is a third platform of the same project, not a fork. Only PS4 builds of
the game are in scope.

## How the documents are organised

| Document | What it answers |
|---|---|
| [ANDROID_REFERENCES.md](ANDROID_REFERENCES.md) | Which external projects were inspected, at which commit, under which license, and what may be reused |
| [ANDROID_ARCHITECTURE.md](ANDROID_ARCHITECTURE.md) | How the current code is structured, the A to E portability inventory, and the target layering |
| [ANDROID_ARM64.md](ANDROID_ARM64.md) | How x86-64 guest code runs on ARM64: FEX, AOT, hybrid; hooks, TLS, memory, signals, timing |
| [ANDROID_BUILD.md](ANDROID_BUILD.md) | Toolchain, directory structure, build command, APK path, alignment, signing, ADB and logcat |
| [ANDROID_VULKAN.md](ANDROID_VULKAN.md) | Vulkan on Adreno, Mali and other GPUs; driver strategy; renderer scope |
| [ANDROID_INPUT.md](ANDROID_INPUT.md) | Controllers, touch, virtual controller, pointer features on a phone |
| [ANDROID_STORAGE.md](ANDROID_STORAGE.md) | Package import, install layout, saves, settings and logs without root |
| [ANDROID_ONLINE.md](ANDROID_ONLINE.md) | Cross-platform online play with the existing lobby, protocol and integrity rules |
| [ANDROID_TESTING.md](ANDROID_TESTING.md) | Device facts to collect, ADB commands, emulator limits, test integration |
| [ANDROID_ROADMAP.md](ANDROID_ROADMAP.md) | Fourteen phases, critical path, MVP scope, schedule feasibility |
| [ANDROID_PORTING_GUIDE.md](ANDROID_PORTING_GUIDE.md) | A reusable checklist for porting other PS4 titles of the same lineage to Android |

These documents extend, and do not repeat, the existing ones: [BOOTSTRAP.md](BOOTSTRAP.md) (how the game is prepared
and loaded), [REFERENCES.md](REFERENCES.md) (the desktop base and video-core lineage), [LINUX.md](LINUX.md) (the POSIX
port Android builds on), [GRAPHICS.md](GRAPHICS.md) (renderer behaviour), [ONLINE.md](ONLINE.md) (online play) and
[LAUNCHER.md](LAUNCHER.md) (installation and settings).

## Evidence vocabulary

Every statement in the Android documents is one of:

- **Confirmed**: read in this repository's source, in a reference project's source at the recorded commit, in an
  official specification, or measured by a script that was actually run. The source is named.
- **Proposed**: a design decision or plan. Nothing has been implemented.
- **Untested**: plausible, but no Android device, emulator, build or runtime has exercised it.

Phase 02 adds **Implemented**: code that exists in the repository; it says nothing about whether it was built or run.
No Android build, ARM64 build, Android emulator, device run or Unicorn experiment was performed in phases 01 and 02.

## Summary of findings

- The current runtime executes the PS4 game's x86-64 code **directly on an x86-64 host CPU**
  ([BOOTSTRAP.md](BOOTSTRAP.md)). That is the single largest difference from Android: ARM64 cannot execute it, so a CPU
  translation layer is mandatory (confirmed).
- The recommended first CPU backend is **FEXCore embedded in-process** behind a small guest-CPU interface, with the
  existing native backend unchanged for Windows and Linux. An ahead-of-time (AOT) translator is a later performance
  phase, gated on measurements (proposed; see [ANDROID_ARM64.md](ANDROID_ARM64.md)).
- The video core is already Vulkan and largely portable; one x86 JIT in the shader recompiler and a handful of
  architecture switches need ARM64 paths (confirmed by inspection; untested on ARM64).
- The game's feature hooks can be kept as x86 code patched into the guest image, because the guest image itself runs
  under translation; only the call from a hook into host code changes (proposed; see [ANDROID_ARM64.md](ANDROID_ARM64.md)).
- Both public Android ports of games from the same code lineage support **Adreno GPUs only**, through the Mesa Turnip
  driver. Mali and other GPUs are an open risk (confirmed for the references; untested for this project).
- The first physical device (Realme 10, Mali-G57 MC2, 39-bit addresses) confirmed that FEXCore initializes and
  computes correctly in-process, that its 39-bit address space lacks the upper part of the PS4 range, and that no
  renderer profile fits its Mali driver. The fixes made in response (AND-05) are implemented but not yet built or run;
  see [ANDROID_ARM64.md](ANDROID_ARM64.md#first-physical-arm64-device-realme-10-and-05) and
  [ANDROID_VULKAN.md](ANDROID_VULKAN.md#realme-10-results-and-03-package-physical-device).
- On the same phone (AND-05 package) all 24 CPU self-tests passed and the Vulkan readback matched every pixel; the
  smoke test rebuilt its swapchain after every frame because it ignored the surface's rotation. AND-06 corrects that,
  builds the real guest memory manager into the Android library with a self-test, shares the desktop loader's
  `boot.bin` parser, and adds a loader check that stops before the entry point; none of it is built or run yet. See
  [ANDROID_ROADMAP.md](ANDROID_ROADMAP.md#and-06-swapchain-memory-manager-and-loader-on-the-device-2026-12-06-implemented-not-built).
- On the phone, the AND-06 guest memory self-test hung at its first guest call after the CPU self-test: the CPU
  backend called FEXCore's code invalidation without the lock FEXCore expects, which left that lock held. AND-06-FIX
  takes the lock, adds a regression self-test, logs every memory self-test step as it runs, and lets the launcher
  cancel or time out any native operation and continue in a new worker process. Not built or run yet; see
  [ANDROID_ARM64.md](ANDROID_ARM64.md#guest-memory-self-test-hang-on-the-device-and-06-fix). On the phone the
  AND-06-FIX package then passed 25/25 CPU self-tests, 23/23 memory self-tests and the full Vulkan readback.
- AND-07 installs the game on the device from a PKG, an extracted game folder or a desktop installation's prepared
  folder, with the desktop installer itself: every supported build and region, updates over their base, staging and
  rollback, a storage check, Cancel, and the loader check on the installed build. Not built or run yet; see
  [ANDROID_STORAGE.md](ANDROID_STORAGE.md#installing-the-game-on-the-device-and-07).
- Online play needs no protocol change: the lobby already counts Android as a platform and the client already sends
  its platform name. The Android client only needs to report `Android` (confirmed by inspection; untested).
- A first playable build within the target date is possible only if the device questions in
  [ANDROID_TESTING.md](ANDROID_TESTING.md) resolve favourably and the CPU backend is reused rather than rewritten; see
  [ANDROID_ROADMAP.md](ANDROID_ROADMAP.md).
