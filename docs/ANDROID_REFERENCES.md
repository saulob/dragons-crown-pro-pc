# Android references

Inspected on 2026-12-05 for phase AND-01. Every project below was read at the recorded commit (shallow, read-only
clones outside the repository, or the GitHub API). Nothing was copied into this repository, vendored, built or run.
"Read" means the named files were opened and read; claims about anything else are marked.

See [REFERENCES.md](REFERENCES.md) for the desktop base and the video-core lineage this project shares with the
projects below.

## Reuse classes

| Class | Meaning |
|---|---|
| **Direct** | License-compatible with this project (GPL-2.0-or-later) and close enough to adapt. Reuse keeps every notice and attribution. |
| **Conceptual** | The design may be studied; code is not copied (license, structure or quality reasons). |
| **Permission** | Code could be useful but its license or terms do not allow reuse here without the author's permission or a license change. |
| **Independent** | Must be implemented in this project. |

Public visibility on GitHub is not a license. Each project's license file, notices and bundled components were read
individually.

## Summary table

| Project | Commit (date) | License | Execution model | GPU | Reuse |
|---|---|---|---|---|---|
| FEX-Emu/FEX | `c917b6dd` (2026-12-05), release FEX-2612 (2026-12-04) | MIT | x86/x86-64 JIT to ARM64 | n/a | Direct (as a dependency) |
| NecroArchive/uncharted-android | `aa151a51` (2026-11-23); upstream release v0.3.8 (2026-11-24) | GPL-2.0-or-later, with an MIT-attributed CPU interface | FEXCore in-process JIT | Adreno via Turnip | Direct for the guest-CPU boundary and SRT interpreter; conceptual for the rest |
| eladharels/uncharted_android | `d77e6c19` (2026-10-24) | GPL-2.0-or-later | FEX JIT in a separate CPU library | Adreno via Turnip | Direct for the touch controller; conceptual for the Gradle launcher layout |
| ducvd89/Bloodborne-Android | `c1c479ad` (2026-12-04), app release android-2.4.0 | Code GPL-2.0-or-later; the app as a whole GPL-3.0-or-later | AOT-only since app 2.0.0 | Adreno 6xx to 8xx via Turnip | Conceptual; specific GPL-2.0-or-later files direct |
| ducvd89/Bloodborne-android-rebuild-tool | `6ebb33b0` (2026-10-29) | GPL-3.0-or-later plus additional terms | Offline AOT translator | n/a | Conceptual only |
| shadps4-emu/shadPS4 | `9c7b7382` (main, 2026-12-05), release v.0.21.0 | GPL-2.0-or-later | Native x86-64 only | Vulkan | Direct (already the video-core base) |
| libsdl-org/SDL | release-3.4.22 (2026-12-01) | Zlib | n/a | n/a | Direct (already a dependency) |
| Mesa (Turnip) | tag `mesa-26.3.1` (`fec8830e`) | MIT | n/a | Adreno | Prebuilt packages bundled in the APK; optional own build with `tools/build-turnip-android.sh` |
| TomerGamerTV/adreno-vulkan-drivers | release `drivers-2026-11-24-r2` | MIT output | n/a | Adreno | Binary package (Turnip Legacy), no code reused |
| faux123/turnip-faux123-driver, panvk-faux123-driver-ace | releases `v1.3.1`, `v2.0.0` | MIT | n/a | Adreno, Mali | Binary packages, no code reused |
| JimVulkan/mali-panvk | release `v1.6.0` | MIT | n/a | Mali | Binary package, no code reused |
| zenithblue-oss/panvk-kbase-android | release `panvk-kbase-v26.3.1` | MIT | n/a | Mali | Binary package, no code reused |
| v3kt0r-87/Mesa-Turnip-Builder | release `29_nov_2026` (script at `589d55c5`) | GPL-3.0 (scripts); output is Mesa | n/a | Adreno | Binary package only, no code reused |
| bylaws/libadrenotools | `8fae8ce2` (2024-09-10, HEAD), linkernsbypass `aa397589` | BSD-2-Clause | n/a | Adreno, Mali | Direct: linked, hooks packaged (AND-13) |
| RedVorteX-TV/Uncharted-arm | `3465e9ff` (2026-11-16) | GPL-2.0 | Linux ARM64 desktop (Snapdragon X), not Android | Adreno via Mesa on Linux | Inspected for Adreno A830 Mesa patches; no Android driver loading to reuse |
| unicorn-engine/unicorn | 2.1.4 | GPL-2.0 | Emulator (QEMU-based) | n/a | Test tooling only, never shipped |
| Android NDK, Android developer documentation | NDK r30 LTS (30.0.16248370) | n/a | n/a | n/a | Specification |

