# Android Vulkan

Status: **capability probe and smoke test run on one physical device (Realme 10, Mali-G57 MC2, AND-03 package).
Snapdragon/Adreno with a bundled Turnip through libadrenotools is the primary target (implemented, not built or run on
a device); Mali and other GPUs are experimental.**
Renderer behaviour on the desktop is described in [GRAPHICS.md](GRAPHICS.md); this document covers what changes on
Android phones.

## Implemented in phase 02

- **Loader** (`android/native/vulkan_loader.cpp`): `libvulkan.so` is opened with `dlopen` at runtime, so the package
  starts and reports "Vulkan unavailable" on a device without Vulkan instead of failing to load.
- **Capability probe** (`android/native/vulkan_probe.cpp`): creates an instance only (no device, no window) at
  `min(loader, 1.3)` and reports, per physical device: name, type, vendor and device id, API version, raw driver
  version, driver name, info, id and conformance (`VK_KHR_driver_properties` or 1.2), tessellation and geometry
  shaders, shader capabilities, descriptor and other limits, queue families, memory heaps and types, every device
  extension, and the feature bits the renderer reads. The feature query is the C-API form of
  `QueryDeviceInfo` in `gpu/shadps4/video_core/renderer_vulkan/vk_compat_device.cpp`, and the verdict comes from the
  shared `gpu/shim/dcp_vulkan_compat.h` (`Evaluate` for the 1.3, 1.2 and 1.1 profiles with the exact missing items,
  `Negotiate` for the automatic choice), so it is the decision the renderer itself would make on that driver.
