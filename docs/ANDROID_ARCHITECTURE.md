# Android architecture

This document describes the current architecture as it affects an ARM64 Android port, classifies every relevant
component by portability, and proposes the layering that keeps Windows, Linux and Android in one tree. CPU
translation details are in [ANDROID_ARM64.md](ANDROID_ARM64.md); the boot pipeline is in [BOOTSTRAP.md](BOOTSTRAP.md).

## Current execution model (confirmed)

```mermaid
flowchart LR
  PKG[PS4 package] -->|launcher: pkg_extract, game_install| Files[Installed game files]
  Files -->|launcher/boot_image.cpp| Boot[boot.bin DCPBOOT1 image]
  Boot -->|src/loader.c| Image[Guest image mapped in the PS4 user range]
  Image -->|x86-64 code runs directly on the host CPU| CPU[(x86-64 CPU)]
  Image -->|imports bound to host functions| Runtime[src/runtime_*.c PS4 library replacements]
  Image -->|jmp rel32 hooks| Stubs[x86 hook stubs] --> Handlers[Feature handlers in src/]
  Runtime --> GPU[gpu/ shadPS4-derived Vulkan video core]
  Runtime --> SDL[SDL3 window, input, audio]
```

- The game's x86-64 executable and its linked modules (`libc.prx`, `libSceFios2.prx`, `libSceNpToolkit2.prx`) are
  combined into one image and mapped at their PS4 addresses inside a reserved PS4 user range
  (`USER_MIN` 0x10_0000_0000 to `USER_MAX` 0xFC_0000_0000, `src/runtime_memory.c`).
- Imports are resolved to host functions declared with the SysV x86-64 calling convention (the `ABI` macro in
  `src/runtime.h`); the loader writes their addresses into the image's relocations. Unresolved imports get generated
  32-byte x86 trap stubs that call `unresolved` in `src/loader.c`.
- Feature hooks (`src/guest_hook.c`) overwrite 5 to 16 bytes at verified sites with `jmp rel32` to x86 stubs placed
  after the image. A stub saves the general registers, flags and `xmm0` to `xmm7` into a `GuestRegs` block, calls the
  host handler with `mov rax, imm64; call rax`, then runs the displaced instructions (or skips them) and jumps back.
  About thirty hook installers in `main` of `src/loader.c` share one stub area.
- Guest TLS uses `gs`: the boot-image builder rewrites `mov rax, fs:[0]` to `gs:[0]`; Linux sets the base with
  `arch_prctl(ARCH_SET_GS)`, Windows uses a TEB TLS slot (`src/runtime_thread.c`, `attach`).
- The runtime calls guest code directly in several places (module initialisers, the entry point through
  `enter_on_stack`, fiber entry points, thread entry points, guest callbacks), always as native x86-64 calls.
- Faults are handled by host signal handlers that read and write x86 registers in `ucontext_t`: GPU page tracking
  (`dcpgpu_handle_fault`), recoverable runtime probes, `SIGILL` emulation of BMI1 and MOVBE
  (`src/isa_emulate.c`), and watchdog dumps.
- The build refuses any target other than Windows x64 and Linux x86-64 (`CMakeLists.txt`), and `src/loader.c` stops
  with `#error` unless compiled for x86-64.

## Portability inventory

Classes: **A** portable as is; **B** minor adaptation; **C** needs an architecture-specific implementation; **D** needs
substantial redesign; **E** needs device evidence before a design can be fixed. Classification is by static
inspection; nothing was compiled for ARM64.

### A: portable as is

| Area | Files | Notes |
|---|---|---|
| Feature handler logic | `src/advanced_camera.c`, `src/ai_cooking*.c`, `src/boss_battle*.c`, `src/combat_hooks.cpp` (handlers), `src/default_message_hook.c`, `src/endgame_unlocks.c`, `src/gallery_unlock.c`, `src/kraken_fix.c`, `src/party_pass_guard.c`, `src/skip_intro.c`, `src/voice_hooks.c` and the other hook handlers | Handlers read and write a `GuestRegs` block and guest memory. They do not depend on the host CPU as long as guest memory is mapped at the same addresses in the host (true for the native backend and for an in-process FEX backend). |
| Per-build data | `launcher/game_profile.cpp`, `src/feature_sites.h`, per-feature site tables | Guest addresses and fingerprints are properties of the game build, not of the host. |
| PS4 service replacements without architecture code | `src/runtime_eventflag.c`, `src/runtime_sema.c`, `src/runtime_mutex.c`, `src/runtime_rwlock.c`, `src/runtime_rtc.c`, `src/runtime_time.c`, `src/runtime_content.c`, `src/runtime_services.c`, `src/runtime_pad.c` (logic) | POSIX threads and clocks; Bionic provides them. |
| Online protocol and session logic | `src/net/` except the socket and TLS layer, `src/comms_session.cpp`, `src/appearance_session.cpp`, `src/boss_battle_online.c`, `src/early_story_session.c` | Same protocol on every platform; see [ANDROID_ONLINE.md](ANDROID_ONLINE.md). |
| Launcher page models | `launcher/save_page_model*`, `launcher/leaderboard_model*`, `launcher/inventory_model*`, `launcher/editor_model*`, `launcher/online_view*` | UI-independent models that an Android frontend can reuse. |
| Package format and crypto | `launcher/pkg_extract.cpp` (format and decryption), `launcher/crypto.h` (OpenSSL backend on non-Windows) | The file access layer is B (see below). |
| Crash call-site decoding | `src/call_site.c` | Decodes guest x86 bytes, which stay x86 on every host. |
| Video core, most of it | `gpu/shadps4/video_core/`, `gpu/shadps4/shader_recompiler/` (except one pass), `gpu/shim/` (except fault handling) | Vulkan and C++20; already compiled for two operating systems. |

