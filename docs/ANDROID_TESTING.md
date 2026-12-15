# Android testing

Status: **the ARM64 package was built and installed on BlueStacks (AND-03), where it crashed during FEXCore
initialization (see [ANDROID_ARM64.md](ANDROID_ARM64.md#bluestacks-crash-and-03)). The self-tests later passed on a
physical phone ([ANDROID.md](ANDROID.md#summary-of-findings)).** The desktop test runners are `tools/test.ps1` (Windows,
and Linux through WSL) and `tools/build.sh --test` / `--test-only` (Linux); see [LINUX.md](LINUX.md) ("Verification").

## Android launcher unit tests (AND-03)

`tests/android/AndroidDiagnosticsTests.java` tests the pure Java parts of the launcher on a desktop JDK: session-log
names, numbering and the newest-10 rotation (only matching files are ever deleted), the line format of appended
blocks, export order and content (current, then previous sessions; a missing session log is reported, never an empty
file), and the execution environment classification including contradictory evidence and ELF header parsing. It runs
in an isolated temporary directory with a 30 s watchdog. `tools/test.ps1` (step "Android diagnostics tests") and
`tools/build.sh --test` compile it with `javac` and run it; both skip it when no JDK is installed.
`tests/android/DeviceDiagnosticsTests.java`, run by it, covers Share Device Diagnostics: the run summary (time on screen
only in the foreground and after the first frame, the histogram, damaged files, the newest-10 rule), the outcome names,
a GPU record older than the run being ignored, configured versus actual driver, unavailable and out-of-range device values
left out, the report's JSON and the pending queue. The launcher tests (`TestDeviceReports`) cover the default-off setting,
the sender's queue (malformed, expired and foreign files removed, batches of 10, answered reports removed, a limited lobby
keeping them, Off discarding only report files) and the Worker tests (`server/lobby/test/device_diagnostics.test.js`) the
lobby side.

## Synthetic CPU self-tests (implemented in phase 02)

`src/guest_selftest.c` holds hand-encoded x86-64 routines (no game code), run through `src/guest_cpu.h` and compared
with C models of the same computation. The byte encodings were checked with Capstone; the results have not been
executed on any backend yet.

| Test | Routine | Model or expectation |
|---|---|---|
| integer arithmetic | `mov/imul/add/xor/shl/sub` | `(((a*b+0x1234)^a)<<3)-b` for three input pairs |
| register preservation | direct `call` to a routine that clobbers and restores `rbx`, `r12` | `a+b` |
| stack push/pop | `push imm`, `push`, `pop`, `lea` | `0x11 + 2a` |
| branches | counted loop, signed `cmp/jge` | sum 1..100, empty loop, signed maximum |
| indirect call | `lea rip+n`, `call rax` | `3a+7` |
| memory | qword, dword, byte stores and loads | value and buffer contents |
| scalar double (SSE2) | `cvtsi2sd/mulsd/divsd/addsd/sqrtsd` | bit-exact against C |
| SSE4.1 | `paddd/pmulld/pshufd` | lane values |
| AVX 256-bit | `vaddps/vmulps/vperm2f128` on `ymm`, `vzeroupper` | lane values |
| MOVBE | load and store | byte-swapped values |
| LZCNT | non-zero and zero inputs | 63, 64, 8 |
| BMI1 | `andn/blsr/tzcnt/bextr` | C model |
| x87 | `fld/fmulp/fld1/faddp/fsqrt/fst/fistp` | 7 and 7.0 |
| `lock xadd`, `rdtsc`, `cpuid` leaf 1 | atomics, time stamp counter, CPUID | old/new value; monotonic; SSE4.1 and MOVBE bits agree with the backend's feature report |
| guest -> host call | guest calls a host function (integer args; a double in `xmm0` plus an integer) | `fn(a,3)+a`; bit-exact double |
| host -> guest (nested) | guest -> host -> guest -> host | `4a+3` |
| controlled termination | `hlt` in the middle of a routine | reported as `GUEST_FAULT_STOPPED` at that `hlt`, and the same thread then runs guest code again (FEX only; skipped natively, where a guest `hlt` would end the process) |
| general protection fault (AND-05) | `cli` | reported as trap 13 at the `cli`, never as a return (FEX only) |
| unbalanced return (AND-05) | pushes one extra qword and returns into the exit stub | reported as `GUEST_FAULT_UNBALANCED` (FEX only) |
| code change (AND-06-FIX) | rewrites a routine twice after it ran, invalidating the code each time | the new value each time (0x1111, 0x2222, 0x3333); a second compilation after an invalidation is what hung in AND-06 |
| concurrent guest threads (AND-05) | 4 host threads x 250 calls of the integer routine and of a guest -> host call | every result correct on every thread |

A feature the backend does not offer (for example AVX on a native CPU without it) is reported as SKIP with the
reason, never as a pass. A guest trap during any test is a FAIL with the trap number and address.

Expected totals: 25 pass on FEXCore (arm64-v8a); 22 pass and 3 skipped on the native x86-64 backend (24 and 21 before
AND-06-FIX). On the Realme 10
the AND-03 package reported 0 passed, 21 failed, all with `guest trap 13 (error 0)` at the exit stub; the cause and
the correction are in [ANDROID_ARM64.md](ANDROID_ARM64.md#first-physical-arm64-device-realme-10-and-05).

Where they run:

- **Desktop**: `dcp-guest-cpu-tests` (`tests/guest_cpu_tests.c`, native backend), registered in `tools/test.ps1` (the
  test list and the Ninja target list) and `tools/build.sh` (target list and `run_test`). Implemented and integrated;
  not compiled or run yet.
- **Android**: the development launcher's "Run CPU self-test" button runs the same routines in the `:native` worker process
  (FEXCore on arm64-v8a, native on the x86-64 development package, refused with a reason without FEXCore) and logs the result;
  "Export diagnostic log" saves it.

**Unicorn** is not installed in the project's Python environment (Capstone is). A differential lane under Unicorn
would need, in the project venv only:

```powershell
.\.venv\Scripts\python.exe -m pip install unicorn==2.1.4
```

No Unicorn test exists yet; none is skipped silently.

## Startup safety

Opening the launcher runs no native code. The launcher process never loads `libdcp_android.so`; it collects only Java
facts (build, package, device, Android version, execution environment) and opens the session log. Every native
operation is a button, and runs in a separate process, `<application id>:native`:

- `NativeWorkerService` (bound for one operation at a time) runs device diagnostics, CPU backend initialization, the CPU
  self-test, the Vulkan capability report and the imported game check on a fresh thread with an 8 MiB stack;
- `VulkanSmokeActivity` runs in the same process and returns its result to the launcher.

A native crash ends only that process. The launcher reports the failed operation ("the native worker process ended
during ..."), asks the system for the recorded exit (`ApplicationExitInfo`: reason, signal, description) and accepts
the next operation, which starts a new worker process. Faults are never caught and resumed inside the crashed process.

While an operation runs, the launcher shows its name and elapsed time against its deadline, disables the other
operation buttons and enables "Cancel the running operation". The deadline is enforced by the launcher process, not by
the worker: 30 s for device diagnostics and CPU initialization, 60 s for the CPU and memory self-tests, the Vulkan
report and Boot game, 180 s for the loader check and 300 s for the imported game check and Installed Game
Information. The game installs (Import PKG, Import Game Folder, Import Prepared Game, all in the worker) and the Vulkan
smoke test (its own screen, ended with Back or "Finish test") have no deadline. Cancel asks an install to stop at its
next buffer, remove its staging and keep the previous installation; if it has not ended after 15 s, or on a second
Cancel ("Stop the installer now"), its worker process is stopped as for other operations.

A timeout, a cancel and a worker crash are reported separately (`TIMED_OUT`, `CANCELLED`, `WORKER_ENDED`), with the
elapsed time and the last line the worker wrote to the session log. On a timeout or a cancel the launcher unbinds,
stops the worker process (only this app's `:native` process, never the launcher), waits until it is gone (at most
5 s, shown as "Replacing the native worker process") and then enables the buttons again; the next operation starts a
new worker. A result that arrives after a timeout or a cancel is ignored. After a completed guest memory self-test or
loader check the worker is also retired, so the next operation never inherits their guest range reservation.

On an ARM64 package translated by a native bridge (see below), "Initialize CPU backend" and "Run CPU self-test" ask for
confirmation first, because FEXCore crashed there.

## Execution environment detection

The launcher classifies where it runs, shown at the top of the screen and in the log:

| Result | Evidence |
|---|---|
| ARM64 Android device (native) | arm64-v8a package, Java VM `aarch64`, `/proc/self/exe` ELF machine AArch64 |
| x86-64 Android (native development package) | x86_64 package, Java VM `x86_64`, `/proc/self/exe` x86-64 |
| ARM64 package translated on an x86 Android system | arm64-v8a package, but the VM and `/proc/self/exe` are x86-64 or x86 |
| Unknown | missing or contradictory evidence |

The Java VM is never translated, so its architecture and the ELF header of its own executable name the real CPU.
Manufacturer, model, `Build.SUPPORTED_ABIS` and `uname` are not used for the decision: BlueStacks reported "samsung
SM-S908E", a Qualcomm `/proc/cpuinfo` and `uname` machine `armv8` to the translated library, while the tombstone said
`ABI: 'x86_64'`. A physical ARM64 device always has an AArch64 VM and executable, so it cannot be classified as
translated. When translation is detected the launcher shows a warning that recommends the x86-64 development package.
The device report also records the `ro.dalvik.vm.native.bridge` property (informational only).

## Diagnostic log and export

- The launcher creates the numbered session log `files/logs/dcp_android_NNN.log` (newest 30 kept, same names as
  before) in `onCreate`, before anything native, and writes the build, device and environment facts and the system's
  recent process-exit history to it.
- The launcher, the worker's Java side and the native library append to that one file (`O_APPEND`, one write per
  line), with the source in each line: `[launcher]`, `[worker <pid>]`, `[native]`. Every write reaches the kernel
  immediately, so it survives a crash of the writing process.
- Each native operation is bracketed by `BEGIN <operation>` / `END <operation>` from the worker and by `... : begin`
  lines from the native code before the risky call (`device probe`, `guest CPU init`, `guest CPU self-test`,
  `Vulkan probe`); a crash leaves the last `BEGIN` without its `END`. The native fault handler appends
  `FATAL signal ... address ... pc ...`. Logcat (tag `DCP`) gets the same lines.
- "Export diagnostic log" runs in the launcher on its own thread, independent of the worker: it works before any
  native operation, while one is running and after a worker crash. The file contains the header (facts and process
  exit history), the current session log, the three previous session logs (the crashed sessions of earlier launches)
  and this app's logcat (at most 3000 lines, stopped after 5 s). The result line says how many bytes were written; a
  failure is shown as `FAILED: ...`. Cancelling the file picker says that nothing was written.
- Every game run has its own numbered log, opened by the launcher just before Play. Its header names the run, the
  build fingerprint and the launcher log it came from; the native library adds its own `BuildId`. Logs are on by
  default; the newest 30 are kept and the folder is held under 64 MiB (the two newest always stay).
- When the game ends, the launcher appends an `[outcome]` block to that run's log: `failed: yes|no`, the game screen's
  own result and the system's exit record (`ApplicationExitInfo`: reason, signal, memory at exit), plus the crash
  summary from the tombstone or the head of the ANR trace when the system kept one. Android often keeps no tombstone
  for an app's native crash; the block then says the details are unavailable. A run that ended while the launcher was
  not running gets its outcome the next time the launcher opens.
- While the game screen is open it logs a heartbeat once a minute (seconds, frames, resident memory, foreground or
  background) and one line when no frame arrives for 15 s in the foreground, then one when frames resume. The
  heartbeat never stops the game, so a freeze is reported, not ended.
- Each log also carries a device section measured by the system (Android release and API, manufacturer and model, SoC
  where the system reports it, GPU, cores, memory, display mode and density, APK version). A value the system does not
  report is written as such, never guessed.
- The Bug Report page lists the newest ten Android game logs, preselects the newest run that ended abnormally and
  rescans when the page is opened again after a crash. A log larger than the 64 KiB report limit keeps its session
  facts from the start, followed by the end of the log.
- The logs contain device and build facts and app-private paths; no account names, serial numbers, device
  identifiers, tokens, user folder contents, saves or game data.

### Collecting logs over USB (AND-05)

From the repository, with the phone connected and USB debugging allowed:

```powershell
.\tools\android-logs.ps1
```

- `adb` is found through `ANDROID_HOME`, `ANDROID_SDK_ROOT`, the default SDK folder or `PATH`. A physical USB device
  is preferred; `-Serial <serial>` picks one of several, `-Emulator` picks an emulator.
- Release (`io.github.dragonscrownpropc`), Debug (`.dev`) and x86-64 (`.dev.x86_64`) packages are detected. One
  installed package is selected automatically; several are offered as a numbered list with configuration, version, ABI
  and running processes (Enter collects all). `-Package <id>` names one without asking. The game does not have to be
  running.
- Persistent session logs are read from the first of these that has them: `run-as` (Debug packages),
  `Android/data/<package>/files/logs`, and `Download/DragonsCrownProPC/Logs/<package>/`.
- Release packages are not debuggable, so the app keeps copies for collection: the newest 10 session logs and the GPU
  driver records. The copies are updated every few seconds while the app runs and completed after a game or at the next
  launcher start, so a crash loses at most the last seconds until then. They pass the Bug Report's privacy filter; the
  private originals are not changed.
  - The `Android/data` copy is automatic. Some devices may still deny it to adb.
  - The `Download` copy is off by default: launcher Settings, "Open recovery tools", "Log copy for USB (Download)",
    then return to the launcher. Other apps that open Downloads can read it. Turning it off removes the copy.
- A file is counted as recovered only when it was read whole. A refused read is reported as unavailable or failed; what
  arrived of a broken read is saved as `.partial` and not counted.
- Exported logs: `Download/dcp-android-diagnostics*.txt` written by "Export diagnostic log" (same recovery tools), only
  when the file names the selected package. It is the way to get the session logs of an APK built before these copies.
- Also collected for every package: the app's own logcat lines (`--uid`), crash-buffer entries of its processes,
  system and event lines naming it, the system's recorded exits and saved crash reports. Diagnostic images are copied
  from Debug packages only.
- Output: `build\logs\android\android_NNN\<package>\`, a new numbered folder each time (earlier collections are never
  overwritten), plus `summary.txt` with the device, the package's version, configuration and build fingerprint, what
  was recovered, what was unavailable and why, and the size and SHA-256 of every file. Credential-like values are
  redacted. The script prints the paths and exits with an error only when no log of the app could be collected.
- It reads only. It does not clear logcat, install, uninstall, start, stop or restart anything, does not request
  root, reads nothing in `Download` except the log copy and the exports above, and uploads nothing.
- Logcat is a ring buffer: collect soon after a problem.
- **Archive (AND-06).** After `summary.txt` is written, the collection is also packed into
  `build\logs\android\android_NNN.zip` next to its folder, and the script prints `Archive: <path>`. A number whose
  folder or archive already exists is skipped, and an existing archive is never replaced.
- **Summary wording (AND-06).** An empty crash buffer, or an empty system or event selection, is normal and listed
  under `notes:`. Under `problems:` each failure is one of: `permission denied` (for example a package that is not
  debuggable for `run-as`), `missing` (a required file such as the session log is absent or empty), or
  `collection failed` (adb returned an error). `problems: none` means everything required was read.
- **System lines (AND-06).** Lines are kept only for the app's processes and lines naming the package, as before; in
  them, dotted names of other packages and components become `<other-package>` (this project's names and Android's
  own `android.*`, `com.android.*`, `java.*`, `javax.*`, `dalvik.*` stay), and lines over 1000 characters are cut.
  Host-side tests: `tests/android/android_logs_tests.ps1` (in `tools/test.ps1` and `tools/build.sh`).
- **Build identity.** `summary.txt` also names the build fingerprint found in the newest session log and its Java and
  native check, the SHA-256 of the APK installed on the phone (`pm path`, then `sha256sum` on the device), and whether
  it equals the local `build\android\apk\<apk>.build.txt` record written by the build (see
  [ANDROID_BUILD.md](ANDROID_BUILD.md#build-fingerprint-and-stale-outputs)).

Cause of the empty export in the first package: the export ran through the same single worker thread as the native
probes and was skipped without a message whenever the launcher was "busy" (the automatic startup probe set that flag),
while the system file picker had already created the destination file with zero bytes; and the Java session text
lived only in memory, so a crash lost it. The exact sequence on the tester's device is not in the available log.

## Manual tests (AND-03 packages)

Build both packages (`.\tools\build-android.ps1 -Fex` and `.\tools\build-android.ps1 -Abi x86_64`) and install both;
they coexist. On BlueStacks:

1. **x86-64 package, startup.** Start "Dragon's Crown Pro PC (Android dev x86-64)". Expect the facts block with
   `execution environment: x86-64 Android (native development package)` and no warning. Nothing else runs.
2. **x86-64, export before native code.** "Export diagnostic log" at once. Expect `written: N bytes`; the file starts
   with the header and contains `launcher started; no native code runs until a button is used`.
3. **x86-64, each button once, in this order:** "Device diagnostics" (expect `process abi: x86_64`, the native bridge
   property, and the x86-64 development note under blockers), "Initialize CPU backend" (expect
   `native x86-64: initialized`), "Run CPU self-test" (expect one PASS/SKIP line per routine and
   `N passed, 0 failed, M skipped`; "controlled termination" is a SKIP by design), "Vulkan capability report",
   "Vulkan smoke test" (press Back to stop; expect a frame count or an error), then "Export diagnostic log" again.
4. **ARM64 package on BlueStacks.** Start "Dragon's Crown Pro PC (Android dev)". Expect the translation warning and
   `execution environment: ARM64 package translated on an x86 Android system`. The launcher must stay open.
5. **ARM64, crash containment.** "Device diagnostics" (expected to work, as before). Then "Initialize CPU backend",
   confirm "Run anyway". Expected: the launcher stays open and shows `FAILED: the native worker process ended during CPU
   backend initialization ...`, followed about 1.5 s later by the exit the system recorded (expected: native crash,
   status 11). Then press "Vulkan capability report" to confirm that a new worker process starts.
6. **ARM64, export after the crash.** "Export diagnostic log". The file must contain `BEGIN CPU backend
   initialization`, `guest CPU init (FEXCore JIT (ARM64)): begin` with no `END` after it, the process exit history
   and the logcat section with the `Fatal signal 11` line.
7. Close and reopen the ARM64 launcher, export again: the previous session (with the crash) appears as
   `previous session dcp_android_NNN.log`.
8. **Import.** In either package, "Import prepared game folder" with a copy of the desktop launcher's `game` folder,
   which runs "Check imported game" afterwards; "Boot game" must answer that PS4 executable loading is not
   implemented.

Attach both exported files to the report. On a physical ARM64 phone repeat steps 4 to 8 with the ARM64 package: there
no warning may appear and "Initialize CPU backend" runs without confirmation; that is the first real FEXCore test.

## Manual tests (AND-05 package, physical ARM64 phone)

Build with `.\tools\build-android.ps1 -Fex`, install with
`adb install -r build\android\apk\dragons-crown-pro-pc-android-arm64-v8a-debug.apk`, and collect with
`.\tools\android-logs.ps1` after the steps.

1. **CPU self-test.** "Initialize CPU backend", then "Run CPU self-test". Expect `24 passed, 0 failed, 0 skipped`,
   with "controlled termination", "general protection fault" and "unbalanced return" passing, and no line with
   `guest trap 13` at the exit stub. Run it a second time in the same worker: same result.
2. **Device diagnostics.** Expect the 39-bit line and the PS4-range blocker, now saying how much the runtime would
   reserve. The blocker stays until the game runs.
3. **Vulkan smoke test, plain.** Start it. Expect moving colored bars and a counting frame number in the top-left
   corner. After about 60 s of visible time it ends by itself and shows the result: presented frames, recreations
   and the readback line `verified: N of N pixels match`.
4. **Interruptions.** Start it again; when ColorOS shows its security check (or at any time), switch away with Home,
   return, pull the notification shade down and up, and rotate the phone if the activity allows it. Expect the
   pattern to resume each time with the counter continuing, pauses and recreations counted in the result, and no
   black screen.
5. **Back and Finish.** Start it, press Back: the result appears at once and the launcher gets it. Repeat with the
   "Finish test" button.
6. Collect the logs and attach the `android_NNN` folder.

## Manual tests (AND-06 package, physical ARM64 phone)

Build with `.\tools\build-android.ps1 -Fex`, install with
`adb install -r build\android\apk\dragons-crown-pro-pc-android-arm64-v8a-debug.apk`, and collect with
`.\tools\android-logs.ps1` after the steps.

1. **CPU self-test.** "Initialize CPU backend", then "Run CPU self-test": `24 passed, 0 failed, 0 skipped`, as in
   AND-05 (regression check; the backend did not change).
2. **Guest memory self-test.** "Run guest memory self-test". Expect `PASS` on every line, `0 failed, 0 skipped`, a
   reservation ending below the PS4 range end on this 39-bit phone, and guest access passing on FEXCore. Run it a
   second time in the same worker: same result, and the cleanup line shows the same mapping counts.
3. **Loader check.** Import the prepared CUSA10454 1.00 USA folder, run "Check imported game", then "Loader check".
   Expect `loader check: image loaded and linked up to the entry point (not executed)`, the import table per
   library, and the list of what blocks running the entry point. On any other build the check stops at the build
   identity.
4. **Vulkan smoke test, landscape.** Start it holding the phone in landscape. Expect the frame counter in the
   top-left corner to read upright and the bars to move from left to right, for the full 60 s. The result should show
   `recreations: out of date 0, extent 0, transform 0` (or very few), presentations close to the acquired frame count, `preTransform` equal to the surface
   transform (0x2 on this phone in its usual landscape) and the readback `verified: 36864 of 36864`.
5. **The other landscape.** Start it again and turn the phone 180 degrees during the run. Expect the counter to stay
   upright, and exactly one recreation by transform (or by extent if the system passes through portrait) per turn.
6. **Interruptions.** Home and back, the notification shade, and Back or "Finish test", as in AND-05: no black screen,
   pauses counted, no recreation loop (a loop ends the test with "swapchain recreation loop").
7. Collect the logs: the printed `android_NNN.zip` holds everything; check that `summary.txt` says `problems: none`.

Result on the Realme 10 (`android_002.zip`, sessions `dcp_android_003.log` and `dcp_android_004.log`): the CPU
self-test passed 24 of 24 both times; the guest memory self-test then stopped responding in the same worker process,
right after mapping its guest code and data pages (`mapped direct memory 0x1000004000, size=16384, prot=0x3`), and the
launcher stayed busy until the app was removed from the recent apps. The cause and the correction are in
[ANDROID_ARM64.md](ANDROID_ARM64.md#guest-memory-self-test-hang-on-the-device-and-06-fix).

## Manual tests (AND-06-FIX package, physical ARM64 phone)

Build with `.\tools\build-android.ps1 -Fex`, install with
`adb install -r build\android\apk\dragons-crown-pro-pc-android-arm64-v8a-debug.apk`, and collect with
`.\tools\android-logs.ps1` after the steps.

1. **The failing sequence.** "Initialize CPU backend", "Run CPU self-test" (expect `25 passed, 0 failed, 0 skipped`;
   the new "code change" test rewrites guest code twice and must see each new value), then "Run guest memory
   self-test" in the same worker. Expect it to finish within a second or two with `0 failed, 0 skipped`, and the
   session log to show a `BEGIN` line and a `PASS` line with milliseconds for every step, including
   `BEGIN guest access` (entry address, stack, return stub, expected value) and `PASS guest cleanup`.
2. **Run both again.** "Run CPU self-test" twice in a row, then the memory self-test twice in a row. Same results;
   after each memory self-test the result ends with "worker process N retired", and the next operation names a new
   worker pid in the log.
3. **Cancel.** Start "Loader check" (or the memory self-test) and press "Cancel the running operation" while it runs.
   Expect `CANCELLED`, the last milestone, "worker process N was stopped", a few hundred milliseconds of "Replacing the
   native worker process", then all buttons enabled. Run "Device diagnostics": it must work in a new worker.
4. **Timeout (only if something hangs).** Wait for the deadline instead: expect `TIMED_OUT after 60 s` with the last
   milestone naming the step that hung, then the same recovery as for Cancel. Attach the logs.
5. **Earlier checks.** The AND-06 steps 3 to 6 above (loader check, smoke test in both landscapes, interruptions).
6. Collect the logs and attach the `android_NNN.zip`.

## Game installation tests (AND-07)

- **`dcp-android-install-tests`** (`tests/android_install_tests.cpp`, desktop, links the desktop installer): the seven
  stage names and the mapping of every desktop installer phase to them; the `prepared/` and `image/` roots; the
  metadata of every layer of all eight supported builds (title ID, content ID, region, version, base or update) and
  the Android runtime status of each; unsupported titles, versions and malformed `param.sfo`; a file that is not a
  package; a package whose header records 5 GiB on a short file (64-bit sizes, refused as incomplete); a header-only
  package (identified, then refused) leaving the installed JP build valid; an empty folder; a folder install cancelled
  at the first file and a folder install that fails at preparation, both leaving the installed build, its files and the
  source unchanged with no `.install-temp` or `.install-backup` left; the storage plan (margin, sizes above 4 GiB);
  restoring a prepared copy's patched archives; Installed Game Information before and after installs; an installed,
  valid build reported as already installed at once (no "no supported build" contradiction), and a Reinstall of it that
  extracts again, fails at preparation and leaves the installation unchanged, with the `install environment:` line
  naming the reinstall, the three-thread pipeline and the heartbeat; the exact `heartbeat:` text (late beat, device
  sleep, stage activities and durations, queues, thread CPU). POSIX only:
  `Package::OpenDescriptor` on a document descriptor, a pipe refused as "not a seekable file", a sparse package larger
  than 4 GiB opened by descriptor and by path (skipped with a message when the file system cannot hold it), and the
  layout the loader check reads (missing, earlier flat layout, active image folder, a synthetic executable never
  accepted). Every file is written under a unique folder in the system temporary directory, checked to be outside the
  repository before use and before removal.
- **`dcp-pkg-extract-tests`** (`tests/pkg_extract_tests.cpp`, desktop): AES-XTS in `launcher/pkg_xts.h` against the
  earlier per-byte algorithm and a per-block reference for 1 to 64 sectors, partial sectors refused, sector numbers near
  2^64; then `Package::Extract` over a synthetic fake package the test builds with real RSA-2048 (public-key side),
  CBC, HMAC-SHA256 and XTS layers: a 9.6 MiB file of stored and deflated blocks spanning three chunks, a file crossing a
  block boundary, an empty file, nested directories and metadata entries. In the pipelined and the sequential form the
  output is byte-identical, progress is monotonic and reaches the total, files are announced in order, the per-file
  statistics are consistent (one write per chunk), and `ReadFile` / `ReadFileRange` are unchanged. Cancellation at the
  first, middle and last report, an extraction after a cancelled one, a block that does not inflate, a path blocked by
  a file, and a truncated package all end promptly with the right result (a 90 s watchdog turns a hang into a failure).
  The extraction monitor read by the heartbeat ends with every stage done, empty queues, equal chunk counts and the
  bytes written; with the writer held in the progress callback it reports `writing` while the reader waits for a free
  buffer with the other two buffers queued.
  The last section prints timings (the earlier XTS against the fused one, sequential against pipelined extraction;
  `DCP_PKG_BENCH_MIB` sets the size, default 48) and asserts nothing about speed. Files live in a unique folder under
  the system temporary directory, validated before removal.
- **`dcp-crypto-tests`** (`tests/crypto_tests.cpp`): `launcher/crypto.h` on the platform backend (CNG on Windows,
  OpenSSL on Linux, the backend the Android package links): SHA-1 and SHA-256 vectors, HMAC-SHA256 (RFC 4231),
  streamed hashing, AES-128 known answers (FIPS-197 C.1 ECB, SP 800-38A CBC), ECB and CBC round trips, ECB slices
  equal to one large call, refusal of partial blocks, RSA-2048 with a test-only key (wrong block type refused).
- **Java** (`tests/android/AndroidDiagnosticsTests.java`): install operations have no deadline and keep their worker,
  one operation at a time, cooperative cancel then stop; `InstallProgress` (stages only move forward, throttling,
  percentages and GiB sizes above 4 GiB, the progress text, the smoothed speed and the time left); `InstallSource` (unsafe names, the space margin, finding
  the game folder or the one prepared build, ambiguity, the installed-build check); the result headlines (Installed,
  Already installed, Cancelled, Failed), the already-installed build parsed from the report, and the finished panel.
- **PowerShell** (`tests/android/android_package_tests.ps1`): the build fingerprint format, the generated header, the
  fingerprint found among binary bytes, and which earlier outputs may be removed (only files directly in the output
  folder; never a directory, a parent path, an empty path or a drive root). Its parity checks cover every desktop
  installer (classified, called, linked), the video core feature flags, the Options rows hidden on Android with their
  reason, Boss Battle as shared code with every game call through `GUEST_CALL`, and the Options and keyboard wiring.
- **`dcp-guest-hook-call-tests`** (`tests/guest_hook_call_tests.c`): `GUEST_CALL` as the plain call on x86-64 and
  through a translator adapter (argument count, sign-extended and pointer arguments, eleven arguments, return width),
  and `guest_hook_call_xmm`'s float bit patterns.

All are registered in `tools/test.ps1` (`-Parity` steps and the Ninja target list) and `tools/build.sh` (target list
and `run_test`). The three C++ suites have been compiled and run on Windows (clang64, RelWithDebInfo), the Java and
PowerShell tests run with a desktop JDK and PowerShell 7; the Linux runs and the POSIX-only cases have not been run.

## Manual tests (AND-07 package, physical ARM64 phone)

Build with `.\tools\build-android.ps1 -Fex`, install with
`adb install -r build\android\apk\dragons-crown-pro-pc-android-arm64-v8a-debug.apk`, and collect with
`.\tools\android-logs.ps1` after each package. Copy the packages to the phone yourself (any folder the system file
picker shows); the app never downloads or moves them.

For each of the three test packages (the duplex USA package, the Japanese `drcpro` package and the Asia CUSA10209 1.00
package):

1. **Import PKG** and pick the package. Expect the progress block to show `Stage 1 of 7: Reading game metadata`, then
   the game line with the title, title ID, region and version the package actually declares, then stages 2 to 7 in
   order, the current file, bytes processed of the total with a percentage, and the elapsed time. The status line says
   "no time limit".
2. At the end expect `Result: installed` with the build label, the files written, the executable fingerprint and the
   Android runtime line, followed automatically by Installed Game Information. Only CUSA10454 1.00 USA is the runtime
   bring-up target; the other builds must say "installed and loadable by the loader check; ... not a runtime target on
   Android yet". If a package is an update or another variant, expect the exact desktop reason (for example an update
   without its base game) and "the previous installation is unchanged".
3. **Check Imported Game** and **Loader Check** (now enabled). Expect the check to name the build with files `valid`,
   and the loader check to end with "image loaded and linked up to the entry point (not executed)".
4. **Cancel**: start the import again and press Cancel during stage 3. Expect `Result: cancelled` within a few seconds
   with "the previous installation is unchanged", and Installed Game Information still showing the previous build.
5. Repeat step 1 for the next package: the newly installed build becomes the active one; Installed Game Information
   lists every installed build with `*` on the active one.

Also once: **Import Game Folder** with an extracted game folder (or a folder that is not a game: expect "no game
found"), and **Import Prepared Game** with a copy of a desktop installation's `game` folder (expect the one prepared
build to be found, or the list of builds when there are several). Check free space: a package larger than the free
space is refused before anything is written, with the needed and free sizes.

Attach the logs (`android_NNN.zip`). The session log must show `install: begin`, the OpenSSL version with `AES known answer ok`, the stages, progress every 10 %, the storage line and the duration, and no source file
names.

## Manual installation performance test (physical ARM64 phone)

1. Build with `.\tools\build-android.ps1 -Fex`; note the printed fingerprint and APK SHA-256. Install the printed APK
   with `adb install -r`.
2. Start the launcher. Its facts show `build: <fingerprint>`, the same as the build printed.
3. **Import PKG** with the USA CUSA10454 1.00 package that is already installed. Expect stage 2 to end at once with
   `Result: Already installed`, the elapsed time, Installed Game Information, and the Reinstall dialog.
4. Choose **Reinstall**. The full extraction runs. Let it run to the end; turning the screen off is allowed and is part
   of the test. Do not touch the phone during extraction if possible.
5. Run `.\tools\android-logs.ps1`. In `summary.txt` the installed APK's SHA-256 must equal the build record. In the
   session log check: the build line with "Java code and native library are from the same build"; `install keep-awake:`
   with the foreground service and the wake lock held; `install environment:` with `reinstall (full extraction)`,
   `pipelined in 3 threads` and `extraction code optimized`; `install power:` lines (importance 125 while the screen is
   off, not 325); `heartbeat:` lines every 10 s with no `late` and no device sleep; the per-file `extract file:` lines,
   the 10 s aggregates, the `extraction:` report line and the total duration. Report the duration; the under-10-minute
   target is settled only by this measurement.

## Manual guest halt and font test (physical ARM64 phone)

1. Build with `.\tools\build-android.ps1 -Fex`, install the printed APK with `adb install -r`.
2. Run the CPU self-test. Every case must pass, including the four `halt` cases.
3. **Boot game**. Note the first unresolved import and library. No `libSceFont` import may be listed as unresolved,
   and the session log must have no guest output after the `STOP` block.
4. Run **Boot game** again without closing the app: it must either boot again or refuse with a message, not hang.
5. Run `.\tools\android-logs.ps1` and attach the archive.

## Manual video core test (physical ARM64 phone)

1. Build with `.\tools\build-android.ps1 -Fex -Gpu`, install the printed APK with `adb install -r`. The installed game
   is kept.
2. Press **Boot game**. The game screen opens; keep it in the foreground.
3. On the Realme 10 the expected result is the surface being acquired, `GPU milestone: Vulkan physical device selected
   and compatibility profile evaluated`, then a message listing the missing Vulkan features and the end of the native
   process. The launcher reports that the run ended without a result.
4. On a GPU that passes the check, note the last `GPU milestone:` line, rotate the phone, switch to another app and
   back, and press Back to stop.
5. Run `.\tools\android-logs.ps1` and attach the archive.

## Manual touch controller test (physical ARM64 phone, no gamepad)

Needs a `-Fex -Gpu` APK, an imported game and "Boot game".

1. The controls and the menu button appear over the picture. The navigation and status bars are hidden.
2. At "Create save data?", choose with the D-pad and Cross. Nothing is pressed by itself.
3. Move with the left stick while attacking with Square; jump with Cross. Release one finger at a time.
4. Drag on the picture away from the controls: the game's pointer moves. Tap: it clicks.
5. Menu button: change opacity and size, edit the layout (move, resize, DONE), reopen the game and check it was kept,
   then reset it.
6. While holding the stick, open the menu or press Home: nothing stays pressed afterwards.
7. Android Back opens the menu instead of stopping the game; Exit Game asks first.
8. Show Settings Button (game menu): turn it Off. The button at the top disappears at once and a tap there acts on the
   game's touch surface. Android Back (gesture or button) opens the menu; turn it On again there. Turn it Off, close the
   game, open the launcher's **Controls** page, check it shows Off, turn it On, start the game: the button is back.
9. With the gestures navigation mode, no white bar stays over the picture; swipe from the bottom edge and the navigation
   handle shows for a moment, then hides. Repeat after opening and closing the menu, rotating the phone, Home and back
   to the app, and connecting or disconnecting a gamepad. If a bar stays, export the log: it names the navigation mode
   and says `the system bars stayed visible`.

A black screen is a rendering problem: the controls draw independently of it and do not fix it. Report it separately
with the exported log.

## Manual title and patch test (physical ARM64 phone, AND-19)

Needs a `-Fex -Gpu` APK built together with its native library (the game screen refuses to boot on a Java/native build
mismatch) and an imported supported build.

1. Boot game. The title menu lists Start Game, Options, Gallery and Exit Game.
2. Open Options and Gallery, then return to the title.
3. Start Game: character creation or the save, the Inn, a stage, a dialogue and a loading screen.
4. Return to the title, select Exit Game and confirm with Cross: the game screen closes and the launcher shows the
   report ending with `outcome: Exit Game`.
5. Export the log and check the `startup summary:` block: build key, patches applied (Exit Game, startup save, item
   attack cap and Kraken fixes, PS Vita Direct Touch, Advanced Camera, AI Companion Cooking, Boss Battle), and the list
   of desktop features not on Android.

## Manual Options and Boss Battle test (physical ARM64 phone, AND-20)

Same package requirements as above. Nothing here has been run on a device yet.

1. In game, open the touch game menu and press Options: the desktop Options overlay opens upright in the screen's
   orientation, and the character does not move while it is open.
2. Tap rows, drag the list to scroll, change a live setting (frame counter) and a restart setting (render resolution
   or Enable Boss Battle). Back closes the overlay; L3+R3 on the virtual pad opens it again.
3. Exit Game and boot again: the restart setting applies (the `startup summary:` shows render resolution or Boss
   Battle) and `user/dcp.ini` keeps every choice.
4. With Enable Boss Battle on, open the Inn: the Boss Battle row, its screen and one fight; the campaign save is
   unchanged after returning to the title.
5. A text field (character name) opens the Android keyboard; OK and Cancel both return to the game.
6. Export the log and check the guest CPU self-test lines `host -> guest (stack, xmm)` and
   `nested guest call (stack, xmm)`.

## Manual Share Device Diagnostics test (physical ARM64 phone, AND-27)

Needs the Worker with `device.report` deployed (server/lobby/README.md). Nothing here has been run on a device yet.

1. With Share Device Diagnostics Off, play and exit the game: no `files/telemetry/pending/` report is made and the
   launcher's session log has no `device diagnostics:` line.
2. Turn it On, play a few minutes, exit with Exit Game: the launcher's session log shows `device diagnostics: report of
   ... queued (normal)` and `files/telemetry/pending/` is empty again once the report was sent.
3. On `/admin`, the Android Devices section counts the run with the phone's model, GPU, driver (Turnip or System; a PanVK
   run reports none) and an
   average FPS once the group has 5 runs.
4. Force a crash or a force stop from recent apps, start the app again: the recovered run is reported once
   (`native_crash` or `user_closed`), never twice.
5. Turn it Off with reports waiting (airplane mode before step 2): the next launcher start discards them.

## Manual Early Story Online, links and Exit Game test (physical ARM64 phone, AND-32)

Nothing here has been run on a device yet.

1. Online page, Settings tab (Online play On): turn Early Story Online On and press PLAY. The launcher log shows
   `saved: Online play on, Early Story Online on` and the game log `Early Story Online: setting on (persisted), Online
   Play on, effective on; Hydeland prompt eligible once the town accepts input`. With it Off the same line reads `setting
   off (persisted)` or `(default)` and `not eligible: the Early Story Online setting is off`.
2. With it On, leave Dragon's Haven Inn: the game's "Go online?" question appears as on Windows. In Hydeland the top help
   dialog reads "[Triangle] Open Network Menu" and the virtual Triangle opens the Network Menu.
3. Tap By SauloB, Sponsor on GitHub, the repository, documentation and release links, and the Bug Report links: each opens
   in the browser, and Back returns to the launcher on the same page. With no browser (or a log path), a dialog shows the
   address and Copy link copies it.
4. The game menu has Resume, Options, the controller settings and Exit Game; there is no Stop game. Exit Game returns to
   the launcher without a boot summary over the game.

## Manual installation dialog test (physical ARM64 phone, AND-33)

Nothing here has been run on a device yet.

1. Home page: Install game (fresh install) and Reinstall game (game ready) open a centered dialog over a darkened
   launcher with a title, a short text, "From PKG file..." (file icon), "From extracted folder..." (folder icon) and
   Cancel. Install update opens the same dialog titled Install update.
2. Tapping the dark area does nothing. Android Back and Cancel close it without changing the launcher or the install
   state. A choice closes the dialog and opens the system file picker (PKG) or folder picker.
3. In landscape the dialog fits the screen (it scrolls on a very short one) and stays clear of the cutout; every button
   is easy to hit.
4. Switch the launcher language to PT-BR: title, text and buttons are translated.
5. Saves page: Import PS4 save and Import PS3 save open the same dialog ("SAVE0.DAT or ZIP archive...", "Folder containing
   SAVE0.DAT...").

## Build script regressions

`tests\android\android_package_tests.ps1 <empty directory>` covers, without building: the FEX patch marker absent, empty,
with one and with two lines under StrictMode; no script counting an `if`-assigned array; and `Invoke-BoundedProcess`
(argument quoting, both output streams, exit code, timeout, stopping only its own process tree, a pipe left open by a
child). Run it in both `powershell.exe` and `pwsh.exe`. It starts only hidden command-line processes. With the pinned
NDK installed it also compiles a two-file video core fixture.

## GPU driver tests (2.1.0)

Automated state:

- `tests/android/android_package_tests.ps1` (the package validator, including the driver catalog, hashes, ELF, page
  size, Mali models, minimum API and APK asset rules, and static checks of the GPU Driver section, the Play shortcut and
  the launcher's orientation and scale): 341 static checks passed before the phone layout; not run since.
- `tests/android/android_logs_tests.ps1` (log collection with zero, one and several diagnostic images): 80 checks passed
  in PowerShell 7 and Windows PowerShell 5.1.
- A debug APK with the six drivers was built, and the build validated its driver hashes, licenses, dependencies,
  alignment and signature.
- The launcher, pipeline cache, Vulkan compatibility and link closure tests passed.
- C++ host-model tests (`tests/android_host_model_tests.cpp`: driver choice, GPU model fit, Android API, page size,
  Turnip Legacy fallback on Android 14+, per-driver cache folders for the three Turnips, the three PanVK builds, versions,
  imported drivers and the fallback), `tests/pipeline_cache_tests.cpp`, `tests/vulkan_compat_tests.cpp` (probe and
  renderer name the same loaded driver) and Java tests (`tests/android/DriverStoreTests.java`,
  `AndroidDiagnosticsTests.java`, including the states of a bundled driver: not yet extracted, extracted, missing from
  the APK, interrupted extraction, corrupted, incompatible and blocked after a failure): part of `tools/test.ps1` (its
  default focused run) and `tools/build.sh --test`. **The tests added for the GPU Driver section and the phone layout
  (`dcp-launcher-tests`, group `launcher-mobile-ui`: portrait and landscape, bottom navigation, popup closing, driver
  actions, short names and Dear ImGui scope errors) have not been compiled or run.**
- On hardware, one Realme 10 has run four of the choices
  ([results](ANDROID_VULKAN.md#driver-results-on-the-realme-10)); only PanVK Faux123 2.0.0 drew the game correctly. The
  Turnip drivers have not been run on a device.

Manual checks of the section itself, by touch, controller and keyboard: GPU Driver is first on Display; the "i" button
opens and closes its topics; Play's **Change** opens the section with the list focused; importing a second version of a
bundled driver lists both and offers the new one.

For a broken or black picture on the Realme 10: choose the driver, then **i** → **Last game start** → **Capture next start**, press
PLAY once, close the game and run `.\tools\android-logs.ps1`. Do it for System Driver, PanVK JimVulkan and, to compare,
PanVK Faux123. Collection `android_027` (build 686) had no samples. To separate the renderer's Vulkan 1.1 path from the
vendor driver, also run PanVK Faux123 once with `renderer = vulkan11` in `user/dcp.ini`
([comparing profiles](ANDROID_VULKAN.md#driver-results-on-the-realme-10)).

Manual checks for ANDROID-MALI-COMPATIBILITY-A9E4C7 on the Realme 10 (Android 14), none run yet:

1. With **Automatic**, the Play line and the log name PanVK faux123 universal 2.0.0 (`recommended for this device`), and
   the picture is correct.
2. Choose PanVK Kbase and press PLAY: the start stops with status 23; back in the launcher, **A GPU driver failed at an
   earlier start** names Kbase, the next start uses the System Driver, the choice still shows PanVK Kbase, and **Retry**
   tries it again.
3. Close a running game from the recent apps: no driver is marked as failed.
4. Under **i** → **Last game start**, **Correct** and **Problem** mark the last driver; the mark survives the next first
   frame.
5. Mark PanVK Faux123 as **Problem**: Automatic then uses the System Driver; removing the mark restores Faux123.

Manual checks still to do, on Adreno with Android 14 or newer and with Android 11 to 13, and on a Mali phone:

1. Automatic picks Turnip, Turnip Legacy or the system driver as in
   [ANDROID_VULKAN.md](ANDROID_VULKAN.md#choosing-a-driver), and the About page names the driver that answered.
2. Each other bundled driver starts, or stops with its reason.
3. A failing driver recovers at the next start, keeps the choice, and **Retry** tries it again.
4. An imported package installs, is chosen and is removed. Importing the same file again keeps one entry, the choice,
   its picture mark and any recorded failure.
5. The **Drivers** list shows Declared, Compatibility unknown (before the first start and for unlisted models) and
   Incompatible with its reason; after a start on a Mali phone the Mali model is read and the PanVK states change.
6. Switching between two drivers and back creates one `user/cache/<serial>…-drv-…` folder per driver, and a second start
   with the same driver compiles no shaders it compiled before.

## Phone layout test (2.1.0)

Nothing here has been run on a device yet. On the Realme 10, and once on a handheld or tablet held sideways:

1. Upright: bottom bar **Home**, **Play**, **Settings**, **More**, with **Save** and **PLAY** above it. Every page is
   reachable, nothing is cut off or needs sideways scrolling, and text and buttons are comfortable to read and hit.
2. Turn the phone on several pages and with a popup open: the page, the choices and unsaved settings stay, and the
   launcher does not restart. PLAY starts the game in landscape; leaving the game returns to the launcher upright.
3. Raise the system font size to its largest: the launcher text grows and stays usable.
4. Open the **i** popup, scroll to the end: the close button and title stay. Close with the button, a tap outside,
   Back, gamepad B and Escape; the launcher stays open and nothing behind the popup is activated.
5. Open every topic and driver in the **i** popup: no red Dear ImGui message.
6. Import a driver with a long name: **Driver imported** shows a short name with **Use this driver** and **Close**;
   the dropdown shows the short name and the details the full one.
7. Play → **Change** opens **GPU Driver** on Display.
8. Start the launcher several times and return from the game: **GPU Driver** always ends on the driver list or on
   **The installed drivers could not be listed** with **Retry**, never staying on **Reading the installed drivers...**.
9. The pink heart at the top right opens GitHub Sponsors on every page, upright and sideways, and covers no title or
   version. There is no Sponsor button in the footer.
10. **PLAY** text is centred on Home and on both footers.
11. Online: the tabs are right under the title; Settings starts with Character Integrity; switches show **Off** first;
    Friends and Lobby scroll with the page, with no list scrolling inside it and nothing overlapping the lobby heading.
    With Online play Off, Friends, Lobby and Home's ONLINE LOBBY show the yellow card, and **Go to Online** opens
    Settings at the Online play switch.
12. Home and About never scroll sideways; About's sections open and close.

## Test device

The development device is a Realme 10 (RMX3630): Android 14 (API 34), MediaTek MT6789 (Helio G99), Mali-G57 MC2 with
the vendor driver (Vulkan 1.1.177, r32p1), 4 KiB pages, 39-bit user addresses, about 7.5 GiB of memory (confirmed by
the AND-03 package's diagnostics). The 4 KiB page size allows FEXCore; the 39-bit address space and the Mali feature
set are the open problems ([ANDROID_ARM64.md](ANDROID_ARM64.md#memory), [ANDROID_VULKAN.md](ANDROID_VULKAN.md)).

### Device facts to collect

Run with the phone connected and USB debugging enabled. All commands only read information; none installs or changes
anything.

```sh
adb devices -l
adb shell getprop ro.product.manufacturer
adb shell getprop ro.product.model
adb shell getprop ro.product.device
adb shell getprop ro.soc.manufacturer
adb shell getprop ro.soc.model
adb shell getprop ro.hardware
adb shell getprop ro.board.platform
adb shell getprop ro.product.cpu.abilist
adb shell getprop ro.build.version.release
adb shell getprop ro.build.version.sdk
adb shell getprop ro.build.version.security_patch
adb shell getprop ro.hardware.vulkan
adb shell getprop ro.hardware.egl
adb shell getconf PAGE_SIZE
adb shell uname -r
adb shell cat /proc/cpuinfo
adb shell cat /proc/meminfo
adb shell cat /proc/self/maps
adb shell getenforce
adb shell pm list features
adb shell cmd gpu vkjson
adb shell dumpsys gpu
adb shell dumpsys SurfaceFlinger --display-id
adb shell dumpsys display
adb shell wm size
adb shell wm density
adb shell df -h /data /storage/emulated/0
adb shell dumpsys thermalservice
adb shell dumpsys battery
```

What each answer decides:

| Fact | Source | Decides |
|---|---|---|
| Page size | `getconf PAGE_SIZE` (4096 or 16384) | Whether FEX runs unmodified (4096 required) |
| Address-space width | The highest addresses in `/proc/self/maps` (around `0x7f_xxxx_xxxx` suggests 39 bits; around `0x7fff_xxxx_xxxx` suggests 48 bits) | Whether the PS4 user range up to `0xFC_0000_0000` can be reserved |
| SoC and GPU | `ro.soc.*`, `ro.hardware.vulkan`, `cmd gpu vkjson` | Adreno or Mali; driver version; which Vulkan profile and extensions exist |
| Vulkan level | `pm list features` (`android.hardware.vulkan.version`, `android.hardware.vulkan.level`) and `vkjson` | Profile selection (see [ANDROID_VULKAN.md](ANDROID_VULKAN.md)) |
| CPU cores and features | `/proc/cpuinfo` (`Features`: `atomics`, `sve`, `sve2`, `lrcpc`, `flagm`) | Translator performance features |
| Memory | `/proc/meminfo` (`MemTotal`, `MemAvailable`) | Whether the guest memory budget fits |
| Android version, API level, kernel | `ro.build.version.*`, `uname -r` | minSdk; kernel features such as `MREMAP_DONTUNMAP` (Linux 5.7) for the code cache |
| Display | `wm size`, `dumpsys display` | Aspect ratio, refresh rates |
| Storage | `df -h` | Room for the prepared game |

`cmd gpu vkjson` is not available on every Android version. The phase 02 package collects the same facts itself
(`android/native/device_probe.c`, `android/native/vulkan_probe.cpp`): page size, HWCAP features, memory, storage,
`MREMAP_DONTUNMAP`, and address-space probes made only with `MAP_FIXED_NOREPLACE` (never over an existing mapping;
every probe mapping is released at once): the widest user address width that accepts a mapping, and how much of the
PS4 user range `0x10_0000_0000`-`0xFC_0000_0000` is reservable, already in use, or missing (in 4 GiB steps). On a
kernel that ignores `MAP_FIXED_NOREPLACE` the probes report themselves inconclusive instead of guessing.

Logs during later device tests:

```sh
adb logcat -c
adb logcat -v threadtime
adb logcat -b crash -d
```

## Emulator limitations

The Android Emulator is not a substitute for the device in this project:

- On an x86-64 PC the emulator runs x86-64 Android images. ARM64 apps run there only through the image's own binary
  translation layer, so an ARM64 build would run the x86 game under FEX under another translator. Neither correctness
  nor performance of the ARM64 path can be judged that way.
- The emulator's Vulkan is the host GPU through a translation layer, or a software renderer. Its feature set and bugs
  are not those of Adreno or Mali drivers.
- Memory, thermals, page size defaults and storage speed differ from a phone. (16 KiB-page emulator images exist and
  are useful for checking that the APK installs and refuses the FEX backend clearly on such kernels.)
- An emulator can check app lifecycle, storage access, the document picker, permissions and the launcher's layout.

BlueStacks behaves the same way: it is an x86-64 Android system that runs ARM64 libraries through Intel Houdini
(`libhoudini.so`), and use the x86-64 development package there.

Emulators and devices are only started by the developer, manually. Automated agents never start them.

### Emulator setup (manual)

The package has an optional `x86_64` development ABI (`.\tools\build-android.ps1 -Abi x86_64`) on which the
self-tests run on the native backend. With the SDK's command-line tools (installs only into the SDK folder):

```powershell
$sdk = "$env:LOCALAPPDATA\Android\Sdk"
& "$sdk\cmdline-tools\latest\bin\sdkmanager.bat" "emulator" "system-images;android-35;google_apis;x86_64"
& "$sdk\cmdline-tools\latest\bin\avdmanager.bat" create avd -n dcp_api35 -k "system-images;android-35;google_apis;x86_64" -d pixel_7
& "$sdk\emulator\emulator.exe" -avd dcp_api35
adb install -r build\android\apk\dragons-crown-pro-pc-android-x86_64-debug.apk
```

Meaningful there: install, start, lifecycle (rotate, background, return), the document picker and import, log
export, the native-library and JNI path, the self-test plumbing on the native backend, and the Vulkan probe and
smoke test against the emulator's driver. Not meaningful: anything about FEXCore, ARM64 code, phone GPU drivers,
memory pressure, thermals or performance. An arm64-v8a APK on an x86_64 image runs only through the image's own
translator and proves nothing about the ARM64 path. Android Studio's Device Manager creates the same AVD.

## Test layers

| Layer | Runs on | Runner | When |
|---|---|---|---|
| Host-only unit tests for Android logic | Windows and Linux desktops | `tools/test.ps1`, `tools/build.sh --test` | Every phase that adds such logic |
| Differential tests of the host-call boundary | Desktop, x86-64 code under Unicorn | The same runners, as an opt-in lane | Phase 04 onwards, if Unicorn is approved as a test dependency |
| ARM64 compile check | Desktop with the NDK | A build step, with approval | Phase 03 onwards |
| Device unit tests | The phone, as executables pushed to `/data/local/tmp` and run through `adb shell` | An opt-in switch in both runners that skips with a clear message when no device is attached | Phase 04 onwards |
| App tests (install, launcher, lifecycle) | The phone | Manual, by the developer | Phases 05, 10 |
| Gameplay, rendering, input, audio, online | The phone | Manual, by the developer | Phases 06 onwards |

Host-only tests that do not need a device (examples): the Android folder mapping, the Android CA-directory loader,
package reading from a file descriptor, the platform name, the generated host-call veneers and stub bytes for each
backend, the SysV-to-AAPCS64 signature table's consistency with the runtime's exports, the TSC conversion, and the rule
that desktop builds ignore Android-only `dcp.ini` keys.

Every new test is added to both runners, as for any feature. Device-dependent
lanes are opt-in and never part of the default suite, and they must not report success when skipped.

## Parity tracking

The eight supported game builds are covered by a parity contract under `tests/parity`. The Android port adds a
platform column to that contract once the runtime starts on the device; until each build has run on Android, its
Android status is "untested", never inferred from the desktop.
