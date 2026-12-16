# Android package: third-party code and notices

The Android package is part of Dragon's Crown Pro PC and is distributed under the project's license (GNU GPL
version 2, see `LICENSE`). It adds the following third-party code or adapted designs.

| Component | Where | License | Use |
| --- | --- | --- | --- |
| uncharted-android (NecroArchive/uncharted-android) | `src/guest_cpu.h`, `src/guest_cpu_native.c`, `src/guest_cpu_fex.cpp` (adapted) | GPL-2.0-or-later | guest CPU interface and FEXCore backend design (veneers, syscall bridge, thread setup) |
| uncharted_android (eladharels/uncharted_android, `d77e6c19`; `TouchControllerOverlay.java` and the overlay keys of `GamePrefs.kt`) | `TouchLayout.java`, `TouchControllerOverlay.java`, `TouchSettings.java` (adapted) | GPL-2.0-or-later | on-screen controller, layout editor and layout storage |
| uncharted-android (NecroArchive/uncharted-android, `aa151a51`; `gpu/shim/bbport_touchpad.cpp`, `src/runtime_pad.c`) | `TouchLayout.java`, `pad_android_map.h` (behaviour adapted) | GPL-2.0-or-later | floating stick and the merge of on-screen and gamepad input |
| Bachata S4 FEX guest engine (zenithblue-oss/shadps4-arm64, `src/core/fex/fex_guest_engine.cpp`) | design credited in the files above | MIT | origin of the veneer and host-call design that uncharted-android adapted |
| FEX (FEX-Emu/FEX) at the commit in `android/fex/README.md` | linked into `libdcp_android.so` when built with `-Fex` | MIT | x86-64 to ARM64 translation |
| FEX patches `android/fex/patches/*.patch` | applied to the FEX checkout | MIT (FEX changes) | Android build, `pause` as `wfe`, libraries-only target, cache padding |
| fmt | static library linked with FEXCore | MIT | text formatting |
| xxHash | static library linked with FEXCore | BSD-2-Clause | hashing |
| cpp-optparse | static library linked with FEXCore | MIT | option parsing in FEX's common code |
| rpmalloc | static library linked with FEXCore | Unlicense (public domain, `UNLICENSE`) or the permissive grant in the checkout's `LICENSE` | allocator |
| tiny-json | static library linked with FEXCore | MIT | JSON parsing |
| cephes (128-bit math) | static library linked with FEXCore | BSD, as stated in the checkout's `LICENSE` | extended-precision functions |
| SoftFloat-3e (John R. Hauser, The Regents of the University of California) | static library linked with FEXCore | BSD-3-Clause, taken from the license header of its source files; the FEX checkout has no separate license file | IEEE floating-point emulation |
| range-v3 | headers compiled into FEXCore | Boost Software License 1.0 | ranges |
| unordered_dense | headers compiled into FEXCore | MIT | hash containers |
| jemalloc, VIXL, Zydis | in the FEX checkout, not linked into this build (`-DENABLE_JEMALLOC_GLIBC_ALLOC=OFF`; no VIXL or Zydis symbol in `libFEXCore.a`) | BSD-2-Clause (jemalloc), BSD-3-Clause (VIXL), MIT (Zydis) | their license files are still collected |
| FreeType 2.13.3 (commit in `android/deps.txt`) | static library linked into `libdcp_android.so` | FreeType License (or GPL-2.0) | `libSceFont` glyph metrics and rendering; portions of this software are copyright The FreeType Project (www.freetype.org) |
| OpenSSL 3.5.7, at the commit in `tools/build-android.ps1` | static `libcrypto` linked into `libdcp_android.so`; license in `assets/licenses/openssl/` | Apache-2.0 | `launcher/crypto.h` (`crypto_openssl.cpp`, as on Linux): package decryption and hashes |
| Noto Sans, Noto Sans TC, Noto Sans KR (`third_party/fonts`) | embedded in `libdcp_android.so` | SIL Open Font License 1.1 | stand-ins for the console system fonts |
| Android NDK C++ runtime (`libc++_shared.so`) | packaged by Gradle | Apache-2.0 with LLVM exception | C++ standard library |
| shadPS4 video core (`gpu/`) | compiled into `libdcp_android.so` with `-Gpu` | GPL-2.0-or-later | GNM, VideoOut, shader translation, Vulkan renderer |
| Dragons-crown-android by Shmubbier (adapted, not copied as files) | compiled into `libdcp_android.so` | GPL-2.0-or-later | the indexed triangles quad route and Android Performance Hints (`android/native/dcp_adpf*`) |
| Dear ImGui, magic_enum, miniz, sirit, SPIRV-Headers, half, AMD register headers | compiled in with `-Gpu` | MIT, MIT, MIT, BSD-3-Clause, MIT-style (Khronos), MIT, MIT | video core dependencies |
| Boost, fmt, robin-map, xxHash, Vulkan Memory Allocator, Vulkan-Headers, SDL3 (headers only) | compiled in with `-Gpu`; headers taken from the MSYS2 CLANG64 packages | BSL-1.0, MIT, MIT, BSD-2-Clause, MIT, Apache-2.0 or MIT, Zlib | video core dependencies |
| DejaVu Sans (`gpu/third_party/fonts`) | embedded with `-Gpu` | DejaVu fonts license | in-game menu font |
| libpng 1.6.58 (commit in `android/deps.txt`) | static library linked into `libdcp_android.so` with `-Gpu`; license in `assets/licenses/libpng/` | libpng License (PNG Reference Library License version 2) | character appearance art and the launcher's character pictures |
| libadrenotools (bylaws/libadrenotools) and linkernsbypass, at the commits in `tools/build-android.ps1` | linked into `libdcp_android.so`; `libhook_impl.so` and `libmain_hook.so` packaged, with `-Gpu` on arm64 | BSD-2-Clause | loads a bundled or imported Vulkan driver without root |