## FEX-Emu/FEX

- **URL**: https://github.com/FEX-Emu/FEX, branch `main`, commit `c917b6dd248d4f8e42e61b861c77adaea2db51f9`
  (2026-12-05). Latest release FEX-2612 (2026-12-04). Active.
- **Architectures**: guest x86 and x86-64; host ARM64.
- **Execution model**: dynamic binary translation (JIT) with an IR, optional code cache. Usually runs as a Linux
  userspace loader; FEXCore is the embeddable core library.
- **Confirmed in source**:
  - Page size is fixed at 4 KiB: `FEX_PAGE_SIZE = 4096`, documented as "FEX assumes an operating page size of 4096". A
    16 KiB-page Android kernel is therefore not supported by FEX as it stands.
  - Host virtual-address width is probed (`GetHostVABits`); hosts below 48 bits are handled, although some code-cache
    relocations assume 48-bit pointers.
  - On ARM64 hosts, `Source/Common/HostFeatures.cpp` sets `SupportsAVXInst = true` unconditionally. Without 256-bit SVE,
    256-bit AVX operations are split into 128-bit halves (`FEXCore/Source/Interface/Core/OpcodeDispatcher/AVX_128.cpp`).
  - `FEXCore/Source/Interface/Core/CPUID.cpp` reports MOVBE, ABM (LZCNT), POPCNT and RDTSC unconditionally, and BMI1,
    AVX2, FMA3 and F16C when AVX is enabled. Invariant TSC is reported; the TSC frequency is the host counter
    frequency shifted by `TSCScale`.
- **Android integration**: none upstream. Android builds need patches (see uncharted-android below).
- **License**: MIT. Bundled third-party code under `External/` has its own licenses, which are listed per component
  in uncharted-android's `android/LICENSES.md`; they would need the same per-component review before shipping.
- **Reuse**: **direct**, as a pinned dependency built from source. Proposed as the first ARM64 CPU backend.
- **Limitations**: 4 KiB pages; JIT needs writable then executable memory (allowed for an app's own anonymous memory
  on Android, untested on the test device); code-cache memory and warm-up time on a phone are not yet measured.

## NecroArchive/uncharted-android

- **URL**: https://github.com/NecroArchive/uncharted-android, branch `main`, commit
  `aa151a51852be858e0a66e18a8c67c814c56fa97` (2026-11-23). A fork of revvv991/uncharted-android; the fork has no
  releases, upstream released v0.3.8 on 2026-11-24. Active.
- **Base**: an Android port of a PS4 game from the same lineage as this project (loader, `runtime_*.c`, shadPS4-derived
  video core). That shared structure is why its CPU boundary maps onto this project.
- **Execution model**: FEXCore embedded **in the app process**. Guest code runs through the FEX JIT; host runtime
  functions are reached through guest-side veneers.
- **Files read**:
  - `src/guest_cpu.h`: the backend interface: `guest_cpu_init`, `guest_host_function`, `guest_call`,
    `guest_call_on_stack`, `guest_set_gs_base`, `guest_set_stack`, `guest_cpu_signal`, `guest_cpu_code_cache`, and
    context get/set for fibers.
  - `src/guest_cpu_fex.cpp`: the FEX backend. Host functions are exposed to guest code as a small x86 veneer
    (`mov r10,rcx; mov eax,<id>; syscall; ret`); the FEX syscall handler converts the SysV x86-64 arguments to AAPCS64
    and calls the host function through an ARM64 assembly thunk. The guest executable range is reported as the whole
    address space ("self-modifying code is not expected"). The code cache is roughly 130 MB, guarded against corrupt
    caches, and requires 4 KiB pages and `MREMAP_DONTUNMAP` (Linux 5.7 or later).
  - `src/guest_cpu_native.c`: the x86-64 host backend, a thin pass-through.
  - `gpu/shadps4/shader_recompiler/ir/passes/srt_interp.cpp`: an interpreter that replaces the Xbyak x86 JIT used by
    the shader-resource-table pass on non-x86 hosts.
  - `android/scripts/port-arm64/patches/fex-0001-android.patch` to `fex-0004-...`: FEX patches for an Android build,
    `pause` as `wfe`, optional smoke tests, and code-cache padding.
  - `android/scripts/g2/vaprobe.c`: a probe for the usable virtual-address range on a device.
  - `android/LICENSES.md`: per-component licenses (FEX MIT and its bundled libraries, Mesa MIT, libadrenotools
    BSD-2-Clause, SDL3 Zlib, FFmpeg LGPL, libc++ Apache-2.0 with LLVM exception, Xbyak BSD-3-Clause, Zydis MIT, Boost
    BSL-1.0).
