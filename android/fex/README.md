# FEXCore for the Android package

The arm64 package runs x86-64 guest code on FEXCore, linked into `libdcp_android.so` (no FEX executables, no
Linux root filesystem). `tools/build-android.ps1 -Fex` fetches and builds it; without `-Fex` the package uses
`src/guest_cpu_none.c` and reports that FEXCore is not built in.

## Pin

| Item | Value |
| --- | --- |
| Repository | https://github.com/FEX-Emu/FEX |
| Commit | `f2b679f6028ce1c38875233aecfcf5d3f8ebecec` |
| Submodules fetched | `External/fmt`, `External/xxhash`, `External/range-v3`, `External/unordered_dense`, `External/rpmalloc`, `External/jemalloc_glibc`, `External/vixl`, `External/zydis`, `Source/Common/cpp-optparse` |
| License | MIT (FEX); each submodule keeps its own license file, copied next to the build by the script |

The commit and the patches are the ones uncharted-android builds and runs on Android devices
(https://github.com/NecroArchive/uncharted-android, `android/scripts/port-arm64/patches/`). The patches are FEX
changes and carry FEX's MIT license, as that project states.

## Patches (`patches/`, applied in order with `git apply`)

| Patch | Change |
| --- | --- |
| `fex-0001-android.patch` | FEXCore and Common build for Android (Bionic, libc++), FEXCore-only target |
| `fex-0002-pause-wfe.patch` | guest `pause` becomes `wfe` (idle guest spin loops stop heating the SoC) |
| `fex-0003-smoke-optional.patch` | the FEXCore-only target without a smoke executable (libraries only) |
| `fex-0004-code-cache-pad-only-when-generating.patch` | constant padding only where code is compiled for a cache |
| `fex-0005-embedded-no-manpage-gzip-use-found-python.patch` | written for this project: `BUILD_FEXCORE_ONLY` builds skip the compressed man page (it needs `gzip` and is never installed by an embedded build), and FEXCore's generators run with the interpreter `find_package(Python)` selected instead of a bare `python3`; other configurations are unchanged |

Authorship lines of 0001 to 0004 are kept as published; one trailer line naming an assistant tool was removed from 0003's
message, which `git apply` ignores.

## Build settings

Configured with the NDK CMake toolchain (NDK r30, `dcp.ndkVersion` in `android/gradle.properties`; `ANDROID_ABI=arm64-v8a`,
`ANDROID_PLATFORM=30` to match the package's minSdk, where the reference uses 33; `ANDROID_STL=c++_shared`, Release) and
`BUILD_FEXCORE_ONLY=ON`, `BUILD_TESTING=OFF`, `BUILD_THUNKS=OFF`, `BUILD_FEXCONFIG=OFF`,
`ENABLE_JEMALLOC_GLIBC_ALLOC=OFF`, `ENABLE_LTO=OFF`, `ENABLE_OFFLINE_TELEMETRY=OFF`, `TUNE_CPU=none`,
`TUNE_ARCH=armv8-a`, `DATA_DIRECTORY=/nonexistent/fex-emu`. Targets: `FEXCore Common CommonTools JemallocLibs rpmalloc`.

| Setting | Why |
| --- | --- |
| NDK r30 | The pinned FEXCore uses `std::atomic_ref` (29 uses in the guest atomic fault emulation alone, plus the spin-wait lock, the write-priority mutex and the statistics). NDK r28c's libc++ (`clang-r530567e`) has no `atomic_ref` (`__cpp_lib_atomic_ref` is commented out in its `<version>`, no `__atomic/atomic_ref.h`); libc++ completed it in release 19. r30 (`clang-r574158c`) is what the reference builds this commit with. r29 (`clang-r563880c`) is expected to work and is untried. A project-written replacement was rejected: it would put a hand-made atomic into FEX's JIT and fault paths |
| `TUNE_CPU=none`, `TUNE_ARCH=armv8-a` | FEX's default reads the build host's CPU (a Cortex-A78 on a non-ARM host), which lets the compiler emit LSE, dot-product and crypto instructions in FEXCore's own code. FEX detects optional features at run time, so the baseline is generic Armv8.0-A; rationale in `docs/ANDROID_ARM64.md` |
| `DATA_DIRECTORY` | FEX compiles it into `GLOBAL_DATA_DIRECTORY` (default: the install prefix, a Windows Program Files directory here) and `FEX::Config::InitializeConfigs`, which the backend calls, looks up a global `Config.json` there. Configuration on Android is applied in code and from `FEX_*` environment variables; no global directory exists, so the value is inert |
| `dcp_flags.cmake` | Included through `CMAKE_PROJECT_TOP_LEVEL_INCLUDES`: adds `-ffile-prefix-map` for the FEX source, FEX build and NDK directories, so `__FILE__` strings and debug info carry no developer paths. It adds options instead of overriding `CMAKE_CXX_FLAGS`, which would drop the toolchain's own flags if a toolchain file seeds them through `_INIT` variables |

`tools/build-android.ps1` compiles `toolchain_probe.cpp` and the real FEXCore headers with the NDK's clang before any
dependency is built (`-Check -Fex` runs the same probes), names the build directory
`build/android/fex/build-arm64-<hash>` after the NDK revision, clang version, ABI, API level, C++ runtime, options, FEX
commit and `dcp_flags.cmake`, and records a fingerprint (those inputs plus the patch hashes) in `dcp-fex-build.txt` after
a successful build. Gradle passes the expected fingerprint and `libdcp_android.so` refuses a directory that differs.

## Confirmed on Windows

With NDK r30 (30.0.16248370, clang 21) the Windows host configured FEX, compiled the FEXCore headers and the C++20 probes,
and built all 184 FEXCore steps successfully into `build-arm64-dce1b86f7472`. That is compile and link of the static
libraries only; nothing has run on a device. The first native compile of the integration then showed that
`FEXCore::HLE::SyscallHandler` also requires `LookupExecutableFileSection`: `src/guest_cpu_fex.cpp` returns `nullopt`
(the contract FEXCore's callers and its own anonymous-mapping handlers use) until a loader supplies file sections for a
code cache. The FEX checkout, the patches and the build directory are unchanged by that correction.

The libraries are linked as in `docs/ANDROID_BUILD.md` (Linking FEXCore). The dependency licenses (SoftFloat-3e has none in
the checkout; its terms are the BSD-3-Clause header of each source file) are in `android/THIRD_PARTY_NOTICES.md`.

## Windows host

The reference builds FEX on a Linux host. The first Windows-host build (configure and the first 99 of 185 Ninja steps)
worked and then stopped on `gzip`, which FEX's CMake runs for a man page; the second compiled and stopped on
`std::atomic_ref` (NDK r28c, above). Findings from the first log and from FEX's CMake files at this pin:

| Message or step | Verdict |
| --- | --- |
| `gzip` not found (`FEX.1.gz`) | Defect for this host, fixed by patch 0005: the man page is not built by embedded builds |
| `Architecture: AMD64` | Host only: printed by the xxHash subproject from `CMAKE_HOST_SYSTEM_INFORMATION`. The target is `CMAKE_SYSTEM_PROCESSOR=aarch64`, every compile command uses `--target=aarch64-none-linux-android30`, and the compiled objects are ELF64 AArch64. xxHash's x86 dispatch is only enabled for an x86 host platform and `DISPATCH` is not set |
| `jemalloc glibc allocator disabled` and "break thunk execution" | Expected. That allocator hooks glibc for FEX thunks, which this package does not build (`BUILD_THUNKS=OFF`) or use: host calls go through syscall veneers (`src/guest_cpu_fex.cpp`). FEXCore's own allocator (`JemallocLibs`, rpmalloc) is unaffected, and glibc hooks do not exist on Bionic |
| `range-v3: unknown system Android`, `unknown build type` | Harmless: range-v3 only picks warning flags and its own test options |
| `gdb/jit-reader.h` not found | Harmless: only switches `ENABLE_GDB_SYMBOLS` off |
| `Python3_EXECUTABLE` not used | Defect in the script: FEX uses `find_package(Python)`, so the script now passes `Python_EXECUTABLE`. Existing configurations keep the interpreter they already cached |

Other host assumptions in the FEX CMake files that matter for this build: the three generators were started as
`python3` (patch 0005 uses the found interpreter, since a Windows Python install normally provides only `python.exe`);
`git describe` and `git rev-parse` are optional and quiet on failure; `nproc`, `service`, `update-binfmts` and the
`dd` step belong to tests, the interpreter tool and Windows-target builds, none of which are configured here. Nothing
in the targets built here needs `bash`, `sed` or a host-built generator executable.

`tools/build-android.ps1` applies patches one at a time and records each in `build/android/fex/patches.applied`
with its SHA-256, so a new patch is applied to the existing checkout without refetching, and a changed or reordered
patch stops the script. Ninja re-runs CMake itself when a patch edits a CMake file; compiled objects are kept.

Bionic at API 30: no function the NDK headers mark as introduced after API 30 is called by the targets built here
(`pidfd_open` goes through `syscall`; jemalloc's `backtrace` is under `JEMALLOC_PROF`, which is off). The remaining
C++ library features FEXCore uses (`<ranges>`, `<span>`, `<bit>`, `<memory_resource>`, `<filesystem>`, concepts,
`consteval`, `operator<=>`) are present in r28c's libc++ and are part of the probe; `std::format`, `std::expected`,
atomic wait and notify, `std::jthread` and the C++23 library are not used.

FEXCore requires a kernel with 4 KiB pages. On a 16 KiB-page kernel the package starts and reports the blocker;
the APK's own 16 KiB ELF alignment is a separate requirement that the package meets.