`tools/build-android.ps1 -Fex` copies the license files of the FEX checkout into `build/android/notices/fex/` and writes
`External_SoftFloat-3e-LICENSE.txt` from the distinct license headers of the SoftFloat-3e sources (verbatim). Gradle
packages that folder, this file and the project `LICENSE` in the APK under `assets/licenses/`, and the script's package
validation fails when one is missing.

## Bundled Vulkan drivers

Packaged with `-Gpu` on arm64-v8a under `assets/drivers/<id>/`; each license is `assets/licenses/drivers/<id>-LICENSE.txt`
(`android/licenses/drivers/`). Release, package, hashes and corresponding source are pinned in `android/drivers/<id>.txt`.

| Id | Project and release | Mesa source | License |
| --- | --- | --- | --- |
| `turnip` | Mesa Turnip 26.3.1, binary from [v3kt0r-87/Mesa-Turnip-Builder `29_nov_2026`](https://github.com/v3kt0r-87/Mesa-Turnip-Builder/releases/tag/29_nov_2026) | [mesa-26.3.1](https://gitlab.freedesktop.org/mesa/mesa/-/tree/mesa-26.3.1), unmodified | MIT |
| `turnip-legacy` | Mesa Turnip 26.3.1 for API 29, binary from [TomerGamerTV/adreno-vulkan-drivers `drivers-2026-11-24-r2`](https://github.com/TomerGamerTV/adreno-vulkan-drivers/releases/tag/drivers-2026-11-24-r2) | [mesa-26.3.1](https://gitlab.freedesktop.org/mesa/mesa/-/tree/mesa-26.3.1), unmodified | MIT |
| `turnip-stable-v2` | Stable Turnip v2 (experimental), [whitebelyash/AdrenoToolsDrivers `stu_v2`](https://github.com/whitebelyash/AdrenoToolsDrivers/releases/tag/stu_v2) (build scripts GPL-3.0, not redistributed) | [whitebelyash/mesa-unified `fbc44a3bcc`](https://github.com/whitebelyash/mesa-unified/tree/fbc44a3bcc21f8a503fde9cca99d8a7a8e3fb956), Mesa 26.2.3 | MIT |
| `turnip-faux123` | [faux123/turnip-faux123-driver `v1.3.1`](https://github.com/faux123/turnip-faux123-driver/releases/tag/v1.3.1) | Mesa 26.3.0-devel with the patches named in that release | MIT |
| `panvk-faux123` | [faux123/panvk-faux123-driver-ace `v2.0.0`](https://github.com/faux123/panvk-faux123-driver-ace/releases/tag/v2.0.0) | Mesa `5a07217f034b` with the zenithblue-oss mali_kbase series and faux123's patches | MIT; kbase UAPI headers GPL-2.0 WITH Linux-syscall-note |
| `panvk-jimvulkan` | [JimVulkan/mali-panvk `v1.6.0`](https://github.com/JimVulkan/mali-panvk/releases/tag/v1.6.0), package r10 | the repository's source tree | MIT; its NOTICE lists Apache-2.0, BSD, Zlib and BSL-1.0 parts |
| `panvk-kbase` | [zenithblue-oss/panvk-kbase-android `panvk-kbase-v26.3.1`](https://github.com/zenithblue-oss/panvk-kbase-android/releases/tag/panvk-kbase-v26.3.1) | Mesa `5a07217f034b` with the repository's patch series | MIT; kbase UAPI headers GPL-2.0 WITH Linux-syscall-note |

With `-Gpu`, `tools/build-android.ps1` collects those license files into `build/android/notices/gpu/`, packaged under
`assets/licenses/gpu/`, and on arm64 the libadrenotools and linkernsbypass licenses into
`build/android/notices/adrenotools/`, packaged under `assets/licenses/adrenotools/`.

No game data, game executables or game-derived assets are part of the package. The app icon is the project's own
(`packaging/icons`).

A release APK that includes FEXCore must carry the license texts of every statically linked component listed above.
