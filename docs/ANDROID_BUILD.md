# Android build

Status: **the APK builds on Windows.** The Gradle project is in `android/`, the native library in `android/native/`
(`libdcp_android.so`) and the build script is `tools/build-android.ps1`. Compilation success is not runtime validation;
device results are in [ANDROID_TESTING.md](ANDROID_TESTING.md). The desktop builds use `tools/build.ps1` and
`tools/build.sh`.

## Principles

1. **One CMake tree.** Gradle's `externalNativeBuild` configures the top-level `CMakeLists.txt`; when CMake runs with
   the NDK toolchain (`ANDROID`), it enters `android/native/CMakeLists.txt` and returns before any desktop target.
   The desktop configuration does not see that branch.
2. **A thin Gradle module** (`android/app`): Java shell, manifest, one string resource; no AndroidX or other Maven
   dependencies, so the only download is the Android Gradle Plugin itself (already cached on the development host).
3. **Pinned dependencies.** FEXCore is fetched at a pinned commit with pinned patches by the build script
   (`android/fex/README.md`). Nothing is downloaded at runtime.
4. **arm64-v8a is the target.** `x86_64` exists only as an Android Studio Emulator development ABI.

## Toolchain (implemented)

AGP, Gradle, JDK, CMake and the SDK are the versions installed and verified on the development host on 2026-12-06,
used together by a local reference project. They differ from the phase 01 proposal (AGP 9.5, Gradle 9.6, SDK 36),
which remains the upgrade path. The NDK is the exception: r28c, which was installed, cannot compile the pinned
FEXCore (its libc++ has no `std::atomic_ref`), so the project uses NDK r30 (see
[NDK and C++ library requirements](#ndk-and-c-library-requirements)).

| Component | Version | Where it is set |
|---|---|---|
| Android Gradle Plugin | 8.7.3 | `android/build.gradle` |
| Gradle | 8.9 | `android/gradle/wrapper/gradle-wrapper.properties`; the script uses an installed Gradle 8.9 |
| JDK | 17 or newer (21 on the host) | `JAVA_HOME` or `PATH`; the script sets `JAVA_HOME` for its own process only |
| NDK | 30.0.16248370 (r30) | `dcp.ndkVersion` in `android/gradle.properties`, read by `android/app/build.gradle` and `tools/build-android.ps1`, which installs it when missing |
| CMake | 3.30.5 (SDK package, with its Ninja) | `externalNativeBuild.cmake.version` |
| compileSdk / targetSdk | 35 / 35 | `android/app/build.gradle` |
| minSdk | 30 | `memfd_create` and stable scoped storage from API 30 |
| build-tools | 35.0.0 | `zipalign`, `apksigner` in the verification step |
| Package version | the project `VERSION` in `CMakeLists.txt` (currently 2.2.0), name suffix `-android-dev` | parsed by `android/app/build.gradle` |
| Application id | `io.github.dragonscrownpropc.dev` (development id) | `android/app/build.gradle` |

No `gradle-wrapper.jar` is committed. `tools/build-android.ps1` runs an installed Gradle 8.9 (on `PATH`, or the
distribution an earlier wrapper cached under the user's Gradle home); Android Studio can open `android/` directly.

## Directory structure

```
android/
  build.gradle, settings.gradle, gradle.properties     Gradle root (output under build/android/gradle)
  gradle/wrapper/gradle-wrapper.properties
  app/build.gradle                                     version from CMakeLists.txt, ABIs, CMake arguments
  app/src/main/AndroidManifest.xml
  app/src/main/java/io/github/dragonscrownpropc/
    LauncherActivity.java      the desktop launcher (every page), own :launcher process, -Gpu packages
    DevLauncherActivity.java   recovery tools with -Gpu (game check, diagnostics, log export); development screen without -Gpu
    VulkanSmokeActivity.java   manual Vulkan smoke test (landscape)
    GameImporter.java          game install in the worker: PKG descriptor, folder copy, cancel
    InstallProgress.java       install stages and progress text (plain Java, tested on a desktop JDK)
    InstallSource.java         folder import rules: names, space, game and prepared-build lookup (plain Java)
    NativeBridge.java          JNI declarations
  native/CMakeLists.txt        libdcp_android.so
  native/*.c, *.cpp            log, device probe, Vulkan probe and smoke test, game check, JNI bridge
  fex/README.md, fex/patches/  FEX pin and patches
  THIRD_PARTY_NOTICES.md
src/guest_cpu.h, guest_cpu_native.c, guest_cpu_fex.cpp, guest_cpu_none.c, guest_selftest.c/.h   shared
tools/build-android.ps1
```

`libdcp_android.so` also compiles shared desktop sources: `src/guest_selftest.c`, `src/net/crypto.cpp` (SHA-256),
`launcher/game_profile.cpp` and its localization tables (the supported-build list).

The guest CPU backend is chosen at configure time: `guest_cpu_fex.cpp` for arm64-v8a when a FEXCore build is given,
`guest_cpu_native.c` for the x86-64 development package (`-Abi x86_64`), otherwise `guest_cpu_none.c`, which reports at runtime that the
package was built without FEXCore.

## Build commands

Status: the first ARM64 package (`-Fex`, debug) was built on Windows with this script and installed on BlueStacks
(AND-03). The x86-64 development package has not been built yet.

One command does everything, including installing missing Android SDK components (no SDK Manager command, environment
variable or SDK path to set):

```powershell
.\tools\build-android.ps1 -Fex
```

Read-only check (reads the SDK, JDK and Gradle installation and runs the compiler probes; installs and builds nothing,
and lists what a build would install):

```powershell
.\tools\build-android.ps1 -Check
```

The default build is a debug APK, arm64-v8a, with FEXCore (`-Fex`).

Every build fetches FreeType and libpng (1.6.58, the desktop's release) at the commits pinned in `android/deps.txt` into
`third_party/freetype` and `third_party/libpng` (git and, the first time, network access) and ships their licenses and
the Noto font license in the APK. libpng is built as a static library with the video core (`-Gpu`) for the character
appearance runtime and the launcher.

`-Gpu` (optional, experimental, arm64-v8a only) also builds the video core and links it into `libdcp_android.so`. It
copies the needed headers from the MSYS2 CLANG64 installation into `build\android\gpu-deps` and uses its `glslang`
(neither is version-pinned), and packages the video core's license texts under `assets/licenses/gpu`. Package
validation requires the video core in a `-Gpu` APK and rejects it in any other. With `-Gpu` on arm64-v8a the APK
also carries libadrenotools and the [bundled GPU drivers](#libadrenotools-and-bundled-drivers).

```powershell
.\tools\build-android.ps1 -Fex -Gpu
```

The x86-64 development package (for x86-64 Android systems such as BlueStacks or the Android Emulator; no FEXCore, no
native bridge):

```powershell
.\tools\build-android.ps1 -Abi x86_64
```

Other forms: `-Configuration Release` (the public package; see [Release identity and signing](#release-identity-and-signing)) and `-Clean` (deletes the selected ABI's
Gradle and CMake output only, after checking the paths are inside `build\android`). Without `-Fex` the arm64 package
builds and runs its diagnostics, but every guest CPU check reports that FEXCore is not built in. `-Fex` with
`-Abi x86_64` is refused.

| | arm64-v8a (`-Fex`) | x86_64 (`-Abi x86_64`) |
|---|---|---|
| Purpose | the Android port | development and diagnostics on x86-64 Android |
| Guest CPU backend | FEXCore JIT (`src/guest_cpu_fex.cpp`) | native x86-64 (`src/guest_cpu_native.c`) |
| Application ID (Debug) | `io.github.dragonscrownpropc.dev` | `io.github.dragonscrownpropc.dev.x86_64` |
| Launcher label | Dragon's Crown Pro PC (Android dev) | Dragon's Crown Pro PC (Android dev x86-64) |
| Gradle output | `build\android\gradle` | `build\android\gradle-x86_64` |
| CMake output | `build\android\cxx` | `build\android\cxx-x86_64` |
| FEX checkout and build | `build\android\fex` | not used |

Both packages are signed with the same local debug keystore and can be installed side by side; switching ABIs never
rebuilds or deletes the other ABI's output.

The script:

- discovers the Android SDK (`ANDROID_HOME`, `ANDROID_SDK_ROOT`, then `%LOCALAPPDATA%\Android\Sdk`; the variables are
  only read, never set), its SDK Manager (`cmdline-tools\latest`, any other `cmdline-tools` version, `tools\bin`, `PATH`),
  a JDK 17 or newer (`JAVA_HOME`, `PATH`, the usual install folders, Android Studio's runtime) and Gradle 8.9;
- reads every Android component version from `android/gradle.properties` (`dcp.ndkVersion`, `dcp.cmakeVersion`,
  `dcp.compileSdk`, `dcp.buildToolsVersion`), which Gradle uses too, so the script and the build cannot disagree;
- installs only the SDK components that are missing (NDK, CMake, platform, build-tools, platform-tools) in one
  `sdkmanager --install` call, inside the numbered log, without administrator rights and without touching `PATH`,
  `JAVA_HOME` or any persistent setting; `JAVA_HOME` is set for that one process only. Large downloads print progress
  every 10%. Installed components are reused and nothing is downloaded when all are present;
- never accepts a license for you: when the SDK licenses are not accepted it runs `sdkmanager --licenses` so you read and
  answer its prompts yourself; in a session that cannot ask (no console input) it stops and prints the command. A license
  change reported during an install is handled the same way once;
- stops with a specific message for a missing SDK or SDK Manager (Android Studio, or the command-line tools zip extracted
  into `cmdline-tools\latest`; the script does not download the command-line tools itself), for network failures (check
  network, proxy or firewall; rerunning installs only what is still missing) and for other installation failures
  (the SDK folder must be writable without administrator rights); JDK, Gradle, git and Python are not installed by the
  script, which prints the `winget` or download command;
- with `-Fex`, compiles the toolchain probes first (below), clones FEX into `build\android\fex\src` at the pinned
  commit, fetches the nine submodules, applies each patch of `android\fex\patches` not yet applied (recorded with its
  SHA-256), configures FEX with the NDK toolchain in a build directory named by the toolchain fingerprint, builds
  `FEXCore Common CommonTools JemallocLibs rpmalloc` with 4 jobs, and copies every license file it finds to
  `build\android\notices\fex`;
- runs Gradle with `--max-workers=4` (`org.gradle.workers.max=4` too); CMake Ninja job pools hold the native build at
  4 compile jobs;
- writes `build\logs\build\build_NNN.log` (the numbering shared with `tools\build.ps1`), and shows a
  [progress area and report](#build-and-test-reports) instead of that output.

The reference builds FEX on Linux. The first Windows-host FEX build got through configuration and the first 99 build
steps and then failed on `gzip` (a man page FEX compresses); patch `fex-0005` removes that step for embedded builds and
makes the FEX generators use the Python interpreter CMake found, because a Windows Python install normally has no
`python3` (details and the message-by-message review in `android/fex/README.md`). The next attempt compiled and stopped on `std::atomic_ref`, which NDK r28c's libc++ lacks;
the project moved to NDK r30. NDK r30 then built all of FEXCore on Windows in one run (184 steps, no failure). The script applies a new patch to
the existing FEX checkout without refetching it. If the build fails again on Windows, the fallback is to build FEXCore
in the existing WSL Ubuntu environment with the same CMake flags (listed in `android/fex/README.md`) and pass the
directories to Gradle with `-Pdcp.fexSourceDir`, `-Pdcp.fexBuildDir` and `-Pdcp.fexCommit` (`-Pdcp.fexFingerprint` is
optional and skips the fingerprint check).

### Desktop code in the Android library (AND-06)

Besides the Android sources, `libdcp_android.so` builds these shared files unchanged: `src/boot_tables.c` (the
`boot.bin` parser the desktop loader uses), `src/runtime_imports.c` (the import-name table and lookups),
`src/runtime_memory.c` (the guest memory manager) and `src/runtime_memory_selftest.c`, with
`android/native/runtime_android.c` providing the one runtime function they need that has no ARM64 port yet. The
build commands, the FEX pin and patches, fingerprints, signing, 16 KiB alignment and the version are unchanged; the
link uses `--no-undefined`, so a missing symbol fails the build rather than the app. These additions have been
checked with `-fsyntax-only` only.

### The desktop installer in the Android library (AND-07)

`libdcp_android.so` also builds the desktop installer and what it links: `launcher/game_install.cpp`,
`pkg_extract.cpp`, `game_files.cpp`, `boot_image.cpp`, `executable_identity.cpp`, `install_lock.cpp`,
`text_languages.cpp`, `build_diagnostics.cpp`, `build_scan.cpp`, `build_scan_sites.cpp`, `feature_sites.cpp`,
`atlas_signatures.cpp`, `cpk_patch.cpp`, `resolution.c`, `resolution_probe.c`, and `src/skip_intro.c`,
`gallery_unlock.c`, `menu_buttons.c`, `guest_hook.c` (the executable checks the installer runs), with
`android/native/install_session.cpp` reporting its phases as the seven stages. Their external libraries are libc,
zlib and OpenSSL's static `libcrypto` (below): `libz.so` is an Android system library at API 30 (the NDK's API 30 stub is linked), so the APK does not bundle
it. `tools/_android_package.ps1` allows the system libraries listed there and checks that each has an API 30 stub. The hashes and ciphers come from `launcher/crypto_openssl.cpp`, the
Linux backend of `launcher/crypto.h`, linked against a static OpenSSL `libcrypto` (and `libssl`, for online TLS)
that `tools/build-android.ps1` fetches at the pinned release (`$OpensslCommit`) and builds once per ABI into `build/android/openssl/<abi>-<key>` with
`tools/build-openssl-android.sh` in an MSYS2 login shell (shell utilities, perl and make; a build installs whichever
package is missing with MSYS2's `pacman`, `-Check` only reports them). The script first checks that every tool
resolves and runs and that `clang` is the NDK's (`--preflight` does only that). The commit and the tree's `VERSION.dat` are verified before the build, and the
package check confirms that `libdcp_android.so` carries the pinned OpenSSL version and needs no `libcrypto.so` or
`libssl.so`. A tree without `libssl.a` (one built before online play) is rebuilt. The
key covers the NDK revision, commit, target, API level and script, so a change rebuilds it. The platform's own
`libcrypto` is never used: it is not part of the NDK API. `-Fex` still builds FEXCore only when its fingerprint changes.

The Gradle Debug build compiles at `-O0`. The installer closure above (and `crypto_openssl.cpp`, `net/crypto.cpp`,
`game_import.cpp`, `install_session.cpp`) is the exception: `android/native/CMakeLists.txt` adds `-O2` to those sources
only, through `DCP_ANDROID_INSTALLER_OPT` (`-DDCP_ANDROID_INSTALLER_OPT=` restores the build type's flags). CMake prints
the value at configure time and the install log records it. The manifest declares the `FOREGROUND_SERVICE`,
`FOREGROUND_SERVICE_DATA_SYNC`, `WAKE_LOCK` and `POST_NOTIFICATIONS` permissions and `foregroundServiceType="dataSync"`
on `NativeWorkerService`, used only while a game install runs (`docs/ANDROID_STORAGE.md`).

## NDK and C++ library requirements

FEXCore at the pinned commit needs, from the NDK's libc++ and clang: `std::atomic_ref` (spin-wait lock, write-priority
mutex, statistics and the guest atomic fault emulation), `<ranges>`, `<span>`, `<bit>`, `std::erase_if`,
`<memory_resource>`, `<filesystem>`, concepts, `consteval`, defaulted `operator<=>` and the `preserve_all` calling
convention. libc++ completed `atomic_ref` in release 19, but NDK r28c ships an earlier LLVM 19 snapshot
(`clang-r530567e`) whose `<version>` has the feature test macro commented out, which is why the first FEXCore compile
stopped; this is a missing library implementation, not a flag. r29 (`clang-r563880c`) and r30 (`clang-r574158c`) are
newer snapshots; r30 is the NDK the reference project builds this FEX commit with, and the project uses it. r29 is
expected to work but has not been tried here.

`.\tools\build-android.ps1 -Check -Fex` compiles `android\fex\toolchain_probe.cpp` (these capabilities, the Armv8.0
baseline and the inline assembly FEXCore uses) and, once FEX is fetched, the real FEXCore headers, with the NDK's clang
and the FEXCore flags. It reports each missing capability before any dependency is built; a build runs the same probes
right after the NDK is installed. The NDK is installed by the build itself (`ndk;30.0.16248370`), after you have accepted
the SDK licenses; nothing has to be installed by hand.

Gradle (`ndkVersion`), the Android CMake build of `libdcp_android.so`, the FEXCore build and the packaged
`libc++_shared.so` all use the one NDK named by `dcp.ndkVersion`; changing it there changes all of them. Android Studio
and the SDK Manager may offer other NDK versions; they are not used. minSdk stays 30.

**FEXCore build directory.** It is named `build\android\fex\build-arm64-<12 hex>` after a hash of the NDK revision,
clang version, ABI, API level, C++ runtime, CPU baseline, CMake options, FEX commit and the CMake include. A different
NDK or option therefore configures a new directory and never reuses objects built by another toolchain; the FEX
checkout is shared and not fetched again. The finished directory records a fingerprint (the same inputs plus the
patch hashes) in `dcp-fex-build.txt`, Gradle passes the expected value to CMake, and the configuration of
`libdcp_android.so` stops when they differ. A directory called `build-arm64` from an earlier script version is not
used and can be deleted by hand.

**CPU baseline.** FEXCore is compiled for generic Armv8.0-A (`-march=armv8-a`, no `-mcpu`); see
[ANDROID_ARM64.md](ANDROID_ARM64.md#cpu-baseline). **Host paths.** FEX's global data directory is set to an inert
`/nonexistent/fex-emu`, and the build maps the source, build and NDK directories out of `__FILE__` strings and debug
info, so no Windows installation or developer path is embedded.

## APK path

```
build\android\apk\dragons-crown-pro-pc-android-arm64-v8a-debug.apk
build\android\apk\dragons-crown-pro-pc-android-arm64-v8a-release.apk            (-Configuration Release, signed)
build\android\apk\dragons-crown-pro-pc-android-arm64-v8a-release-unsigned.apk   (-Configuration Release, no key set)
build\android\apk\dragons-crown-pro-pc-android-x86_64-debug.apk                 (-Abi x86_64)
```

Gradle's own output stays in `build\android\gradle\app\outputs\apk\` (arm64-v8a) and
`build\android\gradle-x86_64\app\outputs\apk\` (x86_64).

## Build fingerprint and stale outputs

Every build gets a fingerprint, `<UTC yyyyMMdd-HHmmss>-<commit>[+local]` (`+local` when tracked files differ from the
commit, `nocommit` without git). The script writes it to `build\android\generated\<ABI>\dcp_build_fingerprint.h`,
included only by `jni_bridge.cpp` (a fixed include path, so the CMake configuration and the incremental build of the
other sources are unchanged), and passes it to Gradle as `-Pdcp.buildFingerprint` for `BuildConfig.DCP_BUILD_FINGERPRINT`.
The version is unchanged. At run time the launcher's facts show `build: <fingerprint>`, the native library logs it at
start-up, the worker compares the Java and native values ("Java code and native library are from the same build" or
`MISMATCH`), the install log's `install environment:` line carries it, and `.\tools\android-logs.ps1` puts the logged
build, the installed APK's SHA-256 and the comparison with the local build record in its summary.

Before Gradle runs, the script removes the previous APK, its unverified copy and its `.build.txt` record from
`build\android\apk` (only files directly in that folder). Gradle's APK is copied under a `-unverified.apk` name, and
only after alignment, signing and the package validation below, and after the fingerprint is found in both
`libdcp_android.so` and a `classes*.dex` of the APK, is it renamed to the final name. The script then writes
`<apk>.build.txt` (fingerprint, SHA-256, ABI, configuration, application id) and prints the fingerprint and the APK's
SHA-256. A failed build therefore leaves no APK under the final name, never an older one that looks new. This was the
cause of an earlier device test that ran an outdated APK: the native library had been rebuilt but the Java sources did
not compile, and the previous APK stayed in place.

## Packaging and 16 KiB alignment

- `libdcp_android.so` links with `-Wl,-z,max-page-size=16384` (also the NDK default since r28) and `--no-undefined`.
- Native libraries are stored uncompressed, except in `-Gpu` arm64 packages: libadrenotools needs its hooks extracted
  to `nativeLibraryDir`, so those use legacy packaging (`useLegacyPackaging true`).
- After every build the script checks `zipalign -c -P 16 -v 4` on the APK and every `LOAD` segment of every
  `lib/*/*.so` in it with the NDK's `llvm-readelf` (alignment at least 0x4000), and stops on failure.
- 16 KiB APK alignment and FEX execution are separate questions: the package installs and starts on a 16 KiB-page
  kernel, where the device report lists FEXCore's 4 KiB-page requirement as a blocker.

## Package validation

After `zipalign` and `apksigner`, the script inspects the finished APK and stops on the first failure:

- the file exists and is not empty, and holds native libraries for the selected ABI only, including
  `libdcp_android.so` and `libc++_shared.so`;
- every packaged `.so` has the ELF machine of that ABI (`AArch64` or `Advanced Micro Devices X86-64`, read with
  `llvm-readelf -h`), not only the right directory name;
- `libdcp_android.so` exports the `NativeBridge` JNI symbols and every library it needs is a system library
  (`android`, `log`, `dl`, `m`, `c`) or is packaged;
- with `-Fex`, the library contains the FEXCore backend and the pinned FEX commit;
- for x86_64, the library contains the native x86-64 backend and no FEXCore backend, and the package holds no FEX
  notices or FEX libraries;
- `assets/licenses/` holds the project license, `THIRD_PARTY_NOTICES.md` and, with `-Fex`, the FEX, SoftFloat-3e and
  cephes notices (Gradle task `dcpLicenses`; see `android/THIRD_PARTY_NOTICES.md`);
- no entry name looks like game data (`.self`, `.elf`, `.pkg`, `.cpk`, `.sprx`, `.sfo`, `eboot`, title ids).

The APK path is printed only after these checks (`validated APK: ...`). They check the package, not its behaviour.

## Linking FEXCore

`libdcp_android.so` links the twelve FEX archives in one `--start-group` (FEXCore, Common, CommonTools,
JemallocLibs, cpp-optparse, tiny-json, FEXCore_Base, fmt, xxHash, cephes, SoftFloat-3e, rpmalloc), then `atomic`,
`android`, `log`, `dl`, `m`, with `--no-undefined`, `max-page-size=16384` and `--exclude-libs,ALL` (FEX symbols are not
exported; JNI symbols live in the project's own objects). Inspected with the NDK's `llvm-nm` and `llvm-readelf` on the
archives built by `build_593`: all archives are AArch64 ELF64 with no absolute relocation in any `.text` section (PIC); the symbols
left undefined after resolving the archives against each other are bionic and fortify functions, libc++ (`std::__ndk1`,
so the `c++_shared` runtime that Gradle selects), `libclang_rt.builtins` (outline atomics, 128-bit helpers, `__clear_cache`),
libunwind (`_Unwind_Resume`) and `libatomic` (a stub in NDK r30). Four SoftFloat symbols
(`softfloat_commonNaNToF16UI`, `softfloat_mulAddF128`, `softfloat_roundPackToF16`, `softfloat_roundToUI32`) are undefined
in the archive, but only inside `f128_to_f16`, `f128_mulAdd` and `f128_to_ui32`, which nothing references, so the
linker never pulls those objects. This is static inspection; the link itself has not run.

The FEX header directories are `SYSTEM` include directories of the target (`android/native/fex_includes.cmake`), so FEX's
own warnings are hidden while the project's `-Wall -Wextra` still applies to its sources.

## libadrenotools and bundled drivers

`.\tools\build-android.ps1 -Fex -Gpu` is the whole procedure: no WSL, no Mesa build and no manual download. With
`-Gpu` on arm64-v8a, the script:
- fetches libadrenotools at `8fae8ce2` with linkernsbypass at `aa397589` into `build/android/adrenotools/src`,
  verifying both commits;
- builds the `adrenotools`, `hook_impl` and `main_hook` targets with the NDK (API 30, `c++_static`,
  `max-page-size=16384`, 4 jobs) in a build directory named by its inputs, which the next build reuses;
- hands the build directory to CMake (`DCP_ADRENOTOOLS_*`, linked into `libdcp_android.so`) and the two hooks to
  Gradle as `jniLibs`;
- downloads the driver package of each `android/drivers/<id>.txt` into `cache/deps/drivers/<id>/<version>/` unless a
  copy with the pinned SHA-256 is already there, verifies the package and its library (hashes, `meta.json`, ELF,
  dependencies, minimum API) and bundles each once under `assets/drivers/<id>/`, with its license.

The hooks use the static C++ runtime because they load in a linker namespace that cannot see the APK's
`libc++_shared.so`. Package validation fails when the library lacks libadrenotools, a hook is missing, the bundled
driver or its license is missing or differs from the pin, or a build without `-Gpu` still carries any of them. FEXCore
is not rebuilt for this.

**Bundled drivers** (catalog, pins and licenses in `android/drivers/` and `android/licenses/drivers/`; described in
[ANDROID_VULKAN.md](ANDROID_VULKAN.md#drivers)): Mesa Turnip 26.3.1, Mesa Turnip Legacy 26.3.1, Turnip faux123 1.3.1,
Stable Turnip v2 (Mesa 26.2.3), PanVK Faux123 2.0.0, PanVK JimVulkan r10 and PanVK Kbase 26.3.1. The build stops if a
descriptor is invalid (exactly one `bundled` and one `legacy` driver, no repeated package or library), or a package,
library or license does not match it. The seven take an estimated 31.2 MB of the APK, 29.3 MB more than in 2.0.0. They are stored once each in the APK and extracted on
the device only when a start needs one; nothing is downloaded at run time.

A build with all of them, and the tests:

```powershell
.\tools\build-android.ps1 -Fex -Gpu
.\tools\test.ps1
```

## Build and test reports

`build.ps1`, `build-android.ps1`, `build-android-device.ps1` and `test.ps1` print a progress area (stage, running item,
elapsed time, passed and failed) and end with one report. Their output goes to log files while it is produced.

| Command | What runs |
| --- | --- |
| `.\tools\test.ps1` | the current development focus |
| `.\tools\test.ps1 -Full` | every Windows test, the Android script and Java tests, and the Linux ones through WSL |
| `.\tools\test.ps1 -AndroidTests` | the Android test groups |
| `.\tools\test.ps1 -AndroidAll` | Android prerequisites and tests, the ARM64 debug, `+FEX` and `+FEX+GPU` builds, the x86-64 debug build, the signed ARM64 release (`-RequireSigned -NoDist`) and the validation of its APK |
| `.\tools\test.ps1 -All` | the incremental Windows and Linux (WSL) builds, the full tests and the Android validation |
| `bash tools/build.sh --validate-all` | on Linux: the build, the tests and the Android checks that run there; Android packages are built on Windows only |

Both start with the release signing check, so a missing key is reported before anything is built; the builds that need no
key still run. `-AndroidAll` and `-All` need no device and copy, install or start nothing. A failed step does not stop the ones that
do not depend on it; what depends on it is reported as blocked. An APK counts only when the build that just ran wrote
it. The exit code is 0 when everything passed, 1 for a failure or an interruption and 2 for an incomplete run. `-Full`
alone exits with 3 and prints `INCOMPLETE:` when nothing failed but a required part did not run.

The file to attach or share is **`build\logs\validation\latest\summary.txt`**. Each run also keeps its own
`build\logs\validation\run_NNN` folder with `validation.log` (everything), `summary.txt`, `summary.json` and one log per
step; earlier runs are never overwritten. Passwords, tokens and keystore properties are masked in these files.

`-Verbose` (`--verbose` with `tools/build.sh`) prints the full output in the terminal. With the `CI` variable set, a
single build or test script is not captured. When the Android SDK licenses are not accepted yet, `build-android.ps1`
runs uncaptured so that you can answer `sdkmanager`.

## Script compatibility and caches

`tools\build-android.ps1` runs in Windows PowerShell 5.1 and PowerShell 7, under `Set-StrictMode -Version Latest`.

- **Collections.** `$x = if (...) { @(...) } else { @() }` unrolls: with nothing or one item the variable is `$null` or a
  scalar and `.Count` throws. A fresh FEX checkout has no `build\android\fex\patches.applied`, so its first build
  stopped there, while a tree that already had the marker hid the fault. Such variables start as `@()` and are assigned
  inside the `if`.
- **Bounded processes.** `Invoke-BoundedProcess` (the FEX probes) builds one quoted command line, because
  `ProcessStartInfo.ArgumentList` does not exist in Windows PowerShell; `Process.Kill($true)` does not either, and the
  fallback is `taskkill /T /F` on the started process id, only while that process still runs. A pipe left open by
  another process stops being read after ten seconds. No process is ever stopped by name.
- **Dependencies.** Each step installs the MSYS2 packages it needs itself. This port has no FFmpeg step; OpenSSL, the
  only MSYS2 build, installs its tools when it has to be built. A port that adds FFmpeg must request `bzip2` and
  `pkgconf` in the FFmpeg step, not only when OpenSSL is rebuilt.
- **Caches.** `build\android\fex` (with its marker), the OpenSSL build and `cache\deps` are kept between builds; none has
  to be deleted to reproduce or verify these cases, which `tests\android\android_package_tests.ps1` covers in temporary
  directories.

The two corrections and their tests come from the Android port of God of War Sons of Sparta.

## SDK tooling messages

Two messages in the log are not errors and are left as they are:

- `The SDK Manager CLI tool (sdkmanager) is deprecated. Use Android CLI instead.` The command-line tools 22.0 ship
  `android.exe` with `android sdk list|install|update|remove`. Its documentation does not describe license acceptance,
  exit codes or NDK package ids, and its first run unpacks its own files under `~\.android` and shows data-collection
  terms (`--no-metrics` disables the collection). The script therefore keeps `sdkmanager`, whose license and error
  handling is implemented and tested here, and does not run `android.exe`. Revisit it when those points are documented.
- `This version only understands SDK XML versions up to 3 but an SDK XML file of version 4 was encountered.` Printed by
  Android Gradle Plugin 8.7.3 while reading the SDK's `package.xml` files, which already contain version 4 elements
  (`repository2/04`) for packages installed by Android Studio and by cmdline-tools 22.0. The build continues after it.
  The remedy is a newer AGP, which is a project-wide upgrade not made for a warning.

## Release identity and signing

| | Debug (arm64-v8a) | Release (arm64-v8a) |
|---|---|---|
| Application ID | `io.github.dragonscrownpropc.dev` | `io.github.dragonscrownpropc` |
| Launcher label | Dragon's Crown Pro PC (Android dev) | Dragon's Crown Pro PC |
| versionName | `<version>-android-dev` | `<version>` (2.2.0) |
| versionCode | major × 10000 + minor × 100 + patch (20200) | the same |
| Signed with | the SDK's local debug keystore | the maintainer's release key, configured outside the repository |

The version comes only from `project(VERSION)` in `CMakeLists.txt`. Debug keeps the development ID through
`applicationIdSuffix`, so the development app and the public app are separate Android packages with separate data;
both can be installed at the same time. Debug builds are signed with the SDK's debug keystore and `apksigner verify`
runs after the build.

A Release build is signed when all four Gradle properties below are set, either in `%USERPROFILE%\.gradle\gradle.properties`
(never the repository's `android\gradle.properties`) or as `ORG_GRADLE_PROJECT_<name>` environment variables. Setting only
some of them stops the build; the keystore must exist and must be outside the repository. The script creates no key,
prints no password, and never signs a Release APK with the debug key.

```properties
dcpReleaseStoreFile=D:/keys/dragons-crown-pro-pc-release.jks
dcpReleaseStorePassword=...
dcpReleaseKeyAlias=dragons-crown-pro-pc
dcpReleaseKeyPassword=...
```

The APK is signed with the v2 and v3 schemes. Android installs an update over an existing app only when both are
signed with the same key, so the same release key must sign every future release; losing it means players must
uninstall (losing app data) to move to a newer APK.

`android\release-certificate.txt` pins the release certificate: one line with the SHA-256 digest of the certificate
(public information, not a secret; `#` comments are allowed). After the build, `-Configuration Release -Fex -Gpu`
copies the APK to `dist\DragonsCrownProPC-v<version>-android-arm64.apk` with a `.sha256` file only when `apksigner`
verifies it, it has exactly one signer, that signer is not the Android debug certificate and its digest equals the pin.
Otherwise the build ends with `no public APK: <reason>` and `dist` holds no Android APK. Nothing is published.

`.gitignore` excludes `*.jks`, `*.keystore`, `keystore.properties` and `signing.properties`.

`-RequireSigned` (arm64-v8a Release) turns a missing or wrong signature into a failure: before anything is compiled the
script checks that the four properties are set, that the keystore exists outside the repository, that the passwords open
the key and that its certificate is the pinned one (with the JDK's `keytool`, passwords passed through the environment);
after the build it requires `apksigner` to verify that certificate. Add `-Check` to run only the check. Without the
switch a Release build behaves as above.

`-NoDist` leaves `dist\` untouched. Without it, a Release build that is not public (for example unsigned) removes the
public APK of the same version from `dist\`.

### Configuring the key for this computer

A value set in one PowerShell window (`$env:ORG_GRADLE_PROJECT_...`) reaches the builds started from that window only,
`.\tools\test.ps1 -All` included, and is gone when the window closes. This sets the four values for the current window
and asks for the password without showing or storing it (a PKCS12 keystore has one password for the store and the key):

```powershell
& {
    $secret = [Net.NetworkCredential]::new('', (Read-Host 'Keystore password' -AsSecureString)).Password
    $env:ORG_GRADLE_PROJECT_dcpReleaseStoreFile = 'D:\keys\dragons-crown-pro-pc-release.p12'
    $env:ORG_GRADLE_PROJECT_dcpReleaseStorePassword = $secret
    $env:ORG_GRADLE_PROJECT_dcpReleaseKeyAlias = 'dragons-crown-pro-pc'
    $env:ORG_GRADLE_PROJECT_dcpReleaseKeyPassword = $secret
}
```

To keep the values instead, add the four lines to `%USERPROFILE%\.gradle\gradle.properties` yourself:

```powershell
New-Item -ItemType Directory -Force "$env:USERPROFILE\.gradle" | Out-Null
notepad "$env:USERPROFILE\.gradle\gradle.properties"
```

Save the file as UTF-8 **without** a byte order mark. It is a Java properties file: write the keystore path with `/`,
and write each `\` of a password as `\\`. The file holds the passwords in clear text, so keep it in your own user
profile. To check that a keystore is the release one, compare its `SHA256:` line (without the colons) with
`android\release-certificate.txt`:

```powershell
keytool -list -v -keystore D:\keys\your-release.jks
```

Then check the whole configuration without building:

```powershell
.\tools\build-android.ps1 -Configuration Release -Fex -Gpu -RequireSigned -Check
```

A different key cannot replace a lost one: Android refuses the update, and players would have to uninstall.

## Build and copy to a device

One command builds the signed release APK (incremental, FEXCore and video core), validates it and copies it to the
device connected over USB:

```powershell
.\tools\build-android-device.ps1
```

```powershell
.\tools\build-android-device.ps1 -CopyOnly
.\tools\build-android-device.ps1 -Serial SERIAL
.\tools\build-android-device.ps1 -Destination /sdcard/Download/other-name.apk
```

- **Device.** USB debugging must be on and accepted on the device. With one authorized USB device it is used
  automatically; with several you pick a number (`-Serial` skips the question). Emulators and wireless connections are
  ignored, and a device that cannot run arm64-v8a or is older than Android API 30 is refused before the build.
- **Build.** It runs `build-android.ps1 -Configuration Release -Fex -Gpu -RequireSigned -NoDist` in the same PowerShell
  (5.1 or 7), so the official APK and `.sha256` in `dist\` are not replaced or removed and the version does not change.
- **Validation.** Only `build\android\apk\dragons-crown-pro-pc-android-arm64-v8a-release.apk` is copied: it must match
  its `.build.txt`, carry the pinned certificate (also compared with the official APK of the current version when it is
  in `dist\`), application ID `io.github.dragonscrownpropc`, arm64-v8a only, FEXCore, the video core and its build
  fingerprint. After a build it must be that build's APK. `-CopyOnly` skips the build and needs no key.
- **Copy.** The destination must be an `.apk` under `/sdcard/`, outside `/sdcard/Android`. The file is pushed under a
  temporary name and renamed once its SHA-256 matches on the device. The destination itself is then checked (regular
  file, size, SHA-256, resolved path, active Android user); until it passes, an earlier copy is kept aside and put back
  on failure. A file that the media index attributes to another application is not overwritten.
- **Visibility.** A file written by `adb` can stay pending in Android's media index, which hides it from file managers.
  The script asks Android to scan the file, publishes its own entry if it is still pending, and reads the index back.
  When the index does not confirm the file, it says so instead of reporting it as visible.
- **Install.** Nothing is installed, started or uninstalled. Open the Downloads folder on the device and install the
  APK yourself; signed with the same key, it updates the installed app and keeps its saves.

For another project, the values to change are at the top of `tools/build-android-device.ps1`; the device and transfer
logic is in `tools/_android_device.ps1` and the signing check in `tools/_android_signing.ps1`.

The public package is not debuggable, so `run-as` and `.\tools\android-logs.ps1` read only the development packages;
players send the public app's logs with its Bug Report page.

## Install, logs and emulator

To test on a physical device, use `.\tools\build-android-device.ps1` (above). The commands below are for the development
(Debug) packages and emulators.

```powershell
adb devices
adb install -r build\android\apk\dragons-crown-pro-pc-android-arm64-v8a-debug.apk
adb shell am start -n io.github.dragonscrownpropc.dev/io.github.dragonscrownpropc.DevLauncherActivity
adb install -r build\android\apk\dragons-crown-pro-pc-android-x86_64-debug.apk
adb shell am start -n io.github.dragonscrownpropc.dev.x86_64/io.github.dragonscrownpropc.DevLauncherActivity
adb logcat -s DCP:V AndroidRuntime:E DEBUG:V libc:F
adb exec-out run-as io.github.dragonscrownpropc.dev ls files/logs
adb exec-out run-as io.github.dragonscrownpropc.dev cat files/logs/dcp_android_001.log > dcp_android_001.log
```

The launcher and the native worker process (`<application id>:native`) write to the same numbered session log. Over
USB, one command collects every session log, the app's logcat, crash entries and recorded exits into a new numbered
folder under `build\logs\android` (see
[ANDROID_TESTING.md](ANDROID_TESTING.md#collecting-logs-over-usb-and-05)):

```powershell
.\tools\android-logs.ps1
```

On the phone itself, the in-app "Export diagnostic log" button writes the same session log with its header (see
[ANDROID_TESTING.md](ANDROID_TESTING.md#diagnostic-log-and-export)).

`run-as` works on debug builds only; `android-logs.ps1` reads Release packages too. The emulator setup and what it can and cannot validate are in
[ANDROID_TESTING.md](ANDROID_TESTING.md).

## Native dependencies of later phases (proposed)

The runtime, video core and launcher are not built for Android yet. When they are, Android has none of the desktop's
system packages except zlib and the Vulkan loader:

| Dependency | Android approach |
|---|---|
| zlib (`libz.so`, a system library at API 30; not bundled), Vulkan loader (`libvulkan.so`), `liblog`, `libandroid` | From the NDK sysroot |
| Vulkan headers | Pinned to the version the video core expects (the NDK r28 copy was header version 275; check the selected NDK's) |
| SDL3, fmt, tsl-robin-map, Zydis, xxhash, Boost headers | Built from source at pinned versions into an Android prefix |
| FreeType, libpng | Fetched at the commits in `android/deps.txt` and built from source with the native library |
| OpenSSL | `libcrypto` and `libssl` 3.5.7 built from source by `tools/build-android.ps1`, for the installer (`launcher/crypto_openssl.cpp`) and online TLS (`src/net/websocket_posix.cpp`, trusting the system CA directory) |
| Xbyak | Not used on ARM64 |
| Mesa Turnip and PanVK drivers | Six pinned prebuilt packages bundled by `-Gpu` arm64 builds; see [ANDROID_VULKAN.md](ANDROID_VULKAN.md#drivers) |

**License note.** OpenSSL 3 is Apache-2.0, compatible with GPL-3.0 but not GPL-2.0-only. This project is
GPL-2.0-or-later and the Linux AppImage already bundles OpenSSL; the Android package, which links `libcrypto` and
`libssl` statically, is in the same position, to be confirmed rather than assumed.

Remaining CMake work for those phases: Android branches for the runtime (no non-PIE link, no `mallopt`), excluding
`src/isa_emulate.c` and `src/lzcnt_compat.c` on ARM64, and replacing the Xbyak shader-resource-table path.

## Distribution

| | Sideloaded APK (GitHub releases) | Google Play |
|---|---|---|
| targetSdk | Free | 35 now, 36 required for new apps from 2026-08-31 |
| Broad storage permission | Possible | Restricted |
| Bundled GPU drivers | Possible | Must be bundled, not downloaded |

The design avoids the broad storage permission. Releases ship a sideloaded APK on GitHub; Google Play is not used.