- **Driver policy**: the vendor driver is used. Mali is evaluated like any GPU and never rejected by name. The report
  names the driver family (Qualcomm proprietary, Mesa Turnip, ARM proprietary). Phase 02 had no Turnip loading; see
  [Drivers](#drivers).
- **Smoke test** (`android/native/vulkan_smoke.cpp`, `VulkanSmokeActivity`): only when the user presses its button.
  Rewritten in AND-05, see [Smoke test lifecycle](#smoke-test-lifecycle-and-05).

## Realme 10 results (AND-03 package, physical device)

Confirmed by the exported diagnostics and logcat of one session (Android 14, API 34, MediaTek MT6789):

- The probe works: Mali-G57 MC2, Vulkan 1.1.177 (instance 1.3, effective 1.1), driver r32p1, conformance 1.2.6.0,
  tessellation and geometry shaders present, `shaderInt64 0`, `shaderFloat64 0`, `shaderClipDistance 0`.
- **No renderer profile fits.** The 1.1 profile, the least the renderer accepts, misses
  `VK_EXT_vertex_attribute_divisor`, `VK_EXT_robustness2`, `sparseBinding`, `sparseResidencyBuffer`, sparse binding on
  the graphics queue, `VK_KHR_draw_indirect_count`, `VK_EXT_extended_dynamic_state`, `VK_EXT_extended_dynamic_state2`
  and `VK_EXT_shader_demote_to_helper_invocation`. Dynamic rendering and synchronization2 are also absent; those two
  already have fallbacks (render passes, legacy barriers).
- **The smoke test created a 2161x1080 swapchain (format 37) and presented 32 frames, but the screen stayed black.**
  Logcat order: `VulkanSmokeActivity` resumed; 17 ms later ColorOS started its `SecurityCheckActivity` above it; the
  smoke activity paused, its surface was destroyed, the test stopped (32 frames in about 0.4 s) and the result was
  recorded; when the user returned 4 s later the activity resumed with a new surface, but the old code returned early
  from `surfaceCreated` because a result already existed, so nothing was ever drawn again.
- **Confirmed defect:** the one-shot design (stop on the first surface loss, never render on a later surface).
  **Suspected, not established:** whether any of the 32 frames reached the display before the overlay covered it;
  the 0.4 s window and the immediate overlay make it impossible to tell from the logs.

## Smoke test lifecycle (AND-05)

Implemented, compiled only with `-fsyntax-only`, not run:

- A render thread owns the instance, device, surface and swapchain. `surfaceCreated` and `surfaceChanged` hand it the
  new `ANativeWindow`; `surfaceDestroyed` takes it back with a bounded wait (1.5 s) for the thread to release it.
  `onPause` and `onResume` only set visibility; no callback blocks the main thread on Vulkan work.
- **Pause and resume.** While the activity is invisible or has no surface, nothing is acquired or presented and the
  run time does not advance. A new surface after an interruption (ColorOS security check, notification shade,
  rotation, app switch) creates a new `VkSurfaceKHR` on the existing device and a new swapchain.
- **Recreation.** Superseded in AND-06: see [Swapchain and pre-rotation](#swapchain-and-pre-rotation-and-06).
  `VK_ERROR_SURFACE_LOST_KHR` rebuilds the surface. A 0x0 extent drops the swapchain until the window has a size.
- **Visible pattern.** Six colored vertical bars scroll one step per frame and a black box in the top-left corner shows
  the frame counter in white digits, drawn with `vkCmdClearAttachments` rectangles (no shaders). A frozen or black
  screen is therefore distinguishable from a running one.
- **Bounded.** Acquire waits 100 ms per attempt, fence waits are sliced at 100 ms with a 5 s limit, the visible run
  time is capped at 60 s, and Back or the **Finish test** button stop it on a worker thread; the result replaces the
  surface on screen instead of leaving it black.
- **Offscreen readback**, reported separately from presented frames: the same pattern is rendered into a 256x144
  RGBA8 image, copied to a host-visible buffer and compared pixel by pixel with the CPU reference
  (`android/native/vulkan_smoke_model.h`); the result line says how many pixels matched. A readback match proves the
  device renders the pattern; a presented-frame count proves only that presentation calls succeeded.

## Swapchain and pre-rotation (AND-06)

**Confirmed on the Realme 10 (AND-05 package, `dcp_android_002.log`).** The offscreen readback matched:
`verified: 36864 of 36864 pixels match (256x144 RGBA8 offscreen, 114 clear rectangles)`. Presentation did not: two
runs rebuilt the swapchain after every frame (1034 frames with 1035 swapchains, 1034 recreations and 1034 suboptimal
results; a second run of 630 frames). Surface: 2161x1080, format 37, `currentTransform` `ROTATE_90` (0x2); the
swapchain used `IDENTITY` (0x1), 8 images.

**Cause (confirmed by inspection).** Android reports `VK_SUBOPTIMAL_KHR` for every present whose `preTransform`
differs from the surface's `currentTransform`. The smoke test chose `IDENTITY`, treated suboptimal as a reason to
rebuild, and rebuilt with `IDENTITY` again: one recreation per frame, forever. A single render-finished semaphore
shared by all images could also be destroyed while the last present still waited on it.

**Correction (implemented, compiled with `-fsyntax-only` only, not run on the device):**

- `preTransform` is the surface's `currentTransform` when it is a supported rotation (identity otherwise). For 90 and
  270 degrees the swapchain image takes the surface extent with its axes swapped, and the pattern is drawn rotated
  clockwise into it (`OrientedPattern` in `android/native/vulkan_smoke_model.h`), so the counter reads upright
  after the compositor's rotation. The direction follows the Vulkan specification and Android's pre-rotation
  guidance; the device has not confirmed it yet.
- `VK_SUBOPTIMAL_KHR` from acquire or present is a success: the frame is rendered and presented and counted
  separately. Only `VK_ERROR_OUT_OF_DATE_KHR`, a changed extent or a changed `currentTransform` (read from the surface
  capabilities before each frame) request a new swapchain. Requests are coalesced (one rebuild, first reason kept),
  and more than 8 rebuilds without a presented frame stop the test with an error instead of looping
  (`SwapchainPolicy`).
- One render-finished semaphore per swapchain image; the device is idle before the old swapchain's semaphores are
  destroyed. Acquire semaphores and fences stay per frame in flight.
- The desktop presenter (`gpu/shim/dcp_present.h`, `SwapchainHealth`) rebuilds once on suboptimal and then keeps the
  swapchain; it was consulted, but the smoke test follows the stricter rule above because pre-rotation makes a
  suboptimal result permanent and expected on Android.
- Result counters: frames acquired and submitted, presentations accepted (success and suboptimal), suboptimal
  acquires, active seconds and presentations per second, surfaces, swapchains, recreations by reason (out of date,
  extent, transform), surface losses, pauses, and the last swapchain configuration (surface and image extent, format,
  surface transform, `preTransform`, supported transforms, image count). These count API calls: they do not prove that
  pixels reached the screen; the readback and the tester's eyes do.
- Host tests in `tests/vulkan_smoke_model_tests.cpp`: `preTransform` choice, image extent per rotation, pixel-exact
  orientation of the pattern for all four rotations, 1000 suboptimal presents on an unchanged Realme surface
  rebuilding nothing, one rebuild per transform or extent change, coalescing, and the loop guard. Added to the suites;
  not compiled or run in this pass.

## Mobile renderer profile audit (AND-05)

What the renderer actually uses for each item Mali-G57 lacks, read in `gpu/shim/dcp_vulkan_compat.h` and
`gpu/shadps4`. No renderer code was changed: the renderer is not in the Android package yet, no change could be
compiled or run, and the desktop paths must stay unchanged. Each line is a plan, not an implementation.

| Missing on Mali-G57 | Where the renderer uses it | Fallback assessment |
|---|---|---|
| Sparse binding and residency (graphics queue) | The buffer cache's arenas are sparse buffers bound with `bindSparse` (`buffer_cache.cpp`, `buffer.cpp`) | Committed arenas implemented (see "Video core state on Android"); never run. |
| `VK_EXT_robustness2` (`nullDescriptor`, robust access 2) | Required at device creation (`vk_instance.cpp`); unbound slots rely on null descriptors | Feasible: dummy buffer and image bound in empty slots; out-of-bounds behaviour must be checked per shader. Medium. |
| `VK_EXT_vertex_attribute_divisor` | Only for instance step rates 0/1 (`GetVertexInputs` in `vk_graphics_pipeline.cpp`) | Feasible and narrow: divisor 1 needs no extension; other divisors can be computed in the fetch shader from the instance index. Whether the game uses step rates other than 1 must be traced first. |
| `VK_KHR_draw_indirect_count` | `drawIndirectCount` and `drawIndexedIndirectCount` when a count buffer exists (`vk_rasterizer.cpp`) | Feasible only if the game issues count-based indirect draws; otherwise unused. Needs a trace. |
| Extended dynamic state 1 and 2 | Pipelines declare these states dynamic | Feasible but wide: the states move into the pipeline key, multiplying pipelines. |
| `shaderDemoteToHelperInvocation` | Fragment `discard` and the emulated clip-distance discard shader (`emit_spirv_discard_frag.cpp`) | Feasible: `OpKill` or terminate-invocation instead, with derivative differences to check. |
| `shaderInt64` | `SetupCapabilities` declares `Int64` for every shader (`emit_spirv.cpp`) | **Blocker for every shader module**: the capability must become conditional and 64-bit operations lowered to 32-bit pairs where the game's shaders use them. |
| `storageBuffer8BitAccess` (also missing on Turnip a6xx, Adreno 642L) | Byte buffer loads and stores (`LoadBufferU8`, `StoreBufferU8`) | Implemented: without the feature the buffer is typed as 32-bit words; a load shifts the byte out of its word, a store clears and sets its byte with atomic AND and OR so the neighbouring bytes and concurrent writes are kept. On such devices storage-buffer descriptor ranges are rounded up to whole words inside the buffer. Needs `shaderInt8`. |
| `shaderClipDistance` | Clip distances | Existing fallback: clip distances are emulated with a discard shader (it also needs demote). |
| `shaderFloat64` | Only when a shader uses fp64 (`info.uses_fp64`) | Conditional already; fails only if a game shader uses fp64. |
| Dynamic rendering, synchronization2 | Rendering and barriers | Existing fallbacks: render passes and legacy barriers (1.2 and 1.1 profiles). |
| Push descriptors | Descriptor updates | Existing fallback: descriptor sets. |

Order proposed for a later phase: trace which of these the game actually exercises (divisors, count draws, fp64,
64-bit integer use), then int64 capability gating and demote, robustness2 replacements, extended dynamic state in the
pipeline key, and the non-sparse buffer cache last. A device that lacks only items with fallbacks would then be
reported by `Negotiate` as a fourth, mobile profile; until then the probe keeps reporting "no profile fits".

## 64-bit integers and the staged mobile renderer plan (AND-06)

**Device facts (confirmed by the Realme's Vulkan report).** `shaderInt64 0`, `shaderFloat64 0`, no sparse binding or
sparse residency for buffers.

**Int64 audit (confirmed by inspection of `gpu/shadps4/shader_recompiler`).**

- `SetupCapabilities` (`backend/spirv/emit_spirv.cpp`) adds `Int64` for every shader. The capability is not merely
  declared without need: `EmitContext` (`spirv_emit_context.cpp`) always defines the `u64` type and the constants
  `u64_one_value` and `u64_zero_value`, and a 64-bit `OpTypeInt` requires the capability. Removing the capability
  alone would therefore produce invalid modules.
- 55 IR opcodes take or return `U64` (`ir/opcodes.inc`): 64-bit shared-memory loads, stores and atomics, 64-bit buffer
  loads, stores and atomics, `PackUint2x32` and `UnpackUint2x32`, 64-bit add, subtract, shifts, bit counts, compares,
  selects and conversions. The frontend emits them for 64-bit scalar ALU work (`translate/scalar_alu.cpp`), 64-bit
  vector ALU and memory instructions, and lane masks.
- The DMA path (`info.uses_dma`, `DefineGetBdaPointer`) computes buffer device addresses in 64 bits; it is already
  conditional.
- `Float64` is already conditional on `info.uses_fp64`.

**Nothing in the renderer was changed.** Every change above touches code shared by the desktop renderer, the renderer
is not built into the Android package, and no shader of the game has been run through it on Android; a change that
could not be compiled or compared against the desktop SPIR-V would put the Windows and Linux renderers at risk for
no measurable gain on the phone.

**Staged plan (proposed):**

1. *Measure.* Run the recompiler on the game's shaders on the desktop (the shader dump) and record, per shader, which
   `U64` opcodes appear and whether `uses_dma` or `uses_fp64` is set. Output: how many shaders need 64-bit integers
   at all.
2. *Gate the type.* Record `uses_int64` in `Info` while translating (any `U64` value or opcode), define the `u64`
   type and constants only then, and add `Int64` only then. Desktop output for shaders without 64-bit values changes
   only by the missing unused declarations; compare the SPIR-V of every game shader before and after.
3. *Lower.* For a profile without `shaderInt64`, a lowering pass rewrites `U64` arithmetic, compares, shifts and
   selects into 32-bit pairs (`U32x2` with carry and borrow), and 64-bit buffer accesses into two 32-bit accesses.
   64-bit atomics have no exact 32-bit lowering; a shader that needs them is reported unsupported on that device.
4. *Non-sparse buffer cache.* Fixed device-local arenas with explicit copies instead of sparse buffers bound with
   `bindSparse`. The largest item; it decides whether this phone can render the game.
5. *Profile.* With the items above and the fallbacks in the audit table, `Negotiate` gains a fourth, mobile profile.

## Video core state on Android

No game frame has been rendered on Android. The arm64-v8a `libdcp_android.so` with the video core compiles and links;
the `-Gpu` APK has not been packaged or run.

- **Package.** `.\tools\build-android.ps1 -Fex -Gpu` builds the shared renderer sources as `dcpgpu_android`
  (`android/native/gpu.cmake`) and links it into `libdcp_android.so`. Vulkan is the only renderer and the vendor driver
  is used. Without `-Gpu` the package has no video core, and **Boot game** reports the first graphics function it
  reaches.
- **Platform layer.** Window, input subset and PNG decoding are Android implementations
  (`gpu_window_android.cpp`, `gpu_sdl_android.cpp`, `gpu_png_android.cpp`); SDL3 is not used, and libpng only by the
  character appearance runtime. Text input is
  cancelled. Trophy notifications are shown without their sound: there is no audio output yet. Cheats, Boss Battle, AI Companion Cooking and online play are not available in this package.
- **Imports.** All 97 `libSceGnmDriver` and 12 `libSceVideoOut` names the game imports are registered by the shared
  libraries (static comparison). They are bound through FEXCore host-call veneers, and the shared VideoOut port is the
  only one.
- **Surface.** `GameActivity` owns the `SurfaceView` in the `:native` process and hands the `ANativeWindow` to the
  renderer, which replaces its `VkSurfaceKHR` and swapchain when Android replaces the surface and presents nothing
  while hidden. The renderer does not pre-rotate: the compositor rotates, and `VK_SUBOPTIMAL_KHR` is possible.
- **Time limits.** 180 s for the first presented frame and 10 s for a requested stop, after which the native process
  is ended.
- **Shader resource tables.** On ARM64 an interpreter (`ir/passes/srt_program.h`) replaces the x86 JIT walker.
- **Buffers without sparse binding.** The buffer cache allocates whole 64 MiB arenas for the same guest address
  windows. The budget is a quarter of the largest device-local heap, between 256 MiB and 1 GiB. When two arenas merge
  their contents are copied, and bindings the current draw or dispatch already made are moved to the replacement before
  descriptors are pushed. Desktop builds keep sparse arenas.
- **Limits of those arenas.** Replaced arenas stay allocated and count against the budget; exceeding it stops the
  renderer with a message. One request can span at most two arenas (128 MiB). The tests cover the bookkeeping only, not
  GPU writes read back by the CPU.
- **Still required and without a fallback:** `VK_EXT_robustness2`, `VK_EXT_vertex_attribute_divisor`,
  `VK_KHR_draw_indirect_count`, extended dynamic state 1 and 2, demote-to-helper where the driver lacks it, and
  `shaderInt64`. On the Realme 10 the renderer is therefore expected to stop at the compatibility check, listing what
  is missing, before any logical device is created. `shaderFloat64` already has a lowering pass (`LowerFp64ToFp32`).

Log lines starting with `GPU milestone:` are printed once, when the step has happened: physical device selected, logical
device created, first shader translated, first draw, first submission, first flip and present. A presented flip does not
show that the picture is correct.

## Renderer scope

| Renderer | Android | Reason |
|---|---|---|
| Vulkan (1.3, 1.2, 1.1 profiles) | **Yes**, the only renderer | The video core is Vulkan-native, and Android provides Vulkan through the platform loader. |
| OpenGL (experimental) | No | The OpenGL renderer targets desktop OpenGL 3.3; Android provides OpenGL ES. A GLES port is not planned. |
| Direct3D 11 (experimental) | No | Windows only. |

This is a platform limitation and must be shown as one (the renderer setting lists only Vulkan on Android), not as a
silently hidden option.

## What the video core requires

From [GRAPHICS.md](GRAPHICS.md) ("Vulkan compatibility") and `gpu/shim/dcp_vulkan_compat.h`:

- One of three profiles: Vulkan 1.3 with `VK_KHR_push_descriptor`; Vulkan 1.2 with extended dynamic state 1 and 2,
  demote-to-helper and a list of features; or Vulkan 1.1 with the same list as extensions. The 1.2 and 1.1 profiles
  are experimental and have been verified only with fallbacks forced on a desktop GPU.
- On every profile: `VK_KHR_swapchain`, `VK_EXT_robustness2` (`robustBufferAccess2`, `robustImageAccess2`,
  `nullDescriptor`) and `VK_EXT_vertex_attribute_divisor`.
- Tessellation shaders, used to draw the game's rect and quad lists.
- Recommended: `shaderInt8`, `shaderInt16`, `shaderInt64`, 8- and 16-bit storage, `scalarBlockLayout`.
- Sparse buffers on the graphics queue for the 1.2 and 1.1 profiles.

Several of these are not universal on mobile drivers (robustness2, sparse binding, 64-bit integers in shaders,
tessellation performance). Whether the test device's driver exposes them is the first GPU question, answered with the
device-capability dump in [ANDROID_TESTING.md](ANDROID_TESTING.md). Until then every mobile GPU is untested.

## Drivers

The first Android release targets **Qualcomm Snapdragon with Adreno** running **Mesa Turnip** through
**libadrenotools**, with the native ARM64 renderer and FEXCore. The immediate physical test device is the **Motorola
Edge 30** (Snapdragon 778G+, Adreno 642L, 8 GB of RAM). Arm Mali and every other GPU stay supported as
**experimental**, on the system (vendor) driver with the Vulkan 1.1 compatibility paths below. 8 GB of RAM is the
minimum candidate; it is not a validated requirement. **Nothing in this section has run on a device yet**: the package
below is compatible by its sources and metadata, not tested with this game.

| GPU | Auto | Status |
|---|---|---|
| Adreno 6xx (including 642L), 7xx, on Android 14 or newer | bundled Turnip | intended, not validated |
| Adreno 8xx, or Android 11 to 13 | system driver; an imported package with Turnip selected | experimental |
| Mali and others | system driver; Turnip is never loaded | experimental |

**The bundled driver** is described by `android/turnip-driver.txt`:

| Field | Value |
|---|---|
| Driver | unmodified upstream Mesa 26.3.1 Turnip, KGSL backend (commit `fec8830e`) |
| Binary | [v3kt0r-87/Mesa-Turnip-Builder](https://github.com/v3kt0r-87/Mesa-Turnip-Builder), release `29_nov_2026`, `Turnip-26.3.1-EMULATOR.zip`, built by its CI with NDK r30 |
| SHA-256 | archive `a5f5b7b3e053eae38a5609d7ea2f8d98a89eec62fa2c0997e9084f4ebf696601`, `vulkan.turnip.so` `1598dca8e9c1078927a366c48e58abd6994ac552bbf2e3726c3144740cfb0cd8` |
| Minimum Android | API 34, as the package declares |
| License | Mesa, MIT (`android/licenses/Mesa-Turnip-LICENSE.txt`, packaged in the APK); the builder's scripts are GPL-3.0 |

**Why this release for the 642L.** The 642L reports KGSL chip id `0x06030500`, which Mesa lists in its A635 family
(`freedreno_devices.py`). On KGSL, Turnip needs to use 8-channel macrotiles on that family
([Mesa MR 45816](https://gitlab.freedesktop.org/mesa/mesa/-/merge_requests/45816), found as scrambled text on a 642L).
Releases 26.2.7, 26.2.8, 26.3.0 and 26.3.1 carry that fix; 26.2.6 and older do not. Among the prebuilt packages
reviewed, this was a stable-release, unpatched build with the fix; the others were older than the fix or snapshots of
Mesa's development branch. Its publisher keeps few releases: if the asset disappears, a build with an empty cache
stops and the descriptor must be updated.

**Preparation.** `tools/build-android.ps1 -Gpu` (arm64) downloads the archive once into `cache/deps/turnip/`, checks
the pinned SHA-256, the library's hash, `meta.json`, the ELF machine, 16 KiB segment alignment and the library's
dependencies, and packages it with its descriptor under `assets/turnip/`. Nothing in it is run on the build machine.
Builds without `-Gpu`, and x86-64 builds, carry no driver. On the device, the first native operation on an Adreno
installs it into `files/vulkan-driver/default/`: the archive hash is checked before extraction, the library hash after
it and again before each load, a new version replaces the old one only after it validates, and an intact installation
is reused.

**Selection** (`android/native/vulkan_driver.cpp`, `vulkan_driver_policy.h`):
- **Auto** (the only policy in packages built with `-Gpu`; an older manual Turnip or System choice is reset to Auto, keeping an imported package): the bundled Turnip when the KGSL chip id belongs to an enabled generation and the Android version
  suffices; otherwise the system driver, with the reason in the log. Imported packages are not used.
- **Turnip**: the imported package when there is one, else the bundled one. When it cannot be used the boot stops with
  the reason; there is no fallback.
- **System**: the vendor driver, on any GPU.

**Proof that Turnip is active.** When libadrenotools cannot open the custom library it loads the vendor driver without
reporting an error. After every Turnip load the provider creates an instance and requires
`VkPhysicalDeviceDriverProperties::driverID` to be Mesa Turnip. If it is not, or the driver finds no device, Turnip
mode fails and Auto switches to the system driver and says why. The report's `loaded:` line names the device and Mesa
version that answered.

**One driver per process.** The renderer (`vk_platform.cpp`), the Vulkan-Hpp dispatcher, VMA, the probe and the smoke
test all take `vkGetInstanceProcAddr` from `dcp_vulkan_driver_gipa()`, so vendor and Turnip pointers never mix. The
library stays loaded until the process ends. A new selection retires the idle worker process, so the next operation
starts with it.

**Loading** follows NecroArchive/uncharted-android (`CustomDriverProcAddr` in its `vk_platform.cpp`):
`adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, ...)`, then `dlsym(vkGetInstanceProcAddr)`. No root is
needed. As libadrenotools requires, `-Gpu` arm64 packages use legacy native-library packaging and pass the app's
`nativeLibraryDir` as the hook directory.

**Imported packages** use the libadrenotools layout: a flat zip with `meta.json` (`libraryName`, `name`,
`driverVersion`, `vendor`, `minApi`) and the library. **Import Turnip driver package** reads the zip through the
Storage Access Framework into `files/vulkan-driver/packages/<name>-<sha256>`; the rules of `DriverPackage.java` follow
`DriverInstaller.kt` of eladharels/uncharted_android:
- only plain files at the archive root (no paths, traversal or directories), with entry and size limits;
- a strict `meta.json`;
- a `*.so` ELF64 AArch64 shared object aligned for the device's page size;
- Mesa/freedreno only (vendor drivers are refused);
- the declared minimum API.

A rejected package leaves nothing behind.

**Capabilities.** Profile negotiation is unchanged and capability-driven. By its source, Mesa 26.3.1 exposes Vulkan 1.3
on Adreno 6xx with every requirement of the modern path: dynamic rendering, synchronization2, extended dynamic state
1/2, vertex divisor, robustness2, indirect count, demote, timeline semaphores, buffer device address, push
descriptors, native BC and Int64. It has no Float64, and no 8-bit storage on the A635 family (optional for the
renderer). Sparse buffers depend on the phone kernel's KGSL virtual buffer objects; without them committed arenas
replace sparse buffers, with a budget of a quarter of the device-local heap, at most 1 GiB. The Mali fallbacks (1.1
profile, static pipeline state, render passes, legacy barriers, software BC, Int64 lowering, deferred demote,
descriptor fallbacks, pixel diagnostics) stay and are selected only by what a device lacks.

### Building a driver yourself (optional)

Not part of the normal build. `tools/build-turnip-android.sh` (Linux or WSL, NDK r30) builds the same Mesa release
into an importable zip with Mesa's license and prints its SHA-256:

```bash
NDK=$HOME/android/android-ndk-r30 bash tools/build-turnip-android.sh
```

It needs git, python3-venv, bison, flex, glslangValidator, pkg-config, ninja and zip.

## Mobile-specific work

- **Surface lifecycle.** The Android surface is destroyed when the app goes to the background and recreated on return.
  The swapchain must be torn down and rebuilt without losing the device, and the game must pause while there is no
  surface. On the desktop the swapchain is rebuilt only on resize, mode changes and device loss.
- **Pre-rotation.** Phones report a transform for landscape; the swapchain should use the surface's
  `currentTransform` to avoid a compositor rotation pass.
- **Aspect ratio and cutouts.** Phones are typically 19.5:9 to 21:9. The existing True Ultrawide and aspect handling
  ([GRAPHICS.md](GRAPHICS.md), "True Ultrawide") applies to these ratios; display cutouts and rounded corners need
  safe-area insets for the HUD and the launcher. Whether True Ultrawide is enabled by default on phones is decided in
  phase 06.
- **Render resolution.** The existing render-resolution setting is the main performance control on phones; a default
  below native resolution is expected.
- **Refresh rate and pacing.** The game's native tick is 59.94 Hz. Phones often run at 90 or 120 Hz; the app should
  request 60 Hz for the surface (`ANativeWindow_setFrameRate`, API 30) unless the user enables high-frame-rate
  rendering. The native high-frame-rate mode multiplies GPU work and battery use; it stays available but off by
  default on Android.
- **Shader and pipeline cache.** Shader compilation runs on the CPU; the existing per-serial pipeline cache moves to app
  storage and must survive app updates. Cold-cache stutter is measured in phase 07.
- **Thermals.** Sustained performance on phones is lower than peak. Performance targets are measured after 15 minutes
  of play, not at start-up.
- **Memory.** GPU memory is shared with system RAM on phones; the 5 GiB guest direct-memory reservation and the GPU
  allocations compete for the same memory (see [ANDROID_ARM64.md](ANDROID_ARM64.md)).

## Vulkan 1.1 mobile compatibility paths (AND-10)

**Confirmed device results (`android_009.zip`, `dcp_android_011.log`, build `20261207-185319-4c4915a1+local`):**

- Realme RMX3630 (Android 14, API 34, MediaTek MT6789, Mali-G57 MC2, driver 32.1.0, physical device Vulkan 1.1.177,
  loader 1.3.0, vendor `0x13b5`, device `0x90930010`).
- CPU self-test passed (33 passed, 0 failed), Loader Check passed, Android surface acquired (`2161x1080`), and Boot
  Game reached the actual desktop-derived renderer.
- The renderer selected the Vulkan 1.1 profile and aborted at `vk_instance.cpp:340` (worker exit status 23) because six
  extensions were treated as mandatory: `VK_EXT_vertex_attribute_divisor`, `VK_EXT_robustness2`,
  `VK_KHR_draw_indirect_count`, `VK_EXT_extended_dynamic_state`, `VK_EXT_extended_dynamic_state2`, and
  `VK_EXT_shader_demote_to_helper_invocation`.

**Implemented (syntax-checked with Android NDK r30; full APK build and physical-device execution pending manual test):**

- **Capability-driven Vulkan 1.1/1.2 fallbacks (`gpu/shim/dcp_vulkan_compat.h`, `vk_compat_device.cpp`, `vk_instance.cpp`):**
  Desktop Vulkan 1.3 requirements remain unchanged. On Vulkan 1.2/1.1, the six extensions become capability-driven
  fallbacks; unsupported extensions and feature structs are never requested or chained, unavailable command pointers
  remain null, and `android/native/vulkan_probe.cpp` enables `allow_committed_arenas = true` so the launcher probe and
  renderer report identical verdicts and fallbacks. Optional extension feature structs (including
  `VK_EXT_custom_border_color` and `VK_EXT_image_robustness`) are queried before enabling.
- **Extended dynamic state 1 & 2 fallback (`vk_graphics_pipeline.*`, `vk_pipeline_cache.cpp`, `vk_scheduler.*`,
  `vk_rasterizer.cpp`, `vk_highlight_mask.cpp`, `vk_scene_resolution.cpp`):** When EDS1/EDS2 are absent, affected
  states move into `GraphicsPipelineKey::StaticDynamicState` (zeroed when EDS1/EDS2 are present so desktop keys are
  unaffected), viewports/scissors use core Vulkan 1.0 `eViewport`/`eScissor` clamped to `maxViewports`, vertex bindings
  use core `vkCmdBindVertexBuffers` with static strides, and core 1.0 dynamic states remain dynamic.
- **Vertex attribute divisor fallback (`translate.cpp`, `vk_graphics_pipeline.cpp`):** Per-vertex and divisor-1
  per-instance attributes use ordinary Vulkan 1.0 `eVertex`/`eInstance` without chaining
  `VkPipelineVertexInputDivisorStateCreateInfo`. Divisors `0` or `> 1` fall back to inline fetch-shader translation
  preserving `firstInstance` (`BaseInstance`), vertex offsets, strides, and buffer bounds.
- **Indirect draw count fallback (`vk_rasterizer.cpp`):** Without `VK_KHR_draw_indirect_count`, count-based indirect
  draws run synchronously on the GPU thread, synchronize GPU-modified count buffers via `BufferCache::ReadMemory`,
  clamp to `max_count`, skip zero-count draws, and issue `vkCmdDraw[Indexed]Indirect` (looping when
  `multiDrawIndirect` is absent).
- **Robustness without `VK_EXT_robustness2` (`vk_runtime.*`, `vk_rasterizer.cpp`):** Enables core `robustBufferAccess`
  and `VK_EXT_image_robustness` when present. When `nullDescriptor` is absent, binds dedicated zeroed read-only dummy
  buffers/images (swizzled to zero) and separate write-sink dummy buffers/images for unbound slots, and clamps storage
  buffer ranges to `min(requested, buffer_remaining, maxStorageBufferRange)`.
- **Shader demote, capability gating, and `shaderInt64` lowering (`lower_int64_to_int32.cpp`, `emit_spirv*.cpp`,
  `shader_info_collection_pass.cpp`, `vk_pipeline_cache.cpp`):**
  - Without `shaderDemoteToHelperInvocation`, guest fragment shaders track a function-scope `dcp_demoted` flag,
    reflect it in `IsHelperInvocation`, guard buffer/image writes and atomics, and emit deferred `OpKill` at return so
    derivatives and quad convergence are preserved; the clip-distance discard shader uses `OpKill` directly and clip
    distance emulation also activates when `shaderClipDistance` is unsupported.
  - `Int8`, `Int16`, `Int64`, `StorageBuffer8BitAccess`, and `StorageBuffer16BitAccess` types and capabilities are
    emitted only when actually required by the shader.
  - When `shaderInt64` is unsupported, `LowerInt64ToInt32` lowers 64-bit integer arithmetic, carry/borrow, shifts,
    comparisons, bitwise ops, selects, phis, and buffer/shared 64-bit loads/stores into 32-bit pairs (`U32x2`), and
    warp ballot ops emit `U32[2]` directly. Unlowerable 64-bit atomics and DMA physical addressing log explicit
    shader/opcode diagnostics instead of emitting invalid SPIR-V.
- **Non-sparse committed arenas (`committed_arenas.h`, `buffer_cache.*`, `vk_rasterizer.cpp`):** Supports multi-page
  merges (>2 arenas) bounded by `maxBufferSize`, splits `CarryArenaContents` cleanly per source arena boundary with
  barriers preserving GPU writes, retires replaced arenas on the scheduler's timeline semaphore and frees VMA memory
  once completed, fixes `ReadMemory` so readback does not allocate/merge arenas, and relocates vertex/index/indirect
  bindings before recording command buffer binds.
- **Android presentation pre-rotation (`dcp_present.h`, `vk_swapchain.*`, `vk_presenter.*`):** Matches
  `currentTransform` on Android with swapped swapchain image extents for 90°/270°, keeps upright `display_extent` for
  game frame sizing, renders pre-rotated frames through a lightweight SPIR-V 1.3 pass using core `eViewport`/`eScissor`,
  and avoids per-frame swapchain recreation on unchanged `VK_SUBOPTIMAL_KHR`.
- **Structured boot errors (`vk_instance.*`, `vk_platform.cpp`, `dcpgpu.h`, `dcpgpu.cpp`, `game_boot.c`):** Replaces
  expected unsupported-device assertions with structured `DeviceInitializationError` reported to the launcher via
  `dcpgpu_last_error()` and removes the false `"Failed to query layer properties: Success"` log when 0 layers exist.

## Diagnostics

The existing renderer log lines (`Renderer: ...`, `GPU: Vulkan compatibility: ...`, the probe line per card) are kept
and also mirrored to logcat. The Qualcomm draw diagnostics added for issue #84 already activate on vendor `0x5143`
and apply to Adreno phones unchanged. A comparable Mali diagnostic is added only if Mali shows rendering faults.

The pixel diagnostics (`PixelDiag` lines and the `diag` PNGs next to the logs) sample the guest, post-process and
final images at 1, 5, 15 and 30 s. Each sample waits for the GPU and encodes PNGs on the render thread, which showed
as 0.7-0.9 s frame gaps; once the final image of a sample has visible content the remaining samples are skipped. A
black screen still gets all four.

They are off by default on every platform: without the request there are no samples, no GPU waits, no PNGs and no
`diag` folder. To investigate a black or wrong image, add `pixel_diagnostics = 1` to the game's `user\dcp.ini` on
Android, or set `DCP_PIXEL_DIAG=1` before starting the game on Windows and Linux, and remove it afterwards.