- **Android integration**: build scripts using `aapt2` and `d8` directly (no Gradle), build-tools 35.0.1, platform 35,
  NDK r30, built under WSL2 Ubuntu 24.04, `zipalign -P 16`. `minSdkVersion` 33, `targetSdkVersion` 35. Uses
  `MANAGE_EXTERNAL_STORAGE`.
- **Requirements stated by the project**: Android 13 or later, Adreno GPU only, 4 KiB-page kernel, 8 GB of RAM.
- **GPU**: Mesa Turnip loaded through libadrenotools, plus KGSL-related patches.
- **Other material**: AOT research directories (remill, a PS4 lifter, a pilot) that are not part of the shipped build.
- **License**: GPL-2.0-or-later. The `guest_cpu.h` header credits its design as "Modeled on Bachata S4's ... (MIT,
  github.com/zenithblue-oss/shadps4-arm64)". Reusing that interface keeps that attribution in the file header.
- **Reuse**:
  - **Direct**: the guest-CPU interface shape, the FEX backend structure (syscall-veneer host calls, SysV-to-AAPCS64
    marshalling, GS base, stacks, signal forwarding, code cache), and the SRT interpreter. Each needs adaptation to
    this runtime's function names and hook system; it is not drop-in.
  - **Conceptual**: the non-Gradle packaging scripts (this project prefers a Gradle module; see
    [ANDROID_BUILD.md](ANDROID_BUILD.md)), the storage model (`MANAGE_EXTERNAL_STORAGE` is restricted on Google Play;
    see [ANDROID_STORAGE.md](ANDROID_STORAGE.md)).

## eladharels/uncharted_android

- **URL**: https://github.com/eladharels/uncharted_android, branch `main`, commit
  `d77e6c190489373b8c0b566f03c8060cd701a67a` (2026-10-24).
- **Execution model**: a Bloodborne-style `guest_cpu.h` boundary in a separate CPU library (FEX JIT).
- **Android integration**: a Kotlin and Jetpack Compose launcher built with Gradle (`android-launcher/`): AGP 9.3.3,
  Kotlin 2.2.10, compileSdk 37, minSdk 28, targetSdk 28 (described as a hard runtime constraint, because the game is
  started as a separate executable), sideloaded, NDK 29.0.14206865, CMake 3.22.1, `useLegacyPackaging`.
- **GPU**: Adreno via Turnip only.
- **License**: GPL version 2 or later (README and source headers; LICENSE is the GPL 2 text); third-party notices in
  `android-launcher/app/src/main/assets/THIRD_PARTY_LICENSES.txt`.
- **Reuse**: **direct** for the touch controller (AND-15): `game/TouchControllerOverlay.java`, the overlay keys of
  `core/settings/GamePrefs.kt`, `PadBridge`'s separate virtual state and `tests/test_touch_overlay_size.py`, adapted
  as listed below. **Conceptual**: Gradle module layout and launcher packaging. The targetSdk 28 constraint is a consequence
  of its process model and does not apply to an in-process design.

## ducvd89/Bloodborne-Android

- **URL**: https://github.com/ducvd89/Bloodborne-Android, branch `master`, commit
  `c1c479ad6f59d425932441507e18cefb2921a71d` (2026-12-04), app release android-2.4.0. A fork of
  deadinside28/bloodborne_pc, the root of this project's code lineage.
- **Execution model**: AOT-only since app version 2.0.0. The game's code is translated ahead of time into a native
  library (about 125 MB), built either on the phone (about 6 minutes on a Snapdragon 8 Gen 2, about 4 GB of RAM and
  1 GB of storage, as documented by the project) or on a PC. The project moved away from FEX because of CPU time,
  battery use and stutter (its own account; not measured here).
