# Android roadmap

**Historical plan**, written before v2.0.0. For the current state see [ANDROID.md](ANDROID.md); for GPU drivers,
[ANDROID_VULKAN.md](ANDROID_VULKAN.md#drivers).

Target: Dragon's Crown Pro PC **v2.0.0** with an Android ARM64 build, goal date 2026-12-25. The date is a goal; no
phase is shortened by skipping validation, parity or license work to meet it. Written on 2026-12-05 at the end of
phase 01. Durations are rough estimates of focused working days, not commitments; they assume the device answers in
phase 02 are favourable unless stated.

## Phases at a glance

| # | Phase | Depends on | Estimate (days) | MVP |
|---|---|---|---|---|
| 01 | Research and architecture | none | done | yes |
| 02 | Device facts and decisions | 01 | 1 to 2 | yes |
| 03 | Build system skeleton (compile only) | 02 | 3 to 5 | yes |
| 04 | Guest-CPU interface with the native backend (desktop) | 01 | 3 to 5 | yes |
| 05 | Memory and address-space model for ARM64 | 02, 04 | 2 to 4 | yes |
| 06 | FEX backend: CPU-only boot on the device | 03, 04, 05 | 5 to 10 | yes |
| 07 | Android app shell, lifecycle, storage and install | 03 | 3 to 5 | yes |
| 08 | Vulkan bring-up on the device | 03, 06, 07 | 5 to 15 | yes |
| 09 | First playable: input, audio, performance baseline | 06, 07, 08 | 5 to 10 | yes |
| 10 | Virtual controller and touch | 09 | 3 to 5 | yes (basic) |
| 11 | Android launcher | 07, 09 | 5 to 10 | yes (MVP flow) |
| 12 | Cross-platform online validation | 09 | 3 to 5 | yes |
| 13 | Performance: code cache, tuning, AOT decision | 09 | 5 to open-ended | cache yes, AOT no |
| 14 | All builds, parity, packaging, release | all MVP phases | 5 to 10 | yes |

## Critical path

```mermaid
flowchart LR
  P02[02 Device facts] --> P03[03 Build skeleton]
  P02 --> P05[05 Memory model]
  P04[04 Guest-CPU interface] --> P05
  P03 --> P06[06 FEX CPU-only boot]
  P04 --> P06
  P05 --> P06
  P03 --> P07[07 App shell and storage]
  P06 --> P08[08 Vulkan bring-up]
  P07 --> P08
  P08 --> P09[09 First playable]
  P09 --> P10[10 Virtual controller]
  P09 --> P11[11 Launcher]
  P09 --> P12[12 Online]
  P09 --> P13[13 Performance]
  P10 --> P14[14 Release]
  P11 --> P14
  P12 --> P14
```

The critical path is 02 → 04/05 → 06 → 08 → 09 → 14. Phases 04 and 07 can proceed in parallel with others because they
do not depend on device results. The two largest uncertainties sit on the critical path: whether FEX can run on the
device's kernel (phase 06) and whether the video core runs on the device's GPU (phase 08).

## MVP and deferred scope

MVP (the v2.0.0 Android build):

- Development and first validation on **CUSA10454 USA 1.00** (prepared as `v1.03`: `APP_VER` 01.00, package
  version 01.03), the build every feature was first written for, with fixed hook tables, and the image the AND-01
  instruction census used. The release itself must cover all eight supported builds or document, with approval, any
  build that remains untested on Android.
- FEX backend with a persistent code cache; vendor Vulkan driver; the test device's GPU family.
- Package import through the document picker; install, update, version switching; saves compatible with the desktop.
- Controllers, the existing Touchscreen Modes, a basic virtual controller.
- A launcher that covers install, play, the settings that apply on Android, saves import and export, and online
  sign-in.
- Online play with PC players on the same lobby and rules.

Deferred:

- Hybrid AOT (only if phase 13 measurements require it).
- Turnip as an optional driver for Adreno.
- GPUs beyond the test device's family, until devices are available to test.
- Launcher pages beyond the MVP flow (Character Editor, Inventory Editor, Leaderboards, Bug Report page), which come
  over as their models are wired to the Android UI.
- Discord presence (desktop only), the desktop updater, OpenGL and Direct3D 11 renderers (not applicable on Android).

## Schedule feasibility

From 2026-12-05 to 2026-12-25 there are about 14 working days. The MVP phases add up to roughly 45 to 90 working
days even with favourable device answers. **A playable Android release by 2026-12-25 is not realistic.** What can
reasonably be finished by then, without compromising quality:

- Phase 02 (device facts and decisions).
- Phase 04 (guest-CPU interface with the native backend), which is desktop-only and makes the desktop code ready.
- Phase 03 (build skeleton), up to an ARM64 compile of the runtime with the FEX backend stubbed.
- Possibly the start of phase 05.

If the device has a 16 KiB-page kernel, a 39-bit address space or a Mali GPU, add significant time: adapting FEX to
16 KiB pages or bringing AOT forward; confining or translating the guest address space; or validating the video core on
Mali with no reference port to learn from.

## Phase details

Model recommendations use the current Claude models. Opus 5.5 is recommended wherever a phase decides ABI, memory,
hook or translator design; those decisions are not delegated to lighter models. Every phase ends with the developer's
manual tests; agents never start the game, the launcher, an emulator or a device app.

### 01: Research and architecture (complete)

- **Objective**: references, licenses, portability inventory, CPU strategy, documentation.
- **Result**: these documents. No code changed.

### Phase 02 implementation pass (2026-12-06; implemented, not built)

Phase 02 moved from research to code, taking the device-independent parts of phases 02, 03, 04, 06, 07 and 08:

| Roadmap phase | Delivered | Still open |
|---|---|---|
| 02 Device facts | In-app collection of every fact in [ANDROID_TESTING.md](ANDROID_TESTING.md) (device probe, safe VA probes, Vulkan report), exportable | The facts themselves (needs the app on the device) and the decisions that depend on them |
| 03 Build skeleton | `android/` Gradle project, Android branch in `CMakeLists.txt`, `tools/build-android.ps1`, 16 KiB checks, logging sink | Runtime, video core and launcher for Android; their dependencies; first approved build |
| 04 Guest-CPU interface | `src/guest_cpu.h` with native, FEX and unavailable backends; desktop self-test target | Routing the desktop runtime's host-to-guest calls through it |
| 06 FEX backend | FEXCore pin and patches, in-process backend with contained faults, synthetic self-tests | FEXCore build, device run, fibers, signal chaining with the runtime, TSC, the CPU-only boot |
| 07 App shell and storage | Development launcher, lifecycle-safe background work, SAF import of a prepared folder, verification, log export | PKG install from a descriptor, SDL3 integration, settings |
| 08 Vulkan bring-up | Capability probe with the renderer's own profile decision; manual clear-color smoke test | The video core on Android |

Toolchain decision: the installed AGP 8.7.3, Gradle 8.9, CMake 3.30.5 and SDK 35 were used instead of the newer
versions proposed in [ANDROID_BUILD.md](ANDROID_BUILD.md), to avoid installing anything; upgrading is a later, separate
step. The NDK is r30 (30.0.16248370) because the installed r28c cannot compile the pinned FEXCore. minSdk is 30.

### AND-03: first device run, startup safety and the x86-64 package (2026-12-06; implemented, not built)

| Item | State |
|---|---|
| First ARM64 APK (`-Fex`) | Built on Windows and installed on BlueStacks: confirmed |
| BlueStacks run | Crashed (SIGSEGV in `libhoudini.so`) during FEXCore initialization, which the old launcher ran automatically; see [ANDROID_ARM64.md](ANDROID_ARM64.md#bluestacks-crash-and-03) |
| Startup safety | Launcher runs no native code on open; each native operation is a button in a separate `:native` process; crashes are reported and the next operation works. Not built yet |
| Diagnostic export | Rewritten: session log created before native code, shared by both processes, previous sessions, exit history and logcat exported. Not built yet |
| Translation detection | Java VM and `/proc/self/exe` architecture against the package ABI; warning on translated ARM64. Unit-tested on a desktop JDK |
| x86-64 development package | `.\tools\build-android.ps1 -Abi x86_64`, own application ID and output directories, no FEXCore. Not built yet |

Still required before phase 06 can start: the same ARM64 package on a **physical ARM64 device** (FEXCore
initialization, the self-test, the device facts and the Vulkan report); no translated or emulated environment can
answer whether FEXCore works.

### AND-05: first physical ARM64 device (2026-12-06; implemented, not built)

The AND-03 `-Fex` package ran on a Realme 10 (Android 14, Mali-G57 MC2, 39-bit addresses).

| Item | State |
|---|---|
| FEXCore on a real ARM64 CPU | Initialized; self-test values correct, but every test reported trap 13: confirmed defect in the backend's return detection, corrected (exact exit-stub recognition) with 3 new FEX self-tests and a 4-thread test. Not built |
| 39-bit address space | 496 GiB of the PS4 range missing: confirmed. The runtime now reserves the largest lower part when the whole range cannot exist; unvalidated with the game. The device probe still lists it as a blocker |
| Vulkan smoke test | Black screen: confirmed cause, the one-shot test stopped when ColorOS covered it and never drew on the new surface. Rewritten with pause, resume, swapchain and surface recreation, a frame counter and an offscreen readback. Not built |
| Mali renderer support | No profile fits (9 missing items). Audited per item in [ANDROID_VULKAN.md](ANDROID_VULKAN.md#mobile-renderer-profile-audit-and-05); no renderer change made |
| Log collection | `.\tools\android-logs.ps1` with host-side tests in `tools/test.ps1` and `tools/build.sh` |

Next on the critical path: run the AND-05 package on the same phone (24 self-tests passing, the smoke test surviving
interruptions with a matching readback), then route the runtime through the guest-CPU interface for a CPU-only boot
(phase 06). The Mali renderer gap (sparse buffer cache and 64-bit integer shaders above all) decides whether this
phone can ever render the game.

### AND-06: swapchain, memory manager and loader on the device (2026-12-06; implemented, not built)

Baseline: the AND-05 package on the Realme 10 (`android_001.zip`, `dcp_android_002.log`).

| Item | State |
|---|---|
| FEXCore self-tests | 24 of 24 passed on the device: confirmed. Backend unchanged |
| Vulkan readback | 36864 of 36864 pixels matched on the device: confirmed |
| Swapchain loop | One recreation per frame: confirmed. Cause: identity `preTransform` on a `ROTATE_90` surface plus recreation on every suboptimal present. Pre-rotation, suboptimal-as-success, coalesced recreation with a loop guard and per-image semaphores implemented; not built |
| Guest memory manager | The real `src/runtime_memory.c` built into the Android library with a device self-test; not built |
| Loader | Shared `boot.bin` parser for desktop and Android; a loader check that loads and links the target build up to the entry point without running it; not built. Blockers before the entry point: [ANDROID_ARM64.md](ANDROID_ARM64.md#runtime-and-loader-in-the-android-package-and-06) |
| Mobile renderer | Int64 audit done: `shaderInt64` is required by every shader today; staged plan in [ANDROID_VULKAN.md](ANDROID_VULKAN.md#64-bit-integers-and-the-staged-mobile-renderer-plan-and-06). No renderer change |
| Logs | Numbered `android_NNN.zip` archive, clearer problem kinds, other packages' names removed from system lines |

Next on the critical path: confirm the smoke test without recreations and the two new self-tests on the phone, then
port the thread runtime (guest TLS and faults on FEXCore) and the import veneers so the loader check can call the
entry point (phase 06).

### AND-06-FIX: guest memory self-test hang and launcher recovery (2026-12-06; implemented, not built)

Baseline: the AND-06 package on the Realme 10 (`android_002.zip`, `dcp_android_003.log` and `dcp_android_004.log`).

| Item | State |
|---|---|
| Memory self-test hang | Confirmed twice: after the CPU self-test, the memory self-test stopped at its first guest call. Cause (FEXCore source): code invalidation without FEXCore's invalidation mutex left it locked, so the next block compilation waited forever. Fixed in `guest_cpu_invalidate_code`; regression self-test "code change" added (FEX 25 tests). Not built; the fix on the phone is not confirmed yet |
| Step diagnostics | `BEGIN` and `PASS`/`FAIL` lines with milliseconds for every memory self-test step, written to the session log as they happen, with full guest call details. Not built |
| Launcher recovery | Per-operation deadlines enforced by the launcher, Cancel, separate timeout, cancel and crash reports with the last milestone, verified stop of the `:native` worker, a fresh worker afterwards and after the memory self-test and loader check, buttons disabled while busy. Not built |
| Reservation | 432 GiB reservable versus 340 GiB reserved explained: the runtime needs a contiguous prefix from 0x10_0000_0000; no change |

Next: the AND-06-FIX manual tests in [ANDROID_TESTING.md](ANDROID_TESTING.md#manual-tests-and-06-fix-package-physical-arm64-phone),
then the open AND-06 checks (loader check, smoke test without recreations).

### AND-07: game installation on the device (2026-12-06; implemented, not built)

Baseline: the AND-06-FIX package on the Realme 10 (FEXCore self-test 25/25, guest memory self-test 23/23, Vulkan
readback 36864/36864, about 65 presents per second, no swapchain recreation).

| Item | State |
|---|---|
| Import PKG | The desktop installer (`launcher/game_install.cpp`, `pkg_extract.cpp`, `boot_image.cpp`, `game_files.cpp`) compiled into `libdcp_android.so`; the package is read through its document descriptor (`Package::OpenDescriptor`, `InstallPackageDescriptor`), never copied. Not built |
| Import Game Folder / Import Prepared Game | The folder is copied into the app, installed with hard links, the copy removed; a prepared copy's patches are undone first (`RestorePatchedArchives`). Not built |
| Builds | All eight supported builds are identified and installed as on the desktop, updates over their base; only CUSA10454 1.00 USA is the runtime target, the others are reported as installed but not runnable on Android yet |
| Crypto | `launcher/crypto_openssl.cpp`, the Linux backend, over a static OpenSSL `libcrypto` built per ABI by `tools/build-android.ps1` (ARMv8 AES or AES-NI when present) |
| UI | Seven stages, title, region and version, current file, bytes and percentage, elapsed time, Cancel; no deadline for installs; one operation at a time; Check Imported Game and Loader Check enabled once a build is installed |
| Loader check | Runs on the active installed build of any supported region (desktop `prepared/<build>` and `image/<build>` layout) |
| Tests | `dcp-android-install-tests`, `dcp-crypto-tests`, Java install tests; implemented and registered, not compiled or run |

Next: the AND-07 manual tests in [ANDROID_TESTING.md](ANDROID_TESTING.md#manual-tests-and-07-package-physical-arm64-phone)
with the three test packages, then the thread runtime and import veneers (phase 06).

### AND-08: first real game boot on Android ARM64 (implemented, awaiting build and device test)

Baseline confirmed on Realme RMX3630 (Android 14, Mali-G57 MC2, Vulkan 1.1.177, 39-bit VA, `dcp_android_009.log`):
FEXCore self-test 25/25, Storage/PKG benchmarks PASS (589.2 MiB/s), complete CUSA10454 1.00 USA install in 29.7 s
(257.5 MiB/s), Loader check PASS (18,841,696-byte image, 380,784 internal relocations, 340 GiB guest range reserved).

| Item | State |
|---|---|
| Shared HLE runtime | Desktop `src/runtime*.c`, `src/trophies/*.cpp`, and portable `src/runtime_equeue.c` wired into `libdcp_android.so` with narrow ARM64/FEX/Android adapters (`runtime_android.c`, `runtime_pad_android.c`) |
| FEXCore execution | `guest_cpu_return_now`, `guest_cpu_take_fault_context`, `guest_cpu_signal_describe`, 256-byte `CallOutermost` stack margin, and `runtime_memory.c` JIT code invalidation callback |
| Real Game Boot | `android/native/game_boot.c` replaces the placeholder: loads `boot.bin`, wraps HLE imports in FEX veneers, emits x86-64 unresolved-import trap stubs and `PROT_NONE` data traps, runs linked modules and the real entry point, reports milestones/faults/blockers, supports cooperative cancel and worker retirement |
| Tests | Expanded `src/guest_selftest.c` (10-arg stack ABI, guest TLS, clean early unwind, fault context), added `dcp-equeue-boot-tests` (Windows + Linux), updated `AndroidDiagnosticsTests.java` |

### AND-19: desktop game patches on Android (implemented, awaiting build and device test)

The Android boot ran the stock title flow because only the Direct Touch hooks were installed. It now runs the desktop
loader's installers through `android/native/game_patches_android.c`; what Android still lacks is listed in
[ANDROID_ARM64.md](ANDROID_ARM64.md#the-desktop-patches-on-android-and-19-and-20) and in every boot report.

### AND-22: the desktop launcher on Android (implemented, awaiting build and device test)

Phase 11 is the desktop launcher itself, not a Java one: every page and model, drawn by Dear ImGui on OpenGL ES 3 in
`LauncherActivity` (see [ANDROID_ARM64.md](ANDROID_ARM64.md#launcher)). libpng 1.6.58 joins `android/deps.txt`, so
the character appearance installers run on Android. The Comms Wheel and Exit Game work from gamepads and the touch
menu; the launcher recovers a save a stopped game left mid-save before reading it.

### 02: Device facts and decisions

- **Objective**: replace every assumption about the test device with facts, and record decisions that depend on them.
- **Preceding**: 01.
- **Expected changes**: a decisions section in these documents; no code.
- **Reusable**: the ADB commands in [ANDROID_TESTING.md](ANDROID_TESTING.md); uncharted-android's `vaprobe.c` design
  (compiling a probe needs approval).
- **Risks**: 16 KiB pages, 39-bit address space, Mali GPU, Android version below 11.
- **Minimal validation**: the collected outputs, reviewed.
- **Manual tests**: run the ADB commands; optionally run an approved VA probe.
- **Completion**: page size, address-space width, SoC, GPU, driver, Vulkan level, RAM, Android version known;
  decisions recorded for minSdk, GPU strategy, distribution channel, the OpenSSL license position and the reuse of
  uncharted-android's guest-CPU code.
- **Model**: Opus 5.5, high effort.

### 03: Build system skeleton

- **Objective**: an Android Gradle module and an Android branch in the top-level CMake that compiles the shared sources
  for arm64-v8a, with the CPU backend stubbed; desktop builds unchanged.
- **Preceding**: 02 (minSdk, dependency decisions).
- **Expected changes**: `android/` Gradle module (manifest, activity, packaging); `CMakeLists.txt` platform gate and
  Android branch; a dependency script for SDL3, Freetype, PNG, fmt, robin-map, Zydis, xxhash, Boost headers, OpenSSL or
  its replacement; Android logging sink; exclusion of x86-only code with explicit "not applicable" status.
- **Reusable**: the Dolphin-based reference's Gradle and `externalNativeBuild` pattern; uncharted-android's dependency
  build scripts as a checklist.
- **Risks**: dependency builds; accidental desktop changes; 16 KiB alignment.
- **Minimal validation**: desktop configure unchanged (diff of the generated configuration); an approved ARM64
  compile; ELF alignment checks.
- **Manual tests**: none on the device beyond installing an empty app shell, if the developer wants to.
- **Completion**: the shared runtime, video core and launcher logic compile for arm64-v8a; desktop builds and tests
  unchanged.
- **Model**: Sonnet 5.5, high effort; Opus 5.5 reviews the CMake gate change.

### 04: Guest-CPU interface with the native backend

- **Objective**: one interface for every transition between host and guest code, implemented for x86-64 by the current
  native behaviour, with no behaviour change on Windows and Linux.
- **Preceding**: 01.
- **Expected changes**: a guest-CPU header and native backend; host-to-guest calls in `src/loader.c`, `src/runtime.c`,
  `src/runtime_fiber.c`, `src/runtime_thread.c`, `src/runtime_kernel.c`, `src/runtime_font.c`,
  `src/network_access.c`, `src/appearance_hooks.c`, `src/boss_battle_hook.c`, `src/hp_override_hooks.c`,
  `src/character_highlight.cpp`, `src/cheat_hooks.cpp` routed through it; GS base, fiber switching and the hook stub's
  handler call behind it; a generated signature table of the `ABI` exports.
- **Reusable**: uncharted-android's `guest_cpu.h` shape (GPL-2.0-or-later, with its MIT attribution kept) and
  `guest_cpu_native.c`.
- **Risks**: desktop regressions in hooks, fibers or threads, which affect every feature and every build.
- **Minimal validation**: host-only tests of stub bytes and the signature table; the existing hook verification tests;
  build parity checks for the eight builds, with an approved desktop build.
- **Manual tests**: the developer plays on Windows and Linux (title, a stage, online join, Cooking Camp, Boss Battle).
- **Completion**: desktop behaviour identical; no direct host-to-guest call left outside the interface.
- **Model**: Opus 5.5, extra-high effort.

### 05: Memory and address-space model for ARM64

- **Objective**: guest and host memory layout that works without a non-PIE executable and on the device's address
  space.
- **Preceding**: 02, 04.
- **Expected changes**: an audit and fix of every host allocation that reaches guest-visible 40-bit fields (moving them
  to `runtime_low_map`); `mallopt` options guarded for Bionic; `memfd_create` availability; a clear error when the PS4
  user range cannot be reserved; memory budget reporting.
- **Reusable**: `runtime_low_map` and the existing reservation code; uncharted-android's unchanged range on ARM64.
- **Risks**: an unnoticed high host pointer handed to the guest corrupts state much later; a 39-bit address space.
- **Minimal validation**: a desktop test mode that places the host heap above 1 TiB to expose high pointers (Linux);
  host-only tests.
- **Manual tests**: desktop play with that mode on.
- **Completion**: the game runs on Linux with the host heap forced high; the ARM64 layout decided for the device.
- **Model**: Opus 5.5, extra-high effort.

### 06: FEX backend, CPU-only boot on the device

- **Objective**: run the guest under FEX on the phone, without graphics, through the loader's existing CPU-only mode,
  as an executable pushed with ADB.
- **Preceding**: 03, 04, 05.
- **Expected changes**: FEX built for Android with its patches; the FEX backend (veneers, SysV-to-AAPCS64 marshalling,
  guest calls, GS base, fibers, signal chaining, guest-state diagnostics); TSC alignment; ARM64 branch of
  `signal_context.cpp`; ARM64 GPU fault decoding.
- **Reusable**: uncharted-android's `guest_cpu_fex.cpp` structure and FEX patches; FEX's CPUID model.
- **Risks**: 4 KiB page requirement; signal-handler interaction; variadic imports; x87 precision; memory ordering.
- **Minimal validation**: device unit tests through `adb shell`; Unicorn differential tests of the veneer path if
  approved; the CPU-only boot reaching the same import and start-up milestones as on the desktop log.
- **Manual tests**: the developer runs the pushed CPU-only binary with the prepared USA 1.00 image.
- **Completion**: CPU-only boot reaches the same milestones as the desktop's CPU-only run; no unexplained faults.
- **Model**: Opus 5.5, extra-high or max effort.

### 07: Android app shell, lifecycle, storage and install

- **Objective**: the app starts, survives lifecycle events, imports a package through the document picker, installs it
  into app storage and writes logs, without running the game.
- **Preceding**: 03.
- **Expected changes**: SDL3 Android activity integration; folder mapping; descriptor-based package reading; install
  pipeline on Android; logcat sink; Android-only settings keys.
- **Reusable**: `launcher/pkg_extract.cpp`, `launcher/game_install.cpp`, `launcher/boot_image.cpp` unchanged in
  logic; the Dolphin-based reference's descriptor approach.
- **Risks**: hard-link denial (space doubling for layered builds); descriptor reading of large packages; app-kill
  during install.
- **Minimal validation**: host-only tests for descriptor reading and folder mapping (AND-07:
  `dcp-android-install-tests`).
- **Manual tests**: install USA 1.00 from a package, kill the app during install, reinstall, uninstall with keep-data.
- **State (AND-07)**: package, folder and prepared-folder installs implemented with the desktop installer; SDL3
  integration, settings keys and saves remain.
- **Completion**: install and rollback behave as on the desktop.
- **Model**: Sonnet 5.5, high effort.

### 08: Vulkan bring-up on the device

- **Objective**: the video core presents frames on the device's GPU with the vendor driver.
- **Preceding**: 03, 06, 07.
- **Expected changes**: the shader-resource-table interpreter replacing the Xbyak JIT on ARM64; Android surface and
  swapchain lifecycle; pre-rotation; refresh-rate request; caches in app storage; Vulkan diagnostics to logcat.
- **Reusable**: uncharted-android's `srt_interp.cpp`; the existing profile selection and compatibility fallbacks.
- **Risks**: missing `VK_EXT_robustness2`, sparse binding or 64-bit shader integers; tessellation behaviour; Mali
  driver bugs with no reference.
- **Minimal validation**: the existing headless Vulkan compatibility tests run on the device as an executable;
  capability dump.
- **Manual tests**: title screen, a stage, an effect-heavy scene, background and resume.
- **Completion**: correct rendering of the title and one stage on the device; lifecycle without device loss.
- **Model**: Opus 5.5, high effort.

### 09: First playable

- **Objective**: a stage played start to finish with a controller, with audio, and measured.
- **Preceding**: 06, 07, 08.
- **Expected changes**: input sources wired to the pad layer; audio through SDL3 on Android; performance counters
  (frame time, translation time, cache hits, memory, temperature); code cache enabled.
- **Reusable**: all desktop input and audio code; uncharted-android's code-cache safety rules.
- **State (AND-18)**: audio plays through AAudio (`android/native/aaudio_sink.c`): the desktop AudioOut pacing and 8-channel
  mapping, folded to stereo at 48 kHz float, paused in the background and muted on audio focus loss; untested on a device.
- **Risks**: frame rate, stutter, thermal throttling, memory kills.
- **Minimal validation**: logs of a 15-minute session.
- **Manual tests**: a full stage, Cooking Camp, the Inn, save and reload, Direct Touch pointer.
- **Completion**: playable with recorded performance numbers that decide phase 13's direction.
- **Model**: Opus 5.5, high effort.

### 10: Virtual controller and touch

- **Objective**: play without a physical controller.
- **Status**: implemented ahead of order in AND-15 as an Android View feeding the pad adapter (see
  [ANDROID_INPUT.md](ANDROID_INPUT.md)); not tested on a device. Direct Touch and the right-stick cursor sensitivity
  were added in AND-18, also untested on a device.
- **Preceding**: 09.
- **Expected changes**: an on-screen controller feeding an SDL virtual gamepad; touch region arbitration; layout
  editing; back-gesture handling.
- **Reusable**: the pad layer, Touchscreen Modes, `touch_absolute` hook.
- **Risks**: touch latency; conflicts between pointer touches and controls.
- **Minimal validation**: host-only tests of touch arbitration logic.
- **Manual tests**: a stage, Cooking Camp and rune use with touch only.
- **Completion**: every game action reachable by touch.
- **Model**: Sonnet 5.5, high effort.

### 11: Android launcher

- **Objective**: the MVP launcher flow on a phone, sharing models with the desktop launcher.
- **Preceding**: 07, 09.
- **Expected changes**: Android presentation for install, play, settings, saves import and export, online sign-in;
  settings that do not apply on Android shown as such.
- **Reusable**: launcher models (`save_page_model`, `online_view`, settings); TRG UI if it suits touch, decided in
  this phase.
- **Risks**: duplicating desktop logic in Java or Kotlin, which this phase must avoid.
- **Minimal validation**: model tests already in the desktop suites.
- **Manual tests**: the full flow on the device.
- **Completion**: a player can install, configure and play without ADB.
- **Model**: Sonnet 5.5, high effort.

### 12: Cross-platform online validation

- **Objective**: Android and PC players in the same rooms with the same rules.
- **Preceding**: 09.
- **Expected changes**: platform name; CA store; multicast lock for UPnP; any fixes found by tests.
- **Reusable**: the whole online client; see [ANDROID_ONLINE.md](ANDROID_ONLINE.md).
- **Risks**: carrier-grade NAT; address changes; divergence between architectures.
- **Minimal validation**: host-only tests for the platform name and CA loading.
- **Manual tests**: the test list in [ANDROID_ONLINE.md](ANDROID_ONLINE.md).
- **Completion**: mixed rooms complete stages on Wi-Fi and mobile data; integrity rules identical.
- **Model**: Opus 5.5, high effort.

### 13: Performance

- **Objective**: meet frame-rate, stutter and battery targets set from phase 09 measurements.
- **Preceding**: 09.
- **Expected changes**: code-cache tuning; FEX configuration (memory-ordering options); render defaults; if needed, a
  design for an independently implemented hybrid AOT backend with hook slots generated from the per-build site tables.
- **Reusable**: FEX's frontend IR as the AOT input (MIT); the AOT concepts documented in
  [ANDROID_REFERENCES.md](ANDROID_REFERENCES.md), implemented independently.
- **Risks**: AOT is a large project; per-build artifacts for eight builds.
- **Minimal validation**: before and after measurements on the same device and scene.
- **Manual tests**: the measurement scenes.
- **Completion**: targets met, or a documented decision with numbers.
- **Model**: Opus 5.5, max effort for AOT design; high for tuning.

### 14: All builds, parity, packaging, release

- **Objective**: the v2.0.0 Android build, covering the eight supported game builds, packaged and documented.
- **Preceding**: all MVP phases.
- **Expected changes**: the Android column of the parity contract; per-build validation; signed APK; notices; README
  and user documentation for Android.
- **Reusable**: the release review process used for desktop releases.
- **Risks**: builds that use signature search behaving differently under translation (they should not: hooks are
  build data, not host data); untested GPUs.
- **Minimal validation**: the parity contract and release checklist.
- **Manual tests**: each build boots and plays a stage on the device.
- **Completion**: every build validated or its Android status documented as a limitation with approval.
- **Model**: Opus 5.5, high effort.

## Open questions

1. The test device's model, SoC, GPU, Android version, page size and address-space width (phase 02).
2. Distribution channel: sideloaded APK, Google Play, or both.
3. Whether to adapt uncharted-android's GPL-2.0-or-later guest-CPU code (with its MIT attribution) or write the
   interface independently.
4. The OpenSSL (Apache-2.0) license position for a bundled Android library, as for the Linux AppImage.
5. How Mali is supported if the test device has a Mali GPU.
6. What to do on a 39-bit address-space kernel or a 16 KiB-page kernel.
7. Whether the game's online synchronisation tolerates cross-architecture floating-point differences.
