# Porting a PS4 title of this lineage to Android

A reusable checklist distilled from the Dragon's Crown Pro Android research. It applies to ports with the same
structure as this project: a loader that maps the PS4 executable and modules into a reserved PS4 address range, a C
runtime replacing PS4 libraries, a shadPS4-derived Vulkan video core, and x86 hooks patched into the guest image (see
[REFERENCES.md](REFERENCES.md) for the lineage). Everything here is a method, not a guarantee: each step must be
verified for the title being ported.

## 1. Know what the guest code needs

- Run a static instruction census over the prepared image's executable segments (a linear-sweep disassembler is
  enough), reporting only aggregate counts: VEX/AVX and 256-bit use, BMI1, BMI2, MOVBE, LZCNT, F16C, FMA, x87, `rdtsc`,
  `cpuid`, `syscall`, `lock`-prefixed and indirect branches. Cross-check one count against something already known
  (this project's LZCNT count matched its rewrite table exactly).
- Compare the result with the translator's supported instruction set (for FEX, `CPUID.cpp` and `HostFeatures.cpp`).
- Publish counts only; never commit game bytes or disassembly.

## 2. Inventory the host code

Search the runtime and video core for architecture-specific constructs and classify each finding A to E as in
[ANDROID_ARCHITECTURE.md](ANDROID_ARCHITECTURE.md):

| Pattern | Typical meaning |
|---|---|
| `#error` or `FATAL_ERROR` on non-x86 | Build gates |
| `__asm__`, `.S` files, byte arrays of x86 opcodes | Emitted or hand-written x86 code (trap stubs, hook stubs, entry trampolines, fiber switches) |
| Calls through function-pointer typedefs into the guest image | Direct host-to-guest calls |
| `__rdtsc`, `_mm_*`, `cpuid`, `xgetbv` | x86 intrinsics and feature probes |
| `arch_prctl`, TEB slots, `fs:`/`gs:` rewrites | Guest TLS |
| `ucontext_t`, `gregs[REG_*]`, `CONTEXT.Rip` | Signal handlers reading x86 registers |
| `__builtin_return_address` | Code that assumes guest and host share a call stack |
| Non-PIE links, `mallopt`, `MAP_32BIT` | Host allocations kept low for 40-bit guest pointer fields |
| Xbyak | A host-side x86 JIT (in this lineage: the shader-resource-table pass) |

## 3. Put one interface between host and guest

- Route every host-to-guest call, every guest-to-host call, the guest TLS base, fiber switches and signal forwarding
  through a guest-CPU interface. Implement it first for the existing x86-64 hosts with exactly the current behaviour,
  and prove that on the desktop before any Android work depends on it.
- Keep host function signatures in the SysV x86-64 form on every backend; convert arguments in the ARM64 backend.
  Generate a signature table of the exported functions and test it on the host. Treat variadic functions separately.
- License: uncharted-android's interface is GPL-2.0-or-later with an MIT attribution to keep; GPL-3.0 code cannot be
  added to a GPL-2.0-or-later project without relicensing the result.

## 4. Keep hooks as guest code

- Hook stubs remain x86, patched into the guest image as on the desktop; only their call into the host handler goes
  through a veneer. Handlers, register blocks and per-build site tables stay shared.
- Confirm that all code patches happen before the guest's entry point runs. If the title patches code later, the
  translator must be told to invalidate translations.
- Disable x86-host compatibility shims (BMI1 or MOVBE emulation, LZCNT rewrites) on ARM64: the translator implements
  those instructions.

## 5. Make memory safe without a non-PIE host

- Identify every host object whose address the guest stores, and allocate those below the guest range.
- Check the device can reserve the PS4 user range (it needs at least a 40-bit address space).
- Measure the memory budget: the guest's direct memory, the translator's code cache and GPU allocations share the
  phone's RAM.

## 6. Port the video core's few x86 parts

- Replace the Xbyak shader-resource-table JIT with an interpreter (uncharted-android's `srt_interp.cpp`).
- Add ARM64 Linux branches for signal-context decoding.
- Keep the renderer's profile selection; report missing Vulkan features instead of falling back silently.

## 7. Build the Android shell thin

- One CMake tree for all platforms; a small Gradle module for the activity, manifest and packaging; 16 KiB-aligned
  libraries; arm64-v8a only.
- One process for launcher and game, so `targetSdkVersion` can stay current.
- Storage through the document picker and app-specific storage; no broad storage permission.

## 8. Choose GPU support deliberately

- Start with vendor drivers. Bundle Mesa Turnip for supported Adreno GPUs, keep other drivers (PanVK for Mali) an
  explicit choice, verify which driver really answered, and recover from one that fails at start.
- If the development device's GPU family has no reference port, put its validation on the critical path.

## 9. Keep online shared

- Same lobby, same protocol, same integrity rules. The client reports its platform name; nothing else changes on the
  service side.
- Test mixed rooms on mobile networks (carrier-grade NAT, IPv6-only, address changes).

## 10. Test in layers

- Host-only tests in the existing desktop runners for every piece of Android logic that can run on a desktop.
- Device unit tests as executables run through `adb shell`, opt-in in the runners.
- A CPU-only boot on the device before any graphics work.
- Manual gameplay, input, audio and online tests by the developer.

## Pitfalls seen in this research

- A translator that assumes 4 KiB pages on a 16 KiB-page kernel.
- A separate game process launched from app storage, which forces an old `targetSdkVersion`.
- Host and guest reading different time-stamp counters.
- `char` signedness and floating-point contraction differences in host code shared with x86 builds.
- Code-cache files trusted without validation: validate them against the image and build, and drop a cache that is
  implicated in a crash.
- Assuming that a public repository's code can be reused: check each license and its additional terms.
- Build scripts verified only on a machine that already has the caches and markers: a first build takes other paths.
  Keep `Set-StrictMode`, test absent, empty, one-item and many-item files, and run the script tests in both Windows
  PowerShell 5.1 and PowerShell 7 ([ANDROID_BUILD.md](ANDROID_BUILD.md#script-compatibility-and-caches)).
- A build step that relies on tools another step installs: it fails once that other step is cached.

## Foundation order used here (phase 02)

The order that let the Android foundation be written before any device run, each step reporting its own blockers:

1. **A development launcher before the game.** A plain Java activity with no library dependencies, loading one native
   library and showing build, device and runtime status; a load failure is shown, not fatal.
2. **Logs first.** A logcat tag plus numbered files in private storage, native stdout and stderr captured, fatal
   signals appended, and one button to export everything through the document picker.
3. **Device facts in-app.** Page size, CPU features, memory, storage and address-space probes made only with
   `MAP_FIXED_NOREPLACE` and released at once. Report "16 KiB kernel" (FEX cannot run) separately from "16 KiB APK
   alignment" (the package can still install).
4. **The guest-CPU interface with three backends**: native for x86-64 hosts, FEXCore for ARM64, and an explicit
   "unavailable" backend so a package without the translator still starts and says why.
5. **Synthetic self-tests before game code.** Hand-encoded x86-64 routines (check the encodings with a disassembler)
   compared with C models, covering the families the title's instruction census found (AVX, BMI1, MOVBE, LZCNT, x87,
   atomics, `rdtsc`, `cpuid`), calls in both directions, nesting, and a contained guest stop. The same routines run on
   the desktop's native backend, so a failure on the device is a translator or marshalling question.
6. **Vulkan: capability report with the renderer's own decision logic**, then a manual clear-color swapchain test. Do
   not reject a GPU family by name.
7. **Game files: import a folder prepared by the desktop launcher**, verify it with the same identity rules as the
   desktop, and expose the boot entry point as an explicit "not implemented" until the runtime is ported.
8. **Check the translator's build for host-tool assumptions** before the first Windows-host build: FEX's CMake runs
   `gzip` for a man page and starts its generators as `python3`; an embedded build needs neither. Review each CMake
   message against the real compiler target (`--target=aarch64-...`, ELF machine) instead of suppressing it: an
   "Architecture: AMD64" line can be the host. Apply translator patches one by one with recorded hashes so a new patch
   reaches an existing checkout. Compile a small probe of the C++ library features the translator uses before the
   long build: a newer language standard flag does not imply a complete library (NDK r28c's libc++ lacks
   `std::atomic_ref`; r30's has it). Set the CPU baseline explicitly (the translator's default tunes for the build
   host), keep build-host paths out of the objects (`-ffile-prefix-map`, the global data directory) and name the build
   directory after the toolchain so objects from another NDK are never reused.
   Compile the translator's embedding interface early: its handler classes gain pure virtual methods between commits
   (FEX's `SyscallHandler` needs `LookupExecutableFileSection`, which returns the executable file section for a guest
   address or `nullopt` for code that is not backed by a cacheable file), and an incomplete handler only fails when it is
   instantiated. Treat the third-party headers as system headers so their warnings do not hide your own, and keep the
   project's `-Wall -Wextra` for your own code. Zero-initialise Vulkan structures and set `sType` explicitly: the C
   brace form `{VK_STRUCTURE_TYPE_...}` leaves `pNext` to `-Wmissing-field-initializers`.
9. **Keep native code out of the launcher process.** Opening the launcher should run no native code; each native
   operation is a button that runs in a separate Android process (a bound service with `android:process`), with
   before/after markers in a log file both processes append to. A native crash then ends only the worker: the
   launcher reports which operation failed, reads the system's exit record (`ApplicationExitInfo`) and can export the
   log, including the crashed session. Never catch `SIGSEGV` and continue in the crashed process. Make the export
   independent of the native worker, and never let it be skipped silently: the document picker creates the file before
   the app writes anything, so a skipped write leaves an empty file.
10. **Detect translated execution from the process itself.** x86-64 Android systems (BlueStacks, emulators) can load
   an ARM64 library through a native bridge while reporting ARM hardware in `Build`, `/proc/cpuinfo` and `uname`. The
   Java VM is never translated: compare its `os.arch` and the ELF machine of `/proc/self/exe` with the package ABI.
   Do not start a JIT under a translator, and offer a native x86-64 development package for those systems instead.
11. **One build script, one command** (`.\tools\build-android.ps1 -Fex`). It discovers the SDK, SDK Manager and JDK
   itself (environment variables are read, never required or set), reads every Android component version from the
   same file Gradle reads (`android/gradle.properties`), installs only the missing SDK components into the SDK folder
   without administrator rights, lets you accept the SDK licenses yourself at sdkmanager's prompt (never `yes |`),
   runs the compiler probes, pins and patches the translator, limits parallelism, writes the numbered log (the
   installation included) and verifies 16 KiB alignment of every packaged library. Its `-Check` mode reads and installs
   nothing, so it can be run anywhere. Keep the failure messages specific: missing SDK Manager, license not accepted,
   network failure and write-protected SDK each say what to do next.