### B: minor adaptation

| Area | Files and functions | Change |
|---|---|---|
| Build gate | `CMakeLists.txt` | Accept `ANDROID` with `CMAKE_SYSTEM_PROCESSOR` aarch64; Android code is position-independent (no non-PIE link), no `-no-pie`, no Windows link options. |
| Platform name | `src/net/online_version.cpp`, `platform_name` | Return `Android` on Android. The Worker already knows the name. |
| TLS trust store | `src/net/websocket_posix.cpp` (`SSL_CTX_set_default_verify_paths` plus the `system_ca_bundle` search) | Android keeps CA certificates as individual files (`/system/etc/security/cacerts`, and an updatable APEX location on newer releases); load them as a directory or ship a pinned bundle. |
| Logging | `src/runtime_log.c`, `src/runtime_log_posix.c` | Also mirror to logcat; log files in app-specific storage. |
| File overlay and saves | `src/runtime_file.c`, `src/runtime_savedata.c` | Root paths come from the Android app directories instead of the executable's folder. Formats unchanged. |
| Installation transfer | `launcher/game_install.cpp`, `TransferFile` | Already falls back from `create_hard_link` to copying on POSIX. Whether SELinux allows hard links in app storage is E. |
| Package input | `launcher/pkg_extract.cpp`, `Package::Open` (opens a `std::ifstream` by path) | Accept a file descriptor from the Storage Access Framework; see [ANDROID_STORAGE.md](ANDROID_STORAGE.md). |
| Time base helpers in the video core | `gpu/shadps4/common/rdtsc.h`, `native_clock.cpp`, `spin_lock.cpp`, `arch.h`, `assert.cpp` | Already have ARM64 branches; verify they build with the NDK. |
| Window and surface | SDL3 usage in `src/` and `launcher/` | SDL3 creates the Android surface; lifecycle events (pause, resume, surface loss) need handling. |
| Discord presence | `src/discord_presence.cpp` | Desktop IPC only. Reported as unavailable on Android, not silently hidden. |

### C: architecture-specific implementation