- **Files read**: `cpu/guest_cpu_aot.cpp`, `cpu/guest_cpu_aot_hooks.inc`, `cpu/guest_cpu_native.cpp`,
  `cpu/guest_state.h`, `cpu/guest_cpu_cpuid.h` (CPUID model ported from FEX, MIT), `cpu/host_call_arm64.S`,
  `tools/android/frontend/AndroidManifest.xml`, `README.md` licensing section.
- **Android integration**: the game runs as a separate process started through `/system/bin/sh` and a launcher script,
  which requires minSdk and targetSdk 28, `requestLegacyExternalStorage` and extracted native libraries.
- **GPU**: Adreno 6xx, 7xx and 8xx through a Turnip build; the stock Adreno driver gives a black screen; Mali is not
  supported (PanVK experiments only). Android 9 or later.
- **License**: code GPL-2.0-or-later; the README states that its online module includes GPL-3.0-or-later code, "so
  the app as a whole is distributed under GPL-3.0-or-later".
- **Reuse**:
  - **Conceptual**: AOT runtime structure (guest-state layout, dispatch, host-call thunk), hook handling under AOT,
    the separate-process model (not recommended here; see [ANDROID_ARM64.md](ANDROID_ARM64.md)).
  - **Direct only file by file**: files that are GPL-2.0-or-later and contain no GPL-3.0-only or GPL-3.0-or-later
    code may be adapted with attribution. Anything from the GPL-3.0-or-later online module is **permission**-class:
    including it would change this project's distribution license.

## ducvd89/Bloodborne-android-rebuild-tool

- **URL**: https://github.com/ducvd89/Bloodborne-android-rebuild-tool, branch `main`, commit
  `6ebb33b0c729a3942fddaa03965360c699d7d900` (2026-10-29).
- **What it is**: the offline AOT translator for the app above. Files read: `README.md`, `ADDITIONAL_TERMS.md`,
  `arm64/README-ANDROID.md`, `docs/RECOMP_ABI.md`, `docs/RECOMP_HOOKS.md`, `docs/STATIC_RECOMPILE_PLAN.md`,
  `docs/NATIVE_CPU.md`, `helpers/bbr_x87.c`.
- **Design (as documented and read)**: FEX's frontend IR (FEX 2609.1 as a submodule) is lowered to LLVM per multiblock;
  guest state uses FEX's CPU-state layout; a unit table and a dispatcher map guest addresses to native units; text is
  never patched at runtime (SELinux forbids `execmod`), so hook slots are compiled in at catalogued sites; misses are
  logged and either fall back to FEX or fail in a strict AOT-only mode; x87 is implemented with SoftFloat; the image is
  mapped at a fixed low address; an ABI version number guards compatibility.
