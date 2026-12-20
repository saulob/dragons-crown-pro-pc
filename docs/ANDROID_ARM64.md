# ARM64 execution

How the PS4 game's x86-64 code can run on an ARM64 Android device, which strategy to use first, and what changes in
the runtime, hooks, memory, signals and timing. The current model is described in
[ANDROID_ARCHITECTURE.md](ANDROID_ARCHITECTURE.md); reference projects are in [ANDROID_REFERENCES.md](ANDROID_REFERENCES.md).

Nothing in this document has been built or run on ARM64. Phase 02 implemented the guest-CPU interface and the
FEXCore backend (see [The guest-CPU interface](#the-guest-cpu-interface-phase-02-built-into-the-first-arm64-package-in-and-03-not-yet-run-successfully)) and the
synthetic self-tests ([ANDROID_TESTING.md](ANDROID_TESTING.md)); none of it has been compiled yet.

## What the guest code needs

The PS4 CPU (AMD Jaguar) supports SSE up to SSE4.2, AVX (256-bit operations executed as two 128-bit halves), F16C,
BMI1, MOVBE, LZCNT, POPCNT, AES and PCLMUL, and lacks AVX2, FMA3 and BMI2. Games are compiled for that set.

A static census of the USA 1.00 image (CUSA10454, the build prepared as `v1.03`) was run during AND-01 with Capstone,
over every executable segment of the prepared boot image. It is a linear sweep, so data embedded in code is decoded
too: counts of rare instructions (`int`, `hlt`, segment prefixes, x87) are inflated by misdecoded data and are upper
bounds. The `lzcnt` count is a consistency check: it matches exactly the 62 sites that `src/lzcnt_compat.c` patches.

| Measure | Executable (eboot) | Linked modules | Total |
|---|---|---|---|
| Executable bytes | 9,150,144 | 1,793,864 | 10,944,008 |
| Decoded instructions | 2,701,032 | 535,090 | 3,236,122 |
| VEX-encoded (AVX) | 136,288 | 17,976 | 154,264 (4.8%) |
| of which 256-bit (`ymm`) | 14,829 | 5,241 | 20,070 |
| AVX2 indicators (integer broadcasts, cross-lane permutes, gathers, variable shifts), FMA3, F16C, BMI2, SSE4a | 0 | 0 | 0 |
| BMI1 (`andn`, `bextr`, `blsi`, `blsmsk`, `blsr`, `tzcnt`) | 854 | 266 | 1,120 |
| MOVBE | 170 | 9 | 179 |
| LZCNT | 27 | 35 | 62 |
| x87 (upper bound) | 6,004 | 6,378 | 12,382 |
| `rdtsc` | 1 | 74 | 75 |
| `cpuid` | 1 | 1 | 2 |
| `syscall` (upper bound) | 9 | 0 | 9 |
| `lock`-prefixed | 453 | 216 | 669 |
| `cmpxchg16b` | 0 | 6 | 6 |
| Indirect `call` and `jmp` | 54,034 | 9,134 | 63,168 |

Conclusions:

- The game uses AVX pervasively, including 256-bit operations. A translator must implement AVX; an ARM64 core without
  256-bit SVE has to split them into two 128-bit NEON operations.
- BMI1, MOVBE and LZCNT occur in hundreds of places. On x86 hosts that lack them this project already emulates or
  rewrites them (`src/isa_emulate.c`, `src/lzcnt_compat.c`); on ARM64 the translator must provide them.
- x87 is present (mostly in the C library module). Its 80-bit precision has no ARM64 hardware equivalent.
- Guest code reads the time stamp counter itself (mostly in `libSceFios2.prx`), so the host runtime's
  `sceKernelReadTsc` and the translator's `rdtsc` must use the same clock.
- Over 63,000 indirect branches mean a purely static translation needs a reliable runtime dispatch for computed
  targets.

FEX (commit `c917b6dd`) implements all of the above: `SupportsAVXInst` is set unconditionally on ARM64 hosts with a
128-bit AVX path in `OpcodeDispatcher/AVX_128.cpp`, and its CPUID model reports MOVBE, ABM, BMI1 and invariant TSC
(confirmed in source; untested with this game).

## Strategies compared

| | FEX JIT in-process | Full AOT | Hybrid: AOT plus FEX fallback |
|---|---|---|---|
| How it works | Translate x86 blocks to ARM64 at runtime, cache them | Translate the whole game ahead of time into a native library; dispatch through a guest-address table | AOT units for the code that has been catalogued; the JIT for everything else |
| Reference | uncharted-android (GPL-2.0-or-later, FEXCore MIT) | Bloodborne-Android (concept only; its translator is GPL-3.0-or-later with additional terms) | Bloodborne-Android's rebuild tool supports a FEX fallback (concept only) |
| Effort to first frame | Lowest: the backend interface and FEX integration exist in a license-compatible reference | Highest: a translator, an ABI, a build pipeline, and a dispatcher written from scratch here | High: both of the above |
| Runtime CPU cost | Translation on first execution, then translated code; stutter while new code is first reached | Lowest; no translation at runtime | Close to AOT once coverage is high |
| Memory and storage | A code cache (about 130 MB in uncharted-android) | A large native library per game build (about 125 MB for Bloodborne-Android), generated per build | Both, smaller cache |
| Eight game builds | Works on any build: no per-build artifacts | One translated library per build, regenerated on every translator change | Per-build AOT artifacts plus the JIT |
| Hooks | Unchanged: hooks are patched x86 bytes that the JIT translates | Hook sites must be compiled in as call-outs, since text cannot be patched after translation | As AOT, with the JIT covering misses |
| Self-modifying code | Not used by this game after start-up (all patches are applied before entry; confirmed in `src/loader.c`) | Same | Same |
| 16 KiB-page kernels | Not supported by FEX (4 KiB assumed) | Possible, if the translator's runtime does not depend on 4 KiB pages | Limited by the FEX fallback |
| Risk | Performance on mid-range phones is unknown | Correctness of a new translator; the long tail of rare instructions, x87 and indirect branches | Both |

Other options considered and rejected:

- **An interpreter or a QEMU-based emulator (for example Unicorn)**: far too slow for a 60 Hz game; useful only for
  differential testing on a desktop.
- **Operating-system translation layers** (Rosetta 2, Windows Prism): not available on Android. A user report in issue
  #84 shows this project's x86-64 Windows build running on a Snapdragon X laptop under Prism, with OpenGL rendering
  correctly below 30 FPS and Vulkan showing corrupted triangles. That is anecdotal evidence that x86-64 translation of
  this game is viable, not a performance measurement.
- **A source port**: the game's source code is not available.
- **Separate-process JIT** (the eladharels and earlier Bloodborne-Android model): forces `targetSdkVersion` 28. See
  [ANDROID_ARCHITECTURE.md](ANDROID_ARCHITECTURE.md).

## Recommendation (proposed)

1. **Phase 1 backend: FEXCore embedded in-process**, behind a guest-CPU interface modelled on uncharted-android's
   `guest_cpu.h`. The native x86-64 backend stays the default on Windows and Linux and must produce identical
   behaviour there.
2. **A FEX code cache** persisted in app storage, so the second launch avoids most translation stutter.
3. **AOT is a later, measured optimisation, not a prerequisite.** It is pursued only if phase 07 measurements show the
   JIT cannot reach the frame-rate, stutter or battery targets in [ANDROID_ROADMAP.md](ANDROID_ROADMAP.md). If pursued,
   it is the hybrid form, implemented independently in this project (the existing AOT translator's license does not
   allow reuse), and it generates hook slots from the same per-build site tables the hook installers use.
4. **Unicorn for verification only**: differential tests of the host-call marshalling and selected guest functions on a
   desktop, never in the shipped app.

The 4 KiB page requirement makes the FEX path depend on the device's kernel. If the target device runs a 16 KiB-page
kernel, phase 02 must decide between adapting FEX to 16 KiB pages and moving the AOT work earlier; that decision is
listed as a blocker in [ANDROID_ROADMAP.md](ANDROID_ROADMAP.md).

## The guest-CPU interface (phase 02; built into the first ARM64 package in AND-03, not yet run successfully)

`src/guest_cpu.h`, adapted from uncharted-android's `src/guest_cpu.h` (GPL-2.0-or-later; its FEX design credits
Bachata S4's MIT FEX guest engine, credited in the header too). Three backends:

| File | Host | State |
|---|---|---|
| `src/guest_cpu_native.c` | x86-64 (Windows, Linux, the x86-64 Android development package) | Guest code is called directly; features come from `cpuid`. Used today only by the self-tests (`dcp-guest-cpu-tests`); the desktop runtime does not call it yet. |
| `src/guest_cpu_fex.cpp` | arm64-v8a with FEXCore | FEXCore context in-process; see below |
| `src/guest_cpu_none.c` | arm64-v8a built without FEXCore | Every call refused; `guest_cpu_init` says the package lacks FEXCore |

The interface covers initialisation with a reason on failure, feature queries (AVX, BMI1, LZCNT, MOVBE, SSE4.1,
contained faults), host functions callable from guest code, guest calls (outermost and nested, on the current or a
given guest stack), the per-thread GS base and stack, thread teardown, code-range invalidation, first look at fault
signals, the guest register state inside a host call (read and replace), and the trap that ended a guest call.

The FEX backend (`guest_cpu_fex.cpp`) follows the reference's design, with these differences:

- a guest trap (`hlt` outside the return stub, `int n`, a privileged instruction) is recorded and returned through
  `guest_cpu_take_fault` instead of ending the process, so the self-test can prove controlled termination;
- a raw `syscall` outside a host-call veneer returns `-ENOSYS` with a log line; PS4 services are imports, never Linux
  system calls;
- `guest_cpu_invalidate_code` drops translations through `InvalidateCodeBuffersCodeRange` and
  `InvalidateThreadCachedCodeRange`; `guest_cpu_thread_exit` destroys the FEX thread and frees its stacks;
- `guest_cpu_init` refuses kernels whose page size is not 4 KiB, with that reason, instead of failing later.

Pinned FEX: `f2b679f6028ce1c38875233aecfcf5d3f8ebecec` with four Android patches from the reference (the combination
it runs on Android devices) and a fifth written here for building on Windows (`android/fex/README.md`). FEX's jemalloc
glibc allocator is off: it exists only for FEX thunks, which this package neither builds nor uses. The API calls used (`CreateNewContext`, `InitCore`,
`ExecuteThread`, `HandleCallback`, `CreateThread`, `DestroyThread`, the invalidation calls, `IsAddressInCodeBuffer`)
were checked against that commit's `FEXCore/Core/Context.h`. No persistent code cache is configured yet.

#### Corrections found by the first native compile

FEX's `HLE::SyscallHandler` has three pure virtual methods at this pin, `HandleSyscall`, `QueryGuestExecutableRange` and
`LookupExecutableFileSection`; the backend overrode the first two, so `new Syscalls` failed (`-Wabstract-final-class`).
The third maps a guest address to the executable file section that contains it, as `std::optional<ExecutableFileSectionInfo>`
(`{FileInfo, FileStartVA, BeginVA, EndVA}`). Its callers in FEXCore (`Core.cpp`: GDB symbol and JIT naming, block
naming, the code map writer; `Frontend.cpp`: only while generating or validating a code cache) all test the result, and
FEX's own handlers return `std::nullopt` for anonymous mappings (`SyscallsSMCTracking.cpp`, `DummyHandlers.h`). The
backend returns `nullopt` for every address because none of those consumers is configured and the guest has no file
mapping the translator may cache. A loader that enables a persistent code cache, a code map or JIT naming must instead
return the module's `ExecutableFileInfo` (stable `FileId` and `Filename`) with the section range, which is why this is
one override and not a fake file: it is the single place to extend. The other virtuals the backend leaves at FEX's
defaults (`MarkGuestExecutableRange`, `InvalidateGuestCodeRange`, `MarkOvercommitRange`, `UnmarkOvercommitRange`,
`PreCompile`, `GetSourcecodeResolver`, `SleepThread`) are no-ops that need no override, and the whole file
compiles against the pinned headers with `-fsyntax-only` and no warning (NDK r30 clang, FEX headers as system includes).

### CPU baseline

FEX's default tuning (`TUNE_CPU=native`) reads the build machine's `/proc/cpuinfo`; on a non-ARM build host that ended
in `-mcpu=cortex-a78`, which the reference script also passes. That is Armv8.2-A with LSE atomics, dot product, FP16,
RCpc and crypto: the compiler may use them anywhere in FEXCore's own C++, so the library would fault with an illegal
instruction on Armv8.0 cores (Cortex-A53/A57/A72/A73 phones still on Android 11 or newer). The package is built with
`TUNE_CPU=none` and `-march=armv8-a`.

This costs nothing in functionality. Four things are distinct: the host compiler baseline (now Armv8.0-A with NEON,
which every Android 11+ arm64 device has), host CPU tuning (dropped), runtime feature detection and the generated
guest code. FEX reads the ID registers at run time (`Source/Common/HostFeatures.cpp`, kernel-emulated `mrs` at EL0) and
its JIT chooses LSE atomics, RCpc loads, SVE and the rest only when present, with load-exclusive fallbacks (it warns
"Host CPU doesn't support atomics. Expect bad performance" and carries on). FEXCore's inline assembly (`ldaxr`, `ldar`,
`wfe`, `dc cvau`, the counter and ID register reads) and its NEON string fallbacks are Armv8.0, and the capability probe
assembles them at the baseline. What is given up is the compiler's use of optional instructions in FEXCore's own C++
helpers; the guest's hot code is JIT output, and no measurement of the difference has been made.

**Migration points (not migrated yet).** The desktop runtime still calls guest code directly. Moving it to the
interface touches: the guest entry and module initialisers in `src/loader.c`; guest callbacks in `src/runtime.c`,
`src/runtime_thread.c` (thread entry, TLS and GS setup), `src/runtime_fiber.c` (fiber switches),
`src/runtime_kernel.c`, `src/runtime_font.c`, `src/network_access.c`; the hook handlers that call back into the game
(`src/appearance_hooks.c`, `src/boss_battle_hook.c`, `src/hp_override_hooks.c`, `src/character_highlight.cpp`,
`src/cheat_hooks.cpp`) and the hook stubs' calls into host handlers. On x86-64, `guest_call` is one extra
out-of-line call; per-frame paths (fibers, hook stubs) should keep their direct calls on x86-64 hosts, so the desktop
hot paths do not change.

The table below is the design the interface implements.

| Operation | Native backend (x86-64) | FEX backend (ARM64) |
|---|---|---|
| Initialise with the guest image ranges and code-cache path | No-op | Create the FEX context, thread state, code cache |
| Expose a host function to guest code | The function's address | A 16-byte x86 veneer that traps to the translator with a function index |
| Call a guest function from host code | A direct `ABI` call | Run the guest function in the JIT until it returns to a sentinel address |
| Call a guest function on a given stack | `enter_on_stack` | Set the guest `rsp`, then as above |
| Set the guest GS base | `arch_prctl` or TEB slot | Set the thread's emulated GS base |
| Fiber context save and restore | Host register switch | Copy the guest register file |
| Forward a host signal | Not needed | Let FEX handle faults raised in translated code, then chain to the runtime |
| Read guest registers for diagnostics | From the host `ucontext` | From the translator's thread state |

Host functions exported to the guest keep their SysV x86-64 signatures on both backends, so the 391 `ABI` exports in
the runtime keep one source. On ARM64 the `ABI` attribute is dropped (it is an x86 calling-convention attribute), and
argument conversion happens in the FEX backend: integer arguments in `rdi`, `rsi`, `rdx`, `rcx`, `r8`, `r9` and on
the guest stack, vector arguments in `xmm0` to `xmm7`, results in `rax`, `rdx` and `xmm0`. Variadic host functions
(for example `printf`-style imports) need hand-written marshalling, as in the reference. A generated table of the
exports' signatures is the safest way to keep the conversion correct; it can be checked by a host-only test.

## BlueStacks crash (AND-03)

The first ARM64 package (`-Fex`) was built and installed on BlueStacks (Android 11, API 30). Two launches, two
identical crashes in one logcat capture.

**Confirmed by the log:**

- The launcher appeared and the native library loaded: the first lines (`Dragon's Crown Pro PC 1.7.0 (Android
  arm64-v8a, experimental)`, `guest CPU backend: FEXCore JIT (ARM64)`) come from `nativeInit`.
- The device probe ran to its end on thread `pool-2-thread-1` (the launcher's single worker thread): 4096-byte pages,
  47-bit user addresses, `PS4 user range ... 944 GiB reservable`, `blockers: none found by the native probe`.
- About 1 ms later the same thread died: `Fatal signal 11 (SIGSEGV), code 1 (SEGV_MAPERR), fault addr 0x0`, tombstone
  `ABI: 'x86_64'`, `Cause: null pointer dereference`, six frames all in `/system/lib64/libhoudini.so` (frame 0 at
  `0x126b10`, BuildId `5f36296f...`). The zygote runs with `-XX:NativeBridge=libnb.so`, which loads Houdini 11.0.1.
- BlueStacks reported "samsung SM-S908E", a Qualcomm `/proc/cpuinfo` and `uname` machine `armv8` to the ARM64 code,
  while `Build.SUPPORTED_ABIS` began with `x86_64` and the tombstone named the real x86-64 process.

**The operation that crashed.** In that package, `DevLauncherActivity.refreshStatus()` ran automatically on startup,
on one executor thread: `nativeBuildInfo`, `nativeDeviceReport` (whose last line is the `blockers` line),
`nativeCpuStatus` and then `nativeVulkanProbe`. `nativeCpuStatus` calls `guest_cpu_init`, and its result line
(`guest CPU init: ...`) and the Vulkan verdict line never appeared. The crash is therefore inside `guest_cpu_init`, the
FEXCore initialization (`src/guest_cpu_fex.cpp`), not in the Vulkan probe, which never started.

**Not established (hypotheses).** Which FEXCore step faulted. The first steps are the FEX configuration layers and
`FEX::FetchHostFeatures()` (`Source/Common/HostFeatures.cpp`), which reads `MIDR_EL1`, `CTR_EL0`, `DCZID_EL0` and the
`ID_AA64*_EL1` registers with `mrs`. On real ARM64 Linux the kernel emulates those EL1 reads; a translator has to
emulate them itself, and a missing case there is a plausible cause of a fault inside `libhoudini.so`. Later steps
(context creation, an RWX mapping, JIT code generation) are also unverified under Houdini. A JIT that generates ARM64
code inside a translator that is itself translating ARM64 code is not a supported configuration in any case; the
result says nothing about FEXCore on a real ARM64 CPU.

**Changes made for it.** Native code no longer runs when the launcher opens; every native operation is a button and
runs in a separate `:native` process; translated execution is detected and FEXCore initialization asks for
confirmation there; an x86-64 development package exists for such systems (see
[ANDROID_TESTING.md](ANDROID_TESTING.md#startup-safety)).

## First physical ARM64 device: Realme 10 (AND-05)

The AND-03 `-Fex` package ran on a Realme 10 (RMX3630, Android 14, API 34, MediaTek MT6789, Mali-G57 MC2, 4 KiB
pages, 39-bit user address space).

**Confirmed by the session log and logcat:**

- FEXCore initialized on the real ARM64 CPU (the BlueStacks crash did not recur), and every synthetic self-test
  produced the expected values.
- All 21 self-tests were nevertheless reported as failed with `guest trap 13 (error 0) at guest rip 0x7297060000`.
  That address is the self-test exit stub (the start of the executable veneer chunk), not code under test.
- The device probe reported 39 user address bits, and of the PS4 user range 432 GiB reservable, 16 GiB in use by host
  mappings and 496 GiB missing.

**Root cause of trap 13 (confirmed in the FEXCore source at the pinned commit).** A guest call returns through a
one-byte `hlt` stub. FEXCore translates `hlt` as a fault with `X86_TRAPNO_GP` (13), error 0 and the `hlt` address
(`OpcodeDispatcher.cpp`), and with `EnableExitOnHLT` the JIT then leaves `ExecuteThread`. The backend checked the
fault flag before checking whether execution had reached the stub, so every normal return was recorded as a fault.
The termination test failed for a second reason: its follow-up call also returned through the stub. Privileged
instructions such as `cli` produce the identical #GP(0), so the trap number alone cannot tell a return from a fault.

**Correction (implemented, compiled with `-fsyntax-only` only, not run).** `src/guest_cpu_stop.h` classifies a stop:
it is a return only when all of these hold: #GP with error 0, the faulting `rip` is the exit stub, the byte at `rip` is
`hlt` (0xF4), and `rsp` is the entry `rsp` plus 8 (the stub's own address was popped exactly once). Otherwise:

- a `hlt` elsewhere is `GUEST_FAULT_STOPPED` (controlled termination);
- reaching the stub with another `rsp` is `GUEST_FAULT_UNBALANCED` (a routine that pushed or popped too much);
- any other fault keeps its trap number, including #GP from `cli`, `in` or `out`.

The fault flag is cleared after each outermost call, so a fault is never carried into the next call, and the per-thread
state (call depth, HLE frame) is reset. A nested `guest_call_on_stack` while a guest call is active on the same
thread is refused with a message, because a second `ExecuteThread` would replace FEXCore's return stack location.

New self-tests (FEX only; skipped on the native backend, where these stops are not observable the same way):
controlled termination, general protection fault (`cli`), unbalanced return, and 4 concurrent guest threads x 250
calls each, mixing guest and host calls. Expected on FEX: 24 pass. Expected on the x86-64 package: 21 pass, 3 skipped.
The classifier itself has 11 host unit tests built from the Realme values (`tests/guest_cpu_tests.c`).

**39-bit address space.** See [Memory](#memory).

**Confirmed on the device (AND-05 package, `dcp_android_002.log`).** The corrected backend passed all 24 self-tests on
the Realme 10: `24 passed, 0 failed, 0 skipped`, including controlled termination, the general protection fault, the
unbalanced return and the 4-thread test. The FEX backend was not changed in AND-06. AND-06-FIX corrects how the backend calls FEXCore's code invalidation (see
[the hang](#guest-memory-self-test-hang-on-the-device-and-06-fix)).

## Runtime and loader in the Android package (AND-06)

Implemented, compiled with `-fsyntax-only` only (Android arm64-v8a and x86_64, Windows); not linked or run.

**Shared code instead of copies.**

- `src/boot_tables.c` parses and validates `boot.bin` (`DCPBOOT1`): header, limits, TLS metadata, up to 16 linked
  modules, native bindings, segments (aligned to the host page), import names and relocations, with the loader's
  messages and order. `src/loader.c` now uses it (the runtime still starts between the header and the tables), and
  the Android importer's partial parser, which allowed only 7 modules, assumed 4 KiB pages and skipped relocations
  and imports, was replaced by it.
- `src/runtime_imports.c` holds the NID table (`src/import_names.inc`) and `runtime_symbol`, `runtime_lookup`,
  `runtime_import_name` and the libScePosix-to-libkernel spelling, moved out of `src/runtime.c` unchanged.
- The Android library now builds the real `src/runtime_memory.c`. Its only Linux dependency outside it,
  `runtime_errno`, comes from `android/native/runtime_android.c`, because `src/runtime_thread.c` keeps guest TLS in
  the x86-64 FS base and has no ARM64 port.

**Guest memory self-test** (`src/runtime_memory_selftest.c`, launcher button "Run guest memory self-test"). Through
the exports the game resolves by NID: reservation of the PS4 range (or the lower part a 39-bit kernel allows, read
back from `/proc/self/maps` as `PROT_NONE`), the sparse `memfd` pool, repeated initialization, direct allocation and
mapping with 2 MiB alignment, two mappings of one physical range seeing the same data, a fixed read-only remap and
back, refusal of a misaligned fixed address, mapping bounds, unmapping back to the reservation, release (and refusal
of a second release), flexible memory, refusal of a fixed mapping over host memory and above the reservation (the
host page and the address space unchanged), the reservation's last page, host memory for the guest below the range,
guest code reading and writing the mapped memory through FEXCore, a guest pointer passed to a host function, and
cleanup (as many host mappings in the guest range afterwards as before). Virtual size and resident memory are
reported separately: the reservation is address space, not committed memory. The same test runs in the Linux
`dcp-runtime-tests` with guest code on the native backend. It shows that memory can be reserved and mapped, not that
the game fits in a 39-bit address space.

The memory manager has no shutdown: the reservation and the pool live as long as the process, as for the game. A
reservation that fails ends the worker process with exit code 21 (as on Linux); the launcher keeps running.

**Loader check** (`android/native/game_loader_check.c`, launcher button "Loader check (loads, never runs the game)").
On the imported, verified CUSA10454 1.00 USA boot image only: the import check (`image.json`, eboot SHA-256, build),
the full table parse, the guest memory reservation and pool, the image read below the guest range (and its size
checked to the byte), image-relative relocations applied, function and data import slots counted per library with the
symbols known for them, native libc bindings counted, segment protections applied as the loader applies them, the
entry point and every module initializer checked executable, the TLS block reported, and a guest stack allocated and
returned. It stops before the entry point and never runs game code.

**Real game boot (`android/native/game_boot.c`, launcher button "Boot game").** Replaces the previous placeholder with
actual guest execution on the installed build (prioritizing CUSA10454 1.00 USA while staying data-driven for all eight
supported builds):

1. Reuses the desktop portable HLE runtime (`src/runtime.c`, `runtime_thread.c`, `runtime_kernel.c`, `runtime_mutex.c`,
   `runtime_rwlock.c`, `runtime_sema.c`, `runtime_eventflag.c`, `runtime_fiber.c`, `runtime_file.c`,
   `runtime_savedata.c`, `runtime_time.c`, `runtime_rtc.c`, `runtime_content.c`, `runtime_services.c`,
   `runtime_dcp.c`, `runtime_audio.c` with the AAudio sink `android/native/aaudio_sink.c`, `src/trophies/*.cpp`) plus a
   Boost-free portable kernel event queue (`src/runtime_equeue.c`) and a narrow Android `libScePad` adapter (`android/native/runtime_pad_android.c`).
2. Wraps every HLE function export in a FEXCore veneer (`guest_host_function`) and routes unresolved function imports
   through 32-byte x86-64 trap stubs (`unresolved_trap`) that record NID, library, symbol name, guest caller offset,
   arguments and registers, then halt the guest (`guest_cpu_halt`) without crashing the launcher: no further guest
   call starts, every thread leaves guest code at its next host call, and nested callbacks return one level at a time.
   Waits in the runtime's mutexes, condition variables, read-write locks, semaphores, event flags, event queues and
   joins give up on the stop, and the boot waits up to 5 s for the guest threads to leave. A thread that stays in guest
   code without host calls, and a condition-variable waiter whose mutex a halted thread still holds, are not
   interrupted; the game screen's time limit then ends the native process. Unresolved data imports point to per-import `PROT_NONE` guard pages decoded async-signal-safely in `OnFault`.
3. Runs guest TLS independently from host Bionic TLS (`guest_set_gs_base` setting both `fs_cached` and `gs_cached`),
   runs linked module initializers (`libc.prx`, `libSceFios2.prx`, `libSceNpToolkit2.prx`) and the real `boot.bin`
   entry point on an 8 MiB guest stack via `guest_call_on_stack`, invalidates FEX JIT ranges on `runtime_memory.c`
   unmap/mprotect, and retires the `:native` worker after boot.
4. Fonts (`libSceFont`, `libSceFontFt`) use the desktop `src/runtime_font.c` with FreeType built from source and the
   Noto fonts; not yet built or run on a device. Remaining blocker before the first rendered game frame: the Android
   Vulkan/GNM video core, tracked in [ANDROID_VULKAN.md](ANDROID_VULKAN.md).

## Guest memory self-test hang on the device (AND-06-FIX)

**Confirmed failure** (Realme 10, `android_002.zip`, sessions `dcp_android_003.log` and `dcp_android_004.log`, the same
both times). In one worker process: CPU initialization, the CPU self-test (24 of 24 passed), then the guest memory
self-test. Every memory step up to the guest code test completed; the last line written was the second mapping of the
guest code test (`mapped direct memory 0x1000004000, size=16384, prot=0x3`, after the code page at 0x1000000000 with
`prot=0x7`). No crash, no fault and no exit were recorded: the worker stopped responding and the launcher stayed busy
until the app was removed from the recent apps (`exit_info.txt`: `USER REQUESTED`, `REMOVE TASK`).

**The operation after the last mapping.** The test copies its guest code into the page, invalidates FEXCore's code
caches for it (`guest_cpu_invalidate_code`) and calls it. The call creates the worker thread's FEX state and enters the
JIT, which compiles the first block.

**Root cause (confirmed in the FEXCore source at the pinned commit; the hang itself is inferred from it, not traced on
the device).** `InvalidateCodeBuffersCodeRange` and `InvalidateThreadCachedCodeRange` expect the caller to hold
FEXCore's code invalidation mutex exclusively, as FEX's own frontend does (`ThreadManager.h`). Their check of that is a
`try_lock()` inside an assertion macro, and with assertions disabled (this package) the macro still evaluates it: when
the caller does not hold the mutex, the check takes it and never releases it. `guest_cpu_invalidate_code` did not take
the mutex. The CPU self-test's last invalidation therefore left the mutex locked, and the next block compilation, which
takes the same mutex shared, waited forever: the memory self-test's first guest call. The mutex is not recursive, so
the same happens to any second compilation after an invalidation (a second CPU self-test in the same worker would also
have hung).

**Correction.** `guest_cpu_invalidate_code` takes the mutex with FEXCore's own signal-deferring guard
(`GuardSignalDeferringSectionWithFallback`) around both calls, the pattern FEX's frontend uses. FEXCore itself is
unchanged and is not rebuilt. A CPU self-test, "code change", now rewrites guest code twice after it ran and expects
each new value (FEX: 25 tests; the native backend skips the three that need FEXCore and runs this one). Guest execution
is not skipped and no test was removed.

**Step diagnostics.** The memory self-test now writes every step to the session log as it starts (`BEGIN step:
detail`) and when it ends (`PASS` or `FAIL` with milliseconds), straight to the file, so a killed worker still leaves its
last step. For guest execution it logs the code and data ranges with their host protections from `/proc/self/maps`, the
entry address, the argument, the expected value, the stack range and the return stub (`guest_cpu_call_info`), entering
and leaving guest code, the fault state, the guest-pointer-to-host call and each cleanup action.

**Reservation: 432 GiB reservable, 340 GiB reserved.** The device probe counts every free page in the PS4 user range
(0x10_0000_0000 to 0xFC_0000_0000); the runtime needs one contiguous range starting at 0x10_0000_0000 and takes the
longest such prefix with `MAP_FIXED_NOREPLACE`. On this phone the address space ends at 0x80_0000_0000, and the search, in 1 GiB steps, met a host
mapping in the GiB at 0x65_0000_0000: the prefix is 0x10_0000_0000 to 0x65_0000_0000, 340 GiB. The other 92 free GiB lie between host mappings above it (340 + 92 = 432) and are not reserved, so no host
mapping is replaced and the self-test confirms that a fixed guest mapping over host memory is refused. Guest addresses
stay 64-bit values; the guest-pointer-to-host step passes them unchanged.

**FEXCore and the runtime in one address space.** FEXCore allocates its code buffers, veneer space, thread stacks and
call-return stacks with `mmap` without a fixed address, so the kernel never places them inside the runtime's reservation,
and the runtime never maps over memory it did not reserve. Initializing FEXCore before the reservation (as in both
sessions) can only shorten the prefix, if the kernel placed some of FEXCore's memory inside the range; it cannot overlap
it, and it does not cause the hang. The reservation stays for the life of the worker process, so the launcher now retires the worker after the memory
self-test and the loader check (see [ANDROID_TESTING.md](ANDROID_TESTING.md#startup-safety)).

**Call-return stack balance.** FEX predicts guest returns with a call-return stack (x25), and every guest `ret` pops one
entry. `src/guest_cpu_fex.cpp` maps it with a `PROT_NONE` guard page on each side. An outermost host-to-guest entry pushes
the empty entry its final `ret` pops, as FEX's `ExecuteJITCallback` does, so x25 returns to where it started; nested
entries get their value back afterwards. Without that push each outermost call left x25 16 bytes lower, and a host thread
that calls the game often enough would run it off its map. An unbalanced entry is counted, and a guard fault from a JIT load
or store through x25 re-centres it and is counted too (`guest_cpu_stats`); any other fault reaches the fatal handler.

## ARM64 and x86-64 Android packages

| | arm64-v8a | x86_64 (development) |
|---|---|---|
| Role | the port | diagnostics and plumbing on x86-64 Android (BlueStacks, Android Emulator) |
| Guest code | FEXCore JIT, guest state per host thread | runs directly on the host CPU |
| Host functions | 16-byte x86 veneers trap to the JIT, SysV arguments converted to AAPCS64 | called directly; `GUEST_HOST_ABI` is `sysv_abi`, the Android x86-64 default |
| Guest traps (`hlt`, `int n`) | recorded and returned (`GUEST_FEATURE_CONTAINED_FAULTS`) | would end the process; the self-test skips that case |
| CPU features | FEX's emulated CPUID | the host's `cpuid` and `xgetbv` |
| GS base | the thread's emulated GS | not set by the backend; bionic keeps x86-64 TLS in `%fs`, so `%gs` stays free for a later loader |
| Executable memory | FEX code buffers plus one RWX veneer page | the self-test maps RW and switches to RX with `mprotect`; app processes may do this (the JIT permission ART and browsers use), not yet observed on a device |
| Page size | 4 KiB required | any |

The x86-64 package compiles `src/guest_cpu_native.c` and `src/guest_selftest.c` unchanged; no Win32 or glibc code is
in either (`mmap`/`mprotect`, `<cpuid.h>`), and both syntax-check against the NDK r30 bionic headers for
`x86_64-linux-android30`. Nothing about the PS4 loader, the desktop runtime or the TLS setup of
`src/runtime_thread.c` is part of the Android package. The x86-64 package has not been built or run yet.

## Hooks and patches under ARM64

Hooks keep their current design under the FEX backend:

```mermaid
flowchart LR
  Site[Guest site: jmp rel32] --> Stub[x86 stub in guest memory<br/>saves GPRs, flags, xmm0-7 to GuestRegs]
  Stub --> Veneer[x86 host-call veneer]
  Veneer -->|translator trap| Handler[ARM64 host handler<br/>reads and writes GuestRegs]
  Handler --> Stub2[stub restores registers<br/>runs or skips displaced bytes]
  Stub2 --> Back[jmp back to the guest]
```

- `guest_hooks_verify` and `guest_hooks_install` (`src/guest_hook.c`) stay as they are: they verify and patch guest
  bytes, which are x86 on every host.
- The only stub change: `mov rax, imm64; call rax` becomes a call to the handler's veneer. The `GuestRegs` layout is
  unchanged, so every feature handler compiles unchanged.
- All hooks are installed before the guest entry point runs and code pages are protected once
  (`protect` in `src/loader.c`); no code is patched afterwards. Translation therefore always sees the final bytes,
  which matches FEX's "no self-modifying code" configuration in the reference.
- Data patches (tables, constants, text) are unaffected by the backend.
- `src/lzcnt_compat.c` and `src/isa_emulate.c` are not installed on ARM64: the translator implements those
  instructions. Their x86-host behaviour is unchanged.
- Under a future AOT backend, each hook site would be a compiled call-out generated from the per-build site tables,
  with the enable decision made at runtime from settings, as the hook installers make it today.

### The desktop patches on Android (AND-19, AND-20)

`android/native/game_patches_android.c` runs the desktop loader's installers from `src/` in the desktop order, on the
sites `launcher/feature_sites.cpp` verifies, keyed by the same `TITLEID-version` build key; `dcp.ini` is read with the
video core's parser (`game_settings_android.cpp`). Hand-written stubs take handler addresses from
`guest_hook_handler_address`, and handlers that call a game function use `GUEST_CALL` (`src/guest_hook.h`), which is
the plain typed call on x86-64 hosts and `guest_hook_call` (FEX `guest_call`) under a translator. `guest_call` takes up
to 16 integer arguments (past the sixth on the stack) and `guest_call_xmm` adds float and double arguments in xmm0 to
xmm7; a nested call (guest, host, guest) enters with the SysV stack alignment. The guest CPU self-test and
`dcp-guest-hook-call-tests` cover both paths.

| Desktop feature | Android |
|---|---|
| Exit Game (title row), Skip Intro, Unlock Gallery, Japanese Menu Buttons, Story and Tutorial skip offers, Unlock Labyrinth and Ultimate Tower, startup save, item attack cap and Kraken fixes, PS Vita Direct Touch, native frames, cheats, AI Companion Cooking, render resolution and aspect ratio, Boss Battle (offline) | shared installers |
| Advanced Camera, True Ultrawide, True Aspect Ratio, Character Highlight table | shared, `-Gpu` packages only |
| Online Play (platform report, party, party pass guard), Early Story Online, Comms Wheel, Boss Battle Online and statistics, Combat Statistics, online cheat restrictions and Save Integrity | shared, `-Gpu` packages only: the desktop network stack (`src/net/`, `runtime_online`) over OpenSSL's static `libssl`, with the platform reported as `Android` and the system CA directory as the trust store |
| Menu & Subtitles translations (Brazilian Portuguese, English on Japanese builds, Russian, Korean), Voice Language | shared, `-Gpu` packages only: the launcher's translation tables are embedded as on the desktop and the same installers run |
| Character editor appearances and overrides | shared, `-Gpu` packages only: `install_custom_appearance` and `install_character_overrides` with the appearance runtime (`launcher/appearance_runtime.cpp`, `launcher/wizard_hood.cpp`) over libpng 1.6.58; the weapon-name call goes through `GUEST_CALL` |
| LZCNT rewrite, crash dumps, log rotation, Discord presence | desktop host concerns: FEX provides LZCNT, Android logs faults itself |

Every desktop installer is in the table at the top of `game_patches_android.c`, and `tests/android/android_package_tests.ps1`
fails when the desktop loader gains one the table does not classify. The boot report starts with a summary: build key,
patches applied, the ones wanted but unavailable, the desktop features Android lacks, audio backend, Direct Touch,
save folder and graphics driver.

Exit Game stops the boot after any save in progress, and the game screen returns to the launcher.
It is the title row, the game menu's Exit Game entry and the controller exit shortcut (L1 + R1 + Options held for two
seconds on one player's gamepad, when Controller Exit Shortcut is on), all through `dcpgpu_request_close` as on the
desktop. The Comms Wheel opens from its controller shortcut on player 1's gamepad or the on-screen controls (View/Back
is the touchpad button), and from the game menu while an online room allows it.
The settings these patches read come from `dcp.ini` in the app's game folder, written by the shared in-game Options
overlay. On Android it opens from the touch overlay's game menu (Options), the L3+R3 chord on the virtual or a
physical pad, and closes with Back. Its rows take taps, drags scroll the list, and text fields use the system
keyboard; game input is neutral while it is open. Rows Android hides are listed with their reason in
`tests/android/android_package_tests.ps1`: window mode, title bar counters and mouse rows (platform). Controller
Rumble drives each player's gamepad vibrators. Online Play, its name and the other launcher settings are set on the
launcher's pages, as on the desktop.

## Launcher

Packages with the video core (`-Gpu`) open the desktop launcher (`launcher/launcher.cpp` and every page and model it
uses), not an Android rewrite. `LauncherActivity` runs it in its own `:launcher` process on EGL and OpenGL ES 3
(`android/native/launcher_host_android.cpp`, Dear ImGui's GLES 3 backend), with touch, the system keyboard, a
physical keyboard and gamepad navigation. Play starts `GameActivity`; when the game ends the launcher opens again.
On a phone the launcher is drawn about 15% larger than before, bounded by the screen density. The system keyboard
does not resize the launcher: the scale stays and the edited field is moved above the keyboard.
Android-only code is limited to the host, input, the HTTPS backend (`android/native/http_android.cpp`, OpenSSL over
sockets with the system CA directory, the same contract as TRG's downloads) and lifecycle. The pages are the
desktop's: Home and Community, Online (Online Play, name, lobby and friends), Leaderboards, Trophies, Character editor
and Inventory, Saves (backups, import, export, restore), game files and versions, Settings, Bug reports and Updates.
Launcher rows hidden on Android are platform rows only (window mode and size, monitor, renderer and graphics card,
frame rate and resolution in the window title, keyboard, mouse and touchscreen bindings, keyboard footer hints), listed in `tests/android/android_package_tests.ps1`. The updater reports a
new release; on Android the APK is installed by the user. The Play page's **Game files** row installs through the
system picker, without All files access: **Install game...**, **Reinstall game...** and **Install update...** each
offer a PKG file or an extracted folder. A PKG is read through the descriptor the picker grants; a folder is first
copied into the app (with progress and **Cancel** in the same row) and installed from that copy, which is removed when
the launcher closes. Installed versions are managed on the same page. **About > Recovery tools** (also offered when the
launcher cannot start) opens the Android recovery screen: installed game information and check, device diagnostics,
the Vulkan capability report and log export; it installs nothing. The development screen exists only in packages built
without `-Gpu`. A **Hide keyboard** button sits above the soft keyboard; Back hides the keyboard first, keeping the
typed text, and otherwise goes back. The Android screens, the touch menu and the install progress follow the launcher
language (English or Português (Brasil)); the game text and voice languages are separate settings.

The launcher sees a running game through `<game>/user/.game-running`, locked while the game boots and runs. Before it
reads saves, it puts back any save a stopped game left mid-save (the same journal code the game's mount uses), so a
save it shows, backs up or replaces is never half-written and a replacement is not undone by the next mount.

## Memory

- **Guest ranges.** `runtime_memory_reserve` reserves the PS4 user range 0x10_0000_0000 to 0xFC_0000_0000 with
  `MAP_FIXED_NOREPLACE`. Under in-process FEX, guest addresses equal host addresses, so the range must exist in the
  host process. That requires a kernel with at least 40 bits of user address space; on a 39-bit (512 GiB) kernel the
  top of the range does not exist. uncharted-android keeps the same range on ARM64 and ships a probe that tries to
  reserve it, which suggests its supported devices provide at least 40 bits (inference, not verified here). If the
  test device has 39 bits, the runtime must either confine the guest to what fits (if the game's actual mappings
  allow it) or translate addresses, which in-process FEX does not do.
- **39-bit kernels (AND-05).** The first physical device has a 39-bit (512 GiB) user address space: of the 944 GiB
  range, 432 GiB are reservable, 16 GiB are taken by Android's own mappings near the top, and 496 GiB do not exist.
  - *Evidence of what the game needs (confirmed on the desktop):* guest placement is first-fit upward from
    0x10_0000_0000 (`find_free`), and in all 252 local desktop run logs every guest mapping, direct, flexible or
    reserved, lies within the first GiB above that address. No fixed mapping above it was seen. The game's memory
    total is about 5.5 GiB (5056 MiB direct, 448 MiB flexible).
  - *Options considered:* (A) confine the guest to the reservable lower part; (B) translate guest addresses, which
    in-process FEX does not do and which would break the 40-bit GPU address fields; (C) a different kernel, which the
    user cannot choose; (D) reserve lazily per mapping, which lets host allocations interleave with guest ranges.
    A is the only one compatible with in-process FEX and the GPU's 40-bit fields.
  - *Implemented (A), not run on Android:* `runtime_memory_reserve` still reserves the whole range first. Only when
    that fails with `ENOMEM` (the range ends beyond the address space; a host mapping inside it gives `EEXIST`, which
    remains fatal) does it reserve the largest prefix that fits, searched in 1 GiB steps with `MAP_FIXED_NOREPLACE`
    and at least 64 GiB. Guest mappings, protections and hints are confined to that prefix; a fixed mapping above it
    fails with `NO_MEMORY` and a log line, and is never placed over memory the runtime does not own; a hint above it
    restarts the first-fit search at the bottom. Hosts with 40 or more bits, and Windows, behave as before.
  - *Remaining blockers:* the memory manager is in the Android package since AND-06 (with a self-test on the device,
    not yet run), but the rest of the runtime is not, so this has not run with the game on any narrower address space; the Linux test (`test_narrow_address_space` in `tests/runtime_tests.c`)
    simulates the `ENOMEM` with `RLIMIT_AS`, not a 39-bit kernel. Once reserved, the range cannot receive host allocations,
    but Android mappings already present low in the range when the reservation is made (Java heap, graphics driver,
    FEX JIT) shorten the prefix; how much remains in a running app is unverified on the device. The device probe keeps listing the missing range as a blocker until the game runs.
- **Low host memory.** `runtime_low_map` already maps host objects for the guest below `USER_MIN`, and the guest image
  itself is allocated there (`allocate` in `src/loader.c`). The Linux build also relies on a non-PIE executable and
  `mallopt(M_ARENA_MAX, 1)` plus `M_MMAP_THRESHOLD` to keep the general heap low. Those are glibc options that
  Bionic's allocator is not expected to honour (to confirm against the NDK headers in phase 03), and Android code is
  position-independent, so every host allocation that the guest can store in a
  40-bit field must move to `runtime_low_map`. Finding them is phase 03 work.
- **Direct memory pool.** 5056 MiB of `memfd` backing plus a 1 GiB flexible span, with hole punching
  (`fallocate(FALLOC_FL_PUNCH_HOLE)`). Bionic exposes `memfd_create` from API 30. Physical use is lower than the
  reservation, but the phone's free memory and the low-memory killer decide whether it survives; untested.
- **Measured memory.** Every sixth heartbeat (30 s) the game log gets a `game boot memory` line: reserved address space
  (`VmSize`, mostly the guest range and driver reservations, not memory in use), resident memory split into anonymous,
  file-backed and shared (`VmRSS`, `RssAnon`, `RssFile`, `RssShmem`) and `Pss`. A figure near 3 GB in a task manager is
  usually resident plus shared graphics memory; read these lines to tell guest memory, the translator's JIT and the
  driver apart before changing any cache size. The game screen also logs the system's trim requests.
- **Translator memory.** The FEX JIT needs writable and then executable anonymous memory. Android permits this for an
  app's own anonymous mappings; SELinux forbids executable file-backed writable mappings (`execmod`), which an
  in-process JIT does not need. Untested on the device.

## Signals and faults

- GPU page tracking (`dcpgpu_handle_fault`) protects guest memory and reacts to write faults. Under FEX the faulting
  instruction is translated code, so the handler must decode the ARM64 `ucontext` (fault address from `siginfo`, the
  write flag from the ESR record) and return so the translated instruction retries. FEX installs its own handlers;
  the runtime's handler must chain with them, as uncharted-android does through its signal-forwarding call.
- `gpu/shadps4/common/signal_context.cpp` needs a Linux ARM64 branch; it has `#error` for it today.
- Watchdog and crash dumps (`SIGUSR2`, `SIGALRM`, `fault` in `src/loader.c`) read guest `rip` and `rbp` from the host
  context. Under translation they must read the guest state from the backend instead.
- `SIGILL`-based instruction emulation is not used on ARM64 (see above).

## Timing

`sceKernelReadTsc` and `sceKernelGetTscFrequency` (`read_tsc` and `tsc_frequency` in `src/runtime_kernel.c`) read
`__rdtsc` and calibrate it against `CLOCK_MONOTONIC`. Under FEX, guest `rdtsc` returns the ARM64 virtual counter
(`CNTVCT_EL0`) scaled by FEX's `TSCScale`, with frequency `CNTFRQ_EL0` scaled the same way. The ARM64 runtime must
return that counter and frequency, so that guest code mixing `rdtsc` and the kernel calls sees one clock. The native
x86 path is unchanged.

## Host code portability

Beyond the CPU boundary, ordinary host C and C++ code must be checked for:

- `char` signedness (unsigned by default on ARM64, signed on x86-64). Code that stores negative values in `char`
  must use `signed char`; byte parsers must not rely on sign extension. Compile with `-fsigned-char` only if an audit
  shows it is needed, and record why.
- Floating-point contraction: Clang may fuse multiply-add on ARM64, changing low bits. Host code that must match the
  desktop builds bit for bit (save checksums, online state comparisons) is compiled with `-ffp-contract=off` or
  audited.
- Unaligned access and strict aliasing: tolerated by ARM64 hardware for normal loads, but undefined behaviour in C
  still matters to the optimiser.
- `long double` is 128-bit IEEE on ARM64 Linux and 80-bit x87 on x86-64; host code must not use it for values shared
  with the guest.
- Memory ordering: ARM64 is weakly ordered. Host code shared between threads already uses locks and atomics; plain
  flags polled across threads must become atomics. Guest code ordering is the translator's responsibility (FEX
  provides TSO emulation options; their performance cost is measured in phase 07).

Whether the game's online simulation requires bit-identical floating-point results across peers has not been
established. The online protocol is believed to synchronise state rather than inputs, which would make cross-host
floating-point differences harmless; this is an inference to verify in phase 11 ([ANDROID_ONLINE.md](ANDROID_ONLINE.md)).