| Area | Files and functions | Why | Proposed ARM64 implementation |
|---|---|---|---|
| Loader gate and x86 emission | `src/loader.c`: the `#error`, import trap generation in `main`, `unresolved` (uses `__builtin_return_address`), `enter_on_stack` | Emits and executes x86 machine code natively | Trap stubs stay x86 (they run as guest code); their handler call becomes a host-call veneer. Entry goes through `guest_call_on_stack`. |
| Host-to-guest calls | Direct `(ABI *)` calls in `src/loader.c`, `src/runtime.c`, `src/runtime_fiber.c`, `src/runtime_thread.c`, `src/runtime_kernel.c`, `src/runtime_font.c`, `src/network_access.c`, `src/appearance_hooks.c`, `src/boss_battle_hook.c`, `src/hp_override_hooks.c`, `src/character_highlight.cpp`, `src/cheat_hooks.cpp` | A native call into guest code is impossible on ARM64 | Route every call through `guest_call` (native backend: a direct call; FEX backend: run the guest function in the JIT). |
| Guest-to-host calls | 391 `ABI` exports bound into the image; hook stub handler calls in `src/guest_hook.c` | Guest code cannot call ARM64 functions directly | A per-function x86 veneer that traps into the translator, which calls the host function with the arguments converted from SysV x86-64 to AAPCS64. |
| Guest TLS base | `src/runtime_thread.c`, `attach` and the `arch_prctl(ARCH_SET_GS)` call | Sets a host CPU register | `guest_set_gs_base` sets the translated thread's GS base. |
| Fibers | `src/runtime_fiber.c`: `dcp_fiber_switch` and `dcp_fiber_start` (x86 assembly) on Linux | Switches host x86 registers | Switch guest contexts inside the translator (get and set of the guest register file). |
| x86 ISA compatibility | `src/isa_emulate.c` (`isa_emulate`, `isa_emulate_movbe`, `isa_host_features`), `src/lzcnt_compat.c` | Compensates for x86 hosts that lack BMI1, MOVBE or LZCNT | Not used on ARM64: the translator implements those instructions (confirmed in FEX's CPUID and decoder sources). |
| Time stamp counter | `src/runtime_kernel.c`: `read_tsc`, `tsc_frequency` (`__rdtsc` calibrated against `CLOCK_MONOTONIC`) | Reads an x86 counter; guest code also executes `rdtsc` itself | Use the same counter the translator returns for guest `rdtsc` (the ARM64 virtual counter, scaled the same way), so host and guest agree. |
| Signal context decoding | `src/loader.c` `fault`, `gpu/shim/dcpgpu.cpp` (`dcpgpu_handle_fault`), `gpu/shim/core/signals.h`, `gpu/shadps4/common/signal_context.cpp` (has an ARM64 branch, not yet built) | Reads x86 registers and the page-fault error code | ARM64 `ucontext` (PC, and the write flag from the ESR record). Faults raised inside translated code must be coordinated with the translator's own handler. |
| Shader-resource-table pass | `gpu/shadps4/shader_recompiler/ir/passes/flatten_extended_userdata_pass.cpp` | Uses an Xbyak x86 JIT on x86 | Elsewhere the interpreter in `srt_program.h` (not yet built or run on a device). |
| Small x86 intrinsics | `gpu/shadps4/common/uint128.h`, `aes.h`, `va_ctx.h`, `video_core/renderer_vulkan/vk_draw_pipe.h`, `vk_bind_helper.h` | x86 intrinsics or inline assembly | Portable or NEON versions. |

### D: substantial redesign

| Area | Current design | Why it must change |
|---|---|---|
| CPU execution | Guest code runs natively | A translation backend is required (see [ANDROID_ARM64.md](ANDROID_ARM64.md)). |
| Host objects handed to the guest | The guest stores pointers in 40-bit fields; Linux links non-PIE and sets `mallopt(M_ARENA_MAX, 1)` and `M_MMAP_THRESHOLD` so host heap objects stay below 1 TiB | Android code is a position-independent shared library and Bionic's allocator places memory freely. Every host object the guest can see must come from a low allocator (`runtime_low_map`) or be proven never to reach a 40-bit field. |
| Crash and hang diagnostics | `SIGUSR2` and `SIGALRM` watchdog dumps walk the guest `rbp` chain from the host `ucontext` | Under translation the guest registers live in the translator's state, not in the host context. Diagnostics must ask the backend for guest state. |
| Launcher | SDL3 2D renderer with the TRG immediate-mode UI, desktop file dialogs, desktop paths, a separate game process for the Vulkan overlay option on Windows | Android needs touch-first navigation, Storage Access Framework import, app lifecycle handling and a single process. |
| Updater | Downloads and replaces desktop release archives | Not applicable on Android: updates arrive as signed APKs. |
| Touch and virtual controller | Desktop touch modes for touchscreens and the Steam Deck | Phones need an on-screen controller and touch mappings; see [ANDROID_INPUT.md](ANDROID_INPUT.md). |

### E: needs device evidence

| Question | Why it matters | How to answer |
|---|---|---|
| Kernel page size (4 KiB or 16 KiB) | FEX requires 4 KiB pages | `adb shell getconf PAGE_SIZE` ([ANDROID_TESTING.md](ANDROID_TESTING.md)) |
| Usable user virtual-address width | The PS4 user range reaches 0xFC_0000_0000, which needs at least 40 bits; a 39-bit kernel (512 GiB) cannot map it | A VA probe; kernel config inspection |
| Memory budget | The runtime reserves a 5056 MiB direct pool plus a 1 GiB flexible span (`src/runtime_memory.c`), backed by `memfd` | `/proc/meminfo`, low-memory-killer behaviour under load |
| GPU driver capabilities | The video core needs specific Vulkan features (see [GRAPHICS.md](GRAPHICS.md), "Vulkan compatibility") | `vulkaninfo`-equivalent dump on the device ([ANDROID_VULKAN.md](ANDROID_VULKAN.md)) |
| Translator performance | Whether the FEX JIT reaches a playable frame rate on the device | Phase 07 measurements ([ANDROID_ROADMAP.md](ANDROID_ROADMAP.md)) |
| SELinux behaviour | Hard links and memory mappings in app storage | Device tests in a disposable app directory |

## Target layering (proposed)

```mermaid
flowchart TB
  subgraph Frontends
    DL[Desktop launcher<br/>SDL3 + TRG UI]
    AL[Android shell<br/>Activity, SAF, lifecycle]
  end
  subgraph Shared
    Models[Launcher models<br/>install, saves, settings, online, leaderboards]
    Install[Install pipeline<br/>pkg_extract, game_install, boot_image]
    Runtime[Runtime<br/>PS4 library replacements, memory, threads, files, saves, online]
    Features[Feature hooks and handlers<br/>per-build site tables]
    Video[Video core<br/>shadPS4-derived Vulkan]
  end
  subgraph CPU[Guest CPU backends]
    Native[native<br/>x86-64 Windows and Linux]
    FEX[FEX JIT<br/>ARM64 Android]
    AOT[AOT units plus FEX fallback<br/>ARM64, later]
  end
  subgraph Platform[Platform services]
    Win[Windows]
    Lin[Linux]
    And[Android: Bionic, NDK, SDL3 Android]
  end
  DL --> Models
  AL --> Models
  Models --> Install
  Install --> Runtime
  Runtime --> Features
  Runtime --> Video
  Runtime --> CPU
  Features --> CPU
  CPU --> Platform
  Video --> Platform
  Runtime --> Platform
```

Rules for the layering:

1. **One runtime, one feature set.** Android compiles the same `src/`, `gpu/` and `launcher/` sources. Platform
   differences live behind small interfaces (guest CPU, storage roots, trust store, logging sink, platform name).
2. **The guest-CPU interface is the only place that knows how guest code executes.** The native backend keeps the
   current behaviour bit for bit on Windows and Linux; a desktop regression here is a release blocker.
3. **Hooks are guest code.** Hook stubs remain x86 and are patched into the guest image on every platform; only the
   step that enters host code changes per backend. Site tables and fingerprints stay shared.
4. **Per-build data stays shared.** No Android-only copies of addresses, fingerprints or tables.
5. **The Android shell is thin.** Java or Kotlin code handles what only the Android framework can do (activity
   lifecycle, document picker, permissions, notifications); everything else is native and shared.

## Process model on Android (proposed)

```mermaid
sequenceDiagram
  participant A as Activity (SDLActivity or GameActivity)
  participant N as Native main (shared C/C++)
  participant L as Launcher mode
  participant G as Game mode
  A->>N: load libdcp.so, start SDL main
  N->>L: show launcher (install, saves, settings)
  L->>N: user starts the game
  N->>G: prepare image, start guest CPU backend
  A-->>G: pause, resume, surface lost or recreated
  G->>N: exit or crash report
```

One app process runs both the launcher and the game, as uncharted-android does. Starting the game as a separate
executable (the Bloodborne-Android model) would force `targetSdkVersion` 28, because Android 10 and later forbid
executing files from writable app storage for apps targeting API 29 or higher; that conflicts with Google Play's
target-API requirement (see [ANDROID_BUILD.md](ANDROID_BUILD.md)). Whether the desktop restart-on-settings-change
behaviour maps to an in-process restart or an activity recreation is decided in phase 10.

## Phase 02 package (implemented, not built)

```mermaid
flowchart TB
  UI[DevLauncherActivity<br/>VulkanSmokeActivity, GameImporter] -->|JNI: NativeBridge| J[jni_bridge.cpp]
  J --> LOG[dcp_android_log<br/>logcat + files/logs]
  J --> DEV[device_probe<br/>CPU, memory, pages, VA probes]
  J --> VK[vulkan_probe / vulkan_smoke<br/>dlopen libvulkan.so]
  J --> GAME[game_import<br/>boot image and eboot check, boot stub]
  J --> ST[guest_selftest.c]
  ST --> GC[guest_cpu.h]
  GC --> FEX[guest_cpu_fex.cpp + FEXCore]
  GC --> NONE[guest_cpu_none.c]
  VK --> COMPAT[gpu/shim/dcp_vulkan_compat.h]
  GAME --> PROF[launcher/game_profile.cpp]
```

- **Process model**: one app process; `libdcp_android.so` is loaded by `NativeBridge` (a load failure is shown, not
  thrown). No executable is started from writable storage.
- **Lifecycle**: probes, the self-test, import and export run on a single background executor (the self-test on its
  own 8 MiB thread, since guest state is per host thread); results return to the UI thread. The smoke test's render
  thread starts in `surfaceCreated` and is joined in `surfaceDestroyed`, so backgrounding the app stops it.
- **Orientation**: the launcher is `fullUser` and keeps its Activity across rotations (`configChanges`), so the surface
  is only resized; the game and the smoke test are `sensorLandscape`.
- **Faults**: `jni_bridge.cpp` installs `SIGSEGV`, `SIGBUS`, `SIGILL`, `SIGFPE`, `SIGABRT` and `SIGTRAP` handlers that
  give the guest CPU backend the first look (FEX's unaligned-atomic fix-up), log the signal, address and `pc` with
  async-signal-safe writes, then chain to the previous handler (ART's, through libsigchain).