- **License**: GPL-3.0-or-later plus additional terms under section 7 (attribution and an About notice, marking of
  modified versions, no use of the project's name or branding).
- **Reuse**: **conceptual only**. Its code cannot be incorporated into a GPL-2.0-or-later project without making the
  combined work GPL-3.0-or-later and accepting the additional terms. A future AOT backend for this project must be an
  independent implementation.

## shadps4-emu/shadPS4

- **URL**: https://github.com/shadps4-emu/shadPS4, `main` at `9c7b7382` (2026-12-05), release v.0.21.0. This
  project vendors video-core parts from commit `b4e7ae7` (see `gpu/VENDOR.txt`).
- **Architectures**: native x86-64 only. On Apple Silicon it runs under Rosetta 2. The non-x86 TLS path is a stub
  intended for a future translator.
- **Relevant to Android**: the vendored `gpu/shadps4/common/arch.h`, `rdtsc.h`, `spin_lock.cpp` and `assert.cpp`
  already have ARM64 branches; `signal_context.cpp` has an ARM64 branch for macOS but not for Linux or Android; the
  shader recompiler's `flatten_extended_userdata_pass.cpp` uses Xbyak and has no non-x86 path.
- **License**: GPL-2.0-or-later. **Reuse**: direct (already the base).

## Supporting references

- **SDL3** (Zlib): already the window, input and audio layer. SDL3 supports Android through its Java `SDLActivity`
  and a native entry point; minimum Android API 21 (from SDL's Android documentation). Latest release at the time of
  writing: 3.4.22 (2026-12-01).
- **Mesa Turnip** (MIT) and **libadrenotools** v1.0 (BSD-2-Clause): an open Vulkan driver for Adreno and a loader that
  lets an app use a bundled driver without root. Turnip is for Adreno; libadrenotools also loads the bundled PanVK
  builds on Mali. See [ANDROID_VULKAN.md](ANDROID_VULKAN.md#drivers).
- **Unicorn** 2.1.4 (GPL-2.0): proposed for differential tests of the ARM64 translation path on a desktop host. It is
  not installed and was not run during AND-01; it is never shipped.
- **Android NDK and developer documentation**: page-size, target-API, storage and execution rules used in
  [ANDROID_BUILD.md](ANDROID_BUILD.md) and [ANDROID_STORAGE.md](ANDROID_STORAGE.md) come from the official pages
  (developer.android.com, source.android.com), read on 2026-12-05.

## The project's own repositories

The author's other PS4 ports from the same lineage were searched for Android or ARM64 code (`__ANDROID__`,
`arm64-v8a`, `__aarch64__`, `GameActivity`, `FEXCore`). None contains an Android port; the only ARM64 code is the same
vendored shadPS4 `arch.h` and `spin_lock.cpp` this project has. They offer nothing beyond this repository for the port.

A separate reference repository based on Dolphin (GPL-2.0-or-later) contains a complete Android app that builds the
**same top-level CMake tree** as its desktop builds through Gradle's `externalNativeBuild` (AGP 9.1.0, Gradle 9.4.1,
compileSdk and targetSdk 36, minSdk 24, NDK 29.0.14206865, CMake 3.22.1, ABIs `arm64-v8a` and `x86_64`,
`jniLibs.useLegacyPackaging`). Its storage layer opens Storage Access Framework documents as native file descriptors
(`ContentHandler.openFd` returning a detached descriptor). Both patterns are **conceptual** references for
[ANDROID_BUILD.md](ANDROID_BUILD.md) and [ANDROID_STORAGE.md](ANDROID_STORAGE.md).

The later Android port of God of War Sons of Sparta, by the same author, supplied the Windows PowerShell 5.1
`Invoke-BoundedProcess`, the StrictMode-safe FEX marker read and their regression tests in
`tests\android\android_package_tests.ps1`.

## License compatibility

This project is GPL-2.0-or-later (`LICENSE`, README "License" section, SPDX headers in sources).

| Component | License | Compatible as shipped code | Obligations |
|---|---|---|---|
| FEX, FEXCore | MIT | Yes | Keep copyright and permission notice; review each bundled `External/` component |
| uncharted-android code | GPL-2.0-or-later | Yes | Keep notices; keep the MIT attribution in the guest-CPU interface |
| shadPS4 | GPL-2.0-or-later | Yes | Already followed |
| Bloodborne-Android, GPL-2.0-or-later files | GPL-2.0-or-later | Yes, file by file | Keep notices; exclude GPL-3.0-or-later parts |
| Bloodborne-Android, GPL-3.0-or-later online module | GPL-3.0-or-later | Only by relicensing the combined work as GPL-3.0-or-later | Not proposed |
| Bloodborne-android-rebuild-tool | GPL-3.0-or-later plus section 7 terms | Same as above, plus additional terms | Not proposed; conceptual only |
| Mesa Turnip and PanVK packages | MIT (with BSD, Zlib, Apache-2.0, BSL-1.0 and GPL-2.0 syscall-note parts) | Yes (bundled runtime components) | Ship notices ([list](../android/THIRD_PARTY_NOTICES.md#bundled-vulkan-drivers)) |
| libadrenotools | BSD-2-Clause | Yes | Ship notice |
| SDL3 | Zlib | Yes | Already followed |
| Unicorn | GPL-2.0 | Yes for test tooling | Not shipped |
| libc++ (NDK) | Apache-2.0 with LLVM exception | Yes with the exception (GPL-2.0 alone is incompatible with Apache-2.0 without it) | Ship notice |

## Reuse in phase 02 (implemented)

What phase 02 actually took, and from where. Local Android references in the owner's reference folder were also read
for Gradle and toolchain patterns; the ones under GPL-3.0 were used as conceptual references only.

| Code in this repository | Source | How it was reused | License handling |
|---|---|---|---|
| `src/guest_cpu.h`, `src/guest_cpu_native.c` | uncharted-android `src/guest_cpu.h`, `src/guest_cpu_native.c` | Interface shape adapted and reduced; feature query, contained faults and invalidation added | GPL-2.0-or-later; uncharted-android and Bachata S4 (MIT) credited in the headers |
| `src/guest_cpu_fex.cpp` | uncharted-android `src/guest_cpu_fex.cpp` | Veneers, host-call thunk, syscall handler, thread setup, outermost and nested calls, unaligned-access fix-up, context access; traps contained instead of exiting | Same |
| `android/fex/patches/*.patch` | uncharted-android `android/scripts/port-arm64/patches/fex-0001` to `fex-0004` | Copied unchanged except one assistant-tool trailer line in 0003's message | MIT (FEX changes), authorship kept |
| FEX pin `f2b679f6` and build flags | uncharted-android's FEX build script | Same commit, submodules, NDK r30 and flags; `ANDROID_PLATFORM` 30 instead of 33, generic Armv8.0-A instead of `cortex-a78`, neutral data directory, prefix maps, toolchain-fingerprinted build directory | MIT |
| `android/native/vulkan_probe.cpp` feature query | this project's `vk_compat_device.cpp` `QueryDeviceInfo` | Ported from Vulkan-Hpp to the C API, same structure chain; verdict through `gpu/shim/dcp_vulkan_compat.h` | own code |
| `android/native/game_import.cpp` | this project's `src/loader.c` (boot header limits) and `launcher/game_files.cpp` (`BuildOfImageReport`) | Same rules re-expressed; `launcher/game_profile.cpp` and `src/net/crypto.cpp` compiled in unchanged | own code |
| `TouchLayout.java`, `TouchControllerOverlay.java` | eladharels/uncharted_android `game/TouchControllerOverlay.java` | Controls, layout, hit testing, pointer ownership, axes, D-pad, drawing and editor kept; logic split from the View for host tests; SHARE added; groups anchored to screen edges and cutouts; misses go to the game's touchpad; opacity and size | GPL-2.0-or-later; credited in the headers and notices |
| `TouchSettings.java` | the same project's `core/settings/GamePrefs.kt` | Same per-control layout keys and reset by prefix; a properties file instead of `SharedPreferences` | Same |
| Virtual pad merge (`pad_android_map.h`) | the same project's `PadBridge.virtual`; NecroArchive `src/runtime_pad.c` `merge_touch_pad` | JNI state instead of the pad file; `-1` for an untouched stick; held taps counted in game reads | GPL-2.0-or-later |
| Floating left stick, Auto/On/Off, opacity and size | NecroArchive/uncharted-android `gpu/shim/bbport_touchpad.cpp` | Behaviour only, in the Java View; its camera drag is not used | GPL-2.0-or-later |
| Touchpad touch | this project's `src/dcp_touchscreen.c`, `GameTouchArea` of `gpu/shim/window.cpp` | The module compiled in unchanged; the picture area read from the presenter in the same way | own code |
| `tools/build-android.ps1` | this project's `tools/build.ps1`, `tools/_common.ps1` | Same logging, numbering and error conventions | own code |
| Toolchain combination (AGP 8.7.3, Gradle 8.9, NDK 28.2, CMake 3.30.5, SDK 35) | a local GPL-3.0 Android port of another game | Version numbers only; no code | n/a |

Corrections after the first native compile of `src/guest_cpu_fex.cpp`: uncharted-android's `HLE::SyscallHandler`
subclass (read again from its real handler in `src/guest_cpu_fex.cpp` and from `android/scripts/pilot/fex_bench.cpp`)
implements `LookupExecutableFileSection`; the reference's loader returns the loaded image's file info and range for
addresses inside the image and `nullopt` elsewhere, and the bench returns `nullopt` always. This project returns
`nullopt` always for now (no code cache, code map or JIT naming is configured) and keeps the override as the place for a
future loader. The FEX sources read for the contract are `FEXCore/include/FEXCore/HLE/SyscallHandler.h`,
`FEXCore/Core/CodeCache.h`, `Core.cpp`, `Frontend.cpp` and `Source/Tools/LinuxEmulation/LinuxSyscalls/SyscallsSMCTracking.cpp`
at the pinned commit. License attribution is unchanged (GPL-2.0-or-later with the MIT credit; FEX is MIT).

Not reused: the separate-process JIT model, AOT translators, Turnip loading (implemented later, AND-13), any GPL-3.0 code.
